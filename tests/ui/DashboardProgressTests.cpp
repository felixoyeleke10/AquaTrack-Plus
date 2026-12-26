// The dashboard's figures follow the project's saved boxes.
#include "TestSupport.h"

#include "data/media/MediaTools.h"
#include "data/media/VideoSequenceManifest.h"
#include "data/observations/JsonObservationRepository.h"
#include "ui/dashboard/DashboardCards.h"
#include "ui/dashboard/DashboardPage.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QMenu>
#include <QDir>
#include <QElapsedTimer>
#include <QLabel>
#include <QListWidget>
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
    auto* sequences = page.findChild<QListWidget*>(QStringLiteral("projectSequences"));
    auto* videos = page.findChild<QListWidget*>(QStringLiteral("projectMedia"));
    requireTest(sequences->isHidden() && videos->count() == 1, "no sequences: just the videos");

    // Two sequences and a video of its own: pick a sequence, see its videos.
    const auto sequence = [&](const QString& name, const QStringList& clips) {
        media::VideoSequenceManifest manifest;
        manifest.name = name;
        for (const QString& clip : clips) {
            media::VideoInfo info;
            requireTest(media::probeVideo(clip, info), "probe a clip");
            manifest.clips.push_back(info);
        }
        requireTest(manifest.save(root.filePath(name)), "save a sequence");
        return root.filePath(name);
    };
    const QString b = root.filePath(QStringLiteral("b.mp4"));
    const QString c = root.filePath(QStringLiteral("c.mp4"));
    requireTest(makeVideo(b, 12) && makeVideo(c, 8), "generate more clips");
    const QString north = sequence(QStringLiteral("North"), {b, c});
    const QString south = sequence(QStringLiteral("South"), {c});
    {
        // North: 3 boxes in b, 1 checked; 2 in c, both checked.
        aquatrack::data::JsonObservationRepository repository(store);
        std::string error;
        std::vector<aquatrack::domain::Observation> all;
        for (const auto& [frame, done] : std::vector<std::pair<int, bool>>{{1, true}, {5, false}, {12, false}, {13, true}, {20, true}})
            all.push_back(box("North", frame, frame, done));
        requireTest(repository.open(error) && repository.replaceObservationsForVideo("North", all, error), "save the sequence's boxes");
    }
    QString opened;
    int openedFrame = -1;
    QObject::connect(&page, &DashboardPage::mediaReviewRequested, &page, [&](const QString& path, int frame) {
        opened = path;
        openedFrame = frame;
    });
    page.setProject(QStringLiteral("Three"), root.filePath(QStringLiteral("Three.aqp")), {north, video, south}, store, false, {});
    const auto counted = [&] {
        QElapsedTimer clock;
        clock.start();
        do
            QApplication::processEvents(QEventLoop::AllEvents, 20);
        while (clock.elapsed() < 10000 && !updating->isHidden());
    };
    counted();
    const auto titles = [](const QListWidget* list) {
        QStringList all;
        for (int row = 0; row < list->count(); ++row)
            all << list->item(row)->text();
        return all.join(QLatin1Char(','));
    };
    const auto near = [](const QListWidgetItem* item, double value) {
        const double shown = item->data(aquatrack::ui::dashboard::ProgressRole).toDouble();
        return shown > value - 0.01 && shown < value + 0.01;
    };
    requireTest(sequences->isVisible(), "the sequences have a row");
    requireTest(titles(sequences) == QStringLiteral("North,South,Single videos"), "each sequence, then the videos on their own");
    sequences->setCurrentRow(0);
    requireTest(videos->count() == 2, "North's videos");
    requireTest(near(videos->item(0), 1.0 / 3) && near(videos->item(1), 1.0), "each video has its own share checked");
    emit videos->itemClicked(videos->item(1));
    requireTest(opened == north && openedFrame == 13, "a video opens its sequence where the video starts");
    sequences->setCurrentRow(1);
    requireTest(videos->count() == 1, "South's video");
    sequences->setCurrentRow(2);
    requireTest(videos->count() == 1, "the single video");
    emit videos->itemClicked(videos->item(0));
    requireTest(opened == video && openedFrame == 0, "which opens by itself");
    page.refreshProgress();
    counted();
    requireTest(sequences->currentRow() == 2, "counting again keeps the card chosen");
    sequences->setCurrentRow(1);
    page.refreshProgress();
    counted();
    requireTest(sequences->currentRow() == 1, "also for a sequence");

    // Every card answers a right click, and so does the space beside them.
    const auto offered = [](QListWidget* grid, const QPoint& at) {
        QContextMenuEvent event(QContextMenuEvent::Mouse, at, grid->viewport()->mapToGlobal(at));
        QApplication::sendEvent(grid->viewport(), &event);
        QStringList all;
        if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
            for (const auto* action : menu->actions())
                if (!action->isSeparator())
                    all << action->text();
            menu->close();
        }
        return all.join(QLatin1Char('|'));
    };
    const auto card = [&offered](QListWidget* grid, int row) {
        return offered(grid, grid->visualItemRect(grid->item(row)).center());
    };
    requireTest(card(sequences, 0).contains("Open in Review") && card(sequences, 0).contains("Edit sequence") &&
                    card(sequences, 0).contains("Remove from project"),
                "a sequence");
    requireTest(card(sequences, 2).contains("Add videos") && !card(sequences, 2).contains("Remove"), "the single videos");
    requireTest(offered(sequences, {sequences->viewport()->width() - 4, 20}).contains("Add videos"), "beside the cards");
    requireTest(card(videos, 0).contains("Open in Review here") && !card(videos, 0).contains("Remove"),
                "a sequence's video is not removed from here");
    sequences->setCurrentRow(2);
    requireTest(card(videos, 0).contains("Detect") && card(videos, 0).contains("Remove from project"), "a video of its own");

    // Copies of one project: each card says which one it is.
    const auto locations = [&page](const QStringList& paths) {
        page.setRecentProjects(paths);
        auto* list = page.findChild<QListWidget*>("recentProjects");
        QStringList shown;
        for (int row = 0; row < list->count(); ++row)
            shown << QDir::fromNativeSeparators(list->item(row)->data(aquatrack::ui::dashboard::DetailRole).toString());
        return shown;
    };
    const auto shown = locations({"C:/Users/me/Temp/qa/ux-pass/snapshot/demo/Bay/Bay.aqp", "C:/Users/me/Temp/qa/snapshot/demo/Bay/Bay.aqp",
                                  "D:/Work/AquaTrack+/demo/Bay/Bay.aqp", "C:/Users/me/Projects/Reef/Reef.aqp",
                                  "d:/work/aquatrack+/demo/bay/bay.aqp"});
    std::cerr << shown.join(" | ").toStdString() << "\n";
    requireTest(shown == QStringList({"C:/.../ux-pass/snapshot/...", "C:/.../qa/snapshot/...", "D:/.../AquaTrack+/...",
                                      ".../Projects/Reef"}),
                "copies are told apart, and one project is one card");
    requireTest(locations({"C:/demo/Bay/Bay.aqp", "D:/demo/Bay/Bay.aqp"}) == QStringList({"C:/demo/...", "D:/demo/..."}),
                "by the drive alone");
    requireTest(locations({"C:/a/demo/Bay/Bay.aqp", "C:/demo/Bay/Bay.aqp"}).removeDuplicates() == 0, "one folder deeper");
    return 0;
}
