#include "application/ProjectSummary.h"

#include "application/WatchedFrames.h"
#include "data/BrackishMotSequence.h"
#include "data/media/MediaSource.h"
#include "data/observations/JsonObservationRepository.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QSet>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>

namespace aquatrack::application {
namespace {

// What one observation contributes, whichever source it came from.
struct Box {
    qint64 frame = 0;
    qint64 track = 0;
    QString species;
    bool verified = false;
    double score = 0.0;
    std::string checkedBy;
    qint64 checkedAtMs = 0;
};

// One piece of footage inside a media item: a video file (a clip of a
// sequence, or the item itself) or a whole image sequence, with the frames
// it occupies on the item's timeline.
struct Segment {
    QString key;  // identifies the footage across media items
    int firstFrame = 1;
    int frameCount = 0;
    qint64 durationMs = 0;
};

// What one media item recorded about one piece of footage.
struct Coverage {
    int mediaIndex = 0;
    Segment segment;
    // The item has been through detection or annotation: footage with no
    // boxes was looked at and found empty, not skipped.
    bool analysed = false;
    bool projectDetector = false;  // analysed by the model the project runs
    int observations = 0;
    int verified = 0;
    int annotatedFrames = 0;
    int verifiedFrames = 0;
    int watched = 0;
    QSet<QString> tracks;                        // "<media>#<track>"
    QSet<QString> verifiedTracks;                // with at least one verified box
    QHash<QString, QSet<QString>> tracksBySpecies;
    QHash<QString, QSet<QString>> verifiedBySpecies;
    QHash<QString, int> boxesPerSpecies;
    QHash<QString, int> verifiedPerSpecies;
    QHash<QString, double> scorePerSpecies;
    std::map<std::string, ReviewerCount> reviewers;
};

QString footageKey(const QString& path)
{
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath()).toLower();
}

QVector<Segment> segmentsOf(const media::MediaSource& source)
{
    QVector<Segment> segments;
    for (const auto& clip : source.clips())
        segments.push_back({footageKey(clip.path), clip.firstFrame, clip.frameCount, clip.durationMs});
    if (segments.isEmpty() && source.frameCount() > 0)
        segments.push_back({footageKey(source.path()), 1, source.frameCount(), source.durationMs()});
    return segments;
}

FootageState stateOf(const Coverage& coverage)
{
    if (coverage.observations == 0)
        return coverage.analysed ? FootageState::Detected : FootageState::NotAnalysed;
    if (coverage.verified == 0)
        return FootageState::Detected;
    return coverage.verified < coverage.observations ? FootageState::InReview
                                                     : FootageState::Verified;
}

}  // namespace

ProjectSummary summarizeProject(const QStringList& mediaPaths, const QString& observationStore,
                                const QString& detectorId)
{
    ProjectSummary summary;
    data::JsonObservationRepository repository(observationStore);
    std::string error;
    const bool haveStore = !observationStore.isEmpty() && repository.open(error);
    WatchedFrames watched;
    if (!observationStore.isEmpty())
        watched.open(QFileInfo(observationStore).dir().filePath(QStringLiteral("watched.json")));

    // Every (media item, piece of footage) pair, grouped by footage.
    QHash<QString, QVector<Coverage>> coverageByFootage;
    QStringList footageOrder;

    for (int mediaIndex = 0; mediaIndex < mediaPaths.size(); ++mediaIndex) {
        const QString& path = mediaPaths.at(mediaIndex);
        MediaProgress item;
        item.path = path;
        item.name = media::MediaSource::reviewIdFor(path);
        item.kind = media::classifyMedia(path);

        media::MediaSource source;
        QVector<Segment> segments;
        if (item.kind != media::MediaKind::Missing && source.open(path)) {
            item.available = true;
            item.name = source.name();
            item.frames = source.frameCount();
            item.durationMs = source.durationMs();
            item.clips = std::max(1, int(source.clips().size()));
            segments = segmentsOf(source);
        } else if (item.name.isEmpty()) {
            item.name = QFileInfo(path).completeBaseName();
        }

        QVector<Box> boxes;
        const std::string videoId = item.name.toStdString();
        // Recorded in the store (detected, imported or edited), or an image
        // sequence with its own ground truth.
        bool analysed = false;
        bool projectDetector = false;
        if (haveStore && repository.containsVideo(videoId)) {
            analysed = true;
            if (const auto run = repository.detectorFor(videoId)) {
                item.detector = QString::fromStdString(
                    run->modelName.empty() ? run->modelId : run->modelName);
                item.detectedAtMs = run->atMs;
                projectDetector =
                    !detectorId.isEmpty() && QString::fromStdString(run->modelId) == detectorId;
            }
            for (const auto& observation : repository.observationsForVideo(videoId))
                boxes.push_back({observation.frameIndex, observation.localTrackId,
                                 QString::fromStdString(observation.className),
                                 observation.humanVerified, observation.confidence,
                                 observation.humanVerified ? observation.verifiedBy : std::string(),
                                 observation.verifiedAtMs});
        } else if (item.available && source.kind() == media::MediaKind::ImageSequence) {
            const auto& sequence = source.imageSequence();
            for (int frame = 1; frame <= sequence.frameCount(); ++frame)
                for (const auto& truth : sequence.annotations(frame))
                    boxes.push_back({frame, truth.trackId,
                                     BrackishMotSequence::className(truth.classId), false, truth.confidence,
                                     {}, 0});
            analysed = !boxes.isEmpty();
        }

        // The item's own figures, for its card.
        std::set<qint64> frames;
        std::set<qint64> tracks;
        std::set<qint64> verifiedTracks;
        for (const Box& box : boxes) {
            frames.insert(box.frame);
            tracks.insert(box.track);
            if (box.verified) {
                ++item.verified;
                verifiedTracks.insert(box.track);
            }
        }
        item.verifiedTracks = int(verifiedTracks.size());
        item.observations = int(boxes.size());
        item.annotatedFrames = int(frames.size());
        item.tracks = int(tracks.size());

        // The same figures split by the footage they fall on.
        QVector<Coverage> covered;
        for (const Segment& segment : segments)
            covered.push_back({mediaIndex, segment, analysed, projectDetector});
        for (Coverage& coverage : covered) {
            for (int frame = 0; frame < coverage.segment.frameCount; ++frame)
                coverage.watched += watched.contains(item.name, coverage.segment.firstFrame + frame);
            item.watched += coverage.watched;
        }
        QVector<std::set<qint64>> framesPerSegment(covered.size());
        QVector<std::set<qint64>> verifiedFramesPerSegment(covered.size());
        for (const Box& box : boxes) {
            int index = -1;
            for (int i = 0; i < covered.size(); ++i) {
                const Segment& segment = covered[i].segment;
                if (box.frame >= segment.firstFrame && box.frame < segment.firstFrame + segment.frameCount) {
                    index = i;
                    break;
                }
            }
            if (index < 0)
                continue;
            Coverage& coverage = covered[index];
            ++coverage.observations;
            framesPerSegment[index].insert(box.frame);
            const QString track = item.name + QLatin1Char('#') + QString::number(box.track);
            coverage.tracks.insert(track);
            const QString species = box.species.isEmpty() ? QStringLiteral("Unlabelled") : box.species;
            coverage.tracksBySpecies[species].insert(track);
            ++coverage.boxesPerSpecies[species];
            coverage.scorePerSpecies[species] += box.score;
            if (box.verified) {
                ++coverage.verified;
                verifiedFramesPerSegment[index].insert(box.frame);
                coverage.verifiedTracks.insert(track);
                coverage.verifiedBySpecies[species].insert(track);
                ++coverage.verifiedPerSpecies[species];
                auto& reviewer = coverage.reviewers[box.checkedBy];
                ++reviewer.boxes;
                reviewer.lastAtMs = std::max(reviewer.lastAtMs, box.checkedAtMs);
            }
        }
        if (item.kind == media::MediaKind::VideoSequence && covered.size() == source.clips().size())
            for (int i = 0; i < covered.size(); ++i) {
                const auto& clip = source.clips().at(i);
                item.videos.push_back({clip.path, QFileInfo(clip.path).completeBaseName(), clip.firstFrame,
                                       clip.frameCount, covered[i].segment.durationMs, covered[i].observations,
                                       covered[i].verified, int(covered[i].tracks.size()),
                                       int(covered[i].verifiedTracks.size()), covered[i].watched});
            }
        for (int i = 0; i < covered.size(); ++i) {
            covered[i].annotatedFrames = int(framesPerSegment[i].size());
            covered[i].verifiedFrames = int(verifiedFramesPerSegment[i].size());
            const QString& key = covered[i].segment.key;
            if (!coverageByFootage.contains(key))
                footageOrder << key;
            coverageByFootage[key].push_back(std::move(covered[i]));
        }
        summary.media.push_back(std::move(item));
    }

    // Each piece of footage once, from one media item (see ProjectSummary).
    QSet<QString> tracks;
    QSet<QString> verifiedTracks;
    QHash<QString, QSet<QString>> tracksBySpecies;
    QHash<QString, QSet<QString>> verifiedBySpecies;
    QHash<QString, int> boxesPerSpecies;
    QHash<QString, int> verifiedPerSpecies;
    QHash<QString, double> scorePerSpecies;
    std::map<std::string, ReviewerCount> reviewers;
    for (const QString& key : footageOrder) {
        const auto& candidates = coverageByFootage[key];
        if (candidates.size() > 1)
            summary.overlapping = true;
        const Coverage& best = *std::max_element(
            candidates.cbegin(), candidates.cend(), [](const Coverage& left, const Coverage& right) {
                // Review work first. Among unreviewed runs, more boxes on the
                // same footage means more false positives (a noisier model or
                // a lower threshold), not more fish, so fewer wins.
                return std::make_tuple(left.verified, left.analysed, left.projectDetector,
                                       -left.observations, -left.mediaIndex) <
                       std::make_tuple(right.verified, right.analysed, right.projectDetector,
                                       -right.observations, -right.mediaIndex);
            });
        ++summary.footage;
        summary.frames += best.segment.frameCount;
        summary.durationMs += best.segment.durationMs;
        summary.observations += best.observations;
        summary.verified += best.verified;
        summary.annotatedFrames += best.annotatedFrames;
        summary.verifiedFrames += best.verifiedFrames;
        // Watching either copy is watching the footage.
        int seen = 0;
        for (const Coverage& copy : candidates)
            seen = std::max(seen, copy.watched);
        summary.watchedFrames += std::min(seen, best.segment.frameCount);
        summary.stateMs[std::size_t(stateOf(best))] += best.segment.durationMs;
        tracks.unite(best.tracks);
        verifiedTracks.unite(best.verifiedTracks);
        for (auto it = best.tracksBySpecies.cbegin(); it != best.tracksBySpecies.cend(); ++it)
            tracksBySpecies[it.key()].unite(it.value());
        for (auto it = best.verifiedBySpecies.cbegin(); it != best.verifiedBySpecies.cend(); ++it)
            verifiedBySpecies[it.key()].unite(it.value());
        for (auto it = best.boxesPerSpecies.cbegin(); it != best.boxesPerSpecies.cend(); ++it)
            boxesPerSpecies[it.key()] += it.value();
        for (auto it = best.verifiedPerSpecies.cbegin(); it != best.verifiedPerSpecies.cend(); ++it)
            verifiedPerSpecies[it.key()] += it.value();
        for (auto it = best.scorePerSpecies.cbegin(); it != best.scorePerSpecies.cend(); ++it)
            scorePerSpecies[it.key()] += it.value();
        for (const auto& [name, count] : best.reviewers) {
            auto& reviewer = reviewers[name];
            reviewer.boxes += count.boxes;
            reviewer.lastAtMs = std::max(reviewer.lastAtMs, count.lastAtMs);
        }
    }
    summary.tracks = int(tracks.size());
    summary.verifiedTracks = int(verifiedTracks.size());

    for (auto it = tracksBySpecies.cbegin(); it != tracksBySpecies.cend(); ++it)
        summary.species.push_back({it.key(), int(verifiedBySpecies.value(it.key()).size()),
                                   int(it.value().size()), boxesPerSpecies.value(it.key()),
                                   verifiedPerSpecies.value(it.key()),
                                   scorePerSpecies.value(it.key()) / std::max(1, boxesPerSpecies.value(it.key()))});
    for (const auto& [name, count] : reviewers)
        summary.reviewers.push_back({QString::fromStdString(name), count.boxes, count.lastAtMs});
    std::stable_sort(summary.reviewers.begin(), summary.reviewers.end(),
                     [](const auto& left, const auto& right) { return left.boxes > right.boxes; });
    std::sort(summary.species.begin(), summary.species.end(),
              [](const SpeciesCount& left, const SpeciesCount& right) {
                  return std::make_tuple(-left.individuals, -left.tracks, left.name) <
                         std::make_tuple(-right.individuals, -right.tracks, right.name);
              });
    return summary;
}

}  // namespace aquatrack::application
