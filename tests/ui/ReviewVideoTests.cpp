// Video review end to end in the real main window: open a video, play it
// while measuring how long the UI thread is ever blocked, import ground
// truth, and (optionally) screenshot a real project for visual checks.
//
// Screenshots: set AQUATRACK_SCREENSHOT_DIR, and AQUATRACK_DEMO_PROJECT plus
// AQUATRACK_DEMO_MEDIA (and optionally AQUATRACK_DEMO_FRAME) to capture a real
// project instead of the generated fixture.

#include "TestSupport.h"

#include "application/controllers/ProjectController.h"
#include "application/controllers/ReviewController.h"
#include "data/media/MediaTools.h"
#include "ui/AppStyle.h"
#include "application/controllers/SettingsController.h"
#include "ui/MainWindow.h"
#include "ui/common/InspectorSections.h"
#include "ui/review/ReviewPage.h"
#include "ui/videos/VideosPage.h"

#include <QScrollBar>
#include <QScrollArea>
#include <QStyleFactory>
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QDialog>
#include <QMenu>
#include <QMenuBar>
#include <QLabel>
#include <QAction>
#include <QLineEdit>
#include <QListWidget>
#include <QTableWidget>
#include <QProcess>
#include <QPushButton>
#include <QLocale>
#include <QMouseEvent>
#include <QSlider>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>

#include <algorithm>
#include <iostream>

namespace {

template <typename Predicate>
bool waitFor(Predicate done, int milliseconds = 20000)
{
    QElapsedTimer clock;
    clock.start();
    while (!done() && clock.elapsed() < milliseconds)
        QApplication::processEvents(QEventLoop::AllEvents, 15);
    return done();
}

void settle(int milliseconds)
{
    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < milliseconds)
        QApplication::processEvents(QEventLoop::AllEvents, 15);
}

void screenshot(QWidget& window, const QString& name)
{
    const QString folder = qEnvironmentVariable("AQUATRACK_SCREENSHOT_DIR");
    if (folder.isEmpty())
        return;
    QDir().mkpath(folder);
    settle(300);
    window.grab().save(QDir(folder).filePath(name));
}

QLabel* label(QWidget& window, const char* name)
{
    return window.findChild<QLabel*>(QLatin1String(name));
}

int captureDemo()
{
    const QString project = qEnvironmentVariable("AQUATRACK_DEMO_PROJECT");
    const QString mediaPath = qEnvironmentVariable("AQUATRACK_DEMO_MEDIA");
    const int frame = qEnvironmentVariableIntValue("AQUATRACK_DEMO_FRAME");
    // AQUATRACK_DEMO_THEME: capture in "light" or "dark" (test settings only).
    {
        const QString folder = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
        QDir().mkpath(folder);
        aquatrack::application::SettingsController settings(folder + QStringLiteral("/settings.json"));
        QString error;
        (void)settings.load(&error);
        auto value = settings.settings();
        value.appearance.theme = qEnvironmentVariable("AQUATRACK_DEMO_THEME", "dark").toStdString();
        requireTest(settings.save(value, &error), "theme for the screenshots");
    }
    MainWindow window;
    window.resize(1680, 1000);
    window.show();
    window.openProject(project);
    auto* videos = window.findChild<VideosPage*>();
    auto* pages = window.findChild<QStackedWidget*>();
    pages->setCurrentIndex(1);
    waitFor([videos] { return !videos->isProbing(); }, 60000);
    screenshot(window, QStringLiteral("library-list.png"));
    videos->findChild<QPushButton*>(QStringLiteral("mediaGridView"))->click();
    screenshot(window, QStringLiteral("library-grid.png"));
    for (const auto& entry : QDir(QFileInfo(project).absoluteDir().filePath(QStringLiteral("media")))
                                 .entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (QFileInfo::exists(entry.absoluteFilePath() + QStringLiteral("/sequence.json"))) {
            videos->openFolder(entry.absoluteFilePath());
            screenshot(window, QStringLiteral("library-sequence-folder.png"));
            videos->closeFolder();
        }
    }
    window.openSequence(mediaPath);
    auto* review = window.findChild<ReviewPage*>();
    if (frame > 0)
        review->goToFrame(frame);
    settle(2500);  // frame, filmstrip thumbnails
    screenshot(window, QStringLiteral("review.png"));
    // Every tab of the right panel, with a fish picked.
    if (auto* tabs = window.findChild<aquatrack::ui::InspectorSections*>()) {
        for (int page = 1; page < tabs->pageCount(); ++page) {
            tabs->setCurrentPage(page);
            settle(100);
            screenshot(window, QStringLiteral("review-tab-%1.png").arg(page));
        }
        tabs->setCurrentPage(0);
        review->goToNextUnchecked();
        settle(700);
        review->selectAllInFrame();
        if (const auto tracks = review->trackList(); !tracks.isEmpty())
            review->openTrack(tracks.last().id);
        settle(900);
        screenshot(window, QStringLiteral("review-picked.png"));
    }
    // Edits the project it is given: only ever point this at a copy.
    if (!qEnvironmentVariable("AQUATRACK_DEMO_TOOLS").isEmpty()) {
        const QDir folder(qEnvironmentVariable("AQUATRACK_SCREENSHOT_DIR"));
        const auto action = [&window](const char* id) {
            return window.findChild<QAction*>(QStringLiteral("command.") + QLatin1String(id));
        };
        for (int round = 0; round < 3; ++round) {
            review->goToFrame(frame + 40 + round * 40);
            settle(900);
            QElapsedTimer clock;
            clock.start();
            review->toggleFrameComplete();
            std::cout << "frame complete: " << clock.elapsed() << " ms\n";
            settle(2500);  // the autosave
        }
        review->selectAllInFrame();
        review->rejectSelection();
        settle(300);
        screenshot(window, QStringLiteral("tool-undo-notice.png"));
        review->undoEdit();
        settle(2500);
        action("search")->trigger();
        auto* palette = window.findChild<QDialog*>(QStringLiteral("commandPalette"));
        requireTest(palette, "Ctrl+K opens");
        palette->findChild<QLineEdit*>(QStringLiteral("paletteField"))->setText(QStringLiteral("track"));
        screenshot(*palette, QStringLiteral("tool-search.png"));
        palette->close();
        action("activity")->trigger();
        screenshot(*window.findChild<QWidget*>(QStringLiteral("activityCentre")), QStringLiteral("tool-activity.png"));
        window.findChild<QWidget*>(QStringLiteral("activityCentre"))->hide();
        action("history")->trigger();
        auto* history = window.findChild<QDialog*>(QStringLiteral("historyDialog"));
        requireTest(history, "history opens");
        screenshot(*history, QStringLiteral("tool-history.png"));
        history->close();
        pages->setCurrentIndex(1);
        videos->findChild<QPushButton*>(QStringLiteral("mediaListView"))->click();
        videos->findChild<QTableWidget*>(QStringLiteral("mediaTable"))->selectAll();
        screenshot(window, QStringLiteral("tool-bulk.png"));
        return 0;
    }
    if (!qEnvironmentVariable("AQUATRACK_DEMO_ALL_PAGES").isEmpty()) {
        static const char* names[] = {"dashboard", "videos", "review", "analytics",
                                      "datasets",  "models", "settings", "export"};
        auto* dock = window.findChild<QWidget*>(QStringLiteral("navigationDock"));
        Q_UNUSED(dock);
        for (int index = 0; index < 8; ++index) {
            if (index == 2)
                continue;
            QMetaObject::invokeMethod(&window, [&window, index] {
                for (auto* child : window.findChildren<QObject*>())
                    if (child->inherits("NavigationDock"))
                        QMetaObject::invokeMethod(child, "pageRequested", Q_ARG(int, index));
            });
            settle(1200);
            screenshot(window, QStringLiteral("page-%1-%2.png").arg(index).arg(QLatin1String(names[index])));
            if (index == 0) {  // the cards below the fold
                window.findChild<QListWidget*>(QStringLiteral("projectSequences"))->setCurrentRow(0);
                settle(2500);
                auto* grid = window.findChild<QListWidget*>(QStringLiteral("projectMedia"));
                for (auto* up = grid->parentWidget(); up; up = up->parentWidget())
                    if (auto* area = qobject_cast<QScrollArea*>(up)) {
                        area->verticalScrollBar()->setValue(760);
                        break;
                    }
                settle(300);
                screenshot(window, QStringLiteral("page-0-dashboard-cards.png"));
            }
        }
        // The menus and the Settings window are windows of their own.
        const QDir folder(qEnvironmentVariable("AQUATRACK_SCREENSHOT_DIR"));
        for (auto* menu : window.findChild<QMenuBar*>()->findChildren<QMenu*>(Qt::FindDirectChildrenOnly)) {
            menu->popup(QPoint(20, 60));
            settle(150);
            menu->grab().save(folder.filePath(QStringLiteral("menu-%1.png").arg(menu->title().toLower())));
            menu->close();
        }
        window.findChild<QPushButton*>(QStringLiteral("settingsButton"))->click();
        settle(300);
        auto* settings = window.findChild<QDialog*>(QStringLiteral("settingsWindow"));
        auto* categories = settings->findChild<QListWidget*>(QStringLiteral("settingsCategories"));
        for (int row = 0; row < categories->count(); ++row) {
            categories->setCurrentRow(row);
            settle(100);
            settings->grab().save(folder.filePath(QStringLiteral("settings-%1.png").arg(row)));
        }
        settings->close();
        // A small laptop window.
        window.openSequence(mediaPath);
        window.resize(1280, 760);
        settle(2500);
        screenshot(window, QStringLiteral("review-small.png"));
    }
    return 0;
}

}  // namespace

int main(int argc, char* argv[])
{
    QApplication application(argc, argv);
    application.setStyle(new aquatrack::ui::AppStyle(QStyleFactory::create(QStringLiteral("Fusion"))));
    QStandardPaths::setTestModeEnabled(true);  // keep the user's settings out of it

    if (!qEnvironmentVariable("AQUATRACK_DEMO_PROJECT").isEmpty())
        return captureDemo();

    if (aquatrack::media::ffmpegTool(QStringLiteral("ffmpeg")).isEmpty()) {
        std::cout << "SKIP: FFmpeg not available\n";
        return 0;
    }
    QTemporaryDir temporary;
    requireTest(temporary.isValid(), "temporary directory");
    const QDir root(temporary.path());

    // A 1080p clip, so decode cost is realistic.
    const QString video = root.filePath(QStringLiteral("dive.mp4"));
    QProcess ffmpeg;
    ffmpeg.start(aquatrack::media::ffmpegTool(QStringLiteral("ffmpeg")),
                 {QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-y"), QStringLiteral("-f"),
                  QStringLiteral("lavfi"), QStringLiteral("-i"),
                  QStringLiteral("testsrc2=size=1920x1080:rate=30"), QStringLiteral("-frames:v"),
                  QStringLiteral("90"), QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"), video});
    requireTest(ffmpeg.waitForFinished(120000) && ffmpeg.exitCode() == 0, "generate a 1080p clip");

    QFile truth(root.filePath(QStringLiteral("gt.txt")));
    requireTest(truth.open(QIODevice::WriteOnly | QIODevice::Text), "write ground truth");
    for (int frame = 1; frame <= 90; ++frame) {
        truth.write(QStringLiteral("%1,1,%2,400,120,60,1,1,1\n").arg(frame).arg(200 + frame * 8).toUtf8());
        truth.write(QStringLiteral("%1,2,%2,700,90,50,1,1,1\n").arg(frame).arg(1500 - frame * 6).toUtf8());
    }
    truth.close();

    const QString projectPath = root.filePath(QStringLiteral("Dive/Dive.aqp"));
    {
        QDir().mkpath(root.filePath(QStringLiteral("Dive")));
        aquatrack::application::ProjectController creator;
        requireTest(creator.createProject(projectPath, QStringLiteral("Dive")), "create project");
    }

    MainWindow window;
    window.resize(1600, 960);
    window.show();
    window.openProject(projectPath);
    auto* review = window.findChild<ReviewPage*>();
    auto* pages = window.findChild<QStackedWidget*>();
    requireTest(review && pages, "review page exists");

    // ---- Opening a video is quick and shows its first frame ----------------
    QElapsedTimer opening;
    opening.start();
    window.openSequence(video);
    requireTest(opening.elapsed() < 4000, "opening a video does not decode it up front");
    requireTest(pages->currentIndex() == 2, "review opens");
    requireTest(label(window, "reviewTitle")->text() == QStringLiteral("dive"), "header names the video");
    requireTest(waitFor([&] { return review->source().isOpen(); }), "video open");

    // ---- A failed open keeps the video on screen and stays on the page ----
    // (The error dialog is closed by a timer.)
    QTimer::singleShot(600, [] {
        for (QWidget* widget : QApplication::topLevelWidgets())
            if (widget->inherits("QMessageBox"))
                widget->close();
    });
    window.openSequence(root.filePath(QStringLiteral("gone.mp4")));
    requireTest(review->source().name() == QStringLiteral("dive"), "a failed open keeps the current media");

    // ---- Playback never blocks the UI thread for long ----------------------
    // A 5 ms heartbeat timer records the longest gap between its ticks: any
    // work that blocks the UI thread (as per-frame FFmpeg calls used to, for
    // ~400 ms a frame) shows up as a long gap.
    qint64 longestStall = 0;
    QElapsedTimer heartbeat;
    heartbeat.start();
    QTimer probe;
    probe.setInterval(5);
    QObject::connect(&probe, &QTimer::timeout, [&] {
        longestStall = std::max(longestStall, heartbeat.restart());
    });
    probe.start();
    settle(900);  // the window's first full draw is not part of playback
    review->goToFrame(1);
    settle(300);
    heartbeat.restart();
    longestStall = 0;
    auto* playButton = window.findChild<QPushButton*>(QStringLiteral("transportPlay"));
    requireTest(playButton && playButton->isEnabled(), "play button available");
    playButton->click();
    settle(2500);
    playButton->click();

    // The scrubber goes to where it is clicked, and the controls sit in the
    // middle under it.
    auto* scrubber = window.findChild<QSlider*>(QStringLiteral("frameScrubber"));
    const auto clickAt = [scrubber](double share) {
        const QPointF at(scrubber->width() * share, scrubber->height() / 2.0);
        for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent event(type, at, scrubber->mapToGlobal(at), Qt::LeftButton,
                              type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(scrubber, &event);
        }
    };
    const int before = scrubber->value();
    clickAt(0.5);
    requireTest(std::abs(scrubber->value() - (scrubber->maximum() + 1) / 2) <= 1, "a click in the middle goes there");
    clickAt(1.0);
    requireTest(scrubber->value() == scrubber->maximum(), "a click at the end goes to the last frame");
    requireTest(waitFor([&] {
                    return label(window, "frameCounter")->toolTip().startsWith(
                        QStringLiteral("Frame %1 of").arg(QLocale::system().toString(scrubber->maximum())));
                }),
                "the frame on screen follows");
    const auto centre = [](const QWidget* widget) { return widget->mapToGlobal(widget->rect().center()).x(); };
    requireTest(std::abs(centre(playButton) - centre(scrubber)) <= 2, "play is in the middle under the scrubber");
    scrubber->setValue(before);
    probe.stop();
    std::cout << "longest UI stall during 1080p playback: " << longestStall << " ms\n";
    requireTest(longestStall < 120, "playback keeps the UI responsive (no frame-sized freezes)");

    // ---- A smaller picture while playing, the full one when it rests -------
    {
        auto* player = review->findChild<aquatrack::application::ReviewController*>();
        QSize shown;
        int shownFrame = 0;
        QObject::connect(player, &aquatrack::application::ReviewController::frameReady, player,
                         [&](const QImage& image, const auto&, int frame, int) {
                             shown = image.size();
                             shownFrame = frame;
                         });
        const QSize full = review->source().frameSize();
        review->setPlaybackResolution(QStringLiteral("quarter"));
        requireTest(review->playbackResolution() == QStringLiteral("quarter"), "the choice is kept");
        requireTest(waitFor([&] { return shown == full / 4; }), "the picture is decoded smaller");
        requireTest(waitFor([&] { return shown == full; }), "and shown in full once it stays");
        review->goToFrame(20);
        requireTest(waitFor([&] { return shownFrame == 20 && shown == full / 4; }) &&
                        waitFor([&] { return shownFrame == 20 && shown == full; }),
                    "the same after moving");
        playButton->click();
        requireTest(waitFor([&] { return shownFrame > 30; }) && shown == full / 4, "playback stays small");
        playButton->click();
        requireTest(waitFor([&] { return shown == full; }), "a pause sharpens it");
        const int paused = shownFrame;
        settle(400);
        requireTest(shownFrame == paused, "without moving");
        review->setPlaybackResolution(QStringLiteral("full"));
        settle(300);
        requireTest(shown == full && shownFrame == paused, "back to full on the same frame");
        QObject::disconnect(player, &aquatrack::application::ReviewController::frameReady, player, nullptr);
    }

    // ---- Ground truth import from the Review page --------------------------
    requireTest(review->importAnnotations(truth.fileName()), "import ground truth");
    requireTest(review->observations().size() == 180, "every box imported");
    requireTest(label(window, "annotationSource")->text().startsWith(QStringLiteral("Verified annotations")),
                "the header says where the boxes come from");
    review->goToFrame(45);
    settle(800);
    screenshot(window, QStringLiteral("generated-review.png"));
    return 0;
}
