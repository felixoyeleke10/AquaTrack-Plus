#include "data/observations/JsonObservationRepository.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <charconv>
#include <cmath>

namespace aquatrack::data {
namespace {
QJsonObject surveyJson(const domain::Survey &value) {
  QJsonArray videos;
  for (const auto &id : value.videos)
    videos.append(QString::fromStdString(id));
  QJsonObject object{{"id", QString::fromStdString(value.id)},
                     {"name", QString::fromStdString(value.name)},
                     {"createdAtMs", value.createdAtMs},
                     {"videos", videos}};
  if (value.location)
    object.insert("location", QString::fromStdString(*value.location));
  return object;
}
// Observations are written directly: a project holds hundreds of thousands,
// and building a QJsonObject for each made every save take seconds. Keys are
// in the alphabetical order QJsonDocument uses, so files stay comparable.
void appendString(QByteArray &out, const std::string &value) {
  static constexpr char Hex[] = "0123456789abcdef";
  out += '"';
  for (const char character : value) {
    const auto code = static_cast<unsigned char>(character);
    if (character == '"' || character == '\\') {
      out += '\\';
      out += character;
    } else if (code < 0x20) {
      out += "\\u00";
      out += Hex[code >> 4];
      out += Hex[code & 15];
    } else {
      out += character;
    }
  }
  out += '"';
}
void appendNumber(QByteArray &out, std::int64_t value) {
  char buffer[24];
  const auto end = std::to_chars(buffer, buffer + sizeof buffer, value).ptr;
  out.append(buffer, end - buffer);
}
void appendNumber(QByteArray &out, float value) {
  char buffer[512];
  if (!std::isfinite(value)) {
    out += "null";
    return;
  }
  const auto end = std::to_chars(buffer, buffer + sizeof buffer, double(value),
                                 std::chars_format::fixed).ptr;
  out.append(buffer, end - buffer);
}
void appendObservation(QByteArray &out, const domain::Observation &value) {
  out += "{\"className\":";
  appendString(out, value.className);
  out += ",\"confidence\":";
  appendNumber(out, value.confidence);
  out += ",\"frameIndex\":";
  appendNumber(out, value.frameIndex);
  if (value.globalTrackId) {
    out += ",\"globalTrackId\":";
    appendNumber(out, std::int64_t(*value.globalTrackId));
  }
  out += value.humanVerified ? ",\"humanVerified\":true,\"id\":" : ",\"humanVerified\":false,\"id\":";
  appendString(out, value.id);
  out += ",\"localTrackId\":";
  appendNumber(out, std::int64_t(value.localTrackId));
  out += ",\"timestampMs\":";
  appendNumber(out, std::int64_t(value.timestampMs));
  if (value.verifiedAtMs > 0) {
    out += ",\"verifiedAtMs\":";
    appendNumber(out, std::int64_t(value.verifiedAtMs));
  }
  if (!value.verifiedBy.empty()) {
    out += ",\"verifiedBy\":";
    appendString(out, value.verifiedBy);
  }
  out += ",\"videoId\":";
  appendString(out, value.videoId);
  out += ",\"x1\":";
  appendNumber(out, value.box.x1);
  out += ",\"x2\":";
  appendNumber(out, value.box.x2);
  out += ",\"y1\":";
  appendNumber(out, value.box.y1);
  out += ",\"y2\":";
  appendNumber(out, value.box.y2);
  out += '}';
}
} // namespace

JsonObservationRepository::JsonObservationRepository(QString path)
    : m_path(std::move(path)) {}
bool JsonObservationRepository::open(std::string &error) {
  m_surveys.clear();
  m_observations.clear();
  m_videos.clear();
  m_detectors.clear();
  m_completeFrames.clear();
  QFile file(m_path);
  if (!file.exists())
    return true;
  if (!file.open(QIODevice::ReadOnly)) {
    error = file.errorString().toStdString();
    return false;
  }
  QJsonParseError parseError;
  const auto document = QJsonDocument::fromJson(file.readAll(), &parseError);
  if (parseError.error != QJsonParseError::NoError || !document.isObject() ||
      document.object().value("version").toInt() != 1) {
    error = "invalid or unsupported observation repository";
    return false;
  }
  for (const auto &item : document.object().value("surveys").toArray()) {
    const auto object = item.toObject();
    domain::Survey value{object.value("id").toString().toStdString(),
                         object.value("name").toString().toStdString(),
                         object.value("createdAtMs").toInteger()};
    if (object.contains("location"))
      value.location = object.value("location").toString().toStdString();
    for (const auto &video : object.value("videos").toArray())
      value.videos.push_back(video.toString().toStdString());
    if (!domain::isValid(value)) {
      error = "invalid survey record";
      return false;
    }
    m_surveys[value.id] = std::move(value);
  }
  for (const auto &item : document.object().value("observations").toArray()) {
    const auto object = item.toObject();
    domain::Observation value;
    value.id = object.value("id").toString().toStdString();
    value.videoId = object.value("videoId").toString().toStdString();
    value.timestampMs = object.value("timestampMs").toInteger(-1);
    value.frameIndex = object.value("frameIndex").toInteger(-1);
    value.localTrackId = object.value("localTrackId").toInteger();
    if (object.contains("globalTrackId"))
      value.globalTrackId = object.value("globalTrackId").toInteger();
    value.box = {static_cast<float>(object.value("x1").toDouble()),
                 static_cast<float>(object.value("y1").toDouble()),
                 static_cast<float>(object.value("x2").toDouble()),
                 static_cast<float>(object.value("y2").toDouble())};
    value.className = object.value("className").toString().toStdString();
    value.confidence =
        static_cast<float>(object.value("confidence").toDouble(-1));
    value.humanVerified = object.value("humanVerified").toBool();
    value.verifiedBy = object.value("verifiedBy").toString().toStdString();
    value.verifiedAtMs = object.value("verifiedAtMs").toInteger(0);
    if (!domain::isValid(value)) {
      error = "invalid observation record";
      return false;
    }
    m_observations[value.id] = std::move(value);
  }
  for (const auto &item : document.object().value("videos").toArray())
    m_videos.insert(item.toString().toStdString());
  for (const auto &[id, value] : m_observations)
    m_videos.insert(value.videoId);
  // Optional, so stores written before it was recorded still open.
  const auto complete = document.object().value("completeFrames").toObject();
  for (auto it = complete.begin(); it != complete.end(); ++it)
    for (const auto frame : it.value().toArray())
      m_completeFrames[it.key().toStdString()].insert(frame.toInteger());
  const auto detectors = document.object().value("detectors").toObject();
  for (auto it = detectors.begin(); it != detectors.end(); ++it) {
    const auto object = it.value().toObject();
    m_detectors[it.key().toStdString()] = {
        object.value("modelId").toString().toStdString(),
        object.value("modelName").toString().toStdString(),
        object.value("atMs").toInteger(),
        object.value("tracker").toString().toStdString(),
        object.value("confidence").toDouble(0.0),
        object.value("source").toString().toStdString()};
  }
  return true;
}
bool JsonObservationRepository::saveSurvey(const domain::Survey &value,
                                           std::string &error) {
  if (!domain::isValid(value)) {
    error = "invalid survey";
    return false;
  }
  const auto previous = m_surveys;
  m_surveys[value.id] = value;
  if (!persist(error)) {
    m_surveys = previous;
    return false;
  }
  return true;
}
bool JsonObservationRepository::saveObservations(
    std::span<const domain::Observation> values, std::string &error) {
  for (const auto &value : values)
    if (!domain::isValid(value)) {
      error = "invalid observation";
      return false;
    }
  const auto previous = m_observations;
  const auto previousVideos = m_videos;
  for (const auto &value : values)
    m_observations[value.id] = value;
  for (const auto &value : values)
    m_videos.insert(value.videoId);
  if (!persist(error)) {
    m_observations = previous;
    m_videos = previousVideos;
    return false;
  }
  return true;
}

bool JsonObservationRepository::replaceObservationsForVideo(
    const domain::VideoId &id, std::span<const domain::Observation> values,
    std::string &error) {
  if (id.empty()) {
    error = "video id is required";
    return false;
  }
  for (const auto &value : values) {
    if (value.videoId != id || !domain::isValid(value)) {
      error = "replacement contains an invalid or mismatched observation";
      return false;
    }
  }
  const auto previous = m_observations;
  const auto previousVideos = m_videos;
  std::erase_if(m_observations,
                [&id](const auto &item) { return item.second.videoId == id; });
  for (const auto &value : values)
    m_observations[value.id] = value;
  m_videos.insert(id);
  if (!persist(error)) {
    m_observations = previous;
    m_videos = previousVideos;
    return false;
  }
  return true;
}
bool JsonObservationRepository::removeVideo(const domain::VideoId &id,
                                            std::string &error) {
  if (!m_videos.contains(id) && !m_completeFrames.contains(id))
    return true;
  const auto previous = m_observations;
  const auto previousVideos = m_videos;
  const auto previousDetectors = m_detectors;
  std::erase_if(m_observations,
                [&id](const auto &item) { return item.second.videoId == id; });
  const auto previousComplete = m_completeFrames;
  m_videos.erase(id);
  m_detectors.erase(id);
  m_completeFrames.erase(id);
  if (!persist(error)) {
    m_observations = previous;
    m_videos = previousVideos;
    m_detectors = previousDetectors;
    m_completeFrames = previousComplete;
    return false;
  }
  return true;
}

std::optional<DetectorRun>
JsonObservationRepository::detectorFor(const domain::VideoId &id) const {
  const auto found = m_detectors.find(id);
  return found == m_detectors.end() ? std::nullopt
                                    : std::optional(found->second);
}

bool JsonObservationRepository::setDetector(
    const domain::VideoId &id, const std::optional<DetectorRun> &run,
    std::string &error) {
  if (id.empty()) {
    error = "video id is required";
    return false;
  }
  const auto previous = m_detectors;
  if (run)
    m_detectors[id] = *run;
  else if (m_detectors.erase(id) == 0)
    return true;
  if (!persist(error)) {
    m_detectors = previous;
    return false;
  }
  return true;
}

bool JsonObservationRepository::setFrameComplete(const domain::VideoId &id,
                                                 std::int64_t frame, bool complete,
                                                 std::string &error) {
  if (id.empty() || frame < 1) {
    error = "a video id and a frame number are required";
    return false;
  }
  auto &frames = m_completeFrames[id];
  if (complete == frames.contains(frame))
    return true;  // already so
  const auto previous = m_completeFrames;
  if (complete)
    frames.insert(frame);
  else
    frames.erase(frame);
  if (!persist(error)) {
    m_completeFrames = previous;
    return false;
  }
  return true;
}

std::set<std::int64_t>
JsonObservationRepository::completeFrames(const domain::VideoId &id) const {
  const auto found = m_completeFrames.find(id);
  return found == m_completeFrames.end() ? std::set<std::int64_t>{} : found->second;
}

bool JsonObservationRepository::setCompleteFrames(
    const domain::VideoId &id, const std::set<std::int64_t> &frames,
    std::string &error, bool writeNow) {
  if (id.empty() || (!frames.empty() && *frames.begin() < 1)) {
    error = "a video id and frame numbers from 1 are required";
    return false;
  }
  if (completeFrames(id) == frames)
    return true;
  const auto previous = m_completeFrames;
  m_completeFrames[id] = frames;
  if (writeNow && !persist(error)) {
    m_completeFrames = previous;
    return false;
  }
  return true;
}

bool JsonObservationRepository::moveVideo(
    const domain::VideoId &from, const domain::VideoId &to,
    std::span<const domain::Observation> observations,
    const std::set<std::int64_t> &completeFrames, std::string &error) {
  if (from.empty() || to.empty()) {
    error = "video id is required";
    return false;
  }
  for (const auto &value : observations)
    if (value.videoId != to || !domain::isValid(value)) {
      error = "replacement contains an invalid or mismatched observation";
      return false;
    }
  const auto previous = m_observations;
  const auto previousVideos = m_videos;
  const auto previousDetectors = m_detectors;
  const auto previousComplete = m_completeFrames;
  const bool recorded = m_videos.contains(from) || !observations.empty();
  std::erase_if(m_observations, [&](const auto &item) {
    return item.second.videoId == from || item.second.videoId == to;
  });
  for (const auto &value : observations)
    m_observations[value.id] = value;
  if (from != to) {
    m_videos.erase(from);
    m_completeFrames.erase(from);
    if (auto run = m_detectors.extract(from)) {
      m_detectors.erase(to);
      run.key() = to;
      m_detectors.insert(std::move(run));
    }
  }
  if (recorded)
    m_videos.insert(to);
  m_completeFrames[to] = completeFrames;
  if (!persist(error)) {
    m_observations = previous;
    m_videos = previousVideos;
    m_detectors = previousDetectors;
    m_completeFrames = previousComplete;
    return false;
  }
  return true;
}

bool JsonObservationRepository::clearCompleteFrames(const domain::VideoId &id,
                                                    std::string &error) {
  const auto found = m_completeFrames.find(id);
  if (found == m_completeFrames.end() || found->second.empty())
    return true;
  const auto previous = m_completeFrames;
  m_completeFrames.erase(id);
  if (!persist(error)) {
    m_completeFrames = previous;
    return false;
  }
  return true;
}

std::optional<domain::Survey>
JsonObservationRepository::survey(const domain::SurveyId &id) const {
  const auto found = m_surveys.find(id);
  return found == m_surveys.end() ? std::nullopt : std::optional(found->second);
}
std::vector<domain::Observation>
JsonObservationRepository::observationsForVideo(
    const domain::VideoId &id) const {
  std::vector<domain::Observation> values;
  for (const auto &[key, value] : m_observations)
    if (value.videoId == id)
      values.push_back(value);
  return values;
}
bool JsonObservationRepository::containsVideo(const domain::VideoId &id) const {
  return m_videos.contains(id);
}
bool JsonObservationRepository::persist(std::string &error) const {
  QJsonArray surveys;
  for (const auto &[id, value] : m_surveys)
    surveys.append(surveyJson(value));
  QJsonArray videos;
  for (const auto &id : m_videos)
    videos.append(QString::fromStdString(id));
  QJsonObject detectors;
  for (const auto &[id, run] : m_detectors) {
    QJsonObject entry{{"modelId", QString::fromStdString(run.modelId)},
                      {"modelName", QString::fromStdString(run.modelName)},
                      {"atMs", run.atMs}};
    if (!run.tracker.empty())
      entry.insert("tracker", QString::fromStdString(run.tracker));
    if (run.confidence > 0.0)
      entry.insert("confidence", run.confidence);
    if (!run.source.empty())
      entry.insert("source", QString::fromStdString(run.source));
    detectors.insert(QString::fromStdString(id), entry);
  }
  // The document is head + observations + tail, in key order.
  QJsonObject head;
  if (!detectors.isEmpty())
    head.insert("detectors", detectors);
  const QJsonObject tail{{"surveys", surveys}, {"version", 1}, {"videos", videos}};
  QJsonObject complete;
  for (const auto &[id, frames] : m_completeFrames) {
    QJsonArray list;
    for (const auto frame : frames)
      list.append(qint64(frame));
    if (!list.isEmpty())
      complete.insert(QString::fromStdString(id), list);
  }
  if (!complete.isEmpty())
    head.insert("completeFrames", complete);
  QByteArray bytes = QJsonDocument(head).toJson(QJsonDocument::Compact);
  bytes.chop(1);  // its closing brace
  bytes.reserve(bytes.size() + qsizetype(m_observations.size()) * 300 + 4096);
  if (!head.isEmpty())
    bytes += ',';
  bytes += "\"observations\":[";
  bool first = true;
  for (const auto &[id, value] : m_observations) {
    if (!first)
      bytes += ',';
    first = false;
    appendObservation(bytes, value);
  }
  bytes += "],";
  bytes += QJsonDocument(tail).toJson(QJsonDocument::Compact).mid(1);
  QSaveFile file(m_path);
  if (!file.open(QIODevice::WriteOnly)) {
    error = file.errorString().toStdString();
    return false;
  }
  if (file.write(bytes) != bytes.size() || !file.commit()) {
    error = file.errorString().toStdString();
    return false;
  }
  return true;
}
} // namespace aquatrack::data
