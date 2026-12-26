#include "domain/AnnotationSession.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iterator>
#include <set>
#include <stdexcept>

namespace aquatrack::domain {
AnnotationSession::AnnotationSession(std::vector<Observation> observations)
    : m_observations(std::move(observations)) {
  if (std::any_of(m_observations.cbegin(), m_observations.cend(),
                  [](const auto &value) { return !isValid(value); }))
    throw std::invalid_argument(
        "annotation session contains invalid observations");
}
void AnnotationSession::record(Edit edit) {
  m_history += edit.size();
  m_undo.push_back(std::move(edit));
  m_redo.clear();
  while (m_history > MaximumHistory && m_undo.size() > 1) {
    m_history -= m_undo.front().size();
    m_undo.pop_front();
  }
}
template <typename Wanted, typename Change>
bool AnnotationSession::modify(Wanted wanted, Change change) {
  Edit edit;
  for (std::size_t index = 0; index < m_observations.size(); ++index)
    if (wanted(m_observations[index])) {
      edit.changed.emplace_back(index, m_observations[index]);
      change(m_observations[index]);
    }
  if (edit.changed.empty())
    return false;
  record(std::move(edit));
  return true;
}
template <typename Wanted> bool AnnotationSession::remove(Wanted wanted) {
  Edit edit;
  std::size_t kept = 0;
  for (std::size_t index = 0; index < m_observations.size(); ++index) {
    if (wanted(m_observations[index])) {
      edit.removed.emplace_back(index, std::move(m_observations[index]));
    } else {
      if (kept != index)
        m_observations[kept] = std::move(m_observations[index]);
      ++kept;
    }
  }
  if (edit.removed.empty())
    return false;
  m_observations.resize(kept);
  record(std::move(edit));
  return true;
}
void AnnotationSession::verify(Observation &value) const {
  value.humanVerified = true;
  value.verifiedBy = m_reviewer;
  value.verifiedAtMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::system_clock::now().time_since_epoch())
                           .count();
}
Observation *AnnotationSession::find(const ObservationId &id) {
  const auto found =
      std::find_if(m_observations.begin(), m_observations.end(),
                   [id](const auto &value) { return value.id == id; });
  return found == m_observations.end() ? nullptr : &*found;
}
bool AnnotationSession::relabel(const ObservationId &id, std::string className,
                                float confidence) {
  if (className.empty() || !std::isfinite(confidence) || confidence < 0 ||
      confidence > 1)
    return false;
  return modify([id](const auto &value) { return value.id == id; },
                [&](auto &value) {
                  value.className = className;
                  value.confidence = confidence;
                  verify(value);
                });
}
bool AnnotationSession::updateBox(const ObservationId &id, BoundingBox box) {
  if (box.area() <= 0)
    return false;
  return modify([id](const auto &value) { return value.id == id; },
                [this, &box](auto &value) {
                  value.box = box;
                  verify(value);
                });
}
bool AnnotationSession::add(Observation observation) {
  if (observation.id.empty() || observation.box.area() <= 0 || find(observation.id))
    return false;
  verify(observation);  // a person drew it
  m_observations.push_back(std::move(observation));
  Edit edit;
  edit.addedCount = 1;
  record(std::move(edit));
  return true;
}
bool AnnotationSession::erase(const ObservationId &id) {
  return remove([id](const auto &value) { return value.id == id; });
}
bool AnnotationSession::mergeTracks(const VideoId &videoId, LocalTrackId source,
                                    LocalTrackId target,
                                    std::int64_t fromFrame) {
  if (videoId.empty() || source <= 0 || target <= 0 || source == target ||
      fromFrame < 0)
    return false;
  return modify(
      [&](const auto &value) {
        return value.videoId == videoId && value.localTrackId == source &&
               value.frameIndex >= fromFrame;
      },
      [this, target](auto &value) {
        value.localTrackId = target;
        verify(value);
      });
}
bool AnnotationSession::verifyTrack(const VideoId &videoId, LocalTrackId track) {
  return verifyTracks(videoId, {track});
}
bool AnnotationSession::verifyTracks(const VideoId &videoId,
                                     const std::vector<LocalTrackId> &tracks) {
  const std::set<LocalTrackId> wanted(tracks.begin(), tracks.end());
  return modify(
      [&](const auto &value) {
        return !value.humanVerified && value.videoId == videoId &&
               wanted.count(value.localTrackId) > 0;
      },
      [this](auto &value) { verify(value); });
}
bool AnnotationSession::verifyFrame(const VideoId &videoId, std::int64_t frame) {
  return verifyFrames(videoId, frame, frame);
}

bool AnnotationSession::verifyFrames(const VideoId &videoId, std::int64_t first, std::int64_t last) {
  return modify(
      [&](const auto &value) {
        return value.videoId == videoId && value.frameIndex >= first && value.frameIndex <= last &&
               !value.humanVerified;
      },
      [this](auto &value) { verify(value); });
}
bool AnnotationSession::eraseTrack(const VideoId &videoId, LocalTrackId track) {
  return eraseTracks(videoId, {track});
}
bool AnnotationSession::eraseTracks(const VideoId &videoId,
                                    const std::vector<LocalTrackId> &tracks) {
  const std::set<LocalTrackId> wanted(tracks.begin(), tracks.end());
  return remove([&](const auto &value) {
    return value.videoId == videoId && wanted.count(value.localTrackId) > 0;
  });
}
bool AnnotationSession::eraseBoxes(const std::set<ObservationId> &ids) {
  return remove([&](const auto &value) { return ids.count(value.id) > 0; });
}
bool AnnotationSession::joinDuplicate(const VideoId &videoId, LocalTrackId keep,
                                      LocalTrackId drop,
                                      const std::set<ObservationId> &duplicates) {
  if (keep == drop || keep <= 0 || drop <= 0)
    return false;
  std::set<std::int64_t> taken;
  bool any = false;
  for (const auto &value : m_observations) {
    if (value.videoId != videoId)
      continue;
    if (value.localTrackId == keep)
      taken.insert(value.frameIndex);
    any = any || (value.localTrackId == drop && duplicates.contains(value.id));
  }
  if (!any || taken.empty())
    return false;
  Edit edit;
  std::size_t kept = 0;
  for (std::size_t index = 0; index < m_observations.size(); ++index) {
    auto &value = m_observations[index];
    const bool dropped = value.videoId == videoId && value.localTrackId == drop;
    if (dropped && duplicates.contains(value.id)) {
      edit.removed.emplace_back(index, std::move(value));
      continue;
    }
    if (dropped && !taken.contains(value.frameIndex)) {
      edit.changed.emplace_back(kept, value);  // where it is after the removal
      value.localTrackId = keep;
    }
    if (kept != index)
      m_observations[kept] = std::move(value);
    ++kept;
  }
  m_observations.resize(kept);
  record(std::move(edit));
  return true;
}
bool AnnotationSession::splitTrack(const VideoId &videoId, LocalTrackId source,
                                   LocalTrackId replacement,
                                   std::int64_t fromFrame) {
  return mergeTracks(videoId, source, replacement, fromFrame);
}
bool AnnotationSession::undo() {
  if (m_undo.empty())
    return false;
  Edit edit = std::move(m_undo.back());
  m_undo.pop_back();
  m_history -= edit.size();
  for (auto &[index, other] : edit.changed)
    std::swap(m_observations[index], other);
  if (edit.addedCount > 0) {
    const auto from = m_observations.end() - std::ptrdiff_t(edit.addedCount);
    edit.added.assign(std::make_move_iterator(from),
                      std::make_move_iterator(m_observations.end()));
    m_observations.erase(from, m_observations.end());
  }
  if (!edit.removed.empty()) {
    // Back where they were, in one pass (positions are ascending).
    std::vector<Observation> restored;
    restored.reserve(m_observations.size() + edit.removed.size());
    std::size_t kept = 0;
    for (const auto &[index, value] : edit.removed) {
      while (restored.size() < index)
        restored.push_back(std::move(m_observations[kept++]));
      restored.push_back(value);
    }
    while (kept < m_observations.size())
      restored.push_back(std::move(m_observations[kept++]));
    m_observations = std::move(restored);
  }
  m_redo.push_back(std::move(edit));
  return true;
}
bool AnnotationSession::redo() {
  if (m_redo.empty())
    return false;
  Edit edit = std::move(m_redo.back());
  m_redo.pop_back();
  for (auto &value : edit.added)
    m_observations.push_back(std::move(value));
  edit.added.clear();
  if (!edit.removed.empty()) {
    std::size_t next = 0;
    std::size_t kept = 0;
    for (std::size_t index = 0; index < m_observations.size(); ++index) {
      if (next < edit.removed.size() && edit.removed[next].first == index) {
        ++next;
        continue;
      }
      if (kept != index)
        m_observations[kept] = std::move(m_observations[index]);
      ++kept;
    }
    m_observations.resize(kept);
  }
  // Changes are recorded at the positions left after any removal.
  for (auto &[index, other] : edit.changed)
    std::swap(m_observations[index], other);
  m_history += edit.size();
  m_undo.push_back(std::move(edit));
  return true;
}
} // namespace aquatrack::domain
