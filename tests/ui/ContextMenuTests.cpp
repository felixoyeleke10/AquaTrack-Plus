// Right-click menus, deleting a fish, and what is left to check along the
// timeline.
#include "TestSupport.h"

#include "application/ClipNotes.h"
#include "data/media/MediaTools.h"
#include "data/media/VideoProbe.h"
#include "data/media/VideoSequenceManifest.h"
#include "data/observations/JsonObservationRepository.h"
#include "ui/common/ContextMenu.h"
#include "ui/review/ReviewPage.h"
#include "ui/review/right/InsightPanel.h"
#include "ui/review/left/SurveyPanel.h"
#include "ui/AppTheme.h"
#include "ui/review/center/ReviewLine.h"
#include "ui/review/center/video/SequenceView.h"
#include "ui/videos/VideosPage.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QMouseEvent>
#include <QClipboard>
#include <QLabel>
#include <QPushButton>
#include <QContextMenuEvent>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QInputDialog>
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
#include <QTimer>

#include <algorithm>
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
        QVector<aquatrack::ui::FrameReview> frames(400);
        for (int at = 0; at < 100; ++at)
            frames[at] = {4, 4, false};    // nothing checked
        for (int at = 100; at < 200; ++at)
            frames[at] = {4, 0, false};    // all checked
        frames[130] = {10, 1, false};      // but for one box
        const auto paint = [&frames] {
            QImage image(400, 6, QImage::Format_RGB32);
            image.fill(Qt::black);
            QPainter painter(&image);
            aquatrack::ui::paintReviewLine(painter, QRectF(0, 0, 400, 6), frames);
            return image;
        };
        QImage image = paint();
        const QColor left = image.pixelColor(50, 3);
        const QColor done = image.pixelColor(180, 3);
        const QColor none = image.pixelColor(300, 3);
        requireTest(left.red() > left.green() && done.green() > done.red(), "red is left, green is done");
        requireTest(none != left && none != done, "no boxes: neither");
        requireTest(image.pixelColor(130, 3) == left, "one unchecked box keeps its place red");
        requireTest(image.pixelColor(50, 0) == left && image.pixelColor(180, 0) == done, "one thickness");
        for (int at = 0; at < 100; ++at)
            frames[at].left = 0;
        image = paint();
        requireTest(image.pixelColor(50, 3) == done, "reviewed: it turns green");
        for (auto& frame : frames)
            frame = {4, 0, false};
        image = paint();
        bool unbroken = true;
        for (int x = 4; x < 396; ++x)
            unbroken = unbroken && image.pixelColor(x, 3) == done;
        requireTest(unbroken, "one line from end to end");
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
    choose(menu, "Go to the next part to review");
    requireTest(scrubber->value() == 6, "the next frame to check");
    scrubber->setValue(15);
    menu = rightClick(scrubber, {scrubber->width() / 2, 9});
    choose(menu, "Go to the next part to review");
    requireTest(scrubber->value() == 1, "round to the start");
    requireTest(waitFor([&] { return page.currentFrame() == 1 && fish->count() == 3; }), "there");
    fish->selectAll();
    page.acceptSelection();
    menu = rightClick(scrubber, {scrubber->width() / 2, 9});
    requireTest(menu && !entry(menu, "Go to the next part to review")->isEnabled(), "all checked: nowhere to go");
    menu->close();

    // In words under the line, and turned green from there.
    auto* partText = page.findChild<QLabel*>("reviewPartText");
    auto* partDone = page.findChild<QPushButton*>("reviewPartDone");
    const auto uncheckedBoxes = [&page] {
        const auto& all = page.observations();
        return std::count_if(all.begin(), all.end(), [](const auto& item) { return !item.humanVerified; });
    };
    requireTest(partText->text() == "All checked" && partDone->isHidden(), "nothing left, nothing to press");
    page.undoEdit();
    requireTest(uncheckedBoxes() == 20 && partText->text().endsWith("20 left") && partDone->isVisible(), "undone");
    partDone->click();
    requireTest(uncheckedBoxes() == 0 && partText->text() == "All checked", "marked as checked");
    page.undoEdit();
    requireTest(uncheckedBoxes() == 20, "one undo takes it back");
    auto* least = page.findChild<QSlider*>("confidenceThreshold");
    least->setValue(95);
    partDone->click();
    requireTest(uncheckedBoxes() == 20 && least->value() == 0, "hidden boxes are shown first, not checked unseen");

    // Playing it is reviewing it: the line turns green, the boxes stay for
    // the reviewer to count.
    {
        const auto colourAt = [&](int frame) {
            const QImage line = scrubber->grab().toImage();
            const double x = 6 + (frame - 0.5) / 20 * (scrubber->width() - 12);
            return line.pixelColor(int(x * line.devicePixelRatio()), line.height() / 2);
        };
        const auto isRed = [](const QColor& colour) { return colour.red() > colour.green() + 40; };
        const auto isGreen = [](const QColor& colour) { return colour.green() > colour.red() + 40; };
        page.goToFrame(12);
        requireTest(waitFor([&] { return page.currentFrame() == 12; }) && isRed(colourAt(4)) && isRed(colourAt(9)),
                    "red before anyone has looked");
        page.goToFrame(1);
        requireTest(waitFor([&] { return page.currentFrame() == 1; }) && isRed(colourAt(9)), "jumping there is not watching");
        auto* play = page.findChild<QPushButton*>("transportPlay");
        play->click();
        requireTest(waitFor([&] { return page.currentFrame() >= 8; }), "playing");
        requireTest(isGreen(colourAt(4)) && isRed(colourAt(10)), "green behind the video, red ahead of it");
        requireTest(waitFor([&] { return page.currentFrame() == 20; }), "to the end");
        requireTest(isGreen(colourAt(4)) && isGreen(colourAt(9)) && isGreen(colourAt(14)), "all of it green");
        requireTest(uncheckedBoxes() == 20 && partText->text().endsWith("20 left"), "no box was counted as a fish by playing");

        ReviewPage later;
        later.resize(1500, 950);
        QTemporaryDir other;
        requireTest(later.setObservationStore(other.filePath("observations.json")), "another project");
        requireTest(!QFile::exists(other.filePath("watched.json")), "with nothing watched");
        // Kept: written once the reviewer has been at it for a few seconds.
        requireTest(waitFor([&] { return QFile::exists(root.filePath("watched.json")); }), "saved by itself");
        requireTest(later.setObservationStore(store) && later.loadSequence(video), "opened again");
        later.show();
        auto* text = later.findChild<QLabel*>("reviewPartText");
        requireTest(waitFor([&] { return text->text().startsWith("100%"); }), "remembered, all of it");

        menu = rightClick(scrubber, {scrubber->width() / 2, 9});
        choose(menu, "Mark as not watched");
        requireTest(isRed(colourAt(4)) && isRed(colourAt(9)), "red again when asked");
    }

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

    // A sequence: clip by clip.
    {
        namespace media = aquatrack::media;
        media::VideoSequenceManifest manifest;
        manifest.name = "pair";
        media::VideoInfo info;
        requireTest(media::probeVideo(video, info), "probe");
        manifest.clips = {info, info};
        const QString folder = root.filePath("pair");
        requireTest(manifest.save(folder), "a sequence");
        {
            std::vector<aquatrack::domain::Observation> boxes;
            for (const int frame : {3, 9, 25}) {
                aquatrack::domain::Observation item;
                item.id = "pair:" + std::to_string(frame);
                item.videoId = "pair";
                item.frameIndex = frame;
                item.localTrackId = frame;
                item.box = {100, 100, 160, 160};
                item.className = "Fish";
                item.confidence = 0.9F;
                boxes.push_back(item);
            }
            aquatrack::data::JsonObservationRepository repository(store);
            std::string error;
            requireTest(repository.open(error) && repository.replaceObservationsForVideo("pair", boxes, error), "store");
        }
        ReviewPage second;
        second.resize(1500, 950);
        second.show();
        requireTest(second.setObservationStore(store) && second.loadSequence(folder), "open the sequence");
        auto* slider = second.findChild<QSlider*>("frameScrubber");
        auto* words = second.findChild<QLabel*>("reviewPartText");
        requireTest(waitFor([&] { return words->text().endsWith(" 2 left"); }), "the first clip");
        second.findChild<QPushButton*>("reviewPartDone")->click();
        requireTest(words->text() == "All checked", "done");
        second.goToFrame(22);
        requireTest(waitFor([&] { return second.currentFrame() == 22; }) && words->text().endsWith(" 1 left"),
                    "the words follow the video: the second is not");
        second.goToFrame(5);
        requireTest(waitFor([&] { return second.currentFrame() == 5; }) && words->text() == "All checked", "and back");
        second.goToFrame(22);
        requireTest(waitFor([&] { return second.currentFrame() == 22; }), "there again");
        menu = rightClick(slider, {slider->width() * 3 / 4, 9});
        choose(menu, "Mark dive as checked");
        requireTest(words->text() == "All checked", "from the menu too");

        // The picture reaches both sides: width it cannot use belongs to the
        // panels beside it, and what they cannot take is never a black bar.
        auto* view = second.findChild<SequenceView*>();
        auto* left = second.findChild<SurveyPanel*>();
        auto* right = second.findChild<InsightPanel*>();
        for (const QSize size : {QSize(1240, 720), QSize(1500, 950), QSize(1680, 860), QSize(1900, 900), QSize(1900, 1240), QSize(3000, 900)}) {
            second.resize(size);
            QElapsedTimer settle;
            settle.start();
            while (settle.elapsed() < 120)
                QApplication::processEvents(QEventLoop::AllEvents, 10);
            const QImage seen = view->grab().toImage();
            const int across = seen.height() / 2;
            int bar = 0;
            while (bar < seen.width() / 2 && seen.pixelColor(bar, across) == aquatrack::ui::palette::Surface)
                ++bar;
            std::cerr << size.width() << "x" << size.height() << ": " << left->width() << " | " << view->width() << "x"
                      << view->height() << " | " << right->width() << ", beside the picture " << bar << "\n";
            requireTest(left->width() >= 248 && right->width() >= 344 && view->width() >= 590, "every column has its room");
            const bool full = left->width() == 460 && right->width() == 640;
            requireTest(bar <= 2 || full || view->width() <= 840, "no bars beside the picture");
            requireTest(words->text() == "All checked" || view->width() < 836 || words->isVisible(), "what is left to do is on show");
            requireTest(seen.pixelColor(1, across) != aquatrack::ui::palette::Backdrop, "and none is black");
        }
    }

    // ---- A clip with black bars recorded at its sides ----------------------
    {
        SequenceView view;
        view.resize(600, 450);
        view.setEditable(true);
        view.setTool(SequenceView::Tool::Draw);
        view.show();
        QImage image(960, 540, QImage::Format_RGB32);  // decoded at half size
        image.fill(Qt::black);
        for (int y = 0; y < 540; ++y)
            for (int x = 120; x < 840; ++x)
                image.setPixelColor(x, y, QColor(0, 120, 140));
        aquatrack::GroundTruth fish;
        fish.trackId = 7;
        fish.classId = 1;
        fish.confidence = 0.9F;
        fish.box = QRectF(960, 540, 144, 108);
        view.setFrame(image, {fish}, QSize(1920, 1080), QRect(240, 0, 1440, 1080));
        const QImage seen = view.grab().toImage();
        for (const QPoint corner : {QPoint(1, 225), QPoint(598, 225), QPoint(300, 1), QPoint(300, 448)})
            requireTest(seen.pixelColor(corner).blue() > 100, "only the picture shows, from side to side");
        requireTest(view.grabPicture().size() == QSize(600, 450), "a snapshot is the picture");
        const auto mouse = [&view](QEvent::Type type, QPointF at) {
            QMouseEvent event(type, at, view.mapToGlobal(at), Qt::LeftButton,
                              type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(&view, &event);
        };
        QRectF drawn;
        QObject::connect(&view, &SequenceView::boxDrawn, [&drawn](const QRectF& box) { drawn = box; });
        mouse(QEvent::MouseButtonPress, {100, 100});
        mouse(QEvent::MouseMove, {200, 150});
        mouse(QEvent::MouseButtonRelease, {200, 150});
        requireTest(drawn == QRectF(480, 240, 240, 120), "a drawn box is in the video's own pixels");
        // And back: the fish's box is on screen where its pixels are.
        view.setTool(SequenceView::Tool::Select);
        int clicked = -1;
        QObject::connect(&view, &SequenceView::fishClicked, [&clicked](int track, bool) { clicked = track; });
        mouse(QEvent::MouseButtonPress, {330, 247});  // (960 + 72 - 240) / 2.4, (540 + 54) / 2.4
        mouse(QEvent::MouseButtonRelease, {330, 247});
        requireTest(clicked == 7, "the box is where the fish is");
        mouse(QEvent::MouseButtonPress, {280, 247});
        mouse(QEvent::MouseButtonRelease, {280, 247});
        requireTest(clicked == 0, "and nowhere else");
    }

    // ---- Comments and tags on the videos listed on the left ---------------
    {
        auto* clips = page.findChild<QListWidget*>("sequenceFiles");
        requireTest(clips && clips->count() == 1, "the video is listed");
        const int plain = clips->visualRect(clips->model()->index(0, 0)).height();
        // The dialog is modal: answered from inside its own loop.
        const auto answer = [](const QString& text, bool accept) {
            QTimer::singleShot(0, qApp, [text, accept] {
                auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
                requireTest(dialog, "it asks");
                dialog->setTextValue(text);
                accept ? dialog->accept() : dialog->reject();
            });
        };
        answer("Big school <b>at the start</b>", true);
        choose(rightClickRow(clips, 0), "Add comment");
        auto menu = rightClickRow(clips, 0);
        requireTest(entry(menu, "Edit comment") && !entry(menu, "Add comment"), "it has one now");
        auto* tags = entry(menu, "Tags")->menu();
        requireTest(tags && entry(tags, "Look again") && !entry(tags, "Look again")->isChecked(), "tags to choose from");
        entry(tags, "Look again")->trigger();
        menu->close();
        answer("night dive", true);
        menu = rightClickRow(clips, 0);
        auto* fresh = entry(entry(menu, "Tags")->menu(), "New tag");
        menu->close();  // as a click does, before its dialog opens
        fresh->trigger();
        menu = rightClickRow(clips, 0);
        tags = entry(menu, "Tags")->menu();
        requireTest(entry(tags, "night dive")->isChecked() && entry(tags, "Look again")->isChecked(), "both are on");
        entry(tags, "Look again")->trigger();
        menu->close();
        answer("changed my mind", false);
        choose(rightClickRow(clips, 0), "Edit comment");
        const auto* row = clips->item(0);
        requireTest(row->toolTip().contains("night dive") && !row->toolTip().contains("Look again") &&
                        row->toolTip().contains("&lt;b&gt;") && !row->toolTip().contains("changed my mind"),
                    "shown as typed");
        QApplication::processEvents();
        requireTest(clips->visualRect(clips->model()->index(0, 0)).height() > plain && clips->maximumHeight() > plain + 2,
                    "on a line of its own");
        aquatrack::application::ClipNotes kept;
        requireTest(kept.open(root.filePath("clip_notes.json"), QFileInfo(root.path()).path()) &&
                        kept.note(video).comment == "Big school <b>at the start</b>" &&
                        kept.note(video).tags == QStringList{"night dive"},
                    "and kept with the project");
    }
    return 0;
}
