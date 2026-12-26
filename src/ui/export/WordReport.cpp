#include "ui/export/ReportDocument.h"
#include "ui/export/ZipWriter.h"

#include <QBuffer>
#include <QDateTime>
#include <QSaveFile>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

// Office Open XML, written directly: the parts Word needs and no more. Sizes
// are in twentieths of a point (dxa), pictures in EMU (36,000 to a mm).
namespace aquatrack::ui {
namespace {

constexpr int kMargin = 1021;  // 18 mm
constexpr qint64 kEmuPerDxa = 635;

struct Paper {
    int width = 0;
    int height = 0;
    [[nodiscard]] int text() const { return width - 2 * kMargin; }
};

Paper paperOf(const ReportDocument& report)
{
    const auto points = QPageSize::size(report.paper, QPageSize::Point);
    Paper paper{int(std::lround(points.width() * 20)), int(std::lround(points.height() * 20))};
    if (report.landscape)
        std::swap(paper.width, paper.height);
    return paper;
}

const QString kXml = QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n");
const QString kMain = QStringLiteral("xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" "
                                     "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"");
const QString kOffice = QStringLiteral("http://schemas.openxmlformats.org/officeDocument/2006/relationships");

// What a person typed can hold characters XML does not allow at all; one of
// them and Word refuses the whole file.
QString safe(const QString& text)
{
    QString kept;
    kept.reserve(text.size());
    for (qsizetype at = 0; at < text.size(); ++at) {
        const QChar letter = text.at(at);
        if (letter.isHighSurrogate() && at + 1 < text.size() && text.at(at + 1).isLowSurrogate()) {
            kept += letter;
            kept += text.at(++at);
        } else if (!letter.isSurrogate() && letter != QChar(0xFFFE) && letter != QChar(0xFFFF) &&
                   (letter >= QLatin1Char(' ') || letter == QLatin1Char('\t') || letter == QLatin1Char('\n'))) {
            kept += letter;
        }
    }
    return kept.toHtmlEscaped();
}

QString run(const QString& text, const QString& properties = {})
{
    QString inside;
    const auto lines = text.split(QLatin1Char('\n'));
    for (qsizetype at = 0; at < lines.size(); ++at) {
        if (at > 0)
            inside += QStringLiteral("<w:br/>");
        inside += QStringLiteral("<w:t xml:space=\"preserve\">") + safe(lines.at(at)) + QStringLiteral("</w:t>");
    }
    return QStringLiteral("<w:r>") + (properties.isEmpty() ? QString() : QStringLiteral("<w:rPr>") + properties +
                                                                              QStringLiteral("</w:rPr>")) +
           inside + QStringLiteral("</w:r>");
}

QString paragraph(const QString& style, const QString& runs, const QString& properties = {})
{
    return QStringLiteral("<w:p><w:pPr><w:pStyle w:val=\"") + style + QStringLiteral("\"/>") + properties +
           QStringLiteral("</w:pPr>") + runs + QStringLiteral("</w:p>");
}

QVector<int> widthsOf(const QVector<double>& shares, int room)
{
    double whole = 0;
    for (const double share : shares)
        whole += share;
    QVector<int> widths;
    int left = room;
    for (const double share : shares) {
        widths << int(std::floor(room * share / whole));
        left -= widths.last();
    }
    if (!widths.isEmpty())
        widths.last() += left;
    return widths;
}

QString tableStart(const QVector<int>& widths, const QString& borders)
{
    QString xml = QStringLiteral("<w:tbl><w:tblPr><w:tblW w:w=\"%1\" w:type=\"dxa\"/>%2<w:tblLayout w:type=\"fixed\"/>"
                                 "<w:tblCellMar><w:left w:w=\"80\" w:type=\"dxa\"/><w:right w:w=\"80\" w:type=\"dxa\"/>"
                                 "</w:tblCellMar></w:tblPr><w:tblGrid>")
                      .arg(std::accumulate(widths.cbegin(), widths.cend(), 0))
                      .arg(borders);
    for (const int width : widths)
        xml += QStringLiteral("<w:gridCol w:w=\"%1\"/>").arg(width);
    return xml + QStringLiteral("</w:tblGrid>");
}

QString cell(int width, const QString& contents, const QString& shade = {})
{
    return QStringLiteral("<w:tc><w:tcPr><w:tcW w:w=\"%1\" w:type=\"dxa\"/>").arg(width) +
           (shade.isEmpty() ? QString()
                            : QStringLiteral("<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%1\"/>").arg(shade)) +
           QStringLiteral("</w:tcPr>") + contents + QStringLiteral("</w:tc>");
}

// Word joins two tables with nothing between them.
const QString kAfterTable = QStringLiteral("<w:p><w:pPr><w:pStyle w:val=\"Gap\"/></w:pPr></w:p>");

QString dataTable(const ReportBlock& block, int room)
{
    QVector<double> shares;
    for (const auto& column : block.columns)
        shares << column.share;
    const auto widths = widthsOf(shares, room);
    QString xml = tableStart(widths, QStringLiteral("<w:tblBorders><w:bottom w:val=\"single\" w:sz=\"4\" w:space=\"0\" "
                                                    "w:color=\"E3E8EE\"/><w:insideH w:val=\"single\" w:sz=\"4\" "
                                                    "w:space=\"0\" w:color=\"E3E8EE\"/></w:tblBorders>"));
    const QString right = QStringLiteral("<w:jc w:val=\"right\"/>");
    xml += QStringLiteral("<w:tr><w:trPr><w:cantSplit/><w:tblHeader/></w:trPr>");
    for (int at = 0; at < block.columns.size(); ++at)
        xml += cell(widths.at(at), paragraph(QStringLiteral("TableHead"), run(block.columns.at(at).title),
                                             block.columns.at(at).right ? right : QString()));
    xml += QStringLiteral("</w:tr>");
    for (const auto& row : block.rows) {
        xml += QStringLiteral("<w:tr><w:trPr><w:cantSplit/></w:trPr>");
        for (int at = 0; at < block.columns.size(); ++at) {
            const auto value = row.value(at);
            xml += cell(widths.at(at),
                        paragraph(QStringLiteral("TableText"),
                                  run(value.text, value.bold ? QStringLiteral("<w:b/>") : QString()),
                                  block.columns.at(at).right ? right : QString()));
        }
        xml += QStringLiteral("</w:tr>");
    }
    return xml + QStringLiteral("</w:tbl>") + kAfterTable;
}

QString factsTable(const ReportBlock& block, int room)
{
    const auto widths = widthsOf({0.32, 0.68}, room);
    QString xml = tableStart(widths, {});
    for (const auto& row : block.rows)
        xml += QStringLiteral("<w:tr><w:trPr><w:cantSplit/></w:trPr>") +
               cell(widths.at(0), paragraph(QStringLiteral("TableText"),
                                            run(row.value(0).text, QStringLiteral("<w:color w:val=\"5B6776\"/>")))) +
               cell(widths.at(1), paragraph(QStringLiteral("TableText"), run(row.value(1).text))) +
               QStringLiteral("</w:tr>");
    return xml + QStringLiteral("</w:tbl>") + kAfterTable;
}

QString figuresTable(const ReportBlock& block, int room)
{
    const auto widths = widthsOf(QVector<double>(block.figures.size(), 1.0), room);
    QString xml = tableStart(widths, {}) + QStringLiteral("<w:tr><w:trPr><w:cantSplit/></w:trPr>");
    for (int at = 0; at < block.figures.size(); ++at)
        xml += cell(widths.at(at),
                    paragraph(QStringLiteral("FigureName"), run(block.figures.at(at).first)) +
                        paragraph(QStringLiteral("Figure"), run(block.figures.at(at).second)),
                    QStringLiteral("F3F6FA"));
    return xml + QStringLiteral("</w:tr></w:tbl>") + kAfterTable;
}

QString warningBox(const ReportBlock& block, int room)
{
    const auto widths = widthsOf({1.0}, room);
    return tableStart(widths, {}) + QStringLiteral("<w:tr><w:trPr><w:cantSplit/></w:trPr>") +
           cell(widths.first(), paragraph(QStringLiteral("TableText"), run(block.text)), QStringLiteral("FFF6E0")) +
           QStringLiteral("</w:tr></w:tbl>") + kAfterTable;
}

QString picture(const ReportBlock& block, int id, const Paper& paper)
{
    // Never taller than fits under its heading on one page.
    const double shape = double(block.picture.height()) / std::max(1, block.picture.width());
    const double wide = std::min(paper.text() * block.width, (paper.height - 2000) * 0.8 / std::max(shape, 0.001));
    const qint64 width = qint64(wide * kEmuPerDxa);
    const qint64 height = qint64(wide * shape * kEmuPerDxa);
    return paragraph(
        QStringLiteral("Normal"),
        QStringLiteral(
            "<w:r><w:drawing><wp:inline xmlns:wp=\"http://schemas.openxmlformats.org/drawingml/2006/"
            "wordprocessingDrawing\" distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\"><wp:extent cx=\"%1\" cy=\"%2\"/>"
            "<wp:docPr id=\"%3\" name=\"Picture %3\" descr=\"%4\"/>"
            "<a:graphic xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\">"
            "<a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">"
            "<pic:pic xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">"
            "<pic:nvPicPr><pic:cNvPr id=\"%3\" name=\"Picture %3\"/><pic:cNvPicPr/></pic:nvPicPr>"
            "<pic:blipFill><a:blip r:embed=\"picture%3\"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill>"
            "<pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%1\" cy=\"%2\"/></a:xfrm>"
            "<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr></pic:pic></a:graphicData></a:graphic>"
            "</wp:inline></w:drawing></w:r>")
            .arg(width)
            .arg(height)
            .arg(id)
            .arg(safe(block.text).replace(QLatin1Char('\n'), QLatin1Char(' '))));
}

QString style(const QString& id, const QString& name, const QString& paragraphs, const QString& letters,
              const QString& next = {})
{
    return QStringLiteral("<w:style w:type=\"paragraph\"%1 w:styleId=\"%2\"><w:name w:val=\"%3\"/>%4%5<w:qFormat/>")
               .arg(id == QLatin1String("Normal") ? QStringLiteral(" w:default=\"1\"") : QString(), id, name,
                    id == QLatin1String("Normal") ? QString() : QStringLiteral("<w:basedOn w:val=\"Normal\"/>"),
                    next.isEmpty() ? QString() : QStringLiteral("<w:next w:val=\"%1\"/>").arg(next)) +
           QStringLiteral("<w:pPr>") + paragraphs + QStringLiteral("</w:pPr><w:rPr>") + letters +
           QStringLiteral("</w:rPr></w:style>");
}

QString stylesXml(int room)
{
    const auto spaced = [](int before, int after) {
        return QStringLiteral("<w:spacing w:before=\"%1\" w:after=\"%2\"/>").arg(before).arg(after);
    };
    const auto letters = [](int halfPoints, const char* colour, bool bold) {
        return (bold ? QStringLiteral("<w:b/>") : QString()) +
               QStringLiteral("<w:color w:val=\"%1\"/><w:sz w:val=\"%2\"/><w:szCs w:val=\"%2\"/>")
                   .arg(QLatin1String(colour))
                   .arg(halfPoints);
    };
    const QString normal = QStringLiteral("Normal");
    const QString keep = QStringLiteral("<w:keepNext/><w:keepLines/>");
    return kXml + QStringLiteral("<w:styles %1><w:docDefaults><w:rPrDefault><w:rPr>"
                                 "<w:rFonts w:ascii=\"Segoe UI\" w:hAnsi=\"Segoe UI\" w:eastAsia=\"Segoe UI\" "
                                 "w:cs=\"Segoe UI\"/><w:color w:val=\"1B222C\"/><w:sz w:val=\"20\"/><w:szCs w:val=\"20\"/>"
                                 "</w:rPr></w:rPrDefault><w:pPrDefault/></w:docDefaults>")
                      .arg(kMain) +
           style(normal, normal, spaced(40, 100), {}) +
           style(QStringLiteral("Title"), QStringLiteral("Title"), keep + spaced(20, 20), letters(40, "1B222C", true), normal) +
           style(QStringLiteral("Subtitle"), QStringLiteral("Subtitle"), spaced(0, 160), letters(20, "5B6776", false), normal) +
           style(QStringLiteral("Heading1"), QStringLiteral("heading 1"),
                 keep + spaced(360, 80) + QStringLiteral("<w:outlineLvl w:val=\"0\"/>"), letters(26, "2458B4", true), normal) +
           style(QStringLiteral("Heading2"), QStringLiteral("heading 2"),
                 keep + spaced(220, 60) + QStringLiteral("<w:outlineLvl w:val=\"1\"/>"), letters(20, "1B222C", true), normal) +
           style(QStringLiteral("Quiet"), QStringLiteral("Quiet"), spaced(40, 100), letters(19, "5B6776", false)) +
           style(QStringLiteral("ListBullet"), QStringLiteral("List Bullet"),
                 QStringLiteral("<w:numPr><w:ilvl w:val=\"0\"/><w:numId w:val=\"1\"/></w:numPr>") + spaced(0, 50) +
                     QStringLiteral("<w:ind w:left=\"340\" w:hanging=\"227\"/>"), {}) +
           style(QStringLiteral("TableHead"), QStringLiteral("Table Head"), QStringLiteral("<w:keepNext/>") + spaced(60, 60),
                 letters(17, "5B6776", true)) +
           style(QStringLiteral("TableText"), QStringLiteral("Table Text"), spaced(50, 50), letters(18, "1B222C", false)) +
           style(QStringLiteral("FigureName"), QStringLiteral("Figure Name"), QStringLiteral("<w:keepNext/>") + spaced(100, 0),
                 letters(18, "5B6776", false)) +
           style(QStringLiteral("Figure"), QStringLiteral("Figure"), spaced(0, 100), letters(36, "1B222C", true)) +
           style(QStringLiteral("Gap"), QStringLiteral("Gap"), QStringLiteral("<w:spacing w:before=\"0\" w:after=\"0\" "
                                                                             "w:line=\"120\" w:lineRule=\"exact\"/>"),
                 QStringLiteral("<w:sz w:val=\"8\"/>")) +
           style(QStringLiteral("Footer"), QStringLiteral("footer"),
                 QStringLiteral("<w:tabs><w:tab w:val=\"right\" w:pos=\"%1\"/></w:tabs>").arg(room),
                 letters(15, "5B6776", false)) +
           QStringLiteral("</w:styles>");
}

QString relation(const QString& id, const QString& type, const QString& target)
{
    return QStringLiteral("<Relationship Id=\"%1\" Type=\"%2\" Target=\"%3\"/>").arg(id, type, target);
}

QString relations(const QString& inside)
{
    return kXml + QStringLiteral("<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">") +
           inside + QStringLiteral("</Relationships>");
}

}  // namespace

bool writeWord(const QString& path, const ReportDocument& report, QString* error)
{
    using Kind = ReportBlock::Kind;
    const Paper paper = paperOf(report);
    ZipWriter zip;
    QString body;
    QString links = relation(QStringLiteral("styles"), kOffice + QStringLiteral("/styles"), QStringLiteral("styles.xml")) +
                    relation(QStringLiteral("numbering"), kOffice + QStringLiteral("/numbering"), QStringLiteral("numbering.xml")) +
                    relation(QStringLiteral("footer"), kOffice + QStringLiteral("/footer"), QStringLiteral("footer1.xml"));
    QVector<QByteArray> pictures;
    for (const auto& block : report.blocks) {
        switch (block.kind) {
        case Kind::Eyebrow:
        case Kind::Note:
            body += paragraph(QStringLiteral("Quiet"), run(block.text));
            break;
        case Kind::Title:
            body += paragraph(QStringLiteral("Title"), run(block.text));
            break;
        case Kind::Subtitle:
            body += paragraph(QStringLiteral("Subtitle"), run(block.text));
            break;
        case Kind::Heading:
            body += paragraph(QStringLiteral("Heading%1").arg(block.level), run(block.text));
            break;
        case Kind::Paragraph:
            body += paragraph(QStringLiteral("Normal"), run(block.text));
            break;
        case Kind::Warning:
            body += warningBox(block, paper.text());
            break;
        case Kind::Bullet:
            body += paragraph(QStringLiteral("ListBullet"), run(block.text));
            break;
        case Kind::Figures:
            body += figuresTable(block, paper.text());
            break;
        case Kind::Table:
            body += dataTable(block, paper.text());
            break;
        case Kind::Facts:
            body += factsTable(block, paper.text());
            break;
        case Kind::Picture: {
            QByteArray bytes;
            QBuffer buffer(&bytes);
            buffer.open(QIODevice::WriteOnly);
            block.picture.save(&buffer, "PNG");
            pictures << bytes;
            links += relation(QStringLiteral("picture%1").arg(pictures.size()), kOffice + QStringLiteral("/image"),
                              QStringLiteral("media/picture%1.png").arg(pictures.size()));
            body += picture(block, int(pictures.size()), paper);
            break;
        }
        case Kind::PageBreak:
            body += QStringLiteral("<w:p><w:pPr><w:pStyle w:val=\"Gap\"/></w:pPr><w:r><w:br w:type=\"page\"/></w:r></w:p>");
            break;
        }
    }
    const auto field = [](const char* name) {
        return QStringLiteral("<w:r><w:fldChar w:fldCharType=\"begin\"/></w:r><w:r><w:instrText xml:space=\"preserve\"> %1 "
                              "</w:instrText></w:r><w:r><w:fldChar w:fldCharType=\"separate\"/></w:r><w:r><w:t>1</w:t></w:r>"
                              "<w:r><w:fldChar w:fldCharType=\"end\"/></w:r>").arg(QLatin1String(name));
    };
    const QString now = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    const QString type = QStringLiteral("application/vnd.openxmlformats-officedocument.wordprocessingml.");
    const auto part = [](const QString& name, const QString& kind) {
        return QStringLiteral("<Override PartName=\"%1\" ContentType=\"%2\"/>").arg(name, kind);
    };
    zip.add(QStringLiteral("[Content_Types].xml"),
            (kXml + QStringLiteral("<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                                   "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package."
                                   "relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/>"
                                   "<Default Extension=\"png\" ContentType=\"image/png\"/>") +
             part(QStringLiteral("/word/document.xml"), type + QStringLiteral("document.main+xml")) +
             part(QStringLiteral("/word/styles.xml"), type + QStringLiteral("styles+xml")) +
             part(QStringLiteral("/word/numbering.xml"), type + QStringLiteral("numbering+xml")) +
             part(QStringLiteral("/word/footer1.xml"), type + QStringLiteral("footer+xml")) +
             part(QStringLiteral("/docProps/core.xml"),
                  QStringLiteral("application/vnd.openxmlformats-package.core-properties+xml")) +
             QStringLiteral("</Types>")).toUtf8());
    zip.add(QStringLiteral("_rels/.rels"),
            relations(relation(QStringLiteral("document"), kOffice + QStringLiteral("/officeDocument"),
                               QStringLiteral("word/document.xml")) +
                      relation(QStringLiteral("core"),
                               QStringLiteral("http://schemas.openxmlformats.org/package/2006/relationships/metadata/"
                                              "core-properties"),
                               QStringLiteral("docProps/core.xml"))).toUtf8());
    zip.add(QStringLiteral("docProps/core.xml"),
            (kXml + QStringLiteral("<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/"
                                   "core-properties\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" "
                                   "xmlns:dcterms=\"http://purl.org/dc/terms/\" "
                                   "xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"><dc:title>") +
             safe(report.title) + QStringLiteral("</dc:title><dc:creator>") + safe(report.author) +
             QStringLiteral("</dc:creator><dcterms:created xsi:type=\"dcterms:W3CDTF\">") + now +
             QStringLiteral("</dcterms:created></cp:coreProperties>")).toUtf8());
    zip.add(QStringLiteral("word/_rels/document.xml.rels"), relations(links).toUtf8());
    zip.add(QStringLiteral("word/styles.xml"), stylesXml(paper.text()).toUtf8());
    zip.add(QStringLiteral("word/numbering.xml"),
            (kXml + QStringLiteral("<w:numbering ") + kMain +
             QStringLiteral("><w:abstractNum w:abstractNumId=\"0\"><w:multiLevelType w:val=\"hybridMultilevel\"/>"
                            "<w:lvl w:ilvl=\"0\"><w:start w:val=\"1\"/><w:numFmt w:val=\"bullet\"/>"
                            "<w:lvlText w:val=\"\u2022\"/><w:lvlJc w:val=\"left\"/><w:pPr><w:ind w:left=\"340\" "
                            "w:hanging=\"227\"/></w:pPr></w:lvl></w:abstractNum><w:num w:numId=\"1\">"
                            "<w:abstractNumId w:val=\"0\"/></w:num></w:numbering>")).toUtf8());
    zip.add(QStringLiteral("word/footer1.xml"),
            (kXml + QStringLiteral("<w:ftr ") + kMain + QStringLiteral(">") +
             paragraph(QStringLiteral("Footer"), run(report.footer) + QStringLiteral("<w:r><w:tab/></w:r>") +
                                                     run(QStringLiteral("Page ")) + field("PAGE") +
                                                     run(QStringLiteral(" of ")) + field("NUMPAGES")) +
             QStringLiteral("</w:ftr>")).toUtf8());
    zip.add(QStringLiteral("word/document.xml"),
            (kXml + QStringLiteral("<w:document ") + kMain + QStringLiteral("><w:body>") + body +
             QStringLiteral("<w:sectPr><w:footerReference w:type=\"default\" r:id=\"footer\"/>"
                            "<w:pgSz w:w=\"%1\" w:h=\"%2\"%4/><w:pgMar w:top=\"907\" w:right=\"%3\" w:bottom=\"1077\" "
                            "w:left=\"%3\" w:header=\"567\" w:footer=\"510\" w:gutter=\"0\"/></w:sectPr>"
                            "</w:body></w:document>").arg(paper.width).arg(paper.height).arg(kMargin)
                 .arg(report.landscape ? QStringLiteral(" w:orient=\"landscape\"") : QString())).toUtf8());

    for (int at = 0; at < pictures.size(); ++at)
        zip.add(QStringLiteral("word/media/picture%1.png").arg(at + 1), pictures.at(at));

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(zip.finish()) < 0 || !file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}

}  // namespace aquatrack::ui
