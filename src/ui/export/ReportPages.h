#pragma once

#include "ui/export/ReportDocument.h"

#include <QPageLayout>
#include <QPointF>
#include <QSizeF>
#include <QVector>

#include <memory>

class QPainter;
class QPrinter;
class QTextDocument;
class QThread;

namespace aquatrack::ui {

// A report laid out on paper. The PDF, the preview and the printer all draw
// these pages, so what is on screen is what comes out.
//
// Laying out a long report takes a moment and can be done on any thread; hand
// it over with moveTo() before drawing on another.
class ReportPages {
public:
    explicit ReportPages(const ReportDocument& report);
    ~ReportPages();

    struct Heading {
        int part = -1;  // the ReportPart it opens
        int page = 0;
        double y = 0.0;  // from the top of the sheet
    };

    [[nodiscard]] int count() const { return m_count; }
    [[nodiscard]] QSizeF sheet() const { return m_sheet; }  // with its margins, at 96 dpi
    [[nodiscard]] const QVector<Heading>& headings() const { return m_headings; }
    [[nodiscard]] QPageLayout layout() const { return m_layout; }

    // Draws one page, footer included. The painter's origin is the corner of
    // the sheet and its unit is 1/96 inch; the paper itself is not painted.
    void paint(QPainter& painter, int page) const;
    void moveTo(QThread* thread);

private:
    std::unique_ptr<QTextDocument> m_text;
    QPageLayout m_layout;
    QSizeF m_sheet;
    QPointF m_corner;  // where the printed area starts
    QSizeF m_page;     // the text on each page
    QString m_footer;
    QVector<Heading> m_headings;
    int m_count = 0;
};

// Prints the pages the printer was asked for, shrunk to fit when it holds
// smaller paper. False when it could not start or was cancelled.
bool printPages(const ReportPages& pages, QPrinter& printer);

}  // namespace aquatrack::ui
