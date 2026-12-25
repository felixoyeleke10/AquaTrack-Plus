// The dashboard's figures follow the project's saved boxes.
#include "TestSupport.h"

#include "data/media/MediaTools.h"
#include "data/observations/JsonObservationRepository.h"
#include "ui/dashboard/DashboardPage.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QLabel>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <iostream>

namespace media = aquatrack::media;

namespace {

bool makeVideo(const QString& path, int frames)
{
    QProcess ffmpeg;
    ffmpeg.start(media::ffmpegTool(QStringLiteral("ffmpeg")),
                 {QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-y"),
                  QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"),
                  QStringLiteral("testsrc=size=160x120:rate=10"), QStringLiteral("-frames:v"),
                  QString::number(frames), QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"),
                  path});
    return ffmpeg.waitForFinished(60000) && ffmpeg.exitCode() == 0;
}

aquatrack::domain::Observation box(const std::string& video, qint64 frame, qint64 track,
                                   bool verified)
{
    aquatrack::domain::Observation item;
    item.id = video + ":" + std::to_string(frame) + ":" + std::to_string(track);
    item.videoId = video;
    item.frameIndex = frame;
    item.timestampMs = (frame - 1) * 100;
    item.localTrackId = track;
    item.box = {10, 10, 20, 20};
    item.className = "Fish";
    item.confidence = 0.8F;
    item.humanVerified = verified;
    return item;
}

}  // namespace

int main(int argc, char* argv[])
{
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    if (media::ffmpegTool(QStringLiteral("ffmpeg")).isEmpty()) {
        std::cout << "SKIPPED: ffmpeg not found\n";
        return 0;
    }
    QTemporaryDir temporary;
    const QDir root(temporary.path());
    const QString video = root.filePath(QStringLiteral("a.mp4"));
    requireTest(makeVideo(video, 10), "generate a clip");
    const QString store = root.filePath(QStringLiteral("observations.json"));
    const auto save = [&store](int boxes, int checked) {
        aquatrack::data::JsonObservationRepository repository(store);
        std::string error;
        std::vector<aquatrack::domain::Observation> all;
        for (int index = 0; index < boxes; ++index)
            all.push_back(box("a", 1 + index % 10, 1 + index, index < checked));
        requireTest(repository.open(error) && repository.replaceObservationsForVideo("a", all, error), "save boxes");
    };
    save(200, 50);

    DashboardPage page;
    page.resize(1200, 800);
    const auto project = [&](const QString& name) {
        page.setProject(name, root.filePath(name + QStringLiteral(".aqp")), {video}, store, false, {});
    };
    project(QStringLiteral("One"));
    page.show();
    const auto* checked = page.findChild<QLabel*>(QStringLiteral("surveyChecked"));
    const auto* updating = page.findChild<QLabel*>(QStringLiteral("progressUpdating"));
    const auto shows = [&](const QString& text) {
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < 10000 && !(checked->text() == text && updating->isHidden()))
            QApplication::processEvents(QEventLoop::AllEvents, 20);
        return checked->text() == text;
    };
    requireTest(shows(QStringLiteral("25% checked")), "the share of boxes checked, though no video is finished");

    // Saved while the page is on screen.
    save(200, 199);
    page.refreshProgress();
    requireTest(!updating->isHidden(), "it says that it is counting");
    requireTest(shows(QStringLiteral("99% checked")), "new boxes show at once, and 100% waits for the last one");
    save(200, 200);
    page.refreshProgress();
    requireTest(shows(QStringLiteral("100% checked")), "all of them");

    // Saved while it is not: counted on coming back.
    page.hide();
    save(200, 100);
    page.refreshProgress();
    page.show();
    requireTest(shows(QStringLiteral("50% checked")), "coming back counts again");

    project(QStringLiteral("Two"));
    requireTest(checked->text() != QStringLiteral("50% checked"), "another project does not start with the last one's figures");
    requireTest(shows(QStringLiteral("50% checked")), "and gets its own");
    return 0;
}
