#pragma once

#include <QImage>
#include <QPageSize>
#include <QPair>
#include <QString>
#include <QVector>

namespace aquatrack::ui {

// A report before it is a file: the PDF and the Word document are both
// written from this, so they say the same thing.
struct ReportColumn {
    QString title;
    double share = 1.0;  // of the table's width, relative to the others
    bool right = false;  // for numbers
};

struct ReportCell {
    ReportCell(const QString& words = {}, bool strong = false) : text(words), bold(strong) {}
    QString text;  // plain, may have several lines
    bool bold = false;
};
using ReportRow = QVector<ReportCell>;

struct ReportBlock {
    enum class Kind {
        Eyebrow,    // the small line above the title
        Title,
        Subtitle,
        Heading,    // level 1 or 2
        Paragraph,
        Note,       // a quieter paragraph
        Warning,    // a paragraph that must not be missed
        Bullet,
        Figures,    // the headline numbers, side by side: (name, value)
        Table,
        Facts,      // name and value, no header: rows of two cells
        Picture,
        PageBreak,
    };
    Kind kind = Kind::Paragraph;
    QString text;  // for a picture: what it shows, for people who cannot see it
    int level = 1;
    int part = -1;  // of a heading that opens a part: its ReportPart
    QVector<QPair<QString, QString>> figures;
    QVector<ReportColumn> columns;
    QVector<ReportRow> rows;
    QImage picture;
    double width = 1.0;  // of the page, for a picture
};

struct ReportDocument {
    QString title;   // the file's own title
    QString footer;  // left of the page number
    QString author;
    QPageSize::PageSizeId paper = QPageSize::A4;
    bool landscape = false;
    QVector<ReportBlock> blocks;
};

// Each writes one file, whole or not at all. False with the reason when it
// could not.
bool writePdf(const QString& path, const ReportDocument& document, QString* error = nullptr);
bool writeWord(const QString& path, const ReportDocument& document, QString* error = nullptr);

}  // namespace aquatrack::ui
