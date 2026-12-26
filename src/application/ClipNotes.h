#pragma once

#include <QHash>
#include <QString>
#include <QStringList>

namespace aquatrack::application {

// What a reviewer wrote about one video.
struct ClipNote {
    QString comment;
    QStringList tags;

    [[nodiscard]] bool isEmpty() const { return comment.isEmpty() && tags.isEmpty(); }
    bool operator==(const ClipNote&) const = default;
};

// Comments and tags on the project's videos, kept beside the annotations.
// They belong to the video file, so a clip has the same ones in every
// sequence it is part of. Files inside the project are kept relative to it:
// the project folder can be moved.
class ClipNotes {
public:
    // Reads what is kept in `file`; `project` is the project's folder. False
    // when there is a file that cannot be read: it is then left alone, and
    // set() refuses rather than write over it.
    bool open(const QString& file, const QString& project, QString* error = nullptr);
    [[nodiscard]] bool isOpen() const { return !m_file.isEmpty(); }

    [[nodiscard]] ClipNote note(const QString& video) const;
    // Kept on disk at once; when that fails nothing changes. An empty note
    // removes what was there.
    bool set(const QString& video, ClipNote note, QString* error = nullptr);
    // Every tag in use, in alphabetical order.
    [[nodiscard]] QStringList tags() const;

private:
    struct Entry {
        QString path;
        ClipNote note;
    };
    [[nodiscard]] QString keptPath(const QString& video) const;
    bool write(QString* error) const;

    QString m_file;
    QString m_project;
    QString m_unreadable;  // why, when the file could not be read
    QHash<QString, Entry> m_entries;  // by path, upper and lower case alike
};

}  // namespace aquatrack::application
