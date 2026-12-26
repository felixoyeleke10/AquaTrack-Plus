#include "ui/export/ReportPages.h"

#include <QAbstractTextDocumentLayout>
#include <QPainter>
#include <QPdfWriter>
#include <QPrinter>
#include <QSaveFile>
#include <QSet>
#include <QTextBlock>
#include <QTextDocument>
#include <QThread>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <utility>

namespace aquatrack::ui {
namespace {

// Paper is white whatever the app's theme, so the report has its own colours.
const QColor kInk(0x1b, 0x22, 0x2c);
const QColor kQuiet(0x5b, 0x67, 0x76);
constexpr double kDpi = 300.0;
constexpr double kFooter = 34.0;
const QString kGap = QStringLiteral("<p style=\"margin: 0; font-size: 7px;\">&nbsp;</p>");

QString escaped(const QString& text)
{
    return text.toHtmlEscaped().replace(QLatin1Char('\n'), QLatin1String("<br>"));
}

QString tableOf(const ReportBlock& block)
{
    double whole = 0;
    for (const auto& column : block.columns)
        whole += column.share;
    QString html = QStringLiteral("<table width=\"100%\" cellpadding=\"5\" cellspacing=\"0\" "
                                  "style=\"border-collapse: collapse;\"><thead><tr>");
    const auto cell = [&](const char* tag, int at, const QString& inside) {
        const auto& column = block.columns.at(at);
        return QStringLiteral("<%1 width=\"%2%\" align=\"%3\">%4</%1>")
            .arg(QLatin1String(tag), QString::number(std::lround(column.share * 100 / whole)),
                 column.right ? QStringLiteral("right") : QStringLiteral("left"), inside);
    };
    for (int at = 0; at < block.columns.size(); ++at)
        html += cell("th", at, escaped(block.columns.at(at).title));
    html += QStringLiteral("</tr></thead>");
    for (const auto& row : block.rows) {
        html += QStringLiteral("<tr>");
        for (int at = 0; at < block.columns.size(); ++at) {
            const auto value = row.value(at);
            html += cell("td", at, value.bold ? QStringLiteral("<b>%1</b>").arg(escaped(value.text))
                                              : escaped(value.text));
        }
        html += QStringLiteral("</tr>");
    }
    return html + QStringLiteral("</table>");
}

QString pictureName(int index) { return QStringLiteral("report://picture/%1").arg(index); }

// `onNewPage`: headings, by their place among the headings, that open a page.
QString htmlOf(const ReportDocument& document, const QSizeF& page, const QSet<int>& onNewPage = {})
{
    int headings = 0;
    using Kind = ReportBlock::Kind;
    QString html = QStringLiteral(
                       "<html><head><style>"
                       "body { font-family: 'Segoe UI', sans-serif; font-size: 13px; color: %1; }"
                       "h1 { font-size: 26px; font-weight: 600; margin: 2px 0 2px 0; }"
                       "h2 { font-size: 17px; font-weight: 600; margin: 24px 0 6px 0; color: #2458b4; }"
                       "h3 { font-size: 13px; font-weight: 600; margin: 16px 0 4px 0; }"
                       "p { margin: 4px 0 8px 0; }"
                       "ul { margin: 2px 0 6px 0; -qt-list-indent: 1; } li { margin: 0 0 3px 0; }"
                       "th { color: %2; font-size: 11px; font-weight: 600; border-bottom: 1px solid #aab4c2; }"
                       "td { font-size: 12px; border-bottom: 1px solid #e3e8ee; }"
                       ".quiet { color: %2; } .figure { font-size: 24px; font-weight: 600; }"
                       "</style></head><body>")
                       .arg(kInk.name(), kQuiet.name());
    for (int index = 0; index < document.blocks.size(); ++index) {
        const auto& block = document.blocks.at(index);
        const QString text = escaped(block.text);
        switch (block.kind) {
        case Kind::Eyebrow:
        case Kind::Subtitle:
        case Kind::Note:
            html += QStringLiteral("<p class=\"quiet\">%1</p>").arg(text);
            break;
        case Kind::Title:
            html += QStringLiteral("<h1>%1</h1>").arg(text);
            break;
        case Kind::Heading:
            html += QStringLiteral("<h%1%2>").arg(block.level + 1).arg(
                        onNewPage.contains(headings++) ? QStringLiteral(" style=\"page-break-before: always;\"") : QString()) +
                    text + QStringLiteral("</h%1>").arg(block.level + 1);
            break;
        case Kind::Paragraph:
            html += QStringLiteral("<p>%1</p>").arg(text);
            break;
        case Kind::Warning:
            html += kGap + QStringLiteral("<table width=\"100%\" cellpadding=\"8\" cellspacing=\"0\" bgcolor=\"#fff6e0\"><tr>"
                                   "<td style=\"border: none;\">%1</td></tr></table>").arg(text);
            break;
        case Kind::Bullet: {
            const auto bullet = [&](int at) {
                return at >= 0 && at < document.blocks.size() && document.blocks.at(at).kind == Kind::Bullet;
            };
            html += (bullet(index - 1) ? QString() : QStringLiteral("<ul>")) + QStringLiteral("<li>%1</li>").arg(text) +
                    (bullet(index + 1) ? QString() : QStringLiteral("</ul>"));
            break;
        }
        case Kind::Figures:
            html += kGap + QStringLiteral("<table width=\"100%\" cellpadding=\"8\" cellspacing=\"0\" bgcolor=\"#f3f6fa\"><tr>");
            for (const auto& [name, value] : block.figures)
                html += QStringLiteral("<td width=\"%1%\" style=\"border: none;\"><span class=\"quiet\">%2</span><br>"
                                       "<span class=\"figure\">%3</span></td>")
                            .arg(100 / std::max<qsizetype>(1, block.figures.size()))
                            .arg(escaped(name), escaped(value));
            html += QStringLiteral("</tr></table>");
            break;
        case Kind::Table:
            html += tableOf(block);
            break;
        case Kind::Facts:
            html += QStringLiteral("<table width=\"100%\" cellpadding=\"4\" cellspacing=\"0\">");
            for (const auto& row : block.rows)
                html += QStringLiteral("<tr><td width=\"32%\" class=\"quiet\" style=\"border: none;\">%1</td>"
                                       "<td style=\"border: none;\">%2</td></tr>")
                            .arg(escaped(row.value(0).text), escaped(row.value(1).text));
            html += QStringLiteral("</table>");
            break;
        case Kind::Picture: {
            // Never taller than fits under its heading on one page.
            const double shape = double(block.picture.height()) / std::max(1, block.picture.width());
            const double width = std::floor(std::min(page.width() * block.width, page.height() * 0.8 / std::max(shape, 0.001)));
            html += QStringLiteral("<p><img src=\"%1\" width=\"%2\" height=\"%3\"></p>")
                        .arg(pictureName(index))
                        .arg(int(width))
                        .arg(int(width * shape));
            break;
        }
        case Kind::PageBreak:
            html += QStringLiteral("<p style=\"page-break-after: always; font-size: 1px; margin: 0;\"></p>");
            break;
        }
    }
    return html + QStringLiteral("</body></html>");
}

// No heading alone at the foot of a page: it goes over with what follows,
// and a line between a heading and a picture goes with them.
// True when something had to move.
bool moveLooseHeadings(QTextDocument& document, double pageHeight)
{
    bool moved = false;
    const auto* layout = document.documentLayout();
    const auto isHeading = [](const QTextBlock& block) { return block.blockFormat().headingLevel() >= 2; };
    const auto isPicture = [](const QTextBlock& block) {
        return block.isValid() && block.text().contains(QChar::ObjectReplacementCharacter);
    };
    bool opened = false;  // by the heading just before
    for (auto block = document.begin(); block.isValid(); block = block.next()) {
        if (!isHeading(block)) {
            opened = false;
            continue;
        }
        if (std::exchange(opened, true))
            continue;
        auto follows = block.next();
        while (follows.isValid() && isHeading(follows))
            follows = follows.next();
        if (!follows.isValid())
            break;
        if (isPicture(follows.next()) && layout->blockBoundingRect(follows).height() < 60)
            follows = follows.next();
        const auto below = layout->blockBoundingRect(follows);
        // A picture needs to fit whole, text only its first lines.
        const double needed = below.top() + (isPicture(follows) ? below.height() : std::min(below.height(), 80.0) + 40);
        const double top = layout->blockBoundingRect(block).top();
        if (std::floor(top / pageHeight) == std::floor(needed / pageHeight))
            continue;
        QTextCursor cursor(block);
        auto format = block.blockFormat();
        if (format.pageBreakPolicy() & QTextFormat::PageBreak_AlwaysBefore)
            continue;  // already at the top of a page
        format.setPageBreakPolicy(QTextFormat::PageBreak_AlwaysBefore);
        cursor.setBlockFormat(format);
        moved = true;
    }
    return moved;
}

void keepHeadingsWithText(QTextDocument& document, double pageHeight)
{
    // Moving one can leave another loose, further on.
    for (int pass = 0; pass < 4 && moveLooseHeadings(document, pageHeight); ++pass)
        document.markContentsDirty(0, document.characterCount());
}

}  // namespace

ReportPages::ReportPages(const ReportDocument& report)
    : m_text(std::make_unique<QTextDocument>()),
      m_layout(QPageSize(report.paper), report.landscape ? QPageLayout::Landscape : QPageLayout::Portrait,
               QMarginsF(18, 16, 18, 16), QPageLayout::Millimeter),
      m_footer(report.footer)
{
    // Laid out at 96 dpi, so sizes match the style sheet, and scaled to
    // whatever draws it.
    const double scale = 96.0 / 72.0;
    m_sheet = m_layout.fullRect(QPageLayout::Point).size() * scale;
    const auto printed = m_layout.paintRect(QPageLayout::Point);
    m_corner = printed.topLeft() * scale;
    m_page = QSizeF(printed.width() * scale, printed.height() * scale - kFooter);

    m_text->setUndoRedoEnabled(false);
    // The same spacing at every size: not fitted to the pixels of one screen.
    m_text->setUseDesignMetrics(true);
    QFont font(QStringLiteral("Segoe UI"));
    font.setHintingPreference(QFont::PreferNoHinting);
    m_text->setDefaultFont(font);
    m_text->setDocumentMargin(0);
    for (int index = 0; index < report.blocks.size(); ++index)
        if (report.blocks.at(index).kind == ReportBlock::Kind::Picture)
            m_text->addResource(QTextDocument::ImageResource, QUrl(pictureName(index)), report.blocks.at(index).picture);
    m_text->setPageSize(m_page);
    // The page breaks are found first and then written into a report laid out
    // in one go: Qt lays out every page again for each change, and after one
    // leaves out text that follows a table running over a page. A long log at
    // the end does not decide any of them.
    auto outline = report;
    for (auto block = outline.blocks.rbegin(); block != outline.blocks.rend() && block->kind != ReportBlock::Kind::Heading; ++block)
        if (block->rows.size() > 100)
            block->rows.resize(100);
    m_text->setHtml(htmlOf(outline, m_page));
    keepHeadingsWithText(*m_text, m_page.height());
    QSet<int> onNewPage;
    int heading = 0;
    for (auto block = m_text->begin(); block.isValid(); block = block.next()) {
        if (block.blockFormat().headingLevel() < 2)
            continue;
        if (block.blockFormat().pageBreakPolicy() & QTextFormat::PageBreak_AlwaysBefore)
            onNewPage.insert(heading);
        ++heading;
    }
    m_text->setHtml(htmlOf(report, m_page, onNewPage));
    m_count = m_text->pageCount();

    QVector<int> parts;
    for (const auto& block : report.blocks)
        if (block.kind == ReportBlock::Kind::Heading)
            parts << block.part;
    qsizetype at = 0;
    for (auto block = m_text->begin(); block.isValid() && at < parts.size(); block = block.next()) {
        if (block.blockFormat().headingLevel() < 2)
            continue;
        if (parts.at(at) >= 0) {
            const double y = m_text->documentLayout()->blockBoundingRect(block).top();
            const int page = int(y / m_page.height());
            m_headings.push_back({parts.at(at), page, y - page * m_page.height() + m_corner.y()});
        }
        ++at;
    }
}

ReportPages::~ReportPages() = default;

void ReportPages::moveTo(QThread* thread) { m_text->moveToThread(thread); }

void ReportPages::paint(QPainter& painter, int page) const
{
    painter.save();
    painter.translate(m_corner);
    painter.save();
    painter.translate(0, -page * m_page.height());
    const QRectF part(0, page * m_page.height(), m_page.width(), m_page.height());
    painter.setClipRect(part, Qt::IntersectClip);
    QAbstractTextDocumentLayout::PaintContext context;
    context.clip = part;
    context.palette.setColor(QPalette::Text, kInk);
    m_text->documentLayout()->draw(&painter, context);
    painter.restore();
    QFont small(QStringLiteral("Segoe UI"));
    small.setHintingPreference(QFont::PreferNoHinting);
    small.setPixelSize(10);
    painter.setFont(small);
    painter.setPen(kQuiet);
    const QRectF footer(0, m_page.height() + kFooter - 16, m_page.width(), 16);
    const QString number = QStringLiteral("Page %1 of %2").arg(page + 1).arg(m_count);
    const QFontMetricsF metrics(small);
    painter.drawText(footer, Qt::AlignLeft | Qt::AlignVCenter,
                     metrics.elidedText(m_footer, Qt::ElideMiddle, m_page.width() - metrics.horizontalAdvance(number) - 24));
    painter.drawText(footer, Qt::AlignRight | Qt::AlignVCenter, number);
    painter.restore();
}

bool writePdf(const QString& path, const ReportDocument& report, QString* error)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error)
            *error = file.errorString();
        return false;
    }
    const ReportPages pages(report);
    QPdfWriter writer(&file);
    writer.setResolution(int(kDpi));
    writer.setPageLayout(pages.layout());
    writer.setTitle(report.title);
    writer.setCreator(QStringLiteral("AquaTrack+"));

    QPainter painter(&writer);
    if (!painter.isActive()) {
        if (error)
            *error = QStringLiteral("The PDF could not be started");
        return false;
    }
    // The painter starts at the printed area; the pages at the sheet.
    painter.translate(-pages.layout().paintRectPixels(int(kDpi)).topLeft());
    painter.scale(kDpi / 96.0, kDpi / 96.0);
    for (int page = 0; page < pages.count(); ++page) {
        if (page > 0)
            writer.newPage();
        pages.paint(painter, page);
    }
    painter.end();
    if (!file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}

bool printPages(const ReportPages& pages, QPrinter& printer)
{
    printer.setFullPage(true);
    int first = 1;
    int last = pages.count();
    if (printer.printRange() == QPrinter::PageRange && printer.fromPage() > 0) {
        first = std::clamp(printer.fromPage(), 1, last);
        last = std::clamp(printer.toPage(), first, last);
    }
    QPainter painter;
    if (!painter.begin(&printer))
        return false;
    const QSizeF paper = printer.pageLayout().fullRect(QPageLayout::Point).size() * 96.0 / 72.0;
    const double fit = std::min({1.0, paper.width() / pages.sheet().width(), paper.height() / pages.sheet().height()});
    const double scale = printer.resolution() / 96.0 * fit;
    painter.scale(scale, scale);
    // Middle of larger or differently shaped paper.
    painter.translate((paper.width() / fit - pages.sheet().width()) / 2, (paper.height() / fit - pages.sheet().height()) / 2);
    const int copies = printer.supportsMultipleCopies() ? 1 : std::max(1, printer.copyCount());
    const bool backwards = printer.pageOrder() == QPrinter::LastPageFirst;
    bool started = false;
    for (int copy = 0; copy < copies; ++copy)
        for (int at = 0; at <= last - first; ++at) {
            if (started && !printer.newPage())
                return false;
            started = true;
            pages.paint(painter, (backwards ? last - at : first + at) - 1);
        }
    return painter.end() && printer.printerState() != QPrinter::Aborted && printer.printerState() != QPrinter::Error;
}

}  // namespace aquatrack::ui
