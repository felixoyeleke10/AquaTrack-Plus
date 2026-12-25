#include "application/TrainingExport.h"

#include "data/media/FrameDecoder.h"
#include "data/media/MediaSource.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>

namespace aquatrack::application {
namespace {

struct Item {
    media::MediaSource source;
    std::string id;
    std::set<std::int64_t> frames;
    std::map<std::int64_t, std::vector<domain::Observation>> boxes;  // per complete frame
};

std::vector<Item> itemsWithCompleteFrames(const QStringList& mediaPaths,
                                          const data::JsonObservationRepository& store)
{
    std::vector<Item> items;
    for (const QString& path : mediaPaths) {
        // Cheap check first: only media with marked frames is opened
        // (opening a video runs ffprobe).
        if (store.completeFrames(media::MediaSource::reviewIdFor(path).toStdString()).empty())
            continue;
        Item item;
        if (!item.source.open(path))
            continue;
        item.id = item.source.name().toStdString();
        item.frames = store.completeFrames(item.id);
        if (item.frames.empty())
            continue;
        for (auto& observation : store.observationsForVideo(item.id))
            if (item.frames.contains(observation.frameIndex))
                item.boxes[observation.frameIndex].push_back(std::move(observation));
        items.push_back(std::move(item));
    }
    return items;
}

// The picture of one frame, exactly: an image sequence's file, or the
// decoded video frame Review shows under that number.
QImage frameImage(const media::MediaSource& source, int frame)
{
    if (source.kind() == media::MediaKind::ImageSequence)
        return QImage(source.imagePath(frame));
    const int clipIndex = source.clipIndexForFrame(frame);
    if (clipIndex < 0)
        return {};
    const auto& clip = source.clips().at(clipIndex);
    return media::grabClipFrame(clip, frame - clip.firstFrame + 1, clip.size.width());
}

// Deterministic order for the validation hold-out: by a hash of the name,
// so the same items stay held out from one export to the next.
QByteArray holdOutKey(const std::string& id)
{
    return QCryptographicHash::hash(QByteArray::fromStdString(id), QCryptographicHash::Sha1);
}

// The pieces of footage in an item. By size and length, not name: a copy in
// the project folder may have been renamed, and is still the same fish.
QStringList footageIn(const media::MediaSource& source)
{
    QStringList pieces;
    for (const auto& clip : source.clips())
        pieces << QStringLiteral("%1:%2").arg(QFileInfo(clip.path).size()).arg(clip.frameCount);
    if (pieces.isEmpty())
        pieces << QStringLiteral("%1#%2").arg(QDir(source.path()).dirName().toLower()).arg(source.frameCount());
    return pieces;
}

// Items that share footage (a video, and a sequence it is a clip of), as
// lists of indices: each group goes to one side of the split as a whole, or
// the detector would be validated on frames it trained on.
std::vector<std::vector<std::size_t>> footageGroups(const std::vector<Item>& items)
{
    std::vector<std::size_t> parent(items.size());
    std::iota(parent.begin(), parent.end(), std::size_t(0));
    const auto rootOf = [&parent](std::size_t index) {
        while (parent[index] != index)
            index = parent[index];
        return index;
    };
    std::map<QString, std::size_t> firstWith;
    for (std::size_t index = 0; index < items.size(); ++index)
        for (const QString& piece : footageIn(items[index].source)) {
            const auto [found, added] = firstWith.try_emplace(piece, index);
            if (!added)
                parent[std::max(rootOf(index), rootOf(found->second))] =
                    std::min(rootOf(index), rootOf(found->second));
        }
    // Items arrive in hold-out order, so groups come out in it too.
    std::map<std::size_t, std::vector<std::size_t>> byRoot;
    for (std::size_t index = 0; index < items.size(); ++index)
        byRoot[rootOf(index)].push_back(index);
    std::vector<std::vector<std::size_t>> groups;
    for (auto& [root, members] : byRoot)
        groups.push_back(std::move(members));
    return groups;
}

}  // namespace

TrainingExportPlan planTrainingExport(const QStringList& mediaPaths,
                                      const data::JsonObservationRepository& store)
{
    TrainingExportPlan plan;
    for (const auto& item : itemsWithCompleteFrames(mediaPaths, store)) {
        ++plan.mediaItems;
        plan.frames += int(item.frames.size());
        for (const auto& [frame, boxes] : item.boxes)
            plan.boxes += int(boxes.size());
    }
    return plan;
}

bool exportTrainingSet(const QStringList& mediaPaths, const data::JsonObservationRepository& store,
                       const QString& outputFolder, double validationFraction,
                       const std::function<bool(int, int)>& progress, TrainingExportResult& result,
                       QString* error)
{
    result = {};
    auto items = itemsWithCompleteFrames(mediaPaths, store);
    if (items.empty()) {
        if (error)
            *error = QStringLiteral("No frames are marked complete yet: mark checked frames with F "
                                    "in Review first.");
        return false;
    }
    std::sort(items.begin(), items.end(),
              [](const Item& left, const Item& right) { return holdOutKey(left.id) < holdOutKey(right.id); });
    const auto groups = footageGroups(items);
    const int held = groups.size() < 2 ? 0
                                       : std::clamp(int(std::ceil(groups.size() * validationFraction)), 1,
                                                    int(groups.size()) - 1);
    std::vector<bool> heldOut(items.size(), false);
    for (int group = 0; group < held; ++group)
        for (const std::size_t index : groups[std::size_t(group)])
            heldOut[index] = true;
    const QDir root(outputFolder);
    for (const char* split : {"train", "val"})
        if (!root.mkpath(QStringLiteral("images/%1").arg(QLatin1String(split))) ||
            !root.mkpath(QStringLiteral("labels/%1").arg(QLatin1String(split)))) {
            if (error)
                *error = QStringLiteral("Cannot create folders in %1").arg(outputFolder);
            return false;
        }

    int total = 0;
    for (const auto& item : items)
        total += int(item.frames.size());
    int done = 0;
    QJsonArray manifestItems;
    QSet<QString> stems;  // file names in use; Windows ignores case
    for (std::size_t index = 0; index < items.size(); ++index) {
        const auto& item = items[index];
        const bool validation = heldOut[index];
        const QString split = validation ? QStringLiteral("val") : QStringLiteral("train");
        const QString base = QString::fromStdString(item.id).replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_-]")),
                                                                     QStringLiteral("_"));
        // "a b" and "a_b" both become a_b: number the second.
        QString stem = base;
        for (int number = 2; stems.contains(stem.toLower()); ++number)
            stem = QStringLiteral("%1-%2").arg(base).arg(number);
        stems.insert(stem.toLower());
        int written = 0;
        for (const std::int64_t frame : item.frames) {
            if (progress && !progress(done, total)) {
                if (error)
                    *error = QStringLiteral("Cancelled");
                return false;
            }
            ++done;
            const QImage image = frameImage(item.source, int(frame));
            if (image.isNull()) {
                result.skipped << QStringLiteral("%1 frame %2").arg(QString::fromStdString(item.id)).arg(frame);
                continue;
            }
            // Boxes are in source pixels; the frame may have been decoded
            // at that size or the source's own.
            const QSize space = item.source.frameSizeAt(int(frame)).isValid()
                                    ? item.source.frameSizeAt(int(frame))
                                    : image.size();
            const QString name = QStringLiteral("%1_%2").arg(stem).arg(frame, 6, 10, QLatin1Char('0'));
            QFile labels(root.filePath(QStringLiteral("labels/%1/%2.txt").arg(split, name)));
            if (!image.save(root.filePath(QStringLiteral("images/%1/%2.jpg").arg(split, name)), "JPG", 95) ||
                !labels.open(QIODevice::WriteOnly | QIODevice::Text)) {
                if (error)
                    *error = QStringLiteral("Cannot write into %1").arg(outputFolder);
                return false;
            }
            QTextStream out(&labels);
            const auto boxes = item.boxes.find(frame);
            if (boxes != item.boxes.end())
                for (const auto& box : boxes->second) {
                    const double x1 = std::clamp(double(box.box.x1), 0.0, double(space.width()));
                    const double y1 = std::clamp(double(box.box.y1), 0.0, double(space.height()));
                    const double x2 = std::clamp(double(box.box.x2), 0.0, double(space.width()));
                    const double y2 = std::clamp(double(box.box.y2), 0.0, double(space.height()));
                    if (x2 - x1 < 1.0 || y2 - y1 < 1.0)
                        continue;
                    // Single class: species are named later, the detector
                    // only answers "fish or not".
                    out << "0 " << QString::number((x1 + x2) / 2 / space.width(), 'f', 6) << ' '
                        << QString::number((y1 + y2) / 2 / space.height(), 'f', 6) << ' '
                        << QString::number((x2 - x1) / space.width(), 'f', 6) << ' '
                        << QString::number((y2 - y1) / space.height(), 'f', 6) << '\n';
                    ++result.boxes;
                }
            ++written;
            ++result.frames;
            (validation ? result.valFrames : result.trainFrames) += 1;
        }
        ++result.mediaItems;
        if (validation)
            result.validationItems << QString::fromStdString(item.id);
        manifestItems.append(QJsonObject{{"media", item.source.path()},
                                         {"name", QString::fromStdString(item.id)},
                                         {"files", stem},
                                         {"split", split},
                                         {"frames", written}});
    }

    QFile yaml(root.filePath(QStringLiteral("dataset.yaml")));
    if (yaml.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QTextStream out(&yaml);
        out << "path: " << QDir(outputFolder).absolutePath() << "\ntrain: images/train\nval: images/val\n"
            << "names:\n  0: fish\n";
    }
    QFile manifest(root.filePath(QStringLiteral("manifest.json")));
    if (manifest.open(QIODevice::WriteOnly)) {
        manifest.write(QJsonDocument(QJsonObject{
                                         {"format", "aquatrack-reviewed-frames"},
                                         {"exported", QDateTime::currentDateTime().toString(Qt::ISODate)},
                                         {"frames", result.frames},
                                         {"boxes", result.boxes},
                                         {"note", "Frames marked complete in AquaTrack Review: every fish "
                                                  "boxed and checked. Single class 'fish'."},
                                         {"items", manifestItems}})
                           .toJson());
    }
    if (progress)
        progress(total, total);
    if (result.frames == 0) {
        if (error)
            *error = QStringLiteral("None of the complete frames could be read from their media.");
        return false;
    }
    return true;
}

}  // namespace aquatrack::application
