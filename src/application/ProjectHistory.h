#pragma once

#include <QDateTime>
#include <QString>
#include <QVector>

namespace aquatrack::application {

// One line of a project's history: who did what, when, to which media.
struct HistoryEntry {
    QDateTime at;
    QString who;
    QString action;  // short, e.g. "Tracks accepted"
    QString media;   // the video or sequence, empty for the project itself
    QString detail;
};

// The project's audit trail: history.jsonl beside the .aqp, one JSON object
// per line, only ever added to. An undo is another line, not a removal, so
// the file says what happened rather than what was kept.
class ProjectHistory final {
public:
    // Empty path: no project is open and nothing is recorded.
    void setFile(const QString& path) { m_path = path; }
    [[nodiscard]] const QString& file() const { return m_path; }
    void setReviewer(const QString& name) { m_reviewer = name; }
    [[nodiscard]] const QString& reviewer() const { return m_reviewer; }

    // False if the line could not be written; the caller's work stands.
    bool record(const QString& action, const QString& media, const QString& detail) const;
    // Newest first. Lines that cannot be read are skipped, not fatal.
    [[nodiscard]] QVector<HistoryEntry> entries(int limit = 5000) const;

private:
    QString m_path;
    QString m_reviewer;
};

// The name to put on verdicts: the one in Settings, else the Windows account.
[[nodiscard]] QString reviewerName(const QString& configured);

}  // namespace aquatrack::application
