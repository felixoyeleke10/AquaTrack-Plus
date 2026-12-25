#pragma once

#include "application/ProjectHistory.h"
#include "data/observations/JsonObservationRepository.h"
#include "domain/ScientificTypes.h"

#include <QString>
#include <QVector>

#include <set>
#include <vector>

namespace aquatrack::ui {

// What a survey report is written from.
struct ReportData {
    QString organisation;  // from Settings; empty: only AquaTrack+ is named
    QString preparedBy;
    QString project;
    QString media;
    int frames = 0;
    qint64 durationMs = 0;
    data::DetectorRun run;  // empty model name: the boxes did not come from one
    std::vector<domain::Observation> observations;
    std::set<std::int64_t> completeFrames;
    QVector<application::HistoryEntry> history;  // of this media, newest first
};

// The report as HTML (the chart is the image "report://activity").
[[nodiscard]] QString surveyReportHtml(const ReportData& data);
// An A4 PDF: results, how they were made, how much a person checked, and by
// whom. False, with the reason, if the file could not be written.
bool writeSurveyReport(const QString& path, const ReportData& data, QString* error = nullptr);

// "Model X (id) · BoT-SORT · threshold 0.25 · run 3 Mar 2026": the settings
// behind a count, in one line.
[[nodiscard]] QString methodLine(const data::DetectorRun& run);

}  // namespace aquatrack::ui
