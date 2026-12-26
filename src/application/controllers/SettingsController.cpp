#include "application/controllers/SettingsController.h"
#include <QDir>
#include <algorithm>
#include <QFileInfo>
namespace aquatrack::application {
SettingsController::SettingsController(QString path, QObject *parent)
    : QObject(parent), m_path(std::move(path)) {}
bool SettingsController::load(QString *error) {
  if (!QFileInfo::exists(m_path)) {
    emit settingsChanged();
    return true;
  }
  system::settings::AquaTrackSettings candidate;
  if (!m_store.load(m_path, candidate, error))
    return false;
  m_settings = std::move(candidate);
  emit settingsChanged();
  return true;
}
bool SettingsController::save(const system::settings::AquaTrackSettings &value,
                              QString *error) {
  const QFileInfo destination(m_path);
  if (!QDir().mkpath(destination.absolutePath())) {
    if (error)
      *error = QStringLiteral("Could not create settings directory: %1")
                   .arg(destination.absolutePath());
    return false;
  }
  if (!m_store.save(m_path, value, error))
    return false;
  m_settings = value;
  emit settingsChanged();
  return true;
}
void SettingsController::rememberRecentProject(const QString &path) {
  if (path.isEmpty())
    return;
  const auto entry = QDir::cleanPath(QFileInfo(path).absoluteFilePath()).toStdString();
  auto updated = m_settings;
  auto &recent = updated.storage.recentProjects;
  // Windows paths differ in letter case without being different files.
  recent.erase(std::remove_if(recent.begin(), recent.end(),
                              [&entry](const std::string &item) {
#ifdef Q_OS_WIN
                                return QString::fromStdString(item).compare(
                                           QString::fromStdString(entry), Qt::CaseInsensitive) == 0;
#else
                                return item == entry;
#endif
                              }),
               recent.end());
  recent.insert(recent.begin(), entry);
  if (recent.size() > system::settings::MaxRecentProjects)
    recent.resize(system::settings::MaxRecentProjects);
  save(updated);
}

namespace {
std::string normalizedProjectPath(const QString &path) {
  return QDir::cleanPath(QFileInfo(path).absoluteFilePath()).toStdString();
}
} // namespace

bool SettingsController::forgetRecentProject(const QString &path) {
  auto updated = m_settings;
  auto &recent = updated.storage.recentProjects;
  const auto entry = normalizedProjectPath(path);
  const auto before = recent.size();
  recent.erase(std::remove_if(recent.begin(), recent.end(),
                              [&entry](const std::string &item) {
                                return item == entry ||
                                       normalizedProjectPath(
                                           QString::fromStdString(item)) == entry;
                              }),
               recent.end());
  if (recent.size() == before)
    return false;
  return save(updated);
}

int SettingsController::forgetMissingRecentProjects() {
  auto updated = m_settings;
  auto &recent = updated.storage.recentProjects;
  const auto before = recent.size();
  recent.erase(std::remove_if(recent.begin(), recent.end(),
                              [](const std::string &item) {
                                return !QFileInfo::exists(
                                    QString::fromStdString(item));
                              }),
               recent.end());
  const int removed = int(before - recent.size());
  if (removed > 0 && !save(updated))
    return 0;
  return removed;
}

namespace {
bool isInside(const QString &path, const QString &folder) {
  const auto real = [](const QString &item) {
    const QFileInfo info(item);
    const QString known = info.canonicalFilePath();
    return known.isEmpty() ? QDir::cleanPath(info.absoluteFilePath()) : known;
  };
  return !folder.isEmpty() &&
         real(path).startsWith(real(folder) + QLatin1Char('/'), Qt::CaseInsensitive);
}
} // namespace

QString permanentCopyOf(const QString &project, const QStringList &projects,
                        const QString &temporaryFolder) {
  if (!isInside(project, temporaryFolder))
    return {};
  const QString name = QFileInfo(project).fileName();
  for (const QString &other : projects)
    if (QFileInfo(other).fileName().compare(name, Qt::CaseInsensitive) == 0 &&
        QFileInfo::exists(other) && !isInside(other, temporaryFolder))
      return other;
  return {};
}

QStringList withoutTemporaryCopies(const QStringList &projects, const QString &temporaryFolder) {
  QStringList kept;
  for (const QString &project : projects)
    if (permanentCopyOf(project, projects, temporaryFolder).isEmpty())
      kept << project;
  return kept;
}

} // namespace aquatrack::application
