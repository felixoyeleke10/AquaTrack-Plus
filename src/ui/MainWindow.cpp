#include "ui/MainWindow.h"

#include "application/BlindReview.h"
#include "data/observations/JsonObservationRepository.h"
#include "application/AnalysisRunner.h"
#include "application/Retraining.h"
#include "application/TrainingExport.h"
#include "ui/models/RetrainDialog.h"
#include "application/AppState.h"
#include "application/MediaImporter.h"
#include "application/ModelImporter.h"
#include "application/ProjectLayout.h"
#include "application/controllers/DatasetController.h"
#include "application/controllers/ExportController.h"
#include "application/controllers/ModelController.h"
#include "application/controllers/ProjectController.h"
#include "application/controllers/SettingsController.h"
#include "ui/AppTheme.h"
#include "ui/analytics/AnalyticsPage.h"
#include "ui/common/CommandPalette.h"
#include "ui/common/HistoryDialog.h"
#include "ui/common/Notices.h"
#include "ui/common/Widgets.h"
#include "ui/export/ReportDialog.h"
#include "application/ProjectReport.h"
#include "ui/dashboard/DashboardPage.h"
#include "ui/datasets/DatasetsPage.h"
#include "ui/datasets/ProjectFrames.h"
#include "ui/export/ExportPage.h"
#include "ui/models/ModelImportDialog.h"
#include "ui/models/ModelsPage.h"
#include "ui/navigation/AppHeader.h"
#include "ui/navigation/CommandBar.h"
#include "ui/navigation/NavigationDock.h"
#include "ui/review/ReviewPage.h"
#include "ui/settings/SettingsPage.h"
#include "ui/videos/VideosPage.h"
#include "data/media/MediaSource.h"
#include "data/media/MediaTools.h"
#include "data/media/VideoProbe.h"
#include "data/media/VideoSequenceManifest.h"
#include "application/ReviewSession.h"
#include "application/SequenceEditing.h"
#include "ui/videos/SequenceDialog.h"

#include <QCheckBox>
#include <QCollator>
#include <QRegularExpression>
#include <QDirIterator>
#include <QCloseEvent>
#include <QDateTime>
#include <QDesktopServices>
#include <QProgressDialog>
#include <QStorageInfo>
#include <QUrl>
#include <QDir>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QPushButton>
#include <QWindow>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLineEdit>
#include <QLocale>
#include <QApplication>
#include <QMessageBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QVBoxLayout>

#include <algorithm>
#include <set>
#include <utility>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#endif

using Page = aquatrack::application::AppState::Page;

namespace {
// How far inside the window edge the pointer can be and still grab it.
constexpr int kResizeMargin = 6;
}  // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent),
      m_appState(new aquatrack::application::AppState(this)),
      m_projectController(new aquatrack::application::ProjectController(this)),
      m_modelController(new aquatrack::application::ModelController(this)),
      m_settingsController(new aquatrack::application::SettingsController(
          QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) +
              QStringLiteral("/settings.json"),
          this)),
      m_datasetController(new aquatrack::application::DatasetController(this)) {
  // Widgets read the colours as they are built, so the theme comes first.
  QString unreadable;  // reported when the settings are loaded for good, below
  (void)m_settingsController->load(&unreadable);
  aquatrack::ui::applyTheme(QString::fromStdString(m_settingsController->settings().appearance.theme));
  setWindowTitle(QStringLiteral("AquaTrack+"));
  // Frameless: the app header is the title bar. The system-menu and
  // min/max hints keep the taskbar button able to minimize and restore the
  // window, which a bare frameless window on Windows cannot do.
  setWindowFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowSystemMenuHint |
                 Qt::WindowMinMaxButtonsHint);
  resize(1500, 920);
  setMinimumSize(1120, 720);
  auto *central = new QWidget(this);
  auto *layout = new QVBoxLayout(central);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);
  m_header = new AppHeader(central);
  m_pages = new QStackedWidget(central);
  m_dashboard = new DashboardPage(m_pages);
  m_videos = new VideosPage(m_pages);
  m_review = new ReviewPage(m_pages);
  m_analytics = new AnalyticsPage(m_pages);
  m_datasets = new DatasetsPage(m_pages);
  m_models = new ModelsPage(m_pages);
  m_settingsWindow = new SettingsWindow(this);
  m_settings = m_settingsWindow->page();
  m_export = new ExportPage(m_pages);
  m_pages->addWidget(m_dashboard);
  m_pages->addWidget(m_videos);
  m_pages->addWidget(m_review);
  m_pages->addWidget(m_analytics);
  m_pages->addWidget(m_datasets);
  m_pages->addWidget(m_models);
  // Settings open in their own window; this keeps the stack's indices
  // equal to AppState::Page (index 6 is never shown).
  m_pages->addWidget(new QWidget(m_pages));
  m_pages->addWidget(m_export);  // index 7: AppState::Page::Export
  layout->addWidget(m_header);
  // The current page's tools, under the title bar (see MainWindowCommands.cpp).
  m_commandBar = new CommandBar(central);
  layout->addWidget(m_commandBar);
  layout->addWidget(m_pages, 1);
  // Page navigation docks along the bottom; the title bar carries the project.
  m_dock = new NavigationDock(central);
  layout->addWidget(m_dock);
  setCentralWidget(central);
  setStyleSheet(aquatrack::ui::applicationStyleSheet());
  // Status messages show in the page bar, beside the product name, so the
  // window ends in one strip rather than a page bar over a status bar.
  connect(statusBar(), &QStatusBar::messageChanged, m_dock,
          &NavigationDock::setStatusMessage);
  // Every status message also lands in the Review page's log, so what the
  // app did stays readable after the page bar has moved on.
  connect(statusBar(), &QStatusBar::messageChanged, m_review, &ReviewPage::logStatus);
  // Saving, searching and detecting show bottom right while they run.
  auto &notices = aquatrack::ui::NoticeCenter::instance();
  connect(m_review, &ReviewPage::activityChanged, this, [this](const QString &text, int percent) {
    m_reviewActivity = text;
    m_reviewPercent = percent;
    showActivity();
  });
  m_retraining = new aquatrack::application::Retraining(this);
  connect(m_retraining, &aquatrack::application::Retraining::progress, this,
          [this](const QString &text, int percent) {
            m_retrainActivity = QStringLiteral("Retraining · %1").arg(text);
            m_retrainPercent = percent;
            m_retrainDialog->showProgress(text, percent);
            showActivity();
          });
  connect(m_retraining, &aquatrack::application::Retraining::output, m_review, &ReviewPage::appendLog);
  connect(m_retraining, &aquatrack::application::Retraining::finished, this, &MainWindow::retrained);
  connect(m_retraining, &aquatrack::application::Retraining::failed, this, [this](const QString &error) {
    m_retrainActivity.clear();
    showActivity();
    if (error == QLatin1String("Cancelled")) {
      m_retrainDialog->close();
      statusBar()->showMessage(QStringLiteral("Retraining stopped; nothing was changed"), 5000);
      return;
    }
    m_retrainDialog->showFailure(error);
    m_retrainHistory.record(QStringLiteral("Retraining failed"), {}, error);
    if (!m_retrainDialog->isVisible())
      aquatrack::ui::notify::warning(this, QStringLiteral("Retraining did not finish"), error);
  });
  // Messages that need no answer appear bottom right and stay listed behind
  // the bell; whatever is said there is also in the Review log.
  new aquatrack::ui::ToastHost(central, 56);
  m_activity = new aquatrack::ui::ActivityCentre(this);
  connect(&notices, &aquatrack::ui::NoticeCenter::posted, this,
          [this](const aquatrack::ui::Notice &notice) {
            const QString line = notice.text.isEmpty()
                                     ? notice.title
                                     : QStringLiteral("%1: %2").arg(notice.title, notice.text.simplified());
            if (notice.kind == aquatrack::ui::NoticeKind::Error ||
                notice.kind == aquatrack::ui::NoticeKind::Warning) {
              m_review->logStatus(line);
              if (!m_activity->isVisible())
                ++m_unreadErrors;
              refreshWarnings();
            }
          });
  m_review->setHistory(&m_history);
  statusBar()->hide();
  statusBar()->showMessage(QStringLiteral("Ready"));

  // ---- Header ---------------------------------------------------------
  connect(m_dock, &NavigationDock::pageRequested, this, [this](int page) {
    m_appState->setCurrentPage(static_cast<Page>(page));
  });
  connect(m_header, &AppHeader::settingsRequested, this, &MainWindow::openSettings);
  // The gear stays lit while the settings window is open.
  connect(m_settingsWindow, &QDialog::finished, this,
          [this] { m_header->setSettingsActive(false); });
  connect(m_header, &AppHeader::helpRequested, this, &MainWindow::showHelp);
  connect(m_header, &AppHeader::searchRequested, this, &MainWindow::showPalette);
  connect(m_header, &AppHeader::warningsRequested, this, &MainWindow::showWarnings);
  connect(m_header, &AppHeader::projectRequested, this,
          [this] { m_appState->setCurrentPage(Page::Dashboard); });

  // ---- Dashboard ------------------------------------------------------
  connect(m_dashboard, &DashboardPage::reviewRequested, this,
          [this] { m_appState->setCurrentPage(Page::Review); });
  connect(m_dashboard, &DashboardPage::mediaReviewRequested, this,
          [this](const QString &path, int frame) {
            if (reviewSequence(path) && frame > 0)
              m_review->goToFrame(frame);
          });
  connect(m_dashboard, &DashboardPage::createSequenceRequested, this,
          [this] { createVideoSequence(); });
  connect(m_dashboard, &DashboardPage::editSequenceRequested, this,
          [this](const QString &folder) { editVideoSequence(folder); });
  connect(m_dashboard, &DashboardPage::removeFromSequenceRequested, this,
          &MainWindow::editVideoSequence);
  connect(m_videos, &VideosPage::editSequenceRequested, this,
          [this](const QString &folder) { editVideoSequence(folder); });
  connect(m_dashboard, &DashboardPage::manageMediaRequested, this,
          [this] { m_appState->setCurrentPage(Page::Videos); });
  connect(m_dashboard, &DashboardPage::addVideosRequested, this, [this] {
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("Add survey videos"), QString(),
        aquatrack::media::videoFileDialogFilter());
    addProjectMedia(files);
  });
  connect(m_dashboard, &DashboardPage::exportRequested, this, [this] {
    m_appState->setCurrentPage(Page::Export);
  });
  connect(m_dashboard, &DashboardPage::saveProjectRequested, this, [this] {
    QString error;
    if (!m_projectController->saveProject(&error))
      aquatrack::ui::notify::warning(this, QStringLiteral("Could not save project"), error);
    m_review->saveEdits();
    refreshDashboard();
  });
  // From Review with nothing open: the project's videos, or a file dialog
  // when there is no project (or it has none yet).
  connect(m_review, &ReviewPage::openMediaRequested, this, [this] {
    const auto *project = m_projectController->project();
    if (project && !project->mediaPaths.empty())
      m_appState->setCurrentPage(Page::Videos);
    else
      emit m_dashboard->openSequenceRequested();
  });
  connect(m_dashboard, &DashboardPage::openSequenceRequested, this, [this] {
    // One dialog for every kind of media: pick a video, or the seqinfo.ini /
    // sequence.json that marks a sequence folder.
    QStringList patterns;
    for (const auto &extension : aquatrack::media::videoExtensions())
      patterns << QStringLiteral("*.") + extension;
    const QString chosen = QFileDialog::getOpenFileName(
        this, QStringLiteral("Open media"), QString(),
        QStringLiteral("Videos and sequences (%1 seqinfo.ini sequence.json);;%2")
            .arg(patterns.join(QLatin1Char(' ')), aquatrack::media::videoFileDialogFilter()));
    if (chosen.isEmpty())
      return;
    const QString name = QFileInfo(chosen).fileName().toLower();
    reviewSequence(name == QLatin1String("seqinfo.ini") || name == QLatin1String("sequence.json")
                       ? QFileInfo(chosen).absolutePath()
                       : chosen);
  });
  connect(m_dashboard, &DashboardPage::scanDatasetsRequested, this, [this] {
    const QString root = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Select dataset root"));
    if (!root.isEmpty())
      openDatasets(root);
  });
  connect(m_dashboard, &DashboardPage::scanModelsRequested, this, [this] {
    const QString root = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Select model registry"));
    if (!root.isEmpty())
      openRegistry(root);
  });
  connect(m_dashboard, &DashboardPage::recentProjectActivated, this,
          [this](const QString &path) {
            if (QFileInfo::exists(path))
              openProjectFile(path);
            else
              resolveMissingRecentProject(path);
          });
  connect(m_dashboard, &DashboardPage::recentProjectRemoveRequested, this,
          [this](const QString &path) {
            if (m_settingsController->forgetRecentProject(path))
              statusBar()->showMessage(QStringLiteral("Removed %1 from recent projects")
                                           .arg(QFileInfo(path).completeBaseName()),
                                       4000);
          });
  connect(m_dashboard, &DashboardPage::clearMissingRecentRequested, this, [this] {
    const int removed = m_settingsController->forgetMissingRecentProjects();
    statusBar()->showMessage(
        QStringLiteral("Removed %1 missing project(s) from the recent list").arg(removed), 4000);
  });
  connect(m_dashboard, &DashboardPage::newProjectRequested, this,
          &MainWindow::createProject);
  connect(m_dashboard, &DashboardPage::openProjectRequested, this, [this] {
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Open project"), QString(),
        QStringLiteral("AquaTrack project (*.aqp)"));
    if (!path.isEmpty())
      openProjectFile(path);
  });

  // ---- Videos ---------------------------------------------------------
  connect(m_videos, &VideosPage::addMediaRequested, this, [this] {
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("Add survey videos"), QString(),
        aquatrack::media::videoFileDialogFilter());
    addProjectMedia(files);
  });
  connect(m_videos, &VideosPage::addVideoFolderRequested, this, &MainWindow::addVideoFolder);
  connect(m_videos, &VideosPage::addSequenceRequested, this, &MainWindow::addSequenceFolder);
  connect(m_videos, &VideosPage::createSequenceRequested, this,
          [this](const QStringList &videos) { createVideoSequence(videos); });
  connect(m_videos, &VideosPage::reviewAtFrameRequested, this,
          [this](const QString &path, int frame) {
            if (reviewSequence(path))
              m_review->goToFrame(frame);
          });
  connect(m_videos, &VideosPage::analyzeRequested, this, [this](const QString &path) {
    if (reviewSequence(path))
      runAnalysis();
  });
  connect(m_dashboard, &DashboardPage::addSequenceFolderRequested, this,
          &MainWindow::addSequenceFolder);
  // The Videos page offers the same route to dataset sequences.
  connect(m_videos, &VideosPage::addFromDatasetRequested, m_dashboard,
          &DashboardPage::browseDatasetsRequested);
  connect(m_dashboard, &DashboardPage::browseDatasetsRequested, this, [this] {
    // Straight to the catalog if one is open; otherwise ask for its root.
    if (!m_datasetController->root().isEmpty()) {
      m_appState->setCurrentPage(Page::Datasets);
      return;
    }
    const QString root = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Select a folder of sequences to browse"));
    if (!root.isEmpty())
      openDatasets(root);
  });
  connect(m_dashboard, &DashboardPage::removeMediaRequested, m_videos, &VideosPage::removeMediaRequested);
  connect(m_dashboard, &DashboardPage::analyzeRequested, m_videos, &VideosPage::analyzeRequested);
  connect(m_videos, &VideosPage::removeMediaRequested, this,
          [this](const QStringList &paths) {
            QString error;
            QStringList removed;
            for (const auto &path : paths) {
              if (!m_projectController->removeMedia(path, &error)) {
                aquatrack::ui::notify::warning(this, QStringLiteral("Could not remove media"), error);
                break;
              }
              removed << path;
              m_history.record(QStringLiteral("Media removed"), QFileInfo(path).completeBaseName(), {});
            }
            if (removed.isEmpty())
              return;
            if (!m_projectController->saveProject(&error))
              aquatrack::ui::notify::warning(this, QStringLiteral("Could not save project"), error);
            refreshDashboard();
            const QString project = m_projectController->projectPath();
            aquatrack::ui::notify::offer(
                this, aquatrack::ui::NoticeKind::Success,
                removed.size() == 1
                    ? QStringLiteral("%1 removed from the project").arg(QFileInfo(removed.first()).fileName())
                    : QStringLiteral("%1 items removed from the project").arg(removed.size()),
                QStringLiteral("The files and their annotations are kept."), QStringLiteral("Undo"),
                [this, removed, project] {
                  if (!m_projectController->project() || m_projectController->projectPath() != project)
                    return;  // another project is open now
                  QString problem;
                  for (const auto &path : removed) {
                    if (!m_projectController->addMedia(path, &problem)) {
                      aquatrack::ui::notify::warning(this, QStringLiteral("Could not add media"), problem);
                      break;
                    }
                    m_history.record(QStringLiteral("Media put back"), QFileInfo(path).completeBaseName(), {});
                  }
                  if (!m_projectController->saveProject(&problem))
                    aquatrack::ui::notify::warning(this, QStringLiteral("Could not save project"), problem);
                  refreshDashboard();
                });
          });
  connect(m_videos, &VideosPage::reviewRequested, this,
          [this](const QString &path) { reviewSequence(path); });
  connect(m_videos, &VideosPage::copyIntoProjectRequested, this, [this](const QString &path) {
    if (!m_review->maybeSaveAnnotations())
      return;
    const QString before = aquatrack::media::MediaSource::reviewIdFor(path);
    const QStringList copies = copyIntoProject({path});
    if (copies.isEmpty())
      return;
    // The copy replaces the link. Annotations are stored under the media's
    // name; if the copy had to be renamed, move them to the new name.
    QString error;
    const QString after = aquatrack::media::MediaSource::reviewIdFor(copies.first());
    if (!m_review->migrateAnnotations(before, after, &error))
      aquatrack::ui::notify::warning(this, QStringLiteral("Annotations not moved"),
                           QStringLiteral("The copy is named %1 but its annotations are still "
                                          "stored under %2: %3")
                               .arg(after, before, error));
    m_projectController->removeMedia(path);
    m_projectController->addMedia(copies.first());
    // A sequence's clips are copied in the same order.
    const auto clipsOf = [](const QString &media) {
      aquatrack::media::VideoSequenceManifest sequence;
      if (!sequence.load(media))
        return QStringList{media};
      QStringList clips;
      for (const auto &clip : sequence.clips)
        clips << clip.path;
      return clips;
    };
    const QStringList from = clipsOf(path);
    const QStringList to = clipsOf(copies.first());
    for (qsizetype at = 0; at < from.size() && from.size() == to.size(); ++at)
      if (from.at(at) != to.at(at))
        m_review->copyClipNotes(from.at(at), to.at(at));
    if (!m_projectController->saveProject(&error))
      aquatrack::ui::notify::warning(this, QStringLiteral("Could not save project"), error);
    statusBar()->showMessage(
        QStringLiteral("Copied %1 into the project folder").arg(QFileInfo(path).fileName()), 5000);
  });
  connect(m_dashboard, &DashboardPage::openProjectFolderRequested, this, [this] {
    if (m_projectController->project())
      QDesktopServices::openUrl(QUrl::fromLocalFile(
          aquatrack::application::ProjectLayout(m_projectController->projectPath()).root()));
  });

  // ---- Review ---------------------------------------------------------
  // Edits, sequence loads and store switches all change the totals shown
  // on the dashboard and the analytics page.
  connect(m_review, &ReviewPage::sequenceOpened, this, &MainWindow::includeInProject);
  connect(m_review, &ReviewPage::analyzeRequested, this, &MainWindow::runAnalysis);
  connect(m_review, &ReviewPage::retrainRequested, this, &MainWindow::showRetraining);
  connect(m_review, &ReviewPage::detectorChosen, this, [this](const QString &modelId) {
    if (!chooseDetector(modelId, false))
      return;
    QString name = modelId;
    for (const auto *entry : usableDetectors())
      if (QString::fromStdString(entry->manifest.id) == modelId)
        name = QString::fromStdString(entry->manifest.displayName);
    statusBar()->showMessage(
        m_projectController->project()
            ? QStringLiteral("This project now detects with %1").arg(name)
            : QStringLiteral("Active detector set to %1").arg(name),
        5000);
  });
  connect(m_review, &ReviewPage::manageModelsRequested, this,
          [this] { m_appState->setCurrentPage(Page::Models); });
  connect(m_review, &ReviewPage::statusMessage, this,
          [this](const QString &text) { statusBar()->showMessage(text, 8000); });
  connect(m_review, &ReviewPage::annotationsSaved, m_dashboard, &DashboardPage::refreshProgress);
  connect(m_review, &ReviewPage::observationsChanged, this, [this] {
    refreshDashboard();
    m_dashboard->refreshProgress();  // a detection can finish while it is on screen
    m_datasets->projectFrames()->refresh();
    m_analyticsStale = m_exportStale = true;
    refreshVisibleResults();
  });

  // ---- Export ---------------------------------------------------------
  connect(m_export, &ExportPage::reviewRequested, this,
          [this] { m_appState->setCurrentPage(Page::Review); });
  connect(m_export, &ExportPage::reportRequested, this, [this] {
    // What is open is likely what it is about; the window offers the rest.
    showReport(m_review->hasObservations() ? m_review->source().path() : QString());
  });
  connect(m_export, &ExportPage::exported, this,
          [this](const QString &what, qint64 rows, const QString &path) {
            m_history.record(QStringLiteral("%1 exported").arg(what),
                             m_review->mediaId(),
                             QStringLiteral("%1 observations, to %2")
                                 .arg(QLocale::system().toString(rows), QDir::toNativeSeparators(path)));
            aquatrack::ui::notify::offer(
                this, aquatrack::ui::NoticeKind::Success, QStringLiteral("%1 exported").arg(what),
                QDir::toNativeSeparators(path), QStringLiteral("Open"),
                [path] { QDesktopServices::openUrl(QUrl::fromLocalFile(path)); });
          });
  connect(m_export, &ExportPage::includeUnverifiedChanged, this, [this](bool include) {
    auto updated = m_settingsController->settings();
    if (updated.exportSettings.includeUnverified == include)
      return;
    updated.exportSettings.includeUnverified = include;
    QString error;
    if (!m_settingsController->save(updated, &error))
      statusBar()->showMessage(QStringLiteral("Could not save export option: %1").arg(error),
                               5000);
  });

  // ---- Project --------------------------------------------------------
  connect(
      m_projectController,
      &aquatrack::application::ProjectController::projectChanged, this, [this] {
        const auto *project = m_projectController->project();
        const QString projectName =
            project ? QString::fromStdString(project->name) : QString();
        m_header->setProjectName(projectName);
        m_videos->setProject(project,
                             project ? aquatrack::application::ProjectLayout(
                                           m_projectController->projectPath())
                                           .root()
                                     : QString());
        applyProjectFolders();
        QStringList media;
        if (project)
          for (const auto &path : project->mediaPaths)
            media << QString::fromStdString(path);
        m_datasets->setProjectMedia(project != nullptr, media);
        m_datasets->projectFrames()->setProject(
            media, project ? m_projectController->observationStorePath() : QString(),
            project ? aquatrack::application::ProjectLayout(m_projectController->projectPath()).training()
                    : QString());
        refreshDetectorChoices();
        refreshDashboard();
        statusBar()->showMessage(
            project ? QStringLiteral("Project ready: %1")
                          .arg(QString::fromStdString(project->name))
                    : QStringLiteral("No project open"));
      });
  // Opening or creating a project switches the observation store. Media
  // edits also emit projectChanged, so this is tied to the path instead.
  connect(m_projectController,
          &aquatrack::application::ProjectController::projectChanged, this,
          [this, store = QString()]() mutable {
            if (!m_projectController->project())
              return;
            const QString path = m_projectController->observationStorePath();
            if (path == store)
              return;
            // Media on screen belongs to the project being closed: close it
            // rather than carry it (and its annotations) into this one. With
            // no project before, it is adopted by the first project opened.
            const bool switching = !store.isEmpty();
            if (switching)
              m_review->closeMedia();
            QString storageError;
            if (m_review->setObservationStore(path, &storageError)) {
              store = path;
              if (!switching)
                includeInProject(m_review->sequenceDirectory());
            } else
              aquatrack::ui::notify::warning(this,
                                   QStringLiteral("Could not open observation store"),
                                   storageError);
          });
  connect(m_projectController,
          &aquatrack::application::ProjectController::projectSaved, this,
          [this](const QString &path) {
            m_settingsController->rememberRecentProject(path);
            refreshDashboard();
          });

  // ---- Datasets -------------------------------------------------------
  connect(m_datasets, &DatasetsPage::scanRequested, this, [this] {
    const QString root = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Select dataset root"));
    if (root.isEmpty())
      return;
    m_datasets->showProjectFrames(false);
    m_datasetController->scan(root);
  });
  connect(m_datasets->projectFrames(), &ProjectFrames::openRequested, this,
          [this](const QString &path, int frame) {
            if (reviewSequence(path))
              m_review->goToFrame(frame);
          });
  connect(m_datasets->projectFrames(), &ProjectFrames::retrainRequested, this,
          [this] { emit m_review->retrainRequested(); });
  connect(m_review, &ReviewPage::annotationsSaved, m_datasets->projectFrames(), &ProjectFrames::refresh);
  connect(m_datasets, &DatasetsPage::refreshRequested, m_datasets->projectFrames(), &ProjectFrames::refresh);
  connect(m_datasets, &DatasetsPage::refreshRequested, m_datasetController,
          &aquatrack::application::DatasetController::rescan);
  connect(m_datasets, &DatasetsPage::reviewRequested, this,
          [this](const QString &path) { reviewSequence(path); });
  connect(m_datasets, &DatasetsPage::addToProjectRequested, this,
          [this](const QStringList &paths) {
            if (!m_projectController->project()) {
              const auto answer = QMessageBox::question(
                  this, QStringLiteral("Add to a project"),
                  QStringLiteral("Sequences are added to a project, and none is open. "
                                 "Create a new project for these %1 sequence(s)?")
                      .arg(paths.size()),
                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes);
              if (answer != QMessageBox::Yes)
                return;
              createProject();
              if (!m_projectController->project())
                return;  // cancelled or failed; createProject already said why
            }
            const auto before = m_projectController->project()->mediaPaths.size();
            addProjectMedia(paths);
            const auto added = m_projectController->project()->mediaPaths.size() - before;
            statusBar()->showMessage(
                QStringLiteral("Added %1 sequence(s) to %2. They are listed on the Videos page.")
                    .arg(added)
                    .arg(QString::fromStdString(m_projectController->project()->name)),
                6000);
          });
  connect(m_datasetController,
          &aquatrack::application::DatasetController::catalogChanged, this, [this] {
            m_datasets->setCatalog(m_datasetController->root(),
                                   m_datasetController->result());
            refreshDashboard();
            refreshWarnings();
          });

  // ---- Analytics ------------------------------------------------------
  connect(m_analytics, &AnalyticsPage::exportSummaryRequested, this, [this] {
    QString suggested = QStringLiteral("survey_observations.csv");
    if (m_projectController->project()) {
      const aquatrack::application::ProjectLayout layout(m_projectController->projectPath());
      if (!layout.ensure(layout.exports()).isEmpty())
        suggested = QDir(layout.exports()).filePath(suggested);
    }
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Export survey summary"), suggested,
        QStringLiteral("CSV files (*.csv)"));
    if (path.isEmpty())
      return;
    QString error;
    aquatrack::application::ExportController exporter;
    if (!exporter.exportCsv(path, m_review->observations(), &error))
      aquatrack::ui::notify::warning(this, QStringLiteral("Export failed"), error);
  });

  // ---- Models ---------------------------------------------------------
  connect(m_models, &ModelsPage::scanRequested, this, [this] {
    const QString root = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Select model registry"));
    if (!root.isEmpty())
      m_modelController->scan(root);
  });
  connect(m_models, &ModelsPage::importRunsRequested, this, [this] {
    if (!m_projectController->project()) {
      aquatrack::ui::notify::information(
          this, QStringLiteral("Open a project first"),
          QStringLiteral("Imported models are stored in the open project's models folder."));
      return;
    }
    // Start where this checkout keeps its training runs, if it can be found.
    QString python;
    QString package;
    QString runs;
    if (aquatrack::application::AnalysisRunner::locatePython(
            QString::fromStdString(m_settingsController->settings().analysis.pythonExecutable),
            &python, &package, nullptr) &&
        !package.isEmpty())
      runs = QDir(QFileInfo(package).absolutePath()).filePath(QStringLiteral("runs"));
    const QString root = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Select training runs folder"),
        QFileInfo(runs).isDir() ? runs : QString());
    if (root.isEmpty())
      return;
    const auto candidates = aquatrack::application::ModelImporter::discover(root);
    if (candidates.isEmpty()) {
      aquatrack::ui::notify::information(
          this, QStringLiteral("No trained models found"),
          QStringLiteral("No best.pt, best.onnx, best.engine or best.torchscript checkpoint "
                         "was found below %1.")
              .arg(QDir::toNativeSeparators(root)));
      return;
    }
    importModelCandidates(candidates);
  });
  connect(m_models, &ModelsPage::importWeightsRequested, this, [this] {
    if (!m_projectController->project()) {
      aquatrack::ui::notify::information(
          this, QStringLiteral("Open a project first"),
          QStringLiteral("Imported models are stored in the open project's models folder."));
      return;
    }
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("Select model weights"), QString(),
        QStringLiteral("Model weights (*.pt *.pth *.onnx *.engine *.torchscript);;"
                       "All files (*)"));
    if (files.isEmpty())
      return;
    QVector<aquatrack::application::ModelCandidate> candidates;
    candidates.reserve(files.size());
    for (const auto &file : files)
      candidates.push_back(aquatrack::application::ModelImporter::describe(file));
    importModelCandidates(std::move(candidates));
  });
  connect(m_models, &ModelsPage::datasetsRequested, this,
          [this] { m_appState->setCurrentPage(Page::Datasets); });
  connect(m_datasets, &DatasetsPage::modelsRequested, this,
          [this] { m_appState->setCurrentPage(Page::Models); });
  connect(m_models, &ModelsPage::refreshRequested, m_modelController,
          &aquatrack::application::ModelController::rescan);
  connect(m_modelController,
          &aquatrack::application::ModelController::registryChanged, this,
          [this] {
            m_models->setRegistry(m_modelController->root(),
                                  m_modelController->entries(),
                                  m_modelController->warnings());
            refreshDetectorChoices();
            refreshDashboard();
            refreshWarnings();
          });
  // Choosing a detector here is the only thing that writes settings'
  // detection.modelId; the settings page has no field for it.
  connect(m_models, &ModelsPage::activeDetectorRequested, this,
          [this](const QString &modelId) {
            // "Active" means everywhere: the app default and, so the choice
            // takes effect now, the open project's too.
            if (chooseDetector(modelId, true))
              statusBar()->showMessage(
                  QStringLiteral("Active detector set to %1").arg(modelId), 4000);
          });

  // ---- Settings -------------------------------------------------------
  connect(
      m_settingsController,
      &aquatrack::application::SettingsController::settingsChanged, this,
      [this] {
        // An open window keeps the edits in progress; only the carried
        // recent list follows.
        if (m_settingsWindow->isVisible())
          m_settings->setRecentProjects(
              m_settingsController->settings().storage.recentProjects);
        else
          m_settings->setSettings(m_settingsController->settings());
        m_review->setFrameCacheSize(m_settingsController->settings().video.frameBufferSize);
        const QString reviewer = aquatrack::application::reviewerName(
            QString::fromStdString(m_settingsController->settings().reviewer.name));
        if (reviewer != m_history.reviewer()) {
          m_history.setReviewer(reviewer);
          m_review->setReviewer(reviewer);
          m_exportStale = true;
        }
        m_export->setIncludeUnverified(
            m_settingsController->settings().exportSettings.includeUnverified);
        refreshDetectorChoices();
        refreshDashboard();
      });
  connect(m_settings, &SettingsPage::saveRequested, this, [this] {
    QString error;
    // SettingsPage starts from the settings it was last shown, so fields
    // it has no control for (recent projects, export options...) survive.
    auto updated = m_settings->settings();
    // The active model may have changed on the Models page since then.
    updated.detection.modelId = m_settingsController->settings().detection.modelId;
    updated.storage.recentProjects =
        m_settingsController->settings().storage.recentProjects;
    updated.layout = m_settingsController->settings().layout;
    if (!m_settingsController->save(updated, &error)) {
      QMessageBox::warning(m_settingsWindow->isVisible() ? static_cast<QWidget *>(m_settingsWindow)
                                                         : this,
                           QStringLiteral("Could not save settings"), error);
      return;
    }
    statusBar()->showMessage(QStringLiteral("Settings saved"), 3000);
    if (m_settingsWindow->isVisible())
      m_settingsWindow->accept();
  });
  connect(m_settings, &SettingsPage::clearRecentRequested, this, [this] {
    const auto answer = QMessageBox::question(
        m_settingsWindow, QStringLiteral("Clear recent projects?"),
        QStringLiteral("Remove every project from the dashboard's recent list? The "
                       "projects themselves are not deleted."),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (answer != QMessageBox::Yes)
      return;
    auto updated = m_settingsController->settings();
    updated.storage.recentProjects.clear();
    QString error;
    if (!m_settingsController->save(updated, &error))
      QMessageBox::warning(m_settingsWindow, QStringLiteral("Could not save settings"), error);
    else
      statusBar()->showMessage(QStringLiteral("Recent projects cleared"), 3000);
  });
  m_settings->setSettingsFile(m_settingsController->path());
  QString settingsError;
  if (!m_settingsController->load(&settingsError))
    statusBar()->showMessage(
        QStringLiteral("Settings warning: %1").arg(settingsError));
  // Panel heights and folded sections from last session; saved again when
  // the window closes.
  {
    const auto &layout = m_settingsController->settings().layout;
    QStringList folded;
    for (const auto &id : layout.foldedSections)
      folded << QString::fromStdString(id);
    QStringList sectionOrder;
    for (const auto &id : layout.sectionOrder)
      sectionOrder << QString::fromStdString(id);
    m_review->setSectionOrder(sectionOrder);
    m_review->setPlaybackResolution(
        QString::fromStdString(m_settingsController->settings().video.playbackResolution));
    ReviewPanel::PanelHeights heights{layout.reviewActivityHeight, layout.reviewLogHeight};
    // Before folding, a panel was hidden by dragging it to 0: that now
    // means folded, opening to the usual height.
    if (heights.activity == 0) {
      heights.activity = 200;
      folded << QStringLiteral("activity");
    }
    if (heights.log == 0) {
      heights.log = 200;
      folded << QStringLiteral("log");
    }
    m_review->setPanelHeights(heights);
    m_review->setFoldedSections(folded);
  }

  connect(m_appState, &aquatrack::application::AppState::currentPageChanged,
          this, [this](Page page) {
            const int index = static_cast<int>(page);
            // The dashboard's progress is read from the saved store, so
            // unsaved review edits would be missing from it: ask first
            // (Cancel stays in Review). Analytics and Export read Review's
            // live session and need no prompt.
            if (page == Page::Dashboard &&
                m_pages->currentIndex() == static_cast<int>(Page::Review) &&
                m_review->hasUnsavedAnnotations() && !m_review->maybeSaveAnnotations()) {
              m_appState->setCurrentPage(Page::Review);
              return;
            }
            // Leaving Review: remember where it stopped, before the
            // dashboard reads it.
            if (page != Page::Review) {
              recordReviewSession();
              m_review->saveWatched();
            }
            m_pages->setCurrentIndex(index);
            refreshVisibleResults();
            m_dock->setCurrentPage(index);
            showCommandsFor(index);
          });
  m_pages->setCurrentIndex(static_cast<int>(m_appState->currentPage()));
  m_dock->setCurrentPage(static_cast<int>(m_appState->currentPage()));
  buildCommands();
  showCommandsFor(static_cast<int>(m_appState->currentPage()));
  aquatrack::ui::nameControls(this);
  refreshDashboard();
  refreshWarnings();
  if (aquatrack::media::ffmpegTool(QStringLiteral("ffmpeg")).isEmpty())
    statusBar()->showMessage(aquatrack::media::ffmpegMissingMessage());
  applyNativeWindowStyle();
}

void MainWindow::applyNativeWindowStyle() {
  // Creating the native window now gives a QWindow to watch for resizing.
  winId();
  if (QWindow *handle = windowHandle())
    handle->installEventFilter(this);
#ifdef Q_OS_WIN
  // Windows 11: rounded corners and a hairline border in the theme colour,
  // so the frameless window still reads as a window against any backdrop.
  // Both attributes are ignored on older Windows, which is harmless.
  const auto hwnd = reinterpret_cast<HWND>(winId());
  constexpr DWORD kCornerPreference = 33;  // DWMWA_WINDOW_CORNER_PREFERENCE
  constexpr DWORD kBorderColor = 34;       // DWMWA_BORDER_COLOR
  const int rounded = 2;                   // DWMWCP_ROUND
  DwmSetWindowAttribute(hwnd, kCornerPreference, &rounded, sizeof(rounded));
  const QColor line = aquatrack::ui::palette::Line;
  const COLORREF border = RGB(line.red(), line.green(), line.blue());
  DwmSetWindowAttribute(hwnd, kBorderColor, &border, sizeof(border));
#endif
}

Qt::Edges MainWindow::resizeEdgesAt(const QPoint &position) const {
  if (isMaximized() || isFullScreen())
    return {};
  Qt::Edges edges;
  if (position.x() < kResizeMargin)
    edges |= Qt::LeftEdge;
  if (position.x() >= width() - kResizeMargin)
    edges |= Qt::RightEdge;
  if (position.y() < kResizeMargin)
    edges |= Qt::TopEdge;
  if (position.y() >= height() - kResizeMargin)
    edges |= Qt::BottomEdge;
  return edges;
}

void MainWindow::updateResizeCursor(Qt::Edges edges) {
  if (edges == m_resizeCursorEdges)
    return;
  Qt::CursorShape shape = Qt::ArrowCursor;
  if (edges == (Qt::LeftEdge | Qt::TopEdge) || edges == (Qt::RightEdge | Qt::BottomEdge))
    shape = Qt::SizeFDiagCursor;
  else if (edges == (Qt::RightEdge | Qt::TopEdge) || edges == (Qt::LeftEdge | Qt::BottomEdge))
    shape = Qt::SizeBDiagCursor;
  else if (edges & (Qt::LeftEdge | Qt::RightEdge))
    shape = Qt::SizeHorCursor;
  else if (edges & (Qt::TopEdge | Qt::BottomEdge))
    shape = Qt::SizeVerCursor;
  // An override cursor wins over whatever widget sits under the edge.
  if (!m_resizeCursorEdges && edges)
    QGuiApplication::setOverrideCursor(shape);
  else if (m_resizeCursorEdges && edges)
    QGuiApplication::changeOverrideCursor(shape);
  else
    QGuiApplication::restoreOverrideCursor();
  m_resizeCursorEdges = edges;
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event) {
  if (watched == windowHandle()) {
    switch (event->type()) {
    case QEvent::MouseMove: {
      const auto *mouse = static_cast<QMouseEvent *>(event);
      if (mouse->buttons() == Qt::NoButton)
        updateResizeCursor(resizeEdgesAt(mouse->position().toPoint()));
      break;
    }
    case QEvent::MouseButtonPress: {
      const auto *mouse = static_cast<QMouseEvent *>(event);
      const Qt::Edges edges = resizeEdgesAt(mouse->position().toPoint());
      if (mouse->button() == Qt::LeftButton && edges) {
        updateResizeCursor({});
        windowHandle()->startSystemResize(edges);
        return true;
      }
      break;
    }
    case QEvent::Leave:
      updateResizeCursor({});
      break;
    default:
      break;
    }
  }
  return QMainWindow::eventFilter(watched, event);
}

void MainWindow::changeEvent(QEvent *event) {
  if (event->type() == QEvent::WindowStateChange) {
    m_header->setWindowMaximized(isMaximized());
    if (isMaximized() || isFullScreen())
      updateResizeCursor({});
  }
  QMainWindow::changeEvent(event);
}

void MainWindow::closeEvent(QCloseEvent *event) {
  if (m_retraining->isRunning() &&
      QMessageBox::question(this, QStringLiteral("Stop retraining?"),
                            QStringLiteral("The detector is still being retrained. Closing AquaTrack+ stops it, and "
                                           "it has to start again from the beginning."),
                            QMessageBox::Close | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Close) {
    event->ignore();
    return;
  }
  if (m_review->isAnalysisRunning() &&
      QMessageBox::question(this, QStringLiteral("Stop detection?"),
                            QStringLiteral("Detect & track is still running. Closing AquaTrack+ stops it, and what it "
                                           "has found so far is lost."),
                            QMessageBox::Close | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Close) {
    event->ignore();
    return;
  }
  if (!saveBeforeLeaving()) {
    event->ignore();
    return;
  }
  recordReviewSession();
  rememberLayout();
  event->accept();
}

void MainWindow::rememberLayout() {
  // Saved on close, not on every drag: saving settings refreshes pages.
  const auto heights = m_review->panelHeights();
  std::vector<std::string> folded;
  for (const QString &id : m_review->foldedSections())
    folded.push_back(id.toStdString());
  std::vector<std::string> sectionOrder;
  for (const QString &id : m_review->sectionOrder())
    sectionOrder.push_back(id.toStdString());
  auto updated = m_settingsController->settings();
  if (updated.layout.reviewActivityHeight == heights.activity &&
      updated.layout.reviewLogHeight == heights.log && updated.layout.foldedSections == folded &&
      updated.layout.sectionOrder == sectionOrder &&
      updated.video.playbackResolution == m_review->playbackResolution().toStdString())
    return;
  updated.layout.reviewActivityHeight = heights.activity;
  updated.layout.reviewLogHeight = heights.log;
  updated.layout.foldedSections = folded;
  updated.layout.sectionOrder = sectionOrder;
  updated.video.playbackResolution = m_review->playbackResolution().toStdString();
  QString ignored;
  (void)m_settingsController->save(updated, &ignored);
}

bool MainWindow::reviewSequence(const QString &directory) {
  if (!m_review->loadSequence(directory))
    return false;
  m_appState->setCurrentPage(Page::Review);
  return true;
}

void MainWindow::openSequence(const QString &directory) {
  reviewSequence(directory);
}

void MainWindow::openRegistry(const QString &directory) {
  m_modelController->scan(directory);
  m_appState->setCurrentPage(Page::Models);
}

void MainWindow::importModelCandidates(
    QVector<aquatrack::application::ModelCandidate> candidates) {
  if (candidates.isEmpty() || !m_projectController->project())
    return;

  const aquatrack::application::ProjectLayout layout(m_projectController->projectPath());
  const QString destination = layout.ensure(layout.models());
  if (destination.isEmpty()) {
    aquatrack::ui::notify::warning(
        this, QStringLiteral("Could not prepare model registry"),
        QStringLiteral("Could not create %1")
            .arg(QDir::toNativeSeparators(layout.models())));
    return;
  }

  ModelImportDialog dialog(std::move(candidates), destination, this);
  if (dialog.exec() != QDialog::Accepted)
    return;

  int imported = 0;
  QStringList errors;
  for (const auto &candidate : dialog.selected()) {
    QString error;
    if (aquatrack::application::ModelImporter::import(candidate, destination, nullptr,
                                                       &error))
      ++imported;
    else
      errors << error;
  }

  // The project registry is the source of truth after an import, even if an
  // external registry had been open before.
  m_modelController->scan(destination);
  if (!errors.isEmpty()) {
    aquatrack::ui::notify::warning(
        this, QStringLiteral("Some models could not be imported"),
        errors.join(QLatin1Char('\n')));
  }
  statusBar()->showMessage(
      imported == 1 ? QStringLiteral("Imported 1 model into the project registry")
                    : QStringLiteral("Imported %1 models into the project registry").arg(imported),
      5000);
}

void MainWindow::openDatasets(const QString &directory) {
  m_datasetController->scan(directory);
  m_appState->setCurrentPage(Page::Datasets);
  m_datasets->showProjectFrames(false);
}

void MainWindow::openProject(const QString &path) { openProjectFile(path); }

bool MainWindow::saveBeforeLeaving() {
  const bool edits = m_review->hasChangesToSave();
  const bool project = m_projectController->project() && m_projectController->isDirty();
  if (!edits && !project)
    return true;
  QMessageBox box(QMessageBox::Question, QStringLiteral("Save changes?"),
                  m_projectController->project()
                      ? QStringLiteral("Save changes to %1?")
                            .arg(QString::fromStdString(m_projectController->project()->name))
                      : QStringLiteral("Save your changes?"),
                  QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, this);
  box.setObjectName(QStringLiteral("saveBeforeLeaving"));
  QStringList about;
  if (edits) {
    const QDateTime since = m_review->changedSince();
    const QString when = since.date() == QDate::currentDate()
                             ? QLocale::system().toString(since.time(), QLocale::ShortFormat)
                             : QLocale::system().toString(since, QLocale::ShortFormat);
    about << QStringLiteral("You have changed fish or frames since %1. If you don't save, all of it goes back to how "
                            "it was then.")
                 .arg(when);
  }
  if (project)
    about << QStringLiteral("Changes to the project's videos or settings are not saved yet.");
  box.setInformativeText(about.join(QStringLiteral("\n\n")));
  box.button(QMessageBox::Discard)->setText(QStringLiteral("Don't save"));
  box.setDefaultButton(QMessageBox::Save);
  box.button(QMessageBox::Save)->setProperty("role", "primary");
  box.setStyleSheet(QStringLiteral("QLabel#qt_msgbox_informativelabel { min-width: 340px; }"));
  m_review->holdAutosave(true);
  const int answer = box.exec();
  QString error;
  if (answer == QMessageBox::Discard) {
    if (!edits)
      return true;
    if (!m_review->revertChanges(&error)) {
      m_review->holdAutosave(false);
      aquatrack::ui::notify::warning(this, QStringLiteral("Could not undo your changes"),
                                     QStringLiteral("%1\n\nThey are still here.").arg(error));
      return false;
    }
    m_history.record(QStringLiteral("Changes not saved"), m_review->source().name(),
                     QStringLiteral("put back as last saved, when leaving"));
    return true;
  }
  if (answer != QMessageBox::Save || !m_review->saveChanges()) {
    m_review->holdAutosave(false);
    return false;
  }
  if (project && !m_projectController->saveProject(&error)) {
    aquatrack::ui::notify::warning(this, QStringLiteral("Could not save project"), error);
    return false;
  }
  return true;
}

bool MainWindow::openProjectFile(const QString &path) {
  if (!saveBeforeLeaving())
    return false;
  recordReviewSession();
  QString error;
  if (!m_projectController->openProject(path, &error)) {
    aquatrack::ui::notify::warning(this, QStringLiteral("Could not open project"), error);
    return false;
  }
  const QString opened = m_projectController->projectPath();
  m_settingsController->rememberRecentProject(opened);
  refreshDashboard();
  // Work done in a temporary copy is easily lost: say so, and where the
  // project itself is.
  if (const QString permanent =
          aquatrack::application::permanentCopyOf(opened, recentProjects(), QDir::tempPath());
      !permanent.isEmpty())
    aquatrack::ui::notify::offer(
        this, aquatrack::ui::NoticeKind::Warning, QStringLiteral("This is a temporary copy"),
        QStringLiteral("Windows may delete it. The project itself is in %1.")
            .arg(QDir::toNativeSeparators(QFileInfo(permanent).absolutePath())),
        QStringLiteral("Open that one"), [this, permanent] { openProjectFile(permanent); });
  return true;
}

void MainWindow::resolveMissingRecentProject(const QString &path) {
  const QFileInfo info(path);
  QMessageBox box(QMessageBox::Warning, QStringLiteral("Project not found"),
                  QStringLiteral("<b>%1</b> is no longer at<br>%2")
                      .arg(info.completeBaseName().toHtmlEscaped(),
                           QDir::toNativeSeparators(info.absolutePath()).toHtmlEscaped()),
                  QMessageBox::NoButton, this);
  box.setInformativeText(QStringLiteral(
      "If it was moved or renamed, locate the .aqp file. If its drive is not "
      "connected, connect it and try again."));
  QPushButton *locate = box.addButton(QStringLiteral("Locate..."), QMessageBox::AcceptRole);
  QPushButton *remove =
      box.addButton(QStringLiteral("Remove from list"), QMessageBox::DestructiveRole);
  box.addButton(QMessageBox::Cancel);
  box.setDefaultButton(locate);
  box.exec();
  if (box.clickedButton() == remove) {
    m_settingsController->forgetRecentProject(path);
    return;
  }
  if (box.clickedButton() != locate)
    return;
  // Start the search from the closest folder that still exists.
  QDir start = info.absoluteDir();
  while (!start.exists() && start.cdUp()) {
  }
  const QString found = QFileDialog::getOpenFileName(
      this, QStringLiteral("Locate %1").arg(info.fileName()),
      start.exists() ? start.absolutePath() : QString(),
      QStringLiteral("AquaTrack project (*.aqp)"));
  if (found.isEmpty())
    return;
  // The new location becomes the recent entry; the stale one goes.
  if (openProjectFile(found))
    m_settingsController->forgetRecentProject(path);
}

void MainWindow::createBlindCopy() {
  const auto *project = m_projectController->project();
  if (!project) {
    aquatrack::ui::notify::information(this, QStringLiteral("No project open"),
                                       QStringLiteral("Open the project the second person should label."));
    return;
  }
  const QString suggested = QStringLiteral("%1 - second reviewer").arg(QString::fromStdString(project->name));
  bool accepted = false;
  const QString name =
      QInputDialog::getText(this, QStringLiteral("Blind copy for a second reviewer"),
                            QStringLiteral("Makes a project with the same footage and no boxes, so a second\n"
                                           "person can label it without seeing yours or the detector's.\n\n"
                                           "Name of the copy"),
                            QLineEdit::Normal, suggested, &accepted)
          .trimmed();
  if (!accepted || name.isEmpty())
    return;
  const QString parent = QFileDialog::getExistingDirectory(
      this, QStringLiteral("Choose where to create the copy"),
      QFileInfo(QFileInfo(m_projectController->projectPath()).absolutePath()).absolutePath());
  if (parent.isEmpty())
    return;
  QStringList leftOut;
  QString error;
  const QString made = aquatrack::application::createBlindProject(*project, parent, name, &leftOut, &error);
  if (made.isEmpty()) {
    aquatrack::ui::notify::warning(this, QStringLiteral("Could not make the copy"), error);
    return;
  }
  QString text = QStringLiteral("Saved as %1. Agree on which frames to label; each person boxes every fish in "
                                "them and presses F. Then choose File > Compare with a second reviewer.")
                     .arg(QDir::toNativeSeparators(made));
  if (!leftOut.isEmpty())
    text += QStringLiteral(" Left out, because they show their own labels: %1.").arg(leftOut.join(QStringLiteral(", ")));
  aquatrack::ui::notify::success(this, QStringLiteral("Blind copy made"), text);
}

void MainWindow::compareReviewers() {
  if (!m_projectController->hasProject()) {
    aquatrack::ui::notify::information(this, QStringLiteral("No project open"),
                                       QStringLiteral("Open one of the two projects to compare."));
    return;
  }
  // The comparison reads what is on disk.
  if (!m_review->maybeSaveAnnotations())
    return;
  const QString other = QFileDialog::getOpenFileName(
      this, QStringLiteral("Choose the other reviewer's project"),
      QFileInfo(QFileInfo(m_projectController->projectPath()).absolutePath()).absolutePath(),
      QStringLiteral("AquaTrack projects (*.aqp)"));
  if (other.isEmpty())
    return;
  aquatrack::application::ProjectController second;
  QString error;
  if (!second.openProject(other, &error)) {
    aquatrack::ui::notify::warning(this, QStringLiteral("Could not open that project"), error);
    return;
  }
  if (QFileInfo(second.projectPath()) == QFileInfo(m_projectController->projectPath())) {
    aquatrack::ui::notify::information(this, QStringLiteral("That is the project already open"),
                                       QStringLiteral("Choose the other person's project."));
    return;
  }
  QApplication::setOverrideCursor(Qt::WaitCursor);
  aquatrack::data::JsonObservationRepository mine(m_projectController->observationStorePath());
  aquatrack::data::JsonObservationRepository theirs(second.observationStorePath());
  std::string why;
  const bool read = mine.open(why) && theirs.open(why);
  const QString text = read ? aquatrack::application::describe(
                                  aquatrack::application::compareReviewers(mine, theirs))
                            : QString::fromStdString(why);
  QApplication::restoreOverrideCursor();
  if (!read) {
    aquatrack::ui::notify::warning(this, QStringLiteral("Could not read the boxes"), text);
    return;
  }
  QMessageBox::information(this, QStringLiteral("Agreement between reviewers"), text);
}

void MainWindow::createProject() {
  if (!saveBeforeLeaving())
    return;
  bool accepted = false;
  const QString name =
      QInputDialog::getText(this, QStringLiteral("New AquaTrack project"),
                            QStringLiteral("Project name"), QLineEdit::Normal,
                            QString(), &accepted)
          .trimmed();
  if (!accepted || name.isEmpty())
    return;

  // A project is a folder: the .aqp manifest and the observation store live
  // together, instead of scattering observations.json into whatever folder
  // the file happened to be saved in.
  const QString folderName = aquatrack::application::ProjectLayout::folderNameFor(name);

  QString start = QString::fromStdString(
      m_settingsController->settings().storage.defaultProjectDirectory);
  if (start.isEmpty() || !QFileInfo(start).isDir())
    start = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
  const QString parent = QFileDialog::getExistingDirectory(
      this, QStringLiteral("Choose where to create the \u201c%1\u201d project folder").arg(name),
      start);
  if (parent.isEmpty())
    return;

  const QString folder = QDir(parent).filePath(folderName);
  const QString path = QDir(folder).filePath(folderName + QStringLiteral(".aqp"));
  if (QFileInfo::exists(path)) {
    aquatrack::ui::notify::warning(
        this, QStringLiteral("Project already exists"),
        QStringLiteral("There is already a project called \u201c%1\u201d in\n%2\n\nOpen it "
                       "from the Dashboard, or choose another name or location.")
            .arg(name, QDir::toNativeSeparators(parent)));
    return;
  }
  if (!QDir().mkpath(folder)) {
    aquatrack::ui::notify::warning(this, QStringLiteral("Could not create project"),
                         QStringLiteral("Could not create the folder %1")
                             .arg(QDir::toNativeSeparators(folder)));
    return;
  }
  QString error;
  if (!m_projectController->createProject(path, name, &error)) {
    aquatrack::ui::notify::warning(this, QStringLiteral("Could not create project"), error);
    return;
  }

  // Next time, offer the same place.
  auto updated = m_settingsController->settings();
  updated.storage.defaultProjectDirectory = QDir::cleanPath(parent).toStdString();
  m_settingsController->save(updated);
  m_history.record(QStringLiteral("Project created"), {}, name);
  statusBar()->showMessage(
      QStringLiteral("Created %1 in %2").arg(name, QDir::toNativeSeparators(folder)), 6000);
}

void MainWindow::addSequenceFolder() {
  if (!m_projectController->project()) {
    aquatrack::ui::notify::information(this, QStringLiteral("Add a sequence"),
                             QStringLiteral("Create or open a project first: sequences are "
                                            "added to a project."));
    return;
  }
  const QString directory = QFileDialog::getExistingDirectory(
      this, QStringLiteral("Add an existing sequence folder"));
  if (directory.isEmpty())
    return;
  const auto kind = aquatrack::media::classifyMedia(directory);
  if (kind != aquatrack::media::MediaKind::ImageSequence &&
      kind != aquatrack::media::MediaKind::VideoSequence) {
    aquatrack::ui::notify::warning(
        this, QStringLiteral("Not a sequence folder"),
        QStringLiteral("%1 is not a sequence folder. Choose the folder that holds the sequence: "
                       "one with a sequence.json (made by New sequence), or a BrackishMOT folder "
                       "with seqinfo.ini, img1/ and gt/gt.txt. To make a sequence from videos, "
                       "select them and choose New sequence.")
            .arg(QDir::toNativeSeparators(directory)));
    return;
  }
  addProjectMedia({directory});
}

void MainWindow::addVideoFolder() {
  if (!m_projectController->project())
    return;
  const QString folder = QFileDialog::getExistingDirectory(
      this, QStringLiteral("Add every video in a folder"));
  if (folder.isEmpty())
    return;
  QStringList patterns;
  for (const auto &extension : aquatrack::media::videoExtensions())
    patterns << QStringLiteral("*.") + extension;
  QStringList videos;
  QDirIterator walk(folder, patterns, QDir::Files, QDirIterator::Subdirectories);
  while (walk.hasNext())
    videos << QDir::cleanPath(walk.next());
  if (videos.isEmpty()) {
    aquatrack::ui::notify::information(this, QStringLiteral("No videos found"),
                             QStringLiteral("No video files were found in %1.")
                                 .arg(QDir::toNativeSeparators(folder)));
    return;
  }
  // Natural order: video_2 before video_10.
  QCollator collator;
  collator.setNumericMode(true);
  collator.setCaseSensitivity(Qt::CaseInsensitive);
  std::sort(videos.begin(), videos.end(), collator);
  addProjectMedia(videos);
}

namespace {

bool samePathIgnoringCase(const QString &left, const QString &right) {
  return QDir::cleanPath(QFileInfo(left).absoluteFilePath())
             .compare(QDir::cleanPath(QFileInfo(right).absoluteFilePath()),
                      Qt::CaseInsensitive) == 0;
}

} // namespace

QString MainWindow::sequenceNameProblem(const QString &name,
                                        const QString &exceptPath) const {
  const auto *project = m_projectController->project();
  if (!project)
    return {};
  // Annotations are stored by name: two media items must not share one.
  for (const auto &existing : project->mediaPaths) {
    const QString path = QString::fromStdString(existing);
    if (!exceptPath.isEmpty() && samePathIgnoringCase(path, exceptPath))
      continue;
    if (aquatrack::media::MediaSource::reviewIdFor(path) == name)
      return QStringLiteral("Another media item is already called '%1'; "
                            "annotations are stored by name, so choose another.")
          .arg(name);
  }
  if (exceptPath.isEmpty()) {
    const aquatrack::application::ProjectLayout layout(m_projectController->projectPath());
    const QString folder =
        QDir(layout.sequences()).filePath(aquatrack::application::ProjectLayout::folderNameFor(name));
    if (QFileInfo::exists(folder))
      return QStringLiteral("The project's media folder already has '%1'.")
          .arg(QFileInfo(folder).fileName());
  }
  return {};
}

void MainWindow::createVideoSequence(const QStringList &selectedVideos) {
  if (!m_projectController->project()) {
    aquatrack::ui::notify::information(
        this, QStringLiteral("New sequence"),
        QStringLiteral("Create or open a project first: sequences are stored in its media folder."));
    return;
  }
  QStringList sources = selectedVideos;
  if (sources.isEmpty())
    sources = QFileDialog::getOpenFileNames(
        this, QStringLiteral("Choose the videos for the new sequence"), QString(),
        aquatrack::media::videoFileDialogFilter());
  if (sources.isEmpty())
    return;
  // Start in filename order (numbers in numeric order); the dialog lets the
  // reviewer put them in the order they were filmed.
  QCollator collator;
  collator.setNumericMode(true);
  collator.setCaseSensitivity(Qt::CaseInsensitive);
  std::sort(sources.begin(), sources.end(), [&collator](const QString &left, const QString &right) {
    return collator.compare(QFileInfo(left).fileName(), QFileInfo(right).fileName()) < 0;
  });

  // Probing reads each file's frame count and rate once; the results are
  // cached in sequence.json so opening the sequence later is instant.
  QProgressDialog progress(QStringLiteral("Reading videos..."), QStringLiteral("Cancel"), 0,
                           int(sources.size()), this);
  progress.setWindowTitle(QStringLiteral("New sequence"));
  progress.setWindowModality(Qt::WindowModal);
  progress.setMinimumDuration(300);
  QVector<aquatrack::media::VideoInfo> clips;
  QStringList unreadable;
  for (int index = 0; index < sources.size(); ++index) {
    progress.setValue(index);
    progress.setLabelText(QStringLiteral("Reading %1 (%2 of %3)...")
                              .arg(QFileInfo(sources.at(index)).fileName())
                              .arg(index + 1)
                              .arg(sources.size()));
    QCoreApplication::processEvents();
    if (progress.wasCanceled())
      return;
    aquatrack::media::VideoInfo info;
    QString error;
    if (aquatrack::media::probeVideo(sources.at(index), info, &error))
      clips.push_back(std::move(info));
    else
      unreadable << QStringLiteral("%1: %2").arg(QFileInfo(sources.at(index)).fileName(), error);
  }
  progress.setValue(int(sources.size()));
  if (!unreadable.isEmpty())
    aquatrack::ui::notify::warning(this, QStringLiteral("Some videos cannot be used"),
                         unreadable.join(QLatin1Char('\n')));
  if (clips.isEmpty())
    return;

  // Suggest a name from the first and last file ("video_045 to video_048").
  const QString first = QFileInfo(clips.first().path).completeBaseName();
  const QString last = QFileInfo(clips.last().path).completeBaseName();
  const QString suggested =
      clips.size() == 1 ? first : QStringLiteral("%1 to %2").arg(first, last);
  SequenceDialog dialog(QStringLiteral("New sequence"), suggested, clips,
                        [this](const QString &name) { return sequenceNameProblem(name); }, this);
  if (dialog.exec() != QDialog::Accepted)
    return;

  const QString name = dialog.name();
  const aquatrack::application::ProjectLayout layout(m_projectController->projectPath());
  const QString folder =
      QDir(layout.sequences()).filePath(aquatrack::application::ProjectLayout::folderNameFor(name));
  aquatrack::media::VideoSequenceManifest manifest;
  manifest.name = name;
  manifest.clips = dialog.clips();
  QString error;
  if (!manifest.save(folder, &error)) {
    aquatrack::ui::notify::warning(this, QStringLiteral("Could not create the sequence"), error);
    return;
  }
  if (!m_projectController->addMedia(folder, &error) || !m_projectController->saveProject(&error)) {
    aquatrack::ui::notify::warning(this, QStringLiteral("Could not add the sequence"), error);
    return;
  }
  refreshDashboard();
  statusBar()->showMessage(
      QStringLiteral("Created sequence '%1': %2 videos, %3")
          .arg(name)
          .arg(manifest.clips.size())
          .arg(aquatrack::media::formatDuration(manifest.totalDurationMs())),
      8000);
  const auto answer = QMessageBox::question(
      this, QStringLiteral("Sequence created"),
      QStringLiteral("'%1' plays %2 videos back to back (%3 frames, %4). Open it in "
                     "Review now?")
          .arg(name)
          .arg(manifest.clips.size())
          .arg(QLocale::system().toString(manifest.totalFrames()),
               aquatrack::media::formatDuration(manifest.totalDurationMs())),
      QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
  if (answer == QMessageBox::Yes)
    reviewSequence(folder);
  else
    m_videos->openFolder(folder);
}

void MainWindow::editVideoSequence(const QString &folder, const QString &without) {
  aquatrack::media::VideoSequenceManifest before;
  QString error;
  if (!before.load(folder, &error)) {
    aquatrack::ui::notify::warning(this, QStringLiteral("Cannot edit this sequence"), error);
    return;
  }
  // Fills in probe data that is missing or stale. A missing clip is not an
  // error here: removing it is one reason to edit.
  (void)before.refresh();

  const bool openInReview = samePathIgnoringCase(m_review->sequenceDirectory(), folder);
  const int frameOnScreen = openInReview ? m_review->currentFrame() : 0;
  if (openInReview && !m_review->maybeSaveAnnotations())
    return;

  const QString oldName = before.name;
  const auto stored = m_review->storedObservations(oldName);
  auto offered = before.clips;
  if (!without.isEmpty())
    offered.removeIf([&](const auto &clip) { return samePathIgnoringCase(clip.path, without); });
  SequenceDialog dialog(QStringLiteral("Edit sequence"), oldName, offered,
                        [this, folder, oldName](const QString &name) {
                          return name == oldName ? QString() : sequenceNameProblem(name, folder);
                        },
                        this);
  QString note;
  if (offered.size() < before.clips.size())
    note = QStringLiteral("%1 is taken out of the list. Save to remove it from the sequence. ")
               .arg(QFileInfo(without).fileName());
  if (!stored.empty())
    note += QStringLiteral("%1 saved annotations move with their clips. Annotations on a "
                           "clip you remove are deleted.")
                .arg(QLocale::system().toString(int(stored.size())));
  if (!note.isEmpty())
    dialog.setNote(note);
  if (dialog.exec() != QDialog::Accepted)
    return;

  const QString name = dialog.name();
  const auto after = dialog.clips();
  bool changed = name != oldName || after.size() != before.clips.size();
  for (int i = 0; !changed && i < after.size(); ++i)
    changed = !samePathIgnoringCase(after.at(i).path, before.clips.at(i).path);
  if (!changed)
    return;

  const auto remap = aquatrack::application::remapSequenceObservations(
      stored, before.clips, after, name.toStdString());
  if (remap.dropped > 0) {
    const auto answer = QMessageBox::warning(
        this, QStringLiteral("Delete annotations?"),
        QStringLiteral("%1 annotation(s) were made on %2, which you removed from the sequence. "
                       "They will be deleted.\n\nSave the sequence anyway?")
            .arg(QLocale::system().toString(remap.dropped),
                 remap.droppedClips.join(QStringLiteral(", "))),
        QMessageBox::Save | QMessageBox::Cancel, QMessageBox::Cancel);
    if (answer != QMessageBox::Save)
      return;
  }

  // Nothing may hold the old numbering while it changes: close the
  // sequence in Review, write the clips, then move the annotations.
  if (openInReview)
    m_review->closeMedia();
  aquatrack::media::VideoSequenceManifest updated;
  updated.name = name;
  updated.clips = after;
  if (!updated.save(folder, &error)) {
    aquatrack::ui::notify::warning(this, QStringLiteral("Could not save the sequence"), error);
    if (openInReview)
      reviewSequence(folder);
    return;
  }
  std::set<std::int64_t> complete;
  for (const std::int64_t frame : m_review->storedCompleteFrames(oldName))
    if (const int moved =
            aquatrack::application::remapSequenceFrame(int(frame), before.clips, after);
        moved > 0)
      complete.insert(moved);
  if (!m_review->replaceStoredObservations(oldName, name, remap.kept, complete, &error))
    aquatrack::ui::notify::warning(this, QStringLiteral("Annotations not moved"),
                         QStringLiteral("The sequence was saved, but its annotations could not be "
                                        "updated: %1")
                             .arg(error));
  m_review->moveWatched(oldName, name, [&](int frame) {
    return aquatrack::application::remapSequenceFrame(frame, before.clips, after);
  });

  // Where review last stopped follows its clip too.
  const QString projectFile = m_projectController->projectPath();
  if (auto session = aquatrack::application::loadReviewSession(projectFile);
      session && samePathIgnoringCase(session->mediaPath, folder)) {
    session->frame =
        std::max(1, aquatrack::application::remapSequenceFrame(session->frame, before.clips, after));
    aquatrack::application::saveReviewSession(projectFile, *session);
  }

  m_dashboard->invalidateMedia(folder);
  if (const auto *project = m_projectController->project())
    m_videos->setProject(project, aquatrack::application::ProjectLayout(projectFile).root());
  refreshDashboard();
  statusBar()->showMessage(
      QStringLiteral("Saved sequence '%1': %2 clips, %3%4")
          .arg(name)
          .arg(after.size())
          .arg(aquatrack::media::formatDuration(updated.totalDurationMs()),
               remap.kept.empty() ? QString()
                                  : QStringLiteral("; %1 annotations moved")
                                        .arg(QLocale::system().toString(int(remap.kept.size())))),
      8000);
  if (openInReview && reviewSequence(folder)) {
    const int frame = aquatrack::application::remapSequenceFrame(frameOnScreen, before.clips, after);
    if (frame > 0)
      m_review->goToFrame(frame);
  }
}

void MainWindow::runAnalysis() {
  if (m_review->isAnalysisRunning() || !m_review->source().isOpen())
    return;
  if (m_retraining->isRunning()) {
    aquatrack::ui::notify::information(this, QStringLiteral("Retraining is using the graphics card"),
                                       QStringLiteral("Detect & track can run when it has finished."));
    return;
  }
  const auto settings = m_settingsController->settings();

  // The detector: the active one if it is usable, else let the reviewer
  // choose among the usable detectors in the registry.
  const auto usable = usableDetectors();
  const QString active = effectiveDetectorId();
  const aquatrack::data::ModelEntry *chosen = nullptr;
  for (const auto *entry : usable)
    if (QString::fromStdString(entry->manifest.id) == active)
      chosen = entry;
  if (!chosen) {
    if (usable.isEmpty()) {
      const auto answer = QMessageBox::question(
          this, QStringLiteral("No detector available"),
          QStringLiteral("Detect & track needs a fish detector in the model registry. Import "
                         "one from your training runs on the Models page?"),
          QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes);
      if (answer == QMessageBox::Yes)
        m_appState->setCurrentPage(Page::Models);
      return;
    }
    QStringList names;
    for (const auto *entry : usable)
      names << QString::fromStdString(entry->manifest.displayName);
    bool accepted = false;
    const QString picked = QInputDialog::getItem(
        this, QStringLiteral("Choose a detector"),
        QStringLiteral("Which model should detect fish? It becomes the active detector."), names, 0,
        false, &accepted);
    if (!accepted)
      return;
    chosen = usable.at(names.indexOf(picked));
    chooseDetector(QString::fromStdString(chosen->manifest.id), false);
  }

  aquatrack::application::AnalysisRequest request;
  QString error;
  if (!aquatrack::application::AnalysisRunner::locatePython(
          QString::fromStdString(settings.analysis.pythonExecutable), &request.python,
          &request.packageRoot, &error)) {
    aquatrack::ui::notify::warning(this, QStringLiteral("Python not found"), error);
    return;
  }
  const auto &manifest = chosen->manifest;
  request.weights = chosen->artifactPath;
  request.backend = QString::fromStdString(manifest.backend);
  request.modelId = QString::fromStdString(manifest.id);
  request.modelName = QString::fromStdString(manifest.displayName);
  for (const auto &name : manifest.classes)
    request.classNames << QString::fromStdString(name);
  // A model's own tuned threshold, else the app-wide setting.
  request.confidence =
      manifest.confidence > 0.0 ? manifest.confidence : settings.detection.confidenceThreshold;
  request.iou = settings.detection.nmsThreshold;
  // The size the model was trained at; the global input size is a fallback.
  request.imageSize = manifest.inputWidth > 0 ? manifest.inputWidth : settings.detection.inputSize;
  request.tracker = QString::fromStdString(settings.analysis.tracker);
  request.matchIou = settings.tracking.matchIou;
  request.minimumHits = settings.tracking.minimumHits;
  request.maximumMissed = settings.tracking.maximumMissedFrames;
  request.shortestTrackSeconds = settings.tracking.shortestTrackSeconds;
  if (m_projectController->project()) {
    const aquatrack::application::ProjectLayout layout(m_projectController->projectPath());
    const QString folder = layout.ensure(layout.annotations());
    if (!folder.isEmpty())
      request.output = QDir(folder).filePath(
          QStringLiteral("%1.detections.json")
              .arg(aquatrack::application::ProjectLayout::folderNameFor(m_review->source().name())));
  }
  m_appState->setCurrentPage(Page::Review);
  // A long sequence takes a while, and often only the video on screen needs it.
  const auto &source = m_review->source();
  if (source.clips().size() > 1) {
    const int at = std::max(0, source.clipIndexForFrame(std::max(1, m_review->currentFrame())));
    const auto &clip = source.clips().at(at);
    const QLocale locale = QLocale::system();
    const QString name = QFileInfo(clip.path).completeBaseName();
    QMessageBox box(QMessageBox::Question, QStringLiteral("Detect & track"),
                    QStringLiteral("Where should %1 look for fish?").arg(request.modelName), QMessageBox::NoButton, this);
    box.setObjectName(QStringLiteral("detectScope"));
    box.setInformativeText(
        QStringLiteral("Only %1 has %2 frames; all %3 videos have %4.\n\nChecking only this video keeps every box "
                       "you checked and every complete frame, and replaces its unchecked boxes.")
            .arg(name, locale.toString(clip.frameCount), locale.toString(source.clips().size()),
                 locale.toString(source.frameCount())));
    auto *one = box.addButton(QStringLiteral("Only %1").arg(name), QMessageBox::AcceptRole);
    auto *all = box.addButton(QStringLiteral("All %1 videos").arg(source.clips().size()), QMessageBox::ActionRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(one);
    box.exec();
    if (box.clickedButton() == one)
      request.clip = at + 1;
    else if (box.clickedButton() != all)
      return;
  }
  m_review->startAnalysis(request);
}

void MainWindow::openSettings() {
  if (!m_settingsWindow->isVisible()) {
    // Opening starts from what is saved, not from an earlier cancelled edit.
    m_settings->setSettings(m_settingsController->settings());
    // Centred over the main window the first time; where it was left after.
    if (!m_settingsWindow->property("placed").toBool()) {
      m_settingsWindow->move(geometry().center() - m_settingsWindow->rect().center());
      m_settingsWindow->setProperty("placed", true);
    }
  }
  m_settingsWindow->show();
  m_settingsWindow->raise();
  m_settingsWindow->activateWindow();
  m_header->setSettingsActive(true);
}

void MainWindow::showActivity() {
  m_review->setRetraining(m_retrainActivity.isEmpty() ? std::nullopt : std::optional(m_retrainPercent));
  const bool review = !m_reviewActivity.isEmpty();
  m_dock->setActivity(review ? m_reviewActivity : m_retrainActivity,
                      review ? m_reviewPercent : m_retrainPercent);
  // One job at a time is listed there: an autosave must not end the long one.
  const bool retraining = !m_retrainActivity.isEmpty();
  aquatrack::ui::NoticeCenter::instance().setJob(retraining ? m_retrainActivity : m_reviewActivity,
                                                 retraining ? m_retrainPercent : m_reviewPercent);
}

void MainWindow::showRetraining() {
  if (!m_projectController->project()) {
    aquatrack::ui::notify::information(this, QStringLiteral("Open a project first"),
                                       QStringLiteral("Retraining learns from the frames you check in a project."));
    return;
  }
  if (!m_retrainDialog) {
    m_retrainDialog = new aquatrack::ui::RetrainDialog(this);
    connect(m_retrainDialog, &aquatrack::ui::RetrainDialog::startRequested, this, &MainWindow::startRetraining);
    connect(m_retrainDialog, &aquatrack::ui::RetrainDialog::cancelRequested, m_retraining,
            &aquatrack::application::Retraining::cancel);
    connect(m_retrainDialog, &aquatrack::ui::RetrainDialog::useRequested, this, [this](const QString &modelId) {
      if (m_projectController->projectPath() != m_retrainProject) {
        aquatrack::ui::notify::information(
            this, QStringLiteral("Another project is open"),
            QStringLiteral("The new model belongs to %1. Open that project and choose it on the Models page.")
                .arg(QFileInfo(m_retrainProject).completeBaseName()));
        return;
      }
      if (chooseDetector(modelId, false)) {
        m_history.record(QStringLiteral("Detector changed"), {}, modelId);
        statusBar()->showMessage(QStringLiteral("This project now uses the retrained model"), 5000);
      }
    });
  }
  if (!m_retraining->isRunning()) {
    if (!m_review->maybeSaveAnnotations())
      return;
    const auto plan = m_review->trainingPlan();
    aquatrack::ui::RetrainDialog::Setup setup;
    setup.trainFrames = plan.trainFrames;
    setup.testFrames = plan.valFrames;
    setup.videos = plan.videos;
    setup.unreachable = plan.unreachable;
    const auto *entry = m_modelController->find(effectiveDetectorId());
    if (entry)
      setup.detector = QString::fromStdString(entry->manifest.displayName);
    const int needed = aquatrack::application::MinimumRetrainFrames;
    if (!entry || !entry->isUsable())
      setup.problem = QStringLiteral("Choose a detector on the Models page first: retraining improves one you have.");
    else if (entry->manifest.backend != "ultralytics")
      setup.problem = QStringLiteral("This detector cannot be retrained here. Choose a YOLO or RT-DETR model on the "
                                     "Models page.");
    else if (plan.frames < needed)
      setup.problem =
          QStringLiteral("At least %1 complete frames are needed, so %2 more. In Review, box every fish in a frame "
                         "and press F. Pick frames from many videos: neighbouring frames teach little.")
              .arg(needed)
              .arg(needed - plan.frames) +
          (m_review->framesToFinish() > 0
               ? QStringLiteral("\n\nYou have drawn on %1 more in what is open now. Click \u201cFinish them\u201d above "
                                "Retrain in Review: check each one for missed fish, then press F.")
                     .arg(m_review->framesToFinish())
               : QString());
    else if (plan.videos < 2)
      setup.problem = QStringLiteral("All the complete frames are from one video. Complete some in a second video, so "
                                     "that the new model can be tested on footage it has not seen.");
    else if (plan.trainFrames == 0 || plan.valFrames == 0)
      setup.problem = QStringLiteral("The videos with complete frames are all kept for %1. Complete some frames in a "
                                     "video you have not used yet.")
                          .arg(plan.trainFrames == 0 ? QStringLiteral("testing") : QStringLiteral("training"));
    else if (m_review->isAnalysisRunning())
      setup.problem = QStringLiteral("Detect & track is using the graphics card. Retraining can start when it is done.");
    m_retrainDialog->showSetup(setup);
  }
  m_retrainDialog->show();
  m_retrainDialog->raise();
  m_retrainDialog->activateWindow();
}

void MainWindow::startRetraining() {
  const auto *entry = m_modelController->find(effectiveDetectorId());
  // The window stays open while the app is used, so things may have changed.
  if (m_retraining->isRunning() || m_review->isAnalysisRunning() || !m_projectController->project() || !entry ||
      !entry->isUsable() || !m_review->maybeSaveAnnotations()) {
    showRetraining();
    return;
  }
  const auto settings = m_settingsController->settings();
  aquatrack::application::RetrainRequest request;
  QString error;
  if (!aquatrack::application::AnalysisRunner::locatePython(
          QString::fromStdString(settings.analysis.pythonExecutable), &request.python, &request.packageRoot,
          &error)) {
    m_retrainDialog->showFailure(error);
    return;
  }
  const aquatrack::application::ProjectLayout layout(m_projectController->projectPath());
  const auto &manifest = entry->manifest;
  request.modelId = QString::fromStdString(manifest.id);
  request.modelName = QString::fromStdString(manifest.displayName);
  request.weights = entry->artifactPath;
  request.imageSize = manifest.inputWidth > 0 ? manifest.inputWidth : settings.detection.inputSize;
  request.confidence = manifest.confidence > 0.0 ? manifest.confidence : settings.detection.confidenceThreshold;
  request.media = m_review->projectMedia();
  request.store = m_review->storePath();
  request.trainingFolder = layout.ensure(layout.training());
  request.modelsFolder = layout.ensure(layout.models());
  if (request.trainingFolder.isEmpty() || request.modelsFolder.isEmpty()) {
    m_retrainDialog->showFailure(QStringLiteral("Could not create folders in the project."));
    return;
  }
  m_retrainProject = m_projectController->projectPath();
  m_retrainHistory = m_history;
  m_retrainHistory.record(QStringLiteral("Retraining started"), {}, request.modelName);
  m_retraining->start(request);
}

void MainWindow::retrained(const aquatrack::application::RetrainResult &result) {
  using Verdict = aquatrack::application::RetrainResult::Verdict;
  m_retrainActivity.clear();
  showActivity();
  const QString verdict = result.verdict == Verdict::Better    ? QStringLiteral("better")
                          : result.verdict == Verdict::Worse   ? QStringLiteral("worse, not kept")
                          : result.verdict == Verdict::Unclear ? QStringLiteral("no clear difference")
                                                               : QStringLiteral("too few test frames to tell");
  m_retrainHistory.record(QStringLiteral("Detector retrained"), {},
                          QStringLiteral("%1: F1 %2 before, %3 after on %4 test frames%5")
                              .arg(verdict)
                              .arg(result.current.f1, 0, 'f', 3)
                              .arg(result.retrained.f1, 0, 'f', 3)
                              .arg(result.testFrames)
                              .arg(result.modelId.isEmpty() ? QString() : QStringLiteral(", ") + result.modelId));
  if (!result.modelId.isEmpty() && m_projectController->projectPath() == m_retrainProject)
    m_modelController->scan(
        aquatrack::application::ProjectLayout(m_projectController->projectPath()).models());
  m_retrainDialog->showResult(result);
  if (!m_retrainDialog->isVisible())
    aquatrack::ui::notify::offer(this,
                                 result.verdict == Verdict::Better ? aquatrack::ui::NoticeKind::Success
                                                                   : aquatrack::ui::NoticeKind::Info,
                                 QStringLiteral("Retraining finished"),
                                 QStringLiteral("Result: %1.").arg(verdict), QStringLiteral("See the result"),
                                 [this] {
                                   m_retrainDialog->show();
                                   m_retrainDialog->raise();
                                 });
}

QVector<const aquatrack::data::ModelEntry *> MainWindow::usableDetectors() const {
  QVector<const aquatrack::data::ModelEntry *> usable;
  for (const auto &entry : m_modelController->entries())
    if (entry.isUsable() && entry.manifest.type == aquatrack::models::ModelType::Detector)
      usable.push_back(&entry);
  return usable;
}

QString MainWindow::effectiveDetectorId() const {
  if (const auto *project = m_projectController->project();
      project && !project->detectorModelId.empty()) {
    // A project's choice that has since been removed from the registry
    // falls back to the app's rather than blocking detection.
    for (const auto *entry : usableDetectors())
      if (entry->manifest.id == project->detectorModelId)
        return QString::fromStdString(project->detectorModelId);
  }
  return QString::fromStdString(m_settingsController->settings().detection.modelId);
}

void MainWindow::refreshDetectorChoices() {
  QVector<DetectorBar::DetectorOption> options;
  for (const auto *entry : usableDetectors())
    options.push_back({QString::fromStdString(entry->manifest.id),
                       QString::fromStdString(entry->manifest.displayName.empty()
                                                  ? entry->manifest.id
                                                  : entry->manifest.displayName)});
  const QString active = effectiveDetectorId();
  m_review->setDetectorChoices(options, active, m_projectController->project() != nullptr);
  m_models->setActiveDetector(active);
}

bool MainWindow::chooseDetector(const QString &modelId, bool appDefault) {
  QString error;
  if (m_projectController->project() &&
      !m_projectController->setDetector(modelId, &error)) {
    aquatrack::ui::notify::warning(this, QStringLiteral("Could not save the project's detector"), error);
    return false;
  }
  if (appDefault || !m_projectController->project()) {
    auto updated = m_settingsController->settings();
    updated.detection.modelId = modelId.toStdString();
    if (!m_settingsController->save(updated, &error)) {
      aquatrack::ui::notify::warning(this, QStringLiteral("Could not save active model"), error);
      return false;
    }
  }
  // Saving settings refreshes the choices too; a project-only change does not.
  refreshDetectorChoices();
  return true;
}

QStringList MainWindow::environmentWarnings() const {
  QStringList warnings;
  if (aquatrack::media::ffmpegTool(QStringLiteral("ffmpeg")).isEmpty() ||
      aquatrack::media::ffmpegTool(QStringLiteral("ffprobe")).isEmpty())
    warnings << aquatrack::media::ffmpegMissingMessage();
  QString error;
  if (!aquatrack::application::AnalysisRunner::locatePython(
          QString::fromStdString(m_settingsController->settings().analysis.pythonExecutable),
          nullptr, nullptr, &error))
    warnings << error;
  return warnings;
}

QString MainWindow::chooseMediaImport(const QStringList &paths) {
  const std::string preference = m_settingsController->settings().storage.mediaImport;
  if (preference == "copy" || preference == "link")
    return QString::fromStdString(preference);

  const qint64 bytes = aquatrack::application::MediaImporter::sizeOf(paths);
  const QString size = QLocale::system().formattedDataSize(bytes);
  QMessageBox box(QMessageBox::Question, QStringLiteral("Add to project"),
                  paths.size() == 1
                      ? QStringLiteral("Add %1 (%2) to the project?")
                            .arg(QFileInfo(paths.first()).fileName(), size)
                      : QStringLiteral("Add %1 items (%2) to the project?")
                            .arg(paths.size())
                            .arg(size),
                  QMessageBox::NoButton, this);
  box.setInformativeText(QStringLiteral(
      "<b>Copy into project</b> puts the files in the project's media folder: the "
      "project is self-contained and can be moved or shared as one folder.<br><br>"
      "<b>Link in place</b> leaves them where they are and uses no extra disk space, "
      "but the project breaks if they move."));
  QPushButton *copy = box.addButton(QStringLiteral("Copy into project"), QMessageBox::AcceptRole);
  QPushButton *link = box.addButton(QStringLiteral("Link in place"), QMessageBox::ActionRole);
  box.addButton(QMessageBox::Cancel);
  box.setDefaultButton(copy);
  auto *remember = new QCheckBox(QStringLiteral("Remember my choice (change it in Settings)"));
  box.setCheckBox(remember);
  box.exec();

  QString mode;
  if (box.clickedButton() == copy)
    mode = QStringLiteral("copy");
  else if (box.clickedButton() == link)
    mode = QStringLiteral("link");
  if (!mode.isEmpty() && remember->isChecked()) {
    auto updated = m_settingsController->settings();
    updated.storage.mediaImport = mode.toStdString();
    m_settingsController->save(updated);
  }
  return mode;
}

QStringList MainWindow::copyIntoProject(const QStringList &sources) {
  QStringList copies;
  if (sources.isEmpty() || !m_projectController->project())
    return copies;
  const aquatrack::application::ProjectLayout layout(m_projectController->projectPath());
  // Videos and sequences each have their own folder under media/.
  const QString media = layout.ensure(layout.videos());
  if (media.isEmpty() || layout.ensure(layout.sequences()).isEmpty()) {
    aquatrack::ui::notify::warning(this, QStringLiteral("Could not copy media"),
                         QStringLiteral("Could not create %1")
                             .arg(QDir::toNativeSeparators(layout.media())));
    return copies;
  }

  const qint64 total = aquatrack::application::MediaImporter::sizeOf(sources);
  const QStorageInfo volume(media);
  // Leave headroom: a disk filled to the last byte is its own problem.
  constexpr qint64 kHeadroom = 64LL * 1024 * 1024;
  if (volume.isValid() && volume.bytesAvailable() < total + kHeadroom) {
    aquatrack::ui::notify::warning(
        this, QStringLiteral("Not enough disk space"),
        QStringLiteral("Copying needs %1 but only %2 is free on %3. Link the media in place "
                       "instead, or free some space.")
            .arg(QLocale::system().formattedDataSize(total),
                 QLocale::system().formattedDataSize(volume.bytesAvailable()),
                 volume.rootPath()));
    return copies;
  }

  QProgressDialog progress(QStringLiteral("Copying media into the project..."),
                           QStringLiteral("Cancel"), 0, 1000, this);
  progress.setWindowTitle(QStringLiteral("Copying media"));
  progress.setWindowModality(Qt::WindowModal);
  progress.setMinimumDuration(300);
  progress.setValue(0);
  aquatrack::application::MediaImporter importer(
      total, [&progress, total](qint64 done, qint64) {
        progress.setValue(total > 0 ? int(done * 1000 / total) : 1000);
        progress.setLabelText(QStringLiteral("Copying media into the project...  %1 of %2")
                                  .arg(QLocale::system().formattedDataSize(done),
                                       QLocale::system().formattedDataSize(total)));
        QCoreApplication::processEvents();
        return !progress.wasCanceled();
      });

  for (const auto &source : sources) {
    QString copied;
    QString error;
    const auto result = importer.copy(source, layout.mediaFolderFor(source), &copied, &error);
    if (result == aquatrack::application::MediaImporter::Result::Copied) {
      // A sequence of videos references its clips by paths relative to its
      // own folder; copied byte for byte they would point at the wrong
      // place. Re-save it from the original so the paths are recomputed for
      // the copy (and its README describes it).
      if (aquatrack::media::classifyMedia(source) == aquatrack::media::MediaKind::VideoSequence) {
        aquatrack::media::VideoSequenceManifest manifest;
        if (manifest.load(source))
          (void)manifest.save(copied);
      }
      copies << copied;
    } else if (result == aquatrack::application::MediaImporter::Result::Cancelled) {
      statusBar()->showMessage(QStringLiteral("Copy cancelled; %1 item(s) were copied")
                                   .arg(copies.size()),
                               6000);
      break;
    } else {
      aquatrack::ui::notify::warning(this, QStringLiteral("Could not copy media"), error);
      break;
    }
  }
  progress.setValue(1000);
  return copies;
}

void MainWindow::applyProjectFolders() {
  if (!m_projectController->project()) {
    m_history.setFile({});
    m_review->setProjectFolders({}, {}, {}, {});
    m_export->setDefaultFolders({}, {});
    return;
  }
  const aquatrack::application::ProjectLayout layout(m_projectController->projectPath());
  m_history.setFile(QDir(layout.root()).filePath(QStringLiteral("history.jsonl")));
  m_review->setProjectFolders(layout.exports(), layout.annotations(), layout.snapshots(),
                              layout.training());
  m_export->setDefaultFolders(layout.exports(), layout.annotations());
  // The project's models folder is its registry, replacing the previous
  // project's; a registry the reviewer opened elsewhere is left alone.
  const QString root = m_modelController->root();
  if (root.isEmpty() || root == m_projectModels) {
    const QString models = layout.ensure(layout.models());
    if (!models.isEmpty() && models != root)
      m_modelController->scan(models);
  }
  m_projectModels = layout.models();
}

void MainWindow::includeInProject(const QString &directory) {
  const auto *project = m_projectController->project();
  if (!project || directory.isEmpty())
    return;
  const auto before = project->mediaPaths.size();
  if (!m_projectController->addMedia(directory) ||
      m_projectController->project()->mediaPaths.size() == before)
    return;  // already listed
  QString error;
  if (!m_projectController->saveProject(&error)) {
    statusBar()->showMessage(QStringLiteral("Could not save project: %1").arg(error), 6000);
    return;
  }
  statusBar()->showMessage(QStringLiteral("Added %1 to %2")
                               .arg(QFileInfo(directory).fileName(),
                                    QString::fromStdString(project->name)),
                           5000);
}

void MainWindow::refreshVisibleResults() {
  const int page = m_pages->currentIndex();
  if (m_analyticsStale && page == static_cast<int>(Page::Analytics))
    refreshAnalytics();
  if (m_exportStale && page == static_cast<int>(Page::Export))
    refreshExport();
}
void MainWindow::refreshAnalytics() {
  m_analyticsStale = false;
  const auto *project = m_projectController->project();
  // The figures describe the media open in Review, so name it, not just the
  // project (which may hold many more observations).
  const QString media = m_review->source().isOpen() ? m_review->source().name() : QString();
  QString source = media.isEmpty() ? QStringLiteral("Open media in Review to analyse it") : media;
  if (project && !media.isEmpty())
    source += QStringLiteral("  ·  project %1").arg(QString::fromStdString(project->name));
  m_analytics->setObservations(m_review->observations(), source);
  m_analytics->setMethod(methodText());
}

void MainWindow::refreshExport() {
  m_exportStale = false;
  auto observations = m_review->observations();
  const auto *project = m_projectController->project();
  QString source = observations.empty()
                       ? QString()
                       : QString::fromStdString(observations.front().videoId);
  if (project && !source.isEmpty())
    source += QStringLiteral("  ·  project %1").arg(QString::fromStdString(project->name));
  m_export->setMethod(aquatrack::application::methodLine(m_review->detectionRun()));
  m_export->setObservations(std::move(observations), source);
}

void MainWindow::addProjectMedia(const QStringList &requested) {
  if (requested.isEmpty() || !m_projectController->project())
    return;
  // Annotations are stored under each media item's name, so two different
  // files with the same name would silently share one set. Refuse those.
  QStringList accepted;
  QStringList clashes;
  QStringList unsupported;
  for (const auto &path : requested) {
    const auto kind = aquatrack::media::classifyMedia(path);
    if (kind == aquatrack::media::MediaKind::Unsupported) {
      unsupported << QFileInfo(path).fileName();
      continue;
    }
    const QString existing = m_projectController->conflictingMedia(path);
    if (!existing.isEmpty()) {
      clashes << QStringLiteral("%1  (already in the project from %2)")
                     .arg(QDir::toNativeSeparators(path), QDir::toNativeSeparators(existing));
      continue;
    }
    bool duplicate = false;
    for (const auto &other : accepted)
      duplicate = duplicate || aquatrack::media::MediaSource::reviewIdFor(other) ==
                                   aquatrack::media::MediaSource::reviewIdFor(path);
    if (duplicate) {
      clashes << QDir::toNativeSeparators(path);
      continue;
    }
    accepted << path;
  }
  if (!clashes.isEmpty() || !unsupported.isEmpty()) {
    QString message;
    if (!clashes.isEmpty())
      message += QStringLiteral("These have the same name as media already being added or in the "
                                "project, and annotations are stored by name. Rename one of the "
                                "files to add it:\n\n%1")
                     .arg(clashes.join(QLatin1Char('\n')));
    if (!unsupported.isEmpty())
      message += QStringLiteral("%1These are not video files AquaTrack can open:\n\n%2")
                     .arg(message.isEmpty() ? QString() : QStringLiteral("\n\n"),
                          unsupported.join(QLatin1Char('\n')));
    aquatrack::ui::notify::warning(this, QStringLiteral("Some media was not added"), message);
  }
  if (accepted.isEmpty())
    return;
  // Media already inside the project folder needs no decision.
  const aquatrack::application::ProjectLayout layout(m_projectController->projectPath());
  QStringList paths;
  QStringList outside;
  for (const auto &path : accepted)
    (layout.contains(path) ? paths : outside) << path;
  if (!outside.isEmpty()) {
    const QString mode = chooseMediaImport(outside);
    if (mode.isEmpty())
      return;
    if (mode == QLatin1String("link"))
      paths << outside;
    else
      paths << copyIntoProject(outside);
  }
  if (paths.isEmpty())
    return;
  QString error;
  for (const auto &path : paths) {
    if (!m_projectController->addMedia(path, &error)) {
      aquatrack::ui::notify::warning(this, QStringLiteral("Could not add media"), error);
      return;
    }
  }
  if (!m_projectController->saveProject(&error))
    aquatrack::ui::notify::warning(this, QStringLiteral("Could not save project"), error);
  refreshDashboard();
  for (const auto &path : paths)
    m_history.record(QStringLiteral("Media added"), aquatrack::media::MediaSource::reviewIdFor(path),
                     QDir::toNativeSeparators(path));
  statusBar()->showMessage(QStringLiteral("Added %1 item(s) to the project").arg(paths.size()), 5000);
}

void MainWindow::refreshDashboard() {
  const auto *project = m_projectController->project();
  QStringList media;
  if (project)
    for (const auto &path : project->mediaPaths)
      media << QString::fromStdString(path);
  m_dashboard->setProject(project ? QString::fromStdString(project->name) : QString(),
                          m_projectController->projectPath(), media,
                          m_projectController->observationStorePath(),
                          m_projectController->isDirty() || m_review->hasChangesToSave(),
                          effectiveDetectorId());
  m_dashboard->setRecentProjects(recentProjects());
  // Where Review looks for earlier analysis of the footage it opens.
  m_review->setFootageContext(media, project ? m_projectController->observationStorePath() : QString(),
                              recentProjects(), effectiveDetectorId());
  refreshCommandState();  // project opened, closed, saved or changed
}

void MainWindow::recordReviewSession() {
  const auto *project = m_projectController->project();
  const QString media = m_review->sequenceDirectory();
  const int frame = m_review->currentFrame();
  if (!project || media.isEmpty() || frame < 1)
    return;
  // Only media that belongs to this project: something opened on its own
  // is not where this project's review stopped.
  const QString wanted = QDir::cleanPath(QFileInfo(media).absoluteFilePath());
  const bool inProject = std::any_of(
      project->mediaPaths.cbegin(), project->mediaPaths.cend(), [&](const std::string &path) {
        return QDir::cleanPath(QFileInfo(QString::fromStdString(path)).absoluteFilePath())
                   .compare(wanted, Qt::CaseInsensitive) == 0;
      });
  if (!inProject)
    return;
  aquatrack::application::saveReviewSession(
      m_projectController->projectPath(),
      {wanted, frame, QDateTime::currentMSecsSinceEpoch()});
}

void MainWindow::refreshWarnings() {
  m_header->setNotificationCount(
      int(m_datasetController->result().warnings.size() +
          m_modelController->warnings().size() + environmentWarnings().size()) +
      m_unreadErrors);
}

void MainWindow::showWarnings() {
  QStringList lines;
  for (const auto &warning : environmentWarnings())
    lines << QStringLiteral("Workstation: %1").arg(warning);
  for (const auto &warning : m_datasetController->result().warnings)
    lines << QStringLiteral("Datasets: %1").arg(warning);
  for (const auto &warning : m_modelController->warnings())
    lines << QStringLiteral("Models: %1").arg(warning);
  m_unreadErrors = 0;
  refreshWarnings();
  m_activity->setProblems(lines);
  if (auto *bell = findChild<QPushButton *>(QStringLiteral("warningsButton")))
    m_activity->popUpUnder(bell);
}

QString MainWindow::methodText() const {
  if (!m_review->hasObservations())
    return {};
  const QString method = aquatrack::application::methodLine(m_review->detectionRun());
  return method.isEmpty() ? QStringLiteral("No detection run is recorded for these counts.")
                          : QStringLiteral("Detected with %1").arg(method);
}

void MainWindow::showHistory() {
  const auto *project = m_projectController->project();
  if (!project)
    return;
  auto *dialog = new aquatrack::ui::HistoryDialog(m_history.entries(), QString::fromStdString(project->name), this);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->open();
}

void MainWindow::showReport(const QString &mediaPath) {
  const auto *project = m_projectController->project();
  if (!project)
    return;
  const aquatrack::application::ProjectLayout layout(m_projectController->projectPath());
  aquatrack::ui::ReportDialog::Setup setup;
  setup.project = QString::fromStdString(project->name);
  setup.folder = layout.exports();
  for (const auto &path : project->mediaPaths) {
    const QString media = QString::fromStdString(path);
    setup.media.push_back({aquatrack::media::MediaSource::reviewIdFor(media), media});
  }
  setup.preparedBy = m_history.reviewer();
  setup.organisation = QString::fromStdString(m_settingsController->settings().reviewer.organisation);
  setup.prepare = [this](const QStringList &media) -> std::optional<aquatrack::application::ReportRequest> {
    const auto *current = m_projectController->project();
    // The report reads the files, so what is on screen is written first.
    if (!current || !m_review->maybeSaveAnnotations())
      return std::nullopt;
    m_review->saveWatched();
    const aquatrack::application::ProjectLayout place(m_projectController->projectPath());
    aquatrack::application::ReportRequest request;
    request.project = QString::fromStdString(current->name);
    request.wholeProject = media.isEmpty();
    if (media.isEmpty())
      for (const auto &path : current->mediaPaths)
        request.media << QString::fromStdString(path);
    else
      request.media = media;
    request.detectorId = effectiveDetectorId();
    request.root = place.root();
    request.store = m_projectController->observationStorePath();
    request.history = m_history.file();
    request.snapshots = place.snapshots();
    return request;
  };
  setup.printed = [history = m_history](const QString &covers) {
    history.record(QStringLiteral("Report printed"), {}, covers);
  };
  // Another project may be open by the time it is written.
  setup.done = [window = QPointer<MainWindow>(this), history = m_history](
                   const aquatrack::ui::ReportOutcome &outcome, const QString &covers, bool seen) {
    if (!outcome.written.isEmpty())
      history.record(QStringLiteral("Report generated"), {},
                     QStringLiteral("%1: %2").arg(covers, QFileInfo(outcome.written.first()).completeBaseName()));
    if (!window || seen)
      return;
    if (!outcome.errors.isEmpty())
      aquatrack::ui::notify::warning(window, QStringLiteral("Report not complete"), outcome.errors.join(QLatin1Char('\n')));
    if (!outcome.written.isEmpty())
      aquatrack::ui::notify::offer(window, aquatrack::ui::NoticeKind::Success, QStringLiteral("Report ready"),
                                   QFileInfo(outcome.written.first()).completeBaseName(), QStringLiteral("Open"),
                                   [path = outcome.written.first()] {
                                     QDesktopServices::openUrl(QUrl::fromLocalFile(path));
                                   });
  };
  auto *dialog = new aquatrack::ui::ReportDialog(std::move(setup), this);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  if (!mediaPath.isEmpty())
    dialog->cover(mediaPath);
  dialog->open();
}

void MainWindow::showPalette() {
  using aquatrack::ui::CommandPalette;
  QVector<CommandPalette::Item> items;
  refreshCommandState();
  for (auto it = m_commands.cbegin(); it != m_commands.cend(); ++it) {
    QAction *action = it.value();
    if (!action->isEnabled() || it.key() == QLatin1String("search"))
      continue;
    const QStringList parts = action->text().split(QLatin1Char('\t'));
    QString title = parts.first();
    title.replace(QStringLiteral("&&"), QStringLiteral("&"));
    items.push_back({title, QStringLiteral("Command"),
                     parts.size() > 1 ? parts.last() : action->shortcut().toString(QKeySequence::NativeText),
                     aquatrack::ui::Glyph(action->property("glyph").toInt()), [action] { action->trigger(); }});
  }
  std::sort(items.begin(), items.end(),
            [](const auto &left, const auto &right) { return left.title.localeAwareCompare(right.title) < 0; });
  if (const auto *project = m_projectController->project())
    for (const auto &stored : project->mediaPaths) {
      const QString path = QString::fromStdString(stored);
      const QFileInfo info(path);
      items.push_back({info.fileName(), info.isDir() ? QStringLiteral("Sequence") : QStringLiteral("Video"),
                       QStringLiteral("open in Review"), aquatrack::ui::Glyph::Video,
                       [this, path] { reviewSequence(path); }});
    }
  if (m_review->source().isOpen())
    for (const auto &track : m_review->trackList())
      items.push_back({QStringLiteral("Track %1").arg(track.id), track.species,
                       QStringLiteral("%1 boxes, %2").arg(track.boxes).arg(track.reliability.toLower()),
                       aquatrack::ui::Glyph::Tracks, [this, id = track.id] {
                         m_appState->setCurrentPage(Page::Review);
                         m_review->openTrack(id);
                       }});
  auto *palette = new CommandPalette(std::move(items), this);
  palette->move(mapToGlobal(QPoint((width() - palette->width()) / 2, 96)));
  palette->show();
}

void MainWindow::showHelp() {
  QMessageBox::information(
      this, QStringLiteral("AquaTrack+ help"),
      QStringLiteral(
          "<b>Getting started</b><ol>"
          "<li>Create a project on the Dashboard. It holds your media and annotations.</li>"
          "<li>On the Videos page add video files (or a whole folder of them). Select several and "
          "choose <i>New sequence</i> to review them back to back as one sequence; "
          "<i>Add existing sequence</i> adds a sequence folder made earlier, including "
          "BrackishMOT ones. Double-click a sequence to see what is in it.</li>"
          "<li>Import a fish detector from your training runs on the Models page and make "
          "it active.</li>"
          "<li>Open media in Review. <i>Detect &amp; track</i> runs the detector and "
          "tracker over every frame; <i>Import annotations</i> loads ground truth "
          "(MOTChallenge gt.txt, or COCO tracking JSON such as SFISHTRACK).</li>"
          "<li>Filter by species and confidence; relabel, delete or merge tracks; save.</li>"
          "<li>Finish on the Export page: CSV for analysis or MOTChallenge for tracker "
          "benchmarks.</li></ol>"
          "<b>Navigation</b><br>"
          "The page bar at the bottom follows the workflow, left to right: Dashboard, then "
          "Videos and Models to prepare (training data sits with the models), Review and "
          "Analytics to analyse, and Export to deliver. Settings and help are in the title "
          "bar.<br><br>"
          "<b>Review controls</b><br>"
          "Space or K plays and pauses; Left/Right step one frame, Shift+Left/Right one "
          "second; Home/End jump to the ends. Click or drag the Fish activity timeline (frames "
          "with the activity under them) to seek, or click a clip in the left panel to jump "
          "to it. The camera button "
          "saves the canvas, with overlays, as an image.<br><br>"
          "The bell lists validation warnings from the latest dataset and model scans."));
}

QStringList MainWindow::recentProjects() const {
  QStringList paths;
  for (const auto &path :
       m_settingsController->settings().storage.recentProjects)
    paths << QString::fromStdString(path);
  return aquatrack::application::withoutTemporaryCopies(paths, QDir::tempPath());
}
