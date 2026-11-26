#include "TestSupport.h"

#include "application/TrainingExport.h"
#include "data/media/MediaTools.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QProcess>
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
    requireTest(makeVideo(a, 10) && makeVideo(b, 10), "two 1 s videos");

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
    requireTest(plan.mediaItems == 2 && plan.frames == 3 && plan.boxes == 3, "the plan counts what is ready");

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

    // Nothing marked: a clear message, nothing written.
    aquatrack::data::JsonObservationRepository empty(root.filePath(QStringLiteral("empty.json")));
    requireTest(empty.open(error), "empty store");
    requireTest(!aquatrack::application::exportTrainingSet({a}, empty, root.filePath(QStringLiteral("none")),
                                                           0.2, {}, result, &message) &&
                    message.contains(QStringLiteral("marked complete")),
                "no complete frames is explained");
    return 0;
}
