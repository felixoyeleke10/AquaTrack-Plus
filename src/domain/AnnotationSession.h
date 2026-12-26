#pragma once

#include "domain/ScientificTypes.h"

#include <cstddef>
#include <deque>
#include <string>
#include <utility>
#include <set>
#include <vector>

namespace aquatrack::domain {
class AnnotationSession final {
public:
  explicit AnnotationSession(std::vector<Observation> observations = {});
  // The name put on every box verified from here on.
  void setReviewer(std::string name) { m_reviewer = std::move(name); }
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
  // The same for every frame from `first` to `last`, as one undo step.
  [[nodiscard]] bool verifyFrames(const VideoId &videoId, std::int64_t first, std::int64_t last);
  [[nodiscard]] bool eraseTracks(const VideoId &videoId,
                                 const std::vector<LocalTrackId> &tracks);
  // Removes these boxes and no others, as one edit.
  [[nodiscard]] bool eraseBoxes(const std::set<ObservationId> &ids);
  // `drop` is the same fish as `keep`, boxed twice: removes its boxes named in
  // `duplicates` and moves the rest to `keep`, except on frames where `keep`
  // has a box already (a track has one box a frame): those stay as they are.
  // One step to undo.
  [[nodiscard]] bool joinDuplicate(const VideoId &videoId, LocalTrackId keep,
                                   LocalTrackId drop,
                                   const std::set<ObservationId> &duplicates);
  [[nodiscard]] bool splitTrack(const VideoId &videoId, LocalTrackId source,
                                LocalTrackId replacement,
                                std::int64_t fromFrame);
  [[nodiscard]] bool canUndo() const { return !m_undo.empty(); }
  [[nodiscard]] bool canRedo() const { return !m_redo.empty(); }
  bool undo();
  bool redo();

private:
  // What one step changed, not a copy of every box: a long sequence holds
  // tens of thousands, and most edits touch one.
  struct Edit {
    std::vector<std::pair<std::size_t, Observation>> changed;  // the other version
    std::vector<std::pair<std::size_t, Observation>> removed;  // and where it was
    std::vector<Observation> added;  // at the end; filled while undone
    std::size_t addedCount = 0;
    [[nodiscard]] std::size_t size() const {
      return changed.size() + removed.size() + addedCount;
    }
  };
  // Oldest steps are dropped once the history holds this many boxes.
  static constexpr std::size_t MaximumHistory = 400000;

  void record(Edit edit);
  // Applies `change` to every box `wanted` accepts, as one step.
  template <typename Wanted, typename Change>
  bool modify(Wanted wanted, Change change);
  template <typename Wanted> bool remove(Wanted wanted);
  Observation *find(const ObservationId &id);
  void verify(Observation &value) const;
  std::string m_reviewer;
  std::vector<Observation> m_observations;
  std::deque<Edit> m_undo;
  std::vector<Edit> m_redo;
  std::size_t m_history = 0;  // boxes held by m_undo
};
} // namespace aquatrack::domain
