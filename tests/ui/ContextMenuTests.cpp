// Right-click menus, deleting a fish, and what is left to check along the
// timeline.
#include "TestSupport.h"

#include "data/media/MediaTools.h"
#include "data/observations/JsonObservationRepository.h"
#include "ui/common/ContextMenu.h"
#include "ui/review/ReviewPage.h"
#include "ui/review/center/ReviewLine.h"
#include "ui/review/center/video/SequenceView.h"
#include "ui/videos/VideosPage.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDir>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QSlider>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTemporaryDir>

#include <functional>
#include <iostream>
#include <set>

namespace {

bool waitFor(const std::function<bool()>& done)
{
    QElapsedTimer clock;
    clock.start();
    while (!done() && clock.elapsed() < 20000)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

QPointer<QMenu> rightClick(QWidget* widget, const QPoint& at)
{
    QContextMenuEvent event(QContextMenuEvent::Mouse, at, widget->mapToGlobal(at));
    QApplication::sendEvent(widget, &event);
    return qobject_cast<QMenu*>(QApplication::activePopupWidget());
}

QPointer<QMenu> rightClickRow(QAbstractItemView* view, int row)
{
    return rightClick(view->viewport(), view->visualRect(view->model()->index(row, 0)).center());
}

QAction* entry(const QMenu* menu, const QString& text)
{
    if (menu)
        for (auto* action : menu->actions())
            if (action->text().startsWith(text))
                return action;
    return nullptr;
}

void choose(QPointer<QMenu> menu, const QString& text)
{
    auto* action = entry(menu, text);
    requireTest(action && action->isEnabled(), "the menu offers it");
    menu->close();
    action->trigger();
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

}  // namespace

int main(int argc, char* argv[])
{
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);

    // ---- The shared menu --------------------------------------------------
    {
        QListWidget list;
        list.setSelectionMode(QAbstractItemView::ExtendedSelection);
        list.addItems({"one", "two", "three"});
        list.resize(200, 300);
        list.show();
        QList<int> asked;
        aquatrack::ui::setContextMenu(&list, [&](QMenu& menu, const QModelIndex& index) {
            asked << (index.isValid() ? index.row() : -1);
            if (index.isValid())
                menu.addAction("Do it");
        });
        list.setCurrentRow(0);
        auto menu = rightClickRow(&list, 2);
        requireTest(menu && asked == QList<int>{2} && list.selectedItems().size() == 1 && list.currentRow() == 2,
                    "the row under the pointer is the one meant");
        menu->close();
        list.selectAll();
        menu = rightClickRow(&list, 1);
        requireTest(menu && list.selectedItems().size() == 3, "a selection is kept when clicked inside it");
        menu->close();
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        requireTest(!menu, "a closed menu is gone");
        requireTest(!rightClick(list.viewport(), {20, 280}) && asked.last() == -1, "nothing to offer: no empty menu");
    }

    // ---- The Videos page: the row clicked, not the one selected before ----
    {
        VideosPage videos;
        videos.resize(1200, 700);
        videos.show();
        auto* table = videos.findChild<QTableWidget*>("mediaTable");
        requireTest(table, "the table");
        auto menu = rightClick(table->viewport(), {40, table->viewport()->height() - 5});
        requireTest(entry(menu, "Add videos") && !entry(menu, "Remove"), "empty space offers adding, never removing");
        bool asked = false;
        QObject::connect(&videos, &VideosPage::addMediaRequested, &videos, [&] { asked = true; });
        choose(menu, "Add videos");
        requireTest(asked, "and it works");
    }

    // ---- The line that shows what is left ----------------------------------
    {
        QImage image(100, 11, QImage::Format_RGB32);
        image.fill(Qt::black);
        QVector<aquatrack::ui::FrameReview> frames(400);
        for (int at = 0; at < 100; ++at)
            frames[at] = {4, 4, false};    // nothing checked
        for (int at = 100; at < 200; ++at)
            frames[at] = {4, 0, false};    // all checked
        frames[250] = {10, 1, false};      // one box left, alone among empty frames
        QPainter painter(&image);
        aquatrack::ui::paintReviewLine(painter, QRectF(0, 0, 100, 11), frames);
        painter.end();
        const auto thickness = [&](int x) {
            int rows = 0;
            for (int y = 0; y < image.height(); ++y)
                rows += image.pixelColor(x, y) != QColor(Qt::black);
            return rows;
        };
        requireTest(thickness(10) > thickness(35) && thickness(35) > 0, "unchecked is thicker than checked");
        const QColor left = image.pixelColor(10, 5);
        const QColor done = image.pixelColor(35, 5);
        requireTest(left.red() > left.green() && done.green() > done.red(), "red is left, green is done");
        const QColor none = image.pixelColor(90, 5);
        const QColor partly = image.pixelColor(62, 5);
        requireTest(none != left && none != done, "nothing to check is neither");
        requireTest(partly != none && partly != done && thickness(62) > thickness(35) && thickness(62) < thickness(10),
                    "a single unchecked box is not lost between empty frames");
    }

    const QString tool = aquatrack::media::ffmpegTool("ffmpeg");
    if (tool.isEmpty()) {
        std::cout << "SKIPPED the review part: ffmpeg not found\n";
        return 0;
    }

    // ---- Review -------------------------------------------------------------
    QTemporaryDir temporary;
    const QDir root(temporary.path());
    const QString video = root.filePath("dive.mp4");
    QProcess ffmpeg;
    ffmpeg.start(tool, {"-v", "error", "-y", "-f", "lavfi", "-i", "testsrc=size=640x360:rate=10", "-frames:v", "20",
                        "-pix_fmt", "yuv420p", video});
    requireTest(ffmpeg.waitForFinished(60000) && ffmpeg.exitCode() == 0, "generate a clip");
    const QString store = root.filePath("observations.json");
    {
        // Tracks 1, 2 and 3 in frames 1 to 10; track 1 is checked.
        std::vector<aquatrack::domain::Observation> boxes;
        for (int frame = 1; frame <= 10; ++frame)
            for (int track = 1; track <= 3; ++track) {
                aquatrack::domain::Observation item;
                item.id = "dive:" + std::to_string(frame) + ":" + std::to_string(track);
                item.videoId = "dive";
                item.frameIndex = frame;
                item.timestampMs = (frame - 1) * 100;
                item.localTrackId = track;
                item.box = {track * 120.0F, 100, track * 120.0F + 60, 160};
                item.className = "Fish";
                item.confidence = 0.9F;
                item.humanVerified = track == 1;
                boxes.push_back(item);
            }
        aquatrack::data::JsonObservationRepository repository(store);
        std::string error;
        requireTest(repository.open(error) && repository.replaceObservationsForVideo("dive", boxes, error), "store");
    }
    ReviewPage page;
    page.resize(1500, 950);
    page.show();
    requireTest(page.setObservationStore(store) && page.loadSequence(video), "open");
    auto* fish = page.findChild<QListWidget*>("frameObservations");
    auto* scrubber = page.findChild<QSlider*>("frameScrubber");
    requireTest(fish && scrubber && waitFor([&] { return page.currentFrame() == 1 && fish->count() == 3; }), "three fish");
    const auto framesOf = [&page](int track) {
        std::set<int> frames;
        for (const auto& item : page.observations())
            if (item.localTrackId == track)
                frames.insert(int(item.frameIndex));
        return frames;
    };
    const auto rowOf = [fish](int track) {
        for (int row = 0; row < fish->count(); ++row)
            if (fish->item(row)->data(Qt::UserRole).toString().endsWith(QStringLiteral(":%1").arg(track)))
                return row;
        return -1;
    };

    // One box only, and only the one that was clicked, though the video has
    // moved on since.
    auto menu = rightClickRow(fish, rowOf(2));
    requireTest(entry(menu, "Delete track 2 from every frame"), "says what goes, and from where");
    auto* only = entry(menu, "Delete the box in this frame only");
    requireTest(only, "or just the box");
    scrubber->setValue(5);
    requireTest(waitFor([&] { return page.currentFrame() == 5; }), "the video moves on behind the menu");
    menu->close();
    only->trigger();
    requireTest(framesOf(2) == std::set<int>({2, 3, 4, 5, 6, 7, 8, 9, 10}) && framesOf(1).size() == 10 &&
                    framesOf(3).size() == 10,
                "the box that was clicked is gone, and no other");
    page.undoEdit();
    requireTest(framesOf(2).size() == 10, "undone");

    // Delete: the whole ID, from every frame.
    requireTest(waitFor([&] { return fish->count() == 3; }), "three again");
    fish->setCurrentRow(rowOf(2));
    page.rejectSelection();
    requireTest(framesOf(2).empty() && framesOf(1).size() == 10 && framesOf(3).size() == 10, "the ID is gone everywhere");
    page.undoEdit();
    menu = rightClickRow(fish, rowOf(3));
    choose(menu, "Delete track 3 from every frame");
    requireTest(framesOf(3).empty() && framesOf(2).size() == 10, "from the menu too");
    page.undoEdit();
    requireTest(framesOf(3).size() == 10, "and back");
    page.activateWindow();
    fish->setCurrentRow(rowOf(2));
    fish->setFocus();
    if (waitFor([&] { return fish->hasFocus(); })) {
        QKeyEvent press(QEvent::ShortcutOverride, Qt::Key_Delete, Qt::NoModifier);
        QApplication::sendEvent(fish, &press);
        requireTest(!press.isAccepted(), "the list leaves the Delete key to the page");
    }

    // The timeline: from frame 5, the next with something to check is 6;
    // once 2 and 3 are accepted there is none.
    scrubber->setValue(5);
    menu = rightClick(scrubber, {scrubber->width() / 2, 9});
    choose(menu, "Go to the next frame to check");
    requireTest(scrubber->value() == 6, "the next frame to check");
    scrubber->setValue(15);
    menu = rightClick(scrubber, {scrubber->width() / 2, 9});
    choose(menu, "Go to the next frame to check");
    requireTest(scrubber->value() == 1, "round to the start");
    requireTest(waitFor([&] { return page.currentFrame() == 1 && fish->count() == 3; }), "there");
    fish->selectAll();
    page.acceptSelection();
    menu = rightClick(scrubber, {scrubber->width() / 2, 9});
    requireTest(menu && !entry(menu, "Go to the next frame to check")->isEnabled(), "all checked: nowhere to go");
    menu->close();

    // The picture and the other lists answer too.
    auto* view = page.findChild<SequenceView*>();
    menu = rightClick(view, {3, 3});
    requireTest(entry(menu, "Frame complete") && entry(menu, "Undo") && entry(menu, "Draw a box"), "the picture");
    choose(menu, "Draw a box");
    requireTest(view->tool() == SequenceView::Tool::Draw, "drawing");
    auto* clips = page.findChild<QListWidget*>("sequenceFiles");
    menu = rightClickRow(clips, 0);
    requireTest(entry(menu, "Go to this clip") && entry(menu, "Show in folder"), "the clip list");
    choose(menu, "Copy file path");
    requireTest(QApplication::clipboard()->text() == QDir::toNativeSeparators(video), "with the clip's own file");
    auto* log = page.findChild<QPlainTextEdit*>("activityLog");
    menu = rightClick(log->viewport(), {10, 10});
    requireTest(entry(menu, "Copy whole log") && entry(menu, "Clear log"), "the log");
    menu->close();
    menu = rightClick(page.findChild<QWidget*>("activityStrip"), {200, 40});
    requireTest(entry(menu, "Go to"), "the activity strip");
    menu->close();
    return 0;
}
