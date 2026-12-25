#pragma once

#include "domain/ScientificTypes.h"

#include <QHash>
#include <QString>

#include <vector>

namespace aquatrack::application {

// How much a track can be trusted to be one real fish, before review.
enum class TrackReliability {
    Verified,  // a reviewer confirmed at least one of its boxes
    Reliable,
    Uncertain,
    Doubtful,
};

// Evidence for one track. "Detected" boxes scored at or above the run's
// detection threshold; "kept" boxes scored below it and were kept by the
// tracker because they continue the track (ByteTrack / BoT-SORT do this to
// follow a fish through a blurred or half-hidden frame).
struct TrackQuality {
    qint64 trackId = 0;
    int boxes = 0;
    int detected = 0;
    int kept = 0;
    int verified = 0;
    qint64 firstFrame = 0;
    qint64 lastFrame = 0;
    qint64 bestFrame = 0;         // where it scored highest: the frame to review it on
    double coverage = 0.0;        // boxes / frames spanned: 1 = never lost
    double peakConfidence = 0.0;  // mean of its five best scores
    double score = 0.0;           // 0-1, see assessTracks
    TrackReliability reliability = TrackReliability::Doubtful;
};

// Scores every track. `threshold` is the run's detection threshold (0 when
// unknown: 0.35 is assumed). The score weighs how confidently the detector
// saw the fish at its best (relative to the model's own threshold, since
// models score on different scales), how long it was detected for, and how
// rarely it was lost:
//   0.5 * min(1, peak / (2 * threshold)) + 0.3 * min(1, detected / 30)
//     + 0.2 * coverage * min(1, boxes / 10)
// Reliable >= 0.7, Uncertain >= 0.4, else Doubtful. The weights are a
// starting point, to be calibrated against ground-truth tracks.
[[nodiscard]] QHash<qint64, TrackQuality> assessTracks(
    const std::vector<domain::Observation>& observations, double threshold);

[[nodiscard]] QString reliabilityName(TrackReliability reliability);

// "botsort" -> "BoT-SORT"; unknown ids are returned as given.
[[nodiscard]] QString trackerDisplayName(const QString& tracker);

}  // namespace aquatrack::application
