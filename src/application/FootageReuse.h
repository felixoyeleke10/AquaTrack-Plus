#pragma once

#include "data/media/MediaSource.h"
#include "data/observations/JsonObservationRepository.h"
#include "domain/ScientificTypes.h"

#include <QString>
#include <QStringList>

#include <optional>
#include <vector>

namespace aquatrack::application {

// Detections are stored per media item, but the same footage is often in a
// project several times - a video on its own and as a clip of a sequence -
// and in other projects too. These find analysis already done on a media
// item's footage elsewhere and carry it over, so nothing is detected twice.

// Identifies a video file by name and size, not path: a project that copies
// its media into its own folder still has the same footage. An image
// sequence is its folder name and frame count.
[[nodiscard]] QString footageIdentity(const QString& videoPath);

// One media item with analysis, somewhere: its frames, its boxes (frame
// numbers on its own timeline) and the run that made them.
struct FootageCandidate {
    QString label;  // "video_001 to video_054", or "Brackish survey > video_003"
    media::MediaSource source;
    std::vector<domain::Observation> observations;
    std::optional<data::DetectorRun> run;
};

// The analysis to carry over to one media item.
struct ReusePlan {
    std::vector<domain::Observation> observations;  // on the target's frames
    int verified = 0;            // boxes a reviewer confirmed, kept as such
    int coveredSegments = 0;     // the target's clips found analysed
    int totalSegments = 0;
    QStringList sources;         // labels of the candidates used
    std::optional<data::DetectorRun> run;  // its provenance, "source" filled in
    [[nodiscard]] bool empty() const { return coveredSegments == 0; }
};

// For each of the target's clips (or the whole of an image sequence), the
// candidate that reviewed that footage best: most verified boxes, then the
// project's detector (`preferredModelId`), then the most recent run, then
// the first listed. Frames are mapped onto the target's timeline, verified
// flags kept, and tracks numbered 1, 2, 3... in order of appearance (tracks
// from different candidates never merge).
[[nodiscard]] ReusePlan planReuse(const media::MediaSource& target,
                                  const std::vector<FootageCandidate>& candidates,
                                  const QString& preferredModelId = QString());

// The items of one observation store that share footage with `target` and
// have analysis. `mediaPaths` are that project's media items; the target's
// own path is skipped. `labelPrefix` (e.g. "Brackish survey > ") marks
// candidates from another project.
[[nodiscard]] std::vector<FootageCandidate> candidatesInStore(
    const media::MediaSource& target, const QStringList& mediaPaths,
    const data::JsonObservationRepository& store, const QString& labelPrefix = QString());

// A project file's media items (absolute) and observation store, read
// without opening the project. False if it cannot be read.
struct ProjectFootage {
    QString name;
    QStringList mediaPaths;
    QString storePath;
};
[[nodiscard]] bool readProjectFootage(const QString& projectFile, ProjectFootage& footage);

}  // namespace aquatrack::application
