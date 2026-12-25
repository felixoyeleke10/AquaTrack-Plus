#pragma once

#include "domain/IObservationRepository.h"

#include <QString>
#include <map>
#include <optional>
#include <set>
#include <string>

namespace aquatrack::data {
// Which model produced a video's detections, and when: kept so results can
// be traced to the detector after the active one changes.
struct DetectorRun {
  std::string modelId;
  std::string modelName;
  qint64 atMs = 0;  // ms since the epoch
  // How the run was made: the tracker ("botsort", "bytetrack", "iou") and
  // the detection threshold. Trackers keep boxes scoring below the
  // threshold when they continue a track, so this tells those apart from
  // detections. Empty / 0 for runs recorded before they were stored.
  std::string tracker;
  double confidence = 0.0;
  // Set when the boxes were copied from another media item with the same
  // footage (a sequence's clip, another project) rather than detected here.
  std::string source;
};

class JsonObservationRepository final : public domain::IObservationRepository {
public:
  explicit JsonObservationRepository(QString path);
  [[nodiscard]] bool open(std::string &error);
  bool saveSurvey(const domain::Survey &survey, std::string &error) override;
  bool saveObservations(std::span<const domain::Observation> observations,
                        std::string &error) override;
  bool
  replaceObservationsForVideo(const domain::VideoId &id,
                              std::span<const domain::Observation> observations,
                              std::string &error) override;
  [[nodiscard]] std::optional<domain::Survey>
  survey(const domain::SurveyId &id) const override;
  [[nodiscard]] std::vector<domain::Observation>
  observationsForVideo(const domain::VideoId &id) const override;
  [[nodiscard]] bool containsVideo(const domain::VideoId &id) const override;
  // Forgets a video entirely: its observations and the record that it was
  // reviewed (unlike replacing with nothing, which keeps "reviewed, none
  // found"). Used when media is renamed and its annotations move.
  bool removeVideo(const domain::VideoId &id, std::string &error);
  // The detector behind a video's current model boxes, if a run recorded it.
  [[nodiscard]] std::optional<DetectorRun>
  detectorFor(const domain::VideoId &id) const;
  // Records (or, with nullopt, forgets) the detector for a video.
  bool setDetector(const domain::VideoId &id,
                   const std::optional<DetectorRun> &run, std::string &error);

  // Frames a reviewer marked complete: every fish in them is boxed and
  // checked, so they can be used as training data (a fish left unboxed
  // would teach a detector that fish are background).
  bool setFrameComplete(const domain::VideoId &id, std::int64_t frame,
                        bool complete, std::string &error);
  [[nodiscard]] std::set<std::int64_t>
  completeFrames(const domain::VideoId &id) const;
  // Of every video.
  [[nodiscard]] const std::map<domain::VideoId, std::set<std::int64_t>> &
  completeFrames() const { return m_completeFrames; }
  // The whole set for one video, in one write. With `writeNow` false it is
  // written with the next change: the caller is about to save the boxes too.
  bool setCompleteFrames(const domain::VideoId &id,
                         const std::set<std::int64_t> &frames, std::string &error,
                         bool writeNow = true);
  // Everything recorded for `from` becomes `to` (they may be the same video,
  // renumbered), with these boxes and complete frames; the detector run goes
  // along. One write: it happens entirely or not at all.
  bool moveVideo(const domain::VideoId &from, const domain::VideoId &to,
                 std::span<const domain::Observation> observations,
                 const std::set<std::int64_t> &completeFrames, std::string &error);
  // Forgets a video's marks (its boxes were replaced by a new detection run).
  bool clearCompleteFrames(const domain::VideoId &id, std::string &error);

private:
  [[nodiscard]] bool persist(std::string &error) const;
  QString m_path;
  std::map<domain::SurveyId, domain::Survey> m_surveys;
  std::map<domain::ObservationId, domain::Observation> m_observations;
  std::set<domain::VideoId> m_videos;
  std::map<domain::VideoId, DetectorRun> m_detectors;
  std::map<domain::VideoId, std::set<std::int64_t>> m_completeFrames;
};
} // namespace aquatrack::data
