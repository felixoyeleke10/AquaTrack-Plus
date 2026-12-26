#include "application/ProjectReport.h"

#include "analytics/SurveyAnalytics.h"
#include "application/TrackQuality.h"
#include "application/WatchedFrames.h"
#include "data/BrackishMotSequence.h"
#include "data/media/MediaSource.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QLocale>
#include <QSet>

#include <algorithm>
#include <map>
#include <set>
#include <utility>

namespace aquatrack::application {
namespace {

constexpr int kParts = 60;  // of the footage, in "fish over time"

std::vector<domain::Observation> groundTruthOf(const BrackishMotSequence& sequence, const std::string& id)
{
    std::vector<domain::Observation> boxes;
    const double frameMs = 1000.0 / std::max(1, sequence.frameRate());
    for (int frame = 1; frame <= sequence.frameCount(); ++frame)
        for (const auto& truth : sequence.annotations(frame)) {
            domain::Observation box;
            box.videoId = id;
            box.frameIndex = frame;
            box.timestampMs = qint64((frame - 1) * frameMs);
            box.localTrackId = truth.trackId;
            box.className = BrackishMotSequence::className(truth.classId).toStdString();
            box.confidence = truth.confidence;
            boxes.push_back(std::move(box));
        }
    return boxes;
}

const ReportVideo* videoAt(const ReportMedia& item, qint64 frame)
{
    for (const auto& video : item.videos)
        if (frame >= video.firstFrame && frame < video.firstFrame + video.frames)
            return &video;
    return nullptr;
}

QVector<ReportFish> fishOf(const std::vector<domain::Observation>& boxes, const ReportMedia& item)
{
    std::map<qint64, ReportFish> tracks;
    std::map<qint64, std::map<std::string, int>> kinds;
    for (const auto& box : boxes) {
        auto [found, added] = tracks.try_emplace(box.localTrackId);
        auto& fish = found->second;
        if (added || box.frameIndex < fish.firstFrame) {
            fish.firstFrame = box.frameIndex;
            fish.firstMs = box.timestampMs;
        }
        if (added || box.frameIndex > fish.lastFrame) {
            fish.lastFrame = box.frameIndex;
            fish.lastMs = box.timestampMs;
        }
        ++fish.boxes;
        fish.checked += box.humanVerified ? 1 : 0;
        fish.meanScore += box.confidence;
        ++kinds[box.localTrackId][box.className];
    }
    QVector<ReportFish> result;
    for (auto& [track, fish] : tracks) {
        const auto& names = kinds[track];
        const auto usual = std::max_element(names.cbegin(), names.cend(), [](const auto& left, const auto& right) {
            return left.second < right.second;
        });
        fish.track = track;
        fish.media = item.name;
        if (const auto* video = videoAt(item, fish.firstFrame))
            fish.video = video->name;
        fish.species = usual->first.empty() ? QStringLiteral("Unlabelled") : QString::fromStdString(usual->first);
        fish.meanScore /= fish.boxes;
        result.push_back(fish);
    }
    std::stable_sort(result.begin(), result.end(),
                     [](const auto& left, const auto& right) { return left.firstFrame < right.firstFrame; });
    return result;
}

QVector<ReportActivity> groupedByDay(const QVector<HistoryEntry>& history)
{
    QVector<ReportActivity> groups;
    QHash<QString, int> open;  // what is being added to, today
    QDate day;
    for (const auto& entry : history) {
        if (entry.at.date() != day) {
            day = entry.at.date();
            open.clear();
        }
        const QString key = QStringList{entry.who, entry.action, entry.media}.join(QChar(0x1f));
        const auto found = open.constFind(key);
        const int at = found == open.cend() ? int(groups.size()) : *found;
        if (at == groups.size()) {
            open.insert(key, at);
            groups.push_back({entry.at, entry.at, entry.who, entry.action, entry.media, 0, {}});
        }
        auto& group = groups[at];
        group.last = entry.at;
        ++group.times;
        if (!entry.detail.isEmpty())
            group.details << entry.detail;
    }
    return groups;
}

}  // namespace

QString methodLine(const data::DetectorRun& run)
{
    if (run.modelName.empty() && run.modelId.empty())
        return {};
    QStringList parts;
    const QString name = QString::fromStdString(run.modelName.empty() ? run.modelId : run.modelName);
    const QString id = QString::fromStdString(run.modelId);
    parts << (id.isEmpty() || name.contains(id) ? name : QStringLiteral("%1 (%2)").arg(name, id));
    if (!run.tracker.empty())
        parts << trackerDisplayName(QString::fromStdString(run.tracker));
    if (run.confidence > 0.0)
        parts << QStringLiteral("threshold %1").arg(run.confidence, 0, 'f', 2);
    if (run.atMs > 0)
        parts << QStringLiteral("run %1").arg(QLocale::system().toString(
            QDateTime::fromMSecsSinceEpoch(run.atMs).date(), QLocale::ShortFormat));
    if (!run.source.empty())
        parts << QStringLiteral("copied from %1").arg(QString::fromStdString(run.source));
    return parts.join(QStringLiteral("  ·  "));
}

ProjectReport buildProjectReport(const ReportRequest& request)
{
    ProjectReport report;
    report.request = request;
    report.created = QDateTime::currentDateTime();
    report.totals = summarizeProject(request.media, request.store, request.detectorId);

    data::JsonObservationRepository repository(request.store);
    std::string error;
    const bool haveStore = repository.open(error);
    if (!haveStore)
        report.problems << QStringLiteral("The boxes could not be read, so every count of fish is missing: %1")
                               .arg(QString::fromStdString(error));
    const QDir annotations = QFileInfo(request.store).dir();
    WatchedFrames watched;
    watched.open(annotations.filePath(QStringLiteral("watched.json")));
    ClipNotes notes;
    QString problem;
    if (!notes.open(annotations.filePath(QStringLiteral("clip_notes.json")), request.root, &problem))
        report.problems << QStringLiteral("Comments and tags could not be read: %1").arg(problem);

    std::set<std::pair<QString, qint64>> complete;  // (file, frame in it)
    QSet<QString> names;
    for (const auto& progress : std::as_const(report.totals.media)) {
        ReportMedia item;
        item.name = progress.name;
        names.insert(item.name);
        item.kind = progress.kind;
        item.available = progress.available;
        item.frames = progress.frames;
        item.durationMs = progress.durationMs;
        item.boxes = progress.observations;
        item.checked = progress.verified;
        item.tracks = progress.tracks;
        item.confirmed = progress.verifiedTracks;
        for (const auto& clip : progress.videos)
            item.videos.push_back({clip.path, clip.name, QFileInfo::exists(clip.path), clip.firstFrame, clip.frames,
                                   clip.durationMs, clip.observations, clip.verified, clip.tracks,
                                   clip.verifiedTracks, 0, 0, notes.note(clip.path)});
        if (item.videos.isEmpty())
            item.videos.push_back({progress.path, item.name, item.available, 1, item.frames, item.durationMs,
                                   item.boxes, item.checked, item.tracks, item.confirmed, 0, 0,
                                   notes.note(progress.path)});

        const std::string id = item.name.toStdString();
        std::vector<domain::Observation> boxes;
        if (haveStore && repository.containsVideo(id)) {
            item.analysed = true;
            boxes = repository.observationsForVideo(id);
            if (const auto run = repository.detectorFor(id))
                item.method = methodLine(*run);
            for (const auto frame : repository.completeFrames(id)) {
                ++item.complete;
                for (auto& video : item.videos)
                    if (frame >= video.firstFrame && frame < video.firstFrame + video.frames) {
                        ++video.complete;
                        complete.emplace(QDir::cleanPath(video.path).toCaseFolded(), frame - video.firstFrame);
                    }
            }
        } else if (item.kind == media::MediaKind::ImageSequence && item.boxes > 0) {
            item.analysed = true;
            media::MediaSource source;
            if (source.open(progress.path))
                boxes = groundTruthOf(source.imageSequence(), id);
        }
        for (auto& video : item.videos) {
            for (int frame = 0; frame < video.frames; ++frame)
                video.watched += watched.contains(item.name, video.firstFrame + frame) ? 1 : 0;
            item.watched += video.watched;
        }

        item.peak = int(analytics::peakConcurrentTracks(boxes));
        if (!boxes.empty() && item.frames > 0) {
            QVector<std::set<qint64>> parts(kParts);
            for (const auto& box : boxes)
                if (box.frameIndex >= 1 && box.frameIndex <= item.frames)
                    parts[int((box.frameIndex - 1) * kParts / item.frames)].insert(box.localTrackId);
            for (const auto& part : parts)
                item.overTime << int(part.size());
        }
        report.fish << fishOf(boxes, item);
        report.media.push_back(std::move(item));
    }
    report.complete = int(complete.size());

    if (QFile file(request.history); file.exists() && !file.open(QIODevice::ReadOnly))
        report.problems << QStringLiteral("The project's history could not be read: %1").arg(file.errorString());
    ProjectHistory history;
    history.setFile(request.history);
    auto entries = history.entries(0);
    std::reverse(entries.begin(), entries.end());
    std::stable_sort(entries.begin(), entries.end(),
                     [](const auto& left, const auto& right) { return left.at < right.at; });
    for (const auto& entry : std::as_const(entries))
        if (request.wholeProject || names.contains(entry.media))
            report.allHistory.push_back(entry);

    // Snapshots are named by the reviewer, not tied to a video: only a
    // report on the whole project can say whose they are.
    if (request.wholeProject && !request.snapshots.isEmpty())
        for (const auto& file : QDir(request.snapshots)
                                    .entryInfoList({QStringLiteral("*.png"), QStringLiteral("*.jpg"),
                                                    QStringLiteral("*.jpeg")},
                                                   QDir::Files, QDir::Time))
            report.allPictures.push_back({file.absoluteFilePath(), file.lastModified()});
    limitActivity(report, request.from, request.to);
    return report;
}

void limitActivity(ProjectReport& report, const QDate& from, const QDate& to)
{
    report.request.from = from;
    report.request.to = to;
    const auto within = [&](const QDateTime& at) {
        return (!from.isValid() || at.date() >= from) && (!to.isValid() || at.date() <= to);
    };
    report.history.clear();
    for (const auto& entry : std::as_const(report.allHistory))
        if (within(entry.at))
            report.history.push_back(entry);
    report.activity = groupedByDay(report.history);
    report.pictures.clear();
    for (const auto& picture : std::as_const(report.allPictures))
        if (within(picture.at))
            report.pictures.push_back(picture);

    report.people.clear();
    for (const auto& reviewer : std::as_const(report.totals.reviewers))
        report.people.push_back({reviewer.name, reviewer.boxes, reviewer.lastAtMs, 0});
    for (const auto& entry : std::as_const(report.history)) {
        auto person = std::find_if(report.people.begin(), report.people.end(),
                                   [&](const auto& known) { return known.name == entry.who; });
        if (person == report.people.end()) {
            report.people.push_back({entry.who, 0, 0, 0});
            person = std::prev(report.people.end());
        }
        ++person->actions;
    }
}

}  // namespace aquatrack::application
