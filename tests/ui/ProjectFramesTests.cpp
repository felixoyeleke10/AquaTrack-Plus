#include "TestSupport.h"

#include "application/AnnotatedFrames.h"
#include "data/media/MediaTools.h"
#include "data/observations/JsonObservationRepository.h"
#include "ui/AppTheme.h"
#include "ui/datasets/ProjectFrames.h"
#include "ui/datasets/DatasetsPage.h"

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QLabel>
#include <QListWidget>
#include <QProcess>
#include <QPushButton>
#include <QTemporaryDir>

using aquatrack::application::FrameState;

namespace {

aquatrack::domain::Observation box(int frame, int track, bool checked)
{
    aquatrack::domain::Observation item;
    item.videoId = "clip";
    item.id = "clip:" + std::to_string(frame) + ":" + std::to_string(track);
    item.frameIndex = frame;
    item.timestampMs = (frame - 1) * 100;
    item.localTrackId = track;
    item.box = {10.0F + track * 30.0F, 10, 30.0F + track * 30.0F, 30};
    item.className = "Fish";
    item.confidence = 0.8F;
    item.humanVerified = checked;
    return item;
}

}  // namespace

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    app.setStyleSheet(aquatrack::ui::applicationStyleSheet());
    QTemporaryDir temp;
    const QDir root(temp.path());
    const QString video = root.filePath("clip.mp4");
    QProcess ffmpeg;
    ffmpeg.start(aquatrack::media::ffmpegTool(QStringLiteral("ffmpeg")),
                 {"-v", "error", "-y", "-f", "lavfi", "-i", "testsrc=size=160x120:rate=10", "-frames:v", "60",
                  "-pix_fmt", "yuv420p", video});
    requireTest(ffmpeg.waitForFinished(60000) && ffmpeg.exitCode() == 0, "video made");

    // Ten frames a second. Second 1 (1-10): frame 3 is complete. Second 2:
    // 12 half checked, 15 and 16 fully. Second 3: 25 half checked. Second 4:
    // only the detector's.
    const QString storePath = root.filePath("observations.json");
    std::string why;
    aquatrack::data::JsonObservationRepository store(storePath);
    requireTest(store.open(why), "store");
    const std::vector<aquatrack::domain::Observation> boxes{
        box(3, 1, true),  box(4, 1, true),  box(12, 1, true), box(12, 2, false), box(15, 1, true),
        box(16, 1, true), box(16, 2, true), box(25, 1, true), box(25, 2, false), box(35, 1, false)};
    requireTest(store.replaceObservationsForVideo("clip", boxes, why) && store.setCompleteFrames("clip", {3}, why),
                "boxes stored");

    const auto found = aquatrack::application::annotatedFrames({video}, storePath);
    requireTest(found.ready == 1 && found.needsConfirm == 3 && found.partlyChecked == 2, "every frame is counted");
    requireTest(found.frames.size() == 3, "one frame a second, and none the detector alone has seen");
    requireTest(found.frames[0].frame == 3 && found.frames[0].state == FrameState::Ready, "ready frames come first");
    requireTest(found.frames[1].frame == 16 && found.frames[1].state == FrameState::NeedsConfirm,
                "the best frame of its second: nothing left to check, then most fish");
    requireTest(found.frames[2].frame == 25 && found.frames[2].checked == 1, "then the partly checked");
    requireTest(aquatrack::application::annotatedFrames({video}, {}).frames.empty(), "no project, no frames");

    ProjectFrames view;
    view.resize(1200, 700);
    view.show();
    const auto waitFor = [&app](const auto& done) {
        QElapsedTimer clock;
        clock.start();
        while (!done() && clock.elapsed() < 20000)
            app.processEvents(QEventLoop::AllEvents, 10);
        return done();
    };
    auto* title = view.findChild<QLabel*>("noFramesTitle");
    requireTest(title->isVisible() && title->text().contains("No project"), "says when no project is open");
    view.setProject({video}, storePath, root.filePath("training"));
    auto* grid = view.findChild<QListWidget*>("projectFrames");
    requireTest(waitFor([&] { return grid->count() == 3; }) && grid->isVisible(), "the frames are listed");
    requireTest(view.summary().startsWith("1 of the 20"), "how many are ready");
    auto* picture = view.findChild<QLabel*>("framePicture");
    requireTest(waitFor([&] { return !picture->pixmap().isNull(); }), "the frame's picture is shown");

    auto* state = view.findChild<QComboBox*>("frameState");
    state->setCurrentIndex(state->findData(int(FrameState::NeedsConfirm)));
    requireTest(grid->count() == 1, "one kind at a time");
    requireTest(view.findChild<QLabel*>("frameNextStep")->text().contains("press F"), "what to do next");
    QString opened;
    int frame = 0;
    QObject::connect(&view, &ProjectFrames::openRequested, &view, [&](const QString& path, int at) {
        opened = path;
        frame = at;
    });
    view.findChild<QPushButton*>("openFrame")->click();
    requireTest(opened == video && frame == 16, "opens that frame in Review");

    // Marked complete in Review: it moves to the ready ones.
    requireTest(store.setCompleteFrames("clip", {3, 16}, why), "marked");
    view.refresh();
    requireTest(waitFor([&] { return view.summary().startsWith("2 of the 20"); }), "the page follows the marks");
    state->setCurrentIndex(state->findData(int(FrameState::Ready)));
    requireTest(grid->count() == 2, "both are ready");

    // The other tab points here.
    DatasetsPage page;
    page.resize(1200, 700);
    page.show();
    page.projectFrames()->setProject({video}, storePath, root.filePath("training"));
    page.showProjectFrames(false);
    auto* mine = page.findChild<QPushButton*>("showAnnotatedFrames");
    requireTest(waitFor([&] { return mine->isVisible(); }), "offers the frames that were annotated");
    mine->click();
    requireTest(page.projectFrames()->isVisible(), "and shows them");
    return 0;
}
