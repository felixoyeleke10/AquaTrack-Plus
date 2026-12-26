#pragma once

#include "application/ProjectReport.h"
#include "ui/export/ReportDocument.h"

#include <QString>
#include <QStringList>

#include <functional>

namespace aquatrack::ui {

// The parts a reviewer can leave out or put in another order. The title, the
// headline figures and any warning about them always come first.
enum class ReportPart {
    ToDo,
    Fish,
    Videos,
    Comments,
    Checking,
    Method,
    Activity,
    Pictures,
    Reading,  // how to read the numbers
    FullLog,  // every recorded action, one line each
};
[[nodiscard]] QVector<ReportPart> allReportParts();  // in the usual order

struct ReportContents {
    QVector<ReportPart> parts = allReportParts();  // as they follow each other
    bool charts = true;
    QString title;         // instead of the project's name
    QString introduction;  // the reviewer's own words, under the title
    QImage logo;
    QPageSize::PageSizeId paper = QPageSize::A4;
    bool landscape = false;

    [[nodiscard]] bool has(ReportPart part) const { return parts.contains(part); }
};

struct ReportFormats {
    bool pdf = true;
    bool word = true;
    bool csv = true;
    [[nodiscard]] bool any() const { return pdf || word || csv; }
};

// The report as both the PDF and the Word document say it.
[[nodiscard]] ReportDocument composeReport(const application::ProjectReport& report, const ReportContents& contents);

// The tables of the CSV format, as they are in the files.
struct ReportTable {
    QString file;  // "videos.csv"
    QStringList header;
    QVector<QStringList> rows;
};
[[nodiscard]] QVector<ReportTable> reportTables(const application::ProjectReport& report, const ReportContents& contents);

// Writes them as files that open in Excel, R or pandas. Returns the files
// written; on failure `error` says why and nothing after it is written.
QStringList writeReportTables(const QString& folder, const QVector<ReportTable>& tables, QString* error = nullptr);

struct ReportOutcome {
    QStringList written;  // the files, and the folder of tables
    QStringList errors;
};

// Reads the project and writes the chosen formats as "<name>.pdf",
// "<name>.docx" and "<name> tables/" in `folder`, never over what is there.
// Takes seconds: not for the interface's thread. `step` is told what is
// being done.
[[nodiscard]] ReportOutcome generateReport(const application::ReportRequest& request, const ReportContents& contents,
                                           const ReportFormats& formats, const QString& folder, const QString& name,
                                           const std::function<void(const QString&)>& step = {});

}  // namespace aquatrack::ui
