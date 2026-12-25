#include "application/TrainingExport.h"

#include "application/SceneSignature.h"
#include "application/TrainingPictures.h"
#include "data/media/MediaSource.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <map>

namespace aquatrack::application {
namespace {

struct Item {
    QString path;
    media::MediaSource source;  // not open if the media can no longer be read
    std::string id;
    std::set<std::int64_t> frames;
    std::map<std::int64_t, TrainingPictures::Saved> saved;  // only when it cannot
    std::map<std::int64_t, std::vector<domain::Observation>> boxes;  // per complete frame

    // Which video the frame is from; empty if there is no telling.
    [[nodiscard]] QString footage(std::int64_t frame) const
    {
        if (source.isOpen())
            return footageAt(source, int(frame));
        const auto found = saved.find(frame);
        return found == saved.end() ? QString() : found->second.footage;
    }
    [[nodiscard]] QString videoName(std::int64_t frame) const
    {
        const int clip = source.isOpen() ? source.clipIndexForFrame(int(frame)) : -1;
        return clip >= 0 ? QFileInfo(source.clips().at(clip).path).completeBaseName()
                         : QString::fromStdString(id);
    }
};

std::vector<Item> itemsWithCompleteFrames(const QStringList& mediaPaths, const CompleteFrames& marks,
                                          const QString& picturesFolder)
{
    std::vector<Item> items;
    for (const QString& path : mediaPaths) {
        // Cheap check first: only media with marked frames is opened
        // (opening a video runs ffprobe).
        const auto marksFor = [&marks](const QString& name) {
            const auto found = marks.find(name.toStdString());
            return found == marks.end() ? std::set<std::int64_t>{} : found->second;
        };
        Item item;
        item.path = path;
        // Missing media has no kind to name it by: a file or a folder.
        for (const QString& name : {media::MediaSource::reviewIdFor(path), QFileInfo(path).completeBaseName(),
                                    QFileInfo(path).fileName()}) {
            item.id = name.toStdString();
            item.frames = marksFor(name);
            if (!item.frames.empty())
                break;
        }
        if (item.frames.empty())
            continue;
        if (item.source.open(path)) {
            item.id = item.source.name().toStdString();
            item.frames = marksFor(item.source.name());
            if (item.frames.empty())
                continue;
        } else {
            item.saved = TrainingPictures(picturesFolder).savedFor(item.id);
        }
        items.push_back(std::move(item));
    }
    return items;
}

std::vector<Item> itemsWithBoxes(const QStringList& mediaPaths, const data::JsonObservationRepository& store,
                                 const QString& picturesFolder)
{
    auto items = itemsWithCompleteFrames(mediaPaths, store.completeFrames(), picturesFolder);
    for (auto& item : items)
        for (auto& observation : store.observationsForVideo(item.id))
            if (item.frames.contains(observation.frameIndex))
                item.boxes[observation.frameIndex].push_back(std::move(observation));
    return items;
}

// Deterministic order for the validation hold-out: by a hash of the footage,
// so the same videos stay held out from one export to the next.
QByteArray holdOutKey(const QString& footage)
{
    return QCryptographicHash::hash(footage.toUtf8(), QCryptographicHash::Sha1);
}

QString splitFile(const QString& picturesFolder)
{
    return picturesFolder.isEmpty() ? QString() : QDir(picturesFolder).filePath(QStringLiteral("split.json"));
}

struct Side {
    bool held = false;
    QByteArray scene;  // empty: not known
};
using Split = std::map<QString, Side>;  // by footage

// False if there is a file but it cannot be understood.
bool readSplit(const QString& path, Split& split)
{
    QFile file(path);
    if (path.isEmpty() || !file.exists())
        return true;
    const auto document = file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()) : QJsonDocument();
    if (!document.isObject())
        return false;
    const auto videos = document.object().value(QStringLiteral("videos")).toObject();
    for (auto video = videos.begin(); video != videos.end(); ++video)
        split[video.key()] = {video.value()[QStringLiteral("side")].toString() == QLatin1String("val"),
                              QByteArray::fromBase64(video.value()[QStringLiteral("scene")].toString().toLatin1())};
    return true;
}

bool writeSplit(const QString& path, const Split& split)
{
    QJsonObject videos;
    for (const auto& [footage, side] : split)
        videos.insert(footage, QJsonObject{{"side", side.held ? QStringLiteral("val") : QStringLiteral("train")},
                                           {"scene", QString::fromLatin1(side.scene.toBase64())}});
    QSaveFile file(path);
    return QDir().mkpath(QFileInfo(path).absolutePath()) && file.open(QIODevice::WriteOnly) &&
           file.write(QJsonDocument(QJsonObject{
                                        {"note", "Which videos train the detector and which only test it. Do not "
                                                 "move one from train to val: it would flatter the model."},
                                        {"videos", videos}})
                          .toJson()) >= 0 &&
           file.commit();
}

// A few of the video's complete frames, small. `decode`: from the video when
// no picture was saved, which takes a while.
QVector<QImage> samplesOf(const std::vector<std::pair<const Item*, std::int64_t>>& frames,
                          const TrainingPictures& pictures, bool decode)
{
    QVector<QImage> samples;
    std::set<std::size_t> picked{0, frames.size() / 2, frames.size() - 1};
    for (const std::size_t at : picked) {
        const auto& [item, frame] = frames[at];
        const auto kept = item->saved.find(frame);
        const QString picture = item->source.isOpen()      ? pictures.pictureOf(item->source, int(frame))
                                : kept != item->saved.end() ? kept->second.picture
                                                            : QString();
        if (!picture.isEmpty()) {
            QImageReader reader(picture);
            if (const QSize size = reader.size(); size.width() > 512)
                reader.setScaledSize(size / (size.width() / 256));
            samples << reader.read();
        } else if (decode && item->source.isOpen()) {
            samples << frameImage(item->source, int(frame));
        }
    }
    return samples;
}

// Gives every video among `items` that has no side yet one.
void assignSides(const std::vector<Item>& items, const TrainingPictures& pictures, bool decode, double fraction,
                 Split& split)
{
    std::map<QString, std::vector<std::pair<const Item*, std::int64_t>>> videos;
    for (const auto& item : items)
        for (const std::int64_t frame : item.frames)
            if (const QString footage = item.footage(frame); !footage.isEmpty())
                videos[footage].emplace_back(&item, frame);
    const int count = int(videos.size());
    const int wanted = count < 2 ? 0 : std::clamp(int(std::ceil(count * fraction)), 1, count - 1);
    int held = 0;
    std::map<QByteArray, QString> fresh;  // in hold-out order
    for (const auto& [footage, frames] : videos)
        if (const auto known = split.find(footage); known != split.end())
            held += known->second.held ? 1 : 0;
        else
            fresh.emplace(holdOutKey(footage), footage);
    int training = count - held - int(fresh.size());

    // A place already on one side keeps to it; the rest are grouped by place.
    std::vector<std::vector<QString>> places;
    const Split before = split;
    std::map<QString, QByteArray> scenes;
    for (const auto& [key, footage] : fresh) {
        const QByteArray scene = scenes[footage] = sceneSignature(samplesOf(videos[footage], pictures, decode));
        bool trained = false;
        bool tested = false;
        for (const auto& [other, side] : before)
            if (sameScene(scene, side.scene))
                (side.held ? tested : trained) = true;
        if (trained || tested) {
            split[footage] = {!trained, scene};
            ++(trained ? training : held);
            continue;
        }
        const auto place = std::find_if(places.begin(), places.end(), [&](const auto& members) {
            return std::any_of(members.begin(), members.end(),
                               [&](const QString& member) { return sameScene(scene, scenes[member]); });
        });
        if (place != places.end())
            place->push_back(footage);
        else
            places.push_back({footage});
    }
    const auto put = [&](std::size_t at, bool hold) {
        for (const auto& footage : places[at])
            split[footage] = {hold, scenes[footage]};
        (hold ? held : training) += int(places[at].size());
        places.erase(places.begin() + std::ptrdiff_t(at));
    };
    const auto bySize = [](const auto& a, const auto& b) { return a.size() < b.size(); };
    if (training == 0 && !places.empty())
        put(std::size_t(std::max_element(places.begin(), places.end(), bySize) - places.begin()), false);
    for (std::size_t at = 0; at < places.size();)
        if (held < wanted && held + int(places[at].size()) <= 2 * wanted)
            put(at, true);
        else
            ++at;
    if (held == 0 && !places.empty())
        put(std::size_t(std::min_element(places.begin(), places.end(), bySize) - places.begin()), true);
    while (!places.empty())
        put(0, false);

    // All of one place: a test there is still better than none.
    if (count >= 2)
        for (const auto& [key, footage] : fresh)
            if (Side& side = split[footage]; held < 1 && !side.held && training > 1) {
                side.held = true;
                ++held;
                --training;
            } else if (training < 1 && side.held && held > 1) {
                side.held = false;
                ++training;
                --held;
            }
}

TrainingExportPlan planFor(const std::vector<Item>& items, const QString& picturesFolder, bool divide)
{
    TrainingExportPlan plan;
    std::set<QString> videos;
    Split split;
    if (divide) {
        readSplit(splitFile(picturesFolder), split);
        assignSides(items, TrainingPictures(picturesFolder), false, HoldOutFraction, split);
    }
    for (const auto& item : items) {
        int readable = 0;
        for (const std::int64_t frame : item.frames) {
            const QString footage = item.footage(frame);
            if (footage.isEmpty())
                continue;
            ++readable;
            videos.insert(footage);
            if (divide)
                ++(split[footage].held ? plan.valFrames : plan.trainFrames);
            if (const auto boxes = item.boxes.find(frame); boxes != item.boxes.end())
                plan.boxes += int(boxes->second.size());
        }
        plan.frames += readable;
        plan.mediaItems += readable > 0 ? 1 : 0;
        if (readable < int(item.frames.size()))
            plan.unreachable << QString::fromStdString(item.id);
    }
    plan.videos = int(videos.size());
    return plan;
}

}  // namespace

TrainingExportPlan planTrainingExport(const QStringList& mediaPaths,
                                      const data::JsonObservationRepository& store,
                                      const QString& picturesFolder)
{
    return planFor(itemsWithBoxes(mediaPaths, store, picturesFolder), picturesFolder, false);
}

TrainingExportPlan planTrainingFrames(const QStringList& mediaPaths, const CompleteFrames& marks,
                                      const QString& picturesFolder, bool divide)
{
    return planFor(itemsWithCompleteFrames(mediaPaths, marks, picturesFolder), picturesFolder, divide);
}

bool exportTrainingSet(const QStringList& mediaPaths, const data::JsonObservationRepository& store,
                       const QString& outputFolder, double validationFraction,
                       const std::function<bool(int, int)>& progress, TrainingExportResult& result,
                       QString* error, const QString& picturesFolder)
{
    result = {};
    const auto items = itemsWithBoxes(mediaPaths, store, picturesFolder);
    const TrainingPictures pictures(picturesFolder);
    if (items.empty()) {
        if (error)
            *error = QStringLiteral("No frames are marked complete yet: mark checked frames with F "
                                    "in Review first.");
        return false;
    }
    Split sides;
    const QString sidesFile = splitFile(picturesFolder);
    if (!readSplit(sidesFile, sides)) {
        // Guessing could test the model on videos it was trained on.
        if (error)
            *error = QStringLiteral("The record of which videos are for testing cannot be read: %1")
                         .arg(QDir::toNativeSeparators(sidesFile));
        return false;
    }
    assignSides(items, pictures, true, validationFraction, sides);
    if (!sidesFile.isEmpty() && !writeSplit(sidesFile, sides)) {
        if (error)
            *error = QStringLiteral("Cannot write %1").arg(QDir::toNativeSeparators(sidesFile));
        return false;
    }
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
    std::set<QString> validated;
    std::map<QString, QString> names;  // held-out footage -> its first name
    std::set<QString> used;
    QJsonObject videoOf;  // file -> video, to group frames when scoring
    for (const auto& item : items) {
        const QString base = QString::fromStdString(item.id).replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_-]")),
                                                                     QStringLiteral("_"));
        // "a b" and "a_b" both become a_b: number the second.
        QString stem = base;
        for (int number = 2; stems.contains(stem.toLower()); ++number)
            stem = QStringLiteral("%1-%2").arg(base).arg(number);
        stems.insert(stem.toLower());
        int trained = 0;
        int validating = 0;
        for (const std::int64_t frame : item.frames) {
            if (progress && !progress(done, total)) {
                if (error)
                    *error = QStringLiteral("Cancelled");
                return false;
            }
            ++done;
            // The picture kept when the frame was marked; else from the media.
            const bool open = item.source.isOpen();
            const auto kept = item.saved.find(frame);
            const QString picture = open ? pictures.pictureOf(item.source, int(frame))
                                    : kept != item.saved.end() ? kept->second.picture
                                                               : QString();
            const QImage image = !picture.isEmpty() ? QImage(picture)
                                 : open             ? frameImage(item.source, int(frame))
                                                    : QImage();
            if (image.isNull()) {
                result.skipped << QStringLiteral("%1 frame %2").arg(QString::fromStdString(item.id)).arg(frame);
                continue;
            }
            // Boxes are in source pixels; the frame may have been decoded
            // at that size or the source's own.
            QSize space = open ? item.source.frameSizeAt(int(frame)) : kept->second.size;
            if (!space.isValid() || space.isEmpty())
                space = image.size();
            const QString footage = item.footage(frame);
            const bool validation = sides[footage].held;
            used.insert(footage);
            const QString split = validation ? QStringLiteral("val") : QStringLiteral("train");
            const QString name = QStringLiteral("%1_%2").arg(stem).arg(frame, 6, 10, QLatin1Char('0'));
            QFile labels(root.filePath(QStringLiteral("labels/%1/%2.txt").arg(split, name)));
            const QString target = root.filePath(QStringLiteral("images/%1/%2.jpg").arg(split, name));
            // Copied as it is: a second JPEG round would only lose detail.
            QFile::remove(target);
            const bool wrote = picture.isEmpty() ? image.save(target, "JPG", 95) : QFile::copy(picture, target);
            if (!wrote || !labels.open(QIODevice::WriteOnly | QIODevice::Text)) {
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
            if (validation)
                validated.insert(names.try_emplace(footage, item.videoName(frame)).first->second);
            videoOf.insert(name, footage);
            ++(validation ? validating : trained);
            ++result.frames;
            (validation ? result.valFrames : result.trainFrames) += 1;
        }
        result.mediaItems += trained + validating > 0 ? 1 : 0;
        manifestItems.append(QJsonObject{{"media", item.path},
                                         {"name", QString::fromStdString(item.id)},
                                         {"files", stem},
                                         {"train", trained},
                                         {"val", validating}});
    }
    result.validationItems = QStringList(validated.cbegin(), validated.cend());
    for (const auto& footage : used)
        if (sides[footage].held)
            result.seenScenes += std::any_of(sides.cbegin(), sides.cend(), [&](const auto& other) {
                return !other.second.held && sameScene(sides[footage].scene, other.second.scene);
            }) ? 1 : 0;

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
                                         {"validation", QJsonArray::fromStringList(result.validationItems)},
                                         {"note", "Frames marked complete in AquaTrack Review: every fish "
                                                  "boxed and checked. Single class 'fish'."},
                                         {"videoOf", videoOf},
                                         {"items", manifestItems}})
                           .toJson());
    }
    if (progress)
        progress(total, total);
    if (result.frames == 0) {
        if (error)
            *error = QStringLiteral("None of the complete frames could be read: their videos cannot be "
                                    "opened and no pictures of them were saved.");
        return false;
    }
    return true;
}

}  // namespace aquatrack::application
