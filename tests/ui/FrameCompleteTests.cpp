// "Frame complete" vouches for every box on a frame, so it must not outlive
// an undo that changes them.
#include "TestSupport.h"

#include "data/media/MediaTools.h"
#include "data/observations/JsonObservationRepository.h"
#include "ui/review/ReviewPage.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QProcess>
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
    page.goToFrame(5);
    requireTest(waitFor([&] { return page.currentFrame() == 5; }), "frame 5");
    page.toggleFrameComplete();
    requireTest(page.storedCompleteFrames(QStringLiteral("dive")) == std::set<std::int64_t>{2, 5}, "marked");
    page.undoEdit();
    requireTest(page.storedCompleteFrames(QStringLiteral("dive")) == std::set<std::int64_t>{2},
                "undo unverifies frame 5, so its mark goes; frame 2 is untouched");
    page.saveEdits();
    return 0;
}
