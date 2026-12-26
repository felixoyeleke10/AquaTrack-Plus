#pragma once

#include "data/media/MediaTools.h"

#include <QString>
#include <QStringList>
#include <QVector>

#include <array>

namespace aquatrack::application {

// One video within a sequence.
struct ClipProgress {
    QString path;
    QString name;
    int firstFrame = 1;  // in the sequence's numbering
    int frames = 0;
    qint64 durationMs = 0;
    int observations = 0;
    int verified = 0;
    int tracks = 0;          // seen in this clip
    int verifiedTracks = 0;  // with at least one verified box in it
    int watched = 0;         // frames, as in MediaProgress
};

// Review progress of one media item, as Review would show it: reviewed edits
// from the project's observation store, or, for an image sequence never
// opened in Review, the ground truth that ships with it.
struct MediaProgress {
    QString path;
    QString name;
    media::MediaKind kind = media::MediaKind::Missing;
    bool available = false;  // exists and its metadata could be read
    int frames = 0;
    qint64 durationMs = 0;
    int clips = 0;
    int observations = 0;
    int verified = 0;
    int annotatedFrames = 0;
    int watched = 0;  // frames a reviewer played or stepped through with the boxes showing
    int tracks = 0;
    int verifiedTracks = 0;  // with at least one verified box
    QString detector;       // model behind its detections, if recorded
    qint64 detectedAtMs = 0;
    QVector<ClipProgress> videos;  // of a sequence of videos, in order
};

struct SpeciesCount {
    QString name;
    // Individuals: tracks a reviewer has verified (at least one verified
    // box). Unverified tracker output is fragmented - one fish lost behind
    // weed comes back as a new track - so it is not a count of fish.
    int individuals = 0;
    int tracks = 0;        // every distinct track labelled this species
    int observations = 0;  // boxes
    int verified = 0;      // boxes a person checked
    double meanScore = 0.0;
};

// Boxes one person checked.
struct ReviewerCount {
    QString name;  // empty: checked before names were recorded
    int boxes = 0;
    qint64 lastAtMs = 0;  // 0: not recorded
};

// Where a piece of footage is in the survey workflow.
enum class FootageState {
    NotAnalysed,  // never run through detection or annotated
    Detected,     // analysed (possibly finding nothing), nothing verified yet
    InReview,     // some boxes verified
    Verified,     // every box verified
};
constexpr int kFootageStates = 4;

// Project totals count footage once. The same video can be in a project
// several times (on its own, and as a clip of one or more sequences); each
// video file - or image sequence - is one piece of footage, and its figures
// come from one media item: the one with the most verified boxes; then one
// that was analysed; then one analysed by the project's detector; then the
// one with fewer boxes (more boxes on the same footage is more false
// positives, not more fish); then the first listed. Per-item figures are in
// `media`, unchanged.
struct ProjectSummary {
    QVector<MediaProgress> media;   // in project order
    QVector<ReviewerCount> reviewers;  // most boxes first, footage counted once
    QVector<SpeciesCount> species;  // most individuals first, footage counted once
    int footage = 0;                // distinct videos and image sequences
    qint64 durationMs = 0;
    int frames = 0;
    int annotatedFrames = 0;  // frames with at least one box
    int verifiedFrames = 0;   // frames with at least one verified box
    int watchedFrames = 0;    // in any of the items that have the footage
    int observations = 0;
    int verified = 0;
    int tracks = 0;
    int verifiedTracks = 0;   // tracks with at least one verified box
    // Footage duration in each FootageState, indexed by the enum.
    std::array<qint64, kFootageStates> stateMs{};
    // True when some footage is in more than one media item.
    bool overlapping = false;

    [[nodiscard]] double verifiedRatio() const
    {
        return observations > 0 ? double(verified) / observations : 0.0;
    }
    [[nodiscard]] qint64 msIn(FootageState state) const { return stateMs[std::size_t(state)]; }
};

// Reads each media item's metadata (ffprobe for video), the observation store
// and, beside it, what was watched. `detectorId` is the model the project runs, preferred when the same
// footage was analysed by several. Blocking: run it off the UI thread.
[[nodiscard]] ProjectSummary summarizeProject(const QStringList& mediaPaths,
                                              const QString& observationStore,
                                              const QString& detectorId = QString());

}  // namespace aquatrack::application
