#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>

namespace aquatrack::ui {

// A small .zip in memory, enough for an Office document: a handful of files,
// deflated, well under 4 GB.
class ZipWriter {
public:
    void add(const QString& name, const QByteArray& contents);
    // The whole archive. Nothing can be added after this.
    [[nodiscard]] QByteArray finish();

private:
    QDateTime m_at = QDateTime::currentDateTime();
    QByteArray m_files;
    QByteArray m_directory;
    int m_count = 0;
};

}  // namespace aquatrack::ui
