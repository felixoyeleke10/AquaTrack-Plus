#include "application/controllers/AnnotationController.h"

namespace aquatrack::application {
namespace {
const std::vector<domain::Observation> EmptyObservations;
}
AnnotationController::AnnotationController(
    domain::IObservationRepository &repository, QObject *parent)
    : QObject(parent), m_repository(repository) {}
void AnnotationController::setReviewer(const std::string &name) {
  m_reviewer = name;
  if (m_session)
    m_session->setReviewer(name);
}
void AnnotationController::open(const domain::VideoId &videoId) {
  begin(videoId, m_repository.observationsForVideo(videoId));
}
void AnnotationController::begin(
    const domain::VideoId &videoId,
    std::vector<domain::Observation> observations) {
  m_videoId = videoId;
  m_session =
      std::make_unique<domain::AnnotationSession>(std::move(observations));
  m_session->setReviewer(m_reviewer);
  m_dirty = false;
  emit annotationsChanged();
  emit dirtyChanged(false);
}
const std::vector<domain::Observation> &
AnnotationController::observations() const {
  return m_session ? m_session->observations() : EmptyObservations;
}
bool AnnotationController::relabel(const domain::ObservationId &id,
                                   std::string className, float confidence) {
  if (!m_session || !m_session->relabel(id, std::move(className), confidence))
    return false;
  changed();
  return true;
}
bool AnnotationController::add(domain::Observation observation) {
  observation.videoId = m_videoId;
  if (!m_session || !m_session->add(std::move(observation)))
    return false;
  changed();
  return true;
}
bool AnnotationController::updateBox(const domain::ObservationId &id, aquatrack::BoundingBox box) {
  if (!m_session || !m_session->updateBox(id, box))
    return false;
  changed();
  return true;
}
bool AnnotationController::verifyFrame(std::int64_t frame) { return verifyFrames(frame, frame); }

bool AnnotationController::verifyFrames(std::int64_t first, std::int64_t last) {
  if (!m_session || !m_session->verifyFrames(m_videoId, first, last))
    return false;
  changed();
  return true;
}
bool AnnotationController::eraseTracks(const std::vector<domain::LocalTrackId> &tracks) {
  if (!m_session || !m_session->eraseTracks(m_videoId, tracks))
    return false;
  changed();
  return true;
}
bool AnnotationController::eraseBoxes(const std::set<domain::ObservationId> &ids) {
  if (!m_session || !m_session->eraseBoxes(ids))
    return false;
  changed();
  return true;
}
bool AnnotationController::joinDuplicate(domain::LocalTrackId keep, domain::LocalTrackId drop,
                                         const std::set<domain::ObservationId> &duplicates) {
  if (!m_session || !m_session->joinDuplicate(m_videoId, keep, drop, duplicates))
    return false;
  changed();
  return true;
}
bool AnnotationController::splitTrack(domain::LocalTrackId track, domain::LocalTrackId replacement,
                                      std::int64_t fromFrame) {
  if (!m_session || !m_session->splitTrack(m_videoId, track, replacement, fromFrame))
    return false;
  changed();
  return true;
}
bool AnnotationController::erase(const domain::ObservationId &id) {
  if (!m_session || !m_session->erase(id))
    return false;
  changed();
  return true;
}
bool AnnotationController::mergeTracks(domain::LocalTrackId source,
                                       domain::LocalTrackId target,
                                       std::int64_t fromFrame) {
  if (!m_session ||
      !m_session->mergeTracks(m_videoId, source, target, fromFrame))
    return false;
  changed();
  return true;
}
bool AnnotationController::verifyTrack(domain::LocalTrackId track) {
  if (!m_session || !m_session->verifyTrack(m_videoId, track))
    return false;
  changed();
  return true;
}
bool AnnotationController::verifyTracks(const std::vector<domain::LocalTrackId> &tracks) {
  if (!m_session || !m_session->verifyTracks(m_videoId, tracks))
    return false;
  changed();
  return true;
}
bool AnnotationController::eraseTrack(domain::LocalTrackId track) {
  if (!m_session || !m_session->eraseTrack(m_videoId, track))
    return false;
  changed();
  return true;
}
bool AnnotationController::undo() {
  if (!m_session || !m_session->undo())
    return false;
  changed();
  return true;
}
bool AnnotationController::redo() {
  if (!m_session || !m_session->redo())
    return false;
  changed();
  return true;
}
bool AnnotationController::save(QString *error) {
  if (!m_session || m_videoId.empty()) {
    if (error)
      *error = QStringLiteral("No annotation session is open");
    return false;
  }
  std::string message;
  if (!m_repository.replaceObservationsForVideo(
          m_videoId, m_session->observations(), message)) {
    if (error)
      *error = QString::fromStdString(message);
    return false;
  }
  m_dirty = false;
  emit dirtyChanged(false);
  return true;
}
void AnnotationController::changed() {
  if (!m_dirty) {
    m_dirty = true;
    emit dirtyChanged(true);
  }
  emit annotationsChanged();
}
} // namespace aquatrack::application
