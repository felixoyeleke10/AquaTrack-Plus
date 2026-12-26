// The app's commands: the menu bar (File, Edit, Selection, View, Help) and
// each page's command bar. Every command is one QAction, defined once here,
// that runs what the page's own button or shortcut runs - so the menu, the
// bar and the page can never disagree about what a command does or whether
// it is available.

#include "ui/MainWindow.h"

#include "application/AppState.h"
#include "application/controllers/ProjectController.h"
#include "ui/AppTheme.h"
#include "ui/analytics/AnalyticsPage.h"
#include "ui/dashboard/DashboardPage.h"
#include "ui/datasets/DatasetsPage.h"
#include "ui/export/ExportPage.h"
#include "ui/models/ModelsPage.h"
#include "ui/navigation/AppHeader.h"
#include "ui/navigation/CommandBar.h"
#include "ui/navigation/NavigationDock.h"
#include "ui/review/ReviewPage.h"
#include "ui/videos/VideosPage.h"
#include "ui/common/ContextMenu.h"

#include <QAction>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QStackedWidget>

using aquatrack::ui::Glyph;
using Page = aquatrack::application::AppState::Page;

QAction *MainWindow::command(const QString &id, const QString &text, Glyph glyph,
                             const QString &keys, std::function<void()> run) {
  // Menus show text as written ("&&" for a literal ampersand); there are no
  // mnemonic underlines, which read as dated in the title bar.
  auto *action = new QAction(text, this);
  action->setObjectName(QStringLiteral("command.") + id);
  // One quiet outline style throughout, brighter under the pointer: a row of
  // differently coloured icons gives no hint of which one matters.
  namespace palette = aquatrack::ui::palette;
  action->setIcon(aquatrack::ui::glyphIcon(glyph, 20, palette::TextSecondary, palette::TextPrimary));
  action->setProperty("glyph", int(glyph));
  QString plain = text;
  plain.replace(QStringLiteral("&&"), QStringLiteral("&")).remove(QStringLiteral("…"));
  action->setToolTip(keys.isEmpty() ? plain : QStringLiteral("%1  (%2)").arg(plain, keys));
  // The key is shown beside the menu entry. Page keys (A, R, V, Ctrl+Z...)
  // are bound by the page they act on, so they work from its widgets; only
  // window-wide keys (Ctrl+N, Ctrl+1...) are bound to the action itself.
  if (!keys.isEmpty())
    action->setText(text + QLatin1Char('\t') + keys);
  connect(action, &QAction::triggered, this, [run = std::move(run)] { run(); });
  m_commands.insert(id, action);
  return action;
}

void MainWindow::buildCommands() {
  const auto goTo = [this](Page page) {
    return [this, page] { emit m_dock->pageRequested(static_cast<int>(page)); };
  };
  const auto bind = [](QAction *action, const QKeySequence &keys) {
    action->setShortcut(keys);
    action->setShortcutContext(Qt::WindowShortcut);
    if (!keys.isEmpty())
      action->setToolTip(QStringLiteral("%1  (%2)").arg(action->toolTip(),
                                                         keys.toString(QKeySequence::NativeText)));
    return action;
  };

  // ---- File ------------------------------------------------------------
  auto *newProject = bind(command(QStringLiteral("newProject"), QStringLiteral("New project…"),
                                  Glyph::NewFile, {}, [this] { emit m_dashboard->newProjectRequested(); }),
                          QKeySequence::New);
  auto *openProject =
      bind(command(QStringLiteral("openProject"), QStringLiteral("Open project…"), Glyph::Files, {},
                   [this] { emit m_dashboard->openProjectRequested(); }),
           QKeySequence::Open);
  auto *saveProject =
      bind(command(QStringLiteral("saveProject"), QStringLiteral("Save project"), Glyph::Save, {},
                   [this] { emit m_dashboard->saveProjectRequested(); }),
           QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S));
  auto *addVideos = command(QStringLiteral("addVideos"), QStringLiteral("Add videos…"), Glyph::Video, {},
                            [this] { emit m_dashboard->addVideosRequested(); });
  auto *addFolder = command(QStringLiteral("addFolder"), QStringLiteral("Add video folder…"),
                            Glyph::AddFolder, {}, [this] { emit m_videos->addVideoFolderRequested(); });
  auto *addSequenceFolderCommand =
      command(QStringLiteral("addSequenceFolder"), QStringLiteral("Add sequence folder…"), Glyph::SequenceFolder, {},
              [this] { addSequenceFolder(); });
  addSequenceFolderCommand->setToolTip(QStringLiteral("Add sequence folder: an AquaTrack sequence of videos, "
                                               "or a BrackishMOT / MOTChallenge folder of frames"));
  // On the Videos page it makes the sequence from the videos selected there.
  auto *newSequence = command(QStringLiteral("newSequence"), QStringLiteral("New sequence…"), Glyph::NewSequence,
                              {}, [this] {
                                if (m_pages->currentIndex() == int(Page::Videos))
                                  emit m_videos->createSequenceRequested(m_videos->selectedVideoPaths());
                                else
                                  emit m_dashboard->createSequenceRequested();
                              });
  connect(m_videos, &VideosPage::selectionChanged, newSequence, [newSequence](int videos) {
    newSequence->setToolTip(videos >= 2 ? QStringLiteral("New sequence from the %1 selected videos").arg(videos)
                                        : QStringLiteral("New sequence: videos played back to back"));
  });
  auto *addFromDatasets =
      command(QStringLiteral("addFromDatasets"), QStringLiteral("Add from datasets…"), Glyph::Datasets, {},
              [this] { emit m_videos->addFromDatasetRequested(); });
  auto *importAnnotations =
      command(QStringLiteral("importAnnotations"), QStringLiteral("Import annotations…"), Glyph::Import,
              {}, [this] { m_review->importAnnotationsFromFile(); });
  auto *exportData = command(QStringLiteral("export"), QStringLiteral("Export…"), Glyph::Export, {},
                             [this] { emit m_dashboard->exportRequested(); });
  auto *blindCopy = command(QStringLiteral("blindCopy"), QStringLiteral("Blind copy for a second reviewer…"),
                            Glyph::NewFile, {}, [this] { createBlindCopy(); });
  auto *compare = command(QStringLiteral("compareReviewers"), QStringLiteral("Compare with a second reviewer…"),
                          Glyph::Files, {}, [this] { compareReviewers(); });
  auto *quit = bind(command(QStringLiteral("exit"), QStringLiteral("Exit"), Glyph::Close, {},
                            [this] { close(); }),
                    QKeySequence::Quit);

  // ---- Edit (the open media's annotations) -------------------------------
  auto *undo = command(QStringLiteral("undo"), QStringLiteral("Undo"), Glyph::Undo, QStringLiteral("Ctrl+Z"),
                       [this] { m_review->undoEdit(); });
  auto *redo = command(QStringLiteral("redo"), QStringLiteral("Redo"), Glyph::Redo, QStringLiteral("Ctrl+Y"),
                       [this] { m_review->redoEdit(); });
  auto *accept = command(QStringLiteral("accept"), QStringLiteral("Accept track"), Glyph::Accept,
                         QStringLiteral("A"), [this] { m_review->acceptSelection(); });
  auto *reject = command(QStringLiteral("reject"), QStringLiteral("Reject track"), Glyph::Reject,
                         QStringLiteral("R"), [this] { m_review->rejectSelection(); });
  auto *split = command(QStringLiteral("split"), QStringLiteral("Split track here"), Glyph::Split, {},
                        [this] { m_review->splitSelectedTrackHere(); });
  auto *relabel = command(QStringLiteral("relabel"), QStringLiteral("Relabel species…"), Glyph::Relabel,
                          {}, [this] { m_review->relabelSelectedBox(); });
  reject->setToolTip(QStringLiteral("Reject track (R): it is not a fish, so delete it from every frame"));
  auto *deleteTrack = command(QStringLiteral("deleteTrack"), QStringLiteral("Delete track"), Glyph::Trash,
                              QStringLiteral("Del"), [this] { m_review->rejectSelection(); });
  deleteTrack->setToolTip(QStringLiteral("Delete track (Del): remove this ID from every frame"));
  auto *deleteBox = command(QStringLiteral("deleteBox"), QStringLiteral("Delete box in this frame only"),
                            Glyph::Trash, QStringLiteral("Shift+Del"),
                            [this] { m_review->deleteSelectedBox(); });
  auto *saveEdits = command(QStringLiteral("saveEdits"), QStringLiteral("Save changes"), Glyph::Save,
                            QStringLiteral("Ctrl+S"), [this] { m_review->saveEdits(); });
  auto *frameComplete =
      command(QStringLiteral("frameComplete"), QStringLiteral("Frame complete"), Glyph::FrameDone,
              QStringLiteral("F"), [this] { m_review->toggleFrameComplete(); });
  frameComplete->setCheckable(true);
  frameComplete->setToolTip(QStringLiteral("Frame complete (F): every fish in this frame is boxed "
                                           "and checked; its boxes are verified and its picture "
                                           "is saved for training. Again to unmark."));
  auto *exportTraining =
      command(QStringLiteral("exportTraining"), QStringLiteral("Export for retraining…"), Glyph::TrainingSet,
              {}, [this] { m_review->exportForRetraining(); });
  exportTraining->setToolTip(QStringLiteral("Export every complete frame in the project as a "
                                            "training set (images and boxes, YOLO format)"));
  auto *retrain = command(QStringLiteral("retrain"), QStringLiteral("Retrain model…"), Glyph::Train, {},
                          [this] { showRetraining(); });
  retrain->setToolTip(QStringLiteral("Retrain model: teach the detector with your complete frames, and see "
                                     "whether it got better"));
  auto *settings = bind(command(QStringLiteral("settings"), QStringLiteral("Settings…"), Glyph::Settings,
                                {}, [this] { openSettings(); }),
                        QKeySequence(Qt::CTRL | Qt::Key_Comma));

  // ---- Selection (fish in the picture, tools) ----------------------------
  auto *selectTool = command(QStringLiteral("selectTool"), QStringLiteral("Select tool"), Glyph::Cursor,
                             QStringLiteral("V"), [this] { m_review->setDrawTool(false); });
  auto *drawTool = command(QStringLiteral("drawTool"), QStringLiteral("Draw box tool"), Glyph::Annotations,
                           QStringLiteral("B"), [this] { m_review->setDrawTool(true); });
  selectTool->setCheckable(true);
  drawTool->setCheckable(true);
  auto *selectAll = command(QStringLiteral("selectAll"), QStringLiteral("Select all fish in frame"),
                            Glyph::Species, QStringLiteral("Ctrl+A"), [this] { m_review->selectAllInFrame(); });
  auto *clearSelection = command(QStringLiteral("clearSelection"), QStringLiteral("Clear selection"),
                                 Glyph::Close, {}, [this] { m_review->clearFishSelection(); });
  auto *duplicates = command(QStringLiteral("findDuplicates"), QStringLiteral("Find duplicate boxes"),
                             Glyph::Merge, QString(), [this] { m_review->showDuplicates(); });
  auto *nextDoubtful = command(QStringLiteral("nextDoubtful"), QStringLiteral("Next doubtful track"),
                               Glyph::ArrowRight, QStringLiteral("N"), [this] { m_review->stepDoubtful(1); });
  auto *previousDoubtful =
      command(QStringLiteral("previousDoubtful"), QStringLiteral("Previous doubtful track"), Glyph::ArrowLeft,
              QStringLiteral("Shift+N"), [this] { m_review->stepDoubtful(-1); });

  // ---- Review page tools that are not edits -------------------------------
  auto *detect = command(QStringLiteral("detect"), QStringLiteral("Detect && track…"), Glyph::Detect, {},
                         [this] { emit m_review->analyzeRequested(); });
  auto *snapshot = command(QStringLiteral("snapshot"), QStringLiteral("Save a snapshot"), Glyph::Camera, {},
                           [this] { m_review->saveSnapshot(); });

  // ---- Other pages ---------------------------------------------------------
  auto *exportSummary =
      command(QStringLiteral("exportSummary"), QStringLiteral("Export summary…"), Glyph::Export, {},
              [this] { emit m_analytics->exportSummaryRequested(); });
  auto *scanDatasets = command(QStringLiteral("scanDatasets"), QStringLiteral("Scan for datasets…"),
                               Glyph::Search, {}, [this] { emit m_datasets->scanRequested(); });
  auto *refreshDatasets = command(QStringLiteral("refreshDatasets"), QStringLiteral("Refresh datasets"),
                                  Glyph::Refresh, {}, [this] { emit m_datasets->refreshRequested(); });
  auto *importRuns = command(QStringLiteral("importRuns"), QStringLiteral("Import training runs…"),
                             Glyph::AddFolder, {}, [this] { emit m_models->importRunsRequested(); });
  auto *importWeights = command(QStringLiteral("importWeights"), QStringLiteral("Import model weights…"),
                                Glyph::Import, {}, [this] { emit m_models->importWeightsRequested(); });
  auto *scanModels = command(QStringLiteral("scanModels"), QStringLiteral("Scan for models…"),
                             Glyph::Search, {}, [this] { emit m_models->scanRequested(); });
  auto *refreshModels = command(QStringLiteral("refreshModels"), QStringLiteral("Refresh models"),
                                Glyph::Refresh, {}, [this] { emit m_models->refreshRequested(); });
  auto *exportCsv = command(QStringLiteral("exportCsv"), QStringLiteral("Export CSV…"), Glyph::Export, {},
                            [this] {
                              if (m_exportStale)
                                refreshExport();
                              m_export->exportAs(ExportPage::Format::Csv);
                            });
  auto *exportMot = command(QStringLiteral("exportMot"), QStringLiteral("Export MOTChallenge…"),
                            Glyph::Tracks, {}, [this] {
                              if (m_exportStale)
                                refreshExport();
                              m_export->exportAs(ExportPage::Format::MotChallenge);
                            });

  // ---- View ----------------------------------------------------------------
  struct Destination {
    const char *id;
    const char *text;
    Glyph glyph;
    Page page;
    Qt::Key key;
  };
  const Destination destinations[] = {
      {"goDashboard", "Dashboard", Glyph::Dashboard, Page::Dashboard, Qt::Key_1},
      {"goVideos", "Videos", Glyph::Video, Page::Videos, Qt::Key_2},
      {"goReview", "Review", Glyph::Review, Page::Review, Qt::Key_3},
      {"goAnalytics", "Analytics", Glyph::Analytics, Page::Analytics, Qt::Key_4},
      {"goDatasets", "Training data", Glyph::Datasets, Page::Datasets, Qt::Key_5},
      {"goModels", "Models", Glyph::Models, Page::Models, Qt::Key_6},
      {"goExport", "Export", Glyph::Export, Page::Export, Qt::Key_7},
  };
  QList<QAction *> pages;
  for (const auto &destination : destinations)
    pages << bind(command(QString::fromLatin1(destination.id), QString::fromLatin1(destination.text),
                          destination.glyph, {}, goTo(destination.page)),
                  QKeySequence(Qt::CTRL | destination.key));
  auto *fullScreen = bind(command(QStringLiteral("fullScreen"), QStringLiteral("Full screen"), Glyph::Fullscreen,
                                  {}, [this] { isFullScreen() ? showNormal() : showFullScreen(); }),
                          QKeySequence(Qt::Key_F11));

  auto *search = bind(command(QStringLiteral("search"), QStringLiteral("Search everything…"), Glyph::Search, {},
                              [this] { showPalette(); }),
                      QKeySequence(Qt::CTRL | Qt::Key_K));
  auto *activity = command(QStringLiteral("activity"), QStringLiteral("Activity and warnings"), Glyph::Bell, {},
                           [this] { showWarnings(); });
  auto *history = command(QStringLiteral("history"), QStringLiteral("Project history…"), Glyph::History, {},
                          [this] { showHistory(); });
  auto *report = bind(command(QStringLiteral("report"), QStringLiteral("Generate report…"), Glyph::Report, {},
                              [this] { showReport(); }),
                      QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R));
  report->setToolTip(QStringLiteral("Generate report (Ctrl+Shift+R): PDF, Word or CSV of the project and everything done in it"));

  // ---- Help ------------------------------------------------------------------
  auto *help = bind(command(QStringLiteral("help"), QStringLiteral("AquaTrack+ help"), Glyph::Help, {},
                            [this] { showHelp(); }),
                    QKeySequence::HelpContents);
  auto *shortcuts = command(QStringLiteral("shortcuts"), QStringLiteral("Keyboard shortcuts"), Glyph::Keyboard, {},
                            [this] { showShortcuts(); });

  // Window-wide keys work from anywhere in the window.
  for (QAction *action : std::as_const(m_commands))
    if (!action->shortcut().isEmpty())
      addAction(action);

  // ---- The menu bar ----------------------------------------------------------
  auto *bar = new QMenuBar;
  bar->setNativeMenuBar(false);
  auto *file = bar->addMenu(QStringLiteral("File"));
  file->addActions({newProject, openProject, saveProject});
  file->addSeparator();
  file->addActions({addVideos, addFolder, addSequenceFolderCommand, newSequence, addFromDatasets});
  file->addSeparator();
  file->addAction(report);
  file->addSeparator();
  file->addActions({importAnnotations, exportData, exportTraining, retrain});
  file->addSeparator();
  file->addActions({blindCopy, compare});
  file->addSeparator();
  file->addAction(quit);
  auto *edit = bar->addMenu(QStringLiteral("Edit"));
  edit->addActions({undo, redo});
  edit->addSeparator();
  edit->addActions({accept, reject, split, frameComplete});
  edit->addSeparator();
  edit->addActions({relabel, deleteTrack, deleteBox});
  edit->addSeparator();
  edit->addActions({saveEdits, settings});
  auto *selection = bar->addMenu(QStringLiteral("Selection"));
  selection->addActions({selectTool, drawTool});
  selection->addSeparator();
  selection->addActions({selectAll, clearSelection});
  selection->addSeparator();
  selection->addActions({nextDoubtful, previousDoubtful, duplicates});
  auto *view = bar->addMenu(QStringLiteral("View"));
  view->addAction(search);
  view->addSeparator();
  view->addActions(pages);
  view->addSeparator();
  view->addActions({history, activity});
  view->addSeparator();
  view->addAction(fullScreen);
  auto *helpMenu = bar->addMenu(QStringLiteral("Help"));
  helpMenu->addActions({help, shortcuts});
  for (auto *menu : bar->findChildren<QMenu *>(Qt::FindDirectChildrenOnly))
    aquatrack::ui::roundMenu(menu);
  m_header->setMenuBar(bar);

  // ---- Each page's command bar ----------------------------------------------
  // The usual next step on a page, filled so it is found first.
  addVideos->setProperty("barPrimary", true);
  importRuns->setProperty("barPrimary", true);
  exportSummary->setProperty("barPrimary", true);
  scanDatasets->setProperty("barPrimary", true);
  m_pageCommands[int(Page::Dashboard)] = {newProject, openProject, saveProject, nullptr,
                                          addVideos,  addFolder,   addSequenceFolderCommand, newSequence,
                                          nullptr,    report,      exportData};
  m_pageCommands[int(Page::Videos)] = {addVideos, addFolder, addSequenceFolderCommand, addFromDatasets, newSequence};
  // One home per action: what is here is not repeated on the page. (Detect
  // & track keeps its split button in the Review header, which also picks
  // the model; the snapshot camera sits with the video's transport.)
  m_pageCommands[int(Page::Review)] = {selectTool,       drawTool,     nullptr, accept,  reject,
                                       split,            deleteTrack,  relabel, nullptr, frameComplete,
                                       exportTraining,   nullptr,      undo,    redo,    nullptr,
                                       previousDoubtful, nextDoubtful, nullptr, importAnnotations};
  m_pageCommands[int(Page::Analytics)] = {exportSummary};
  m_pageCommands[int(Page::Datasets)] = {scanDatasets, refreshDatasets, nullptr, addFromDatasets};
  m_pageCommands[int(Page::Models)] = {importRuns, importWeights, nullptr, retrain, nullptr, scanModels, refreshModels};
  // The Export page's format cards carry their own export buttons.
  m_pageCommands[int(Page::Export)] = {};
  Q_UNUSED(exportCsv);
  Q_UNUSED(exportMot);

  // Last on every page: a report covers all of them.
  for (auto &commands : m_pageCommands) {
    if (commands.contains(report))
      continue;
    if (!commands.isEmpty())
      commands << nullptr;
    commands << report;
  }

  connect(m_review, &ReviewPage::commandStateChanged, this, &MainWindow::refreshCommandState);
}

void MainWindow::showCommandsFor(int page) {
  m_commandBar->setActions(m_pageCommands.value(page));
  refreshCommandState();
}

void MainWindow::refreshCommandState() {
  if (m_commands.isEmpty())
    return;
  const bool project = m_projectController->project() != nullptr;
  const bool onReview = m_pages->currentIndex() == int(Page::Review);
  const auto state = m_review->commandState();
  const auto enable = [this](const char *id, bool on) {
    if (auto *action = m_commands.value(QString::fromLatin1(id)); action && action->isEnabled() != on)
      action->setEnabled(on);
  };
  enable("history", project);
  enable("report", project);
  for (const char *id : {"exportCsv", "exportMot"})
    enable(id, m_review->hasObservations());
  enable("saveProject", project && (m_projectController->isDirty() || m_review->hasChangesToSave()));
  for (const char *id : {"addVideos", "addFolder", "addSequenceFolder", "newSequence", "addFromDatasets"})
    enable(id, project);
  enable("importAnnotations", state.mediaOpen);
  // Edits act on the media open in Review.
  const bool editing = onReview && state.editable;
  enable("undo", editing && state.canUndo);
  enable("redo", editing && state.canRedo);
  for (const char *id : {"accept", "reject", "deleteTrack"})
    enable(id, editing && state.selected > 0);
  enable("split", editing && state.selected == 1);
  enable("relabel", editing && state.boxSelected);
  enable("deleteBox", editing && state.boxSelected);
  enable("saveEdits", m_review->hasChangesToSave());
  enable("frameComplete", editing);
  enable("exportTraining", project);
  enable("retrain", project);
  if (auto *frameDone = m_commands.value(QStringLiteral("frameComplete"));
      frameDone->isChecked() != state.frameComplete)
    frameDone->setChecked(state.frameComplete);
  enable("selectTool", onReview && state.mediaOpen);
  enable("drawTool", editing);
  enable("selectAll", onReview && state.mediaOpen);
  enable("clearSelection", onReview && state.selected > 0);
  enable("findDuplicates", onReview && m_review->hasObservations());
  enable("nextDoubtful", onReview && (state.queue > 0 || state.unchecked));
  enable("previousDoubtful", onReview && state.queue > 0);
  enable("detect", onReview && state.mediaOpen);
  enable("snapshot", onReview && state.mediaOpen);
  if (m_commands.value(QStringLiteral("drawTool"))->isChecked() != state.drawTool) {
    m_commands.value(QStringLiteral("selectTool"))->setChecked(!state.drawTool);
    m_commands.value(QStringLiteral("drawTool"))->setChecked(state.drawTool);
  }
  // Name the verdict by what it would act on (renamed only when that
  // changes: this runs on every frame of playback).
  const QString what = state.selected > 1 ? QStringLiteral("%1 tracks").arg(state.selected)
                                          : QStringLiteral("track");
  const auto rename = [this](const char *id, const QString &text) {
    auto *action = m_commands.value(QString::fromLatin1(id));
    if (action->text() != text)
      action->setText(text);
  };
  rename("accept", QStringLiteral("Accept %1\tA").arg(what));
  rename("reject", QStringLiteral("Reject %1\tR").arg(what));
  rename("deleteTrack", QStringLiteral("Delete %1\tDel").arg(what));
}

void MainWindow::showShortcuts() {
  QMessageBox::information(
      this, QStringLiteral("Keyboard shortcuts"),
      QStringLiteral(
          "<b>Anywhere</b><br>"
          "Ctrl+N new project &nbsp;·&nbsp; Ctrl+O open &nbsp;·&nbsp; Ctrl+Shift+S save project<br>"
          "Ctrl+K search commands, videos and tracks<br>"
          "Ctrl+1–7 go to a page &nbsp;·&nbsp; Ctrl+, settings &nbsp;·&nbsp; F11 full screen "
          "&nbsp;·&nbsp; F1 help<br><br>"
          "<b>Review: playing</b><br>"
          "Space or K play / pause &nbsp;·&nbsp; ← → one frame &nbsp;·&nbsp; "
          "Shift+← → one second &nbsp;·&nbsp; Home / End<br><br>"
          "<b>Review: fish</b><br>"
          "V select tool &nbsp;·&nbsp; B draw box tool (each box is a new fish) &nbsp;·&nbsp; Esc cancel a drag<br>"
          "Click a fish to select it; Shift or Ctrl+click to add or remove one<br>"
          "A accept &nbsp;·&nbsp; R or Delete removes the selected IDs from every frame<br>"
          "Shift+Delete removes only the box in this frame<br>"
          "N / Shift+N next / previous doubtful track &nbsp;·&nbsp; Ctrl+A select every fish in frame<br>"
          "F frame complete (every fish boxed and checked: its picture is saved for training)<br>"
          "Ctrl+Z undo &nbsp;·&nbsp; Ctrl+Y redo &nbsp;·&nbsp; Ctrl+S save now (edits also save "
          "themselves)<br>"
          "Right-click a fish, the picture or a list for more"));
}
