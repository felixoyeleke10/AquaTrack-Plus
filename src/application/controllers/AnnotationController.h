#pragma once

#include "domain/AnnotationSession.h"
#include "domain/IObservationRepository.h"

#include <QObject>
#include <memory>

namespace aquatrack::application {
class AnnotationController final : public QObject {
  Q_OBJECT
public:
  explicit AnnotationController(domain::IObservationRepository &repository,
                                QObject *parent = nullptr);
  // The name recorded on boxes verified from here on.
  void setReviewer(const std::string &name);
  void open(const domain::VideoId &videoId);
  void begin(const domain::VideoId &videoId,
             std::vector<domain::Observation> observations);
  [[nodiscard]] const std::vector<domain::Observation> &observations() const;
  [[nodiscard]] bool relabel(const domain::ObservationId &id,
                             std::string className, float confidence);
  [[nodiscard]] bool erase(const domain::ObservationId &id);
  [[nodiscard]] bool add(domain::Observation observation);
  [[nodiscard]] bool updateBox(const domain::ObservationId &id, aquatrack::BoundingBox box);
  // Re-labels every observation of `source` from `fromFrame` onward as
  // `target`, in the open video.
  [[nodiscard]] bool mergeTracks(domain::LocalTrackId source,
                                 domain::LocalTrackId target,
                                 std::int64_t fromFrame = 0);
  // Accept (verify every box of) or reject (delete) a whole track in the
  // open video; both undoable.
  [[nodiscard]] bool verifyTrack(domain::LocalTrackId track);
  [[nodiscard]] bool eraseTracks(const std::vector<domain::LocalTrackId> &tracks);
  // Two tracks that are one fish boxed twice (see AnnotationSession).
  [[nodiscard]] bool eraseBoxes(const std::set<domain::ObservationId> &ids);
  [[nodiscard]] bool joinDuplicate(domain::LocalTrackId keep, domain::LocalTrackId drop,
                                   const std::set<domain::ObservationId> &duplicates);
  [[nodiscard]] bool verifyFrame(std::int64_t frame);
  [[nodiscard]] bool verifyFrames(std::int64_t first, std::int64_t last);
  // One track that is really two fish: from `fromFrame` on it becomes
  // `replacement`.
  [[nodiscard]] bool splitTrack(domain::LocalTrackId track, domain::LocalTrackId replacement,
                                std::int64_t fromFrame);
  [[nodiscard]] bool verifyTracks(const std::vector<domain::LocalTrackId> &tracks);
  [[nodiscard]] bool eraseTrack(domain::LocalTrackId track);
  [[nodiscard]] bool hasSession() const { return m_session != nullptr; }
  [[nodiscard]] const domain::VideoId &videoId() const { return m_videoId; }
  [[nodiscard]] bool undo();
  [[nodiscard]] bool redo();
  [[nodiscard]] bool save(QString *error = nullptr);
  [[nodiscard]] bool isDirty() const { return m_dirty; }
  // Something kept with the boxes (a frame's complete mark) needs saving.
  void needsSaving() { changed(); }
  [[nodiscard]] bool canUndo() const {
    return m_session && m_session->canUndo();
  }
  [[nodiscard]] bool canRedo() const {
    return m_session && m_session->canRedo();
  }
signals:
  void annotationsChanged();
  void dirtyChanged(bool dirty);

private:
  void changed();
  domain::IObservationRepository &m_repository;
  domain::VideoId m_videoId;
  std::string m_reviewer;
  std::unique_ptr<domain::AnnotationSession> m_session;
  bool m_dirty = false;
};
} // namespace aquatrack::application
