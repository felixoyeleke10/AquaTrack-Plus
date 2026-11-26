#pragma once

#include "domain/ScientificTypes.h"

#include <string>
#include <vector>

namespace aquatrack::domain {
class AnnotationSession final {
public:
  explicit AnnotationSession(std::vector<Observation> observations = {});
  [[nodiscard]] const std::vector<Observation> &observations() const {
    return m_observations;
  }
  [[nodiscard]] bool relabel(const ObservationId &id, std::string className,
                             float confidence);
  [[nodiscard]] bool updateBox(const ObservationId &id, BoundingBox box);
  // A box a reviewer drew (a fish the detector missed). False if it is
  // invalid or its id is taken.
  [[nodiscard]] bool add(Observation observation);
  [[nodiscard]] bool erase(const ObservationId &id);
  [[nodiscard]] bool mergeTracks(const VideoId &videoId, LocalTrackId source,
                                 LocalTrackId target, std::int64_t fromFrame);
  // A reviewer's verdict on a whole track: accept marks every box verified
  // (false when there is nothing left to verify); reject deletes them all.
  [[nodiscard]] bool verifyTrack(const VideoId &videoId, LocalTrackId track);
  // Several tracks accepted at once: one undo step for the lot.
  [[nodiscard]] bool verifyTracks(const VideoId &videoId,
                                  const std::vector<LocalTrackId> &tracks);
  [[nodiscard]] bool eraseTrack(const VideoId &videoId, LocalTrackId track);
  // Every box on one frame confirmed (the frame was checked as complete).
  // False when there was nothing left to verify.
  [[nodiscard]] bool verifyFrame(const VideoId &videoId, std::int64_t frame);
  [[nodiscard]] bool eraseTracks(const VideoId &videoId,
                                 const std::vector<LocalTrackId> &tracks);
  [[nodiscard]] bool splitTrack(const VideoId &videoId, LocalTrackId source,
                                LocalTrackId replacement,
                                std::int64_t fromFrame);
  [[nodiscard]] bool canUndo() const { return !m_undo.empty(); }
  [[nodiscard]] bool canRedo() const { return !m_redo.empty(); }
  bool undo();
  bool redo();

private:
  void checkpoint();
  Observation *find(const ObservationId &id);
  std::vector<Observation> m_observations;
  std::vector<std::vector<Observation>> m_undo;
  std::vector<std::vector<Observation>> m_redo;
};
} // namespace aquatrack::domain
