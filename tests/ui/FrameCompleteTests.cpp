// "Frame complete" vouches for every box on a frame, so it must not outlive
// an undo that changes them.
#include "TestSupport.h"

#include "data/media/MediaTools.h"
#include "data/observations/JsonObservationRepository.h"
#include "ui/review/ReviewPage.h"
#include "ui/review/center/video/SequenceView.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QProcess>
#include <QPushButton>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <functional>
#include <iostream>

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
    ffmpeg.start(tool, {"-v", "error", "-y", "-f", "lavfi", "-i", "testsrc=size=160x120:rate=10",
                        "-frames:v", "10", "-pix_fmt", "yuv420p", video});
    requireTest(ffmpeg.waitForFinished(60000) && ffmpeg.exitCode() == 0, "generate a clip");

    const QString path = root.filePath(QStringLiteral("observations.json"));
    std::string error;
    {
        aquatrack::data::JsonObservationRepository store(path);
        std::vector<aquatrack::domain::Observation> boxes;
        for (const int frame : {2, 5}) {
            aquatrack::domain::Observation box;
            box.id = "dive:" + std::to_string(frame) + ":1";
            box.videoId = "dive";
            box.frameIndex = frame;
            box.localTrackId = 1;
            box.box = {10, 10, 40, 30};
            box.className = "Fish";
            box.confidence = 0.6F;
            box.humanVerified = frame == 2;
            boxes.push_back(box);
        }
        requireTest(store.open(error) && store.moveVideo("dive", "dive", boxes, {2}, error), "store");
    }
    ReviewPage page;
    requireTest(page.setObservationStore(path) && page.loadSequence(video), "open");
    requireTest(waitFor([&] { return page.currentFrame() == 1; }), "first frame");
    page.goToNextUnchecked();
    requireTest(waitFor([&] { return page.currentFrame() == 5; }), "the next unchecked box is on frame 5");
    page.goToFrame(8);
    requireTest(waitFor([&] { return page.currentFrame() == 8; }), "frame 8");
    page.goToNextUnchecked();
    requireTest(waitFor([&] { return page.currentFrame() == 5; }), "past the last, it starts over");
    page.toggleFrameComplete();
    requireTest(page.storedCompleteFrames(QStringLiteral("dive")) == std::set<std::int64_t>{2, 5}, "marked");
    page.undoEdit();
    requireTest(page.storedCompleteFrames(QStringLiteral("dive")) == std::set<std::int64_t>{2},
                "undo unverifies frame 5, so its mark goes; frame 2 is untouched");
    page.saveEdits();
    // Nothing to check on frame 1: the mark alone is still saved.
    page.goToFrame(1);
    requireTest(waitFor([&] { return page.currentFrame() == 1; }), "frame 1");
    page.toggleFrameComplete();
    requireTest(page.hasUnsavedAnnotations(), "a mark waits for the autosave");
    const auto onDisk = [&] {
        aquatrack::data::JsonObservationRepository store(path);
        std::string problem;
        return store.open(problem) ? store.completeFrames("dive") : std::set<std::int64_t>{};
    };
    requireTest(waitFor([&] { return !page.hasUnsavedAnnotations(); }), "the autosave runs");
    requireTest(onDisk() == std::set<std::int64_t>{1, 2}, "and the mark is on disk");
    page.toggleFrameComplete();
    requireTest(page.maybeSaveAnnotations() && onDisk() == std::set<std::int64_t>{2},
                "leaving saves a removed mark too");

    // A frame drawn on is not counted for training until it is complete, and
    // the line above Retrain says so and leads there.
    auto* finishRow = page.findChild<QWidget*>(QStringLiteral("framesToFinish"));
    auto* finish = page.findChild<QPushButton*>(QStringLiteral("finishFrames"));
    auto* view = page.findChild<SequenceView*>();
    requireTest(finishRow && finish && view, "the parts exist");
    requireTest(page.framesToFinish() == 0 && finishRow->isHidden(), "checking a detector's box is not drawing");
    for (const int frame : {7, 4}) {
        page.goToFrame(frame);
        requireTest(waitFor([&] { return page.currentFrame() == frame; }), "go to the frame to draw on");
        emit view->boxDrawn(QRectF(60, 60, 30, 20));
    }
    requireTest(page.framesToFinish() == 2 && !finishRow->isHidden(), "both drawn frames wait to be finished");
    finish->click();
    requireTest(waitFor([&] { return page.currentFrame() == 7; }), "the next one is shown");
    finish->click();
    requireTest(waitFor([&] { return page.currentFrame() == 4; }), "and it goes round");
    page.toggleFrameComplete();
    requireTest(page.framesToFinish() == 1, "a complete frame is finished");
    page.toggleFrameComplete();
    requireTest(page.framesToFinish() == 2, "taking the mark off puts it back");
    page.toggleFrameComplete();
    page.goToFrame(7);
    requireTest(waitFor([&] { return page.currentFrame() == 7; }), "frame 7");
    page.toggleFrameComplete();
    requireTest(page.framesToFinish() == 0 && finishRow->isHidden(), "nothing left, so the line goes");

    // Letting edits go returns to what was saved, marks included.
    requireTest(page.maybeSaveAnnotations(), "save");
    const auto saved = onDisk();
    const auto boxes = page.observations().size();
    page.goToFrame(9);
    requireTest(waitFor([&] { return page.currentFrame() == 9; }), "frame 9");
    emit view->boxDrawn(QRectF(20, 20, 30, 20));
    page.toggleFrameComplete();
    requireTest(page.hasUnsavedAnnotations(), "not saved yet");
    page.holdAutosave(true);
    QElapsedTimer held;
    held.start();
    while (held.elapsed() < 2000)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    requireTest(page.hasUnsavedAnnotations() && onDisk() == saved, "held: nothing saves itself meanwhile");
    page.discardEdits();
    requireTest(!page.hasUnsavedAnnotations() && page.observations().size() == boxes && page.framesToFinish() == 0 &&
                    page.storedCompleteFrames(QStringLiteral("dive")) == saved && onDisk() == saved,
                "the box and the mark are gone");
    return 0;
}
