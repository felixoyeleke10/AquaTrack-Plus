#include "application/ProjectHistory.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>

namespace aquatrack::application {

bool ProjectHistory::record(const QString& action, const QString& media,
                            const QString& detail) const
{
    if (m_path.isEmpty())
        return false;
    QFile file(m_path);
    // Append, so another window or an older version never loses its lines.
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append))
        return false;
    QJsonObject line{{QStringLiteral("at"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
                     {QStringLiteral("who"), m_reviewer},
                     {QStringLiteral("action"), action}};
    if (!media.isEmpty())
        line.insert(QStringLiteral("media"), media);
    if (!detail.isEmpty())
        line.insert(QStringLiteral("detail"), detail);
    const QByteArray bytes = QJsonDocument(line).toJson(QJsonDocument::Compact) + '\n';
    return file.write(bytes) == bytes.size();
}

QVector<HistoryEntry> ProjectHistory::entries(int limit) const
{
    QVector<HistoryEntry> result;
    QFile file(m_path);
    if (m_path.isEmpty() || !file.open(QIODevice::ReadOnly))
        return result;
    while (!file.atEnd()) {
        const auto document = QJsonDocument::fromJson(file.readLine());
        if (!document.isObject())
            continue;
        const auto object = document.object();
        HistoryEntry entry;
        entry.at = QDateTime::fromString(object.value(QStringLiteral("at")).toString(), Qt::ISODateWithMs)
                       .toLocalTime();
        entry.who = object.value(QStringLiteral("who")).toString();
        entry.action = object.value(QStringLiteral("action")).toString();
        entry.media = object.value(QStringLiteral("media")).toString();
        entry.detail = object.value(QStringLiteral("detail")).toString();
        if (entry.at.isValid() && !entry.action.isEmpty())
            result.push_back(std::move(entry));
    }
    std::reverse(result.begin(), result.end());
    if (limit > 0 && result.size() > limit)
        result.resize(limit);
    return result;
}

QString reviewerName(const QString& configured)
{
    const QString name = configured.trimmed();
    if (!name.isEmpty())
        return name;
    const QString account = qEnvironmentVariable("USERNAME", qEnvironmentVariable("USER"));
    return account.isEmpty() ? QStringLiteral("Unknown reviewer") : account;
}

}  // namespace aquatrack::application
