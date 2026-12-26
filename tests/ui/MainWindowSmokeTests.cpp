#include "TestSupport.h"
#include "ui/AppStyle.h"
#include "ui/MainWindow.h"
#include "ui/datasets/DatasetsPage.h"
#include "ui/navigation/CommandBar.h"
#include "ui/navigation/NavigationDock.h"

#include <iostream>
#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAbstractSlider>
#include <QAbstractSpinBox>
#include <QAccessible>
#include <QComboBox>
#include <QHeaderView>
#include <QLineEdit>
#include <QScrollBar>
#include <QStyleFactory>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QLayout>
#include <QPushButton>
#include <QScreen>
#include <QEnterEvent>
#include <QLabel>
#include <QStackedWidget>
#include <QToolButton>

int main(int argc, char *argv[]) {
  QApplication app(argc, argv);
  app.setStyle(new aquatrack::ui::AppStyle(QStyleFactory::create(QStringLiteral("Fusion"))));
  MainWindow window;
  requireTest(window.windowTitle() == QStringLiteral("AquaTrack+"),
              "window title");
  auto *pages = window.findChild<QStackedWidget *>();
  requireTest(pages != nullptr, "page stack exists");
  requireTest(pages->count() == 8, "functional page count");
  requireTest(window.windowFlags().testFlag(Qt::FramelessWindowHint),
              "main window is frameless");
  for (const char *name : {"captionMinimize", "captionMaximize", "captionClose"})
    requireTest(window.findChild<QPushButton *>(QString::fromLatin1(name)) != nullptr,
                "caption button present");
  // Review can switch detectors without going to the Models page.
  auto *picker = window.findChild<QPushButton *>(QStringLiteral("detectorPicker"));
  requireTest(picker != nullptr && picker->menu() != nullptr, "detector picker beside Detect & track");
  auto *dock = window.findChild<NavigationDock *>();
  requireTest(dock != nullptr, "navigation dock exists");
  // The dock runs in workflow order and ends on Export; Settings is a
  // utility in the title bar, not a workflow step.
  const char *workflow[] = {"navDashboard", "navVideos", "navModels",
                            "navReview",    "navAnalytics", "navExport"};
  int previousSlot = -1;
  for (const char *name : workflow) {
    auto *button = dock->findChild<QPushButton *>(QString::fromLatin1(name));
    requireTest(button != nullptr, "every workflow step is in the dock");
    // Slot in the dock's row: left to right is the order the user sees.
    const int slot = button->parentWidget()->layout()->indexOf(button);
    requireTest(slot > previousSlot, "dock follows the workflow order");
    previousSlot = slot;
  }
  requireTest(dock->findChild<QPushButton *>(QStringLiteral("navSettings")) == nullptr,
              "settings is not a dock step");
  // Training data is part of "Models & data", not a step of every survey.
  requireTest(dock->findChild<QPushButton *>(QStringLiteral("navDatasets")) == nullptr,
              "datasets is reached through Models, not the dock");
  requireTest(window.findChild<QPushButton *>(QStringLiteral("settingsButton")) != nullptr,
              "settings sits in the title bar");
  requireTest(window.findChild<QPushButton *>(QStringLiteral("projectChip")) != nullptr,
              "title bar shows the project");
  const QString screenshot = qEnvironmentVariable("AQUATRACK_UI_SCREENSHOT");
  if (!screenshot.isEmpty()) {
    bool pageOk = false;
    const int requestedPage =
        qEnvironmentVariableIntValue("AQUATRACK_UI_PAGE", &pageOk);
    // Optionally load a sequence so pages are shown with real data, then
    // navigate the way a click on the dock does (page refreshes included).
    const QString sequence = qEnvironmentVariable("AQUATRACK_UI_SEQUENCE");
    if (!sequence.isEmpty())
      window.openSequence(sequence);
    // Or scan a dataset root, optionally in grid view.
    const QString datasets = qEnvironmentVariable("AQUATRACK_UI_DATASETS");
    if (!datasets.isEmpty())
      window.openDatasets(datasets);
    if (pageOk)
      emit dock->pageRequested(requestedPage);
    auto *datasetsPage = window.findChild<DatasetsPage *>();
    if (qEnvironmentVariableIsSet("AQUATRACK_UI_GRID") && datasetsPage)
      datasetsPage->setGridView(true);
    // Optional WIDTHxHEIGHT, to check layouts at the user's window size.
    const QStringList size = qEnvironmentVariable("AQUATRACK_UI_SIZE").split(QLatin1Char('x'));
    if (size.size() == 2)
      window.resize(size[0].toInt(), size[1].toInt());
    window.show();
    QElapsedTimer settle;
    settle.start();
    // Longer when thumbnails are loading.
    const int settleMs = datasets.isEmpty() ? 150 : 2500;
    while (settle.elapsed() < settleMs)
      app.processEvents(QEventLoop::AllEvents, 25);
    window.repaint();
    app.processEvents();
    requireTest(QDir().mkpath(QFileInfo(screenshot).absolutePath()),
                "screenshot directory");
    requireTest(window.grab().save(screenshot), "save UI screenshot");
    // Optionally also capture the inspector on the current dataset.
    const QString inspectShot = qEnvironmentVariable("AQUATRACK_UI_INSPECT");
    if (!inspectShot.isEmpty() && datasetsPage) {
      datasetsPage->inspectCurrent();
      auto *inspector = window.findChild<QDialog *>(QStringLiteral("datasetInspector"));
      requireTest(inspector != nullptr, "inspector opens");
      QElapsedTimer wait;
      wait.start();
      while (wait.elapsed() < 400)
        app.processEvents(QEventLoop::AllEvents, 25);
      requireTest(inspector->grab().save(inspectShot), "save inspector screenshot");
    }
    return 0;
  }

  // A maximized frameless window must stop at the taskbar, not cover it.
  window.show();
  window.showMaximized();
  QElapsedTimer settle;
  settle.start();
  while (settle.elapsed() < 400)
    app.processEvents(QEventLoop::AllEvents, 25);
  requireTest(window.isMaximized(), "window maximizes");
  const QRect available = window.screen()->availableGeometry();
  requireTest(available.contains(window.geometry()),
              "maximized frameless window stays inside the available screen area");
  window.showNormal();

  const auto pump = [&app] {
    QElapsedTimer wait;
    wait.start();
    while (wait.elapsed() < 150)
      app.processEvents(QEventLoop::AllEvents, 25);
  };
  // First run: the dashboard itself offers the first step.
  emit dock->pageRequested(0);
  window.resize(1600, 960);
  pump();
  for (const char *name : {"firstNewProject", "firstOpenProject"}) {
    auto *button = window.findChild<QPushButton *>(QString::fromLatin1(name));
    requireTest(button != nullptr && button->isVisible(), "first run offers a project button");
  }
  // Every list and table answers a right click, on every page.
  for (auto *view : window.findChildren<QAbstractItemView *>()) {
    if (qobject_cast<QHeaderView *>(view) || view->window() != &window)
      continue;  // (drop-down lists are windows of their own)
    // Only a legend: nothing in it can be picked.
    if (view->selectionMode() == QAbstractItemView::NoSelection)
      continue;
    if (view->contextMenuPolicy() != Qt::CustomContextMenu)
      std::cerr << "no right-click menu: " << view->objectName().toStdString() << " / "
                << view->accessibleName().toStdString() << " in "
                << view->parentWidget()->metaObject()->className() << "\n";
    requireTest(view->contextMenuPolicy() == Qt::CustomContextMenu, "a list without a right-click menu");
  }

  // Review: icon buttons that say their name on hover, with nothing running
  // off a small window.
  emit dock->pageRequested(2);
  pump();
  auto *open = window.findChild<QPushButton *>(QStringLiteral("reviewOpenMedia"));
  requireTest(open != nullptr && open->isVisible(), "an empty review page offers to open a video");
  auto *bar = window.findChild<CommandBar *>();
  for (auto *button : bar->findChildren<QToolButton *>())
    requireTest(button->toolButtonStyle() == Qt::ToolButtonIconOnly && !button->icon().isNull() &&
                    !button->accessibleName().isEmpty(),
                "commands are named icons");
  auto *tool = bar->findChild<QToolButton *>();
  QEnterEvent enter(QPointF(5, 5), QPointF(5, 5), tool->mapToGlobal(QPointF(5, 5)));
  QApplication::sendEvent(tool, &enter);
  pump();
  bool named = false;
  for (auto *label : app.allWidgets())
    if (auto *hint = qobject_cast<QLabel *>(label); hint && hint->isVisible() && hint->text() == tool->accessibleName())
      named = true;
  requireTest(named, "hovering a command shows its name");
  auto *log = window.findChild<QStackedWidget *>(QStringLiteral("reviewLowerPages"));
  requireTest(log != nullptr && log->isVisible(), "a tall window shows the log");
  window.resize(1280, 760);
  pump();
  for (auto *button : bar->findChildren<QToolButton *>())
    requireTest(button->geometry().right() <= bar->width(), "no command runs off the bar");
  requireTest(!log->isVisible(), "a short window gives the log's room to the picture");
  window.resize(1600, 960);
  pump();
  requireTest(log->isVisible(), "it comes back with the room");

  // A report covers the whole project, so it is one click away on every page.
  auto *dockForReport = window.findChild<NavigationDock *>();
  requireTest(dockForReport != nullptr, "the pages");
  for (const int page : {0, 1, 2, 3, 4, 5, 7}) {
    emit dockForReport->pageRequested(page);
    pump();
    bool offered = false;
    for (auto *button : bar->findChildren<QToolButton *>())
      offered = offered || (button->isVisible() && button->accessibleName().contains(QStringLiteral("eport")) &&
                            button->accessibleName().contains(QStringLiteral("Generate")));
    requireTest(offered, "every page offers the report");
  }
  emit dockForReport->pageRequested(2);
  pump();

  // Screen readers: every control says what it is.
  QStringList nameless;
  for (auto *widget : window.findChildren<QWidget *>()) {
    if (!qobject_cast<QAbstractButton *>(widget) && !qobject_cast<QComboBox *>(widget) &&
        !qobject_cast<QAbstractSlider *>(widget) && !qobject_cast<QLineEdit *>(widget) &&
        !qobject_cast<QAbstractSpinBox *>(widget) && !qobject_cast<QAbstractItemView *>(widget))
      continue;
    // Qt's own parts of a control are read out with the control.
    if (qobject_cast<QScrollBar *>(widget) || widget->objectName().startsWith(QLatin1String("qt_")) ||
        qobject_cast<QHeaderView *>(widget) || qobject_cast<QAbstractSpinBox *>(widget->parentWidget()) ||
        qobject_cast<QComboBox *>(widget->parentWidget()) || widget->inherits("QTableCornerButton") ||
        widget->inherits("QComboBoxListView"))
      continue;
    auto *face = QAccessible::queryAccessibleInterface(widget);
    if (face && face->text(QAccessible::Name).trimmed().isEmpty()) {
      QString path;
      for (QWidget *w = widget; w && path.size() < 200; w = w->parentWidget())
        path += QStringLiteral(" < %1#%2").arg(QString::fromLatin1(w->metaObject()->className()), w->objectName());
      nameless << QStringLiteral("[%1]%2").arg(widget->toolTip(), path);
    }
  }
  for (const auto &item : nameless)
    std::cerr << item.toStdString() << '\n';
  requireTest(nameless.isEmpty(), "every control has a name for screen readers");
  return 0;
}
