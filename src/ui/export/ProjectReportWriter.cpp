#include "ui/export/ProjectReportWriter.h"

#include "application/Retraining.h"

#include <QDir>
#include <QFileInfo>
#include <QImageReader>
#include <QLocale>
#include <QMap>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QSaveFile>

#include <algorithm>
#include <cmath>

namespace aquatrack::ui {
namespace {

using application::ProjectReport;
using application::ReportMedia;
using application::ReportVideo;
using Kind = ReportBlock::Kind;

const QColor kInk(0x1b, 0x22, 0x2c);
const QColor kQuiet(0x5b, 0x67, 0x76);
const QColor kRule(0xd5, 0xdb, 0xe3);
const QColor kBlue(0x24, 0x58, 0xb4);

constexpr int kVideosInChart = 12;
constexpr int kPicturesShown = 12;
constexpr int kDetailsShown = 3;

QString number(qint64 value) { return QLocale::system().toString(value); }

QString counted(qint64 count, const char* one, const char* many)
{
    return QStringLiteral("%1 %2").arg(number(count), QLatin1String(count == 1 ? one : many));
}

QString clock(qint64 ms)
{
    const qint64 seconds = (ms + 500) / 1000;
    return QStringLiteral("%1:%2:%3")
        .arg(seconds / 3600)
        .arg(seconds % 3600 / 60, 2, 10, QLatin1Char('0'))
        .arg(seconds % 60, 2, 10, QLatin1Char('0'));
}

// Rounded down: 100% only when nothing is left.
QString share(qint64 part, qint64 whole)
{
    return whole <= 0 ? QStringLiteral("–") : QStringLiteral("%1%").arg(part * 100 / whole);
}

QString day(const QDate& date) { return QLocale::system().toString(date, QLocale::LongFormat); }
QString moment(const QDateTime& at) { return QLocale::system().toString(at, QLocale::ShortFormat); }
QString time(const QDateTime& at) { return QLocale::system().toString(at.time(), QLocale::ShortFormat); }
QString person(const QString& name) { return name.isEmpty() ? QStringLiteral("Name not recorded") : name; }

bool isSequence(const ReportMedia& item)
{
    return item.kind == media::MediaKind::VideoSequence || item.kind == media::MediaKind::ImageSequence;
}

// ---- Charts: one colour, thin bars, few lines ------------------------------

QImage canvas(int width, int height)
{
    QImage image(width, height, QImage::Format_RGB32);
    image.fill(Qt::white);
    return image;
}

void setUp(QPainter& painter, int pixels = 26)
{
    painter.setRenderHint(QPainter::Antialiasing);
    QFont font(QStringLiteral("Segoe UI"));
    font.setPixelSize(pixels);
    painter.setFont(font);
}

// A bar that stands on its baseline: only the far end is rounded.
void bar(QPainter& painter, QRectF at, bool upright)
{
    if (at.width() < 0.5 || at.height() < 0.5)
        return;
    const double radius = std::min({8.0, at.width() / 2, at.height() / 2});
    QPainterPath shape;
    shape.addRoundedRect(at, radius, radius);
    QPainterPath base;
    base.addRect(upright ? at.adjusted(0, radius, 0, 0) : at.adjusted(0, 0, -radius, 0));
    painter.fillPath(shape.united(base), kBlue);
}

// Whole numbers going up to at least `peak`: 0, half, top.
int axisTop(int peak)
{
    int step = 1;
    for (int scale = 1; ; scale *= 10)
        for (const int part : {1, 2, 5}) {
            step = part * scale;
            if (step * 2 >= peak)
                return step * 2;
        }
}

QImage columnChart(const QVector<int>& values, const QStringList& below, const QString& axis)
{
    constexpr int kWidth = 1960;
    constexpr int kHeight = 480;
    auto image = canvas(kWidth, kHeight);
    QPainter painter(&image);
    setUp(painter);
    const int top = axisTop(*std::max_element(values.cbegin(), values.cend()));
    const QRectF plot(96, 24, kWidth - 116, kHeight - 116);
    for (const int level : {0, top / 2, top}) {
        const double y = plot.bottom() - plot.height() * level / top;
        painter.setPen(QPen(kRule, 2));
        painter.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
        painter.setPen(kQuiet);
        painter.drawText(QRectF(0, y - 18, 82, 36), Qt::AlignRight | Qt::AlignVCenter, number(level));
    }
    const double step = plot.width() / double(values.size());
    const double width = std::min(step - 4, 90.0);
    for (int at = 0; at < values.size(); ++at) {
        const double height = plot.height() * values.at(at) / top;
        bar(painter, QRectF(plot.left() + (at + 0.5) * step - width / 2, plot.bottom() - height, width, height), true);
    }
    // First, last, and between them only what does not touch.
    painter.setPen(kQuiet);
    const QFontMetricsF metrics(painter.font());
    const auto place = [&](int at) {
        const double wide = metrics.horizontalAdvance(below.at(at));
        const double middle = plot.left() + (at + 0.5) * (plot.width() / double(below.size()));
        return QRectF(std::clamp(middle - wide / 2, plot.left(), plot.right() - wide), plot.bottom() + 10, wide + 2, 34);
    };
    if (!below.isEmpty()) {
        const auto last = place(int(below.size()) - 1);
        double used = plot.left() - 100;
        for (int at = 0; at < below.size(); ++at) {
            const auto where = place(at);
            if (at + 1 < below.size() && (where.left() < used + 30 || where.right() + 30 > last.left()))
                continue;
            painter.drawText(where, Qt::AlignLeft | Qt::AlignVCenter, below.at(at));
            used = where.right();
        }
    }
    painter.drawText(QRectF(plot.left(), kHeight - 42, plot.width(), 36), Qt::AlignHCenter | Qt::AlignVCenter, axis);
    return image;
}

QImage rowChart(const QVector<QPair<QString, int>>& rows)
{
    constexpr int kWidth = 1960;
    constexpr int kRow = 46;
    auto image = canvas(kWidth, int(rows.size()) * kRow + 16);
    QPainter painter(&image);
    setUp(painter);
    const QFontMetricsF metrics(painter.font());
    double names = 0;
    int most = 1;
    for (const auto& [name, value] : rows) {
        names = std::max(names, metrics.horizontalAdvance(name));
        most = std::max(most, value);
    }
    names = std::min(names, 620.0);
    const double left = names + 24;
    const double room = kWidth - left - metrics.horizontalAdvance(number(most)) - 30;
    for (int at = 0; at < rows.size(); ++at) {
        const auto& [name, value] = rows.at(at);
        const double y = 8 + at * kRow;
        painter.setPen(kInk);
        painter.drawText(QRectF(0, y, names, kRow), Qt::AlignRight | Qt::AlignVCenter,
                         metrics.elidedText(name, Qt::ElideMiddle, names));
        const double width = room * value / most;
        bar(painter, QRectF(left, y + 9, width, kRow - 18), false);
        painter.drawText(QRectF(left + width + 12, y, 300, kRow), Qt::AlignLeft | Qt::AlignVCenter, number(value));
    }
    painter.setPen(QPen(kRule, 2));
    painter.drawLine(QPointF(left - 1, 4), QPointF(left - 1, image.height() - 4));
    return image;
}

// ---- The document ----------------------------------------------------------

class Composer {
public:
    Composer(const ProjectReport& report, const ReportContents& contents) : m_report(report), m_contents(contents) {}

    ReportDocument compose()
    {
        m_document.paper = m_contents.paper;
        m_document.landscape = m_contents.landscape;
        opening();
        for (const auto part : m_contents.parts) {
            const auto from = m_document.blocks.size();
            switch (part) {
            case ReportPart::ToDo: stillToDo(); break;
            case ReportPart::Fish: fish(); break;
            case ReportPart::Videos: videos(); break;
            case ReportPart::Comments: comments(); break;
            case ReportPart::Checking: checking(); break;
            case ReportPart::Method: method(); break;
            case ReportPart::Activity: activity(); break;
            case ReportPart::Pictures: pictures(); break;
            case ReportPart::Reading: reading(); break;
            case ReportPart::FullLog: fullLog(); break;
            }
            for (auto at = from; at < m_document.blocks.size(); ++at)
                if (m_document.blocks[at].kind == Kind::Heading) {
                    m_document.blocks[at].part = int(part);
                    break;
                }
        }
        return std::move(m_document);
    }

private:
    ReportBlock& add(Kind kind, const QString& text = {})
    {
        ReportBlock block;
        block.kind = kind;
        block.text = text;
        m_document.blocks.push_back(std::move(block));
        return m_document.blocks.back();
    }
    void heading(const QString& text, int level = 1) { add(Kind::Heading, text).level = level; }
    void picture(QImage image, const QString& shows, double width = 1.0)
    {
        auto& block = add(Kind::Picture, shows);
        block.picture = std::move(image);
        block.width = width;
    }
    void table(QVector<ReportColumn> columns, QVector<ReportRow> rows)
    {
        auto& block = add(Kind::Table);
        block.columns = std::move(columns);
        block.rows = std::move(rows);
    }

    [[nodiscard]] QString period() const
    {
        const auto& [from, to] = std::pair(m_report.request.from, m_report.request.to);
        if (to.isValid() && from == to)
            return QStringLiteral("on %1").arg(day(from));
        if (from.isValid() && to.isValid())
            return QStringLiteral("from %1 to %2").arg(day(from), day(to));
        if (to.isValid())
            return QStringLiteral("up to %1").arg(day(to));
        return from.isValid() ? QStringLiteral("since %1").arg(day(from)) : QStringLiteral("since the project began");
    }

    void opening()
    {
        const auto& request = m_report.request;
        const auto& totals = m_report.totals;
        const QString what = request.wholeProject ? QStringLiteral("Project report") : QStringLiteral("Survey report");
        const QString only = request.wholeProject || m_report.media.size() != 1 ? QString() : m_report.media.first().name;
        const QString usual = only.isEmpty() ? request.project : only;
        const QString given = m_contents.title.trimmed();
        const QString title = given.isEmpty() ? usual : given;
        m_document.title = given.isEmpty() ? QStringLiteral("%1: %2").arg(what, usual) : given;
        m_document.author = request.preparedBy;
        m_document.footer = QStringLiteral("%1  ·  made with AquaTrack+").arg(title);
        if (!m_contents.logo.isNull()) {
            // At most 14 mm high and a third of a page wide.
            const double wide = double(m_contents.logo.width()) / std::max(1, m_contents.logo.height());
            picture(m_contents.logo, QStringLiteral("Logo"), std::min(0.33, wide * 14.0 / (m_contents.landscape ? 260 : 174)));
        }
        add(Kind::Eyebrow, QStringLiteral("%1  ·  %2").arg(
                               request.organisation.isEmpty() ? QStringLiteral("AquaTrack+") : request.organisation, what));
        add(Kind::Title, title);
        QStringList about;
        if (!request.wholeProject && m_report.media.size() > 1)
            about << QStringLiteral("%1 of the %2 items in %3")
                         .arg(m_report.media.size())
                         .arg(std::max<qsizetype>(request.itemsInProject, m_report.media.size()))
                         .arg(request.project);
        else if (!only.isEmpty())
            about << (given.isEmpty() ? QStringLiteral("Part of %1").arg(request.project)
                                      : QStringLiteral("%1, part of %2").arg(only, request.project));
        else if (!given.isEmpty() && given != request.project)
            about << request.project;
        about << (request.preparedBy.isEmpty()
                      ? QStringLiteral("Prepared on %1").arg(moment(m_report.created))
                      : QStringLiteral("Prepared by %1 on %2").arg(request.preparedBy, moment(m_report.created)));
        add(Kind::Subtitle, about.join(QStringLiteral("  ·  ")));
        // The reviewer's own paragraphs: an empty line starts another.
        static const QRegularExpression gap(QStringLiteral("\\n\\s*\\n"));
        for (const auto& words : m_contents.introduction.split(gap, Qt::SkipEmptyParts))
            if (!words.trimmed().isEmpty())
                add(Kind::Paragraph, words.trimmed());

        add(Kind::Figures).figures = {{QStringLiteral("Videos"), number(totals.footage)},
                                      {QStringLiteral("Fish tracks"), number(totals.tracks)},
                                      {QStringLiteral("Confirmed tracks"), number(totals.verifiedTracks)},
                                      {QStringLiteral("Boxes checked"), share(totals.verified, totals.observations)}};
        for (const auto& problem : m_report.problems)
            add(Kind::Warning, problem);
        if (totals.verified < totals.observations)
            add(Kind::Warning, QStringLiteral("These results are only partly checked. %1 of %2 boxes come straight from "
                                              "the detector and nobody has confirmed them.")
                                   .arg(number(totals.observations - totals.verified), number(totals.observations)));

        heading(QStringLiteral("At a glance"));
        add(Kind::Bullet, QStringLiteral("%1 of footage in %2, %3.")
                              .arg(clock(totals.durationMs), counted(totals.footage, "video", "videos"),
                                   counted(totals.frames, "frame", "frames")));
        if (!totals.species.isEmpty()) {
            QStringList names;
            for (const auto& kind : totals.species.first(std::min<qsizetype>(4, totals.species.size())))
                names << QStringLiteral("%1 (%2)").arg(kind.name, counted(kind.tracks, "track", "tracks"));
            add(Kind::Bullet, QStringLiteral("%1 labelled: %2%3.")
                                  .arg(counted(totals.species.size(), "kind of animal", "kinds of animal"),
                                       names.join(QStringLiteral(", ")),
                                       totals.species.size() > names.size() ? QStringLiteral(" and others") : QString()));
        }
        int commented = 0;
        int tagged = 0;
        for (const auto* video : noted()) {
            commented += video->note.comment.isEmpty() ? 0 : 1;
            tagged += video->note.tags.isEmpty() ? 0 : 1;
        }
        if (commented + tagged > 0)
            add(Kind::Bullet, QStringLiteral("%1 with a comment, %2 tagged.")
                                  .arg(counted(commented, "video", "videos"), number(tagged)));
        if (m_report.history.isEmpty())
            add(Kind::Bullet, QStringLiteral("No recorded activity %1.").arg(period()));
        else
            add(Kind::Bullet,
                QStringLiteral("%1 recorded %2 by %3, from %4 to %5.")
                    .arg(counted(m_report.history.size(), "action", "actions"), period(),
                         counted(std::count_if(m_report.people.cbegin(), m_report.people.cend(),
                                               [](const auto& person) { return person.actions > 0; }),
                                 "person", "people"),
                         moment(m_report.history.first().at), moment(m_report.history.last().at)));
    }

    void stillToDo()
    {
        const auto& totals = m_report.totals;
        QStringList left;
        QStringList missing;
        QMap<QString, QStringList> tagged;
        for (const auto& item : m_report.media)
            for (const auto& video : item.videos)
                if (!video.available && !missing.contains(video.name))
                    missing << video.name;
        for (const auto* video : noted())
            for (const auto& tag : video->note.tags)
                tagged[tag] << video->name;
        if (!missing.isEmpty())
            left << QStringLiteral("Find the missing video files: %1.").arg(few(missing));
        if (const auto ms = totals.msIn(application::FootageState::NotAnalysed); ms > 0)
            left << QStringLiteral("Run detection on the %1 of footage that has not been analysed.").arg(clock(ms));
        if (totals.verified < totals.observations)
            left << QStringLiteral("Check %1.").arg(counted(totals.observations - totals.verified, "box", "boxes"));
        if (const auto again = tagged.value(QStringLiteral("Look again")); !again.isEmpty())
            left << QStringLiteral("Look again at %1.").arg(few(again));
        if (m_report.complete < application::MinimumRetrainFrames)
            left << QStringLiteral("Mark frames complete to retrain the detector: %1 of the %2 needed are done.")
                        .arg(number(m_report.complete), number(application::MinimumRetrainFrames));
        if (left.isEmpty())
            return;
        heading(QStringLiteral("Still to do"));
        for (const auto& item : left)
            add(Kind::Bullet, item);
    }

    void fish()
    {
        const auto& totals = m_report.totals;
        heading(QStringLiteral("Fish found"));
        if (totals.species.isEmpty()) {
            add(Kind::Note, QStringLiteral("No fish have been detected or drawn yet."));
            return;
        }
        QVector<ReportRow> rows;
        for (const auto& kind : totals.species)
            rows.push_back({{kind.name}, {number(kind.tracks)}, {number(kind.individuals)}, {number(kind.observations)},
                            {share(kind.verified, kind.observations)}, {QString::number(kind.meanScore, 'f', 2)}});
        table({{QStringLiteral("Species"), 2.4}, {QStringLiteral("Tracks"), 1, true},
               {QStringLiteral("Confirmed"), 1, true}, {QStringLiteral("Boxes"), 1, true},
               {QStringLiteral("Checked"), 1, true}, {QStringLiteral("Mean score"), 1.1, true}},
              rows);
        add(Kind::Note, QStringLiteral("Confirmed tracks have at least one box a person checked. The mean score is the "
                                       "detector's own confidence, from 0 to 1."));

        QVector<QPair<QString, int>> perVideo;
        for (const auto* video : allVideos())
            perVideo.push_back({video->name, video->tracks});
        if (m_contents.charts && perVideo.size() > 1) {
            std::stable_sort(perVideo.begin(), perVideo.end(),
                             [](const auto& left, const auto& right) { return left.second > right.second; });
            const auto all = perVideo.size();
            perVideo.resize(std::min<qsizetype>(all, kVideosInChart));
            heading(QStringLiteral("Fish tracks in each video"), 2);
            if (all > perVideo.size())
                add(Kind::Note, QStringLiteral("The %1 videos with the most, of %2. The rest are smaller.")
                                    .arg(perVideo.size())
                                    .arg(all));
            picture(rowChart(perVideo), QStringLiteral("Bar chart of fish tracks in each video. Most: %1 with %2.")
                                            .arg(perVideo.first().first, number(perVideo.first().second)));
        }
        QVector<const ReportMedia*> counted;
        for (const auto& item : m_report.media)
            if (!item.overTime.isEmpty())
                counted << &item;
        if (!m_contents.charts || counted.size() > 3)
            return;  // the bars above say it better than a page of charts
        for (const auto* item : std::as_const(counted)) {
            heading(counted.size() == 1 ? QStringLiteral("Fish over time")
                                        : QStringLiteral("Fish over time: %1").arg(item->name), 2);
            add(Kind::Note, QStringLiteral("Different tracks in each %1 of the footage. Most in one frame: %2.")
                                .arg(partLength(item->durationMs / item->overTime.size()), number(item->peak)));
            QStringList marks;
            for (const int part : {0, 1, 2, 3, 4})
                marks << clock(item->durationMs * part / 4);
            picture(columnChart(item->overTime, marks, QStringLiteral("Time in the footage")),
                    QStringLiteral("Column chart of different fish tracks over the length of %1.").arg(item->name));
        }
    }

    static QString partLength(qint64 ms)
    {
        return ms < 10000 ? QStringLiteral("%1 seconds").arg(QLocale::system().toString(double(ms) / 1000, 'f', 1))
                          : QStringLiteral("%1 seconds").arg(number((ms + 500) / 1000));
    }

    static ReportRow videoRow(const ReportVideo& video)
    {
        return {{video.available ? video.name : QStringLiteral("%1 (file missing)").arg(video.name)},
                {clock(video.durationMs)}, {number(video.tracks)}, {number(video.boxes)},
                {share(video.checked, video.boxes)}, {share(video.watched, video.frames)}, {number(video.complete)}};
    }

    void videos()
    {
        heading(QStringLiteral("Videos"));
        const QVector<ReportColumn> columns{{QStringLiteral("Video"), 2.7}, {QStringLiteral("Length"), 1, true},
                                            {QStringLiteral("Fish tracks"), 1.1, true}, {QStringLiteral("Boxes"), 1, true},
                                            {QStringLiteral("Checked"), 1, true}, {QStringLiteral("Watched"), 1, true},
                                            {QStringLiteral("Complete frames"), 1.2, true}};
        QVector<ReportRow> single;
        for (const auto& item : m_report.media) {
            if (!isSequence(item)) {
                for (const auto& video : item.videos)
                    single.push_back(videoRow(video));
                continue;
            }
            if (m_report.request.wholeProject || m_report.media.size() > 1)
                heading(item.name, 2);
            QVector<ReportRow> rows;
            if (item.kind == media::MediaKind::VideoSequence)
                for (const auto& video : item.videos)
                    rows.push_back(videoRow(video));
            const QString all = !item.available ? QStringLiteral("Whole sequence (missing)") : QStringLiteral("Whole sequence");
            rows.push_back({{all, true}, {clock(item.durationMs), true}, {number(item.tracks), true},
                            {number(item.boxes), true}, {share(item.checked, item.boxes), true},
                            {share(item.watched, item.frames), true}, {number(item.complete), true}});
            table(columns, rows);
        }
        if (!single.isEmpty()) {
            if (single.size() < m_report.media.size())
                heading(QStringLiteral("Single videos"), 2);
            table(columns, single);
        }
        add(Kind::Note, QStringLiteral("Watched is the share of frames played or stepped through with the boxes showing; "
                                       "it does not mean the boxes were checked. A fish that crosses from one video "
                                       "into the next counts in both, so a sequence's videos can add up to more than "
                                       "the whole."));
        if (m_report.totals.overlapping)
            add(Kind::Note, QStringLiteral("Some footage is in this project more than once, on its own and in a sequence. "
                                           "It is listed each time here, but counted once in the totals."));
    }

    void comments()
    {
        heading(QStringLiteral("Comments and tags"));
        const auto all = noted();
        if (all.isEmpty()) {
            add(Kind::Note, QStringLiteral("No video has a comment or a tag. Right-click a video in Review to add one."));
            return;
        }
        QMap<QString, int> tags;
        QVector<ReportRow> rows;
        for (const auto* video : all) {
            for (const auto& tag : video->note.tags)
                ++tags[tag];
            rows.push_back({{video->name}, {video->note.tags.join(QStringLiteral(", "))}, {video->note.comment}});
        }
        QStringList used;
        for (auto tag = tags.cbegin(); tag != tags.cend(); ++tag)
            used << QStringLiteral("%1 (%2)").arg(tag.key(), number(tag.value()));
        if (!used.isEmpty())
            add(Kind::Paragraph, QStringLiteral("Tags in use: %1.").arg(used.join(QStringLiteral(", "))));
        table({{QStringLiteral("Video"), 1.3}, {QStringLiteral("Tags"), 1.3}, {QStringLiteral("Comment"), 3}}, rows);
    }

    void checking()
    {
        const auto& totals = m_report.totals;
        heading(QStringLiteral("Who checked what"));
        add(Kind::Facts).rows = {
            {{QStringLiteral("Boxes checked")},
             {QStringLiteral("%1 of %2 (%3)").arg(number(totals.verified), number(totals.observations),
                                                  share(totals.verified, totals.observations))}},
            {{QStringLiteral("Tracks confirmed")},
             {QStringLiteral("%1 of %2").arg(number(totals.verifiedTracks), number(totals.tracks))}},
            {{QStringLiteral("Frames marked complete")}, {number(m_report.complete)}}};
        if (!m_report.people.isEmpty()) {
            QVector<ReportRow> rows;
            for (const auto& one : m_report.people)
                rows.push_back({{person(one.name)}, {number(one.boxes)},
                                {one.lastCheckedMs > 0 ? moment(QDateTime::fromMSecsSinceEpoch(one.lastCheckedMs))
                                                       : QStringLiteral("–")},
                                {number(one.actions)}});
            table({{QStringLiteral("Person"), 2}, {QStringLiteral("Boxes checked"), 1.1, true},
                   {QStringLiteral("Last checked"), 1.5, true}, {QStringLiteral("Recorded actions"), 1.2, true}}, rows);
        }
        int together = 0;
        for (const auto& entry : m_report.history)
            together += entry.action == QLatin1String("Tracks accepted together") ||
                                entry.action == QLatin1String("Clip marked as checked")
                            ? 1 : 0;
        if (together > 0)
            add(Kind::Note, QStringLiteral("Boxes were accepted many at a time on %1. They count as checked, though not "
                                           "each one was necessarily looked at.")
                                .arg(counted(together, "occasion", "occasions")));
    }

    void method()
    {
        QStringList order;
        QMap<QString, QStringList> used;
        for (const auto& item : m_report.media) {
            const QString how = !item.analysed         ? QStringLiteral("Not analysed yet")
                                : item.method.isEmpty() ? QStringLiteral("No detection run recorded: the boxes were drawn "
                                                                         "or imported, or are from an older version")
                                                        : item.method;
            if (!used.contains(how))
                order << how;
            used[how] << item.name;
        }
        if (order.isEmpty())
            return;
        heading(QStringLiteral("How the fish were counted"));
        QVector<ReportRow> rows;
        for (const auto& how : std::as_const(order))
            rows.push_back({{how}, {used.value(how).join(QStringLiteral(", "))}});
        table({{QStringLiteral("Detector and settings"), 1.6}, {QStringLiteral("Used on"), 1}}, rows);
    }

    void activity()
    {
        heading(QStringLiteral("Activity"));
        if (m_report.activity.isEmpty()) {
            add(Kind::Note, QStringLiteral("Nothing was recorded %1.").arg(period()));
            return;
        }
        QMap<QDate, int> days;
        QMap<QString, QPair<int, QDateTime>> actions;
        for (const auto& entry : m_report.history) {
            ++days[entry.at.date()];
            auto& [times, last] = actions[entry.action];
            ++times;
            last = entry.at;
        }
        // Quiet days belong on a time axis too, up to a few months of them.
        const QDate first = days.firstKey();
        const qint64 span = first.daysTo(days.lastKey()) + 1;
        if (m_contents.charts && days.size() > 1 && span <= 120) {
            QVector<int> values;
            QStringList names;
            for (qint64 at = 0; at < span; ++at) {
                values << days.value(first.addDays(at));
                names << QLocale::system().toString(first.addDays(at), QStringLiteral("d MMM"));
            }
            heading(QStringLiteral("Actions each day"), 2);
            picture(columnChart(values, names, QStringLiteral("Day")),
                    QStringLiteral("Column chart of recorded actions on each day from %1 to %2.")
                        .arg(day(first), day(days.lastKey())));
        }
        heading(QStringLiteral("What was done"), 2);
        QVector<ReportRow> rows;
        for (auto action = actions.cbegin(); action != actions.cend(); ++action)
            rows.push_back({{action.key()}, {number(action->first)}, {moment(action->second)}});
        std::stable_sort(rows.begin(), rows.end(), [&](const ReportRow& left, const ReportRow& right) {
            return actions.value(left[0].text).first > actions.value(right[0].text).first;
        });
        table({{QStringLiteral("Action"), 2.4}, {QStringLiteral("Times"), 1, true}, {QStringLiteral("Last time"), 1.4, true}},
              rows);

        heading(QStringLiteral("Day by day"), 2);
        QDate shown;
        rows.clear();
        const auto flush = [&] {
            if (rows.isEmpty())
                return;
            add(Kind::Paragraph, day(shown));
            table({{QStringLiteral("Time"), 1.5}, {QStringLiteral("Who"), 0.9}, {QStringLiteral("What"), 1.4},
                   {QStringLiteral("Where"), 1.4}, {QStringLiteral("Details"), 2.4}}, rows);
            rows.clear();
        };
        for (const auto& group : m_report.activity) {
            if (group.first.date() != shown) {
                flush();
                shown = group.first.date();
            }
            const QString when = time(group.first) == time(group.last)
                                     ? time(group.first)
                                     : QStringLiteral("%1 – %2").arg(time(group.first), time(group.last));
            QString details = group.details.first(std::min<qsizetype>(kDetailsShown, group.details.size()))
                                  .join(QLatin1Char('\n'));
            if (group.details.size() > kDetailsShown)
                details += QStringLiteral("\nand %1 more").arg(number(group.details.size() - kDetailsShown));
            rows.push_back({{when}, {person(group.who)},
                            {group.times == 1 ? group.action : QStringLiteral("%1, %2 times").arg(group.action, number(group.times))},
                            {group.media}, {details}});
        }
        flush();
    }

    void pictures()
    {
        if (m_report.pictures.isEmpty())
            return;
        QVector<QPair<QImage, const application::ReportPicture*>> images;
        for (const auto& file : m_report.pictures) {
            if (images.size() == kPicturesShown)
                break;
            QImageReader reader(file.path);
            reader.setAutoTransform(true);
            auto image = reader.read();
            if (image.isNull())
                continue;
            if (image.width() > 1400)
                image = image.scaledToWidth(1400, Qt::SmoothTransformation);
            images.push_back({image.convertToFormat(QImage::Format_RGB32), &file});
        }
        if (images.isEmpty())
            return;
        heading(QStringLiteral("Snapshots"));
        if (m_report.pictures.size() > images.size())
            add(Kind::Note, QStringLiteral("%1 of the %2 snapshots saved, newest first. The rest are in the project's "
                                           "snapshots folder.")
                                .arg(images.size())
                                .arg(m_report.pictures.size()));
        for (const auto& [image, file] : std::as_const(images)) {
            const QString name = QFileInfo(file->path).completeBaseName();
            heading(QStringLiteral("%1, %2").arg(name, moment(file->at)), 2);
            picture(image, QStringLiteral("Snapshot %1").arg(name), 0.8);
        }
    }

    void reading()
    {
        heading(QStringLiteral("How to read these numbers"));
        add(Kind::Paragraph,
            QStringLiteral("A track is one fish followed from frame to frame. A fish that leaves and returns can be counted "
                           "as two tracks, and two fish that cross can be joined into one. The counts describe what was "
                           "visible in this footage; they are not an estimate of how many fish live at the site."));
        add(Kind::Paragraph,
            m_report.request.from.isValid() || m_report.request.to.isValid()
                ? QStringLiteral("Counts, comments and tags are as they were when this report was made. Only the activity is "
                                 "limited to a period: %1.").arg(period())
                : QStringLiteral("Counts, comments and tags are as they were when this report was made."));
    }

    void fullLog()
    {
        if (m_report.history.isEmpty())
            return;
        heading(QStringLiteral("Full activity log"));
        add(Kind::Note, QStringLiteral("Every action recorded %1, oldest first. An undo is recorded as another action.").arg(period()));
        QVector<ReportRow> rows;
        rows.reserve(m_report.history.size());
        for (const auto& entry : m_report.history)
            rows.push_back({{moment(entry.at)}, {person(entry.who)}, {entry.action}, {entry.media}, {entry.detail}});
        table({{QStringLiteral("When"), 1.7}, {QStringLiteral("Who"), 0.9}, {QStringLiteral("What"), 1.3},
               {QStringLiteral("Where"), 1.5}, {QStringLiteral("Details"), 2.3}}, rows);
    }

    // Each file once, wherever it is in the project, in project order; of a
    // file listed twice, the one with the most checked boxes.
    [[nodiscard]] QVector<const ReportVideo*> allVideos() const
    {
        QVector<const ReportVideo*> videos;
        QHash<QString, int> places;
        for (const auto& item : m_report.media)
            for (const auto& video : item.videos) {
                const QString key = QDir::cleanPath(video.path).toCaseFolded();
                const auto known = places.constFind(key);
                if (known == places.cend()) {
                    places.insert(key, int(videos.size()));
                    videos << &video;
                } else if (video.checked > videos.at(*known)->checked) {
                    videos[*known] = &video;
                }
            }
        return videos;
    }
    [[nodiscard]] QVector<const ReportVideo*> noted() const
    {
        auto videos = allVideos();
        videos.removeIf([](const auto* video) { return video->note.isEmpty(); });
        return videos;
    }
    static QString few(const QStringList& names)
    {
        constexpr int kNamed = 6;
        return names.size() <= kNamed ? names.join(QStringLiteral(", "))
                                      : QStringLiteral("%1 and %2 more").arg(names.first(kNamed).join(QStringLiteral(", ")),
                                                                             number(names.size() - kNamed));
    }

    const ProjectReport& m_report;
    const ReportContents& m_contents;
    ReportDocument m_document;
};

// ---- Tables ------------------------------------------------------------------

// A spreadsheet runs a cell that starts like a formula. What a person typed
// is never one: an apostrophe keeps it as text.
QString typed(const QString& text)
{
    static const QString starts = QStringLiteral("=+-@\t\r");
    return !text.isEmpty() && starts.contains(text.front()) ? QLatin1Char('\'') + text : text;
}

QString csvLine(const QStringList& cells)
{
    QStringList quoted;
    for (QString cell : cells) {
        if (cell.contains(QLatin1Char(',')) || cell.contains(QLatin1Char('"')) || cell.contains(QLatin1Char('\n')) ||
            cell.contains(QLatin1Char('\r')))
            cell = QLatin1Char('"') + cell.replace(QLatin1Char('"'), QLatin1String("\"\"")) + QLatin1Char('"');
        quoted << cell;
    }
    return quoted.join(QLatin1Char(',')) + QStringLiteral("\r\n");
}

QString iso(const QDateTime& at) { return at.isValid() ? at.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) : QString(); }
QString seconds(qint64 ms) { return QString::number(double(ms) / 1000, 'f', 3); }

}  // namespace

QVector<ReportPart> allReportParts()
{
    return {ReportPart::ToDo,   ReportPart::Fish,     ReportPart::Videos,   ReportPart::Comments, ReportPart::Checking,
            ReportPart::Method, ReportPart::Activity, ReportPart::Pictures, ReportPart::Reading,  ReportPart::FullLog};
}

ReportDocument composeReport(const ProjectReport& report, const ReportContents& contents)
{
    return Composer(report, contents).compose();
}

QVector<ReportTable> reportTables(const ProjectReport& report, const ReportContents& contents)
{
    QVector<ReportTable> tables;
    const auto write = [&tables](const QString& name, const QStringList& header, const QVector<QStringList>& rows) {
        tables.push_back({name, header, rows});
    };
    const auto n = [](qint64 value) { return QString::number(value); };
    const auto& totals = report.totals;
    QStringList covered;
    for (const auto& item : report.media)
        covered << item.name;
    write(QStringLiteral("summary.csv"), {QStringLiteral("item"), QStringLiteral("value")},
          {{QStringLiteral("project"), typed(report.request.project)},
           {QStringLiteral("covers"), report.request.wholeProject ? QStringLiteral("whole project") : typed(covered.join(QStringLiteral("; ")))},
           {QStringLiteral("organisation"), typed(report.request.organisation)},
           {QStringLiteral("prepared_by"), typed(report.request.preparedBy)},
           {QStringLiteral("made_at"), iso(report.created)},
           {QStringLiteral("activity_from"), report.request.from.isValid() ? report.request.from.toString(Qt::ISODate) : QString()},
           {QStringLiteral("activity_to"), report.request.to.isValid() ? report.request.to.toString(Qt::ISODate) : QString()},
           {QStringLiteral("videos"), n(totals.footage)},
           {QStringLiteral("length_s"), seconds(totals.durationMs)},
           {QStringLiteral("frames"), n(totals.frames)},
           {QStringLiteral("fish_tracks"), n(totals.tracks)},
           {QStringLiteral("confirmed_tracks"), n(totals.verifiedTracks)},
           {QStringLiteral("boxes"), n(totals.observations)},
           {QStringLiteral("boxes_checked"), n(totals.verified)},
           {QStringLiteral("frames_marked_complete"), n(report.complete)},
           {QStringLiteral("recorded_actions"), n(report.history.size())}});
    if (contents.has(ReportPart::Fish)) {
        QVector<QStringList> rows;
        for (const auto& kind : totals.species)
            rows.push_back({typed(kind.name), n(kind.tracks), n(kind.individuals), n(kind.observations), n(kind.verified),
                            QString::number(kind.meanScore, 'f', 4)});
        write(QStringLiteral("species.csv"),
              {QStringLiteral("species"), QStringLiteral("tracks"), QStringLiteral("confirmed_tracks"), QStringLiteral("boxes"),
               QStringLiteral("boxes_checked"), QStringLiteral("mean_score")}, rows);
        rows.clear();
        for (const auto& fish : report.fish)
            rows.push_back({typed(fish.media), typed(fish.video), n(fish.track), typed(fish.species), n(fish.firstFrame),
                            n(fish.lastFrame), seconds(fish.firstMs), seconds(fish.lastMs), n(fish.boxes), n(fish.checked),
                            QString::number(fish.meanScore, 'f', 4)});
        write(QStringLiteral("fish.csv"),
              {QStringLiteral("item"), QStringLiteral("video"), QStringLiteral("track"), QStringLiteral("species"),
               QStringLiteral("first_frame"), QStringLiteral("last_frame"), QStringLiteral("first_s"), QStringLiteral("last_s"),
               QStringLiteral("boxes"), QStringLiteral("boxes_checked"), QStringLiteral("mean_score")}, rows);
    }
    if (contents.has(ReportPart::Videos) || contents.has(ReportPart::Comments)) {
        QVector<QStringList> rows;
        for (const auto& item : report.media)
            for (const auto& video : item.videos)
                rows.push_back({typed(item.name), typed(video.name),
                                video.available ? QStringLiteral("yes") : QStringLiteral("no"), n(video.frames),
                                seconds(video.durationMs), n(video.tracks), n(video.confirmed), n(video.boxes), n(video.checked),
                                n(video.watched), n(video.complete), typed(video.note.tags.join(QStringLiteral("; "))),
                                typed(video.note.comment), typed(item.method)});
        write(QStringLiteral("videos.csv"),
              {QStringLiteral("item"), QStringLiteral("video"), QStringLiteral("file_found"), QStringLiteral("frames"),
               QStringLiteral("length_s"), QStringLiteral("fish_tracks"), QStringLiteral("confirmed_tracks"),
               QStringLiteral("boxes"), QStringLiteral("boxes_checked"), QStringLiteral("frames_watched"),
               QStringLiteral("frames_marked_complete"), QStringLiteral("tags"), QStringLiteral("comment"),
               QStringLiteral("detector")}, rows);
    }
    if (contents.has(ReportPart::Checking)) {
        QVector<QStringList> rows;
        for (const auto& one : report.people)
            rows.push_back({typed(one.name), n(one.boxes),
                            one.lastCheckedMs > 0 ? iso(QDateTime::fromMSecsSinceEpoch(one.lastCheckedMs)) : QString(),
                            n(one.actions)});
        write(QStringLiteral("people.csv"),
              {QStringLiteral("person"), QStringLiteral("boxes_checked"), QStringLiteral("last_checked"),
               QStringLiteral("recorded_actions")}, rows);
    }
    if (contents.has(ReportPart::Activity) || contents.has(ReportPart::FullLog)) {
        QVector<QStringList> rows;
        for (const auto& entry : report.history)
            rows.push_back({iso(entry.at), typed(entry.who), typed(entry.action), typed(entry.media), typed(entry.detail)});
        write(QStringLiteral("activity.csv"),
              {QStringLiteral("at"), QStringLiteral("person"), QStringLiteral("action"), QStringLiteral("item"),
               QStringLiteral("details")}, rows);
    }
    return tables;
}

QStringList writeReportTables(const QString& folder, const QVector<ReportTable>& tables, QString* error)
{
    QStringList written;
    if (!QDir().mkpath(folder)) {
        if (error)
            *error = QStringLiteral("The folder could not be made: %1").arg(QDir::toNativeSeparators(folder));
        return written;
    }
    for (const auto& table : tables) {
        // The mark at the start is what tells Excel the file is UTF-8.
        QString text = QChar(0xFEFF) + csvLine(table.header);
        for (const auto& row : table.rows)
            text += csvLine(row);
        QSaveFile file(QDir(folder).filePath(table.file));
        if (!file.open(QIODevice::WriteOnly) || file.write(text.toUtf8()) < 0 || !file.commit()) {
            if (error)
                *error = QStringLiteral("%1: %2").arg(table.file, file.errorString());
            break;
        }
        written << file.fileName();
    }
    return written;
}

ReportOutcome generateReport(const application::ReportRequest& request, const ReportContents& contents,
                             const ReportFormats& formats, const QString& folder, const QString& name,
                             const std::function<void(const QString&)>& step)
{
    ReportOutcome outcome;
    const auto say = [&step](const QString& what) {
        if (step)
            step(what);
    };
    say(QStringLiteral("Reading the project…"));
    const auto report = application::buildProjectReport(request);
    if (!QDir().mkpath(folder)) {
        outcome.errors << QStringLiteral("The folder could not be made: %1").arg(QDir::toNativeSeparators(folder));
        return outcome;
    }
    // One name for all three, that none of them has yet: an earlier report
    // may be open in Word, or be the one that was handed in.
    const QDir place(folder);
    QString stem = name;
    const auto taken = [&place](const QString& candidate) {
        return place.exists(candidate + QStringLiteral(".pdf")) || place.exists(candidate + QStringLiteral(".docx")) ||
               place.exists(candidate + QStringLiteral(" tables"));
    };
    for (int copy = 2; taken(stem); ++copy)
        stem = QStringLiteral("%1 (%2)").arg(name).arg(copy);

    const auto keep = [&outcome](bool good, const QString& path, const char* what, const QString& error) {
        if (good)
            outcome.written << path;
        else
            outcome.errors << QStringLiteral("The %1 could not be written: %2").arg(QLatin1String(what), error);
    };
    QString error;
    if (formats.pdf || formats.word) {
        say(QStringLiteral("Writing the report…"));
        const auto document = composeReport(report, contents);
        if (formats.pdf) {
            say(QStringLiteral("Writing the PDF…"));
            const QString path = place.filePath(stem + QStringLiteral(".pdf"));
            keep(writePdf(path, document, &error), path, "PDF", error);
        }
        if (formats.word) {
            say(QStringLiteral("Writing the Word document…"));
            const QString path = place.filePath(stem + QStringLiteral(".docx"));
            keep(writeWord(path, document, &error), path, "Word document", error);
        }
    }
    if (formats.csv) {
        say(QStringLiteral("Writing the CSV tables…"));
        const QString path = place.filePath(stem + QStringLiteral(" tables"));
        error.clear();
        writeReportTables(path, reportTables(report, contents), &error);
        keep(error.isEmpty(), path, "CSV tables", error);
    }
    return outcome;
}

}  // namespace aquatrack::ui
