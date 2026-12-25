#pragma once

#include "data/observations/JsonObservationRepository.h"

#include <QString>
#include <QStringList>

#include <cstdint>
#include <functional>
#include <map>
#include <set>

namespace aquatrack::application {

// Turns review work into training data: every frame a reviewer marked
// complete (all fish boxed and checked) becomes an image plus its boxes, in
// the single-class YOLO layout the training tools use (images/{train,val},
// labels/{train,val}, dataset.yaml, manifest.json).
//
// Whole videos go to one split, never both: neighbouring frames of one video
// are near copies, and letting them straddle the split would make the
// validation score meaningless. Each clip of a sequence is a video of its own,
// and the same video in two items counts once. With two or more videos, at
// least one is held out for validation.
//
// Clips of one place filmed from one spot stay together too, as far as there
// are places enough: tested where it was trained, a model looks far better
// than it is elsewhere.
//
// Which side a video is on is kept in `picturesFolder`/split.json and never
// changes: a video once trained on would flatter the model it is later used to
// test. Only new videos are assigned.
//
// `picturesFolder` (the project's training/ folder) supplies pictures saved
// when frames were marked; without one, frames are read from their media.
inline constexpr double HoldOutFraction = 0.2;

struct TrainingExportResult {
    int mediaItems = 0;   // with complete frames
    int frames = 0;       // images written
    int boxes = 0;
    int trainFrames = 0;
    int valFrames = 0;
    QStringList validationItems;  // the videos held out
    int seenScenes = 0;   // of those, how many show a place that is trained on
    QStringList skipped;  // frames that could not be read, as "item frame N"
};

// How much review work is ready to export, without writing anything.
struct TrainingExportPlan {
    int mediaItems = 0;
    int frames = 0;
    int boxes = 0;
    int videos = 0;           // separate videos the frames come from
    int trainFrames = 0;      // how an export would divide them, if asked for
    int valFrames = 0;
    QStringList unreachable;  // media with complete frames that can be read
                              // neither from their files nor from saved pictures
};
[[nodiscard]] TrainingExportPlan planTrainingExport(const QStringList& mediaPaths,
                                                    const data::JsonObservationRepository& store,
                                                    const QString& picturesFolder = {});
// The same from the marks alone (boxes are not counted), so that it can run
// off the UI thread while the store is in use. `divide`: also work out how an
// export would divide them, which has to look at some of the pictures.
using CompleteFrames = std::map<domain::VideoId, std::set<std::int64_t>>;
[[nodiscard]] TrainingExportPlan planTrainingFrames(const QStringList& mediaPaths,
                                                    const CompleteFrames& marks,
                                                    const QString& picturesFolder = {},
                                                    bool divide = false);

// `progress(done, total)` is called as frames are written; returning false
// cancels. Returns false (with `error`) if nothing could be written.
bool exportTrainingSet(const QStringList& mediaPaths, const data::JsonObservationRepository& store,
                       const QString& outputFolder, double validationFraction,
                       const std::function<bool(int, int)>& progress, TrainingExportResult& result,
                       QString* error = nullptr, const QString& picturesFolder = {});

}  // namespace aquatrack::application
