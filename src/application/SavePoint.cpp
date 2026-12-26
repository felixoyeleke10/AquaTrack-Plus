#include "application/SavePoint.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <filesystem>

namespace aquatrack::application {

namespace {

QString folderOf(const QString& store)
{
    return QFileInfo(store).dir().filePath(QStringLiteral(".aquatrack"));
}

}  // namespace

QString SavePoint::keptPath() const { return folderOf(m_store) + QStringLiteral("/last_saved.json"); }
QString SavePoint::discardedPath() const { return folderOf(m_store) + QStringLiteral("/discarded.json"); }

void SavePoint::open(const QString& store)
{
    m_store = store;
    // Left by a crash: the edits written before it are kept, not taken back.
    commit();
}

bool SavePoint::keep()
{
    if (m_pending)
        return true;
    if (m_store.isEmpty())
        return false;
    m_wasThere = QFile::exists(m_store);
    if (m_wasThere) {
        QDir().mkpath(folderOf(m_store));
        QFile::remove(keptPath());
        // The store is always replaced by a new file, never written into, so a
        // second name for the old one keeps it as it is, without a copy.
        std::error_code failed;
        std::filesystem::create_hard_link(m_store.toStdWString(), keptPath().toStdWString(), failed);
        if (failed && !QFile::copy(m_store, keptPath()))
            return false;
    }
    m_since = QDateTime::currentDateTime();
    m_pending = true;
    return true;
}

void SavePoint::commit()
{
    m_pending = false;
    if (!m_store.isEmpty())
        QFile::remove(keptPath());
}

bool SavePoint::restore(QString* error)
{
    if (!m_pending)
        return true;
    const auto fail = [error](const QString& why) {
        if (error)
            *error = why;
        return false;
    };
    if (m_wasThere && !QFile::exists(keptPath()))
        return fail(QStringLiteral("The annotations as last saved are no longer there."));
    QDir().mkpath(folderOf(m_store));
    QFile::remove(discardedPath());
    QFile current(m_store);
    if (current.exists() && !current.rename(discardedPath()))
        return fail(current.errorString());
    if (m_wasThere) {
        QFile kept(keptPath());
        if (!kept.rename(m_store)) {
            QFile::rename(discardedPath(), m_store);
            return fail(kept.errorString());
        }
    }
    m_pending = false;
    return true;
}

}  // namespace aquatrack::application
