#pragma once

#include "domain/ProjectManifest.h"

#include <QString>
#include <QStringList>

namespace aquatrack::data {
class JsonObservationRepository;
}

namespace aquatrack::application {

// Two people label the same footage without seeing each other's boxes or the
// detector's; how well they agree is the yardstick for the detector.

// Makes <parentFolder>/<name>/<name>.aqp listing the same media (left where
// it is) with nothing boxed and no models. Folders that carry their own
// ground truth would show it, so they are left out and named in `leftOut`.
// Returns the new project's file, empty on failure.
[[nodiscard]] QString createBlindProject(const domain::ProjectManifest& source,
                                         const QString& parentFolder, const QString& name,
                                         QStringList* leftOut = nullptr,
                                         QString* error = nullptr);

struct Agreement {
    int media = 0;        // items with frames both marked complete
    int frames = 0;       // frames both marked complete; only these count
    int onlyFirst = 0;    // frames only one of them marked complete
    int onlySecond = 0;
    int boxesFirst = 0;
    int boxesSecond = 0;
    int matched = 0;      // boxes of both on the same fish (overlap >= 0.5)
    double overlap = 0.0; // mean overlap of the matched boxes
    int fishFirst = 0;    // different fish in those frames
    int fishSecond = 0;

    // 1 when every box has a partner; the same measure as a detector's F1.
    [[nodiscard]] double score() const;
};

[[nodiscard]] Agreement compareReviewers(const data::JsonObservationRepository& first,
                                         const data::JsonObservationRepository& second);

// The result in plain words, for a dialog or the command line.
[[nodiscard]] QString describe(const Agreement& agreement);

}  // namespace aquatrack::application
