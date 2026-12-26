#include "ui/review/ReviewPage.h"

#include "application/AnnotationImporter.h"
#include "application/DetectionMerge.h"
#include "application/ProjectLayout.h"
#include "application/TrackQuality.h"
#include "application/TrainingExport.h"
#include "application/TrainingPictures.h"
#include "application/controllers/AnnotationController.h"
#include "application/controllers/ReviewController.h"
#include "data/media/PictureArea.h"
#include "data/media/FrameDecoder.h"
#include "data/media/VideoProbe.h"
#include "data/observations/JsonObservationRepository.h"
#include "ui/AppTheme.h"
#include "ui/common/Notices.h"
#include "ui/review/center/LogView.h"
#include "ui/review/center/ReviewPanel.h"
#include "ui/review/center/video/SequenceView.h"
#include "ui/review/left/SurveyPanel.h"
#include "ui/review/right/InsightPanel.h"
#include "ui/common/ContextMenu.h"

#include <QDateTime>
#include <QDesktopServices>
#include <QUrl>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QImage>
#include <QImageReader>
#include <QInputDialog>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QPointer>
#include <QMenu>
#include <QSet>
#include <QShortcut>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <future>
#include <cmath>
#include <exception>
#include <iterator>
#include <map>
#include <set>
#include <tuple>
#include <utility>

namespace analytics = aquatrack::analytics;
namespace domain = aquatrack::domain;
namespace media = aquatrack::media;

namespace {

// `name` inside `folder` (created on demand), or just `name` without one.
QString suggestedPath(const QString& folder, const QString& name)
{
    if (folder.isEmpty())
        return name;
    QDir().mkpath(folder);
    return QDir(folder).filePath(name);
}

// Frames along the activity timeline; it shows as many as fit its width.
constexpr int kFilmstripFrames = 32;
constexpr int kTrailLength = 24;
constexpr int kThumbnailWidth = 190;

int classIdForName(const QString& name)
{
    return aquatrack::BrackishMotSequence::classIdForName(name);
}

QString frameRateText(double rate)
{
    return std::abs(rate - std::round(rate)) < 0.01 ? QString::number(int(std::lround(rate)))
                                                     : QString::number(rate, 'f', 2);
}

}  // namespace

ReviewPage::ReviewPage(QWidget* parent)
    : QWidget(parent),
      m_controller(new aquatrack::application::ReviewController(this)),
      m_analysis(new aquatrack::application::AnalysisRunner(this))
{
    m_thumbnailPool.setMaxThreadCount(1);
    m_trainingPool.setMaxThreadCount(1);
    m_autosave = new QTimer(this);
    m_autosave->setSingleShot(true);
    m_autosave->setInterval(1500);
    connect(m_autosave, &QTimer::timeout, this, &ReviewPage::autosave);

    auto* page = new QVBoxLayout(this);
    page->setContentsMargins(12, 12, 12, 12);
    page->setSpacing(8);

    auto* columns = new QHBoxLayout;
    columns->setContentsMargins(0, 0, 0, 0);
    columns->setSpacing(12);
    m_surveyPanel = new SurveyPanel(this);
    m_reviewPanel = new ReviewPanel(this);
    m_insightPanel = new InsightPanel(this);
    columns->addWidget(m_surveyPanel);
    columns->addWidget(m_reviewPanel, 1);
    columns->addWidget(m_insightPanel);
    page->addLayout(columns, 1);
    connect(m_reviewPanel, &ReviewPanel::pictureSpaceChanged, this, &ReviewPage::fitColumns);

    // ---- Left rail ----------------------------------------------------
    connect(m_surveyPanel, &SurveyPanel::filtersChanged, this, &ReviewPage::applyFilters);
    connect(m_surveyPanel, &SurveyPanel::sequenceFileRequested, this,
            [this](int frame) { m_controller->setFrame(frame); });

    // ---- Centre -------------------------------------------------------
    connect(m_reviewPanel, &ReviewPanel::playToggled, m_controller,
            &aquatrack::application::ReviewController::togglePlayback);
    connect(m_reviewPanel, &ReviewPanel::frameRequested, m_controller,
            &aquatrack::application::ReviewController::setFrame);
    connect(m_reviewPanel, &ReviewPanel::stepRequested, this, [this](int delta) {
        m_controller->stopPlayback();
        m_controller->setFrame(std::clamp(m_currentFrame + delta, 1, std::max(1, m_sequenceFrames)));
    });
    connect(m_reviewPanel, &ReviewPanel::snapshotRequested, this, &ReviewPage::saveSnapshot);
    connect(m_reviewPanel, &ReviewPanel::playbackResolutionChosen, this, &ReviewPage::setPlaybackResolution);
    connect(m_reviewPanel, &ReviewPanel::fullscreenRequested, this, [this] {
        QWidget* top = window();
        if (top->isFullScreen())
            top->showNormal();
        else
            top->showFullScreen();
    });
    connect(m_reviewPanel, &ReviewPanel::importAnnotationsRequested, this,
            &ReviewPage::chooseAnnotationFile);
    connect(m_insightPanel->detectorBar(), &DetectorBar::analyzeRequested, this, [this] {
        if (!m_annotationController) {
            aquatrack::ui::notify::information(this, QStringLiteral("Detect & track"),
                                     QStringLiteral("Create or open a project first: detected "
                                                    "tracks are saved in it."));
            return;
        }
        emit analyzeRequested();
    });
    connect(m_insightPanel->detectorBar(), &DetectorBar::retrainRequested, this, &ReviewPage::retrainRequested);
    connect(m_insightPanel->detectorBar(), &DetectorBar::finishFramesRequested, this, &ReviewPage::goToNextToFinish);
    connect(m_insightPanel->detectorBar(), &DetectorBar::analysisCancelRequested, this, &ReviewPage::cancelAnalysis);
    connect(m_insightPanel->detectorBar(), &DetectorBar::detectorChosen, this, &ReviewPage::detectorChosen);
    connect(m_insightPanel->detectorBar(), &DetectorBar::manageModelsRequested, this,
            &ReviewPage::manageModelsRequested);

    // ---- Keyboard -----------------------------------------------------
    const auto shortcut = [this](const QKeySequence& keys, auto&& action) {
        auto* item = new QShortcut(keys, this);
        item->setContext(Qt::WidgetWithChildrenShortcut);
        connect(item, &QShortcut::activated, this, std::forward<decltype(action)>(action));
    };
    shortcut(QKeySequence(Qt::Key_Space), [this] { m_controller->togglePlayback(); });
    shortcut(QKeySequence(Qt::Key_K), [this] { m_controller->togglePlayback(); });
    shortcut(QKeySequence(Qt::Key_Right), [this] { emit m_reviewPanel->stepRequested(1); });
    shortcut(QKeySequence(Qt::Key_Left), [this] { emit m_reviewPanel->stepRequested(-1); });
    shortcut(QKeySequence(Qt::SHIFT | Qt::Key_Right),
             [this] { emit m_reviewPanel->stepRequested(std::max(1, m_frameRate)); });
    shortcut(QKeySequence(Qt::SHIFT | Qt::Key_Left),
             [this] { emit m_reviewPanel->stepRequested(-std::max(1, m_frameRate)); });
    shortcut(QKeySequence(Qt::Key_Home), [this] { m_controller->setFrame(1); });
    shortcut(QKeySequence(Qt::Key_End), [this] { m_controller->setFrame(m_sequenceFrames); });
    // The menu bar shows these keys; the bindings live here, on the page
    // they act on.
    shortcut(QKeySequence::Save, [this] { saveEdits(); });
    shortcut(QKeySequence::Undo, [this] { undoEdit(); });
    shortcut(QKeySequence::Redo, [this] { redoEdit(); });
    shortcut(QKeySequence(Qt::Key_A), [this] { acceptSelection(); });
    shortcut(QKeySequence(Qt::Key_R), [this] { rejectSelection(); });
    shortcut(QKeySequence(Qt::Key_Delete), [this] { rejectSelection(); });
    shortcut(QKeySequence(Qt::SHIFT | Qt::Key_Delete), [this] { deleteSelectedBox(); });
    shortcut(QKeySequence(Qt::Key_N), [this] { stepDoubtful(1); });
    shortcut(QKeySequence(Qt::Key_F), [this] { toggleFrameComplete(); });
    shortcut(QKeySequence(Qt::SHIFT | Qt::Key_F), [this] { goToNextToFinish(); });
    shortcut(QKeySequence(Qt::SHIFT | Qt::Key_N), [this] { stepDoubtful(-1); });
    shortcut(QKeySequence::SelectAll, [this] { selectAllInFrame(); });
    shortcut(QKeySequence(Qt::Key_V),
             [this] { m_reviewPanel->sequenceView()->setTool(SequenceView::Tool::Select); });
    shortcut(QKeySequence(Qt::Key_B),
             [this] { m_reviewPanel->sequenceView()->setTool(SequenceView::Tool::Draw); });

    // ---- On the picture: pick a fish, draw a missed one, fix a box ------
    auto* view = m_reviewPanel->sequenceView();
    // Click picks a fish; Shift/Ctrl-click adds it to (or drops it from) the selection.
    connect(view, &SequenceView::fishClicked, this, [this](int track, bool toggle) {
        if (toggle && track > 0)
            m_insightPanel->toggleTrack(track);
        else
            selectFish(track);
    });
    connect(view, &SequenceView::contextMenuRequested, this, &ReviewPage::showCanvasMenu);
    connect(view, &SequenceView::boxDrawn, this, &ReviewPage::addDrawnBox);
    connect(view, &SequenceView::boxAdjusted, this, [this](int track, QRectF box) {
        if (!m_annotationController)
            return;
        for (const auto& observation : m_currentObservations)
            if (observation.localTrackId == track) {
                if (m_annotationController->updateBox(
                        observation.id, {float(box.left()), float(box.top()), float(box.right()),
                                         float(box.bottom())})) {
                    m_reviewPanel->activityLog()->append(
                        QStringLiteral("Adjusted the box of track %1 on frame %2")
                            .arg(track)
                            .arg(m_currentFrame),
                        LogView::Kind::Info);
                    remember(QStringLiteral("Box adjusted"),
                             QStringLiteral("track %1, frame %2").arg(track).arg(m_currentFrame));
                    reopenFrame();
                    annotationsEdited();
                }
                return;
            }
    });
    connect(view, &SequenceView::toolChanged, this, &ReviewPage::refreshDrawHint);
    connect(m_reviewPanel, &ReviewPanel::frameCompleteRequested, this, &ReviewPage::toggleFrameComplete);
    connect(m_reviewPanel, &ReviewPanel::drawTrackActionRequested, this,
            [this] { continueTrack(m_continueTrack > 0 ? 0 : m_evidenceTrack); });

    // ---- Right rail ---------------------------------------------------
    connect(m_insightPanel, &InsightPanel::relabelRequested, this, [this](const QString& id) {
        if (!m_annotationController)
            return;
        QStringList classes;
        for (int classId = 1; classId <= 6; ++classId)
            classes << aquatrack::BrackishMotSequence::className(classId);
        classes << QStringLiteral("Unknown");
        bool accepted = false;
        const QString label =
            QInputDialog::getItem(this, QStringLiteral("Relabel observation"),
                                  QStringLiteral("Species"), classes, 0, false, &accepted);
        if (!accepted)
            return;
        const double confidence =
            QInputDialog::getDouble(this, QStringLiteral("Reviewer confidence"),
                                    QStringLiteral("Confidence"), 1.0, 0.0, 1.0, 2, &accepted);
        if (!accepted)
            return;
        if (m_annotationController->relabel(id.toStdString(), label.toStdString(),
                                            static_cast<float>(confidence))) {
            remember(QStringLiteral("Species changed"),
                     QStringLiteral("to %1, frame %2").arg(label).arg(m_currentFrame));
            annotationsEdited();
        }
    });
    connect(m_insightPanel, &InsightPanel::deleteRequested, this, [this](const QString& id) {
        qint64 track = 0;
        for (const auto& observation : m_currentObservations)
            if (observation.id == id.toStdString())
                track = observation.localTrackId;
        const int others = track > 0 ? m_trackQuality.value(track).boxes - 1 : 0;
        if (m_annotationController && m_annotationController->erase(id.toStdString())) {
            const QString where = QStringLiteral("frame %1").arg(m_currentFrame);
            remember(QStringLiteral("Box deleted"), where);
            reopenFrame();
            annotationsEdited();
            offerUndo(QStringLiteral("Box deleted from %1").arg(where),
                      others > 0 ? QStringLiteral("Track %1 is still in %2. Press Delete to remove it from every frame.")
                                       .arg(track)
                                       .arg(others == 1 ? QStringLiteral("1 other frame") : QStringLiteral("%1 other frames").arg(others))
                                 : QString());
        }
    });
    connect(m_insightPanel, &InsightPanel::undoRequested, this, [this] {
        stepHistory(true);
    });
    connect(m_insightPanel, &InsightPanel::redoRequested, this, [this] {
        stepHistory(false);
    });
    // Save now (Ctrl+S); otherwise edits save themselves after a pause.
    connect(m_insightPanel, &InsightPanel::saveRequested, this, [this] {
        if (!m_annotationController)
            return;
        m_autosave->stop();
        m_autosaveFailed = false;  // an explicit save reports its own failure
        const bool any = hasChangesToSave();
        writeEdits();  // at once: asked for, not waited for
        if (!any || hasUnsavedAnnotations())
            return;
        m_savePoint.commit();
        m_reviewPanel->activityLog()->append(QStringLiteral("Changes saved"), LogView::Kind::Success);
        emit commandStateChanged();
    });
    connect(m_insightPanel, &InsightPanel::mergeTracksRequested, this, &ReviewPage::mergeTracks);
    m_analyticsLater = new QTimer(this);
    m_analyticsLater->setSingleShot(true);
    m_analyticsLater->setInterval(3000);
    connect(m_analyticsLater, &QTimer::timeout, this, &ReviewPage::rebuildAnalytics);
    connect(m_insightPanel, &InsightPanel::duplicateShown, this, &ReviewPage::showDuplicate);
    connect(m_insightPanel, &InsightPanel::sameFishRequested, this, &ReviewPage::joinDuplicate);
    connect(m_insightPanel, &InsightPanel::twoFishRequested, this, &ReviewPage::keepBothFish);
    connect(m_insightPanel, &InsightPanel::noFishRequested, this, &ReviewPage::removeBothBoxes);
    connect(m_reviewPanel, &ReviewPanel::reuseAccepted, this, &ReviewPage::applyReuse);
    connect(m_reviewPanel, &ReviewPanel::reuseDismissed, this, [this] {
        if (!m_reuseVideoId.empty())
            m_reuseDismissed.insert(m_reuseVideoId);
        m_reuseOffer.reset();
        m_reviewPanel->setReuseOffer(QString());
    });
    // ---- Track review: evidence, the queue's jumps, and whole-track verdicts.
    connect(m_insightPanel, &InsightPanel::trackSelected, this, [this](qint64 track) {
        m_evidenceTrack = track;
        m_reviewPanel->sequenceView()->setSelectedTrack(int(track));
        sendTrackEvidence();
        refreshDrawHint();
    });
    connect(m_insightPanel, &InsightPanel::nextUncheckedRequested, this, &ReviewPage::goToNextUnchecked);
    connect(m_insightPanel, &InsightPanel::trackRequested, this, [this](qint64 track) {
        const auto quality = m_trackQuality.constFind(track);
        if (quality == m_trackQuality.cend())
            return;
        m_insightPanel->focusTrack(track);
        goToFrame(int(quality->bestFrame));
    });
    connect(m_insightPanel, &InsightPanel::acceptTracksRequested, this,
            [this](const QList<qint64>& tracks) { decideTracks(tracks, true); });
    connect(m_insightPanel, &InsightPanel::rejectTracksRequested, this,
            [this](const QList<qint64>& tracks) { decideTracks(tracks, false); });
    connect(m_insightPanel, &InsightPanel::frameSelectionChanged, this,
            [this](const QList<qint64>& tracks) {
                QSet<int> chosen;
                for (const qint64 track : tracks)
                    chosen.insert(int(track));
                m_reviewPanel->sequenceView()->setSelectedTracks(chosen);
                emit commandStateChanged();
            });
    connect(m_reviewPanel->sequenceView(), &SequenceView::openRequested, this,
            &ReviewPage::openMediaRequested);
    connect(m_reviewPanel->sequenceView(), &SequenceView::toolChanged, this,
            &ReviewPage::commandStateChanged);
    connect(m_insightPanel, &InsightPanel::bulkAcceptRequested, this, [this](bool reliableOnly) {
        if (!m_annotationController)
            return;
        using aquatrack::application::TrackReliability;
        std::vector<domain::LocalTrackId> tracks;
        int unsure = 0;
        int boxes = 0;
        for (const auto& track : std::as_const(m_trackQuality)) {
            if (track.reliability == TrackReliability::Verified ||
                (reliableOnly && track.reliability != TrackReliability::Reliable))
                continue;
            tracks.push_back(track.trackId);
            boxes += track.boxes - track.verified;
            if (track.reliability != TrackReliability::Reliable)
                ++unsure;
        }
        if (tracks.empty())
            return;
        const QLocale locale = QLocale::system();
        QString text = QStringLiteral("Verify %1 tracks (%2 boxes) as real fish?")
                           .arg(locale.toString(int(tracks.size())), locale.toString(boxes));
        if (unsure > 0)
            text += QStringLiteral("\n\n%1 of them are rated Doubtful or Uncertain. Accepting them "
                                   "without looking counts them as verified fish in every total "
                                   "and export.")
                        .arg(locale.toString(unsure));
        text += QStringLiteral("\n\nOne Undo takes the whole batch back.");
        if (QMessageBox::question(this, QStringLiteral("Accept tracks"), text,
                                  QMessageBox::Yes | QMessageBox::Cancel,
                                  unsure > 0 ? QMessageBox::Cancel : QMessageBox::Yes) !=
            QMessageBox::Yes)
            return;
        if (!m_annotationController->verifyTracks(tracks))
            return;
        m_reviewPanel->activityLog()->append(
            QStringLiteral("Accepted %1 tracks (%2 boxes)%3")
                .arg(locale.toString(int(tracks.size())), locale.toString(boxes),
                     unsure > 0 ? QStringLiteral(", %1 of them unreviewed doubtful or uncertain")
                                      .arg(unsure)
                                : QString()),
            unsure > 0 ? LogView::Kind::Warning : LogView::Kind::Success);
        const QString batch = QStringLiteral("%1 tracks, %2 boxes")
                                  .arg(locale.toString(int(tracks.size())), locale.toString(boxes));
        remember(QStringLiteral("Tracks accepted together"),
                 unsure > 0 ? batch + QStringLiteral(", %1 rated doubtful or uncertain").arg(unsure) : batch);
        annotationsEdited(Edited::VerdictsOnly);
        offerUndo(QStringLiteral("Tracks accepted"), batch + QLatin1Char('.'));
    });
    connect(m_reviewPanel, &ReviewPanel::partReviewed, this, &ReviewPage::markPartReviewed);
    connect(m_reviewPanel, &ReviewPanel::partForgotten, this, &ReviewPage::forgetWatched);
    connect(m_surveyPanel, &SurveyPanel::commentRequested, this, &ReviewPage::editClipComment);
    connect(m_surveyPanel, &SurveyPanel::newTagRequested, this, &ReviewPage::addClipTag);
    connect(m_surveyPanel, &SurveyPanel::tagToggled, this, &ReviewPage::setClipTag);
    m_watchedSave = new QTimer(this);
    m_watchedSave->setSingleShot(true);
    m_watchedSave->setInterval(5000);
    connect(m_watchedSave, &QTimer::timeout, this, &ReviewPage::saveWatched);
    connect(m_reviewPanel, &ReviewPanel::timestampRequested, this, [this](qint64 milliseconds) {
        if (m_controller->isLoaded())
            m_controller->setFrame(frameForTimestamp(milliseconds));
    });
    connect(m_insightPanel, &InsightPanel::frameRequested, this, [this](int timestampMs) {
        // The insight panel reports a timestamp; convert to a frame index.
        m_controller->setFrame(frameForTimestamp(timestampMs));
    });

    // ---- Controller ---------------------------------------------------
    connect(m_controller, &aquatrack::application::ReviewController::sequenceLoaded, this,
            [this](const QString& name, int frames, int frameRate, int width, int height) {
                const auto& source = m_controller->source();
                m_sequenceDirectory = source.path();
                m_videoId = name.toStdString();
                m_evidenceTrack = 0;  // track numbers belong to the media they came from
                m_continueTrack = 0;
                m_unfinished.clear();
                m_sequenceFrames = frames;
                m_frameRate = std::max(1, frameRate);
                m_imageWidth = width;
                m_imageHeight = height;
                m_currentFrame = 0;
                m_currentImage = QImage();
                m_groundTruth = m_controller->observations();

                m_insightPanel->detectorBar()->setMediaOpen(frames > 0);
                m_reviewPanel->configureSequence(frames, frameRate, source.durationMs());
                updateSequenceNavigator();
                startAnnotationSession();
                buildFilmstrip();
                rebuildAnalytics();
                refreshHistoryState();
                refreshHeader();
                emit observationsChanged();
                emit sequenceOpened(m_sequenceDirectory);
            });
    connect(m_controller, &aquatrack::application::ReviewController::frameReady, this,
            [this](const QImage& image, QVector<aquatrack::GroundTruth> annotations, int frame,
                   int total) { displayFrame(image, std::move(annotations), frame, total); });
    connect(m_controller, &aquatrack::application::ReviewController::playbackChanged,
            m_reviewPanel, &ReviewPanel::setPlaying);
    connect(m_controller, &aquatrack::application::ReviewController::errorOccurred, this,
            [this](const QString& error) {
                aquatrack::ui::notify::warning(this, QStringLiteral("Review error"), error);
            });

    // ---- Detection ----------------------------------------------------
    connect(m_analysis, &aquatrack::application::AnalysisRunner::progress, this,
            [this](int done, int total, const QString& text) {
                m_insightPanel->detectorBar()->setAnalysisProgress(done, total, text);
                emit activityChanged(QStringLiteral("Detect & track · %1").arg(text),
                                     total > 0 ? int(qint64(done) * 100 / total) : -1);
            });
    connect(m_analysis, &aquatrack::application::AnalysisRunner::finished, this,
            &ReviewPage::analysisFinished);
    // Everything the run prints goes to the log.
    connect(m_analysis, &aquatrack::application::AnalysisRunner::output, this,
            [this](const QString& text, int kind) {
                m_reviewPanel->activityLog()->append(text, LogView::Kind(kind));
            });
    connect(m_analysis, &aquatrack::application::AnalysisRunner::failed, this,
            [this](const QString& error) {
                m_insightPanel->detectorBar()->setAnalysisRunning(false);
                emit activityChanged(QString());
                if (error != QLatin1String("Cancelled"))
                    aquatrack::ui::notify::warning(this, QStringLiteral("Detection failed"), error);
            });

    applyFilters();
}

ReviewPage::~ReviewPage()
{
    (void)m_watched.save();
    m_filmstripGeneration->fetch_add(1);
    m_thumbnailPool.clear();
    m_thumbnailPool.waitForDone();
    m_closing->store(true);  // a picture still missing is saved next time
    m_trainingPool.waitForDone();
}

const media::MediaSource& ReviewPage::source() const
{
    return m_controller->source();
}

void ReviewPage::setReviewer(const QString& name)
{
    m_reviewer = name;
    if (m_annotationController)
        m_annotationController->setReviewer(name.toStdString());
}

QVector<ReviewPage::TrackInfo> ReviewPage::trackList() const
{
    QHash<qint64, QString> species;
    for (const auto& observation : allObservations())
        if (auto& name = species[observation.localTrackId]; name.isEmpty())
            name = QString::fromStdString(observation.className);
    QVector<TrackInfo> tracks;
    tracks.reserve(m_trackQuality.size());
    for (const auto& quality : m_trackQuality)
        tracks.push_back({quality.trackId, species.value(quality.trackId), quality.boxes,
                          aquatrack::application::reliabilityName(quality.reliability)});
    std::sort(tracks.begin(), tracks.end(),
              [](const TrackInfo& left, const TrackInfo& right) { return left.id < right.id; });
    return tracks;
}

void ReviewPage::goToNextToFinish()
{
    if (m_toFinish.empty())
        return;
    const auto next = m_toFinish.upper_bound(m_currentFrame);
    goToFrame(int(next != m_toFinish.end() ? *next : *m_toFinish.begin()));
}

void ReviewPage::refreshToFinish()
{
    // Drawn by hand: a detector is never entirely certain, and labels that
    // were imported carry no reviewer.
    m_toFinish.clear();
    for (const auto& observation : allObservations())
        if (observation.humanVerified && observation.confidence >= 1.0F &&
            (observation.verifiedAtMs > 0 || !observation.verifiedBy.empty()))
            m_toFinish.insert(observation.frameIndex);
    if (m_repository && !m_videoId.empty())
        for (const std::int64_t frame : m_repository->completeFrames(m_videoId))
            m_toFinish.erase(frame);
    m_insightPanel->detectorBar()->setFramesToFinish(int(m_toFinish.size()));
}

void ReviewPage::goToNextUnchecked()
{
    // The nearest one after this frame, or the first of all once past the last.
    std::int64_t next = 0;
    std::int64_t first = 0;
    for (const auto& observation : allObservations()) {
        if (observation.humanVerified)
            continue;
        const auto frame = observation.frameIndex;
        if (first == 0 || frame < first)
            first = frame;
        if (frame > m_currentFrame && (next == 0 || frame < next))
            next = frame;
    }
    if (const auto frame = next > 0 ? next : first; frame > 0) {
        m_insightPanel->showFramePage();
        goToFrame(int(frame));
    }
}

void ReviewPage::openTrack(qint64 track)
{
    emit m_insightPanel->trackRequested(track);
}

void ReviewPage::remember(const QString& action, const QString& detail) const
{
    if (m_history)
        m_history->record(action, QString::fromStdString(m_videoId), detail);
}

void ReviewPage::offerUndo(const QString& title, const QString& text)
{
    aquatrack::ui::notify::offer(
        this, aquatrack::ui::NoticeKind::Success, title, text, QStringLiteral("Undo"),
        [this, edit = m_edits] {
            if (edit == m_edits)  // still the last edit
                stepHistory(true);
        },
        QStringLiteral("edit"));
}

void ReviewPage::setFrameCacheSize(int frames)
{
    m_controller->setDecoderCacheSize(frames);
}

void ReviewPage::closeMedia()
{
    if (m_analysis->isRunning())
        m_analysis->cancel();
    m_insightPanel->detectorBar()->setAnalysisRunning(false);
    emit activityChanged(QString());
    ++m_edits;
    aquatrack::ui::NoticeCenter::instance().retire(QStringLiteral("edit"));
    m_controller->close();
    m_sequenceDirectory.clear();
    m_evidenceTrack = 0;  // track numbers belong to the media they came from
    m_continueTrack = 0;
    m_unfinished.clear();
    m_reuseGeneration->fetch_add(1);  // an offer still being searched for is moot
    m_reuseOffer.reset();
    m_reviewPanel->setReuseOffer(QString());
    m_videoId.clear();
    m_groundTruth.clear();
    m_annotations.clear();
    m_currentImage = QImage();
    m_currentFrame = 0;
    m_sequenceFrames = 0;
    m_filmstripGeneration->fetch_add(1);
    m_reviewPanel->activity()->setThumbnails({});
    m_reviewPanel->clearPicture();
    m_pictureAreas.clear();
    m_insightPanel->detectorBar()->setMediaOpen(false);
    m_reviewPanel->configureSequence(0, m_frameRate, 0);
    // A session on the old media would otherwise keep showing (and saving)
    // its annotations until the store switches.
    if (m_annotationController)
        m_annotationController->begin({}, {});
    updateSequenceNavigator();
    rebuildFrameIndex();
    rebuildAnalytics();
    refreshFrameDetail();
    refreshHistoryState();
    refreshHeader();
    emit observationsChanged();
}

void ReviewPage::goToFrame(int frame)
{
    m_controller->stopPlayback();
    m_controller->setFrame(std::clamp(frame, 1, std::max(1, m_sequenceFrames)));
}

bool ReviewPage::migrateAnnotations(const QString& fromId, const QString& toId, QString* error)
{
    if (!m_repository || fromId == toId)
        return true;
    const std::string from = fromId.toStdString();
    const std::string to = toId.toStdString();
    const auto complete = m_repository->completeFrames(from);
    if (!m_repository->containsVideo(from) && complete.empty())
        return true;
    if (m_repository->containsVideo(to)) {
        if (error)
            *error = QStringLiteral("%1 already has annotations of its own").arg(toId);
        return false;
    }
    auto moved = m_repository->observationsForVideo(from);
    for (auto& observation : moved) {
        observation.videoId = to;
        if (observation.id.rfind(from + ":", 0) == 0)
            observation.id = to + observation.id.substr(from.size());
    }
    std::string message;
    if (!m_repository->moveVideo(from, to, moved, m_repository->completeFrames(from), message)) {
        if (error)
            *error = QString::fromStdString(message);
        return false;
    }
    m_savePoint.commit();  // the project now goes by the new name
    moveWatched(fromId, toId, [](int frame) { return frame; });
    return true;
}

std::vector<domain::Observation> ReviewPage::storedObservations(const QString& videoId) const
{
    const std::string id = videoId.toStdString();
    if (!m_repository || !m_repository->containsVideo(id))
        return {};
    return m_repository->observationsForVideo(id);
}

std::set<std::int64_t> ReviewPage::storedCompleteFrames(const QString& videoId) const
{
    return m_repository ? m_repository->completeFrames(videoId.toStdString()) : std::set<std::int64_t>{};
}

bool ReviewPage::replaceStoredObservations(const QString& fromId, const QString& toId,
                                           std::vector<domain::Observation> observations,
                                           const std::set<std::int64_t>& completeFrames,
                                           QString* error)
{
    if (!m_repository)
        return true;
    const std::string from = fromId.toStdString();
    const std::string to = toId.toStdString();
    if (!m_repository->containsVideo(from) && observations.empty() &&
        m_repository->completeFrames(from).empty())
        return true;
    // Ids begin with the media's name; keep that true after a rename.
    for (auto& observation : observations) {
        observation.videoId = to;
        if (from != to && observation.id.rfind(from + ":", 0) == 0)
            observation.id = to + observation.id.substr(from.size());
    }
    std::string message;
    const bool ok = m_repository->moveVideo(from, to, observations, completeFrames, message);
    if (ok)
        m_savePoint.commit();  // the sequence itself has changed with them
    else if (error)
        *error = QString::fromStdString(message);
    return ok;
}

const std::vector<domain::Observation>& ReviewPage::allObservations() const
{
    if (m_annotationController && m_annotationController->hasSession())
        return m_annotationController->observations();
    return m_groundTruth;
}

std::vector<domain::Observation> ReviewPage::observations() const
{
    if (m_annotationController)
        return m_annotationController->observations();
    return m_controller->observations();
}

bool ReviewPage::loadSequence(const QString& path)
{
    if (!maybeSaveAnnotations())
        return false;
    return m_controller->loadSequence(path);
}

aquatrack::data::DetectorRun ReviewPage::detectionRun() const
{
    if (m_repository && !m_videoId.empty())
        if (const auto run = m_repository->detectorFor(m_videoId))
            return *run;
    return {};
}

void ReviewPage::refreshHeader()
{
    emit commandStateChanged();  // media opened, closed or changed
    const auto& source = m_controller->source();
    m_reviewPanel->sequenceView()->setNothingOpen(!source.isOpen());
    if (!source.isOpen()) {
        m_reviewPanel->setMediaTitle(QStringLiteral("Nothing open"), {});
        m_reviewPanel->setAnnotationSource(QStringLiteral("Choose a video to start"),
                                           aquatrack::ui::palette::TextDim);
        return;
    }
    const QLocale locale = QLocale::system();
    QStringList parts;
    switch (source.kind()) {
    case media::MediaKind::ImageSequence:
        parts << QStringLiteral("Sequence of image frames");
        break;
    case media::MediaKind::VideoFile:
        break;
    case media::MediaKind::VideoSequence:
        parts << QStringLiteral("%1 videos").arg(source.clips().size());
        break;
    default:
        break;
    }
    parts << QStringLiteral("%1 × %2").arg(source.frameSize().width()).arg(source.frameSize().height())
          << QStringLiteral("%1 fps").arg(frameRateText(source.frameRate()));
    // (Length and frames are under the picture.)
    m_reviewPanel->setMediaTitle(source.name(), parts);

    const auto& all = allObservations();
    if (all.empty()) {
        m_reviewPanel->setAnnotationSource(QStringLiteral("No annotations yet"),
                                           aquatrack::ui::palette::TextDim);
        return;
    }
    std::set<domain::LocalTrackId> tracks;
    std::size_t unverified = 0;
    for (const auto& observation : all) {
        tracks.insert(observation.localTrackId);
        if (!observation.humanVerified)
            ++unverified;
    }
    // Which model the boxes came from, when a run recorded it.
    QString provenance;
    if (m_repository)
        if (const auto run = m_repository->detectorFor(source.name().toStdString())) {
            provenance = QStringLiteral("Detected with %1")
                             .arg(QString::fromStdString(run->modelName.empty() ? run->modelId : run->modelName));
            if (run->atMs > 0)
                provenance += QStringLiteral(" on %1").arg(locale.toString(
                    QDateTime::fromMSecsSinceEpoch(run->atMs), QLocale::ShortFormat));
            if (!run->modelId.empty() && run->modelName != run->modelId)
                provenance +=
                    QStringLiteral("\nModel id: %1").arg(QString::fromStdString(run->modelId));
            if (!run->tracker.empty()) {
                const QString tracker = aquatrack::application::trackerDisplayName(
                    QString::fromStdString(run->tracker));
                provenance += QStringLiteral("\nTracked with %1").arg(tracker);
            }
            if (!run->source.empty())
                provenance += QStringLiteral("\nReused from %1, where this footage was analysed")
                                  .arg(QString::fromStdString(run->source));
            if (run->confidence > 0.0)
                provenance += QStringLiteral(
                                  "\nDetection threshold %1. Dashed boxes scored below it and "
                                  "were kept by the tracker to follow a fish.")
                                  .arg(run->confidence, 0, 'f', 2);
        }
    const QString trackCount = locale.toString(int(tracks.size()));
    // What is left to check is an alert on the To check section, where the
    // work is; here only where the boxes come from, on hover.
    if (unverified > 0)
        m_reviewPanel->setAnnotationSource(
            QString(), aquatrack::ui::palette::TextDim,
            provenance);
    else
        m_reviewPanel->setAnnotationSource(
            QStringLiteral("Verified annotations · %1 tracks").arg(trackCount),
            aquatrack::ui::palette::Success, provenance);
}

void ReviewPage::updateSequenceNavigator()
{
    const auto& source = m_controller->source();
    if (!source.isOpen()) {
        m_surveyPanel->clearSequence();
        return;
    }
    QVector<SurveyPanel::Entry> entries;
    QString detail;
    const QLocale locale = QLocale::system();
    const QString frameCount = QStringLiteral("%1 frames").arg(locale.toString(source.frameCount()));
    switch (source.kind()) {
    case media::MediaKind::ImageSequence: {
        // Listed from the sequence's own numbering rather than by walking
        // the folder, which takes seconds for long sequences.
        const QDir root(source.path());
        entries.push_back({QStringLiteral("seqinfo.ini"), QString(), 0});
        entries.push_back({QStringLiteral("gt/gt.txt"), QString(), 0});
        for (int frame = 1; frame <= source.frameCount(); ++frame)
            entries.push_back({root.relativeFilePath(source.imagePath(frame)),
                               locale.toString(frame), frame, source.imagePath(frame)});
        detail = QStringLiteral("Image frames  \u00b7  %1").arg(frameCount);
        break;
    }
    case media::MediaKind::VideoFile:
    case media::MediaKind::VideoSequence: {
        const auto& clips = source.clips();
        for (int index = 0; index < clips.size(); ++index) {
            const auto& clip = clips.at(index);
            const QString name = QFileInfo(clip.path).fileName();
            entries.push_back({clips.size() > 1 ? QStringLiteral("%1.  %2").arg(index + 1).arg(name)
                                                : name,
                               media::formatDuration(clip.durationMs), clip.firstFrame, clip.path});
            const auto note = m_clipNotes.note(clip.path);
            entries.back().takesNotes = m_clipNotes.isOpen();
            entries.back().comment = note.comment;
            entries.back().tags = note.tags;
        }
        detail = clips.size() > 1
                     ? QStringLiteral("%1 clips  \u00b7  %2  \u00b7  %3")
                           .arg(clips.size())
                           .arg(frameCount, media::formatDuration(source.durationMs()))
                     : QStringLiteral("Video  \u00b7  %1  \u00b7  %2")
                           .arg(frameCount, media::formatDuration(source.durationMs()));
        break;
    }
    default:
        break;
    }
    m_surveyPanel->setSequence(source.name(), QDir::toNativeSeparators(source.path()), detail,
                               entries);
}

void ReviewPage::setProjectFolders(const QString& exports, const QString& annotations,
                                   const QString& snapshots, const QString& training)
{
    m_exportsFolder = exports;
    m_annotationsFolder = annotations;
    m_snapshotsFolder = snapshots;
    m_trainingFolder = training;
}

bool ReviewPage::hasUnsavedAnnotations() const
{
    return m_annotationController && m_annotationController->isDirty();
}

bool ReviewPage::maybeSaveAnnotations()
{
    // Edits are saved automatically; anything still pending (the autosave
    // waits for a pause in editing) is saved now, without asking.
    if (!hasUnsavedAnnotations())
        return true;
    m_autosave->stop();
    m_savePoint.keep();
    QString error;
    if (m_annotationController->save(&error)) {
        refreshHistoryState();
        return true;
    }
    // Only a failed save needs the reviewer: keep the edits, or let them go.
    const auto choice = QMessageBox::warning(
        this, QStringLiteral("Could not save annotation edits"),
        QStringLiteral("Your edits to %1 could not be saved:\n%2\n\nDiscard them and continue, or "
                       "cancel and stay here?")
            .arg(QString::fromStdString(m_annotationController->videoId()), error),
        QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel);
    if (choice != QMessageBox::Discard)
        return false;
    discardEdits();
    remember(QStringLiteral("Unsaved edits discarded"), QStringLiteral("they could not be saved"));
    return true;
}

bool ReviewPage::hasChangesToSave() const { return m_savePoint.pending() || hasUnsavedAnnotations(); }

QDateTime ReviewPage::changedSince() const
{
    return m_savePoint.pending() ? m_savePoint.since() : QDateTime::currentDateTime();
}

bool ReviewPage::saveChanges()
{
    if (!maybeSaveAnnotations())
        return false;
    m_savePoint.commit();
    return true;
}

bool ReviewPage::revertChanges(QString* error)
{
    m_autosave->stop();
    if (!m_savePoint.pending()) {
        if (hasUnsavedAnnotations())
            discardEdits();
        return true;
    }
    std::string message;
    if (!m_savePoint.restore(error))
        return false;
    if (!m_repository->open(message)) {
        if (error)
            *error = QString::fromStdString(message);
        return false;
    }
    m_marksBeforeEdits.reset();
    startAnnotationSession();
    annotationsEdited();
    return true;
}

void ReviewPage::holdAutosave(bool hold)
{
    if (hold)
        m_autosave->stop();
    else if (hasUnsavedAnnotations())
        m_autosave->start();
}

void ReviewPage::discardEdits()
{
    // Discard means discard: go back to what the store holds, so the edits
    // cannot resurface if the same project or sequence stays open.
    m_autosave->stop();
    if (m_marksBeforeEdits) {
        std::string unused;  // nothing is written, so nothing can fail
        (void)m_repository->setCompleteFrames(m_videoId, *m_marksBeforeEdits, unused, false);
    }
    startAnnotationSession();
    annotationsEdited();
}

void ReviewPage::autosave()
{
    if (!hasUnsavedAnnotations())
        return;
    // Show it first: the write runs on this thread and a large store takes
    // a moment, so let the status bar paint before it starts.
    emit activityChanged(QStringLiteral("Saving edits…"));
    QTimer::singleShot(30, this, [this] { writeEdits(); });
}

void ReviewPage::writeEdits()
{
    if (!hasUnsavedAnnotations()) {
        emit activityChanged(QString());
        return;
    }
    m_savePoint.keep();
    QString error;
    const bool saved = m_annotationController->save(&error);
    emit activityChanged(QString());
    if (saved) {
        m_autosaveFailed = false;
        emit annotationsSaved();
    } else if (!m_autosaveFailed) {
        // Said once per failure, not on every later edit; Save now retries.
        m_autosaveFailed = true;
        m_reviewPanel->activityLog()->append(
            QStringLiteral("Could not save edits automatically: %1").arg(error), LogView::Kind::Error);
        aquatrack::ui::notify::warning(this, QStringLiteral("Could not save annotation edits"),
                             QStringLiteral("%1\n\nYour edits are kept; AquaTrack will try again "
                                            "with your next edit, or use Save now.")
                                 .arg(error));
    }
    refreshHistoryState();
}

void ReviewPage::startAnnotationSession()
{
    if (!m_annotationController || m_videoId.empty()) {
        rebuildFrameIndex();
        return;
    }
    try {
        if (m_repository->containsVideo(m_videoId)) {
            m_annotationController->open(m_videoId);
        } else {
            m_annotationController->begin(m_videoId, m_groundTruth);
            // Ground truth is recorded so later edits have a baseline; media
            // with nothing to record (a fresh video) stays out of the store.
            if (!m_groundTruth.empty()) {
                QString error;
                if (!m_annotationController->save(&error))
                    aquatrack::ui::notify::warning(this, QStringLiteral("Observation storage failed"), error);
            } else {
                // Nothing here yet: the same footage may have been analysed
                // as part of another item, or in another project.
                searchForReusableAnalysis();
            }
        }
    } catch (const std::exception& failure) {
        // Never let a bad record escape a Qt slot: that terminates the app.
        aquatrack::ui::notify::warning(this, QStringLiteral("Could not open annotations"),
                             QString::fromUtf8(failure.what()));
        m_insightPanel->setEditingEnabled(false);
        m_reviewPanel->sequenceView()->setEditable(false);
        rebuildFrameIndex();
        return;
    }
    m_insightPanel->setEditingEnabled(true);
    m_reviewPanel->sequenceView()->setEditable(true);
    rebuildFrameIndex();
    syncTraining();
}

void ReviewPage::rebuildFrameIndex()
{
    m_frameIndex.clear();
    const auto& all = allObservations();
    m_frameIndex.reserve(int(std::min<std::size_t>(all.size(), 1u << 20)));
    for (int index = 0; index < int(all.size()); ++index)
        m_frameIndex[int(all[std::size_t(index)].frameIndex)].push_back(index);
}

void ReviewPage::annotationsEdited(Edited what)
{
    ++m_edits;
    aquatrack::ui::NoticeCenter::instance().retire(QStringLiteral("edit"));
    if (what != Edited::VerdictsOnly) {
        rebuildFrameIndex();
        if (m_repository && !m_videoId.empty() && !m_repository->completeFrames(m_videoId).empty())
            syncTraining();  // a rejected track may have had boxes on complete frames
        refreshToFinish();
    }
    // Redraw the current frame so a deleted or relabelled box changes on
    // screen immediately, then recompute everything derived from the set.
    if (!m_currentImage.isNull())
        displayFrame(m_currentImage, {}, m_currentFrame, m_sequenceFrames);
    else
        refreshFrameDetail();
    if (what == Edited::Boxes) {
        rebuildAnalytics();
    } else if (what == Edited::Duplicate) {
        refreshDuplicates();
        m_analyticsLater->start();
    } else {
        refreshTrackQuality();
        refreshProgress();
    }
    refreshHeader();
    // Saved shortly after the last edit, so a run of quick verdicts costs
    // one write, not one each.
    if (hasUnsavedAnnotations())
        m_autosave->start();
    emit observationsChanged();
}

void ReviewPage::refreshDuplicates()
{
    m_insightPanel->setDuplicates(aquatrack::application::findDuplicateTracks(allObservations(), m_duplicateAnswers));
}
void ReviewPage::showDuplicate()
{
    const auto* pair = m_insightPanel->shownDuplicate();
    if (!pair)
        return;
    selectFish(0);  // so that no other verdict (A, R) has a target left over
    if (m_currentFrame != pair->bestFrame)
        goToFrame(int(pair->bestFrame));  // the rest follows with the picture
    else if (!m_currentImage.isNull())
        displayFrame(m_currentImage, m_annotations, m_currentFrame, m_sequenceFrames);
}
void ReviewPage::joinDuplicate(const aquatrack::application::DuplicatePair& pair)
{
    if (!m_annotationController || !m_annotationController->joinDuplicate(pair.keep, pair.drop, pair.dropBoxes))
        return;
    // Boxes of the removed track where both were in the picture but apart.
    const auto& all = allObservations();
    const auto left = std::count_if(all.begin(), all.end(),
                                    [&pair](const auto& item) { return item.localTrackId == pair.drop; });
    QString what = QStringLiteral("Track %1 was the same fish as track %2: %3 double %4 removed")
                       .arg(pair.drop)
                       .arg(pair.keep)
                       .arg(pair.dropBoxes.size())
                       .arg(pair.dropBoxes.size() == 1 ? QStringLiteral("box") : QStringLiteral("boxes"));
    if (left > 0)
        what += QStringLiteral("; %1 elsewhere in the picture kept as track %2").arg(left).arg(pair.drop);
    remember(QStringLiteral("Duplicate removed"), what);
    m_reviewPanel->activityLog()->append(what, LogView::Kind::Success);
    aquatrack::ui::NoticeCenter::instance().retire(QStringLiteral("two-fish"));
    annotationsEdited(Edited::Duplicate);
    offerUndo(QStringLiteral("Duplicate removed"), what + QLatin1Char('.'));
}
void ReviewPage::removeBothBoxes(const aquatrack::application::DuplicatePair& pair)
{
    // Only the boxes the reviewer was asked about: elsewhere the same tracks
    // may well be on a fish.
    auto boxes = pair.keepBoxes;
    boxes.insert(pair.dropBoxes.begin(), pair.dropBoxes.end());
    if (!m_annotationController || !m_annotationController->eraseBoxes(boxes))
        return;
    const auto& all = allObservations();
    const auto left = std::count_if(all.begin(), all.end(), [&pair](const auto& item) {
        return item.localTrackId == pair.keep || item.localTrackId == pair.drop;
    });
    const QLocale locale = QLocale::system();
    const QString what = QStringLiteral("No fish under tracks %1 and %2: %3 boxes removed")
                             .arg(pair.keep)
                             .arg(pair.drop)
                             .arg(locale.toString(int(boxes.size())));
    remember(QStringLiteral("Not a fish"), what);
    m_reviewPanel->activityLog()->append(what, LogView::Kind::Success);
    aquatrack::ui::NoticeCenter::instance().retire(QStringLiteral("two-fish"));
    annotationsEdited(Edited::Duplicate);
    offerUndo(QStringLiteral("No fish: %1 boxes removed").arg(locale.toString(int(boxes.size()))),
              left > 0 ? QStringLiteral("Tracks %1 and %2 still have %3 in other frames.")
                             .arg(pair.keep)
                             .arg(pair.drop)
                             .arg(left == 1 ? QStringLiteral("1 box")
                                            : QStringLiteral("%1 boxes").arg(locale.toString(qlonglong(left))))
                       : QString());
}
void ReviewPage::keepBothFish(const aquatrack::application::DuplicatePair& pair)
{
    QString error;
    if (!m_duplicateAnswers.setTwoFish(m_videoId, pair, true, &error)) {
        aquatrack::ui::notify::warning(this, QStringLiteral("Could not save your answer"), error);
        return;
    }
    m_reviewPanel->activityLog()->append(
        QStringLiteral("Tracks %1 and %2 are two fish: both kept").arg(pair.keep).arg(pair.drop), LogView::Kind::Info);
    refreshDuplicates();
    aquatrack::ui::NoticeCenter::instance().retire(QStringLiteral("two-fish"));
    aquatrack::ui::notify::offer(
        this, aquatrack::ui::NoticeKind::Info, QStringLiteral("Two fish"),
        QStringLiteral("Tracks %1 and %2 are both kept.").arg(pair.keep).arg(pair.drop), QStringLiteral("Undo"),
        [this, pair, video = m_videoId] {
            if (m_duplicateAnswers.setTwoFish(video, pair, false))
                refreshDuplicates();
        },
        QStringLiteral("two-fish"));
}
void ReviewPage::mergeTracks(qint64 endingTrack, qint64 startingTrack)
{
    if (!m_annotationController || !m_annotationController->hasSession()) {
        aquatrack::ui::notify::information(this, QStringLiteral("Merge tracks"),
                                 QStringLiteral("Create or open a project before editing tracks."));
        return;
    }
    const auto answer = QMessageBox::question(
        this, QStringLiteral("Merge tracks"),
        QStringLiteral("Treat track %1 as a continuation of track %2? Every observation of "
                       "track %1 will be relabelled as track %2.")
            .arg(startingTrack)
            .arg(endingTrack));
    if (answer != QMessageBox::Yes)
        return;
    if (m_annotationController->mergeTracks(startingTrack, endingTrack)) {
        const QString what = QStringLiteral("Track %1 is now part of track %2").arg(startingTrack).arg(endingTrack);
        remember(QStringLiteral("Tracks merged"), what);
        annotationsEdited();
        offerUndo(QStringLiteral("Tracks merged"), what + QLatin1Char('.'));
    }
}

void ReviewPage::saveSnapshot()
{
    if (m_currentImage.isNull())
        return;
    const QString suggested = QStringLiteral("%1_frame%2.png")
                                  .arg(aquatrack::application::ProjectLayout::folderNameFor(
                                      QString::fromStdString(m_videoId)))
                                  .arg(m_currentFrame, 6, 10, QLatin1Char('0'));
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Save frame snapshot"), suggestedPath(m_snapshotsFolder, suggested),
        QStringLiteral("PNG images (*.png);;JPEG images (*.jpg)"));
    if (path.isEmpty())
        return;
    // The canvas, not the raw frame, so boxes, IDs and trails are included.
    if (!m_reviewPanel->sequenceView()->grabPicture().save(path))
        aquatrack::ui::notify::warning(this, QStringLiteral("Snapshot failed"),
                             QStringLiteral("Could not write %1").arg(path));
}

bool ReviewPage::setObservationStore(const QString& path, QString* error)
{
    auto repository = std::make_unique<aquatrack::data::JsonObservationRepository>(path);
    std::string message;
    if (!repository->open(message)) {
        if (error)
            *error = QString::fromStdString(message);
        return false;
    }
    m_annotationController.reset();
    m_repository = std::move(repository);
    m_savePoint.open(path);
    saveWatched();  // the project before this one
    m_watched.open(QFileInfo(path).dir().filePath(QStringLiteral("watched.json")));
    m_duplicateAnswers.open(QFileInfo(path).dir().filePath(QStringLiteral("not_duplicates.json")));
    QString notesError;
    if (!m_clipNotes.open(QFileInfo(path).dir().filePath(QStringLiteral("clip_notes.json")),
                          QDir::cleanPath(QFileInfo(path).dir().filePath(QStringLiteral(".."))), &notesError))
        aquatrack::ui::notify::warning(this, QStringLiteral("Could not read the comments and tags"), notesError);
    refreshTagChoices();
    if (m_controller->isLoaded())
        updateSequenceNavigator();
    m_annotationController =
        std::make_unique<aquatrack::application::AnnotationController>(*m_repository);
    m_annotationController->setReviewer(m_reviewer.toStdString());
    m_marksBeforeEdits.reset();
    connect(m_annotationController.get(), &aquatrack::application::AnnotationController::dirtyChanged,
            this, [this](bool dirty) {
                if (!dirty)
                    m_marksBeforeEdits.reset();
            });
    if (m_controller->isLoaded()) {
        startAnnotationSession();
        if (!m_currentImage.isNull())
            displayFrame(m_currentImage, {}, m_currentFrame, m_sequenceFrames);
        rebuildAnalytics();
        refreshHeader();
    } else {
        syncTraining();  // what this project has ready
    }
    refreshHistoryState();
    emit observationsChanged();
    return true;
}

void ReviewPage::applyFilters()
{
    const auto filters = m_surveyPanel->filters();
    SequenceView::Overlays overlays;
    overlays.showDetections = filters.showDetections;
    overlays.showTracks = filters.showTracks;
    overlays.showIds = filters.showIds;
    overlays.speciesClassId = filters.speciesClassId;
    overlays.minConfidence = filters.minConfidence;
    m_reviewPanel->sequenceView()->setOverlays(overlays);
    refreshFrameDetail();
}

qint64 ReviewPage::timestampFor(int frame) const
{
    const auto& source = m_controller->source();
    if (source.isOpen())
        return source.timestampMs(frame);
    return qint64(std::max(0, frame - 1)) * 1000 / m_frameRate;
}

int ReviewPage::frameForTimestamp(qint64 milliseconds) const
{
    const auto& source = m_controller->source();
    if (source.isOpen())
        return source.frameAtTimestamp(milliseconds);
    const int frame = int(std::max<qint64>(0, milliseconds) * m_frameRate / 1000) + 1;
    return std::clamp(frame, 1, std::max(1, m_sequenceFrames));
}

QHash<int, QVector<QPointF>> ReviewPage::trailsFor(int frame) const
{
    QHash<int, QVector<QPointF>> trails;
    const auto& all = allObservations();
    for (int past = std::max(1, frame - kTrailLength + 1); past <= frame; ++past) {
        const auto found = m_frameIndex.constFind(past);
        if (found == m_frameIndex.constEnd())
            continue;
        for (const int index : *found) {
            const auto& observation = all[std::size_t(index)];
            trails[int(observation.localTrackId)].push_back(
                QPointF(observation.box.centerX(), observation.box.centerY()));
        }
    }
    // Drop single-point trails; a dot is noise, not motion.
    for (auto it = trails.begin(); it != trails.end();)
        it = it.value().size() < 2 ? trails.erase(it) : std::next(it);
    return trails;
}

void ReviewPage::displayFrame(const QImage& image, QVector<aquatrack::GroundTruth> annotations,
                              int frame, int total)
{
    // Played or stepped through, with the boxes showing: looked at. Jumping
    // about the slider is not.
    const bool followed = m_currentFrame > 0 && std::abs(frame - m_currentFrame) == 1;
    if ((m_controller->isPlaying() || followed) && m_surveyPanel->filters().showDetections) {
        // The frame it started from was on screen all along.
        for (const int seen : {followed ? m_currentFrame : frame, frame})
            if (m_watched.mark(QString::fromStdString(m_videoId), seen)) {
                m_reviewPanel->setFrameWatched(seen);
                if (!m_watchedSave->isActive())
                    m_watchedSave->start();
            }
    }
    m_currentFrame = frame;
    m_currentImage = image;
    m_annotations = std::move(annotations);

    // With an annotation session open, the edited observations are the truth
    // on screen, not the on-disk ground truth the controller emitted.
    if (m_annotationController && m_annotationController->hasSession()) {
        m_annotations.clear();
        const auto& all = m_annotationController->observations();
        const double threshold = detectionRun().confidence;
        for (const int index : m_frameIndex.value(frame)) {
            const auto& observation = all[std::size_t(index)];
            aquatrack::GroundTruth annotation;
            annotation.frame = frame;
            annotation.trackId = int(observation.localTrackId);
            annotation.box = QRectF(observation.box.x1, observation.box.y1,
                                    observation.box.width(), observation.box.height());
            annotation.confidence = observation.confidence;
            annotation.classId = classIdForName(QString::fromStdString(observation.className));
            annotation.visibility = 1.0F;
            annotation.keptByTracker = threshold > 0.0 && !observation.humanVerified &&
                                       double(observation.confidence) < threshold;
            m_annotations.push_back(annotation);
        }
    }

    m_reviewPanel->sequenceView()->setFrameComplete(
        m_repository && !m_videoId.empty() && m_repository->completeFrames(m_videoId).contains(frame));
    m_reviewPanel->showFrame(image, m_annotations, frame, total, timestampFor(frame),
                             m_controller->source().frameSizeAt(frame), areaToShow(image, frame));
    m_reviewPanel->sequenceView()->setTrails(trailsFor(frame));
    m_surveyPanel->setCurrentFrame(frame);
    refreshFrameDetail();
    m_insightPanel->setFramePicture(frame, image, m_controller->source().frameSizeAt(frame));
    if (const auto* pair = m_insightPanel->shownDuplicate(); pair && pair->bestFrame == frame)
        m_reviewPanel->sequenceView()->setSelectedTracks({int(pair->keep), int(pair->drop)});
}

void ReviewPage::refreshFrameDetail()
{
    const auto filters = m_surveyPanel->filters();
    m_currentObservations.clear();
    if (m_annotationController && m_annotationController->hasSession()) {
        const auto& all = m_annotationController->observations();
        for (const int index : m_frameIndex.value(m_currentFrame)) {
            const auto& observation = all[std::size_t(index)];
            const int classId = classIdForName(QString::fromStdString(observation.className));
            if (filters.speciesClassId >= 0 && classId != filters.speciesClassId)
                continue;
            if (double(observation.confidence) < filters.minConfidence)
                continue;
            m_currentObservations.push_back(observation);
        }
    }
    m_insightPanel->setCurrentObservations(m_currentObservations);
    m_insightPanel->setCurrentFrame(m_currentFrame);
    refreshHistoryState();
    refreshDrawHint();
}

// ------------------------------------------------- Reusing earlier analysis

void ReviewPage::setFootageContext(const QStringList& projectMedia, const QString& store,
                                   const QStringList& otherProjects, const QString& preferredModelId)
{
    m_projectMedia = projectMedia;
    m_storePath = store;
    m_otherProjects = otherProjects;
    m_preferredModelId = preferredModelId;
    // Only the count: while projects are being switched, the media on screen
    // still belongs to the old one, and its pictures not in the new folder.
    syncTraining({}, true);
}

void ReviewPage::searchForReusableAnalysis()
{
    const int generation = m_reuseGeneration->fetch_add(1) + 1;
    m_reuseOffer.reset();
    m_reviewPanel->setReuseOffer(QString());
    const media::MediaSource target = m_controller->source();
    if (!target.isOpen() || m_videoId.empty() || m_reuseDismissed.count(m_videoId))
        return;
    m_reuseVideoId = m_videoId;

    QPointer<ReviewPage> guard(this);
    auto current = m_reuseGeneration;
    const QStringList media = m_projectMedia;
    const QString store = m_storePath;
    const QStringList others = m_otherProjects;
    const QString preferred = m_preferredModelId;
    emit activityChanged(QStringLiteral("Looking for earlier analysis of this footage…"));
    m_reusePool.start([guard, current, generation, target, media, store, others, preferred] {
        // This project first: its store read afresh, so the UI's open copy is
        // never touched from this thread.
        aquatrack::application::ReusePlan plan;
        if (!store.isEmpty()) {
            aquatrack::data::JsonObservationRepository repository(store);
            std::string error;
            if (repository.open(error))
                plan = aquatrack::application::planReuse(
                    target, aquatrack::application::candidatesInStore(target, media, repository),
                    preferred);
        }
        // Then recent projects, most recent first; the first that has it wins.
        const QString ownStore = QDir::cleanPath(QFileInfo(store).absoluteFilePath());
        for (const QString& file : others) {
            if (!plan.empty() || current->load() != generation)
                break;
            aquatrack::application::ProjectFootage project;
            if (!aquatrack::application::readProjectFootage(file, project) ||
                QDir::cleanPath(QFileInfo(project.storePath).absoluteFilePath())
                        .compare(ownStore, Qt::CaseInsensitive) == 0 ||
                !QFileInfo::exists(project.storePath))
                continue;
            aquatrack::data::JsonObservationRepository repository(project.storePath);
            std::string error;
            if (!repository.open(error))
                continue;
            plan = aquatrack::application::planReuse(
                target,
                aquatrack::application::candidatesInStore(
                    target, project.mediaPaths, repository,
                    QStringLiteral("project “%1” › ").arg(project.name)),
                preferred);
        }
        if (!guard)
            return;
        QMetaObject::invokeMethod(
            guard.data(),
            [guard, current, generation, plan = std::move(plan)] {
                if (!guard || current->load() != generation)
                    return;
                auto* page = guard.data();
                emit page->activityChanged(QString());  // the search is over
                if (plan.empty())
                    return;
                // Still the same media, and still nothing of its own?
                if (page->m_videoId != page->m_reuseVideoId || !page->m_repository ||
                    page->m_repository->containsVideo(page->m_videoId))
                    return;
                const QLocale locale = QLocale::system();
                QString model;
                if (plan.run && !plan.run->modelName.empty())
                    model = QString::fromStdString(plan.run->modelName);
                QString what = plan.observations.empty()
                                   ? QStringLiteral("no fish were found")
                                   : QStringLiteral("%1 boxes").arg(
                                         locale.toString(qlonglong(plan.observations.size())));
                if (plan.verified > 0)
                    what += QStringLiteral(", %1 verified").arg(locale.toString(plan.verified));
                if (!model.isEmpty())
                    what += QStringLiteral(", ") + model;
                QString text = QStringLiteral("This footage was already analysed in %1 (%2).")
                                   .arg(plan.sources.join(QStringLiteral(", ")), what);
                if (plan.coveredSegments < plan.totalSegments)
                    text += QStringLiteral(" It covers %1 of this sequence's %2 clips; the rest "
                                           "would need Detect & track.")
                                .arg(plan.coveredSegments)
                                .arg(plan.totalSegments);
                page->m_reuseOffer = plan;
                page->m_reviewPanel->setReuseOffer(text);
            },
            Qt::QueuedConnection);
    });
}

void ReviewPage::applyReuse()
{
    if (!m_reuseOffer || !m_repository || m_videoId != m_reuseVideoId)
        return;
    const auto plan = std::move(*m_reuseOffer);
    m_reuseOffer.reset();
    m_reviewPanel->setReuseOffer(QString());
    if (m_annotationController && m_annotationController->isDirty() && !maybeSaveAnnotations())
        return;
    std::string message;
    m_savePoint.keep();
    syncTraining(m_repository->completeFrames(m_videoId));
    (void)m_repository->clearCompleteFrames(m_videoId, message);
    m_watched.clear(QString::fromStdString(m_videoId));
    if (!m_repository->replaceObservationsForVideo(m_videoId, plan.observations, message)) {
        aquatrack::ui::notify::warning(this, QStringLiteral("Could not reuse the analysis"),
                             QString::fromStdString(message));
        return;
    }
    if (plan.run)
        (void)m_repository->setDetector(m_videoId, *plan.run, message);
    startAnnotationSession();
    annotationsEdited();
    refreshHeader();
    refreshHistoryState();
    const QString note = QStringLiteral("Reused %1 boxes (%2 verified) from %3")
                             .arg(QLocale::system().toString(qlonglong(plan.observations.size())))
                             .arg(plan.verified)
                             .arg(plan.sources.join(QStringLiteral(", ")));
    remember(QStringLiteral("Earlier analysis reused"), note);
    m_reviewPanel->activityLog()->append(note, LogView::Kind::Success);
    emit statusMessage(note);
    emit observationsChanged();
}

// ---------------------------------------------------------------- Commands

ReviewPage::CommandState ReviewPage::commandState() const
{
    CommandState state;
    state.mediaOpen = m_controller->isLoaded();
    state.editable = state.mediaOpen && m_annotationController && m_annotationController->hasSession();
    state.selected = int(m_insightPanel->selectedFrameTracks().size());
    if (state.selected == 0 && m_evidenceTrack > 0)
        state.selected = 1;
    state.boxSelected = !m_insightPanel->selectedBoxId().isEmpty();
    state.canUndo = m_annotationController && m_annotationController->canUndo();
    state.canRedo = m_annotationController && m_annotationController->canRedo();
    state.drawTool = m_reviewPanel->sequenceView()->tool() == SequenceView::Tool::Draw;
    state.queue = m_insightPanel->queueSize();
    state.unchecked = m_insightPanel->uncheckedBoxes() > 0;
    state.frameComplete = m_repository && !m_videoId.empty() &&
                          m_repository->completeFrames(m_videoId).contains(m_currentFrame);
    return state;
}

void ReviewPage::stepHistory(bool undo)
{
    if (!m_annotationController)
        return;
    const auto complete = m_repository && !m_videoId.empty() ? m_repository->completeFrames(m_videoId)
                                                             : std::set<std::int64_t>{};
    // The boxes on complete frames, as the reviewer vouched for them.
    const auto boxesOnComplete = [&] {
        using Box = std::tuple<float, float, float, float, bool>;
        std::map<std::int64_t, std::multiset<Box>> boxes;
        if (!complete.empty())
            for (const auto& item : allObservations())
                if (complete.contains(item.frameIndex))
                    boxes[item.frameIndex].insert(
                        {item.box.x1, item.box.y1, item.box.x2, item.box.y2, item.humanVerified});
        return boxes;
    };
    auto before = boxesOnComplete();
    if (!(undo ? m_annotationController->undo() : m_annotationController->redo()))
        return;
    auto after = boxesOnComplete();
    std::set<std::int64_t> still;
    for (const std::int64_t frame : complete)
        if (before[frame] == after[frame])
            still.insert(frame);
    if (still != complete) {
        std::string error;
        if (!setCompleteMarks(still, error))
            aquatrack::ui::notify::warning(this, QStringLiteral("Could not mark the frame"), QString::fromStdString(error));
        else
            m_reviewPanel->activityLog()->append(
                QStringLiteral("%1 frame(s) no longer marked complete: their boxes changed")
                    .arg(complete.size() - still.size()),
                LogView::Kind::Info);
    }
    remember(undo ? QStringLiteral("Undo") : QStringLiteral("Redo"), QString());
    annotationsEdited();
}

bool ReviewPage::setCompleteMarks(const std::set<std::int64_t>& frames, std::string& error)
{
    // The autosave takes the marks along with the edits: no wait for the disk
    // here, and a mark never reaches it without the boxes it vouches for.
    // Media the store does not know yet is written at once instead, so that
    // saving no boxes does not record it as analysed.
    const auto before = m_repository->completeFrames(m_videoId);
    const bool withEdits = hasUnsavedAnnotations() || m_repository->containsVideo(m_videoId);
    if (withEdits && !m_marksBeforeEdits)
        m_marksBeforeEdits = before;
    if (!withEdits)
        m_savePoint.keep();
    if (!m_repository->setCompleteFrames(m_videoId, frames, error, !withEdits))
        return false;
    if (withEdits) {
        m_annotationController->needsSaving();
        m_autosave->start();
    }
    std::set<std::int64_t> reopened;
    std::set_difference(before.begin(), before.end(), frames.begin(), frames.end(),
                        std::inserter(reopened, reopened.end()));
    syncTraining(reopened);
    return true;
}

void ReviewPage::syncTraining(const std::set<std::int64_t>& reopened, bool countOnly)
{
    refreshToFinish();
    if (!m_repository) {
        m_surveyPanel->setTrainingReady(0, 0, 0);
        m_insightPanel->detectorBar()->setTrainingReady(0);
        return;
    }
    struct Frame {
        int number = 0;
        std::vector<domain::Observation> boxes;
    };
    std::vector<Frame> frames;
    const media::MediaSource source = m_controller->source();
    const bool open = source.isOpen() && !m_videoId.empty() && source.name().toStdString() == m_videoId;
    const auto marks = open ? m_repository->completeFrames(m_videoId) : std::set<std::int64_t>{};
    if (open && !countOnly && !m_trainingFolder.isEmpty() && !marks.empty()) {
        // Not from m_frameIndex: an edit may have just moved what it points at.
        std::map<std::int64_t, std::vector<domain::Observation>> boxes;
        for (const std::int64_t frame : marks)
            if (!reopened.contains(frame))
                boxes[frame];
        for (const auto& observation : allObservations())
            if (const auto found = boxes.find(observation.frameIndex); found != boxes.end())
                found->second.push_back(observation);
        for (auto& [frame, onIt] : boxes)
            frames.push_back({int(frame), std::move(onIt)});
    }
    QPointer<ReviewPage> guard(this);
    m_trainingPool.start([guard, closing = m_closing, source, frames = std::move(frames),
                          reopened = open ? reopened : std::set<std::int64_t>{}, folder = m_trainingFolder,
                          media = m_projectMedia, all = m_repository->completeFrames(), here = int(marks.size()),
                          request = m_trainingRequest->fetch_add(1) + 1, latest = m_trainingRequest] {
        const aquatrack::application::TrainingPictures pictures(folder);
        for (const std::int64_t frame : reopened)
            pictures.remove(source, int(frame));
        QString problem;
        for (const auto& frame : frames) {
            if (closing->load())
                return;
            QString error;
            if (!pictures.save(source, frame.number, frame.boxes, &error) && problem.isEmpty())
                problem = error;
        }
        if (problem.isEmpty() && latest->load() != request)
            return;  // a newer request counts again
        const auto ready = aquatrack::application::planTrainingFrames(media, all, folder);
        if (closing->load() || !guard)
            return;
        QMetaObject::invokeMethod(
            guard.data(),
            [guard, ready, here, request, problem] {
                if (!guard)
                    return;
                if (request == guard->m_trainingRequest->load()) {
                    guard->m_surveyPanel->setTrainingReady(ready.frames, ready.videos, here);
                    guard->m_insightPanel->detectorBar()->setTrainingReady(ready.frames);
                }
                if (!problem.isEmpty())
                    guard->m_reviewPanel->activityLog()->append(
                        QStringLiteral("A training picture was not saved: %1. The export will read the frame "
                                       "from the video instead.").arg(problem),
                        LogView::Kind::Warning);
            },
            Qt::QueuedConnection);
    });
}

void ReviewPage::reopenFrame()
{
    if (!m_repository || m_videoId.empty())
        return;
    auto marks = m_repository->completeFrames(m_videoId);
    if (marks.erase(m_currentFrame) == 0)
        return;
    std::string error;
    if (!setCompleteMarks(marks, error)) {
        aquatrack::ui::notify::warning(this, QStringLiteral("Could not reopen the frame"),
                                       QString::fromStdString(error));
        return;
    }
    m_unfinished.insert(m_currentFrame);
    m_reviewPanel->sequenceView()->setFrameComplete(false);
    m_reviewPanel->activityLog()->append(
        QStringLiteral("Frame %1 is no longer complete: its boxes changed. Check it and press F again.")
            .arg(m_currentFrame),
        LogView::Kind::Info);
}

void ReviewPage::toggleFrameComplete()
{
    if (!m_repository || !m_annotationController || !m_annotationController->hasSession() ||
        m_videoId.empty() || m_currentFrame < 1)
        return;
    auto marks = m_repository->completeFrames(m_videoId);
    const bool complete = marks.insert(m_currentFrame).second;
    if (complete) {
        // Nobody can vouch for a box they were not shown.
        const auto filters = m_surveyPanel->filters();
        const int boxes = int(m_frameIndex.value(m_currentFrame).size());
        const int hidden = filters.showDetections ? boxes - int(m_currentObservations.size()) : boxes;
        if (hidden > 0) {
            m_surveyPanel->showEveryBox();
            aquatrack::ui::notify::information(
                this, QStringLiteral("Check the hidden boxes first"),
                QStringLiteral("The Display filters were hiding %1 of this frame's %2 boxes. They are shown "
                               "now: check them, then press F again.")
                    .arg(hidden)
                    .arg(boxes));
            emit commandStateChanged();  // the button unchecks again
            return;
        }
    }
    if (!complete)
        marks.erase(m_currentFrame);
    // Complete means every box on it is right: confirm them (one undo step).
    const bool verified = complete && m_annotationController->verifyFrame(m_currentFrame);
    std::string error;
    if (!setCompleteMarks(marks, error)) {
        aquatrack::ui::notify::warning(this, QStringLiteral("Could not mark the frame"), QString::fromStdString(error));
        return;
    }
    m_unfinished.erase(m_currentFrame);
    const int total = int(marks.size());
    m_reviewPanel->activityLog()->append(
        complete ? QStringLiteral("Frame %1 complete: %2 frames of this media ready for training")
                       .arg(m_currentFrame)
                       .arg(total)
                 : QStringLiteral("Frame %1 no longer marked complete").arg(m_currentFrame),
        complete ? LogView::Kind::Success : LogView::Kind::Info);
    remember(complete ? QStringLiteral("Frame marked complete") : QStringLiteral("Frame no longer complete"),
             QStringLiteral("frame %1").arg(m_currentFrame));
    m_reviewPanel->sequenceView()->setFrameComplete(complete);
    if (verified)
        annotationsEdited(Edited::VerdictsOnly);
    else
        refreshProgress();  // the left rail's count
    refreshDrawHint();
    emit commandStateChanged();
}

aquatrack::application::TrainingExportPlan ReviewPage::trainingPlan() const
{
    if (!m_repository)
        return {};
    return aquatrack::application::planTrainingFrames(m_projectMedia, m_repository->completeFrames(),
                                                      m_trainingFolder, true);
}

void ReviewPage::appendLog(const QString& text, int kind)
{
    m_reviewPanel->activityLog()->append(text, LogView::Kind(kind));
}

void ReviewPage::setRetraining(std::optional<int> percent)
{
    m_insightPanel->detectorBar()->setRetraining(percent);
}

void ReviewPage::exportForRetraining()
{
    if (!m_repository || m_storePath.isEmpty()) {
        aquatrack::ui::notify::information(this, QStringLiteral("Export for retraining"),
                                 QStringLiteral("Open a project first."));
        return;
    }
    if (!maybeSaveAnnotations())
        return;
    const auto plan = aquatrack::application::planTrainingExport(m_projectMedia, *m_repository, m_trainingFolder);
    if (plan.frames == 0 && !plan.unreachable.isEmpty()) {
        aquatrack::ui::notify::warning(
            this, QStringLiteral("Export for retraining"),
            QStringLiteral("The complete frames are in media that can no longer be opened: %1.\n\nIt may have "
                           "been moved, or its drive disconnected. Put it back, or remove it and add it again "
                           "from where it is now.")
                .arg(plan.unreachable.join(QStringLiteral(", "))));
        return;
    }
    if (plan.frames == 0) {
        aquatrack::ui::notify::information(
            this, QStringLiteral("Export for retraining"),
            QStringLiteral("No frames are marked complete yet.\n\nIn Review, check a frame - every fish "
                           "in it boxed, missed ones drawn, wrong ones rejected - then press F. Only "
                           "complete frames are exported: a fish left unboxed would teach the detector "
                           "that fish are background."));
        return;
    }
    const QString start = m_exportsFolder.isEmpty() ? QDir::homePath() : m_exportsFolder;
    const QString parent = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Where to put the training set"), start);
    if (parent.isEmpty())
        return;
    const QString folder = QDir(parent).filePath(
        QStringLiteral("training_%1").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmm"))));
    const QLocale locale = QLocale::system();
    if (QMessageBox::question(
            this, QStringLiteral("Export for retraining"),
            QStringLiteral("Export %1 complete frames (%2 boxes) to\n%3?\n\n%4%5")
                .arg(locale.toString(plan.frames), locale.toString(plan.boxes),
                     QDir::toNativeSeparators(folder),
                     plan.videos < 2
                         ? QStringLiteral("They all come from one video, so none can be held back to measure "
                                          "whether the retrained detector is better. Mark frames in a second "
                                          "video for that.")
                         : QStringLiteral("They come from %1 videos. Whole videos go to training or to "
                                          "validation, never both.").arg(locale.toString(plan.videos)),
                     plan.unreachable.isEmpty()
                         ? QString()
                         : QStringLiteral("\n\nSome frames will be left out because their media cannot be "
                                          "opened: %1.").arg(plan.unreachable.join(QStringLiteral(", "))))) !=
        QMessageBox::Yes)
        return;

    // Off the UI thread (video frames are decoded one by one), reading the
    // store afresh so the open copy is never touched from that thread.
    QPointer<ReviewPage> guard(this);
    const QStringList media = m_projectMedia;
    const QString store = m_storePath;
    emit activityChanged(QStringLiteral("Exporting training frames…"), 0);
    m_reusePool.start([guard, media, store, folder, pictures = m_trainingFolder] {
        aquatrack::data::JsonObservationRepository repository(store);
        std::string openError;
        aquatrack::application::TrainingExportResult result;
        QString error;
        bool ok = repository.open(openError);
        if (!ok) {
            error = QString::fromStdString(openError);
        } else {
            ok = aquatrack::application::exportTrainingSet(
                media, repository, folder, aquatrack::application::HoldOutFraction,
                [guard](int done, int total) {
                    if (guard && (done % 5 == 0 || done == total))
                        QMetaObject::invokeMethod(
                            guard.data(),
                            [guard, done, total] {
                                if (guard)
                                    emit guard->activityChanged(
                                        QStringLiteral("Exporting training frames · %1 of %2")
                                            .arg(done)
                                            .arg(total),
                                        total > 0 ? done * 100 / total : -1);
                            },
                            Qt::QueuedConnection);
                    return bool(guard);
                },
                result, &error, pictures);
        }
        if (!guard)
            return;
        QMetaObject::invokeMethod(
            guard.data(),
            [guard, ok, result, error, folder] {
                if (!guard)
                    return;
                emit guard->activityChanged(QString());
                if (!ok) {
                    aquatrack::ui::notify::warning(guard.data(), QStringLiteral("Training export failed"), error);
                    return;
                }
                const QLocale locale = QLocale::system();
                QString text = QStringLiteral("Exported %1 frames (%2 boxes) from %3 media items: %4 for "
                                              "training, %5 for validation%6.\n\n%7")
                                   .arg(locale.toString(result.frames), locale.toString(result.boxes),
                                        locale.toString(result.mediaItems), locale.toString(result.trainFrames),
                                        locale.toString(result.valFrames),
                                        result.validationItems.isEmpty()
                                            ? QString()
                                            : QStringLiteral(" (%1)").arg(result.validationItems.join(QStringLiteral(", "))),
                                        QDir::toNativeSeparators(folder));
                if (!result.skipped.isEmpty())
                    text += QStringLiteral("\n\n%1 frames could not be read and were skipped.")
                                .arg(result.skipped.size());
                if (result.valFrames == 0)
                    text += QStringLiteral("\n\nNothing is held out for validation: that needs complete "
                                           "frames from at least two videos.");
                text += QStringLiteral("\n\nTo train on it with the other datasets, add it as a source "
                                       "in tools/build_mixed_dataset.py (weighted up: it is your footage).");
                guard->m_reviewPanel->activityLog()->append(
                    QStringLiteral("Exported %1 training frames to %2").arg(result.frames).arg(folder),
                    LogView::Kind::Success);
                guard->remember(QStringLiteral("Training set exported"),
                                QStringLiteral("%1 frames, %2 boxes, to %3")
                                    .arg(result.frames)
                                    .arg(result.boxes)
                                    .arg(QDir::toNativeSeparators(folder)));
                aquatrack::ui::notify::offer(
                    guard.data(),
                    result.valFrames == 0 || !result.skipped.isEmpty() ? aquatrack::ui::NoticeKind::Warning
                                                                       : aquatrack::ui::NoticeKind::Success,
                    QStringLiteral("Training set exported"), text, QStringLiteral("Show in folder"),
                    [folder] { QDesktopServices::openUrl(QUrl::fromLocalFile(folder)); });
            },
            Qt::QueuedConnection);
    });
}

void ReviewPage::setDrawTool(bool draw)
{
    m_reviewPanel->sequenceView()->setTool(draw ? SequenceView::Tool::Draw : SequenceView::Tool::Select);
}

void ReviewPage::acceptSelection() { m_insightPanel->decideSelection(true); }
void ReviewPage::rejectSelection() { m_insightPanel->decideSelection(false); }
void ReviewPage::undoEdit() { emit m_insightPanel->undoRequested(); }
void ReviewPage::redoEdit() { emit m_insightPanel->redoRequested(); }
void ReviewPage::saveEdits() { emit m_insightPanel->saveRequested(); }
void ReviewPage::selectAllInFrame() { m_insightPanel->selectAllInFrame(); }
void ReviewPage::showDuplicates() { m_insightPanel->showDuplicatesPage(); }
void ReviewPage::clearFishSelection() { selectFish(0); }
void ReviewPage::stepDoubtful(int delta)
{
    // With no track left to check, N goes on through any single boxes.
    if (delta > 0 && m_insightPanel->queueSize() == 0 && m_insightPanel->uncheckedBoxes() > 0)
        goToNextUnchecked();
    else
        m_insightPanel->stepQueue(delta);
}
void ReviewPage::importAnnotationsFromFile() { chooseAnnotationFile(); }

void ReviewPage::deleteSelectedBox()
{
    if (const QString id = m_insightPanel->selectedBoxId(); !id.isEmpty())
        emit m_insightPanel->deleteRequested(id);
}

void ReviewPage::relabelSelectedBox()
{
    if (const QString id = m_insightPanel->selectedBoxId(); !id.isEmpty())
        emit m_insightPanel->relabelRequested(id);
}

void ReviewPage::splitSelectedTrackHere()
{
    const qint64 track = m_evidenceTrack;
    if (!m_annotationController || track <= 0)
        return;
    qint64 replacement = 0;
    for (const auto& observation : allObservations())
        replacement = std::max<qint64>(replacement, observation.localTrackId);
    ++replacement;
    if (!m_annotationController->splitTrack(track, replacement, m_currentFrame))
        return;
    m_reviewPanel->activityLog()->append(
        QStringLiteral("Split track %1 at frame %2: from here on it is track %3")
            .arg(track)
            .arg(m_currentFrame)
            .arg(replacement),
        LogView::Kind::Info);
    remember(QStringLiteral("Track split"), QStringLiteral("track %1 is track %2 from frame %3")
                                                .arg(track)
                                                .arg(replacement)
                                                .arg(m_currentFrame));
    annotationsEdited();
    selectFish(replacement);
}

void ReviewPage::decideTracks(const QList<qint64>& tracks, bool accept)
{
    if (!m_annotationController || tracks.isEmpty())
        return;
    int boxes = 0;
    for (const qint64 track : tracks)
        boxes += m_trackQuality.value(track).boxes;
    const std::vector<domain::LocalTrackId> ids(tracks.cbegin(), tracks.cend());
    if (!(accept ? m_annotationController->verifyTracks(ids) : m_annotationController->eraseTracks(ids)))
        return;
    const QString which = tracks.size() == 1 ? QStringLiteral("track %1").arg(tracks.first())
                                             : QStringLiteral("%1 tracks").arg(tracks.size());
    m_reviewPanel->activityLog()->append(
        accept ? QStringLiteral("Accepted %1: %2 boxes verified").arg(which).arg(boxes)
               : QStringLiteral("Deleted %1 from every frame: %2 boxes").arg(which).arg(boxes),
        accept ? LogView::Kind::Success : LogView::Kind::Info);
    const QString detail = QStringLiteral("%1, %2 boxes").arg(which).arg(boxes);
    remember(accept ? QStringLiteral("Accepted") : QStringLiteral("Rejected"), detail);
    annotationsEdited(accept ? Edited::VerdictsOnly : Edited::Boxes);
    // Accepting is quick, frequent and visible; deleting deserves a way back.
    if (!accept)
        offerUndo(QStringLiteral("Deleted %1").arg(which),
                  boxes == 1 ? QStringLiteral("It had 1 box.") : QStringLiteral("%1 boxes, from every frame.").arg(boxes));
}

void ReviewPage::showCanvasMenu(const QPoint& globalPosition, int track)
{
    auto* view = m_reviewPanel->sequenceView();
    const bool editable = m_annotationController && m_annotationController->hasSession();
    // The menu is about the frame on screen, so it has to stay there.
    m_controller->stopPlayback();
    QMenu* opened = aquatrack::ui::contextMenu(this);
    QMenu& menu = *opened;
    if (track > 0) {
        // Right-click on a fish outside the selection picks just that fish.
        QList<qint64> tracks = m_insightPanel->selectedFrameTracks();
        if (!tracks.contains(track)) {
            selectFish(track);
            tracks = {track};
        }
        const bool single = tracks.size() == 1;
        const QString what = single ? QStringLiteral("track %1").arg(track)
                                    : QStringLiteral("%1 selected tracks").arg(tracks.size());
        auto* accept = menu.addAction(QStringLiteral("Accept %1\tA").arg(what));
        auto* reject = menu.addAction(QStringLiteral("Delete %1 from every frame\tDel").arg(what));
        accept->setEnabled(editable);
        reject->setEnabled(editable);
        connect(accept, &QAction::triggered, this, [this, tracks] { decideTracks(tracks, true); });
        connect(reject, &QAction::triggered, this, [this, tracks] { decideTracks(tracks, false); });
        if (single) {
            // The fish's box on this frame, for the single-box actions.
            QString boxId;
            for (const auto& observation : m_currentObservations)
                if (observation.localTrackId == track)
                    boxId = QString::fromStdString(observation.id);
            menu.addSeparator();
            auto* relabel = menu.addAction(QStringLiteral("Relabel species…"));
            auto* removeBox = menu.addAction(QStringLiteral("Delete the box in this frame only\tShift+Del"));
            auto* split = menu.addAction(QStringLiteral("Split track here (a different fish from this frame on)"));
            relabel->setEnabled(editable && !boxId.isEmpty());
            removeBox->setEnabled(editable && !boxId.isEmpty());
            split->setEnabled(editable);
            connect(relabel, &QAction::triggered, this,
                    [this, boxId] { emit m_insightPanel->relabelRequested(boxId); });
            connect(removeBox, &QAction::triggered, this,
                    [this, boxId] { emit m_insightPanel->deleteRequested(boxId); });
            connect(split, &QAction::triggered, this, [this, track] {
                selectFish(track);
                splitSelectedTrackHere();
            });
            auto* further = menu.addAction(QStringLiteral("Continue this fish on another frame"));
            further->setEnabled(editable);
            connect(further, &QAction::triggered, this, [this, view, track] {
                selectFish(track);
                view->setTool(SequenceView::Tool::Draw);
                continueTrack(track);
            });
            auto* best = menu.addAction(QStringLiteral("Go to its best frame"));
            connect(best, &QAction::triggered, this,
                    [this, track] { emit m_insightPanel->trackRequested(track); });
        }
        menu.addSeparator();
    } else {
        const auto state = commandState();
        auto* complete = menu.addAction(QStringLiteral("Frame complete\tF"), this, &ReviewPage::toggleFrameComplete);
        complete->setCheckable(true);
        complete->setChecked(state.frameComplete);
        complete->setEnabled(editable);
        menu.addAction(QStringLiteral("Select all fish in frame\tCtrl+A"), this, &ReviewPage::selectAllInFrame)
            ->setEnabled(!m_currentObservations.empty());
        menu.addAction(QStringLiteral("Clear selection"), this, [this] { selectFish(0); })
            ->setEnabled(!m_insightPanel->selectedFrameTracks().isEmpty());
        menu.addSeparator();
        menu.addAction(QStringLiteral("Undo\tCtrl+Z"), this, &ReviewPage::undoEdit)->setEnabled(state.canUndo);
        menu.addAction(QStringLiteral("Redo\tCtrl+Y"), this, &ReviewPage::redoEdit)->setEnabled(state.canRedo);
        menu.addSeparator();
        menu.addAction(QStringLiteral("Detect && track…"), this, &ReviewPage::analyzeRequested);
        menu.addAction(QStringLiteral("Save a snapshot of this frame"), m_reviewPanel, &ReviewPanel::snapshotRequested);
        menu.addSeparator();
    }
    if (view->tool() == SequenceView::Tool::Draw)
        menu.addAction(QStringLiteral("Stop drawing boxes\tV"), this, [view] { view->setTool(SequenceView::Tool::Select); });
    else
        menu.addAction(QStringLiteral("Draw a box\tB"), this, [view] { view->setTool(SequenceView::Tool::Draw); })
            ->setEnabled(editable);
    aquatrack::ui::popUp(opened, globalPosition);
}

void ReviewPage::selectFish(qint64 track)
{
    m_evidenceTrack = track;
    m_reviewPanel->sequenceView()->setSelectedTrack(int(track));
    m_reviewPanel->sequenceView()->setSelectedTracks(track > 0 ? QSet<int>{int(track)} : QSet<int>{});
    m_insightPanel->selectTrack(track);
    sendTrackEvidence();
    refreshDrawHint();
    emit commandStateChanged();
}

bool ReviewPage::boxedHere(qint64 track) const
{
    const auto& all = allObservations();
    for (const int index : m_frameIndex.value(m_currentFrame))
        if (all[std::size_t(index)].localTrackId == track)
            return true;
    return false;
}

void ReviewPage::continueTrack(qint64 track)
{
    m_continueTrack = track;
    refreshDrawHint();
}

void ReviewPage::refreshDrawHint()
{
    ReviewPanel::DrawHint hint;
    const bool editable = m_annotationController && m_annotationController->hasSession() && m_currentFrame > 0;
    const bool drawing =
        editable && m_reviewPanel->sequenceView()->tool() == SequenceView::Tool::Draw;
    const bool unfinished = editable && (m_unfinished.contains(m_currentFrame) || m_toFinish.contains(m_currentFrame));
    if (drawing || unfinished) {
        const bool complete = m_repository && m_repository->completeFrames(m_videoId).contains(m_currentFrame);
        hint.canComplete = unfinished && !complete;
        if (drawing && m_continueTrack > 0) {
            hint.text = boxedHere(m_continueTrack)
                            ? QStringLiteral("Track %1 is already boxed here. Go to a frame where it was missed.")
                                  .arg(m_continueTrack)
                            : QStringLiteral("The next box continues track %1.").arg(m_continueTrack);
            hint.trackAction = QStringLiteral("Draw a new fish");
        } else {
            hint.text = complete ? QStringLiteral("This frame is ready for training. Changing a box means "
                                                  "checking it again.")
                        : unfinished
                            ? QStringLiteral("Box every fish in this frame, then press F to use it for training.")
                            : QStringLiteral("Draw a box around each missed fish. Each box is a new fish.");
            if (drawing && m_evidenceTrack > 0 && !boxedHere(m_evidenceTrack))
                hint.trackAction = QStringLiteral("Continue track %1").arg(m_evidenceTrack);
        }
    }
    m_reviewPanel->setDrawHint(hint);
}

void ReviewPage::addDrawnBox(QRectF box)
{
    if (!m_annotationController || !m_annotationController->hasSession() || m_currentFrame < 1)
        return;
    const auto& all = allObservations();
    // A new fish, unless the reviewer asked to continue one that was missed
    // here. Asked for one box at a time: the next may be a different fish.
    qint64 track = 0;
    std::string species = "Fish";
    if (m_continueTrack > 0 && !boxedHere(m_continueTrack))
        for (const auto& observation : all)
            if (observation.localTrackId == m_continueTrack) {
                species = observation.className;
                track = m_continueTrack;
                break;
            }
    const bool continuing = track > 0;
    if (!continuing) {
        for (const auto& observation : all)
            track = std::max<qint64>(track, observation.localTrackId);
        ++track;
    }
    domain::Observation drawn;
    drawn.id = m_annotationController->videoId() + ":" + std::to_string(m_currentFrame) + ":" +
               std::to_string(track);
    drawn.frameIndex = m_currentFrame;
    drawn.timestampMs = timestampFor(m_currentFrame);
    drawn.localTrackId = track;
    drawn.box = {float(box.left()), float(box.top()), float(box.right()), float(box.bottom())};
    drawn.className = species;
    drawn.confidence = 1.0F;
    if (!m_annotationController->add(std::move(drawn)))
        return;
    m_reviewPanel->activityLog()->append(
        continuing ? QStringLiteral("Drew a box for track %1 on frame %2").arg(track).arg(m_currentFrame)
                   : QStringLiteral("Drew a new fish, track %1, on frame %2").arg(track).arg(m_currentFrame),
        LogView::Kind::Success);
    remember(QStringLiteral("Box drawn"), QStringLiteral("track %1, frame %2").arg(track).arg(m_currentFrame));
    m_continueTrack = 0;
    m_unfinished.insert(m_currentFrame);
    reopenFrame();
    annotationsEdited();
    selectFish(track);
}

void ReviewPage::sendTrackEvidence()
{
    QVector<InsightPanel::EvidencePoint> points;
    if (m_evidenceTrack > 0)
        for (const auto& observation : allObservations())
            if (observation.localTrackId == m_evidenceTrack)
                points.push_back({observation.frameIndex, observation.confidence,
                                  observation.humanVerified});
    std::sort(points.begin(), points.end(),
              [](const auto& left, const auto& right) { return left.frame < right.frame; });
    m_insightPanel->setTrackEvidence(m_evidenceTrack, std::move(points));
}

void ReviewPage::refreshHistoryState()
{
    if (!m_annotationController) {
        m_insightPanel->setHistoryState(false, false, false);
        return;
    }
    m_insightPanel->setHistoryState(m_annotationController->canUndo(),
                                    m_annotationController->canRedo(),
                                    m_annotationController->isDirty());
    emit commandStateChanged();
}

void ReviewPage::buildFilmstrip()
{
    const int generation = m_filmstripGeneration->fetch_add(1) + 1;
    m_reviewPanel->activity()->setThumbnails({});
    const media::MediaSource source = m_controller->source();
    if (!source.isOpen() || source.frameCount() <= 0)
        return;

    // Evenly across the sequence, the first at its start: frame i covers
    // the timeline from its own time to the next one's.
    QVector<int> frames;
    const int count = std::min(kFilmstripFrames, source.frameCount());
    for (int i = 0; i < count; ++i)
        frames.push_back(1 + int(qint64(i) * source.frameCount() / count));

    // Thumbnails decode off the UI thread (for video each one is an FFmpeg
    // seek) and appear as they arrive; a newer sequence cancels the batch.
    QPointer<ReviewPage> guard(this);
    auto current = m_filmstripGeneration;
    m_thumbnailPool.clear();
    m_thumbnailPool.start([guard, current, generation, source, frames] {
        QVector<ActivityPanel::Thumbnail> thumbnails;
        for (const int frame : frames) {
            if (current->load() != generation)
                return;
            QImage image;
            if (source.isVideo()) {
                const auto& clip = source.clips().at(source.clipIndexForFrame(frame));
                image = media::grabClipFrame(clip, frame - clip.firstFrame + 1, kThumbnailWidth);
                // Without the black bars some clips were recorded with.
                if (const QRect area = media::pictureArea(image, image.size()); !area.isEmpty() && area != image.rect())
                    image = image.copy(area);
            } else {
                QImageReader reader(source.imagePath(frame));
                const QSize full = reader.size();
                if (full.isValid() && full.width() > kThumbnailWidth)
                    reader.setScaledSize(QSize(kThumbnailWidth,
                                               kThumbnailWidth * full.height() / full.width()));
                image = reader.read();
            }
            // A frame that cannot be decoded keeps its place (an empty
            // stretch), so every other frame stays at its own time.
            ActivityPanel::Thumbnail thumbnail;
            thumbnail.timeMs = source.timestampMs(frame);
            thumbnail.image = std::move(image);
            thumbnails.push_back(std::move(thumbnail));
            if (!guard)
                return;
            QMetaObject::invokeMethod(
                guard.data(),
                [guard, current, generation, thumbnails] {
                    if (guard && current->load() == generation)
                        guard->m_reviewPanel->activity()->setThumbnails(thumbnails);
                },
                Qt::QueuedConnection);
        }
    });
}

void ReviewPage::refreshTrackQuality()
{
    // How far each track can be trusted, before review (In frame list).
    const double threshold = detectionRun().confidence;
    m_trackQuality = aquatrack::application::assessTracks(allObservations(), threshold);
    m_insightPanel->setTrackQuality(m_trackQuality, threshold);
    refreshFrameDetail();  // the In frame list was built before the verdicts changed
    sendTrackEvidence();   // the shown fish may have been edited (or deleted)
}

void ReviewPage::forgetWatched(int first, int last)
{
    m_watched.clear(QString::fromStdString(m_videoId), first, last);
    saveWatched();
    refreshProgress();
}

void ReviewPage::saveWatched()
{
    if (!m_watched.isDirty())
        return;
    QString error;
    if (!m_watched.save(&error) && !error.isEmpty())
        aquatrack::ui::notify::warning(this, QStringLiteral("Could not save what you have watched"), error);
}

void ReviewPage::editClipComment(const QString& path)
{
    auto note = m_clipNotes.note(path);
    QInputDialog dialog(this);
    dialog.setObjectName(QStringLiteral("clipComment"));
    dialog.setWindowTitle(note.comment.isEmpty() ? QStringLiteral("Add comment") : QStringLiteral("Edit comment"));
    dialog.setLabelText(QStringLiteral("Comment on %1").arg(QFileInfo(path).fileName()));
    dialog.setOption(QInputDialog::UsePlainTextEditForTextInput);
    dialog.setTextValue(note.comment);
    dialog.setOkButtonText(QStringLiteral("Save"));
    dialog.resize(440, 240);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const bool had = !note.comment.isEmpty();
    note.comment = dialog.textValue().trimmed();
    if (note.comment == m_clipNotes.note(path).comment || !keepClipNote(path, note))
        return;
    remember(note.comment.isEmpty() ? QStringLiteral("Comment removed")
             : had                  ? QStringLiteral("Comment changed")
                                    : QStringLiteral("Comment added"),
             note.comment.isEmpty() ? QFileInfo(path).fileName()
                                    : QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), note.comment));
}

void ReviewPage::addClipTag(const QString& path)
{
    bool accepted = false;
    QString tag = QInputDialog::getText(this, QStringLiteral("New tag"),
                                        QStringLiteral("Tag for %1").arg(QFileInfo(path).fileName()),
                                        QLineEdit::Normal, QString(), &accepted)
                      .simplified()
                      .left(40);
    if (!accepted || tag.isEmpty())
        return;
    // The spelling already in use, so one tag does not become two.
    for (const auto& known : m_clipNotes.tags())
        if (known.compare(tag, Qt::CaseInsensitive) == 0)
            tag = known;
    setClipTag(path, tag, true);
}

void ReviewPage::setClipTag(const QString& path, const QString& tag, bool on)
{
    auto note = m_clipNotes.note(path);
    if (note.tags.contains(tag, Qt::CaseInsensitive) == on)
        return;
    if (on)
        note.tags << tag;
    else
        note.tags.removeIf([&](const QString& held) { return held.compare(tag, Qt::CaseInsensitive) == 0; });
    if (keepClipNote(path, note))
        remember(on ? QStringLiteral("Tag added") : QStringLiteral("Tag removed"),
                 QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), tag));
}

bool ReviewPage::keepClipNote(const QString& path, const aquatrack::application::ClipNote& note)
{
    QString error;
    const bool kept = m_clipNotes.set(path, note, &error);
    if (!kept)
        aquatrack::ui::notify::warning(this, QStringLiteral("Could not save the comment or tag"), error);
    const auto now = m_clipNotes.note(path);
    m_surveyPanel->setNote(path, now.comment, now.tags);
    refreshTagChoices();
    return kept;
}

void ReviewPage::refreshTagChoices()
{
    QStringList choices{QStringLiteral("Look again"), QStringLiteral("No fish"), QStringLiteral("Poor visibility"),
                        QStringLiteral("Good example")};
    for (const auto& tag : m_clipNotes.tags())
        if (!choices.contains(tag, Qt::CaseInsensitive))
            choices << tag;
    m_surveyPanel->setTagChoices(choices);
}

void ReviewPage::copyClipNotes(const QString& from, const QString& to)
{
    if (const auto note = m_clipNotes.note(from); !note.isEmpty())
        keepClipNote(to, note);
}

void ReviewPage::moveWatched(const QString& fromId, const QString& toId, const std::function<int(int)>& place)
{
    m_watched.move(fromId, toId, place);
    saveWatched();
}

void ReviewPage::markPartReviewed(int first, int last, const QString& name)
{
    if (!m_annotationController || !m_annotationController->hasSession())
        return;
    const auto filters = m_surveyPanel->filters();
    int boxes = 0;
    int hidden = 0;
    for (const auto& item : allObservations()) {
        if (item.frameIndex < first || item.frameIndex > last || item.humanVerified)
            continue;
        ++boxes;
        hidden += !filters.showDetections || filters.speciesClassId >= 0 || double(item.confidence) < filters.minConfidence;
    }
    const QLocale locale = QLocale::system();
    const QString where = name.isEmpty() ? QStringLiteral("this video") : name;
    if (hidden > 0) {
        // Nobody can vouch for a box they were not shown.
        m_surveyPanel->showEveryBox();
        aquatrack::ui::notify::information(
            this, QStringLiteral("Check the hidden boxes first"),
            QStringLiteral("The Display filters were hiding some of the boxes in %1. They are shown now: "
                           "look through it again, then choose Mark as checked.")
                .arg(where));
        return;
    }
    if (boxes == 0 || !m_annotationController->verifyFrames(first, last))
        return;
    const QString batch = boxes == 1 ? QStringLiteral("1 box") : QStringLiteral("%1 boxes").arg(locale.toString(boxes));
    m_reviewPanel->activityLog()->append(QStringLiteral("Marked %1 as checked (%2)").arg(where, batch), LogView::Kind::Success);
    remember(QStringLiteral("Clip marked as checked"), QStringLiteral("%1, %2").arg(where, batch));
    annotationsEdited(Edited::VerdictsOnly);
    offerUndo(QStringLiteral("%1 is checked").arg(where.left(1).toUpper() + where.mid(1)),
              QStringLiteral("%1 counted as reviewed by you.").arg(batch));
}

void ReviewPage::refreshProgress()
{
    const auto& all = allObservations();
    QVector<aquatrack::ui::FrameReview> frames(std::max(0, m_sequenceFrames));
    for (const auto& item : all)
        if (item.frameIndex >= 1 && item.frameIndex <= frames.size()) {
            auto& frame = frames[item.frameIndex - 1];
            ++frame.boxes;
            frame.left += !item.humanVerified;
        }
    if (m_repository && !m_videoId.empty())
        for (const auto number : m_repository->completeFrames(m_videoId))
            if (number >= 1 && number <= frames.size())
                frames[number - 1].complete = true;
    for (qsizetype at = 0; at < frames.size(); ++at)
        frames[at].watched = m_watched.contains(QString::fromStdString(m_videoId), int(at) + 1);
    QVector<aquatrack::ui::ReviewPart> parts;
    for (const auto& clip : m_controller->source().clips())
        parts.push_back({QFileInfo(clip.path).completeBaseName(), clip.firstFrame, m_sequenceFrames});
    for (qsizetype index = 1; index < parts.size(); ++index)
        parts[index - 1].last = parts[index].first - 1;
    if (parts.isEmpty())
        parts.push_back({QString(), 1, m_sequenceFrames});
    m_reviewPanel->setReviewLine(frames, parts);
    if (all.empty())
        return;
    const auto verified = std::count_if(all.begin(), all.end(), [](const auto& item) { return item.humanVerified; });
    m_insightPanel->setUncheckedBoxes(int(all.size()) - int(verified));
    m_totals.verified = int(verified);
    m_surveyPanel->setTotals(m_totals);
}

void ReviewPage::rebuildAnalytics()
{
    m_analyticsLater->stop();
    const auto& all = allObservations();
    if (all.empty()) {
        m_idSwitches.clear();
        m_reviewPanel->clearAnalytics();
        m_reviewPanel->timeline()->setLanes({});
        m_reviewPanel->timeline()->setMarkers({});
        m_reviewPanel->timeline()->setLinks({});
        m_insightPanel->setUncheckedBoxes(0);
        m_insightPanel->setIdSwitches({});
        m_insightPanel->setDuplicates({});
        m_trackQuality.clear();
        m_insightPanel->setTrackQuality({}, 0.0);
        m_insightPanel->setTrackEvidence(0, {});
        m_surveyPanel->setSpecies({});
        m_surveyPanel->setTotals({});
        refreshProgress();  // the line along the timelines
        return;
    }

    // These only read the boxes, so they run at the same time: one after the
    // other they take over a second on a large sequence.
    auto spansReady = std::async(std::launch::async, [&all] { return analytics::trackSpans(all); });
    auto peakReady = std::async(std::launch::async, [&all] { return analytics::peakConcurrentTracks(all); });
    auto switchesReady = std::async(std::launch::async, [&all] { return analytics::idSwitchCandidates(all); });
    auto duplicatesReady = std::async(std::launch::async, [&all, &answers = m_duplicateAnswers] {
        return aquatrack::application::findDuplicateTracks(all, answers);
    });
    refreshTrackQuality();

    const auto summary = analytics::summarize(all);
    const auto spans = spansReady.get();
    const auto peak = peakReady.get();

    // Aim for roughly forty bins across the sequence, whatever its length.
    const auto sequenceMs = timestampFor(m_sequenceFrames);
    const auto binWidth = std::max<domain::TimestampMs>(1, sequenceMs / 40);
    m_idSwitches = switchesReady.get();
    auto duplicates = duplicatesReady.get();
    const auto events = analytics::notableEvents(all, binWidth, &m_idSwitches);


    // ---- Fish activity: per second, distinct tracks and detections ------
    {
        const int seconds = int(std::max<qint64>(1, (timestampFor(m_sequenceFrames) + 999) / 1000));
        QVector<int> detections(seconds, 0);
        std::vector<std::vector<domain::LocalTrackId>> tracksIn(static_cast<std::size_t>(seconds));
        for (const auto& observation : all) {
            const int second = int(std::clamp<qint64>(observation.timestampMs / 1000, 0, seconds - 1));
            ++detections[second];
            tracksIn[std::size_t(second)].push_back(observation.localTrackId);
        }
        QVector<int> tracks(seconds, 0);
        for (int second = 0; second < seconds; ++second) {
            auto& ids = tracksIn[std::size_t(second)];
            std::sort(ids.begin(), ids.end());
            tracks[second] = int(std::unique(ids.begin(), ids.end()) - ids.begin());
        }
        m_reviewPanel->activity()->setActivity(tracks, detections, int(summary.uniqueLocalTracks));
    }
    m_reviewPanel->setEventsTable(events);

    // ---- Track lanes -------------------------------------------------
    // One lane per track: the runs of consecutive frames it was observed
    // in. A break between runs is a frame where the tracker lost it.
    std::map<domain::LocalTrackId, std::vector<std::int64_t>> framesByTrack;
    for (const auto& observation : all)
        framesByTrack[observation.localTrackId].push_back(observation.frameIndex);
    std::map<domain::LocalTrackId, std::string> speciesByTrack;
    for (const auto& span : spans)
        speciesByTrack[span.trackId] = span.className;
    QVector<aquatrack::ui::TrackLanes::Lane> lanes;
    lanes.reserve(int(framesByTrack.size()));
    for (auto& [trackId, frames] : framesByTrack) {
        aquatrack::ui::TrackLanes::Lane lane;
        lane.trackId = int(trackId);
        lane.species = QString::fromStdString(speciesByTrack[trackId]);
        lane.color = aquatrack::ui::trackColor(int(trackId));
        lane.observations = int(frames.size());
        std::sort(frames.begin(), frames.end());
        frames.erase(std::unique(frames.begin(), frames.end()), frames.end());
        for (std::size_t index = 0; index < frames.size(); ++index) {
            const int frame = int(frames[index]);
            if (lane.segments.isEmpty() || frame != lane.segments.last().second + 1)
                lane.segments.push_back({frame, frame});
            else
                lane.segments.last().second = frame;
        }
        lanes.push_back(std::move(lane));
    }
    m_reviewPanel->timeline()->setLanes(std::move(lanes));

    // Likely identity switches, linked from the track that ends to the one
    // that starts.
    std::map<domain::LocalTrackId, const analytics::TrackSpan*> spanByTrack;
    for (const auto& span : spans)
        spanByTrack[span.trackId] = &span;
    QVector<aquatrack::ui::TrackLanes::Link> links;
    for (const auto& candidate : m_idSwitches) {
        const auto ending = spanByTrack.find(candidate.endingTrack);
        const auto starting = spanByTrack.find(candidate.startingTrack);
        if (ending == spanByTrack.end() || starting == spanByTrack.end())
            continue;
        links.push_back({int(candidate.endingTrack), int(candidate.startingTrack),
                         int(ending->second->lastFrame), int(starting->second->firstFrame)});
    }
    m_reviewPanel->timeline()->setLinks(std::move(links));

    // Derived events, as pins for moments and bands for intervals. Events
    // with no position in time (totals such as "N very short tracks") are
    // summarised in the right rail instead of being pinned at zero.
    QVector<aquatrack::ui::TrackLanes::Marker> markers;
    for (const auto& event : events) {
        if (event.atMs == 0 && event.untilMs == 0)
            continue;
        aquatrack::ui::TrackLanes::Marker marker;
        marker.startFrame = frameForTimestamp(event.atMs);
        marker.endFrame = frameForTimestamp(std::max(event.atMs, event.untilMs));
        marker.color = event.severity == analytics::EventSeverity::Alert     ? aquatrack::ui::palette::Danger
                       : event.severity == analytics::EventSeverity::Warning ? aquatrack::ui::palette::Warning
                                                                             : aquatrack::ui::palette::Accent;
        marker.label = QString::fromStdString(event.description);
        markers.push_back(std::move(marker));
    }
    m_reviewPanel->timeline()->setMarkers(std::move(markers));

    m_insightPanel->setIdSwitches(m_idSwitches);
    m_insightPanel->setDuplicates(std::move(duplicates));

    // Species present, for the left-rail filter.
    QVector<QPair<int, QString>> species;
    std::set<int> seen;
    for (const auto& [name, count] : summary.observationsByClass) {
        const QString label = QString::fromStdString(name);
        const int classId = classIdForName(label);
        if (seen.insert(classId).second)
            species.push_back({classId, label});
    }
    m_surveyPanel->setSpecies(species);
    SurveyPanel::Totals totals;
    totals.annotations = int(summary.totalObservations);
    totals.tracks = int(summary.uniqueLocalTracks);
    totals.peakInFrame = int(peak);
    totals.species = int(summary.observationsByClass.size());
    totals.events = int(events.size());
    std::size_t mostObserved = 0;
    for (const auto& [name, count] : summary.observationsByClass)
        if (count > mostObserved) {
            mostObserved = count;
            totals.dominantSpecies = QString::fromStdString(name);
        }
    m_totals = totals;
    refreshProgress();  // the checked counts, and shows them
}

// ---- Import and detection ---------------------------------------------

void ReviewPage::chooseAnnotationFile()
{
    if (!m_controller->isLoaded())
        return;
    if (!m_annotationController) {
        aquatrack::ui::notify::information(this, QStringLiteral("Import annotations"),
                                 QStringLiteral("Create or open a project first: imported "
                                                "annotations are saved in it."));
        return;
    }
    const QString start = m_annotationsFolder.isEmpty()
                              ? QFileInfo(m_controller->source().path()).absolutePath()
                              : m_annotationsFolder;
    const QString file = QFileDialog::getOpenFileName(
        this, QStringLiteral("Import annotations for %1").arg(m_controller->source().name()), start,
        aquatrack::application::AnnotationImporter::fileDialogFilter());
    if (!file.isEmpty())
        importAnnotations(file);
}

bool ReviewPage::importAnnotations(const QString& file)
{
    const auto& source = m_controller->source();
    aquatrack::application::AnnotationImport imported;
    QString error;
    if (!aquatrack::application::AnnotationImporter::read(file, source, imported, &error)) {
        aquatrack::ui::notify::warning(this, QStringLiteral("Could not import annotations"), error);
        return false;
    }
    const QLocale locale = QLocale::system();
    QString what = QStringLiteral("%1 boxes in %2 tracks from %3 (%4)")
                       .arg(locale.toString(qlonglong(imported.observations.size())),
                            locale.toString(imported.tracks), QFileInfo(file).fileName(),
                            imported.format);
    const std::size_t count = imported.observations.size();
    if (!replaceObservations(source, std::move(imported.observations), what))
        return false;
    // The boxes now come from the file, not from a detector.
    if (m_repository) {
        std::string message;
        if (m_repository->setDetector(source.name().toStdString(), std::nullopt, message))
            refreshHeader();
    }
    remember(QStringLiteral("Annotations imported"), what);
    QString note;
    if (imported.outOfRange > 0)
        note += QStringLiteral(" %1 rows were for frames past the end of the media and were left out.")
                    .arg(locale.toString(imported.outOfRange));
    if (imported.skipped > 0)
        note += QStringLiteral(" %1 rows had no usable box.").arg(locale.toString(imported.skipped));
    if (!note.isEmpty())
        aquatrack::ui::notify::information(this, QStringLiteral("Annotations imported"),
                                 QStringLiteral("Imported %1 boxes.%2")
                                     .arg(locale.toString(qlonglong(count)), note));
    return true;
}

bool ReviewPage::replaceObservations(const media::MediaSource& media,
                                     std::vector<domain::Observation> observations,
                                     const QString& what, bool askFirst, bool keepMarks)
{
    if (!m_repository || !m_annotationController)
        return false;
    const std::string videoId = media.name().toStdString();
    const bool onScreen = videoId == m_videoId && m_controller->isLoaded();
    if (onScreen && !maybeSaveAnnotations())
        return false;

    const std::size_t existing = onScreen ? allObservations().size()
                                          : m_repository->observationsForVideo(videoId).size();
    if (askFirst && existing > 0) {
        const auto answer = QMessageBox::question(
            this, QStringLiteral("Replace annotations?"),
            QStringLiteral("%1 already has %2 annotations. Replace them with %3?\n\n"
                           "The current annotations cannot be recovered afterwards; export them "
                           "first if you may need them.")
                .arg(media.name(), QLocale::system().toString(qlonglong(existing)), what),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer != QMessageBox::Yes)
            return false;
    }
    std::string message;
    m_savePoint.keep();
    if (!m_repository->replaceObservationsForVideo(videoId, observations, message)) {
        aquatrack::ui::notify::warning(this, QStringLiteral("Could not save annotations"),
                             QString::fromStdString(message));
        return false;
    }
    // New boxes: frames checked against the old ones are no longer known to
    // be complete, unless they were left as they are.
    if (!keepMarks) {
        if (onScreen)
            syncTraining(m_repository->completeFrames(videoId));
        (void)m_repository->clearCompleteFrames(videoId, message);
        m_watched.clear(QString::fromStdString(videoId));
    }
    if (videoId == m_reuseVideoId) {  // it has its own analysis now
        m_reuseOffer.reset();
        m_reviewPanel->setReuseOffer(QString());
    }
    if (onScreen) {
        startAnnotationSession();
        annotationsEdited();
        refreshHistoryState();
    } else {
        emit observationsChanged();
    }
    return true;
}

void ReviewPage::startAnalysis(aquatrack::application::AnalysisRequest request)
{
    if (m_analysis->isRunning() || !m_controller->isLoaded())
        return;
    m_analysisMedia = m_controller->source();
    m_analysisModelId = request.modelId;
    m_analysisModelName = request.modelName;
    m_analysisTracker = request.tracker;
    m_analysisConfidence = request.confidence;
    m_analysisClip = request.clip;
    request.source = m_analysisMedia.path();
    if (request.output.isEmpty()) {
        const QString folder = m_annotationsFolder.isEmpty() ? QDir::tempPath() : m_annotationsFolder;
        QDir().mkpath(folder);
        request.output = QDir(folder).filePath(
            QStringLiteral("%1.detections.json")
                .arg(aquatrack::application::ProjectLayout::folderNameFor(m_analysisMedia.name())));
    }
    m_insightPanel->detectorBar()->setAnalysisRunning(true);
    m_analysis->start(request);
}

bool ReviewPage::isAnalysisRunning() const
{
    return m_analysis->isRunning();
}

void ReviewPage::cancelAnalysis()
{
    m_analysis->cancel();
}

void ReviewPage::analysisFinished(const QString& resultsPath)
{
    m_insightPanel->detectorBar()->setAnalysisRunning(false);
    emit activityChanged(QString());
    aquatrack::application::AnalysisResult result;
    QString error;
    if (!aquatrack::application::AnalysisRunner::readResults(resultsPath, m_analysisMedia, result,
                                                             &error)) {
        aquatrack::ui::notify::warning(this, QStringLiteral("Could not load detections"), error);
        return;
    }
    if (!result.warnings.isEmpty())
        aquatrack::ui::notify::warning(this, QStringLiteral("Not all of the video was analysed"),
                             result.warnings.join(QStringLiteral("\n\n")));
    const QLocale locale = QLocale::system();
    const QString what = QStringLiteral("%1 detections in %2 tracks from %3")
                             .arg(locale.toString(qlonglong(result.observations.size())),
                                  locale.toString(result.tracks), result.modelName);
    if (result.observations.empty()) {
        aquatrack::ui::notify::warning(
            this, QStringLiteral("No fish detected"),
            QStringLiteral("%1 found nothing above the confidence threshold in %2. Try a lower "
                           "Detection confidence in Settings, or a model trained on similar footage.")
                .arg(result.modelName, m_analysisMedia.name()));
        return;
    }
    applyDetections(m_analysisMedia, std::move(result.observations), what);
}

bool ReviewPage::applyDetections(const media::MediaSource& media,
                                 std::vector<domain::Observation> detections, const QString& what)
{
    if (!m_repository || !m_annotationController)
        return false;
    const std::string videoId = media.name().toStdString();
    const bool onScreen = videoId == m_videoId && m_controller->isLoaded();
    if (onScreen && !maybeSaveAnnotations())
        return false;
    const std::vector<domain::Observation> existing =
        onScreen ? allObservations() : m_repository->observationsForVideo(videoId);
    const auto verified = std::count_if(existing.begin(), existing.end(),
                                        [](const auto& item) { return item.humanVerified; });

    const QLocale locale = QLocale::system();
    bool applied = false;
    QString note;
    aquatrack::application::MergeScope scope;
    scope.completeFrames = m_repository->completeFrames(videoId);
    const bool oneClip = m_analysisClip > 0 && m_analysisClip <= media.clips().size();
    if (oneClip) {
        const auto& clip = media.clips().at(m_analysisClip - 1);
        scope.firstFrame = clip.firstFrame;
        scope.lastFrame = clip.lastFrame();
    }
    const auto keepReviewed = [&] {
        auto merge = aquatrack::application::mergeDetections(existing, std::move(detections), scope);
        note = QStringLiteral("Kept %1 checked boxes, added %2 new ones")
                   .arg(locale.toString(merge.keptVerified), locale.toString(merge.added));
        if (merge.duplicates > 0)
            note += QStringLiteral(", skipped %1 already checked").arg(locale.toString(merge.duplicates));
        if (merge.continuedTracks > 0)
            note += QStringLiteral(" (%1 tracks continue a checked fish)")
                        .arg(locale.toString(merge.continuedTracks));
        if (!replaceObservations(media, std::move(merge.observations), what, false, true))
            return false;
        // Nobody has seen the new boxes yet.
        if (scope.lastFrame > 0)
            m_watched.clear(media.name(), int(scope.firstFrame), int(scope.lastFrame));
        else
            m_watched.clear(media.name());
        saveWatched();
        if (onScreen)
            refreshProgress();
        return true;
    };
    if (oneClip) {
        // The question before the run said what is kept.
        applied = keepReviewed();
    } else if (verified == 0 && scope.completeFrames.empty()) {
        // Nothing reviewed to lose: the usual replace (asks if boxes exist).
        applied = replaceObservations(media, std::move(detections), what);
    } else {
        // Review work is at stake: keeping it is the default.
        const auto unverified = qlonglong(existing.size()) - qlonglong(verified);
        QMessageBox box(QMessageBox::Question, QStringLiteral("Keep your verified boxes?"),
                        QStringLiteral("%1 has %2 boxes you verified and %3 unverified model boxes.")
                            .arg(media.name(), locale.toString(qlonglong(verified)),
                                 locale.toString(unverified)),
                        QMessageBox::NoButton, this);
        box.setInformativeText(
            QStringLiteral("Keep the verified boxes and replace only the unverified ones with %1? "
                           "New detections that overlap a verified box are skipped, and a track "
                           "that follows a verified fish keeps its ID. Frames marked complete are "
                           "left as they are.\n\n"
                           "Replacing everything discards your review of this media, including its "
                           "complete frames.")
                .arg(what));
        auto* keep = box.addButton(QStringLiteral("Keep verified, replace the rest"),
                                   QMessageBox::AcceptRole);
        auto* everything = box.addButton(QStringLiteral("Replace everything"),
                                         QMessageBox::DestructiveRole);
        box.addButton(QMessageBox::Cancel);
        box.setDefaultButton(keep);
        box.exec();
        if (box.clickedButton() == keep) {
            applied = keepReviewed();
        } else if (box.clickedButton() == everything) {
            applied = replaceObservations(media, std::move(detections), what, false);
        }
    }
    if (!applied)
        return false;

    std::string message;
    const aquatrack::data::DetectorRun run{m_analysisModelId.toStdString(),
                                           m_analysisModelName.toStdString(),
                                           QDateTime::currentMSecsSinceEpoch(),
                                           m_analysisTracker.toStdString(), m_analysisConfidence};
    // One video of many: the rest still comes from the run recorded before.
    if ((oneClip && m_repository->detectorFor(videoId)) || m_repository->setDetector(videoId, run, message)) {
        if (onScreen)
            refreshHeader();
        emit observationsChanged();
    }
    if (note.isEmpty())
        note = QStringLiteral("Loaded %1").arg(what);
    if (m_history) {
        QString settings = aquatrack::application::trackerDisplayName(m_analysisTracker);
        settings += QStringLiteral(", threshold %1").arg(m_analysisConfidence, 0, 'f', 2);
        m_history->record(QStringLiteral("Detection run"), media.name(),
                          QStringLiteral("%1%2 (%3). %4")
                              .arg(what,
                                   oneClip ? QStringLiteral(" in ") +
                                                 QFileInfo(media.clips().at(m_analysisClip - 1).path).completeBaseName()
                                           : QString(),
                                   settings, note));
    }
    aquatrack::ui::notify::success(this, QStringLiteral("Detection finished"), note + QLatin1Char('.'));
    m_reviewPanel->activityLog()->append(note, LogView::Kind::Success);
    emit statusMessage(note);
    return true;
}

QRect ReviewPage::areaToShow(const QImage& image, int frame)
{
    const auto& source = m_controller->source();
    if (image.isNull() || source.kind() == media::MediaKind::ImageSequence)
        return {};
    const QSize decoded = image.size();
    const QSize full = source.frameSizeAt(frame).isValid() ? source.frameSizeAt(frame) : decoded;
    QRect& known = m_pictureAreas[source.clips().isEmpty() ? 0 : source.clipIndexForFrame(frame)];
    const QRect whole(QPoint(0, 0), full);
    if (known == whole)
        return {};
    QRect area = media::pictureArea(image, full);
    if (area.isEmpty())
        return known;  // too dark to tell: as before
    // Every box can be seen, wherever it is.
    for (const auto& annotation : m_annotations)
        if (!area.contains(annotation.box.center().toPoint()))
            area |= annotation.box.toAlignedRect() & whole;
    known |= area;
    return known;
}

void ReviewPage::fitColumns()
{
    constexpr int kLeft = 248, kLeftMost = 460;
    constexpr int kRight = 344, kRightMost = 640;
    constexpr int kCentre = 840;  // the controls under the picture in full
    const auto margins = layout()->contentsMargins();
    const int centre = width() - margins.left() - margins.right() - 2 * 12 - kLeft - kRight;
    const int picture = m_reviewPanel->widthForPicture();
    const int spare = picture > 0 ? std::max(0, centre - std::max(picture, kCentre)) : 0;
    int left = std::min(spare * 2 / 5, kLeftMost - kLeft);
    const int right = std::min(spare - left, kRightMost - kRight);
    left = std::min(spare - right, kLeftMost - kLeft);
    m_surveyPanel->setFixedWidth(kLeft + left);
    m_insightPanel->setFixedWidth(kRight + right);
}

void ReviewPage::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    fitColumns();
}

ReviewPanel::PanelHeights ReviewPage::panelHeights() const
{
    return m_reviewPanel->panelHeights();
}

void ReviewPage::setPanelHeights(ReviewPanel::PanelHeights heights)
{
    m_reviewPanel->setPanelHeights(heights);
}

QString ReviewPage::playbackResolution() const
{
    const double scale = m_controller->playbackScale();
    return scale >= 1.0 ? QStringLiteral("full") : scale >= 0.5 ? QStringLiteral("half") : QStringLiteral("quarter");
}

void ReviewPage::setPlaybackResolution(const QString& id)
{
    m_controller->setPlaybackScale(id == QLatin1String("half")      ? 0.5
                                   : id == QLatin1String("quarter") ? 0.25
                                                                    : 1.0);
    m_reviewPanel->setPlaybackResolution(playbackResolution());
}

QStringList ReviewPage::sectionOrder() const
{
    return m_surveyPanel->sectionOrder() + m_insightPanel->sectionOrder();
}

void ReviewPage::setSectionOrder(const QStringList& ids)
{
    m_surveyPanel->setSectionOrder(ids);
    m_insightPanel->setSectionOrder(ids);
}

QStringList ReviewPage::foldedSections() const
{
    return m_surveyPanel->foldedSections() + m_reviewPanel->foldedPanels();
}

void ReviewPage::setFoldedSections(const QStringList& ids)
{
    m_surveyPanel->setFoldedSections(ids);
    m_reviewPanel->setFoldedPanels(ids);
}

void ReviewPage::logStatus(const QString& message)
{
    if (message.trimmed().isEmpty())
        return;
    // Status lines are the app's own account; failures read as problems.
    const QString lower = message.toLower();
    const bool problem = lower.contains(QLatin1String("could not")) ||
                         lower.contains(QLatin1String("failed")) ||
                         lower.contains(QLatin1String("error"));
    const bool caution = lower.contains(QLatin1String("warning")) ||
                         lower.contains(QLatin1String("missing")) ||
                         lower.contains(QLatin1String("not found"));
    m_reviewPanel->activityLog()->append(message, problem   ? LogView::Kind::Error
                                                  : caution ? LogView::Kind::Warning
                                                            : LogView::Kind::Info);
}

void ReviewPage::setDetectorChoices(const QVector<DetectorBar::DetectorOption>& options,
                                    const QString& current, bool forProject)
{
    m_insightPanel->detectorBar()->setDetectorChoices(options, current, forProject);
}
