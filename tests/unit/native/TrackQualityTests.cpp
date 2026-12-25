#include "TestSupport.h"

#include "application/TrackQuality.h"

using aquatrack::application::TrackReliability;

namespace {

aquatrack::domain::Observation box(qint64 track, qint64 frame, float confidence,
                                   bool verified = false)
{
    aquatrack::domain::Observation item;
    item.id = std::to_string(track) + ":" + std::to_string(frame);
    item.videoId = "v";
    item.frameIndex = frame;
    item.localTrackId = track;
    item.box = {10, 10, 20, 20};
    item.className = "Fish";
    item.confidence = confidence;
    item.humanVerified = verified;
    return item;
}

}  // namespace

int main()
{
    std::vector<aquatrack::domain::Observation> all;
    // Track 1: seen clearly for 40 frames without a break.
    for (qint64 frame = 1; frame <= 40; ++frame)
        all.push_back(box(1, frame, 0.8F));
    // Track 2: one weak box, then nothing - a likely false alarm.
    all.push_back(box(2, 5, 0.36F));
    // Track 3: faint throughout, mostly kept by the tracker below the 0.35
    // threshold, but followed steadily for 30 frames.
    for (qint64 frame = 1; frame <= 30; ++frame)
        all.push_back(box(3, frame, frame % 3 == 0 ? 0.40F : 0.25F));
    // Track 4: a weak track a reviewer has confirmed.
    all.push_back(box(4, 1, 0.2F, true));

    const auto tracks = aquatrack::application::assessTracks(all, 0.35);
    requireTest(tracks.size() == 4, "every track is assessed");

    const auto& clear = tracks.value(1);
    requireTest(clear.detected == 40 && clear.kept == 0 && clear.coverage == 1.0,
                "a clear track: all detected, never lost");
    requireTest(clear.reliability == TrackReliability::Reliable, "a clear track is reliable");

    requireTest(tracks.value(2).reliability == TrackReliability::Doubtful,
                "a single weak box is doubtful");

    const auto& faint = tracks.value(3);
    requireTest(faint.kept == 20 && faint.detected == 10, "boxes under the threshold count as kept");
    requireTest(faint.reliability == TrackReliability::Uncertain,
                "a faint but steady track is uncertain, not dismissed");
    requireTest(faint.bestFrame == 3, "review starts where the fish scored highest");

    requireTest(tracks.value(4).reliability == TrackReliability::Verified,
                "a reviewer's confirmation outranks the score");

    // Scores are relative to the model's own threshold: the same faint
    // track from a model tuned to 0.16 is strong evidence.
    const auto tuned = aquatrack::application::assessTracks(all, 0.16);
    requireTest(tuned.value(3).score > faint.score, "a lower threshold model rates it higher");

    requireTest(aquatrack::application::trackerDisplayName(QStringLiteral("botsort")) ==
                    QStringLiteral("BoT-SORT"),
                "tracker names are shown properly");
    return 0;
}
