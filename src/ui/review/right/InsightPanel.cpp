#include "ui/review/right/InsightPanel.h"

#include "ui/AppTheme.h"
#include "ui/common/Charts.h"
#include "ui/common/Glyphs.h"
#include "ui/common/InspectorTabs.h"
#include "ui/common/Widgets.h"

#include <QClipboard>
#include <QEvent>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMenu>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

using namespace aquatrack::ui;
namespace analytics = aquatrack::analytics;

namespace {

constexpr int kRow = 30;
constexpr int kColourRole = Qt::UserRole + 1;
constexpr int kTrackRole = Qt::UserRole + 2;
constexpr int kSpeciesRole = Qt::UserRole + 3;
constexpr int kConfidenceRole = Qt::UserRole + 4;
constexpr int kVerifiedRole = Qt::UserRole + 5;
constexpr int kTrailingRole = Qt::UserRole + 6;
constexpr int kKeptRole = Qt::UserRole + 7;         // below the threshold, kept by the tracker
constexpr int kReliabilityRole = Qt::UserRole + 8;  // TrackReliability, -1 when unknown

QColor reliabilityColour(aquatrack::application::TrackReliability reliability)
{
    using aquatrack::application::TrackReliability;
    switch (reliability) {
    case TrackReliability::Verified:
    case TrackReliability::Reliable:
        return palette::Success;
    case TrackReliability::Uncertain:
        return palette::Warning;
    case TrackReliability::Doubtful:
        break;
    }
    return palette::Danger;
}

QString shortClock(qint64 milliseconds)
{
    const qint64 seconds = std::max<qint64>(0, milliseconds) / 1000;
    return QStringLiteral("%1:%2")
        .arg(seconds / 60, 2, 10, QLatin1Char('0'))
        .arg(seconds % 60, 2, 10, QLatin1Char('0'));
}

QString percent(double ratio)
{
    return QStringLiteral("%1%").arg(int(std::round(ratio * 100)));
}

QWidget* bare(QWidget* parent)
{
    auto* widget = new QWidget(parent);
    widget->setProperty("role", "bare");
    return widget;
}

// A page that scrolls only if its content is taller than the panel.
QScrollArea* scrollPage(QWidget* content, QWidget* parent)
{
    auto* scroll = new QScrollArea(parent);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(content);
    return scroll;
}

// A small caption over a value.
QLabel* stat(QGridLayout* grid, int column, const QString& caption, QWidget* parent)
{
    grid->addWidget(typedLabel(caption, "dim", parent), 0, column);
    auto* value = typedLabel(QStringLiteral("—"), "body", parent);
    value->setStyleSheet(QStringLiteral("font-weight:600"));
    grid->addWidget(value, 1, column);
    return value;
}

QListWidget* rowList(const QString& name, QWidget* parent)
{
    auto* list = new QListWidget(parent);
    list->setObjectName(name);
    list->setFrameShape(QFrame::NoFrame);
    list->setMouseTracking(true);
    list->setUniformItemSizes(true);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setStyleSheet(
        QStringLiteral("QListWidget#%1 { background: transparent; border: none; }").arg(name));
    return list;
}

void paintRowBackground(QPainter* painter, const QStyleOptionViewItem& option, QRectF row)
{
    const bool selected = option.state & QStyle::State_Selected;
    const bool hovered = option.state & QStyle::State_MouseOver;
    if (!selected && !hovered)
        return;
    painter->setPen(Qt::NoPen);
    painter->setBrush(selected ? palette::AccentTint : palette::Surface);
    painter->drawRoundedRect(row, 7, 7);
}

// An observation in the current frame: track colour, ID, species, a tick
// when a reviewer verified it, and its confidence right-aligned.
class ObservationDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override
    {
        return {0, kRow};
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const QRectF row = QRectF(option.rect).adjusted(2, 1, -2, -1);
        const bool enabled = option.state & QStyle::State_Enabled;
        paintRowBackground(painter, option, row);

        const QColor colour = index.data(kColourRole).value<QColor>();
        const double confidence = index.data(kConfidenceRole).toDouble();
        const bool verified = index.data(kVerifiedRole).toBool();
        QFont font = option.font;
        font.setPixelSize(12);
        QFont bold = font;
        bold.setWeight(QFont::DemiBold);

        qreal x = row.left() + 10;
        painter->setPen(Qt::NoPen);
        painter->setBrush(enabled ? colour : palette::TextDim);
        painter->drawRoundedRect(QRectF(x, row.center().y() - 5, 10, 10), 3, 3);
        x += 18;

        const QString id = QStringLiteral("ID %1").arg(index.data(kTrackRole).toLongLong());
        painter->setFont(bold);
        painter->setPen(enabled ? palette::TextPrimary : palette::TextDim);
        const int idWidth = QFontMetrics(bold).horizontalAdvance(id);
        painter->drawText(QRectF(x, row.top(), idWidth + 2, row.height()),
                          Qt::AlignLeft | Qt::AlignVCenter, id);
        x += idWidth + 10;

        // This box's score; "kept" when it is under the run's threshold and
        // the tracker kept it to follow the fish, not a detection as such.
        painter->setFont(font);
        const bool kept = index.data(kKeptRole).toBool();
        const QString value = QString::number(confidence, 'f', 2);
        const int valueWidth = QFontMetrics(font).horizontalAdvance(QStringLiteral("0.00"));
        const QRectF valueBox(row.right() - 10 - valueWidth, row.top(), valueWidth, row.height());
        painter->setPen(kept ? palette::TextDim : palette::TextSecondary);
        painter->drawText(valueBox, Qt::AlignRight | Qt::AlignVCenter, value);
        qreal right = valueBox.left() - 6;
        if (kept) {
            QFont small = font;
            small.setPixelSize(10);
            painter->setFont(small);
            const QString label = QStringLiteral("kept");
            const int width = QFontMetrics(small).horizontalAdvance(label);
            painter->drawText(QRectF(right - width, row.top(), width, row.height()),
                              Qt::AlignRight | Qt::AlignVCenter, label);
            right -= width + 8;
            painter->setFont(font);
        }
        // The whole track's verdict, as a small coloured tag.
        if (const int level = index.data(kReliabilityRole).toInt(); level >= 0) {
            const auto reliability = aquatrack::application::TrackReliability(level);
            QFont small = font;
            small.setPixelSize(10);
            small.setWeight(QFont::DemiBold);
            const QString text = aquatrack::application::reliabilityName(reliability);
            const int width = QFontMetrics(small).horizontalAdvance(text) + 10;
            const QRectF chip(right - width, row.center().y() - 8, width, 16);
            const QColor tone = reliabilityColour(reliability);
            QColor fill = tone;
            fill.setAlpha(40);
            painter->setPen(Qt::NoPen);
            painter->setBrush(fill);
            painter->drawRoundedRect(chip, 8, 8);
            painter->setFont(small);
            painter->setPen(tone);
            painter->drawText(chip, Qt::AlignCenter, text);
            painter->setFont(font);
            right = chip.left() - 8;
        }
        if (verified) {
            const QRectF tick(right - 12, row.center().y() - 6, 12, 12);
            QPainterPath mark;
            mark.moveTo(tick.left() + 1.5, tick.center().y() + 0.5);
            mark.lineTo(tick.left() + 4.8, tick.bottom() - 2.5);
            mark.lineTo(tick.right() - 1, tick.top() + 2.5);
            painter->setPen(QPen(palette::Success, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter->setBrush(Qt::NoBrush);
            painter->drawPath(mark);
            right = tick.left() - 8;
        }

        painter->setPen(palette::TextSecondary);
        const QString species = index.data(kSpeciesRole).toString();
        painter->drawText(QRectF(x, row.top(), std::max<qreal>(0, right - x), row.height()),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          QFontMetrics(font).elidedText(species, Qt::ElideRight, int(right - x)));
        painter->restore();
    }
};

// A switch candidate: "Track 9 -> 10" with when and how alike, right-aligned.
class SwitchDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override
    {
        return {0, kRow};
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const QRectF row = QRectF(option.rect).adjusted(2, 1, -2, -1);
        paintRowBackground(painter, option, row);
        const bool selected = option.state & QStyle::State_Selected;

        QFont font = option.font;
        font.setPixelSize(12);
        const QString trailing = index.data(kTrailingRole).toString();
        const int trailingWidth = QFontMetrics(font).horizontalAdvance(trailing);
        painter->setFont(font);
        painter->setPen(palette::TextDim);
        painter->drawText(row.adjusted(10, 0, -10, 0), Qt::AlignRight | Qt::AlignVCenter, trailing);

        QFont bold = font;
        bold.setWeight(selected ? QFont::DemiBold : QFont::Normal);
        painter->setFont(bold);
        painter->setPen(selected ? palette::TextPrimary : palette::TextSecondary);
        const QRectF text(row.left() + 10, row.top(), row.width() - 30 - trailingWidth, row.height());
        painter->drawText(text, Qt::AlignLeft | Qt::AlignVCenter,
                          index.data(Qt::DisplayRole).toString());
        painter->restore();
    }
};

}  // namespace

// One fish's life on a strip: a bar per frame it was seen, as tall as its
// score - accent where detected, dim where the tracker kept it below the
// threshold, green where verified - and gaps where it was lost. The line
// marks the frame on screen.
class InsightPanel::EvidenceStrip final : public QWidget {
public:
    explicit EvidenceStrip(QWidget* parent) : QWidget(parent)
    {
        setProperty("role", "bare");
        setFixedHeight(44);
    }

    void setPoints(QVector<EvidencePoint> points, double threshold)
    {
        m_points = std::move(points);
        m_threshold = threshold;
        update();
    }

    void setCurrentFrame(qint64 frame)
    {
        if (frame == m_current)
            return;
        m_current = frame;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF area = QRectF(rect()).adjusted(1, 2, -1, -2);
        painter.setPen(Qt::NoPen);
        painter.setBrush(palette::Sunken);
        painter.drawRoundedRect(area, 5, 5);
        if (m_points.isEmpty())
            return;
        const qint64 first = m_points.first().frame;
        const qint64 last = m_points.last().frame;
        const double span = double(std::max<qint64>(1, last - first + 1));
        const double step = area.width() / span;
        const auto xFor = [&](qint64 frame) { return area.left() + (frame - first) * step; };
        const double cutoff = m_threshold > 0.0 ? m_threshold : 0.0;
        for (const auto& point : m_points) {
            const double height = std::max(2.0, (area.height() - 4) * std::clamp(double(point.confidence), 0.0, 1.0));
            const QColor colour = point.verified                      ? palette::Success
                                  : double(point.confidence) >= cutoff ? palette::Accent
                                                                       : palette::TextDim;
            painter.setBrush(colour);
            painter.drawRect(QRectF(xFor(point.frame), area.bottom() - 2 - height,
                                    std::max(1.0, step - (step > 3 ? 1 : 0)), height));
        }
        if (cutoff > 0.0) {  // the threshold, as a faint line across
            const double y = area.bottom() - 2 - (area.height() - 4) * cutoff;
            painter.setPen(QPen(palette::LineSoft, 1, Qt::DashLine));
            painter.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
        }
        if (m_current >= first && m_current <= last) {
            const double x = xFor(m_current) + step / 2;
            painter.setPen(QPen(palette::TextPrimary, 1.5));
            painter.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
        }
    }

private:
    QVector<EvidencePoint> m_points;
    double m_threshold = 0.0;
    qint64 m_current = -1;
};

InsightPanel::InsightPanel(QWidget* parent) : QFrame(parent)
{
    setFixedWidth(352);
    // Scoped to this panel: an unscoped rule cascades onto every child and
    // strips buttons (the primary gradient included) of their background.
    setStyleSheet(QStringLiteral("InsightPanel { background: transparent; }"));

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 6, 0);
    m_tabs = new InspectorTabs(this);
    m_framePage = m_tabs->addPage(Glyph::Annotations, QStringLiteral("In frame"), buildFramePage(),
                                  QStringLiteral("What is annotated in this frame, and its edits"));
    m_queuePage = m_tabs->addPage(Glyph::Filter, QStringLiteral("Review"), buildQueuePage(),
                                  QStringLiteral("Unverified tracks, most doubtful first: A accepts, "
                                                 "R rejects"));
    m_switchPage = m_tabs->addPage(Glyph::Merge, QStringLiteral("ID switches"), buildSwitchPage(),
                                   QStringLiteral("Tracks that are probably the same animal"));
    m_confidencePage = m_tabs->addPage(Glyph::Analytics, QStringLiteral("Confidence"),
                                       buildConfidencePage(),
                                       QStringLiteral("How sure the detector was, over time"));
    outer->addWidget(m_tabs, 1);
    outer->addWidget(buildEvidenceCard());

    setEditingEnabled(false);
    setCurrentObservations({});
    setIdSwitches({});
    setConfidenceSeries({}, 0.0);
    setQuality(0, 0, 0, 0);
}

// ------------------------------------------------------------ In this frame

QWidget* InsightPanel::buildFramePage()
{
    auto* page = bare(nullptr);
    auto* column = new QVBoxLayout(page);
    column->setContentsMargins(0, 0, 0, 0);
    auto* body = card(page);
    column->addWidget(body);
    auto* layout = new QVBoxLayout(body);
    layout->setContentsMargins(8, 8, 8, 10);
    layout->setSpacing(8);

    m_editHint = typedLabel(
        QStringLiteral("Create or open a project so edits have somewhere durable to go."),
        "dim", body);
    m_editHint->setWordWrap(true);
    m_editHint->setContentsMargins(6, 2, 6, 0);
    layout->addWidget(m_editHint);

    m_observations = rowList(QStringLiteral("frameObservations"), body);
    m_observations->setItemDelegate(new ObservationDelegate(m_observations));
    // Shift / Ctrl pick several fish; right-click acts on them.
    m_observations->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_observations->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_observations, &QListWidget::customContextMenuRequested, this,
            [this](const QPoint& position) { showListMenu(m_observations, position); });
    connect(m_observations, &QListWidget::itemSelectionChanged, this,
            [this] { emit frameSelectionChanged(tracksIn(m_observations)); });
    m_observations->setMinimumHeight(kRow * 3 + 2);
    layout->addWidget(m_observations, 1);
    m_observationsEmpty = typedLabel(QStringLiteral("Nothing annotated in this frame."), "dim", body);
    m_observationsEmpty->setAlignment(Qt::AlignCenter);
    layout->addWidget(m_observationsEmpty, 1);

    layout->addWidget(divider(body));
    auto* editRow = new QHBoxLayout;
    editRow->setContentsMargins(0, 0, 0, 0);
    editRow->setSpacing(6);
    m_relabel = textButton(QStringLiteral("Relabel..."), body);
    m_relabel->setToolTip(QStringLiteral("Change the species of the selected annotation"));
    m_delete = textButton(QStringLiteral("Delete"), body);
    m_delete->setToolTip(QStringLiteral("Delete the selected annotation"));
    editRow->addWidget(m_relabel, 1);
    editRow->addWidget(m_delete, 1);
    // Edits save themselves (the status bar shows it); undo and redo sit
    // with the edits they reverse.
    m_undo = iconButton(Glyph::Undo, QStringLiteral("Undo (Ctrl+Z)"), body, "icon", 16);
    m_redo = iconButton(Glyph::Redo, QStringLiteral("Redo (Ctrl+Y)"), body, "icon", 16);
    editRow->insertWidget(0, m_redo);
    editRow->insertWidget(0, m_undo);
    layout->addLayout(editRow);

    connect(m_relabel, &QPushButton::clicked, this, [this] {
        const auto id = selectedObservationId();
        if (!id.isEmpty())
            emit relabelRequested(id);
    });
    connect(m_delete, &QPushButton::clicked, this, [this] {
        const auto id = selectedObservationId();
        if (!id.isEmpty())
            emit deleteRequested(id);
    });
    connect(m_observations, &QListWidget::currentItemChanged, this, [this] {
        const bool chosen = m_editingEnabled && m_observations->currentItem();
        m_relabel->setEnabled(chosen);
        m_delete->setEnabled(chosen);
        if (const qint64 track = selectedTrack(); track > 0)
            emit trackSelected(track);
    });
    m_observations->installEventFilter(this);
    connect(m_undo, &QPushButton::clicked, this, &InsightPanel::undoRequested);
    connect(m_redo, &QPushButton::clicked, this, &InsightPanel::redoRequested);
    return page;
}

// ------------------------------------------------------------ ID switches

QWidget* InsightPanel::buildSwitchPage()
{
    auto* content = bare(nullptr);
    auto* column = new QVBoxLayout(content);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(10);

    m_switchEmpty = typedLabel(
        QStringLiteral("No likely identity switches. A switch is a track that ends as another "
                       "begins close by with a similar box, which is often one animal the "
                       "tracker lost and picked up again."),
        "dim", content);
    m_switchEmpty->setWordWrap(true);
    m_switchEmpty->setContentsMargins(4, 0, 4, 0);
    column->addWidget(m_switchEmpty);

    m_switchContent = bare(content);
    auto* switchColumn = new QVBoxLayout(m_switchContent);
    switchColumn->setContentsMargins(0, 0, 0, 0);
    switchColumn->setSpacing(10);

    // The chosen candidate, with what to do about it.
    auto* chosen = card(m_switchContent, "alert");
    auto* chosenBody = new QVBoxLayout(chosen);
    chosenBody->setContentsMargins(14, 12, 14, 12);
    chosenBody->setSpacing(10);
    auto* head = new QHBoxLayout;
    head->setContentsMargins(0, 0, 0, 0);
    m_switchSummary = typedLabel(QStringLiteral("—"), "subtitle", chosen);
    head->addWidget(m_switchSummary);
    head->addStretch();
    m_switchBadge = new Badge(chosen);
    head->addWidget(m_switchBadge);
    chosenBody->addLayout(head);

    auto* stats = new QGridLayout;
    stats->setContentsMargins(0, 0, 0, 0);
    stats->setHorizontalSpacing(18);
    stats->setVerticalSpacing(1);
    m_switchAt = stat(stats, 0, QStringLiteral("At"), chosen);
    m_switchGap = stat(stats, 1, QStringLiteral("Gap"), chosen);
    m_switchSimilarity = stat(stats, 2, QStringLiteral("Similarity"), chosen);
    stats->setColumnStretch(3, 1);
    chosenBody->addLayout(stats);

    auto* actions = new QHBoxLayout;
    actions->setContentsMargins(0, 2, 0, 0);
    actions->setSpacing(8);
    m_merge = textButton(QStringLiteral("Merge tracks"), chosen, "primary");
    m_merge->setIcon(glyphIcon(Glyph::Merge, 15, Qt::white, Qt::white));
    m_merge->setToolTip(QStringLiteral("Join the two tracks into one"));
    m_reviewClip = textButton(QStringLiteral("Go to frame"), chosen);
    actions->addWidget(m_merge, 1);
    actions->addWidget(m_reviewClip, 1);
    chosenBody->addLayout(actions);
    switchColumn->addWidget(chosen);

    connect(m_merge, &QPushButton::clicked, this, [this] {
        if (m_selectedSwitch >= 0 && m_selectedSwitch < int(m_candidates.size())) {
            const auto& candidate = m_candidates[std::size_t(m_selectedSwitch)];
            emit mergeTracksRequested(candidate.endingTrack, candidate.startingTrack);
        }
    });
    connect(m_reviewClip, &QPushButton::clicked, this, [this] {
        if (m_selectedSwitch >= 0 && m_selectedSwitch < int(m_candidates.size()))
            emit frameRequested(int(m_candidates[std::size_t(m_selectedSwitch)].atMs));
    });

    // Every candidate; choosing one shows it above.
    auto* listHead = new QHBoxLayout;
    listHead->setContentsMargins(2, 4, 2, 0);
    listHead->addWidget(sectionLabel(QStringLiteral("All candidates"), m_switchContent));
    listHead->addStretch();
    m_switchListTitle = typedLabel(QString(), "dim", m_switchContent);
    listHead->addWidget(m_switchListTitle);
    switchColumn->addLayout(listHead);
    auto* listCard = card(m_switchContent);
    auto* listBody = new QVBoxLayout(listCard);
    listBody->setContentsMargins(6, 6, 6, 6);
    m_switchList = rowList(QStringLiteral("switchCandidates"), listCard);
    m_switchList->setItemDelegate(new SwitchDelegate(m_switchList));
    m_switchList->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    m_switchList->setToolTip(QStringLiteral("Click to inspect; double-click to go there"));
    connect(m_switchList, &QListWidget::currentRowChanged, this, &InsightPanel::showSwitch);
    connect(m_switchList, &QListWidget::itemDoubleClicked, this, [this] {
        if (m_selectedSwitch >= 0 && m_selectedSwitch < int(m_candidates.size()))
            emit frameRequested(int(m_candidates[std::size_t(m_selectedSwitch)].atMs));
    });
    listBody->addWidget(m_switchList);
    switchColumn->addWidget(listCard);
    column->addWidget(m_switchContent);
    column->addStretch();
    return scrollPage(content, nullptr);
}

void InsightPanel::setIdSwitches(const std::vector<analytics::IdSwitchCandidate>& candidates)
{
    m_candidates = candidates;
    const bool any = !m_candidates.empty();
    m_switchEmpty->setVisible(!any);
    m_switchContent->setVisible(any);
    m_tabs->setPageCount(m_switchPage, int(m_candidates.size()));
    m_tabs->setPageEnabled(m_switchPage, any);

    const int keep = std::clamp(m_selectedSwitch, 0, std::max(0, int(m_candidates.size()) - 1));
    {
        const QSignalBlocker blocker(m_switchList);
        m_switchList->clear();
        for (const auto& candidate : m_candidates) {
            auto* item = new QListWidgetItem(QStringLiteral("Track %1  →  %2")
                                                 .arg(candidate.endingTrack)
                                                 .arg(candidate.startingTrack),
                                             m_switchList);
            item->setData(kTrailingRole, QStringLiteral("%1   %2")
                                             .arg(shortClock(candidate.atMs),
                                                  percent(candidate.similarity)));
        }
        m_switchList->setFixedHeight(int(m_candidates.size()) * kRow + 2);
    }
    m_switchListTitle->setText(any ? QString::number(m_candidates.size()) : QString());
    m_selectedSwitch = -1;
    if (any) {
        m_switchList->setCurrentRow(keep);
        showSwitch(keep);
    }
}

void InsightPanel::showSwitch(int index)
{
    if (index < 0 || index >= int(m_candidates.size()) || index == m_selectedSwitch)
        return;
    m_selectedSwitch = index;
    const auto& candidate = m_candidates[std::size_t(index)];
    m_switchSummary->setText(QStringLiteral("Track %1  →  Track %2")
                                 .arg(candidate.endingTrack)
                                 .arg(candidate.startingTrack));
    m_switchAt->setText(shortClock(candidate.atMs));
    m_switchGap->setText(QStringLiteral("%1 s").arg(candidate.gapMs / 1000.0, 0, 'f', 1));
    m_switchSimilarity->setText(percent(candidate.similarity));
    const bool strong = candidate.similarity > 0.8;
    m_switchBadge->setText(strong ? QStringLiteral("Likely") : QStringLiteral("Worth a look"));
    m_switchBadge->setAccent(strong ? palette::Warning : palette::TextSecondary);
}

// ------------------------------------------------------------- Confidence

QWidget* InsightPanel::buildConfidencePage()
{
    auto* content = bare(nullptr);
    auto* column = new QVBoxLayout(content);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(10);

    auto* chartCard = card(content);
    auto* chartBody = new QVBoxLayout(chartCard);
    chartBody->setContentsMargins(12, 12, 12, 12);
    chartBody->setSpacing(8);
    chartBody->addWidget(sectionLabel(QStringLiteral("Mean confidence over time"), chartCard));
    m_confidenceChart = new LineChart(chartCard);
    m_confidenceChart->setEmptyText(QStringLiteral("Open a sequence"));
    m_confidenceChart->setMinimumHeight(170);
    chartBody->addWidget(m_confidenceChart);
    column->addWidget(chartCard);

    auto* figuresCard = card(content);
    auto* figures = new QGridLayout(figuresCard);
    figures->setContentsMargins(14, 12, 14, 12);
    figures->setHorizontalSpacing(18);
    figures->setVerticalSpacing(1);
    m_meanConfidence = stat(figures, 0, QStringLiteral("Mean"), figuresCard);
    m_lowConfidence = stat(figures, 1, QStringLiteral("Below 0.5"), figuresCard);
    m_verified = stat(figures, 2, QStringLiteral("Verified"), figuresCard);
    m_lowConfidence->setToolTip(QStringLiteral("Share of boxes the detector was less than 50% sure of"));
    m_verified->setToolTip(QStringLiteral("Share of boxes a reviewer has confirmed"));
    figures->setColumnStretch(3, 1);
    column->addWidget(figuresCard);

    auto* note = typedLabel(
        QStringLiteral("Dips mark stretches worth reviewing first: murky water, crowding or "
                       "unfamiliar species. Use Minimum confidence in the left rail to hide "
                       "weak boxes."),
        "dim", content);
    note->setWordWrap(true);
    note->setContentsMargins(4, 0, 4, 0);
    column->addWidget(note);
    column->addStretch();
    return scrollPage(content, nullptr);
}

void InsightPanel::setConfidenceSeries(const QVector<double>& values, double latest)
{
    ChartSeries series;
    series.name = QStringLiteral("Mean confidence");
    series.color = palette::Accent;
    series.filled = true;
    series.values = values;
    m_confidenceChart->setSeries({series});
    m_confidenceChart->setValueBadge(values.isEmpty() ? QString()
                                                      : QString::number(latest, 'f', 2));
    m_tabs->setPageEnabled(m_confidencePage, !values.isEmpty());
}

void InsightPanel::setQuality(double meanConfidence, double lowConfidenceShare,
                              double verifiedShare, int observations)
{
    const bool any = observations > 0;
    m_meanConfidence->setText(any ? QString::number(meanConfidence, 'f', 2) : QStringLiteral("—"));
    m_lowConfidence->setText(any ? percent(lowConfidenceShare) : QStringLiteral("—"));
    m_lowConfidence->setStyleSheet(QStringLiteral("font-weight:600;color:%1")
                                       .arg((any && lowConfidenceShare > 0.25 ? palette::Warning
                                                                              : palette::TextPrimary)
                                                .name()));
    m_verified->setText(any ? percent(verifiedShare) : QStringLiteral("—"));
}

// ------------------------------------------------------- Shared plumbing

QString InsightPanel::selectedObservationId() const
{
    auto* item = m_observations->currentItem();
    return item ? item->data(Qt::UserRole).toString() : QString();
}

void InsightPanel::setTrackQuality(QHash<qint64, aquatrack::application::TrackQuality> tracks,
                                   double threshold)
{
    m_trackQuality = std::move(tracks);
    m_threshold = threshold;
    rebuildQueue();
}

// ------------------------------------------------------------ Review queue

QWidget* InsightPanel::buildQueuePage()
{
    auto* page = bare(nullptr);
    auto* column = new QVBoxLayout(page);
    column->setContentsMargins(0, 0, 0, 0);
    auto* body = card(page);
    column->addWidget(body);
    auto* layout = new QVBoxLayout(body);
    layout->setContentsMargins(8, 8, 8, 10);
    layout->setSpacing(8);
    auto* hint = typedLabel(QStringLiteral("Unverified tracks, most doubtful first. Pick one to see "
                                           "it on its best frame, then A to accept or R to reject; "
                                           "the next one follows. Shift or Ctrl picks several; "
                                           "right-click for more. Ctrl+Z undoes."),
                            "dim", body);
    hint->setWordWrap(true);
    hint->setContentsMargins(6, 2, 6, 0);
    layout->addWidget(hint);
    m_queue = rowList(QStringLiteral("reviewQueue"), body);
    m_queue->setItemDelegate(new ObservationDelegate(m_queue));
    m_queue->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_queue->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_queue, &QListWidget::customContextMenuRequested, this,
            [this](const QPoint& position) { showListMenu(m_queue, position); });
    layout->addWidget(m_queue, 1);
    m_queueEmpty = typedLabel(QStringLiteral("Every track is verified, or none is loaded."), "dim", body);
    m_queueEmpty->setAlignment(Qt::AlignCenter);
    m_queueEmpty->setWordWrap(true);
    layout->addWidget(m_queueEmpty, 1);
    // Bulk verdicts: one undo step each; the page asks before accepting
    // tracks nobody has looked at.
    auto* bulk = new QHBoxLayout;
    bulk->setContentsMargins(0, 0, 0, 0);
    bulk->setSpacing(6);
    m_acceptReliable = textButton(QStringLiteral("Accept all reliable"), body);
    m_acceptReliable->setToolTip(QStringLiteral("Verify every track rated Reliable"));
    m_acceptAll = textButton(QStringLiteral("Accept all"), body);
    m_acceptAll->setToolTip(QStringLiteral("Verify every unverified track, doubtful ones included"));
    bulk->addWidget(m_acceptReliable, 1);
    bulk->addWidget(m_acceptAll, 1);
    layout->addLayout(bulk);
    connect(m_acceptReliable, &QPushButton::clicked, this, [this] { emit bulkAcceptRequested(true); });
    connect(m_acceptAll, &QPushButton::clicked, this, [this] { emit bulkAcceptRequested(false); });
    // Picking a track shows it; Enter (or a double click) goes there again.
    connect(m_queue, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* item) {
        if (!item)
            return;
        const qint64 track = item->data(kTrackRole).toLongLong();
        emit trackSelected(track);
        emit trackRequested(track);
    });
    connect(m_queue, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
        emit trackRequested(item->data(kTrackRole).toLongLong());
    });
    m_queue->installEventFilter(this);
    return page;
}

void InsightPanel::rebuildQueue()
{
    QVector<const aquatrack::application::TrackQuality*> pending;
    for (auto it = m_trackQuality.cbegin(); it != m_trackQuality.cend(); ++it)
        if (it->reliability != aquatrack::application::TrackReliability::Verified)
            pending.push_back(&it.value());
    std::sort(pending.begin(), pending.end(), [](const auto* left, const auto* right) {
        return left->score != right->score ? left->score < right->score
                                           : left->trackId < right->trackId;
    });

    const qint64 previous = m_queue->currentItem()
                                ? m_queue->currentItem()->data(kTrackRole).toLongLong()
                                : 0;
    int doubtful = 0;
    {
        const QSignalBlocker blocker(m_queue);
        m_queue->clear();
        for (const auto* track : pending) {
            if (track->reliability != aquatrack::application::TrackReliability::Reliable)
                ++doubtful;
            auto* item = new QListWidgetItem(QStringLiteral("ID %1").arg(track->trackId));
            item->setData(kTrackRole, track->trackId);
            item->setData(kColourRole, trackColor(int(track->trackId)));
            item->setData(kSpeciesRole, QStringLiteral("%1 frames").arg(track->boxes));
            item->setData(kConfidenceRole, track->score);
            item->setData(kReliabilityRole, int(track->reliability));
            item->setToolTip(QStringLiteral("Track score %1 (0-1): how far it can be trusted "
                                            "before review.")
                                 .arg(track->score, 0, 'f', 2));
            m_queue->addItem(item);
            if (!m_advanceQueue && track->trackId == previous)
                m_queue->setCurrentItem(item);
        }
    }
    m_tabs->setPageCount(m_queuePage, doubtful);
    m_queue->setVisible(!pending.isEmpty());
    m_queueEmpty->setVisible(pending.isEmpty());
    m_reliableCount = int(pending.size()) - doubtful;
    m_acceptReliable->setText(QStringLiteral("Accept all reliable (%1)").arg(m_reliableCount));
    m_acceptAll->setText(QStringLiteral("Accept all (%1)").arg(pending.size()));
    m_acceptReliable->setEnabled(m_editingEnabled && m_reliableCount > 0);
    m_acceptAll->setEnabled(m_editingEnabled && !pending.isEmpty());
    // After a verdict, move on to whatever now sits where the decided track was.
    if (m_advanceQueue) {
        m_advanceQueue = false;
        if (m_queue->count() > 0)
            m_queue->setCurrentRow(std::clamp(m_queueRow, 0, m_queue->count() - 1));
    }
}

qint64 InsightPanel::selectedTrack() const
{
    auto* item = m_observations->currentItem();
    return item ? item->data(kTrackRole).toLongLong() : 0;
}

QList<qint64> InsightPanel::tracksIn(const QListWidget* list) const
{
    QList<qint64> tracks;
    // The current row first: it is the one the evidence card shows.
    if (auto* current = list->currentItem(); current && current->isSelected())
        tracks << current->data(kTrackRole).toLongLong();
    for (const auto* item : list->selectedItems())
        if (const qint64 track = item->data(kTrackRole).toLongLong(); !tracks.contains(track))
            tracks << track;
    if (tracks.isEmpty() && list->currentItem())
        tracks << list->currentItem()->data(kTrackRole).toLongLong();
    tracks.removeAll(0);
    return tracks;
}

QList<qint64> InsightPanel::selectedFrameTracks() const
{
    return tracksIn(m_observations);
}

void InsightPanel::decide(QListWidget* list, bool accept)
{
    const auto tracks = tracksIn(list);
    if (tracks.isEmpty() || !m_editingEnabled)
        return;
    if (list == m_queue) {  // carry on from the first decided row
        int first = list->count();
        for (const auto* item : list->selectedItems())
            first = std::min(first, list->row(item));
        m_advanceQueue = true;
        m_queueRow = first < list->count() ? first : list->currentRow();
    }
    emit accept ? acceptTracksRequested(tracks) : rejectTracksRequested(tracks);
}

bool InsightPanel::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::KeyPress && (watched == m_queue || watched == m_observations)) {
        // A and R are window shortcuts (ReviewPage -> decideSelection);
        // Delete in the queue rejects too.
        const int key = static_cast<QKeyEvent*>(event)->key();
        if (watched == m_queue && key == Qt::Key_Delete && m_editingEnabled &&
            !tracksIn(m_queue).isEmpty()) {
            decide(m_queue, false);
            return true;
        }
    }
    return QFrame::eventFilter(watched, event);
}

void InsightPanel::showListMenu(QListWidget* list, const QPoint& position)
{
    // Right-click on an unselected row picks just that row, as file
    // managers do; on a selected row the whole selection is acted on.
    if (auto* item = list->itemAt(position); item && !item->isSelected()) {
        list->clearSelection();
        list->setCurrentItem(item);
    }
    const auto tracks = tracksIn(list);
    if (tracks.isEmpty())
        return;
    const bool single = tracks.size() == 1;
    const QString what = single ? QStringLiteral("track %1").arg(tracks.first())
                                : QStringLiteral("%1 tracks").arg(tracks.size());
    QMenu menu(this);
    auto* accept = menu.addAction(QStringLiteral("Accept %1\tA").arg(what));
    auto* reject = menu.addAction(QStringLiteral("Reject %1\tR").arg(what));
    accept->setEnabled(m_editingEnabled);
    reject->setEnabled(m_editingEnabled);
    QAction* best = nullptr;
    QAction* relabel = nullptr;
    QAction* removeBox = nullptr;
    if (single) {
        menu.addSeparator();
        best = menu.addAction(QStringLiteral("Go to its best frame"));
        if (list == m_observations && list->currentItem()) {
            relabel = menu.addAction(QStringLiteral("Relabel species…"));
            removeBox = menu.addAction(QStringLiteral("Delete this box only"));
            relabel->setEnabled(m_editingEnabled);
            removeBox->setEnabled(m_editingEnabled);
        }
    }
    menu.addSeparator();
    auto* copy = menu.addAction(single ? QStringLiteral("Copy track ID") : QStringLiteral("Copy track IDs"));

    QAction* chosen = menu.exec(list->viewport()->mapToGlobal(position));
    if (!chosen)
        return;
    if (chosen == accept || chosen == reject) {
        decide(list, chosen == accept);
    } else if (chosen == best) {
        emit trackRequested(tracks.first());
    } else if (chosen == relabel || chosen == removeBox) {
        const QString id = list->currentItem()->data(Qt::UserRole).toString();
        emit chosen == relabel ? relabelRequested(id) : deleteRequested(id);
    } else if (chosen == copy) {
        QStringList ids;
        for (const qint64 track : tracks)
            ids << QString::number(track);
        QGuiApplication::clipboard()->setText(ids.join(QStringLiteral(", ")));
    }
}

void InsightPanel::decideSelection(bool accept)
{
    if (!m_editingEnabled)
        return;
    if (m_queue->hasFocus() && !tracksIn(m_queue).isEmpty())
        decide(m_queue, accept);
    else if (!tracksIn(m_observations).isEmpty())
        decide(m_observations, accept);
    else if (m_evidenceTrack > 0)
        emit accept ? acceptTracksRequested({m_evidenceTrack}) : rejectTracksRequested({m_evidenceTrack});
}

void InsightPanel::selectAllInFrame()
{
    m_observations->selectAll();
}

void InsightPanel::stepQueue(int delta)
{
    if (m_queue->count() == 0)
        return;
    const int current = m_queue->currentRow();
    const int row = current < 0 ? (delta > 0 ? 0 : m_queue->count() - 1)
                                : std::clamp(current + delta, 0, m_queue->count() - 1);
    m_queue->clearSelection();
    m_queue->setCurrentRow(row);  // jumps to the track's best frame
    m_tabs->setCurrentPage(m_queuePage);
}

int InsightPanel::queueSize() const
{
    return m_queue->count();
}

void InsightPanel::toggleTrack(qint64 track)
{
    for (int row = 0; row < m_observations->count(); ++row) {
        auto* item = m_observations->item(row);
        if (item->data(kTrackRole).toLongLong() != track)
            continue;
        if (item->isSelected()) {
            item->setSelected(false);
        } else {
            m_observations->setCurrentItem(item, QItemSelectionModel::Select);
        }
        return;
    }
}

// ------------------------------------------------------------ Evidence card

QWidget* InsightPanel::buildEvidenceCard()
{
    m_evidence = card(this);
    auto* layout = new QVBoxLayout(m_evidence);
    layout->setContentsMargins(12, 10, 12, 12);
    layout->setSpacing(6);
    m_evidenceTitle = typedLabel(QString(), "body", m_evidence);
    m_evidenceTitle->setTextFormat(Qt::RichText);
    layout->addWidget(m_evidenceTitle);
    m_evidenceStrip = new EvidenceStrip(m_evidence);
    m_evidenceStrip->setToolTip(QStringLiteral(
        "Each bar is a frame where this fish was seen, as tall as its score: blue detected, grey "
        "kept by the tracker under the threshold (dashed line), green verified. Gaps are frames "
        "where it was lost. The white line is the frame on screen."));
    layout->addWidget(m_evidenceStrip);
    m_evidenceFacts = typedLabel(QString(), "dim", m_evidence);
    m_evidenceFacts->setWordWrap(true);
    layout->addWidget(m_evidenceFacts);
    auto* actions = new QHBoxLayout;
    actions->setContentsMargins(0, 2, 0, 0);
    actions->setSpacing(6);
    m_accept = textButton(QStringLiteral("Accept track  (A)"), m_evidence);
    m_accept->setToolTip(QStringLiteral("Verify every box of this track: it is one real fish"));
    m_reject = textButton(QStringLiteral("Reject track  (R)"), m_evidence);
    m_reject->setToolTip(QStringLiteral("Delete every box of this track: not a fish"));
    actions->addWidget(m_accept, 1);
    actions->addWidget(m_reject, 1);
    layout->addLayout(actions);
    // The card's buttons decide the fish it shows.
    const auto decide = [this](bool accept) {
        const qint64 track = m_evidenceTrack;
        if (track <= 0)
            return;
        if (m_queue->currentItem() && m_queue->currentItem()->data(kTrackRole).toLongLong() == track) {
            m_advanceQueue = true;
            m_queueRow = m_queue->currentRow();
        }
        emit accept ? acceptTracksRequested({track}) : rejectTracksRequested({track});
    };
    connect(m_accept, &QPushButton::clicked, this, [decide] { decide(true); });
    connect(m_reject, &QPushButton::clicked, this, [decide] { decide(false); });
    m_evidence->hide();
    return m_evidence;
}

void InsightPanel::setTrackEvidence(qint64 track, QVector<EvidencePoint> points)
{
    const auto quality = m_trackQuality.constFind(track);
    if (points.isEmpty() || quality == m_trackQuality.cend()) {
        m_evidenceTrack = 0;
        m_evidence->hide();
        setEditingEnabled(m_editingEnabled);
        return;
    }
    m_evidenceTrack = track;
    const QString verdict = aquatrack::application::reliabilityName(quality->reliability);
    m_evidenceTitle->setText(
        QStringLiteral("<b>Track %1</b> &nbsp;<span style='color:%2'>%3</span>"
                       " &nbsp;<span style='color:%4'>score %5</span>")
            .arg(track)
            .arg(reliabilityColour(quality->reliability).name(), verdict,
                 palette::TextDim.name())
            .arg(quality->score, 0, 'f', 2));
    m_evidenceStrip->setPoints(points, m_threshold);

    const qint64 span = quality->lastFrame - quality->firstFrame + 1;
    QStringList facts;
    facts << QStringLiteral("Seen in %1 of the %2 frames it spans (%3%): %4 detected, %5 kept by "
                            "the tracker%6. Best score %7, on frame %8.")
                 .arg(quality->boxes)
                 .arg(span)
                 .arg(qRound(quality->coverage * 100))
                 .arg(quality->detected)
                 .arg(quality->kept)
                 .arg(quality->verified > 0 ? QStringLiteral(", %1 verified").arg(quality->verified)
                                            : QString())
                 .arg(quality->peakConfidence, 0, 'f', 2)
                 .arg(quality->bestFrame);
    // Identity: does this track look like the continuation of another?
    for (const auto& candidate : m_candidates) {
        if (candidate.endingTrack == track)
            facts << QStringLiteral("Possibly the same fish as track %1, which starts %2 s after "
                                    "this one ends (similarity %3).")
                         .arg(candidate.startingTrack)
                         .arg(candidate.gapMs / 1000.0, 0, 'f', 1)
                         .arg(candidate.similarity, 0, 'f', 2);
        else if (candidate.startingTrack == track)
            facts << QStringLiteral("Possibly a continuation of track %1, which ends %2 s before "
                                    "this one starts (similarity %3).")
                         .arg(candidate.endingTrack)
                         .arg(candidate.gapMs / 1000.0, 0, 'f', 1)
                         .arg(candidate.similarity, 0, 'f', 2);
    }
    m_evidenceFacts->setText(facts.join(QStringLiteral("\n")));
    m_evidence->show();
    setEditingEnabled(m_editingEnabled);
}

void InsightPanel::selectTrack(qint64 track)
{
    if (selectedTrack() == track)
        return;
    const QSignalBlocker blocker(m_observations);  // the caller already knows
    m_observations->clearSelection();
    m_observations->setCurrentItem(nullptr);
    for (int row = 0; track > 0 && row < m_observations->count(); ++row)
        if (m_observations->item(row)->data(kTrackRole).toLongLong() == track) {
            m_observations->setCurrentRow(row);
            break;
        }
    const bool chosen = m_editingEnabled && m_observations->currentItem();
    m_relabel->setEnabled(chosen);
    m_delete->setEnabled(chosen);
}

void InsightPanel::setCurrentFrame(qint64 frame)
{
    m_evidenceStrip->setCurrentFrame(frame);
}

void InsightPanel::setCurrentObservations(
    const std::vector<aquatrack::domain::Observation>& observations)
{
    // The selection is kept by fish (track), not by box: a box belongs to one
    // frame, so selected fish stay selected from frame to frame while they
    // are in view. The rebuild runs silently (it happens on every frame of
    // playback); listeners hear once, and only if the selection changed.
    const QList<qint64> before = tracksIn(m_observations);
    const QSet<qint64> wanted(before.cbegin(), before.cend());
    const qint64 currentTrack = selectedTrack();
    const QSignalBlocker blocker(m_observations);
    m_observations->clear();
    for (const auto& observation : observations) {
        auto* item = new QListWidgetItem(QStringLiteral("ID %1 %2")
                                             .arg(observation.localTrackId)
                                             .arg(QString::fromStdString(observation.className)));
        item->setData(Qt::UserRole, QString::fromStdString(observation.id));
        item->setData(kColourRole, trackColor(int(observation.localTrackId)));
        item->setData(kTrackRole, qlonglong(observation.localTrackId));
        item->setData(kSpeciesRole, QString::fromStdString(observation.className));
        item->setData(kConfidenceRole, double(observation.confidence));
        item->setData(kVerifiedRole, observation.humanVerified);
        const bool kept = m_threshold > 0.0 && !observation.humanVerified &&
                          double(observation.confidence) < m_threshold;
        item->setData(kKeptRole, kept);
        QStringList tip;
        tip << (observation.humanVerified ? QStringLiteral("Verified by a reviewer")
                                          : QStringLiteral("Not verified yet"));
        if (kept)
            tip << QStringLiteral("Scored %1, under the detection threshold %2: kept by the "
                                  "tracker to follow this fish.")
                       .arg(observation.confidence, 0, 'f', 2)
                       .arg(m_threshold, 0, 'f', 2);
        const auto quality = m_trackQuality.constFind(observation.localTrackId);
        item->setData(kReliabilityRole, quality == m_trackQuality.cend() ? -1 : int(quality->reliability));
        if (quality != m_trackQuality.cend())
            tip << QStringLiteral("Track %1: %2 (score %3). Seen in %4 frames, %5 detected and "
                                  "%6 kept by the tracker; best scores %7; present in %8% of "
                                  "the frames it spans.")
                       .arg(quality->trackId)
                       .arg(aquatrack::application::reliabilityName(quality->reliability))
                       .arg(quality->score, 0, 'f', 2)
                       .arg(quality->boxes)
                       .arg(quality->detected)
                       .arg(quality->kept)
                       .arg(quality->peakConfidence, 0, 'f', 2)
                       .arg(qRound(quality->coverage * 100));
        item->setToolTip(tip.join(QStringLiteral("\n")));
        m_observations->addItem(item);
        if (observation.localTrackId == currentTrack)
            m_observations->setCurrentItem(item, QItemSelectionModel::NoUpdate);
        if (wanted.contains(observation.localTrackId))
            item->setSelected(true);
    }
    // A track picked in the review queue: select it once its frame is up
    // (heard, so the evidence card and picture follow).
    if (m_focusTrack > 0)
        for (int row = 0; row < m_observations->count(); ++row)
            if (m_observations->item(row)->data(kTrackRole).toLongLong() == m_focusTrack) {
                m_observations->blockSignals(false);  // (the blocker restores it at the end)
                m_observations->setCurrentRow(row);
                m_observations->blockSignals(true);
                m_focusTrack = 0;
                break;
            }
    if (const QList<qint64> after = tracksIn(m_observations); after != before)
        emit frameSelectionChanged(after);
    m_observations->setVisible(!observations.empty());
    m_observationsEmpty->setVisible(observations.empty());
    m_tabs->setPageCount(m_framePage, int(observations.size()));
    const bool chosen = m_editingEnabled && m_observations->currentItem();
    m_relabel->setEnabled(chosen);
    m_delete->setEnabled(chosen);
}

void InsightPanel::setEditingEnabled(bool enabled)
{
    m_editingEnabled = enabled;
    const bool chosen = enabled && m_observations->currentItem();
    m_relabel->setEnabled(chosen);
    m_delete->setEnabled(chosen);
    m_accept->setEnabled(enabled && m_evidenceTrack > 0);
    m_reject->setEnabled(enabled && m_evidenceTrack > 0);
    m_acceptReliable->setEnabled(enabled && m_reliableCount > 0);
    m_acceptAll->setEnabled(enabled && m_queue->count() > 0);
    m_merge->setEnabled(enabled);
    m_merge->setToolTip(enabled ? QStringLiteral("Join the two tracks into one")
                                : QStringLiteral("Create or open a project to edit tracks"));
    m_observations->setEnabled(enabled);
    m_editHint->setVisible(!enabled);
}

void InsightPanel::setHistoryState(bool canUndo, bool canRedo, bool dirty)
{
    Q_UNUSED(dirty);  // saving is automatic, shown in the status bar
    m_undo->setEnabled(m_editingEnabled && canUndo);
    m_redo->setEnabled(m_editingEnabled && canRedo);
}
