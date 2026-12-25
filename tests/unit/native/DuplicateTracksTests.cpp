#include "TestSupport.h"

#include "application/DuplicateTracks.h"

#include <QTemporaryDir>

using namespace aquatrack;
using application::DuplicateAnswers;
using application::findDuplicateTracks;

namespace {

domain::Observation box(int frame, int track, float x, float confidence, float size = 40)
{
    domain::Observation item;
    item.id = "clip:" + std::to_string(frame) + ":" + std::to_string(track);
    item.videoId = "clip";
    item.frameIndex = frame;
    item.localTrackId = track;
    item.box = {x, 100, x + size, 100 + size};
    item.className = "Fish";
    item.confidence = confidence;
    return item;
}

}  // namespace

int main()
{
    std::vector<domain::Observation> all;
    for (int frame = 1; frame <= 10; ++frame)
        all.push_back(box(frame, 1, 100, 0.4F));
    // Track 2 boxes the same fish on frames 3-6 (surer), alone on 11-12.
    for (const int frame : {3, 4, 5, 6})
        all.push_back(box(frame, 2, 105, 0.8F));
    all.push_back(box(11, 2, 105, 0.8F));
    all.push_back(box(12, 2, 105, 0.8F));
    // Track 3 swims past track 1: on it for 2 of the 10 frames they share.
    for (int frame = 1; frame <= 10; ++frame)
        all.push_back(box(frame, 3, float(20 * frame), 0.9F));
    // Tracks 4 and 5 are a loose match; 6 only touches 4.
    for (const int frame : {20, 21, 22}) {
        all.push_back(box(frame, 4, 300, 0.7F));
        all.push_back(box(frame, 5, 320, 0.6F));
        all.push_back(box(frame, 6, 270, 0.6F));
    }

    auto pairs = findDuplicateTracks(all);
    requireTest(pairs.size() == 2, "the double box and the loose match, not the passer-by");
    const auto pair = pairs[0];
    requireTest(pair.close() && pair.keep == 2 && pair.drop == 1, "closest first, the surer track stays");
    requireTest(pair.overlapFrames == 4 && pair.sharedFrames == 4 && pair.dropBoxes.size() == 4 &&
                    pair.dropBoxes.contains("clip:3:1") && pair.keepBoxes.contains("clip:3:2"),
                "only the doubled boxes are named");
    requireTest(pair.bestFrame >= 3 && pair.bestFrame <= 6 && pair.keepBox.x1 == 105 && pair.dropBox.x1 == 100,
                "and shown where both are");
    requireTest(!pairs[1].close() && pairs[1].keep == 4 && pairs[1].drop == 5, "the loose one after");

    for (auto& item : all)
        item.humanVerified = item.localTrackId == 1;
    requireTest(findDuplicateTracks(all)[0].keep == 1, "a person's box outranks a surer detection");

    // "Two fish" is remembered, across restarts and renumbering, until undone.
    QTemporaryDir folder;
    const QString path = folder.filePath(QStringLiteral("not_duplicates.json"));
    DuplicateAnswers answers;
    answers.open(path);
    requireTest(answers.setTwoFish("clip", pair, true), "saved");
    DuplicateAnswers later;
    later.open(path);
    for (auto& item : all)
        if (item.localTrackId == 2)
            item.localTrackId = 77;
    requireTest(findDuplicateTracks(all, later).size() == 1, "not asked again");
    for (auto& item : all)
        item.videoId = "other";
    requireTest(findDuplicateTracks(all, later).size() == 2, "the answer is for one video");
    requireTest(later.setTwoFish("clip", pair, false) && later.isEmpty(), "and can be taken back");
    DuplicateAnswers unwritable;
    unwritable.open(folder.filePath(QStringLiteral("no/such/folder.json")));
    QString error;
    requireTest(!unwritable.setTwoFish("clip", pair, true, &error) && !error.isEmpty() && unwritable.isEmpty(),
                "a failed save is reported, not half kept");
    return 0;
}
