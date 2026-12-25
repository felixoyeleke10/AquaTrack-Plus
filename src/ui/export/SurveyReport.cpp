#include "ui/export/SurveyReport.h"

#include "analytics/SurveyAnalytics.h"
#include "application/TrackQuality.h"

#include <QAbstractTextDocumentLayout>
#include <QDateTime>
#include <QFile>
#include <QImage>
#include <QLocale>
#include <QPainter>
#include <QPdfWriter>
#include <QTextDocument>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <map>

namespace aquatrack::ui {
namespace {

// Paper is white whatever the app's theme, so the report has its own colours.
const QColor kInk(0x1b, 0x22, 0x2c);
const QColor kQuiet(0x5b, 0x67, 0x76);
const QColor kRule(0xd5, 0xdb, 0xe3);
const QColor kBlue(0x24, 0x58, 0xb4);

QString number(qulonglong value) { return QLocale::system().toString(value); }

QString clock(qint64 ms)
{
    const qint64 seconds = ms / 1000;
    return QStringLiteral("%1:%2:%3")
        .arg(seconds / 3600)
        .arg(seconds % 3600 / 60, 2, 10, QLatin1Char('0'))
        .arg(seconds % 60, 2, 10, QLatin1Char('0'));
}

// Rounded down: 100% only when nothing is left to check.
QString share(std::size_t part, std::size_t whole)
{
    return QStringLiteral("%1%").arg(whole == 0 ? 0 : part * 100 / whole);
}

QString day(const QDateTime& at) { return QLocale::system().toString(at, QLocale::ShortFormat); }

struct SpeciesRow {
    std::size_t boxes = 0;
    std::size_t verified = 0;
    double confidence = 0.0;
    std::map<std::pair<std::string, std::int64_t>, bool> tracks;  // whole track verified?
};

QImage activityChart(const std::vector<domain::Observation>& observations)
{
    constexpr int kWidth = 1960;
    constexpr int kHeight = 480;
    QImage image(kWidth, kHeight, QImage::Format_RGB32);
    image.fill(Qt::white);
    if (observations.empty())
        return image;
    const auto [first, last] = std::minmax_element(
        observations.cbegin(), observations.cend(),
        [](const auto& left, const auto& right) { return left.timestampMs < right.timestampMs; });
    const auto span = std::max<qint64>(1, last->timestampMs - first->timestampMs);
    const auto bins = analytics::binObservations(observations, std::max<qint64>(1, span / 60));
    std::size_t peak = 1;
    for (const auto& bin : bins)
        peak = std::max(peak, bin.uniqueTracks);

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    QFont font(QStringLiteral("Segoe UI"));
    font.setPixelSize(26);
    painter.setFont(font);
    const QRectF plot(90, 24, kWidth - 110, kHeight - 90);
    for (const double level : {0.0, 0.5, 1.0}) {
        const double y = plot.bottom() - level * plot.height();
        painter.setPen(QPen(kRule, 2));
        painter.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
        if (level == 0.5 && peak % 2 != 0)
            continue;  // no half fish on the axis
        painter.setPen(kQuiet);
        painter.drawText(QRectF(0, y - 18, 76, 36), Qt::AlignRight | Qt::AlignVCenter,
                         QString::number(std::lround(level * double(peak))));
    }
    painter.setPen(Qt::NoPen);
    painter.setBrush(kBlue);
    const double step = plot.width() / double(bins.size());
    for (std::size_t index = 0; index < bins.size(); ++index) {
        const double height = plot.height() * double(bins[index].uniqueTracks) / double(peak);
        painter.drawRect(QRectF(plot.left() + double(index) * step + 2, plot.bottom() - height,
                                std::max(1.0, step - 4), height));
    }
    painter.setPen(kQuiet);
    painter.drawText(QRectF(plot.left(), plot.bottom() + 10, 300, 40), Qt::AlignLeft,
                     clock(first->timestampMs));
    painter.drawText(QRectF(plot.right() - 300, plot.bottom() + 10, 300, 40), Qt::AlignRight,
                     clock(last->timestampMs));
    painter.drawText(QRectF(plot.left(), plot.bottom() + 10, plot.width(), 40), Qt::AlignHCenter,
                     QStringLiteral("Time in the footage"));
    return image;
}

QString row(const QString& name, const QString& value)
{
    return QStringLiteral("<tr><td width=\"32%\" class=\"quiet\">%1</td><td>%2</td></tr>")
        .arg(name, value.toHtmlEscaped());
}

}  // namespace

QString methodLine(const data::DetectorRun& run)
{
    if (run.modelName.empty() && run.modelId.empty())
        return {};
    QStringList parts;
    const QString name = QString::fromStdString(run.modelName.empty() ? run.modelId : run.modelName);
    const QString id = QString::fromStdString(run.modelId);
    parts << (id.isEmpty() || id == name ? name : QStringLiteral("%1 (%2)").arg(name, id));
    if (!run.tracker.empty())
        parts << application::trackerDisplayName(QString::fromStdString(run.tracker));
    if (run.confidence > 0.0)
        parts << QStringLiteral("threshold %1").arg(run.confidence, 0, 'f', 2);
    if (run.atMs > 0)
        parts << QStringLiteral("run %1").arg(QLocale::system().toString(
            QDateTime::fromMSecsSinceEpoch(run.atMs).date(), QLocale::ShortFormat));
    if (!run.source.empty())
        parts << QStringLiteral("copied from %1").arg(QString::fromStdString(run.source));
    return parts.join(QStringLiteral("  ·  "));
}

QString surveyReportHtml(const ReportData& data)
{
    std::map<std::string, SpeciesRow> species;
    std::map<std::string, std::pair<std::size_t, std::int64_t>> reviewers;  // boxes, latest
    std::size_t verified = 0;
    for (const auto& box : data.observations) {
        auto& kind = species[box.className];
        ++kind.boxes;
        kind.confidence += box.confidence;
        auto [track, added] = kind.tracks.try_emplace({box.videoId, box.localTrackId}, true);
        track->second = track->second && box.humanVerified;
        if (box.humanVerified) {
            ++kind.verified;
            ++verified;
            auto& who = reviewers[box.verifiedBy];
            ++who.first;
            who.second = std::max(who.second, box.verifiedAtMs);
        }
    }
    const auto summary = analytics::summarize(data.observations);
    const auto peak = analytics::peakConcurrentTracks(data.observations);
    // A track can hold boxes of two species; count it once, and as checked
    // only when all of them are.
    std::map<std::pair<std::string, std::int64_t>, bool> wholeTracks;
    for (const auto& [name, kind] : species)
        for (const auto& [track, whole] : kind.tracks) {
            const auto [entry, added] = wholeTracks.try_emplace(track, whole);
            entry->second = entry->second && whole;
        }
    const auto checkedTracks = std::count_if(wholeTracks.cbegin(), wholeTracks.cend(),
                                             [](const auto& track) { return track.second; });

    QString html = QStringLiteral(
        "<html><head><style>"
        "body { font-family: 'Segoe UI', sans-serif; font-size: 13px; color: %1; }"
        "h1 { font-size: 26px; font-weight: 600; margin: 2px 0 2px 0; }"
        "h2 { font-size: 16px; font-weight: 600; margin: 22px 0 6px 0; color: %2; }"
        "p { margin: 4px 0 8px 0; }"
        "th { text-align: left; color: %3; font-size: 11px; font-weight: 600; }"
        ".quiet { color: %3; } .figure { font-size: 24px; font-weight: 600; }"
        "</style></head><body>")
                       .arg(kInk.name(), kBlue.name(), kQuiet.name());
    html += QStringLiteral("<p class=\"quiet\">%1</p><h1>%2</h1><p class=\"quiet\">%3</p>")
                .arg((data.organisation.isEmpty() ? QStringLiteral("AquaTrack+ survey report")
                                                  : data.organisation + QStringLiteral("  ·  Survey report"))
                         .toHtmlEscaped(),
                     (data.project.isEmpty() ? data.media : data.project).toHtmlEscaped(),
                     QStringLiteral("%1  ·  prepared by %2 on %3")
                         .arg(data.media, data.preparedBy, day(QDateTime::currentDateTime()))
                         .toHtmlEscaped());

    html += QStringLiteral("<table width=\"100%\" cellpadding=\"8\" cellspacing=\"0\" bgcolor=\"#f3f6fa\"><tr>");
    const std::pair<QString, QString> figures[] = {
        {QStringLiteral("Fish tracks"), number(summary.uniqueLocalTracks)},
        {QStringLiteral("Species"), number(species.size())},
        {QStringLiteral("Most in one frame"), number(peak)},
        {QStringLiteral("Checked by a person"), share(verified, data.observations.size())}};
    for (const auto& [name, value] : figures)
        html += QStringLiteral("<td width=\"25%\"><span class=\"quiet\">%1</span><br>"
                               "<span class=\"figure\">%2</span></td>").arg(name, value);
    html += QStringLiteral("</tr></table>");
    if (verified < data.observations.size())
        html += QStringLiteral("<p><b>These are partly unchecked results.</b> %1 of %2 boxes come "
                               "straight from the detector and nobody has confirmed them.</p>")
                    .arg(number(data.observations.size() - verified), number(data.observations.size()));

    html += QStringLiteral("<h2>Species</h2><table width=\"100%\" cellpadding=\"5\" cellspacing=\"0\"><tr>"
                           "<th>Species</th><th align=\"right\">Tracks</th>"
                           "<th align=\"right\">Fully checked tracks</th><th align=\"right\">Boxes</th>"
                           "<th align=\"right\">Boxes checked</th><th align=\"right\">Mean score</th></tr>");
    std::vector<std::pair<std::string, const SpeciesRow*>> ordered;
    for (const auto& [name, kind] : species)
        ordered.emplace_back(name, &kind);
    std::stable_sort(ordered.begin(), ordered.end(), [](const auto& left, const auto& right) {
        return left.second->tracks.size() > right.second->tracks.size();
    });
    for (const auto& [name, kind] : ordered) {
        const auto whole = std::count_if(kind->tracks.cbegin(), kind->tracks.cend(),
                                         [](const auto& track) { return track.second; });
        html += QStringLiteral("<tr><td>%1</td><td align=\"right\">%2</td><td align=\"right\">%3</td>"
                               "<td align=\"right\">%4</td><td align=\"right\">%5</td>"
                               "<td align=\"right\">%6</td></tr>")
                    .arg(QString::fromStdString(name).toHtmlEscaped(), number(kind->tracks.size()),
                         number(qulonglong(whole)), number(kind->boxes),
                         share(kind->verified, kind->boxes),
                         QString::number(kind->confidence / double(kind->boxes), 'f', 2));
    }
    html += QStringLiteral("</table>");

    html += QStringLiteral("<h2>Fish over time</h2><p class=\"quiet\">Different tracks seen in each "
                           "part of the footage.</p><table cellpadding=\"0\" cellspacing=\"0\"><tr><td>"
                           "<img src=\"report://activity\" width=\"650\" height=\"159\"></td></tr></table>");

    html += QStringLiteral("<h2>Method</h2><table width=\"100%\" cellpadding=\"4\" cellspacing=\"0\">");
    html += row(QStringLiteral("Footage"),
                QStringLiteral("%1, %2 frames, %3").arg(data.media, number(qulonglong(std::max(0, data.frames))),
                                                        clock(data.durationMs)));
    const auto& run = data.run;
    if (run.modelName.empty() && run.modelId.empty()) {
        html += row(QStringLiteral("Detector"),
                    QStringLiteral("None recorded: the boxes were imported or drawn, or come from a "
                                   "run made before AquaTrack+ recorded the model"));
    } else {
        html += row(QStringLiteral("Detector"), QString::fromStdString(run.modelName.empty() ? run.modelId : run.modelName));
        if (!run.modelId.empty())
            html += row(QStringLiteral("Model ID"), QString::fromStdString(run.modelId));
        html += row(QStringLiteral("Tracker"),
                    run.tracker.empty() ? QStringLiteral("Not recorded")
                                        : application::trackerDisplayName(QString::fromStdString(run.tracker)));
        html += row(QStringLiteral("Detection threshold"),
                    run.confidence > 0.0 ? QString::number(run.confidence, 'f', 2) : QStringLiteral("Not recorded"));
        if (run.atMs > 0)
            html += row(QStringLiteral("Run on"), day(QDateTime::fromMSecsSinceEpoch(run.atMs)));
        if (!run.source.empty())
            html += row(QStringLiteral("Copied from"), QString::fromStdString(run.source));
    }
    html += QStringLiteral("</table>");

    html += QStringLiteral("<h2>Checking</h2><table width=\"100%\" cellpadding=\"4\" cellspacing=\"0\">");
    html += row(QStringLiteral("Boxes checked"),
                QStringLiteral("%1 of %2 (%3)").arg(number(verified), number(data.observations.size()),
                                                    share(verified, data.observations.size())));
    html += row(QStringLiteral("Fully checked tracks"),
                QStringLiteral("%1 of %2").arg(number(qulonglong(checkedTracks)), number(wholeTracks.size())));
    html += row(QStringLiteral("Frames marked complete"), number(data.completeFrames.size()));
    for (const auto& [name, work] : reviewers)
        html += row(name.empty() ? QStringLiteral("Name not recorded")
                                 : QString::fromStdString(name).toHtmlEscaped(),
                    QStringLiteral("%1 boxes%2")
                        .arg(number(work.first),
                             work.second > 0 ? QStringLiteral(", last on %1").arg(day(
                                                   QDateTime::fromMSecsSinceEpoch(work.second)))
                                             : QString()));
    html += QStringLiteral("</table>");

    html += QStringLiteral(
        "<h2>How to read these numbers</h2>"
        "<p>A track is one fish followed from frame to frame. A fish that leaves and returns can be "
        "counted as two tracks, and two fish that cross can be joined into one. The counts describe "
        "what was visible in this footage; they are not an estimate of how many fish live at the "
        "site.</p>");

    if (!data.history.isEmpty()) {
        constexpr int kShown = 25;
        html += QStringLiteral("<h2>History</h2><table width=\"100%\" cellpadding=\"4\" cellspacing=\"0\">"
                               "<tr><th>When</th><th>Who</th><th>What</th></tr>");
        const int shown = int(std::min<qsizetype>(kShown, data.history.size()));
        for (int index = 0; index < shown; ++index) {
            const auto& entry = data.history.at(index);
            html += QStringLiteral("<tr><td width=\"24%\">%1</td><td width=\"20%\">%2</td><td>%3</td></tr>")
                        .arg(day(entry.at).toHtmlEscaped(), entry.who.toHtmlEscaped(),
                             (entry.detail.isEmpty() ? entry.action
                                                     : entry.action + QStringLiteral(": ") + entry.detail)
                                 .toHtmlEscaped());
        }
        html += QStringLiteral("</table>");
        if (data.history.size() > shown)
            html += QStringLiteral("<p class=\"quiet\">The latest %1 of %2 entries. The rest are in the "
                                   "project's history.</p>")
                        .arg(shown)
                        .arg(data.history.size());
    }
    return html + QStringLiteral("</body></html>");
}

bool writeSurveyReport(const QString& path, const ReportData& data, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error)
            *error = file.errorString();
        return false;
    }
    QPdfWriter writer(&file);
    writer.setResolution(300);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setPageMargins(QMarginsF(18, 16, 18, 16), QPageLayout::Millimeter);
    writer.setTitle(QStringLiteral("Survey report: %1").arg(data.media));
    writer.setCreator(QStringLiteral("AquaTrack+"));

    // Laid out at 96 dpi and scaled up, so sizes match the style sheet.
    const double scale = 300.0 / 96.0;
    constexpr double kFooter = 34.0;
    const QSizeF page(writer.width() / scale, writer.height() / scale - kFooter);
    QTextDocument document;
    document.setDocumentMargin(0);
    document.addResource(QTextDocument::ImageResource, QUrl(QStringLiteral("report://activity")),
                         activityChart(data.observations));
    document.setHtml(surveyReportHtml(data));
    document.setPageSize(page);
    const int pages = document.pageCount();

    QPainter painter(&writer);
    if (!painter.isActive()) {
        if (error)
            *error = QStringLiteral("The PDF could not be started");
        return false;
    }
    painter.scale(scale, scale);
    QFont small(QStringLiteral("Segoe UI"));
    small.setPixelSize(10);
    for (int index = 0; index < pages; ++index) {
        if (index > 0)
            writer.newPage();
        painter.save();
        painter.translate(0, -index * page.height());
        const QRectF part(0, index * page.height(), page.width(), page.height());
        painter.setClipRect(part);
        QAbstractTextDocumentLayout::PaintContext context;
        context.clip = part;
        context.palette.setColor(QPalette::Text, kInk);
        document.documentLayout()->draw(&painter, context);
        painter.restore();
        painter.setFont(small);
        painter.setPen(kQuiet);
        const QRectF footer(0, page.height() + kFooter - 16, page.width(), 16);
        painter.drawText(footer, Qt::AlignLeft | Qt::AlignVCenter,
                         QStringLiteral("%1  ·  made with AquaTrack+").arg(data.media));
        painter.drawText(footer, Qt::AlignRight | Qt::AlignVCenter,
                         QStringLiteral("Page %1 of %2").arg(index + 1).arg(pages));
    }
    painter.end();
    file.close();
    if (file.error() != QFile::NoError) {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}

}  // namespace aquatrack::ui
