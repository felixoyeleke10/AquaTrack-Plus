#include "application/controllers/ReviewController.h"

#include <QImageReader>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <utility>

namespace aquatrack::application {

ReviewController::ReviewController(QObject *parent)
    : QObject(parent), m_decoder(new media::FrameDecoder(this)),
      m_pacer(new QTimer(this)) {
  m_pacer->setSingleShot(true);
  m_pacer->setTimerType(Qt::PreciseTimer);
  connect(m_pacer, &QTimer::timeout, this, [this] {
    if (m_playing)
      requestFrame(m_frame + 1);
  });
  m_rest = new QTimer(this);
  m_rest->setSingleShot(true);
  m_rest->setInterval(200);
  connect(m_rest, &QTimer::timeout, this, &ReviewController::sharpen);
  connect(m_decoder, &media::FrameDecoder::frameDecoded, this,
          &ReviewController::onDecoded);
  connect(m_decoder, &media::FrameDecoder::frameFailed, this,
          &ReviewController::onFailed);
}

ReviewController::~ReviewController() = default;

void ReviewController::setPlaybackScale(double scale) {
  if (scale == m_scale)
    return;
  m_scale = scale;
  m_decoder->setScale(scale);
  if (!isLoaded())
    return;
  // Whatever was on its way has the old size and will be ignored.
  const int wanted = m_inFlight != 0 ? m_inFlight : m_frame;
  m_inFlight = 0;
  if (wanted > 0)
    requestFrame(wanted);
}

void ReviewController::sharpen() {
  if (m_sharpening || m_playing || m_inFlight != 0 || m_scale >= 1.0 || m_frame < 1)
    return;
  m_sharpening = true;
  const int frame = m_frame;
  const quint64 generation = m_decoder->generation();
  media::Clip clip;
  QString imagePath;
  if (m_source.isVideo())
    clip = m_source.clips().at(m_source.clipIndexForFrame(frame));
  else
    imagePath = m_source.imagePath(frame);
  QPointer<ReviewController> guard(this);
  QThreadPool::globalInstance()->start([guard, frame, generation, clip, imagePath] {
    QImage image;
    if (imagePath.isEmpty()) {
      image = media::grabClipFrame(clip, frame - clip.firstFrame + 1,
                                   media::decodedSize(clip.size, 1920, 1.0).width());
    } else {
      QImageReader reader(imagePath);
      reader.setAutoTransform(true);
      image = reader.read();
    }
    if (!guard)
      return;
    QMetaObject::invokeMethod(
        guard.data(),
        [guard, frame, generation, image] {
          if (!guard)
            return;
          guard->m_sharpening = false;
          const bool same = generation == guard->m_decoder->generation() &&
                            frame == guard->m_frame && guard->m_inFlight == 0;
          if (guard->m_playing)
            return;
          if (!same)
            guard->m_rest->start(); // moved on meanwhile: the new one's turn
          else if (!image.isNull())
            emit guard->frameReady(image, guard->m_source.groundTruth(frame),
                                   frame, guard->m_source.frameCount());
        },
        Qt::QueuedConnection);
  });
}

bool ReviewController::loadSequence(const QString &path) {
  media::MediaSource opened;
  QString error;
  if (!opened.open(path, &error)) {
    emit errorOccurred(error);
    return false;
  }
  stopPlayback();
  m_source = std::move(opened);
  m_decoder->setSource(m_source);
  m_frame = 0;
  m_inFlight = 0;
  emit sequenceLoaded(m_source.name(), m_source.frameCount(),
                      std::max(1, int(std::lround(m_source.frameRate()))),
                      m_source.frameSize().width(),
                      m_source.frameSize().height());
  setFrame(1);
  return true;
}

bool ReviewController::setFrame(int frame) {
  if (!isLoaded() || frame < 1 || frame > m_source.frameCount())
    return false;
  requestFrame(frame);
  return true;
}

void ReviewController::requestFrame(int frame) {
  m_inFlight = frame;
  m_decoder->request(frame);
}

void ReviewController::onDecoded(quint64 generation, int frame,
                                 const QImage &image) {
  if (generation != m_decoder->generation())
    return;
  if (frame == m_inFlight)
    m_inFlight = 0;
  m_frame = frame;
  m_lastShown.restart();
  emit frameReady(image, m_source.groundTruth(frame), frame,
                  m_source.frameCount());
  if (m_playing && m_inFlight == 0)
    scheduleNext();
  else if (!m_playing && m_scale < 1.0)
    m_rest->start();
}

void ReviewController::onFailed(quint64 generation, int frame,
                                const QString &error) {
  if (generation != m_decoder->generation())
    return;
  if (frame == m_inFlight)
    m_inFlight = 0;
  // Stop before reporting: the error is shown in a modal dialog, and
  // playback must not keep asking for the same unreadable frame meanwhile.
  stopPlayback();
  emit errorOccurred(error);
}

void ReviewController::scheduleNext() {
  if (m_frame >= m_source.frameCount()) {
    stopPlayback();
    return;
  }
  // Pace by the clip's own rate, counting the time the frame took to arrive
  // and be shown, so slow decoding lowers the frame rate instead of piling
  // up requests.
  const int interval = m_source.frameIntervalMs(m_frame + 1);
  const qint64 spent = m_lastShown.isValid() ? m_lastShown.elapsed() : 0;
  m_pacer->start(int(std::max<qint64>(0, interval - spent)));
}

void ReviewController::togglePlayback() {
  if (!isLoaded())
    return;
  if (m_playing) {
    stopPlayback();
    return;
  }
  m_playing = true;
  emit playbackChanged(true);
  if (m_inFlight != 0)
    return; // the frame on its way starts the clock
  if (m_frame >= m_source.frameCount())
    requestFrame(1);
  else
    requestFrame(m_frame + 1);
}

void ReviewController::stopPlayback() {
  m_pacer->stop();
  if (!m_playing)
    return;
  m_playing = false;
  if (m_scale < 1.0)
    m_rest->start();
  emit playbackChanged(false);
}

void ReviewController::close() {
  stopPlayback();
  m_source = media::MediaSource();
  m_decoder->clear();
  m_frame = 0;
  m_inFlight = 0;
}

void ReviewController::setDecoderCacheSize(int frames) {
  m_decoder->setCacheSize(frames);
}

std::vector<domain::Observation> ReviewController::observations() const {
  std::vector<domain::Observation> result;
  if (m_source.kind() != media::MediaKind::ImageSequence)
    return result;
  const auto &sequence = m_source.imageSequence();
  const auto videoId = sequence.name().toStdString();
  for (int frame = 1; frame <= sequence.frameCount(); ++frame) {
    for (const auto &truth : sequence.annotations(frame)) {
      domain::Observation observation;
      observation.id = videoId + ":" + std::to_string(frame) + ":" +
                       std::to_string(truth.trackId);
      observation.videoId = videoId;
      observation.frameIndex = frame;
      observation.timestampMs = m_source.timestampMs(frame);
      observation.localTrackId = truth.trackId;
      observation.box = {static_cast<float>(truth.box.left()),
                         static_cast<float>(truth.box.top()),
                         static_cast<float>(truth.box.right()),
                         static_cast<float>(truth.box.bottom())};
      observation.className =
          BrackishMotSequence::className(truth.classId).toStdString();
      observation.confidence = truth.confidence;
      observation.humanVerified = true;
      if (!domain::isValid(observation))
        continue;
      result.push_back(std::move(observation));
    }
  }
  return result;
}

} // namespace aquatrack::application
