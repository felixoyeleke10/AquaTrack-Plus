#include "application/TrainingPictures.h"

#include "data/media/FrameDecoder.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>

namespace aquatrack::application {
namespace {

// File name shared by a frame's picture and its record.
QString stemFor(const media::MediaSource& source, int frame)
{
    QString name = source.name();
    int local = frame;
    if (const int clip = source.clipIndexForFrame(frame); clip >= 0) {
        name = QFileInfo(source.clips().at(clip).path).completeBaseName();
        local = frame - source.clips().at(clip).firstFrame + 1;
    }
    static const QRegularExpression unsafe(QStringLiteral("[^A-Za-z0-9_-]"));
    const QByteArray code =
        QCryptographicHash::hash(footageAt(source, frame).toUtf8(), QCryptographicHash::Sha1).toHex().left(8);
    return QStringLiteral("%1-%2_%3")
        .arg(name.replace(unsafe, QStringLiteral("_")), QString::fromLatin1(code))
        .arg(local, 6, 10, QLatin1Char('0'));
}

bool isPicture(const QString& path) { return QImageReader(path).size().isValid(); }

}  // namespace

QString footageAt(const media::MediaSource& source, int frame)
{
    if (const int index = source.clipIndexForFrame(frame); index >= 0) {
        const auto& clip = source.clips().at(index);
        return QStringLiteral("%1:%2").arg(QFileInfo(clip.path).size()).arg(clip.frameCount);
    }
    return QStringLiteral("%1#%2").arg(QDir(source.path()).dirName().toLower()).arg(source.frameCount());
}

QImage frameImage(const media::MediaSource& source, int frame)
{
    if (source.kind() == media::MediaKind::ImageSequence)
        return QImage(source.imagePath(frame));
    const int index = source.clipIndexForFrame(frame);
    if (index < 0)
        return {};
    const auto& clip = source.clips().at(index);
    return media::grabClipFrame(clip, frame - clip.firstFrame + 1, clip.size.width());
}

QString TrainingPictures::imagePath(const QString& stem) const
{
    return QStringLiteral("%1/images/%2.jpg").arg(m_folder, stem);
}

QString TrainingPictures::recordPath(const QString& stem) const
{
    return QStringLiteral("%1/boxes/%2.json").arg(m_folder, stem);
}

QString TrainingPictures::pictureOf(const media::MediaSource& source, int frame) const
{
    if (m_folder.isEmpty())
        return {};
    const QString path = imagePath(stemFor(source, frame));
    return isPicture(path) ? path : QString();
}

bool TrainingPictures::save(const media::MediaSource& source, int frame,
                            const std::vector<domain::Observation>& boxes, QString* error) const
{
    const auto fail = [&](const QString& why) {
        if (error)
            *error = why;
        return false;
    };
    if (m_folder.isEmpty())
        return fail(QStringLiteral("No project is open"));
    if (!QDir().mkpath(m_folder + QStringLiteral("/images")) || !QDir().mkpath(m_folder + QStringLiteral("/boxes")))
        return fail(QStringLiteral("Cannot create %1").arg(QDir::toNativeSeparators(m_folder)));

    const QString stem = stemFor(source, frame);
    const QString picture = imagePath(stem);
    if (!isPicture(picture)) {
        const QImage image = frameImage(source, frame);
        if (image.isNull())
            return fail(QStringLiteral("Frame %1 could not be read from %2").arg(frame).arg(source.name()));
        QSaveFile file(picture);
        if (!file.open(QIODevice::WriteOnly) || !image.save(&file, "JPG", 95) || !file.commit())
            return fail(QStringLiteral("Cannot write %1").arg(QDir::toNativeSeparators(picture)));
    }

    QSize size = source.frameSizeAt(frame);
    if (!size.isValid())
        size = QImageReader(picture).size();
    QJsonArray list;
    for (const auto& item : boxes)
        list.append(QJsonArray{item.box.x1, item.box.y1, item.box.x2, item.box.y2});
    const QByteArray record = QJsonDocument(QJsonObject{{"media", source.name()},
                                                        {"frame", frame},
                                                        {"footage", footageAt(source, frame)},
                                                        {"width", size.width()},
                                                        {"height", size.height()},
                                                        {"boxes", list}})
                                  .toJson(QJsonDocument::Compact);
    QFile old(recordPath(stem));
    if (old.open(QIODevice::ReadOnly) && old.readAll() == record)
        return true;
    old.close();
    QSaveFile file(recordPath(stem));
    if (!file.open(QIODevice::WriteOnly) || file.write(record) != record.size() || !file.commit())
        return fail(QStringLiteral("Cannot write into %1").arg(QDir::toNativeSeparators(m_folder)));
    return true;
}

void TrainingPictures::remove(const media::MediaSource& source, int frame) const
{
    if (m_folder.isEmpty())
        return;
    const QString stem = stemFor(source, frame);
    QFile::remove(imagePath(stem));
    QFile::remove(recordPath(stem));
}

std::map<std::int64_t, TrainingPictures::Saved> TrainingPictures::savedFor(const std::string& mediaId) const
{
    std::map<std::int64_t, Saved> saved;
    if (m_folder.isEmpty())
        return saved;
    const QDir records(m_folder + QStringLiteral("/boxes"));
    for (const QString& name : records.entryList({QStringLiteral("*.json")}, QDir::Files)) {
        QFile file(records.filePath(name));
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QJsonObject record = QJsonDocument::fromJson(file.readAll()).object();
        if (record.value("media").toString().toStdString() != mediaId)
            continue;
        const QString picture = imagePath(QFileInfo(name).completeBaseName());
        if (isPicture(picture))
            saved[record.value("frame").toInteger()] = {
                picture, record.value("footage").toString(),
                QSize(record.value("width").toInt(), record.value("height").toInt())};
    }
    return saved;
}

}  // namespace aquatrack::application
