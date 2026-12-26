#pragma once

#include "domain/ScientificTypes.h"

#include <QWidget>

#include <vector>

class QCheckBox;
class QLabel;
class QPushButton;

namespace aquatrack::ui {
class MetricTile;
}

// The last step of the workflow: what is about to leave the application,
// in which format, and where it went. Exports the observations of the
// sequence open in Review.
class ExportPage final : public QWidget {
    Q_OBJECT

public:
    explicit ExportPage(QWidget* parent = nullptr);

    void setObservations(std::vector<aquatrack::domain::Observation> observations,
                         const QString& sourceName);
    void setIncludeUnverified(bool include);
    // Where the save dialogs start: the project's exports/ (CSV) and
    // annotations/ (MOTChallenge gt.txt). Empty when no project is open.
    void setDefaultFolders(const QString& exports, const QString& annotations);

    // The detector and settings behind the observations, in one line; empty
    // when none is recorded.
    void setMethod(const QString& method);

    // The observations an export would write with the current options.
    [[nodiscard]] std::vector<aquatrack::domain::Observation> exportable() const;

    // Asks where to save, then writes the export (also the command bar's).
    enum class Format { Csv, MotChallenge };
    void exportAs(Format format);

signals:
    // The reviewer changed the option; the window persists it to settings.
    void includeUnverifiedChanged(bool include);
    void reviewRequested();
    void reportRequested();
    // A file was written: what it was, how many observations, and where.
    void exported(QString what, qint64 rows, QString path);

private:
    void refresh();

    std::vector<aquatrack::domain::Observation> m_observations;
    QString m_sourceName;

    QLabel* m_source = nullptr;
    QWidget* m_emptyState = nullptr;
    QWidget* m_content = nullptr;
    aquatrack::ui::MetricTile* m_rows = nullptr;
    aquatrack::ui::MetricTile* m_tracks = nullptr;
    aquatrack::ui::MetricTile* m_verified = nullptr;
    aquatrack::ui::MetricTile* m_frames = nullptr;
    QCheckBox* m_includeUnverified = nullptr;
    QPushButton* m_csv = nullptr;
    QPushButton* m_mot = nullptr;
    QPushButton* m_report = nullptr;
    QLabel* m_method = nullptr;
    QLabel* m_result = nullptr;
    QPushButton* m_reveal = nullptr;
    QString m_lastExport;
    QString m_exportsFolder;
    QString m_annotationsFolder;
};
