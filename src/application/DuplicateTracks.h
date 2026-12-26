#pragma once

#include "domain/ScientificTypes.h"

#include <QSet>
#include <QString>

#include <cstdint>
#include <set>
#include <vector>

namespace aquatrack::application {

// Two tracks whose boxes lie on each other for most of the time both are on
// screen: often one fish that was boxed twice, sometimes two fish swimming
// side by side. Or one box lies inside the other: a tail boxed apart from its
// fish, a loose box around a tight one, or a small fish in front of a big one.
// Geometry cannot tell which, so a reviewer always decides.
struct DuplicatePair {
    domain::LocalTrackId keep = 0;  // the suggestion: the surer of the two
    domain::LocalTrackId drop = 0;
    std::set<domain::ObservationId> keepBoxes;  // on the frames where they overlap
    std::set<domain::ObservationId> dropBoxes;
    int overlapFrames = 0;
    int sharedFrames = 0;     // frames with a box of both
    double meanOverlap = 0.0;  // IoU, 0..1, over the overlapping frames
    bool inside = false;       // one box is a much smaller one inside the other
    // Where to look: a frame that shows both large.
    std::int64_t bestFrame = 0;
    aquatrack::BoundingBox keepBox;
    aquatrack::BoundingBox dropBox;

    // Close enough to be offered first. Even so, some are two fish.
    [[nodiscard]] bool close() const { return meanOverlap >= 0.5; }
    // Worth asking about without being asked to: the rest are mostly two fish.
    [[nodiscard]] bool likely() const { return close() || inside; }
};

// The pairs a reviewer has said are two fish. They are remembered by where the
// boxes are, not by track number, so the answer survives merging and
// renumbering, and is asked again if the boxes themselves change.
class DuplicateAnswers {
public:
    // Reads the answers kept in `path` (none if there is no such file).
    // Answers are only kept in memory while `path` is empty.
    void open(const QString& path);
    [[nodiscard]] bool setTwoFish(const domain::VideoId& video, const DuplicatePair& pair, bool twoFish,
                                  QString* error = nullptr);
    [[nodiscard]] bool isTwoFish(const domain::VideoId& video, std::int64_t frame,
                                 const aquatrack::BoundingBox& a, const aquatrack::BoundingBox& b) const;
    [[nodiscard]] bool isEmpty() const { return m_keys.isEmpty(); }

private:
    QString m_path;
    QSet<QString> m_keys;
};

// Every such pair among the observations of one video: the closest first, then
// those with one box inside the other, then the loose ones.
// Tracks that overlap only while passing each other are left out.
[[nodiscard]] std::vector<DuplicatePair> findDuplicateTracks(const std::vector<domain::Observation>& observations,
                                                             const DuplicateAnswers& answers = {});

}  // namespace aquatrack::application
