#include "application/FootageReuse.h"

#include "data/ProjectFileStore.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QSet>

#include <algorithm>
#include <map>
#include <set>
#include <tuple>

namespace aquatrack::application {
namespace {

// One piece of footage on a media item's timeline.
struct Segment {
    QString identity;
    int firstFrame = 1;
    int frameCount = 0;
};

QVector<Segment> segmentsOf(const media::MediaSource& source)
{
    QVector<Segment> segments;
    for (const auto& clip : source.clips())
        if (const QString identity = footageIdentity(clip.path); !identity.isEmpty())
            segments.push_back({identity, clip.firstFrame, clip.frameCount});
    if (segments.isEmpty() && source.frameCount() > 0)  // an image sequence
        segments.push_back({QFileInfo(source.path()).fileName().toLower() + QStringLiteral("#") +
                                QString::number(source.frameCount()),
                            1, source.frameCount()});
    return segments;
}

}  // namespace

QString footageIdentity(const QString& videoPath)
{
    const QFileInfo info(videoPath);
    if (!info.isFile() || info.size() <= 0)
        return {};  // a missing file is not evidence of the same footage
    return info.fileName().toLower() + QLatin1Char(':') + QString::number(info.size());
}

ReusePlan planReuse(const media::MediaSource& target, const std::vector<FootageCandidate>& candidates,
                    const QString& preferredModelId)
{
    ReusePlan plan;
    const auto targetSegments = segmentsOf(target);
    plan.totalSegments = int(targetSegments.size());
    const std::string videoId = target.name().toStdString();

    // Every candidate's footage, indexed by identity.
    struct Option {
        int candidate = 0;
        Segment segment;
        int verified = 0;
    };
    QHash<QString, QVector<Option>> options;
    for (int index = 0; index < int(candidates.size()); ++index)
        for (const Segment& segment : segmentsOf(candidates[std::size_t(index)].source)) {
            Option option{index, segment, 0};
            for (const auto& box : candidates[std::size_t(index)].observations)
                if (box.humanVerified && box.frameIndex >= segment.firstFrame &&
                    box.frameIndex < segment.firstFrame + segment.frameCount)
                    ++option.verified;
            options[segment.identity].push_back(option);
        }

    // Each target clip from its best candidate.
    struct Pick {
        Segment target;
        Option source;
    };
    std::vector<Pick> picks;
    for (const Segment& segment : targetSegments) {
        const auto found = options.constFind(segment.identity);
        if (found == options.cend())
            continue;
        const auto rank = [&](const Option& option) {
            const auto& run = candidates[std::size_t(option.candidate)].run;
            const bool preferred = run && !preferredModelId.isEmpty() &&
                                   QString::fromStdString(run->modelId) == preferredModelId;
            return std::make_tuple(option.verified, preferred, run ? run->atMs : qint64(0),
                                   -option.candidate);
        };
        const Option* best = nullptr;
        for (const Option& option : *found)
            // Same footage must also have the same length, or frames would drift.
            if (option.segment.frameCount == segment.frameCount && (!best || rank(*best) < rank(option)))
                best = &option;
        if (best)
            picks.push_back({segment, *best});
    }
    plan.coveredSegments = int(picks.size());
    if (picks.empty())
        return plan;

    // Copy the boxes onto the target's frames. Track ids are kept apart per
    // candidate (a fish in one item is not the same track as another item's
    // fish with the same number), then renumbered in order of appearance.
    std::map<int, qint64> offsets;  // candidate -> id offset
    qint64 nextOffset = 0;
    for (const Pick& pick : picks)
        if (!offsets.count(pick.source.candidate)) {
            offsets[pick.source.candidate] = nextOffset;
            qint64 maxId = 0;
            for (const auto& box : candidates[std::size_t(pick.source.candidate)].observations)
                maxId = std::max<qint64>(maxId, box.localTrackId);
            nextOffset += maxId + 1;
        }
    std::vector<domain::Observation> boxes;
    QSet<QString> used;
    std::vector<data::DetectorRun> runs;
    bool unrecorded = false;  // a source with no recorded run (imported, or reviewed by hand)
    for (const Pick& pick : picks) {
        const auto& candidate = candidates[std::size_t(pick.source.candidate)];
        if (!used.contains(candidate.label)) {
            used.insert(candidate.label);
            plan.sources << candidate.label;
            if (candidate.run)
                runs.push_back(*candidate.run);
            else
                unrecorded = true;
        }
        const qint64 shift = qint64(pick.target.firstFrame) - pick.source.segment.firstFrame;
        for (const auto& box : candidate.observations) {
            if (box.frameIndex < pick.source.segment.firstFrame ||
                box.frameIndex >= pick.source.segment.firstFrame + pick.source.segment.frameCount)
                continue;
            domain::Observation copy = box;
            copy.videoId = videoId;
            copy.frameIndex = box.frameIndex + shift;
            copy.timestampMs = target.timestampMs(int(copy.frameIndex));
            copy.localTrackId = offsets[pick.source.candidate] + box.localTrackId;
            copy.globalTrackId.reset();
            boxes.push_back(std::move(copy));
        }
    }
    std::sort(boxes.begin(), boxes.end(), [](const auto& left, const auto& right) {
        return std::tie(left.frameIndex, left.localTrackId) < std::tie(right.frameIndex, right.localTrackId);
    });
    std::map<qint64, qint64> renumber;
    std::set<std::string> ids;
    for (auto& box : boxes) {
        const auto [it, added] = renumber.try_emplace(box.localTrackId, qint64(renumber.size()) + 1);
        box.localTrackId = it->second;
        box.id = videoId + ":" + std::to_string(box.frameIndex) + ":" + std::to_string(box.localTrackId);
        if (!ids.insert(box.id).second)
            continue;  // one box per track per frame
        if (box.humanVerified)
            ++plan.verified;
        plan.observations.push_back(box);
    }

    // Provenance: the run behind the boxes, and where they were copied from.
    if (!runs.empty()) {
        data::DetectorRun run = runs.front();
        // One model's name only when every box came from that model's runs.
        const bool sameModel = !unrecorded && std::all_of(runs.cbegin(), runs.cend(), [&](const auto& other) {
            return other.modelId == run.modelId && other.tracker == run.tracker;
        });
        if (!sameModel) {
            run.modelId.clear();
            run.modelName = "Several models";
            run.tracker.clear();
            run.confidence = 0.0;
        }
        run.source = plan.sources.join(QStringLiteral(", ")).toStdString();
        plan.run = run;
    } else {
        data::DetectorRun run;
        run.source = plan.sources.join(QStringLiteral(", ")).toStdString();
        plan.run = run;
    }
    return plan;
}

std::vector<FootageCandidate> candidatesInStore(const media::MediaSource& target,
                                                const QStringList& mediaPaths,
                                                const data::JsonObservationRepository& store,
                                                const QString& labelPrefix)
{
    QSet<QString> wanted;
    for (const Segment& segment : segmentsOf(target))
        wanted.insert(segment.identity);
    const QString targetPath = QDir::cleanPath(QFileInfo(target.path()).absoluteFilePath());

    std::vector<FootageCandidate> candidates;
    for (const QString& path : mediaPaths) {
        if (QDir::cleanPath(QFileInfo(path).absoluteFilePath()).compare(targetPath, Qt::CaseInsensitive) == 0)
            continue;
        // Cheap check first: only items with analysis are opened.
        const QString expected = media::MediaSource::reviewIdFor(path);
        if (expected.isEmpty() || !store.containsVideo(expected.toStdString()))
            continue;
        FootageCandidate candidate;
        if (!candidate.source.open(path))
            continue;
        // Stored under the name Review gives the open media.
        const QString id = store.containsVideo(candidate.source.name().toStdString())
                               ? candidate.source.name()
                               : expected;
        const auto segments = segmentsOf(candidate.source);
        if (std::none_of(segments.cbegin(), segments.cend(),
                         [&](const Segment& segment) { return wanted.contains(segment.identity); }))
            continue;
        candidate.label = labelPrefix + id;
        candidate.observations = store.observationsForVideo(id.toStdString());
        candidate.run = store.detectorFor(id.toStdString());
        if (!candidate.observations.empty() || candidate.run)
            candidates.push_back(std::move(candidate));
    }
    return candidates;
}

bool readProjectFootage(const QString& projectFile, ProjectFootage& footage)
{
    domain::ProjectManifest manifest;
    if (!data::ProjectFileStore().load(projectFile, manifest))
        return false;
    footage.name = QString::fromStdString(manifest.name);
    footage.mediaPaths.clear();
    for (const auto& path : manifest.mediaPaths)
        footage.mediaPaths << QString::fromStdString(path);
    const QString configured = QString::fromStdString(manifest.databasePath);
    footage.storePath = QFileInfo(configured).isAbsolute()
                            ? QDir::cleanPath(configured)
                            : QFileInfo(projectFile).absoluteDir().filePath(configured);
    return true;
}

}  // namespace aquatrack::application
