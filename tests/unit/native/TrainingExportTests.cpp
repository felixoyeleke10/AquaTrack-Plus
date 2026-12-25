#include "TestSupport.h"

#include "application/SceneSignature.h"
#include "application/TrainingExport.h"
#include "application/TrainingPictures.h"
#include "data/media/MediaTools.h"
#include "data/media/VideoSequenceManifest.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QProcess>
#include <QSet>
#include <QTemporaryDir>

#include <cmath>
#include <iostream>
#include <set>
#include <vector>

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

aquatrack::domain::Observation box(const std::string& video, qint64 frame, qint64 track)
{
    aquatrack::domain::Observation item;
    item.id = video + ":" + std::to_string(frame) + ":" + std::to_string(track);
    item.videoId = video;
    item.frameIndex = frame;
    item.localTrackId = track;
    item.box = {10, 10, 20, 20};
    item.className = "Fish";
    item.confidence = 0.9F;
    item.humanVerified = true;
    return item;
}

// 100 frames whose brightness is their number: frame n (1-based) has luma
// 16 + 2(n - 1), so a picture says which frame it is.
bool makeNumbered(const QString& path)
{
    QProcess ffmpeg;
    ffmpeg.start(media::ffmpegTool(QStringLiteral("ffmpeg")),
                 {QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-y"), QStringLiteral("-f"),
                  QStringLiteral("lavfi"), QStringLiteral("-i"),
                  QStringLiteral("color=black:s=160x120:r=30:d=4,format=yuv420p,geq=lum='16+2*N':cb=128:cr=128"),
                  QStringLiteral("-frames:v"), QStringLiteral("100"), QStringLiteral("-c:v"),
                  QStringLiteral("libx264"), QStringLiteral("-crf"), QStringLiteral("5"), path});
    return ffmpeg.waitForFinished(60000) && ffmpeg.exitCode() == 0;
}

int numberIn(const QImage& image)
{
    return image.isNull() ? 0 : int(std::lround(qGray(image.pixel(80, 60)) * 219.0 / 255.0 / 2.0)) + 1;
}

void markComplete(aquatrack::data::JsonObservationRepository& store, const std::string& id,
                  const std::vector<int>& frames)
{
    std::string error;
    std::vector<aquatrack::domain::Observation> boxes;
    std::set<std::int64_t> complete;
    for (const int frame : frames) {
        boxes.push_back(box(id, frame, 1));
        complete.insert(frame);
    }
    requireTest(store.moveVideo(id, id, boxes, complete, error), "store complete frames");
}

}  // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    if (media::ffmpegTool(QStringLiteral("ffmpeg")).isEmpty()) {
        std::cout << "SKIPPED: ffmpeg not found\n";
        return 0;
    }
    QTemporaryDir temporary;
    requireTest(temporary.isValid(), "temporary directory");
    const QDir root(temporary.path());
    const QString a = root.filePath(QStringLiteral("a.mp4"));
    const QString b = root.filePath(QStringLiteral("b.mp4"));
    requireTest(makeVideo(a, 10) && makeVideo(b, 12), "two different videos");

    aquatrack::data::JsonObservationRepository store(root.filePath(QStringLiteral("observations.json")));
    std::string error;
    requireTest(store.open(error), "store");
    // a: frames 2 and 5 complete. b: frame 3 complete; frame 4 has a box but
    // was never marked, so it must not be exported (other fish may be unboxed).
    requireTest(store.replaceObservationsForVideo("a", std::vector{box("a", 2, 1), box("a", 5, 1)}, error) &&
                    store.replaceObservationsForVideo("b", std::vector{box("b", 3, 1), box("b", 4, 2)}, error),
                "boxes");
    requireTest(store.setFrameComplete("a", 2, true, error) && store.setFrameComplete("a", 5, true, error) &&
                    store.setFrameComplete("b", 3, true, error),
                "complete frames");

    const auto plan = aquatrack::application::planTrainingExport({a, b}, store);
    requireTest(plan.mediaItems == 2 && plan.frames == 3 && plan.boxes == 3 && plan.videos == 2 &&
                    plan.unreachable.isEmpty(), "the plan counts what is ready");

    const QString out = root.filePath(QStringLiteral("export"));
    aquatrack::application::TrainingExportResult result;
    QString message;
    requireTest(aquatrack::application::exportTrainingSet({a, b}, store, out, 0.2, {}, result, &message),
                "export runs");
    requireTest(result.frames == 3 && result.boxes == 3, "only complete frames are exported");
    requireTest(result.trainFrames > 0 && result.valFrames > 0 && result.validationItems.size() == 1,
                "whole videos are split between train and val");
    requireTest(!QFile::exists(out + QStringLiteral("/labels/train/b_000004.txt")) &&
                    !QFile::exists(out + QStringLiteral("/labels/val/b_000004.txt")),
                "an unmarked frame is left out");

    const QString split = result.validationItems.first() == QStringLiteral("a") ? QStringLiteral("val")
                                                                               : QStringLiteral("train");
    QFile label(out + QStringLiteral("/labels/%1/a_000002.txt").arg(split));
    requireTest(label.open(QIODevice::ReadOnly), "label written");
    const auto fields = QString::fromUtf8(label.readAll()).trimmed().split(QLatin1Char(' '));
    // Box 10-20 px in a 160 x 120 frame, as YOLO centre / size fractions.
    requireTest(fields.size() == 5 && fields[0] == QStringLiteral("0") &&
                    std::abs(fields[1].toDouble() - 15.0 / 160) < 1e-5 &&
                    std::abs(fields[2].toDouble() - 15.0 / 120) < 1e-5 &&
                    std::abs(fields[3].toDouble() - 10.0 / 160) < 1e-5,
                "YOLO box in fractions of the frame");
    const QImage image(out + QStringLiteral("/images/%1/a_000002.jpg").arg(split));
    requireTest(image.size() == QSize(160, 120), "the frame image at full size");
    requireTest(QFile::exists(out + QStringLiteral("/dataset.yaml")) &&
                    QFile::exists(out + QStringLiteral("/manifest.json")),
                "dataset.yaml and manifest written");

    // ---- Each picture is the frame its labels were drawn on ----------------
    const QString numbered = root.filePath(QStringLiteral("numbered.mp4"));
    requireTest(makeNumbered(numbered), "numbered video");
    {
        aquatrack::data::JsonObservationRepository frames(root.filePath(QStringLiteral("frames.json")));
        requireTest(frames.open(error), "store");
        const std::vector<int> wanted{1, 2, 10, 41, 99, 100};
        markComplete(frames, "numbered", wanted);
        const QString folder = root.filePath(QStringLiteral("exact"));
        requireTest(aquatrack::application::exportTrainingSet({numbered}, frames, folder, 0.2, {}, result, &message) &&
                        result.frames == int(wanted.size()) && result.skipped.isEmpty(),
                    "every frame is exported, the last one too");
        for (const int frame : wanted)
            requireTest(numberIn(QImage(folder + QStringLiteral("/images/train/numbered_%1.jpg")
                                                     .arg(frame, 6, 10, QLatin1Char('0')))) == frame,
                        "the image is the frame it is named after");
    }

    // ---- Footage shared by two items stays on one side of the split --------
    {
        media::VideoSequenceManifest manifest;
        manifest.name = QStringLiteral("Transect");
        media::VideoInfo info;
        requireTest(media::probeVideo(a, info), "probe");
        manifest.clips = {info};
        const QString sequence = root.filePath(QStringLiteral("Transect"));
        requireTest(manifest.save(sequence), "sequence of a.mp4");
        aquatrack::data::JsonObservationRepository shared(root.filePath(QStringLiteral("shared.json")));
        requireTest(shared.open(error), "store");
        markComplete(shared, "a", {2});
        markComplete(shared, "Transect", {2});
        requireTest(aquatrack::application::exportTrainingSet({a, sequence}, shared,
                                                               root.filePath(QStringLiteral("alone")), 0.2, {},
                                                               result, &message) &&
                        result.trainFrames == 2 && result.valFrames == 0,
                    "one piece of footage is never split");
        markComplete(shared, "numbered", {2});
        requireTest(aquatrack::application::exportTrainingSet({a, sequence, numbered}, shared,
                                                               root.filePath(QStringLiteral("grouped")), 0.2, {},
                                                               result, &message),
                    "export");
        const bool aHeld = result.validationItems.contains(QStringLiteral("a"));
        requireTest(result.validationItems.size() == 1 && result.valFrames == (aHeld ? 2 : 1) &&
                        result.trainFrames == (aHeld ? 1 : 2),
                    "the clip and its sequence go to the same side");

        // ---- A sequence of several videos can validate itself -------------
        media::VideoInfo second;
        requireTest(media::probeVideo(b, second), "probe");
        manifest.name = QStringLiteral("Both");
        manifest.clips = {info, second};  // frames 1-10, 11-22
        const QString both = root.filePath(QStringLiteral("Both"));
        requireTest(manifest.save(both), "sequence of two videos");
        markComplete(shared, "Both", {2, 13});
        requireTest(aquatrack::application::exportTrainingSet({both}, shared, root.filePath(QStringLiteral("both")),
                                                               0.2, {}, result, &message) &&
                        result.trainFrames == 1 && result.valFrames == 1 && result.validationItems.size() == 1,
                    "one of its videos is held out");
    }

    // ---- Names that differ only in punctuation do not overwrite each other --
    {
        const QString spaced = root.filePath(QStringLiteral("dive 1.mp4"));
        const QString underscored = root.filePath(QStringLiteral("dive_1.mp4"));
        requireTest(makeVideo(spaced, 6) && makeVideo(underscored, 7), "two videos");
        aquatrack::data::JsonObservationRepository alike(root.filePath(QStringLiteral("alike.json")));
        requireTest(alike.open(error), "store");
        markComplete(alike, "dive 1", {1, 2});
        markComplete(alike, "dive_1", {1, 2});
        const QString folder = root.filePath(QStringLiteral("alike"));
        requireTest(aquatrack::application::exportTrainingSet({spaced, underscored}, alike, folder, 0.2, {},
                                                               result, &message),
                    "export");
        const auto files = [&folder](const char* split) {
            return int(QDir(folder + QStringLiteral("/images/") + QLatin1String(split)).entryList(QDir::Files).size());
        };
        requireTest(result.frames == 4 && files("train") + files("val") == 4, "one file per exported frame");
        const auto names = QDir(folder + QStringLiteral("/images/train")).entryList(QDir::Files) +
                           QDir(folder + QStringLiteral("/images/val")).entryList(QDir::Files);
        requireTest(QSet<QString>(names.begin(), names.end()).size() == 4, "and no name is used twice");
    }

    // ---- Pictures kept in the project outlive the video ---------------------
    {
        const QString moving = root.filePath(QStringLiteral("moving.mp4"));
        requireTest(makeNumbered(moving), "a video that will move");
        aquatrack::data::JsonObservationRepository kept(root.filePath(QStringLiteral("kept.json")));
        requireTest(kept.open(error), "store");
        markComplete(kept, "moving", {7, 20});
        const QString folder = root.filePath(QStringLiteral("training"));
        const aquatrack::application::TrainingPictures pictures(folder);
        media::MediaSource source;
        requireTest(source.open(moving), "open");
        requireTest(pictures.pictureOf(source, 7).isEmpty() && pictures.save(source, 7, {box("moving", 7, 1)}) &&
                        numberIn(QImage(pictures.pictureOf(source, 7))) == 7,
                    "the picture is the frame that was marked");
        requireTest(QFile::rename(moving, root.filePath(QStringLiteral("elsewhere.mp4"))), "move the video");
        const auto left = aquatrack::application::planTrainingExport({moving}, kept, folder);
        requireTest(left.frames == 1 && left.boxes == 1 && left.unreachable == QStringList{QStringLiteral("moving")},
                    "one frame is still there, and the other is reported");
        const QString out = root.filePath(QStringLiteral("outlived"));
        requireTest(aquatrack::application::exportTrainingSet({moving}, kept, out, 0.2, {}, result, &message, folder) &&
                        result.frames == 1 && result.skipped.size() == 1,
                    "the saved picture is exported without its video");
        requireTest(numberIn(QImage(out + QStringLiteral("/images/train/moving_000007.jpg"))) == 7, "the same frame");
        QFile text(out + QStringLiteral("/labels/train/moving_000007.txt"));
        requireTest(text.open(QIODevice::ReadOnly) && text.readAll().startsWith("0 0.093750 0.125000"),
                    "with its box in fractions of the frame");
        const auto without = aquatrack::application::planTrainingExport({moving}, kept);
        requireTest(without.frames == 0 && !without.unreachable.isEmpty(),
                    "a missing video is not mistaken for no complete frames");
        requireTest(QFile::rename(root.filePath(QStringLiteral("elsewhere.mp4")), moving), "put it back");
        pictures.remove(source, 7);
        requireTest(pictures.savedFor("moving").empty(), "a reopened frame loses its picture");
    }

    // ---- Clips of one place are not split between training and testing -------
    {
        QStringList media;
        aquatrack::data::JsonObservationRepository places(root.filePath(QStringLiteral("places.json")));
        requireTest(places.open(error), "store");
        // Three places, filmed as 4, 1 and 1 clips of different lengths; the
        // moving noise stands for fish.
        const char* pictures[] = {"mandelbrot=size=160x120:rate=10:end_scale=3", "testsrc=size=160x120:rate=10",
                                  "smptebars=size=160x120:rate=10"};
        const int clips[] = {4, 1, 1};
        for (int place = 0; place < 3; ++place)
            for (int clip = 0; clip < clips[place]; ++clip) {
                const QString name = QStringLiteral("place%1_%2").arg(place).arg(clip);
                media << root.filePath(name + QStringLiteral(".mp4"));
                QProcess process;
                process.start(aquatrack::media::ffmpegTool(QStringLiteral("ffmpeg")),
                              {"-v", "error", "-y", "-f", "lavfi", "-i", QLatin1String(pictures[place]), "-frames:v",
                               QString::number(6 + place * 5 + clip), "-pix_fmt", "yuv420p", media.last()});
                requireTest(process.waitForFinished(60000) && process.exitCode() == 0, "generate a clip");
                markComplete(places, name.toStdString(), {1, 4});
            }
        const QString folder = root.filePath(QStringLiteral("placesTraining"));
        requireTest(aquatrack::application::exportTrainingSet(media, places, root.filePath(QStringLiteral("places")),
                                                               0.2, {}, result, &message, folder),
                    "export");
        const auto held = [&] { return result.validationItems.filter(QStringLiteral("place0_")).size(); };
        requireTest(result.valFrames > 0 && held() == 0 && result.seenScenes == 0,
                    "a place that is trained on is not tested on");
        const auto plan = aquatrack::application::planTrainingFrames(media, places.completeFrames(), folder, true);
        requireTest(plan.trainFrames == result.trainFrames && plan.valFrames == result.valFrames,
                    "the plan says how it is divided");
        const QStringList one = media.mid(0, 4);
        requireTest(aquatrack::application::exportTrainingSet(one, places, root.filePath(QStringLiteral("one")), 0.2,
                                                               {}, result, &message, root.filePath(QStringLiteral("oneT"))) &&
                        result.valFrames == 2 && result.seenScenes == 1,
                    "with one place only, it is tested there and says so");
    }

    // Nothing marked: a clear message, nothing written.
    aquatrack::data::JsonObservationRepository empty(root.filePath(QStringLiteral("empty.json")));
    requireTest(empty.open(error), "empty store");
    requireTest(!aquatrack::application::exportTrainingSet({a}, empty, root.filePath(QStringLiteral("none")),
                                                           0.2, {}, result, &message) &&
                    message.contains(QStringLiteral("marked complete")),
                "no complete frames is explained");
    return 0;
}
