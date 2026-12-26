#pragma once

#include "ui/review/left/SurveyPanel.h"
#include "analytics/SurveyAnalytics.h"
#include "application/SavePoint.h"
#include "application/DuplicateTracks.h"
#include "application/WatchedFrames.h"
#include "application/ClipNotes.h"
#include "application/ProjectHistory.h"
#include "application/AnalysisRunner.h"
#include "application/FootageReuse.h"
#include "application/TrackQuality.h"
#include "data/BrackishMotSequence.h"
#include "data/media/MediaSource.h"
#include "domain/ScientificTypes.h"
#include "ui/review/center/ReviewPanel.h"
#include "ui/review/right/DetectorBar.h"

#include <QHash>
#include <QImage>
#include <QThreadPool>
#include <QVector>
#include <QWidget>

#include <atomic>
#include <memory>
#include <optional>
#include <functional>
#include <set>
#include <vector>

class InsightPanel;
class QTimer;
class ReviewPanel;

namespace aquatrack::application {
struct TrainingExportPlan;
class AnnotationController;
class ExportController;
class ReviewController;
}
namespace aquatrack::data {
class JsonObservationRepository;
struct DetectorRun;
}

class ReviewPage final : public QWidget {
    Q_OBJECT

public:
    explicit ReviewPage(QWidget* parent = nullptr);
    ~ReviewPage() override;

    // Opens an image sequence, video file or video sequence. Returns false
    // when the reviewer cancels at the unsaved-edits prompt or the media
    // cannot be opened (the error has then been shown); the media already on
    // screen stays.
    bool loadSequence(const QString& path);
    // Switches the durable store. A sequence that is already open is
    // re-attached to the new store rather than left without a session.
    bool setObservationStore(const QString& path, QString* error = nullptr);
    [[nodiscard]] std::vector<aquatrack::domain::Observation> observations() const;
    // Without copying them: this is asked on every frame of playback.
    [[nodiscard]] bool hasObservations() const { return !allObservations().empty(); }
    [[nodiscard]] QString mediaId() const { return QString::fromStdString(m_videoId); }
    // Path of the sequence or video on screen; empty until one has loaded.
    [[nodiscard]] QString sequenceDirectory() const { return m_sequenceDirectory; }
    // 1-based frame on screen; 0 until the first frame has been shown.
    [[nodiscard]] int currentFrame() const { return m_currentFrame; }
    [[nodiscard]] const aquatrack::media::MediaSource& source() const;
    // Where exports and snapshots start inside the open project; empty
    // strings when no project is open.
    void setProjectFolders(const QString& exports, const QString& annotations,
                           const QString& snapshots, const QString& training);
    void setFrameCacheSize(int frames);
    // Who is checking: put on verified boxes from here on.
    void setReviewer(const QString& name);
    // Where checking, detection, imports and exports are recorded (owned by
    // the window; it follows the open project).
    void setHistory(const aquatrack::application::ProjectHistory* history) { m_history = history; }
    // The tracks of the open media, for search.
    struct TrackInfo {
        qint64 id = 0;
        QString species;
        int boxes = 0;
        QString reliability;
    };
    [[nodiscard]] QVector<TrackInfo> trackList() const;
    // Selects a track and goes to the frame it is seen best on.
    void openTrack(qint64 track);
    void goToNextUnchecked();
    // The next frame drawn on but not marked complete, going round.
    void goToNextToFinish();
    [[nodiscard]] int framesToFinish() const { return int(m_toFinish.size()); }
    // The run behind the media on screen (model, tracker, threshold); empty
    // when none was recorded.
    [[nodiscard]] aquatrack::data::DetectorRun detectionRun() const;

    // ---- Commands, for the menu bar and the command bar ------------------
    // What the commands can act on right now (enables / disables them).
    struct CommandState {
        bool mediaOpen = false;
        bool editable = false;   // a project is open: edits have somewhere to go
        int selected = 0;        // fish selected (or shown in the evidence card)
        bool boxSelected = false;  // a single box picked in the In frame list
        bool canUndo = false;
        bool canRedo = false;
        bool drawTool = false;
        int queue = 0;           // unverified tracks in the review queue
        bool unchecked = false;  // some box nobody has confirmed
        bool frameComplete = false;  // the frame on screen is marked complete
    };
    [[nodiscard]] CommandState commandState() const;
    void setDrawTool(bool draw);
    void acceptSelection();
    void rejectSelection();
    void deleteSelectedBox();
    void relabelSelectedBox();
    void splitSelectedTrackHere();
    void undoEdit();
    void redoEdit();
    void saveEdits();
    void selectAllInFrame();
    void showDuplicates();  // the Duplicates section
    void clearFishSelection();
    void stepDoubtful(int delta);
    void importAnnotationsFromFile();
    void saveSnapshot();
    // F: the frame on screen is checked - every fish boxed - so its boxes are
    // verified and it becomes training data. Again to unmark.
    void toggleFrameComplete();
    // Writes every complete frame in the project as a training set (YOLO).
    void exportForRetraining();
    // The complete frames, for retraining: how many there are and how they
    // would be divided, and the files they are in.
    [[nodiscard]] aquatrack::application::TrainingExportPlan trainingPlan() const;
    [[nodiscard]] const QStringList& projectMedia() const { return m_projectMedia; }
    [[nodiscard]] const QString& storePath() const { return m_storePath; }
    void appendLog(const QString& text, int kind);
    // For the Retrain button: how far it is, -1 while there is no telling,
    // nothing when it is not running.
    void setRetraining(std::optional<int> percent);
    // Where earlier analysis of the same footage may be: this project's media
    // items and store, other projects (their .aqp files), and the model the
    // project runs (preferred when several analysed the same footage).
    void setFootageContext(const QStringList& projectMedia, const QString& store,
                           const QStringList& otherProjects, const QString& preferredModelId);
    // Closes whatever is on screen (used when another project opens: its
    // media and annotations belong to the project that was closed).
    void closeMedia();
    // Moves the playhead (used to open a sequence at a chosen clip or frame).
    void goToFrame(int frame);
    // Re-keys stored annotations when media is renamed (for example a copy
    // into the project that had to take a "-2" name). Returns false on error.
    bool migrateAnnotations(const QString& fromId, const QString& toId, QString* error = nullptr);
    // Stored annotations of one media item (empty when it has none). Used
    // when a sequence is edited and its frames are renumbered.
    [[nodiscard]] std::vector<aquatrack::domain::Observation> storedObservations(
        const QString& videoId) const;
    // Frames of that item marked complete.
    [[nodiscard]] std::set<std::int64_t> storedCompleteFrames(const QString& videoId) const;
    // Replaces the stored annotations of `fromId` with `observations` under
    // `toId` (the same id unless the media was renamed). Close the media in
    // Review first: an open session would save over the change.
    bool replaceStoredObservations(const QString& fromId, const QString& toId,
                                   std::vector<aquatrack::domain::Observation> observations,
                                   const std::set<std::int64_t>& completeFrames,
                                   QString* error = nullptr);
    // What was watched follows the sequence's clips too: `place` gives each
    // frame's new number, 0 when it is gone.
    void moveWatched(const QString& fromId, const QString& toId, const std::function<int(int)>& place);

    // Writes what was watched now instead of in a few seconds.
    void saveWatched();
    // A copy of a video took its place in the project: its comment and tags
    // come along.
    void copyClipNotes(const QString& from, const QString& to);

    [[nodiscard]] bool hasUnsavedAnnotations() const;
    // Edits save themselves, but only count as saved once the reviewer says
    // so: until then they can all be taken back.
    [[nodiscard]] bool hasChangesToSave() const;
    [[nodiscard]] QDateTime changedSince() const;
    bool saveChanges();
    bool revertChanges(QString* error = nullptr);
    // Keeps edits from saving themselves while the reviewer is asked about them.
    void holdAutosave(bool hold);
    // Back to what was last saved.
    void discardEdits();
    // Asks to save, discard or cancel when there are unsaved annotation
    // edits. Returns true when it is safe to continue.
    bool maybeSaveAnnotations();

    // Ground truth from a MOTChallenge or COCO tracking file, for the media
    // on screen. Asks before replacing existing annotations.
    bool importAnnotations(const QString& file);
    // Runs detection + tracking over the media on screen.
    void startAnalysis(aquatrack::application::AnalysisRequest request);
    [[nodiscard]] bool isAnalysisRunning() const;
    void cancelAnalysis();
    // Heights of Fish activity and Log / Events, remembered between sessions.
    [[nodiscard]] ReviewPanel::PanelHeights panelHeights() const;
    void setPanelHeights(ReviewPanel::PanelHeights heights);
    // Sections folded to their header, left rail and centre alike
    // ("sequence", "summary", "display", "activity", "log").
    [[nodiscard]] QStringList foldedSections() const;
    void setFoldedSections(const QStringList& ids);
    // Side panel sections as the reviewer arranged them.
    [[nodiscard]] QStringList sectionOrder() const;
    void setSectionOrder(const QStringList& ids);
    // "full", "half" or "quarter": the picture's size while playing.
    [[nodiscard]] QString playbackResolution() const;
    void setPlaybackResolution(const QString& id);
    // Adds an app status message to the Review page's log.
    void logStatus(const QString& message);
    // The detectors Detect & track can use, and the one it will use.
    // `forProject`: the choice is remembered by the open project.
    void setDetectorChoices(const QVector<DetectorBar::DetectorOption>& options,
                            const QString& current, bool forProject);

signals:
    // The observation set changed: a sequence loaded, the store switched,
    // or an edit was made. Totals elsewhere should be recomputed.
    void observationsChanged();
    // Edits reached the project's store: what is counted from it has moved.
    void annotationsSaved();
    // A sequence finished loading and is now on screen.
    void sequenceOpened(QString directory);
    // The reviewer asked to detect and track; the window resolves the model.
    void analyzeRequested();
    void retrainRequested();
    // The reviewer picked a detector next to Detect & track.
    void detectorChosen(QString modelId);
    void manageModelsRequested();
    // Nothing is open and the reviewer wants to choose something.
    void openMediaRequested();
    // A short note for the status bar.
    void statusMessage(QString text);
    // Background work for the status bar's activity indicator: what is
    // running and how far (0-100, -1 unknown); empty text when nothing is.
    void activityChanged(QString text, int percent = -1);
    // commandState() may have changed (selection, edits, tool, media).
    void commandStateChanged();

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    // Width the picture cannot use goes to the panels beside it.
    void fitColumns();
    // The part of a frame to show: black bars recorded into a clip are left
    // out. By clip, and only ever growing: whatever turned out to hold
    // picture or a box stays on show.
    QRect areaToShow(const QImage& image, int frame);
    QHash<int, QRect> m_pictureAreas;
    void startAnnotationSession();
    // What an edit touched. Verdicts only say who checked a box: tracks,
    // species and timing are as before, so their charts are left alone.
    // Duplicate: boxes changed, but the next pair is waiting for an answer, so
    // the charts and totals follow once the reviewer pauses.
    enum class Edited { Boxes, VerdictsOnly, Duplicate };
    void annotationsEdited(Edited what = Edited::Boxes);
    // The answers to "are these two tracks one fish?".
    void joinDuplicate(const aquatrack::application::DuplicatePair& pair);
    void removeBothBoxes(const aquatrack::application::DuplicatePair& pair);
    void keepBothFish(const aquatrack::application::DuplicatePair& pair);
    void refreshDuplicates();
    void showDuplicate();
    void mergeTracks(qint64 endingTrack, qint64 startingTrack);
    void applyFilters();
    void displayFrame(const QImage& image, QVector<aquatrack::GroundTruth> annotations, int frame,
                      int total);
    void rebuildAnalytics();
    void refreshTrackQuality();
    void refreshProgress();
    void refreshFrameDetail();
    void refreshHistoryState();
    void refreshHeader();
    // Adds a line to the project's history, about the open media.
    void remember(const QString& action, const QString& detail) const;
    // The reviewer has looked at every box from `first` to `last`.
    void markPartReviewed(int first, int last, const QString& name);
    void forgetWatched(int first, int last);
    // Comments and tags on the videos listed on the left.
    void editClipComment(const QString& path);
    void addClipTag(const QString& path);
    void setClipTag(const QString& path, const QString& tag, bool on);
    bool keepClipNote(const QString& path, const aquatrack::application::ClipNote& note);
    void refreshTagChoices();
    // Says what was done and offers to take it back, until the next edit.
    void offerUndo(const QString& title, const QString& text);
    // Every box of the fish shown in the evidence card, to the right rail.
    void sendTrackEvidence();
    // Looks, off the UI thread, for analysis of the open media's footage in
    // other items of this project and then in recent projects; offers it.
    void searchForReusableAnalysis();
    void applyReuse();
    // Writes pending edits to the store (run by m_autosave after a pause),
    // shown in the status bar while it runs.
    void autosave();
    void writeEdits();
    // Makes `track` the selected fish everywhere: picture, list, evidence (0 clears).
    void selectFish(qint64 track);
    // Accept (verify) or reject (delete) whole tracks, as one undo step.
    void decideTracks(const QList<qint64>& tracks, bool accept);
    // Right-click on the picture: actions for the fish there (or the selection).
    void showCanvasMenu(const QPoint& globalPosition, int track);
    // A box drawn on the picture: a new fish, unless the reviewer asked to
    // continue one. Verified, since a person drew it.
    void addDrawnBox(QRectF box);
    [[nodiscard]] bool boxedHere(qint64 track) const;
    // The next box drawn is `track` again (0: a new fish).
    void continueTrack(qint64 track);
    void refreshDrawHint();
    // A box on the frame on screen was drawn, moved or deleted by hand: if it
    // was marked complete, it has to be checked again.
    void reopenFrame();
    // Keeps the training folder in step with the open media's complete
    // frames, off the UI thread; `reopened` frames lose their picture. Then
    // counts what the project has ready.
    void syncTraining(const std::set<std::int64_t>& reopened = {}, bool countOnly = false);
    void buildFilmstrip();
    void updateSequenceNavigator();
    void rebuildFrameIndex();
    void chooseAnnotationFile();
    // `askFirst`: confirm before overwriting existing annotations.
    // `keepMarks`: complete frames were not touched, so they stay complete.
    bool replaceObservations(const aquatrack::media::MediaSource& media,
                             std::vector<aquatrack::domain::Observation> observations,
                             const QString& what, bool askFirst = true, bool keepMarks = false);
    // Detector output for `media`: keeps verified boxes unless the reviewer
    // chooses to replace everything. Returns false if nothing was applied.
    bool applyDetections(const aquatrack::media::MediaSource& media,
                         std::vector<aquatrack::domain::Observation> detections,
                         const QString& what);
    // Moves the recorded detector with annotations when media is renamed.
    // Undo or redo, taking back "complete" from any frame whose boxes it changes.
    void stepHistory(bool undo);
    // The open media's complete frames; saved together with pending edits.
    bool setCompleteMarks(const std::set<std::int64_t>& frames, std::string& error);
    void analysisFinished(const QString& resultsPath);
    [[nodiscard]] const std::vector<aquatrack::domain::Observation>& allObservations() const;
    [[nodiscard]] qint64 timestampFor(int frame) const;
    [[nodiscard]] int frameForTimestamp(qint64 milliseconds) const;
    [[nodiscard]] QHash<int, QVector<QPointF>> trailsFor(int frame) const;

    aquatrack::application::ReviewController* m_controller = nullptr;
    std::unique_ptr<aquatrack::data::JsonObservationRepository> m_repository;
    // Complete frames as last saved, while unsaved edits changed them.
    std::optional<std::set<std::int64_t>> m_marksBeforeEdits;
    SurveyPanel::Totals m_totals;
    std::unique_ptr<aquatrack::application::AnnotationController> m_annotationController;
    aquatrack::application::AnalysisRunner* m_analysis = nullptr;
    aquatrack::media::MediaSource m_analysisMedia;
    QString m_analysisModelId;
    QString m_analysisModelName;
    QString m_analysisTracker;
    double m_analysisConfidence = 0.0;
    int m_analysisClip = 0;  // 1-based; 0: the whole of it
    QHash<qint64, aquatrack::application::TrackQuality> m_trackQuality;
    qint64 m_evidenceTrack = 0;  // the fish in the evidence card
    qint64 m_continueTrack = 0;  // the fish the next drawn box belongs to; 0: a new one
    std::set<std::int64_t> m_unfinished;  // frames drawn on, not yet complete
    aquatrack::application::SavePoint m_savePoint;
    std::set<std::int64_t> m_toFinish;  // drawn on, now or before, and not complete
    void refreshToFinish();

    SurveyPanel* m_surveyPanel = nullptr;
    ReviewPanel* m_reviewPanel = nullptr;
    InsightPanel* m_insightPanel = nullptr;

    QVector<aquatrack::GroundTruth> m_annotations;
    std::vector<aquatrack::domain::Observation> m_groundTruth;
    std::vector<aquatrack::domain::Observation> m_currentObservations;
    std::vector<aquatrack::analytics::IdSwitchCandidate> m_idSwitches;
    aquatrack::application::DuplicateAnswers m_duplicateAnswers;
    aquatrack::application::WatchedFrames m_watched;
    aquatrack::application::ClipNotes m_clipNotes;
    QTimer* m_watchedSave = nullptr;
    QTimer* m_analyticsLater = nullptr;
    // frame -> indices into allObservations(); rebuilt whenever it changes.
    QHash<int, QVector<int>> m_frameIndex;

    QString m_sequenceDirectory;
    QString m_exportsFolder;
    QString m_annotationsFolder;
    QString m_snapshotsFolder;
    QString m_trainingFolder;
    std::string m_videoId;
    QImage m_currentImage;
    int m_currentFrame = 0;
    int m_sequenceFrames = 0;
    int m_frameRate = 15;
    int m_imageWidth = 0;
    int m_imageHeight = 0;

    QThreadPool m_thumbnailPool;
    std::shared_ptr<std::atomic_int> m_filmstripGeneration = std::make_shared<std::atomic_int>(0);

    // ---- Reusing analysis of the same footage done elsewhere
    QStringList m_projectMedia;
    QString m_storePath;
    QStringList m_otherProjects;
    QString m_preferredModelId;
    QThreadPool m_reusePool;

    // One thread, so that saving and removing a picture happen in order.
    std::shared_ptr<std::atomic_bool> m_closing = std::make_shared<std::atomic_bool>(false);
    std::shared_ptr<std::atomic_int> m_trainingRequest = std::make_shared<std::atomic_int>(0);
    QThreadPool m_trainingPool;

    const aquatrack::application::ProjectHistory* m_history = nullptr;
    QString m_reviewer;
    int m_edits = 0;  // counts edits, so an Undo offer knows it is still the last
    QTimer* m_autosave = nullptr;
    bool m_autosaveFailed = false;
    std::shared_ptr<std::atomic_int> m_reuseGeneration = std::make_shared<std::atomic_int>(0);
    std::optional<aquatrack::application::ReusePlan> m_reuseOffer;
    std::string m_reuseVideoId;            // the media the offer is for
    std::set<std::string> m_reuseDismissed;  // not offered again this session
};
