#include "TestSupport.h"

#include "application/BlindReview.h"
#include "application/controllers/ProjectController.h"
#include "data/observations/JsonObservationRepository.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <cmath>
#include <string>

using namespace aquatrack;

namespace {

domain::Observation box(int frame, int track, float x, float size = 20.0F)
{
    domain::Observation item;
    item.videoId = "clip";
    item.id = "clip:" + std::to_string(frame) + ":" + std::to_string(track);
    item.frameIndex = frame;
    item.localTrackId = track;
    item.box = {x, 10, x + size, 10 + size};
    item.className = "Fish";
    item.confidence = 1.0F;
    item.humanVerified = true;
    return item;
}

}  // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QTemporaryDir temp;
    requireTest(temp.isValid(), "temporary folder");
    const QDir root(temp.path());
    std::string why;

    // --- the comparison: only frames both finished, one partner per box
    data::JsonObservationRepository a(root.filePath("a.json"));
    data::JsonObservationRepository b(root.filePath("b.json"));
    requireTest(a.open(why) && b.open(why), "stores open");
    requireTest(application::describe(application::compareReviewers(a, b)).contains("no frame"),
                "nothing to compare is said plainly");
    const std::vector<domain::Observation> mine{box(1, 1, 0), box(1, 2, 100), box(2, 1, 5), box(9, 7, 0)};
    // Frame 1: one box on the same fish and a second one on it too; frame 2
    // agrees; frame 9 is only finished by the first person.
    const std::vector<domain::Observation> theirs{box(1, 4, 0), box(1, 5, 2), box(2, 4, 5), box(9, 4, 300)};
    requireTest(a.replaceObservationsForVideo("clip", mine, why) &&
                    b.replaceObservationsForVideo("clip", theirs, why),
                "boxes stored");
    requireTest(a.setCompleteFrames("clip", {1, 2, 9}, why) && b.setCompleteFrames("clip", {1, 2}, why),
                "frames marked");
    const auto result = application::compareReviewers(a, b);
    requireTest(result.frames == 2 && result.media == 1, "only the frames both finished");
    requireTest(result.onlyFirst == 1 && result.onlySecond == 0, "the unfinished frame is reported");
    requireTest(result.boxesFirst == 3 && result.boxesSecond == 3, "boxes of those frames");
    requireTest(result.matched == 2, "a box has one partner at most");
    requireTest(std::abs(result.score() - 2.0 / 3.0) < 1e-9 && std::abs(result.overlap - 1.0) < 1e-6,
                "score and overlap");
    requireTest(result.fishFirst == 2 && result.fishSecond == 2, "different fish");
    requireTest(application::describe(result).contains("Agreement: 66%"), "rounded down");

    // --- the blind copy: same footage, no boxes, no ground truth
    requireTest(root.mkpath("mot/gt"), "folder");
    for (const char* name : {"clip.mp4", "mot/gt/gt.txt"}) {
        QFile file(root.filePath(name));
        requireTest(file.open(QIODevice::WriteOnly), "file made");
    }
    application::ProjectController source;
    requireTest(source.createProject(root.filePath("first/first.aqp"), "First"), "project made");
    requireTest(source.addMedia(root.filePath("clip.mp4")) && source.addMedia(root.filePath("mot")), "media");
    QStringList leftOut;
    QString error;
    const QString blind =
        application::createBlindProject(*source.project(), temp.path(), "Second", &leftOut, &error);
    requireTest(!blind.isEmpty() && error.isEmpty(), "blind copy made");
    requireTest(leftOut == QStringList{"mot"}, "a folder with ground truth is left out");
    application::ProjectController copy;
    requireTest(copy.openProject(blind, &error), "blind copy opens");
    requireTest(copy.project()->mediaPaths == std::vector<std::string>{source.project()->mediaPaths.front()},
                "the same footage");
    requireTest(copy.project()->projectId != source.project()->projectId &&
                    copy.observationStorePath() != source.observationStorePath(),
                "its own annotations");
    data::JsonObservationRepository empty(copy.observationStorePath());
    requireTest(empty.open(why) && empty.observationsForVideo("clip").empty(), "nothing is boxed");
    requireTest(application::createBlindProject(*source.project(), temp.path(), "Second", nullptr, &error)
                        .isEmpty() &&
                    error.contains("already exists"),
                "an existing folder is never written into");
    return 0;
}
