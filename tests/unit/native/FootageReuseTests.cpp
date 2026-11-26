#include "TestSupport.h"

#include "application/FootageReuse.h"
#include "data/media/MediaTools.h"
#include "data/media/VideoProbe.h"
#include "data/media/VideoSequenceManifest.h"
#include "data/observations/JsonObservationRepository.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>

#include <iostream>

namespace media = aquatrack::media;
using aquatrack::application::candidatesInStore;
using aquatrack::application::footageIdentity;
using aquatrack::application::planReuse;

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

bool makeSequence(const QString& folder, const QString& name, const QStringList& clips)
{
    media::VideoSequenceManifest manifest;
    manifest.name = name;
    for (const QString& path : clips) {
        media::VideoInfo info;
        if (!media::probeVideo(path, info))
            return false;
        manifest.clips.push_back(info);
    }
    return manifest.save(folder);
}

aquatrack::domain::Observation box(const std::string& video, qint64 frame, qint64 track,
                                   bool verified = false)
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

media::MediaSource opened(const QString& path)
{
    media::MediaSource source;
    requireTest(source.open(path), "open media");
    return source;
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
    const QString c = root.filePath(QStringLiteral("c.mp4"));
    requireTest(makeVideo(a, 10) && makeVideo(b, 10) && makeVideo(c, 10), "three 1 s clips");
    const QString seq = root.filePath(QStringLiteral("Seq"));    // a, b, c
    const QString pair = root.filePath(QStringLiteral("Pair"));  // a, b
    requireTest(makeSequence(seq, QStringLiteral("Seq"), {a, b, c}) &&
                    makeSequence(pair, QStringLiteral("Pair"), {a, b}),
                "two sequences over the same clips");

    // Identity follows the file, not where it lives.
    requireTest(QDir(root).mkpath(QStringLiteral("copy")) &&
                    QFile::copy(b, root.filePath(QStringLiteral("copy/b.mp4"))),
                "a copy of b elsewhere");
    requireTest(footageIdentity(root.filePath(QStringLiteral("copy/b.mp4"))) == footageIdentity(b),
                "a copied video is the same footage");
    requireTest(footageIdentity(a) != footageIdentity(b), "different files differ");
    requireTest(footageIdentity(root.filePath(QStringLiteral("gone.mp4"))).isEmpty(),
                "a missing file matches nothing");

    // The store: the sequence detected (one verified box on clip b), clip a
    // reviewed on its own, clip b detected on its own.
    const QString storePath = root.filePath(QStringLiteral("observations.json"));
    aquatrack::data::JsonObservationRepository store(storePath);
    std::string error;
    requireTest(store.open(error), "open store");
    requireTest(store.replaceObservationsForVideo(
                    "Seq", std::vector{box("Seq", 3, 5), box("Seq", 12, 6, true), box("Seq", 15, 6)},
                    error) &&
                    store.setDetector("Seq", aquatrack::data::DetectorRun{"rtdetr", "RT-DETR-L", 100,
                                                                          "botsort", 0.35},
                                      error),
                "store the sequence's run");
    requireTest(store.replaceObservationsForVideo(
                    "a", std::vector{box("a", 1, 9, true), box("a", 2, 9, true)}, error),
                "store a's review");
    requireTest(store.replaceObservationsForVideo("b", std::vector{box("b", 4, 9)}, error),
                "store b's detections");
    const QStringList project{a, b, c, seq, pair};

    // 1. A clip opened on its own reuses the sequence's analysis of it.
    {
        const auto target = opened(c);
        const auto plan = planReuse(target, candidatesInStore(target, project, store));
        requireTest(!plan.empty() && plan.coveredSegments == 1 && plan.totalSegments == 1,
                    "c is found inside the sequence");
        requireTest(plan.observations.empty(), "the sequence found nothing on c: nothing to copy");
    }
    {
        // b: the sequence has a verified box on it, b's own run has none.
        media::MediaSource target;
        requireTest(target.open(b), "open b");
        // Pretend b has no analysis of its own: search without it.
        aquatrack::data::JsonObservationRepository withoutB(storePath);
        requireTest(withoutB.open(error) && withoutB.removeVideo("b", error), "store without b");
        const auto plan = planReuse(target, candidatesInStore(target, project, withoutB));
        requireTest(plan.sources == QStringList{QStringLiteral("Seq")}, "copied from the sequence");
        requireTest(plan.observations.size() == 2 && plan.observations[0].frameIndex == 2 &&
                        plan.observations[1].frameIndex == 5,
                    "sequence frames 12 and 15 land on b's frames 2 and 5");
        requireTest(plan.verified == 1 && plan.observations[0].humanVerified,
                    "a reviewer's verification carries over");
        requireTest(plan.observations[0].localTrackId == 1 && plan.observations[0].videoId == "b" &&
                        plan.observations[0].id == "b:2:1",
                    "renumbered and re-keyed for b");
        requireTest(plan.run && plan.run->modelId == "rtdetr" && plan.run->source == "Seq",
                    "provenance names the model and the source");
        store.removeVideo("b", error);  // restore for the cases below
        requireTest(store.replaceObservationsForVideo("b", std::vector{box("b", 4, 9)}, error),
                    "restore b");
    }

    // 2. A sequence is stitched from its clips, each from its best source.
    {
        const auto target = opened(pair);
        const auto plan = planReuse(target, candidatesInStore(target, project, store));
        requireTest(plan.coveredSegments == 2 && plan.totalSegments == 2, "both clips covered");
        // Clip a: a's own review (2 verified) beats the sequence (0 verified).
        // Clip b: the sequence (1 verified) beats b's own run (0 verified).
        requireTest(plan.sources.contains(QStringLiteral("a")) &&
                        plan.sources.contains(QStringLiteral("Seq")) &&
                        !plan.sources.contains(QStringLiteral("b")),
                    "each clip from the item that reviewed it best");
        requireTest(plan.observations.size() == 4 && plan.verified == 3, "4 boxes, 3 verified");
        std::set<qint64> tracks;
        for (const auto& item : plan.observations)
            tracks.insert(item.localTrackId);
        requireTest(tracks == std::set<qint64>{1, 2},
                    "a's track 9 and the sequence's track 6 stay two tracks, numbered 1 and 2");
        requireTest(plan.observations.back().frameIndex == 15, "clip b's frames follow clip a's");
        requireTest(plan.run && plan.run->modelName == "Several models",
                    "mixed sources are not passed off as one model's run");
    }

    // 3. Footage nobody analysed: nothing to offer.
    {
        aquatrack::data::JsonObservationRepository empty(root.filePath(QStringLiteral("empty.json")));
        requireTest(empty.open(error), "empty store");
        const auto target = opened(b);
        requireTest(planReuse(target, candidatesInStore(target, project, empty)).empty(),
                    "no analysis, no plan");
    }
    return 0;
}
