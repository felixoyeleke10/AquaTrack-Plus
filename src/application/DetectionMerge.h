#pragma once

#include "domain/ScientificTypes.h"

#include <cstdint>
#include <set>
#include <vector>

namespace aquatrack::application {

// How surely two boxes on one frame are the same fish, going by where they
// are: 0 when they are not, else their IoU. Detectors draw looser or tighter
// boxes than each other: overlapping by IoU 0.3, or lying mostly inside, is
// enough.
[[nodiscard]] float sameFishOverlap(const aquatrack::BoundingBox& a, const aquatrack::BoundingBox& b);

// The outcome of running a detector again over media that has been reviewed.
struct DetectionMerge {
    std::vector<domain::Observation> observations;  // by frame, then track
    int keptVerified = 0;     // reviewer-verified boxes carried over unchanged
    int replaced = 0;         // unverified boxes from the earlier run, dropped
    int added = 0;            // new detections kept
    int duplicates = 0;       // new detections a verified box already covers
    int continuedTracks = 0;  // new tracks that took over a verified track's ID
};

// What the run covered.
struct MergeScope {
    // Only these frames were analysed (last 0: all of them); boxes on the
    // others stay, verified or not.
    std::int64_t firstFrame = 1;
    std::int64_t lastFrame = 0;
    // A reviewer boxed every fish on these: nothing is added to them.
    std::set<std::int64_t> completeFrames;
};

// Keeps every verified box in `existing` and replaces the unverified rest
// with `detections`:
//  - a detection on a verified box of the same frame is the same fish already
//    confirmed, so it is dropped. Detectors draw looser or tighter boxes than
//    each other: overlapping by IoU 0.3, or lying mostly inside, is enough;
//  - a new track whose dropped boxes all matched one verified track carries
//    that track's ID on, so a reviewed fish keeps its identity in the frames
//    the reviewer has not reached yet (unless the two would share a frame);
//  - every other new track gets an ID no kept track uses.
// Ids are rebuilt as "<video>:<frame>:<track>", made unique if needed.
[[nodiscard]] DetectionMerge mergeDetections(const std::vector<domain::Observation>& existing,
                                             std::vector<domain::Observation> detections,
                                             const MergeScope& scope = {});

}  // namespace aquatrack::application
