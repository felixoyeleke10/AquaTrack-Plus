// Drawing boxes on fish the detector missed, with the mouse, up to the
// picture kept for retraining.
#include "TestSupport.h"

#include "data/media/MediaTools.h"
#include "data/observations/JsonObservationRepository.h"
#include "ui/review/ReviewPage.h"
#include "ui/review/center/video/SequenceView.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QImage>
#include <QLabel>
#include <QMouseEvent>
#include <QProcess>
#include <QPushButton>
#include <QSlider>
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

// A drag between two points given as fractions of the view.
void drag(SequenceView* view, QPointF from, QPointF to)
{
    const auto send = [view](QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons held) {
        const QPointF point(at.x() * view->width(), at.y() * view->height());
        QMouseEvent event(type, point, view->mapToGlobal(point), button, held, Qt::NoModifier);
        QApplication::sendEvent(view, &event);
    };
    send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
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
    std::string error;
    {
        aquatrack::data::JsonObservationRepository store(path);
        aquatrack::domain::Observation weak;
        weak.id = "dive:7:1";
        weak.videoId = "dive";
        weak.frameIndex = 7;
        weak.localTrackId = 1;
        weak.box = {10, 10, 60, 50};
        weak.className = "Fish";
        weak.confidence = 0.2F;
        requireTest(store.open(error) && store.moveVideo("dive", "dive", std::vector{weak}, {}, error), "store");
    }
    ReviewPage page;
    page.resize(1400, 900);
    page.show();
    const QString training = root.filePath(QStringLiteral("training"));
    page.setProjectFolders({}, {}, {}, training);
    requireTest(page.setObservationStore(path) && page.loadSequence(video), "open");
    page.setFootageContext({video}, path, {}, {});
    const auto go = [&page](int frame) {
        page.goToFrame(frame);
        requireTest(waitFor([&] { return page.currentFrame() == frame; }), "go to a frame");
    };
    auto* view = page.findChild<SequenceView*>();
    auto* hint = page.findChild<QLabel*>(QStringLiteral("drawHintText"));
    auto* trackAction = page.findChild<QPushButton*>(QStringLiteral("drawTrackAction"));
    auto* ready = page.findChild<QLabel*>(QStringLiteral("trainingReady"));
    requireTest(view && hint && trackAction && ready, "widgets");
    const auto pictures = [&training] {
        return int(QDir(training + QStringLiteral("/images")).entryList(QDir::Files).size());
    };
    const auto last = [&page] { return page.observations().back(); };

    // ---- Each box is a new fish, unless asked otherwise --------------------
    go(2);
    requireTest(!hint->isVisible(), "no line while only looking");
    page.setDrawTool(true);
    requireTest(hint->isVisible() && hint->text().contains(QStringLiteral("new fish")), "the tool explains itself");
    drag(view, {.3, .3}, {.4, .4});
    requireTest(page.observations().size() == 2 && last().localTrackId == 2 && last().humanVerified, "a new fish");
    requireTest(hint->text().contains(QStringLiteral("press F")), "then says what is left to do");
    if (const QString shot = qEnvironmentVariable("AQUATRACK_UI_SHOT"); !shot.isEmpty())
        page.grab().save(shot);
    go(12);
    drag(view, {.2, .6}, {.3, .7});
    requireTest(last().frameIndex == 12 && last().localTrackId == 3, "a box on another frame is another fish");
    go(14);
    requireTest(trackAction->isVisible() && trackAction->text().contains(QLatin1Char('3')), "continuing is offered");
    trackAction->click();
    drag(view, {.25, .6}, {.35, .7});
    requireTest(last().frameIndex == 14 && last().localTrackId == 3, "and done when asked");
    drag(view, {.6, .3}, {.7, .4});
    requireTest(last().localTrackId == 4, "for one box only");

    // ---- Complete: the picture is kept at once -----------------------------
    go(2);
    page.toggleFrameComplete();
    requireTest(page.commandState().frameComplete && waitFor([&] { return pictures() == 1; }), "the picture is saved");
    requireTest(waitFor([&] { return ready->text() == QStringLiteral("1 frame, 1 video"); }), "and counted");
    const QDir images(training + QStringLiteral("/images"));
    requireTest(QImage(images.filePath(images.entryList(QDir::Files).first())).size() == QSize(640, 360),
                "the whole frame at full size");
    drag(view, {.6, .6}, {.7, .7});
    requireTest(!page.commandState().frameComplete, "drawing on a complete frame reopens it");
    requireTest(waitFor([&] { return pictures() == 0; }), "and withdraws its picture");
    page.toggleFrameComplete();
    requireTest(waitFor([&] { return pictures() == 1; }), "until it is checked again");
    page.undoEdit();  // unmarks nothing by itself: the last edit is the drawn box
    requireTest(!page.commandState().frameComplete && waitFor([&] { return pictures() == 0; }), "undo reopens it too");

    // ---- Boxes the filters hide are not vouched for ------------------------
    go(7);
    QSlider* confidence = nullptr;
    for (auto* slider : page.findChildren<QSlider*>())
        if (slider->maximum() == 100)
            confidence = slider;
    requireTest(confidence != nullptr, "confidence filter");
    confidence->setValue(50);
    requireTest(view->visibleAnnotations().isEmpty(), "the weak box is hidden");
    page.toggleFrameComplete();
    requireTest(!page.commandState().frameComplete && view->visibleAnnotations().size() == 1 &&
                    !page.observations().front().humanVerified,
                "it is shown first, not confirmed unseen");
    page.toggleFrameComplete();
    requireTest(page.commandState().frameComplete && waitFor([&] { return pictures() == 1; }), "then F completes");

    // ---- A frame marked before pictures were kept gets one on opening ------
    requireTest(page.maybeSaveAnnotations(), "save");
    page.closeMedia();
    requireTest(waitFor([&] { return QDir(training).removeRecursively(); }), "no pictures yet");
    requireTest(page.loadSequence(video) && waitFor([&] { return pictures() == 1; }), "caught up");
    return 0;
}
