#include "TestSupport.h"
#include "domain/AnnotationSession.h"

namespace {
aquatrack::domain::Observation observation(std::string id, std::int64_t frame,
                                           std::int64_t track) {
  return {std::move(id), "video-1",      frame * 40, frame, track,
          std::nullopt,  {1, 2, 20, 30}, "Fish",     0.8F,  false};
}
} // namespace

int main() {
  aquatrack::domain::AnnotationSession session(
      {observation("a", 0, 1), observation("b", 1, 1), observation("c", 2, 1)});
  requireTest(session.relabel("a", "Pollock", 0.95F), "relabel observation");
  requireTest(session.observations()[0].humanVerified, "mark relabel verified");
  requireTest(session.updateBox("a", {2, 3, 22, 33}), "update bounding box");
  requireTest(session.splitTrack("video-1", 1, 8, 2), "split track from frame");
  requireTest(session.observations()[1].localTrackId == 1 &&
                  session.observations()[2].localTrackId == 8,
              "split boundary");
  requireTest(session.mergeTracks("video-1", 8, 1, 2), "merge track");
  requireTest(session.erase("b") && session.observations().size() == 2,
              "delete observation");
  requireTest(session.canUndo() && session.undo(), "undo delete");
  requireTest(session.observations().size() == 3 && session.canRedo(),
              "undo restores state");
  requireTest(session.redo() && session.observations().size() == 2,
              "redo delete");
  requireTest(!session.relabel("missing", "Fish", 1.0F),
              "reject missing observation");
  requireTest(!session.updateBox("a", {1, 1, 1, 2}), "reject invalid box");
  requireTest(!session.mergeTracks("video-1", 1, 1, 0), "reject self merge");

  // Whole-track verdicts from the review queue.
  aquatrack::domain::AnnotationSession review(
      {observation("p", 1, 5), observation("q", 2, 5), observation("r", 1, 6)});
  requireTest(review.verifyTrack("video-1", 5), "accept a track");
  requireTest(review.observations()[0].humanVerified &&
                  review.observations()[1].humanVerified &&
                  !review.observations()[2].humanVerified,
              "accepting verifies only that track's boxes");
  requireTest(!review.verifyTrack("video-1", 5), "nothing left to accept");
  requireTest(review.eraseTrack("video-1", 6) && review.observations().size() == 2,
              "reject deletes the track");
  requireTest(review.undo() && review.observations().size() == 3, "a rejection can be undone");
  requireTest(!review.eraseTrack("video-1", 99), "no such track");

  // Accept all: several tracks in one step, undone in one step.
  aquatrack::domain::AnnotationSession bulk(
      {observation("x", 1, 1), observation("y", 1, 2), observation("z", 1, 3)});
  requireTest(bulk.verifyTracks("video-1", {1, 2}), "accept two tracks at once");
  requireTest(bulk.observations()[0].humanVerified && bulk.observations()[1].humanVerified &&
                  !bulk.observations()[2].humanVerified,
              "only the chosen tracks are accepted");
  // Reject several at once: one undo step.
  aquatrack::domain::AnnotationSession many(
      {observation("m1", 1, 1), observation("m2", 1, 2), observation("m3", 1, 3)});
  requireTest(many.eraseTracks("video-1", {1, 3}) && many.observations().size() == 1 &&
                  many.observations()[0].localTrackId == 2,
              "reject two tracks at once");
  requireTest(many.undo() && many.observations().size() == 3, "one undo restores both");

  // A frame marked complete: every box on it confirmed, other frames untouched.
  aquatrack::domain::AnnotationSession frames(
      {observation("f1", 4, 1), observation("f2", 4, 2), observation("f3", 5, 1)});
  requireTest(frames.verifyFrame("video-1", 4) && frames.observations()[0].humanVerified &&
                  frames.observations()[1].humanVerified && !frames.observations()[2].humanVerified,
              "verify a whole frame");
  requireTest(!frames.verifyFrame("video-1", 4), "nothing left to verify on it");
  // A clip marked as checked: its frames only, and one undo.
  aquatrack::domain::AnnotationSession clip(
      {observation("c1", 3, 1), observation("c2", 4, 1), observation("c3", 6, 1), observation("c4", 7, 1)});
  requireTest(clip.verifyFrames("video-1", 4, 6) && !clip.observations()[0].humanVerified &&
                  clip.observations()[1].humanVerified && clip.observations()[2].humanVerified &&
                  !clip.observations()[3].humanVerified,
              "verify a stretch of frames");
  requireTest(clip.undo() && !clip.observations()[1].humanVerified && !clip.observations()[2].humanVerified,
              "one undo for the stretch");

  // A reviewer draws a fish the detector missed.
  requireTest(bulk.add(observation("new", 5, 4)) && bulk.observations().back().humanVerified,
              "a drawn box is added, as verified");
  requireTest(!bulk.add(observation("new", 6, 4)), "ids stay unique");
  requireTest(bulk.undo() && bulk.observations().size() == 3, "drawing can be undone");
  requireTest(bulk.undo() && !bulk.observations()[0].humanVerified &&
                  !bulk.observations()[1].humanVerified,
              "one undo takes back the whole batch");

  // Undo and redo are exact, order included, whatever the mix of steps.
  const auto same = [](const auto &left, const auto &right) {
    if (left.size() != right.size())
      return false;
    for (std::size_t i = 0; i < left.size(); ++i)
      if (left[i].id != right[i].id || left[i].localTrackId != right[i].localTrackId ||
          left[i].className != right[i].className || left[i].box.x1 != right[i].box.x1 ||
          left[i].humanVerified != right[i].humanVerified)
        return false;
    return true;
  };
  std::vector<aquatrack::domain::Observation> boxes;
  for (int i = 0; i < 12; ++i)
    boxes.push_back(observation("h" + std::to_string(i), i / 2, i % 4 + 1));
  aquatrack::domain::AnnotationSession history(boxes);
  std::vector<std::vector<aquatrack::domain::Observation>> states{history.observations()};
  const auto step = [&](bool done) {
    requireTest(done, "history step applies");
    states.push_back(history.observations());
  };
  step(history.eraseTracks("video-1", {1, 3}));
  step(history.relabel("h1", "Cod", 0.5F));
  step(history.add(observation("drawn", 3, 9)));
  step(history.updateBox("drawn", {5, 5, 9, 9}));
  step(history.erase(history.observations()[0].id));
  step(history.mergeTracks("video-1", 4, 2, 1));
  {
    // Track 3 boxed the same fish as track 9 on frame 3, and went on alone.
    step(history.add(observation("d3", 3, 7)));
    step(history.add(observation("d4", 4, 7)));
    step(history.add(observation("d5", 3, 8)));
    requireTest(!history.joinDuplicate("video-1", 9, 7, {"nothing"}), "nothing to remove, nothing done");
    step(history.joinDuplicate("video-1", 9, 7, {"d3"}));
    int moved = 0;
    for (const auto &value : history.observations()) {
      requireTest(value.id != "d3" && value.localTrackId != 7, "the double box is gone");
      moved += value.id == "d4" && value.localTrackId == 9;
      requireTest(value.id != "d5" || value.localTrackId == 8, "other tracks are left alone");
    }
    requireTest(moved == 1, "the rest carries on as the kept fish");
  }
  step(history.verifyTracks("video-1", {2, 9}) || history.erase("drawn"));
  for (int pass = 0; pass < 2; ++pass) {
    for (std::size_t i = states.size() - 1; i-- > 0;)
      requireTest(history.undo() && same(history.observations(), states[i]), "undo restores exactly");
    requireTest(!history.canUndo(), "back at the start");
    for (std::size_t i = 1; i < states.size(); ++i)
      requireTest(history.redo() && same(history.observations(), states[i]), "redo repeats exactly");
    requireTest(!history.canRedo(), "and at the end");
  }
  return 0;
}
