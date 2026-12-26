#include "application/WatchedFrames.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <algorithm>

namespace aquatrack::application {
namespace {

// More than any video has; guards against a damaged file.
constexpr int kMostFrames = 100'000'000;

}  // namespace

void WatchedFrames::open(const QString& path)
{
    m_path = path;
    m_frames.clear();
    m_dirty = false;
    QFile file(path);
    if (path.isEmpty() || !file.open(QIODevice::ReadOnly))
        return;
    const auto videos = QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("watched")).toObject();
    for (auto video = videos.begin(); video != videos.end(); ++video) {
        QBitArray frames;
        for (const auto& entry : video.value().toArray()) {
            const int first = entry.toArray().at(0).toInt();
            const int last = entry.toArray().at(1).toInt();
            if (first < 1 || last < first || last > kMostFrames)
                continue;
            if (frames.size() < last)
                frames.resize(last);
            frames.fill(true, first - 1, last);
        }
        if (!frames.isEmpty())
            m_frames.insert(video.key(), frames);
    }
}

bool WatchedFrames::save(QString* error)
{
    if (!m_dirty || m_path.isEmpty())
        return false;
    QJsonObject videos;
    for (auto video = m_frames.cbegin(); video != m_frames.cend(); ++video) {
        QJsonArray stretches;
        const auto& frames = video.value();
        for (qsizetype at = 0; at < frames.size(); ++at) {
            if (!frames.testBit(at))
                continue;
            const auto first = at;
            while (at + 1 < frames.size() && frames.testBit(at + 1))
                ++at;
            stretches.push_back(QJsonArray{int(first + 1), int(at + 1)});
        }
        if (!stretches.isEmpty())
            videos.insert(video.key(), stretches);
    }
    QSaveFile file(m_path);
    const QJsonObject root{{QStringLiteral("watched"), videos}};
    if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(root).toJson(QJsonDocument::Compact)) < 0 ||
        !file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    m_dirty = false;
    return true;
}

bool WatchedFrames::mark(const QString& video, int frame)
{
    if (frame < 1 || frame > kMostFrames)
        return false;
    auto& frames = m_frames[video];
    if (frames.size() < frame)
        frames.resize(frame);
    if (frames.testBit(frame - 1))
        return false;
    frames.setBit(frame - 1);
    m_dirty = true;
    return true;
}

bool WatchedFrames::contains(const QString& video, int frame) const
{
    const auto found = m_frames.constFind(video);
    return found != m_frames.cend() && frame >= 1 && frame <= found->size() && found->testBit(frame - 1);
}

void WatchedFrames::clear(const QString& video, int first, int last)
{
    const auto found = m_frames.find(video);
    if (found == m_frames.end())
        return;
    const int from = std::max(1, first);
    const int to = std::min(last, int(found->size()));
    if (from > to)
        return;
    found->fill(false, from - 1, to);
    m_dirty = true;
}

void WatchedFrames::move(const QString& from, const QString& to, const std::function<int(int)>& place)
{
    const auto before = m_frames.take(from);
    if (before.isEmpty())
        return;
    m_dirty = true;
    m_frames.remove(to);
    for (int frame = 1; frame <= before.size(); ++frame)
        if (before.testBit(frame - 1))
            mark(to, place(frame));
}

}  // namespace aquatrack::application
