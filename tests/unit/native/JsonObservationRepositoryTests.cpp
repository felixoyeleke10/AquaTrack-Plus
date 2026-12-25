#include "TestSupport.h"
#include "data/observations/JsonObservationRepository.h"

#include <QTemporaryDir>

int main() {
  QTemporaryDir temporary;
  requireTest(temporary.isValid(), "temporary directory");
  const QString path = temporary.filePath(QStringLiteral("observations.json"));
  std::string error;
  aquatrack::data::JsonObservationRepository repository(path);
  requireTest(repository.open(error), "open empty repository");
  aquatrack::domain::Survey survey{
      "survey-1", "Harbour survey", 100, "Holyrood", {"video-1"}};
  requireTest(repository.saveSurvey(survey, error), "save survey");
  aquatrack::domain::Observation observation{
      "obs-1",      "video-1",      40,     1,     7,
      std::nullopt, {1, 2, 20, 30}, "Fish", 0.85F, false};
  requireTest(repository.saveObservations({&observation, 1}, error),
              "save observation");
  observation.confidence = 0.9F;
  requireTest(repository.saveObservations({&observation, 1}, error),
              "idempotent observation upsert");
  aquatrack::data::JsonObservationRepository reopened(path);
  requireTest(reopened.open(error), "reopen repository");
  requireTest(reopened.survey("survey-1").has_value(), "survey round trip");
  const auto observations = reopened.observationsForVideo("video-1");
  requireTest(observations.size() == 1 && observations[0].confidence == 0.9F,
              "observation upsert round trip");
  requireTest(reopened.replaceObservationsForVideo("video-1", {}, error),
              "replace video observations with empty set");
  requireTest(reopened.observationsForVideo("video-1").empty(),
              "persist observation deletion");
  aquatrack::data::JsonObservationRepository emptyReopened(path);
  requireTest(emptyReopened.open(error), "reopen empty video record");
  requireTest(emptyReopened.containsVideo("video-1") &&
                  emptyReopened.observationsForVideo("video-1").empty(),
              "distinguish saved empty video from absent video");
  requireTest(emptyReopened.removeVideo("video-1", error) &&
                  !emptyReopened.containsVideo("video-1"),
              "removing a video forgets that it was reviewed");
  aquatrack::data::JsonObservationRepository removedReopened(path);
  requireTest(removedReopened.open(error) && !removedReopened.containsVideo("video-1"),
              "video removal is persisted");
  observation.confidence = 2.0F;
  requireTest(!reopened.saveObservations({&observation, 1}, error),
              "reject invalid observation");

  // A detection run keeps its tracker and threshold, so the app can tell
  // tracker-kept boxes from detections after a restart.
  const QString runPath = temporary.filePath(QStringLiteral("runs.json"));
  {
    aquatrack::data::JsonObservationRepository runs(runPath);
    requireTest(runs.open(error), "open run store");
    requireTest(runs.setDetector("clip", aquatrack::data::DetectorRun{"rtdetr", "RT-DETR-L", 5,
                                                                      "botsort", 0.35},
                                 error),
                "record a run");
  }
  aquatrack::data::JsonObservationRepository runsReopened(runPath);
  requireTest(runsReopened.open(error), "reopen run store");
  const auto run = runsReopened.detectorFor("clip");
  requireTest(run && run->tracker == "botsort" && run->confidence == 0.35,
              "tracker and threshold survive a reopen");

  // Frames marked complete (fit for training) are remembered per video.
  requireTest(runsReopened.setFrameComplete("clip", 12, true, error) &&
                  runsReopened.setFrameComplete("clip", 3, true, error) &&
                  runsReopened.setFrameComplete("clip", 12, false, error),
              "mark and unmark frames");
  {
    aquatrack::data::JsonObservationRepository again(runPath);
    requireTest(again.open(error) && again.completeFrames("clip") == std::set<std::int64_t>{3},
                "complete frames survive a reopen");
    requireTest(again.clearCompleteFrames("clip", error) && again.completeFrames("clip").empty(),
                "a new detection run clears them");
  }

  // Awkward names and numbers survive the round trip.
  {
    const QString exactPath = temporary.filePath(QStringLiteral("exact.json"));
    aquatrack::data::JsonObservationRepository exact(exactPath);
    const std::string name = "Dive \"12\\30\"\n\t\x01 caf\xc3\xa9";
    aquatrack::domain::Observation item{name + ":1:7", name, 40, 1, 7, 3,
                                        {0.1F, 100000, 1234.5678F, 1e6F}, name, 1e-7F, true};
    requireTest(exact.open(error) && exact.saveObservations({&item, 1}, error) &&
                    exact.setFrameComplete(name, 1, true, error) &&
                    exact.setDetector(name, aquatrack::data::DetectorRun{"m", "M", 5, "botsort", 0.35}, error),
                "save awkward values");
    aquatrack::data::JsonObservationRepository back(exactPath);
    requireTest(back.open(error), "the file is valid JSON");
    const auto read = back.observationsForVideo(name);
    requireTest(read.size() == 1 && read[0].id == item.id && read[0].className == name &&
                    read[0].globalTrackId == item.globalTrackId && read[0].confidence == item.confidence &&
                    read[0].box.x1 == item.box.x1 && read[0].box.y1 == item.box.y1 &&
                    read[0].box.x2 == item.box.x2 && read[0].box.y2 == item.box.y2 && read[0].humanVerified,
                "every value reads back exactly");

    // Renaming carries everything; a video with only complete frames counts.
    item.videoId = "renamed";
    item.id = "renamed:9:7";
    requireTest(back.moveVideo(name, "renamed", {&item, 1}, {9}, error), "move a video");
    aquatrack::data::JsonObservationRepository moved(exactPath);
    requireTest(moved.open(error) && !moved.containsVideo(name) && !moved.detectorFor(name) &&
                    moved.completeFrames(name).empty() && moved.observationsForVideo("renamed").size() == 1 &&
                    moved.completeFrames("renamed") == std::set<std::int64_t>{9} && moved.detectorFor("renamed"),
                "boxes, complete frames and detector run all move");
    requireTest(moved.setFrameComplete("empty-water", 4, true, error) &&
                    moved.removeVideo("empty-water", error) && moved.completeFrames("empty-water").empty(),
                "removing a video with no boxes forgets its complete frames");
  }
  return 0;
}
