#pragma once

#include "data/observations/JsonObservationRepository.h"

#include <QString>
#include <QStringList>

#include <functional>

namespace aquatrack::application {

// Turns review work into training data: every frame a reviewer marked
// complete (all fish boxed and checked) becomes an image plus its boxes, in
// the single-class YOLO layout the training tools use (images/{train,val},
// labels/{train,val}, dataset.yaml, manifest.json).
//
// Whole media items go to one split, never both: neighbouring frames of one
// video are near copies, and letting them straddle the split would make the
// validation score meaningless. With two or more items, at least one is held
// out for validation.
struct TrainingExportResult {
    int mediaItems = 0;   // with complete frames
    int frames = 0;       // images written
    int boxes = 0;
    int trainFrames = 0;
    int valFrames = 0;
    QStringList validationItems;
    QStringList skipped;  // frames that could not be read, as "item frame N"
};

// How much review work is ready to export, without writing anything.
struct TrainingExportPlan {
    int mediaItems = 0;
    int frames = 0;
    int boxes = 0;
};
[[nodiscard]] TrainingExportPlan planTrainingExport(const QStringList& mediaPaths,
                                                    const data::JsonObservationRepository& store);

// `progress(done, total)` is called as frames are written; returning false
// cancels. Returns false (with `error`) if nothing could be written.
bool exportTrainingSet(const QStringList& mediaPaths, const data::JsonObservationRepository& store,
                       const QString& outputFolder, double validationFraction,
                       const std::function<bool(int, int)>& progress, TrainingExportResult& result,
                       QString* error = nullptr);

}  // namespace aquatrack::application
