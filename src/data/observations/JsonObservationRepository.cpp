#include "data/observations/JsonObservationRepository.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <future>
#include <string_view>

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
// Reads the "observations" array the way appendObservation writes it. Going
// through QJsonDocument took seconds for a large project, with the window
// frozen. Anything out of the ordinary (an unknown key, a null, a \u escape)
// makes it give up, and the caller falls back on QJsonDocument, so what is
// accepted and what is an error stay exactly the same.
class ObservationScanner {
public:
  ObservationScanner(const char *begin, const char *end) : m_at(begin), m_end(end) {}

  // Moves to the value of the top-level key "observations".
  bool findArray() {
    if (!take('{'))
      return false;
    std::string key;
    while (string(key) && take(':')) {
      if (key == "observations")
        return peek('[');
      if (!skipValue() || !take(','))
        return false;
    }
    return false;
  }
  [[nodiscard]] const char *position() const { return m_at; }

  // The array's opening bracket; `empty` if nothing is in it.
  bool openArray(bool &empty) {
    if (!take('['))
      return false;
    empty = take(']');
    return true;
  }
  // Valid observations up to the end of the array or, in a part cut out of
  // the middle of it, up to the comma the part ends with.
  bool readItems(std::vector<domain::Observation> &out, bool toArrayEnd) {
    do {
      auto &value = out.emplace_back();
      if (!observation(value) || !domain::isValid(value))
        return false;
      if (!toArrayEnd && peek(',') && m_at + 1 == m_end)
        return true;
    } while (take(','));
    return toArrayEnd && take(']');
  }

private:
  void space() {
    while (m_at != m_end && (*m_at == ' ' || *m_at == '\n' || *m_at == '\r' || *m_at == '\t'))
      ++m_at;
  }
  bool peek(char wanted) {
    space();
    return m_at != m_end && *m_at == wanted;
  }
  bool take(char wanted) {
    if (!peek(wanted))
      return false;
    ++m_at;
    return true;
  }
  bool string(std::string &out) {
    if (!take('"'))
      return false;
    out.clear();
    for (const char *start = m_at; m_at != m_end; ++m_at) {
      if (static_cast<unsigned char>(*m_at) < 0x20)
        return false;
      if (*m_at == '"') {
        out.append(start, m_at++);
        return true;
      }
      if (*m_at == '\\') {
        out.append(start, m_at++);
        if (m_at == m_end || (*m_at != '"' && *m_at != '\\' && *m_at != '/'))
          return false;
        start = m_at;  // the escaped character itself
      }
    }
    return false;
  }
  template <typename Number> bool number(Number &out) {
    space();
    const char *digit = m_at != m_end && *m_at == '-' ? m_at + 1 : m_at;
    if (digit == m_end || *digit < '0' || *digit > '9')
      return false;
    const auto [end, problem] = std::from_chars(m_at, m_end, out);
    if (problem != std::errc{} || end == m_end || *end == '.' || *end == 'e' || *end == 'E')
      return false;
    m_at = end;
    return true;
  }
  bool number(float &out) {
    double value = 0;
    if (!number(value))
      return false;
    out = static_cast<float>(value);
    return true;
  }
  bool boolean(bool &out) {
    space();
    for (const std::string_view word : {std::string_view("true"), std::string_view("false")})
      if (std::string_view(m_at, std::size_t(m_end - m_at)).starts_with(word)) {
        m_at += word.size();
        out = word == "true";
        return true;
      }
    return false;
  }
  // Over any value, to get past the keys that come before.
  bool skipValue() {
    space();
    std::string ignored;
    int depth = 0;
    while (m_at != m_end) {
      const char at = *m_at;
      if (at == '"') {
        if (!string(ignored))
          return false;
      } else if (at == '{' || at == '[') {
        ++depth;
        ++m_at;
      } else if (at == '}' || at == ']') {
        if (depth == 0)
          return true;
        --depth;
        ++m_at;
      } else if (at == ',' && depth == 0) {
        return true;
      } else {
        ++m_at;
      }
    }
    return false;
  }
  bool observation(domain::Observation &value) {
    value.timestampMs = -1;
    value.frameIndex = -1;
    value.confidence = -1;
    if (!take('{'))
      return false;
    do {
      if (!string(m_key) || !take(':') || !field(value))
        return false;
    } while (take(','));
    return take('}');
  }
  bool field(domain::Observation &value) {
    if (m_key == "className")
      return string(value.className);
    if (m_key == "confidence")
      return number(value.confidence);
    if (m_key == "frameIndex")
      return number(value.frameIndex);
    if (m_key == "globalTrackId") {
      domain::GlobalTrackId id = 0;
      if (!number(id))
        return false;
      value.globalTrackId = id;
      return true;
    }
    if (m_key == "humanVerified")
      return boolean(value.humanVerified);
    if (m_key == "id")
      return string(value.id);
    if (m_key == "localTrackId")
      return number(value.localTrackId);
    if (m_key == "timestampMs")
      return number(value.timestampMs);
    if (m_key == "verifiedAtMs")
      return number(value.verifiedAtMs);
    if (m_key == "verifiedBy")
      return string(value.verifiedBy);
    if (m_key == "videoId")
      return string(value.videoId);
    if (m_key == "x1")
      return number(value.box.x1);
    if (m_key == "x2")
      return number(value.box.x2);
    if (m_key == "y1")
      return number(value.box.y1);
    if (m_key == "y2")
      return number(value.box.y2);
    return false;
  }

  const char *m_at;
  const char *m_end;
  std::string m_key;
};

// All observations of a store, in file order. On success `start` and `after`
// are where their array begins and ends.
bool scanObservations(const QByteArray &bytes, std::vector<std::vector<domain::Observation>> &parts,
                      qsizetype &start, qsizetype &after) {
  if (!QUtf8StringView(bytes).isValidUtf8())
    return false;
  const char *const begin = bytes.constData();
  const char *const end = begin + bytes.size();
  ObservationScanner scanner(begin, end);
  if (!scanner.findArray())
    return false;
  start = scanner.position() - begin;
  bool empty = false;
  if (!scanner.openArray(empty))
    return false;
  const char *const items = scanner.position();
  after = items - begin;
  if (empty)
    return true;

  // Large stores are read in parts at the same time. A part starts at an
  // object's brace: this text cannot occur inside a string, where the quote
  // would be escaped.
  static constexpr std::string_view Seam = "},{\"className\"";
  static constexpr std::ptrdiff_t Worthwhile = 4 * 1024 * 1024;
  const std::ptrdiff_t wanted = std::clamp<std::ptrdiff_t>((end - items) / Worthwhile, 1, 4);
  std::vector<const char *> cuts{items};
  for (std::ptrdiff_t part = 1; part < wanted; ++part) {
    const char *const from = std::max(cuts.back(), items + (end - items) / wanted * part);
    const char *const seam = std::search(from, end, Seam.begin(), Seam.end());
    if (seam == end)
      break;
    cuts.push_back(seam + 2);
  }
  parts.resize(cuts.size());
  std::vector<std::future<bool>> readers;
  for (std::size_t part = 0; part + 1 < cuts.size(); ++part)
    readers.push_back(std::async(std::launch::async, [&parts, part, from = cuts[part], to = cuts[part + 1]] {
      return ObservationScanner(from, to).readItems(parts[part], false);
    }));
  ObservationScanner last(cuts.back(), end);
  bool good = last.readItems(parts.back(), true);
  after = last.position() - begin;
  for (auto &reader : readers)
    good = reader.get() && good;
  return good;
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
  QByteArray bytes = file.readAll();
  // The boxes the quick way; the little that is left is then a small document.
  {
    std::vector<std::vector<domain::Observation>> parts;
    qsizetype start = 0;
    qsizetype after = 0;
    if (scanObservations(bytes, parts, start, after)) {
      for (auto &part : parts)
        for (auto &value : part) {
          // Written in order of id, so the end is nearly always the place.
          auto id = value.id;
          m_observations.insert_or_assign(m_observations.end(), std::move(id), std::move(value));
        }
      bytes = bytes.first(start) + "[]" + bytes.sliced(after);
    }
  }
  QJsonParseError parseError;
  const auto document = QJsonDocument::fromJson(bytes, &parseError);
  if (parseError.error != QJsonParseError::NoError || !document.isObject() ||
      document.object().value("version").toInt() != 1) {
    m_observations.clear();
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
