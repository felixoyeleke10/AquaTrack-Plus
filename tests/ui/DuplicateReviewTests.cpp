// Going through possible double boxes in the right panel, by key and mouse.
#include "TestSupport.h"

#include "data/media/MediaTools.h"
#include "data/observations/JsonObservationRepository.h"
#include "ui/review/ReviewPage.h"

#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QProcess>
#include <QPushButton>
#include <QStandardPaths>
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

}  // namespace

int main(int argc, char* argv[])
{
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    const QString tool = aquatrack::media::ffmpegTool(QStringLiteral("ffmpeg"));
    if (tool.isEmpty()) {
        std::cout << "SKIPPED: ffmpeg not found\n";
        return 0;
    }
    QTemporaryDir temporary;
    const QDir root(temporary.path());
    const QString video = root.filePath(QStringLiteral("dive.mp4"));
    QProcess ffmpeg;
    ffmpeg.start(tool, {"-v", "error", "-y", "-f", "lavfi", "-i", "testsrc=size=640x360:rate=10",
                        "-frames:v", "20", "-pix_fmt", "yuv420p", video});
    requireTest(ffmpeg.waitForFinished(60000) && ffmpeg.exitCode() == 0, "generate a clip");

    const QString path = root.filePath(QStringLiteral("observations.json"));
    std::vector<aquatrack::domain::Observation> boxes;
    const auto add = [&boxes](int frame, int track, float x, float confidence) {
        aquatrack::domain::Observation item;
        item.id = "dive:" + std::to_string(frame) + ":" + std::to_string(track);
        item.videoId = "dive";
        item.frameIndex = frame;
        item.localTrackId = track;
        item.box = {x, 100, x + 80, 160};
        item.className = "Fish";
        item.confidence = confidence;
        boxes.push_back(item);
    };
    // Three doubled fish (1+2, 3+4, 5+6) and a loose match (7+8). Track 2
    // goes on alone for a frame.
    for (const int frame : {4, 5, 6}) {
        add(frame, 1, 50, 0.9F);
        add(frame, 2, 54, 0.5F);
    }
    add(7, 2, 54, 0.5F);
    for (const int frame : {9, 10}) {
        add(frame, 3, 200, 0.9F);
        add(frame, 4, 210, 0.5F);
    }
    for (const int frame : {12, 13}) {
        add(frame, 5, 300, 0.9F);
        add(frame, 6, 320, 0.5F);
    }
    add(15, 7, 400, 0.9F);
    add(15, 8, 440, 0.5F);
    add(16, 7, 400, 0.9F);  // on its own here
    for (const int frame : {17, 18, 19}) {  // a tail boxed inside its fish
        add(frame, 9, 500, 0.9F);
        add(frame, 10, 505, 0.5F);
        boxes.back().box = {555, 120, 578, 140};
    }
    std::string error;
    {
        aquatrack::data::JsonObservationRepository store(path);
        requireTest(store.open(error) && store.moveVideo("dive", "dive", boxes, {}, error), "store");
    }

    const auto tracks = [](const ReviewPage& page) {
        std::set<int> ids;
        for (const auto& item : page.observations())
            ids.insert(int(item.localTrackId));
        return ids;
    };
    {
        ReviewPage page;
        page.resize(1400, 900);
        page.show();
        requireTest(page.setObservationStore(path) && page.loadSequence(video), "open");
        auto* list = page.findChild<QListWidget*>(QStringLiteral("duplicatePairs"));
        auto* same = page.findChild<QPushButton*>(QStringLiteral("sameFish"));
        auto* two = page.findChild<QPushButton*>(QStringLiteral("twoFish"));
        auto* swap = page.findChild<QPushButton*>(QStringLiteral("swapDuplicate"));
        auto* loose = page.findChild<QCheckBox*>(QStringLiteral("loosePairs"));
        requireTest(list && same && two && swap && loose, "widgets");
        requireTest(waitFor([&] { return page.currentFrame() == 1 && list->count() == 4; }), "three close pairs and a part");
        const auto press = [list](int key, bool held = false) {
            QKeyEvent event(QEvent::KeyPress, key, Qt::NoModifier, QString(), held);
            QApplication::sendEvent(list, &event);
        };
        const std::size_t before = page.observations().size();
        same->click();
        requireTest(page.observations().size() == before && page.currentFrame() == 1,
                    "nothing is answered or moved while the tab is closed");

        page.showDuplicates();
        same->click();
        requireTest(page.observations().size() == before, "nor before its picture is there");
        requireTest(waitFor([&] { return page.currentFrame() >= 4 && page.currentFrame() <= 6; }), "the first pair is shown");
        if (const QString shot = qEnvironmentVariable("AQUATRACK_UI_SHOT"); !shot.isEmpty())
            page.grab().save(shot);
        press(Qt::Key_S, true);
        requireTest(page.observations().size() == before, "a held key answers nothing");
        press(Qt::Key_S);
        requireTest(page.observations().size() == before - 3 && !tracks(page).contains(2), "the double boxes are gone");
        int moved = 0;
        for (const auto& item : page.observations())
            moved += item.frameIndex == 7 && item.localTrackId == 1;
        requireTest(moved == 1 && list->count() == 3, "and the rest of it is track 1 now");
        requireTest(waitFor([&] { return page.currentFrame() == 9 || page.currentFrame() == 10; }), "on to the next pair");
        page.undoEdit();
        requireTest(page.observations().size() == before && tracks(page).contains(2) && list->count() == 4,
                    "one undo brings it all back");
        page.redoEdit();
        requireTest(list->count() == 3, "redo");

        list->setCurrentRow(0);
        requireTest(waitFor([&] { return page.currentFrame() == 9 || page.currentFrame() == 10; }), "back on the second");
        swap->click();
        press(Qt::Key_S);
        requireTest(tracks(page).contains(4) && !tracks(page).contains(3), "the other box can be the one that stays");

        requireTest(waitFor([&] { return page.currentFrame() == 12 || page.currentFrame() == 13; }), "the third");
        const std::size_t left = page.observations().size();
        press(Qt::Key_D);
        requireTest(page.observations().size() == left && list->count() == 1, "two fish: both stay");
        requireTest(waitFor([&] { return page.currentFrame() >= 17; }) && !loose->isChecked(), "then the part of a fish");
        auto* facts = page.findChild<QLabel*>(QStringLiteral("duplicateFacts"));
        requireTest(facts && facts->text().contains(QStringLiteral("fits all of it")), "saying which box to keep");
        press(Qt::Key_S);
        requireTest(page.observations().size() == left - 3 && tracks(page).contains(9) && !tracks(page).contains(10) &&
                        list->count() == 0 && !list->isVisible(),
                    "the tail is gone and the fish stays");
        loose->setChecked(true);
        requireTest(list->count() == 1, "looser matches on request");
        auto* none = page.findChild<QPushButton*>(QStringLiteral("noFish"));
        requireTest(none && waitFor([&] { return page.currentFrame() == 15; }), "it is on frame 15");
        const std::size_t both = page.observations().size();
        press(Qt::Key_R);
        requireTest(page.observations().size() == both - 2 && tracks(page).contains(7) && !tracks(page).contains(8) &&
                        list->count() == 0,
                    "no fish: both boxes go, and track 7 stays where it was alone");
        page.undoEdit();
        requireTest(page.observations().size() == both && list->count() == 1, "one undo brings both back");
        requireTest(waitFor([&] { return page.currentFrame() == 15; }), "shown again");
        none->click();
        requireTest(page.observations().size() == both - 2 && list->count() == 0, "the button does the same");
        requireTest(page.maybeSaveAnnotations(), "save");
    }
    ReviewPage again;
    requireTest(again.setObservationStore(path) && again.loadSequence(video), "reopen");
    auto* list = again.findChild<QListWidget*>(QStringLiteral("duplicatePairs"));
    again.show();
    requireTest(waitFor([&] { return again.currentFrame() == 1; }) && list->count() == 0, "the answers were kept");
    return 0;
}
