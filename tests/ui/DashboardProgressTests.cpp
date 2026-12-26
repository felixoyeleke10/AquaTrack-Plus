// The dashboard's figures follow the project's saved boxes.
#include "TestSupport.h"

#include "application/WatchedFrames.h"
#include "application/controllers/SettingsController.h"
#include "data/media/MediaTools.h"
#include "data/media/VideoSequenceManifest.h"
#include "data/observations/JsonObservationRepository.h"
#include "ui/dashboard/DashboardCards.h"
#include "ui/dashboard/DashboardPage.h"

#include <QShortcut>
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

    // Watching is counted apart: all of it seen does not check a box.
    const auto* watched = page.findChild<QLabel*>(QStringLiteral("surveyWatched"));
    const auto* left = page.findChild<QLabel*>(QStringLiteral("surveyLeft"));
    const auto saveWatched = [&root](int frames) {
        aquatrack::application::WatchedFrames seen;
        seen.open(root.filePath(QStringLiteral("watched.json")));
        seen.clear(QStringLiteral("a"));
        for (int frame = 1; frame <= frames; ++frame)
            seen.mark(QStringLiteral("a"), frame);
        QString error;
        (void)seen.save(&error);
        requireTest(error.isEmpty(), "save what was watched");
    };
    requireTest(watched->text() == QStringLiteral("0% watched") && left->isHidden(), "not watched yet");
    saveWatched(4);
    page.refreshProgress();
    requireTest(shows(QStringLiteral("25% checked")) && watched->text() == QStringLiteral("40% watched") && left->isHidden(),
                "part of it watched");
    saveWatched(10);
    page.refreshProgress();
    requireTest(shows(QStringLiteral("25% checked")) && watched->text() == QStringLiteral("100% watched"),
                "all watched, no box checked by it");
    requireTest(!left->isHidden() && left->text().contains(QStringLiteral("150 boxes")), "and why that is not the end is said");
    saveWatched(0);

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
    requireTest(titles(sequences) == QStringLiteral("All videos,North,South"), "all videos first, then each sequence");
    sequences->setCurrentRow(0);
    requireTest(titles(videos) == QStringLiteral("a,b,c"), "every video once, by name, though c is in two sequences");
    emit videos->itemClicked(videos->item(2));
    requireTest(opened == north && openedFrame == 13, "the copy with the most work in it");
    sequences->setCurrentRow(1);
    requireTest(videos->count() == 2, "North's videos");
    requireTest(near(videos->item(0), 1.0 / 3) && near(videos->item(1), 1.0), "each video has its own share checked");
    emit videos->itemClicked(videos->item(1));
    requireTest(opened == north && openedFrame == 13, "a video opens its sequence where the video starts");
    sequences->setCurrentRow(2);
    requireTest(videos->count() == 1, "South's video");
    sequences->setCurrentRow(0);
    emit videos->itemClicked(videos->item(0));
    requireTest(opened == video && openedFrame == 0, "which opens by itself");
    page.refreshProgress();
    counted();
    requireTest(sequences->currentRow() == 0, "counting again keeps the card chosen");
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
    requireTest(card(sequences, 1).contains("Open in Review") && card(sequences, 1).contains("Edit sequence") &&
                    card(sequences, 1).contains("Remove from project"),
                "a sequence");
    const QString beside = offered(sequences, {sequences->viewport()->width() - 4, 20});
    requireTest(beside.contains("Add videos") && !beside.contains("Remove"), "beside the cards there is nothing to remove");
    requireTest(card(sequences, 0).contains("Add videos") && card(sequences, 0).contains("Remove 1 video added on its own"),
                "all videos: those of sequences go with their sequence");
    sequences->setCurrentRow(1);
    requireTest(card(videos, 0).contains("Open in Review here") && card(videos, 0).contains("Edit sequence") &&
                    card(videos, 0).contains("Remove from sequence"),
                "a sequence's video comes out of its sequence");
    sequences->setCurrentRow(0);
    requireTest(card(videos, 0).contains("Detect") && card(videos, 0).contains("Remove from project"), "a video of its own");
    requireTest(card(videos, 1).contains("Remove from sequence"), "one that is only in a sequence");

    // The Delete key does what the menu's last line says.
    QStringList removed;
    QObject::connect(&page, &DashboardPage::removeMediaRequested, [&](const QStringList& paths) { removed = paths; });
    QObject::connect(&page, &DashboardPage::removeFromSequenceRequested,
                     [&](const QString& from, const QString& clip) { removed = {from, clip}; });
    const auto pressDelete = [&](QListWidget* grid, int row) {
        removed.clear();
        grid->setCurrentRow(row);
        emit grid->findChild<QShortcut*>()->activated();
        return removed;
    };
    requireTest(pressDelete(videos, 0) == QStringList{video} && pressDelete(videos, 1) == QStringList({north, b}), "a video");
    requireTest(pressDelete(sequences, 1) == QStringList{north}, "a whole sequence");
    requireTest(pressDelete(sequences, 0) == QStringList{video}, "the videos added on their own, never a sequence");

    // Added on its own as well as in a sequence: one card, and the menu says
    // that taking the copy out leaves the video.
    page.setProject(QStringLiteral("Three"), root.filePath(QStringLiteral("Three.aqp")), {north, b}, store, false, {});
    counted();
    sequences->setCurrentRow(0);
    requireTest(titles(videos) == QStringLiteral("b,c"), "still once");
    {
        // Watched in the sequence, though b's own copy has more checked.
        aquatrack::data::JsonObservationRepository repository(store);
        std::string error;
        std::vector<aquatrack::domain::Observation> own;
        for (int frame = 1; frame <= 3; ++frame)
            own.push_back(box("b", frame, frame, frame < 3));
        requireTest(repository.open(error) && repository.replaceObservationsForVideo("b", own, error), "check b by itself");
        aquatrack::application::WatchedFrames seen;
        seen.open(root.filePath(QStringLiteral("watched.json")));
        for (int frame = 1; frame <= 20; ++frame)
            seen.mark(QStringLiteral("North"), frame);
        requireTest(seen.save(), "watch the sequence");
        page.refreshProgress();
        counted();
        const auto line = [](const QListWidgetItem* item) {
            return item->data(aquatrack::ui::dashboard::DetailRole).toString();
        };
        requireTest(watched->text() == "100% watched" && line(sequences->item(0)).startsWith("100% watched"),
                    "watched in either copy, on the card as in the survey");
    }
    requireTest(card(videos, 0).contains("Remove separate copy") && pressDelete(videos, 0) == QStringList{b}, "its own copy");
    requireTest(card(sequences, 0).contains("Remove 1 separate copy"), "the same from the card for all");

    // A working copy in the temporary folder is not a second project.
    {
        requireTest(root.mkpath("Work/Bay") && root.mkpath("Temp/x/Bay") && root.mkpath("Temp/Reef"), "folders");
        QStringList files;
        for (const char* name : {"Work/Bay/Bay.aqp", "Temp/x/Bay/Bay.aqp", "Temp/Reef/Reef.aqp"}) {
            files << root.filePath(QLatin1String(name));
            QFile file(files.last());
            requireTest(file.open(QIODevice::WriteOnly), "a project file");
        }
        const QString temp = root.filePath(QStringLiteral("Temp"));
        using namespace aquatrack::application;
        requireTest(withoutTemporaryCopies(files, temp) == QStringList({files[0], files[2]}),
                    "the copy is left out; a project that is only there is not");
        requireTest(permanentCopyOf(files[1], files, temp) == files[0] && permanentCopyOf(files[2], files, temp).isEmpty() &&
                        permanentCopyOf(files[0], files, temp).isEmpty(),
                    "and is known for what it is");
        requireTest(QFile::remove(files[0]), "the project itself goes missing");
        requireTest(withoutTemporaryCopies(files, temp).contains(files[1]), "then its copy is all there is");
    }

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
