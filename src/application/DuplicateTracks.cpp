#include "application/DuplicateTracks.h"

#include "application/DetectionMerge.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <algorithm>
#include <map>
#include <unordered_map>
#include <utility>

namespace aquatrack::application {
namespace {

// Overlapping on fewer of their shared frames than this, two tracks are fish
// that passed each other.
constexpr double kMostOfTheTime = 0.75;

QString boxKey(const aquatrack::BoundingBox& box)
{
    return QStringLiteral("%1,%2,%3,%4").arg(qRound(box.x1)).arg(qRound(box.y1)).arg(qRound(box.x2)).arg(qRound(box.y2));
}

QString answerKey(const domain::VideoId& video, std::int64_t frame, const aquatrack::BoundingBox& a,
                  const aquatrack::BoundingBox& b)
{
    QString first = boxKey(a);
    QString second = boxKey(b);
    if (second < first)
        std::swap(first, second);
    return QStringLiteral("%1|%2|%3|%4").arg(QString::fromStdString(video)).arg(frame).arg(first, second);
}

struct Overlap {
    std::size_t first = 0;  // the box of the lower track number
    std::size_t second = 0;
    float value = 0.0F;
};

// How many frames two ascending lists have in common.
int sharedFrames(const std::vector<std::int64_t>& a, const std::vector<std::int64_t>& b)
{
    int count = 0;
    for (auto left = a.begin(), right = b.begin(); left != a.end() && right != b.end();) {
        if (*left < *right)
            ++left;
        else if (*right < *left)
            ++right;
        else {
            ++count;
            ++left;
            ++right;
        }
    }
    return count;
}

}  // namespace

void DuplicateAnswers::open(const QString& path)
{
    m_path = path;
    m_keys.clear();
    QFile file(path);
    if (path.isEmpty() || !file.open(QIODevice::ReadOnly))
        return;
    const auto keys = QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("two_fish")).toArray();
    for (const auto& key : keys)
        m_keys.insert(key.toString());
}

bool DuplicateAnswers::setTwoFish(const domain::VideoId& video, const DuplicatePair& pair, bool twoFish,
                                  QString* error)
{
    const QString key = answerKey(video, pair.bestFrame, pair.keepBox, pair.dropBox);
    auto keys = m_keys;
    if (twoFish)
        keys.insert(key);
    else
        keys.remove(key);
    if (!m_path.isEmpty()) {
        QStringList sorted(keys.cbegin(), keys.cend());
        sorted.sort();
        QSaveFile file(m_path);
        const QJsonObject root{{QStringLiteral("two_fish"), QJsonArray::fromStringList(sorted)}};
        if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(root).toJson()) < 0 || !file.commit()) {
            if (error)
                *error = file.errorString();
            return false;
        }
    }
    m_keys = std::move(keys);
    return true;
}

bool DuplicateAnswers::isTwoFish(const domain::VideoId& video, std::int64_t frame, const aquatrack::BoundingBox& a,
                                 const aquatrack::BoundingBox& b) const
{
    return !m_keys.isEmpty() && m_keys.contains(answerKey(video, frame, a, b));
}

std::vector<DuplicatePair> findDuplicateTracks(const std::vector<domain::Observation>& observations,
                                               const DuplicateAnswers& answers)
{
    std::unordered_map<std::int64_t, std::vector<std::size_t>> byFrame;
    std::unordered_map<domain::LocalTrackId, std::vector<std::int64_t>> tracks;
    for (std::size_t index = 0; index < observations.size(); ++index) {
        byFrame[observations[index].frameIndex].push_back(index);
        tracks[observations[index].localTrackId].push_back(observations[index].frameIndex);
    }
    for (auto& [track, frames] : tracks) {
        std::sort(frames.begin(), frames.end());
        frames.erase(std::unique(frames.begin(), frames.end()), frames.end());
    }

    std::map<std::pair<domain::LocalTrackId, domain::LocalTrackId>, std::vector<Overlap>> overlaps;
    for (const auto& [frame, boxes] : byFrame)
        for (std::size_t i = 0; i < boxes.size(); ++i)
            for (std::size_t j = i + 1; j < boxes.size(); ++j) {
                const auto& a = observations[boxes[i]];
                const auto& b = observations[boxes[j]];
                if (a.localTrackId == b.localTrackId || a.box.x2 <= b.box.x1 || b.box.x2 <= a.box.x1 ||
                    a.box.y2 <= b.box.y1 || b.box.y2 <= a.box.y1)
                    continue;
                const float value = sameFishOverlap(a.box, b.box);
                if (value <= 0.0F)
                    continue;
                if (a.localTrackId < b.localTrackId)
                    overlaps[{a.localTrackId, b.localTrackId}].push_back({boxes[i], boxes[j], value});
                else
                    overlaps[{b.localTrackId, a.localTrackId}].push_back({boxes[j], boxes[i], value});
            }

    std::vector<DuplicatePair> pairs;
    for (const auto& [ids, hits] : overlaps) {
        const int shared = sharedFrames(tracks[ids.first], tracks[ids.second]);
        if (double(hits.size()) < kMostOfTheTime * shared)
            continue;

        double overlap = 0.0;
        double score[2] = {0.0, 0.0};  // how far to trust each track, over these frames
        bool answered = false;
        for (const auto& hit : hits) {
            const auto& a = observations[hit.first];
            const auto& b = observations[hit.second];
            overlap += hit.value;
            // Anything a person confirmed outranks any detector score.
            score[0] += a.confidence + (a.humanVerified ? 1.0 : 0.0);
            score[1] += b.confidence + (b.humanVerified ? 1.0 : 0.0);
            answered = answered || answers.isTwoFish(a.videoId, a.frameIndex, a.box, b.box);
        }
        if (answered)
            continue;
        overlap /= double(hits.size());

        const Overlap* best = nullptr;
        float bestArea = -1.0F;
        for (const auto& hit : hits) {
            if (hit.value < 0.9 * overlap)
                continue;  // not typical of the pair
            const float area = std::min(observations[hit.first].box.area(), observations[hit.second].box.area());
            if (area > bestArea || (area == bestArea && observations[hit.first].frameIndex <
                                                            observations[best->first].frameIndex)) {
                bestArea = area;
                best = &hit;
            }
        }

        const bool keepFirst = score[0] != score[1] ? score[0] > score[1]
                                                    : tracks[ids.first].size() >= tracks[ids.second].size();
        DuplicatePair pair;
        pair.keep = keepFirst ? ids.first : ids.second;
        pair.drop = keepFirst ? ids.second : ids.first;
        pair.overlapFrames = int(hits.size());
        pair.sharedFrames = shared;
        pair.meanOverlap = overlap;
        for (const auto& hit : hits) {
            pair.keepBoxes.insert(observations[keepFirst ? hit.first : hit.second].id);
            pair.dropBoxes.insert(observations[keepFirst ? hit.second : hit.first].id);
        }
        pair.bestFrame = observations[best->first].frameIndex;
        pair.keepBox = observations[keepFirst ? best->first : best->second].box;
        pair.dropBox = observations[keepFirst ? best->second : best->first].box;
        pairs.push_back(std::move(pair));
    }

    // The closest first; one or two frames are weaker evidence than many.
    const auto certainty = [](const DuplicatePair& pair) {
        return pair.meanOverlap * pair.overlapFrames / (pair.overlapFrames + 0.5);
    };
    std::stable_sort(pairs.begin(), pairs.end(), [&](const auto& left, const auto& right) {
        return left.close() != right.close() ? left.close() : certainty(left) > certainty(right);
    });
    return pairs;
}

}  // namespace aquatrack::application
