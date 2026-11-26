#include "application/TrackQuality.h"

#include <algorithm>
#include <functional>

namespace aquatrack::application {

QHash<qint64, TrackQuality> assessTracks(const std::vector<domain::Observation>& observations,
                                         double threshold)
{
    const double cutoff = threshold > 0.0 ? threshold : 0.35;
    QHash<qint64, TrackQuality> tracks;
    QHash<qint64, std::vector<float>> scores;
    QHash<qint64, float> bestScore;
    for (const auto& observation : observations) {
        auto& track = tracks[observation.localTrackId];
        auto& values = scores[observation.localTrackId];
        float& best = bestScore[observation.localTrackId];
        if (track.boxes == 0) {
            track.trackId = observation.localTrackId;
            track.firstFrame = track.lastFrame = track.bestFrame = observation.frameIndex;
            best = observation.confidence;
        } else if (observation.confidence > best) {
            track.bestFrame = observation.frameIndex;
            best = observation.confidence;
        }
        ++track.boxes;
        track.firstFrame = std::min<qint64>(track.firstFrame, observation.frameIndex);
        track.lastFrame = std::max<qint64>(track.lastFrame, observation.frameIndex);
        if (observation.humanVerified)
            ++track.verified;
        if (double(observation.confidence) >= cutoff)
            ++track.detected;
        else
            ++track.kept;
        values.push_back(observation.confidence);
    }
    for (auto it = tracks.begin(); it != tracks.end(); ++it) {
        auto& track = it.value();
        auto& values = scores[it.key()];
        const std::size_t top = std::min<std::size_t>(5, values.size());
        std::partial_sort(values.begin(), values.begin() + std::ptrdiff_t(top), values.end(),
                          std::greater<>());
        double sum = 0.0;
        for (std::size_t i = 0; i < top; ++i)
            sum += values[i];
        track.peakConfidence = top > 0 ? sum / double(top) : 0.0;
        track.coverage = double(track.boxes) / double(track.lastFrame - track.firstFrame + 1);
        track.score = 0.5 * std::min(1.0, track.peakConfidence / (2.0 * cutoff)) +
                      0.3 * std::min(1.0, track.detected / 30.0) +
                      // Never losing a fish only counts once there is a
                      // track to lose: one box always has full coverage.
                      0.2 * std::min(1.0, track.coverage) * std::min(1.0, track.boxes / 10.0);
        track.reliability = track.verified > 0   ? TrackReliability::Verified
                            : track.score >= 0.7 ? TrackReliability::Reliable
                            : track.score >= 0.4 ? TrackReliability::Uncertain
                                                 : TrackReliability::Doubtful;
    }
    return tracks;
}

QString reliabilityName(TrackReliability reliability)
{
    switch (reliability) {
    case TrackReliability::Verified:
        return QStringLiteral("Verified");
    case TrackReliability::Reliable:
        return QStringLiteral("Reliable");
    case TrackReliability::Uncertain:
        return QStringLiteral("Uncertain");
    case TrackReliability::Doubtful:
        break;
    }
    return QStringLiteral("Doubtful");
}

QString trackerDisplayName(const QString& tracker)
{
    if (tracker == QLatin1String("botsort"))
        return QStringLiteral("BoT-SORT");
    if (tracker == QLatin1String("bytetrack"))
        return QStringLiteral("ByteTrack");
    if (tracker == QLatin1String("iou"))
        return QStringLiteral("IoU tracker");
    return tracker;
}

}  // namespace aquatrack::application
