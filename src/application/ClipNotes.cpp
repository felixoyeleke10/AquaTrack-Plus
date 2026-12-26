#include "application/ClipNotes.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <algorithm>

namespace aquatrack::application {
namespace {

// Trimmed, without empty tags or the same tag twice.
ClipNote tidied(ClipNote note)
{
    note.comment = note.comment.trimmed();
    QStringList tags;
    for (const auto& tag : note.tags)
        if (const auto name = tag.simplified(); !name.isEmpty() && !tags.contains(name, Qt::CaseInsensitive))
            tags << name;
    note.tags = tags;
    return note;
}

}  // namespace

bool ClipNotes::open(const QString& file, const QString& project, QString* error)
{
    m_file = file;
    m_project = project;
    m_entries.clear();
    m_unreadable.clear();
    if (file.isEmpty() || !QFileInfo::exists(file))
        return true;
    QFile source(file);
    if (!source.open(QIODevice::ReadOnly)) {
        m_unreadable = source.errorString();
    } else {
        QJsonParseError problem;
        const auto root = QJsonDocument::fromJson(source.readAll(), &problem).object();
        if (problem.error != QJsonParseError::NoError)
            m_unreadable = problem.errorString();
        else if (!root.value(QStringLiteral("videos")).isArray())
            m_unreadable = QStringLiteral("it has no list of videos");
        for (const auto& value : root.value(QStringLiteral("videos")).toArray()) {
            const auto item = value.toObject();
            ClipNote note{item.value(QStringLiteral("comment")).toString(), {}};
            for (const auto& tag : item.value(QStringLiteral("tags")).toArray())
                note.tags << tag.toString();
            note = tidied(note);
            const QString path = item.value(QStringLiteral("path")).toString();
            if (!path.isEmpty() && !note.isEmpty())
                m_entries.insert(path.toCaseFolded(), {path, note});
        }
    }
    if (!m_unreadable.isEmpty() && error)
        *error = QStringLiteral("%1: %2").arg(QDir::toNativeSeparators(file), m_unreadable);
    return m_unreadable.isEmpty();
}

ClipNote ClipNotes::note(const QString& video) const
{
    return m_entries.value(keptPath(video).toCaseFolded()).note;
}

bool ClipNotes::set(const QString& video, ClipNote note, QString* error)
{
    note = tidied(note);
    if (note == this->note(video))
        return true;
    if (!isOpen() || !m_unreadable.isEmpty()) {
        if (error)
            *error = isOpen() ? QStringLiteral("%1 could not be read, so it was left as it is: %2")
                                    .arg(QDir::toNativeSeparators(m_file), m_unreadable)
                              : QStringLiteral("No project is open.");
        return false;
    }
    const auto before = m_entries;
    const QString path = keptPath(video);
    if (note.isEmpty())
        m_entries.remove(path.toCaseFolded());
    else
        m_entries.insert(path.toCaseFolded(), {path, note});
    if (write(error))
        return true;
    m_entries = before;
    return false;
}

QStringList ClipNotes::tags() const
{
    QStringList all;
    for (const auto& entry : m_entries)
        for (const auto& tag : entry.note.tags)
            if (!all.contains(tag, Qt::CaseInsensitive))
                all << tag;
    all.sort(Qt::CaseInsensitive);
    return all;
}

QString ClipNotes::keptPath(const QString& video) const
{
    const QString path = QDir::cleanPath(QFileInfo(video).absoluteFilePath());
    const QString inside = QDir(m_project).relativeFilePath(path);
    return m_project.isEmpty() || inside.startsWith(QLatin1String("..")) ? path : inside;
}

bool ClipNotes::write(QString* error) const
{
    auto keys = m_entries.keys();
    std::sort(keys.begin(), keys.end());
    QJsonArray videos;
    for (const auto& key : keys) {
        const auto& entry = m_entries[key];
        videos.push_back(QJsonObject{{QStringLiteral("path"), entry.path},
                                     {QStringLiteral("comment"), entry.note.comment},
                                     {QStringLiteral("tags"), QJsonArray::fromStringList(entry.note.tags)}});
    }
    QSaveFile file(m_file);
    if (file.open(QIODevice::WriteOnly) &&
        file.write(QJsonDocument(QJsonObject{{QStringLiteral("videos"), videos}}).toJson()) >= 0 && file.commit())
        return true;
    if (error)
        *error = file.errorString();
    return false;
}

}  // namespace aquatrack::application
