#include "ui/review/right/InsightPanel.h"

#include "ui/review/right/DetectorBar.h"

#include "ui/AppTheme.h"
#include "ui/common/Glyphs.h"
#include "ui/common/InspectorSections.h"
#include "ui/common/Widgets.h"
#include "ui/common/ContextMenu.h"

#include <QCheckBox>
#include <QLocale>
#include <QDateTime>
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
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

using namespace aquatrack::ui;
namespace analytics = aquatrack::analytics;

namespace {

constexpr int kRow = 30;
constexpr int kListEnd = 12;  // from the list's edge to its figures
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

// What a list holds, and the name of its right-hand column.
QWidget* listHead(QLabel*& summary, QWidget* parent)
{
    auto* head = bare(parent);
    auto* row = new QHBoxLayout(head);
    row->setContentsMargins(12, 4, kListEnd, 4);
    summary = typedLabel(QString(), "small", head);
    row->addWidget(summary);
    row->addStretch();
    row->addWidget(typedLabel(QStringLiteral("Score"), "dim", head));
    return head;
}

// Keeps a heading over its figures when the scroll bar takes some width.
void followScrollBar(QWidget* head, QListWidget* list)
{
    auto* bar = list->verticalScrollBar();
    QObject::connect(bar, &QScrollBar::rangeChanged, head, [head, bar](int, int most) {
        head->layout()->setContentsMargins(12, 4, kListEnd + (most > 0 ? bar->sizeHint().width() : 0), 4);
    });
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
    painter->drawRoundedRect(row, 8, 8);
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
        painter->drawRoundedRect(QRectF(x, row.center().y() - 5, 10, 10), 4, 4);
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
            small.setPixelSize(11);
            painter->setFont(small);
            const QString label = QStringLiteral("kept");
            const int width = QFontMetrics(small).horizontalAdvance(label);
            painter->drawText(QRectF(right - width, row.top(), width, row.height()),
                              Qt::AlignRight | Qt::AlignVCenter, label);
            right -= width + 8;
            painter->setFont(font);
        }
        // A checked box only gets its tick (below); the rest say how far the
        // track can be trusted, so what needs a look stands out.
        const int level = index.data(kReliabilityRole).toInt();
        if (!verified && level >= 0) {
            const auto reliability = aquatrack::application::TrackReliability(level);
            // The rest of the track is checked; this box was missed.
            const bool missed = reliability == aquatrack::application::TrackReliability::Verified;
            QFont small = font;
            small.setPixelSize(11);
            small.setWeight(QFont::DemiBold);
            const QString text = missed ? QStringLiteral("Not checked")
                                        : aquatrack::application::reliabilityName(reliability);
            const int width = QFontMetrics(small).horizontalAdvance(text) + 10;
            const QRectF chip(right - width, row.center().y() - 8, width, 16);
            const QColor tone = missed ? palette::Warning : reliabilityColour(reliability);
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
// The two boxes of a possible duplicate, enlarged: the one that would stay is
// solid, the one that would go is dashed.
class InsightPanel::PairPicture final : public QWidget {
public:
    explicit PairPicture(QWidget* parent) : QWidget(parent)
    {
        setProperty("role", "bare");
        setMinimumHeight(96);
        setMaximumHeight(210);
    }

    void setBoxes(const QRectF& keep, const QRectF& drop, const QColor& keepColour, const QColor& dropColour)
    {
        m_keep = keep;
        m_drop = drop;
        m_keepColour = keepColour;
        m_dropColour = dropColour;
        update();
    }
    void setImage(const QImage& image, const QSize& sourceSize)
    {
        m_image = image;
        m_source = sourceSize.isEmpty() ? image.size() : sourceSize;
        update();
    }
    [[nodiscard]] QSize sizeHint() const override { return {0, 210}; }
    [[nodiscard]] bool hasImage() const { return !m_image.isNull(); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        QPainterPath frame;
        frame.addRoundedRect(QRectF(rect()), 6, 6);
        painter.setClipPath(frame);
        painter.fillRect(rect(), palette::Sunken);
        if (m_image.isNull() || m_keep.isEmpty()) {
            painter.setPen(palette::TextDim);
            painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("Loading the picture\u2026"));
            return;
        }
        // Both boxes with some water around them, in the shape of this widget.
        const QRectF both = m_keep.united(m_drop);
        const qreal shape = qreal(width()) / height();
        const qreal tall = std::max(both.height() * 1.7, both.width() * 1.7 / shape);
        QRectF part(0, 0, tall * shape, tall);
        part.moveCenter(both.center());
        // No empty margin beyond the picture for a fish at its edge.
        const auto within = [](qreal start, qreal length, qreal limit) {
            return length >= limit ? (limit - length) / 2 : std::clamp(start, 0.0, limit - length);
        };
        part.moveTo(within(part.left(), part.width(), m_source.width()),
                    within(part.top(), part.height(), m_source.height()));
        const qreal scale = height() / part.height();
        painter.translate(-part.topLeft() * scale);
        painter.drawImage(QRectF(0, 0, m_source.width() * scale, m_source.height() * scale), m_image);
        const auto box = [&](const QRectF& area, const QColor& colour, Qt::PenStyle style) {
            const QRectF at(area.topLeft() * scale, area.size() * scale);
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(QColor(0, 0, 0, 150), 4));
            painter.drawRect(at);
            painter.setPen(QPen(colour, 2, style));
            painter.drawRect(at);
        };
        box(m_drop, m_dropColour, Qt::DashLine);
        box(m_keep, m_keepColour, Qt::SolidLine);
    }

private:
    QImage m_image;
    QSize m_source;
    QRectF m_keep;
    QRectF m_drop;
    QColor m_keepColour;
    QColor m_dropColour;
};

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
        painter.drawRoundedRect(area, 4, 4);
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
    setFixedWidth(344);
    // Scoped to this panel: an unscoped rule cascades onto every child and
    // strips buttons (the primary gradient included) of their background.
    setStyleSheet(QStringLiteral("InsightPanel { background: transparent; }"));

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(12);
    // Every section is in one card.
    auto* panel = card(this);
    auto* panelBody = new QVBoxLayout(panel);
    panelBody->setContentsMargins(1, 1, 1, 1);
    m_sections = new InspectorSections(panel);
    panelBody->setSpacing(0);
    panelBody->addWidget(m_sections, 1);
    m_detectorBar = new DetectorBar(panel);
    panelBody->addWidget(m_detectorBar);
    m_framePage = m_sections->addPage(QStringLiteral("frame"), QStringLiteral("In frame"), buildFramePage(),
                                  QStringLiteral("What is annotated in this frame, and its edits"));
    m_queuePage = m_sections->addPage(QStringLiteral("queue"), QStringLiteral("To check"), buildQueuePage(),
                                  QStringLiteral("Unverified tracks, most doubtful first: A accepts, "
                                                 "R rejects"));
    m_switchPage = m_sections->addPage(QStringLiteral("switches"), QStringLiteral("ID switches"), buildSwitchPage(),
                                   QStringLiteral("Tracks that are probably the same animal"));
    m_duplicatePage = m_sections->addPage(QStringLiteral("duplicates"), QStringLiteral("Duplicates"), buildDuplicatePage(),
                                      QStringLiteral("Fish that may have been boxed twice"));
    connect(m_sections, &InspectorSections::currentPageChanged, this, [this](int page) {
        if (page != m_duplicatePage)
            return;
        m_pairList->setFocus();
        emit duplicateShown();
    });
    outer->addWidget(panel, 1);
    outer->addWidget(buildEvidenceCard());

    setEditingEnabled(false);
    setCurrentObservations({});
    setIdSwitches({});
    setDuplicates({});
    setUncheckedBoxes(0);
}

// ------------------------------------------------------------ In this frame

QWidget* InsightPanel::buildFramePage()
{
    auto* page = bare(nullptr);
    auto* column = new QVBoxLayout(page);
    column->setContentsMargins(0, 0, 0, 0);
    auto* body = bare(page);
    column->addWidget(body);
    auto* layout = new QVBoxLayout(body);
    layout->setContentsMargins(8, 8, 4, 8);
    layout->setSpacing(4);

    m_editHint = typedLabel(
        QStringLiteral("Your edits are saved in a project. Create or open one first."),
        "dim", body);
    m_editHint->setWordWrap(true);
    m_editHint->setContentsMargins(8, 2, 8, 0);
    layout->addWidget(m_editHint);

    m_frameHead = listHead(m_frameSummary, body);
    layout->addWidget(m_frameHead);
    m_observations = rowList(QStringLiteral("frameObservations"), body);
    m_observations->setAccessibleName(QStringLiteral("Fish in this frame"));
    followScrollBar(m_frameHead, m_observations);
    m_observations->setItemDelegate(new ObservationDelegate(m_observations));
    // Shift / Ctrl pick several fish; right-click acts on them.
    m_observations->setSelectionMode(QAbstractItemView::ExtendedSelection);
    aquatrack::ui::setContextMenu(m_observations, [this](QMenu& menu, const QModelIndex& index) {
        fillTrackMenu(menu, m_observations, index);
    });
    connect(m_observations, &QListWidget::itemSelectionChanged, this,
            [this] { emit frameSelectionChanged(tracksIn(m_observations)); });
    m_observations->setMinimumHeight(kRow * 3 + 2);
    layout->addWidget(m_observations, 1);
    m_observationsEmpty = typedLabel(QStringLiteral("Nothing annotated in this frame."), "dim", body);
    m_observationsEmpty->setAlignment(Qt::AlignCenter);
    layout->addWidget(m_observationsEmpty, 1);
    // (Undo, redo, relabel and delete live in the command bar and on the
    // right-click menu, not here as well.)

    connect(m_observations, &QListWidget::currentItemChanged, this, [this] {
        if (const qint64 track = selectedTrack(); track > 0)
            emit trackSelected(track);
    });
    m_observations->installEventFilter(this);
    return page;
}

// ------------------------------------------------------------ ID switches

QWidget* InsightPanel::buildSwitchPage()
{
    auto* content = bare(nullptr);
    auto* column = new QVBoxLayout(content);
    column->setContentsMargins(12, 12, 12, 12);
    column->setSpacing(8);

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
    switchColumn->setSpacing(8);

    // The chosen candidate, with what to do about it.
    auto* chosen = card(m_switchContent, "inset");
    auto* chosenBody = new QVBoxLayout(chosen);
    chosenBody->setContentsMargins(12, 12, 12, 12);
    chosenBody->setSpacing(8);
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
    setLabelIcon(m_merge, Glyph::Merge, 15, palette::OnAccent, palette::OnAccent);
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
    listHead->setContentsMargins(0, 4, 0, 0);
    listHead->addWidget(sectionLabel(QStringLiteral("All candidates"), m_switchContent));
    listHead->addStretch();
    m_switchListTitle = typedLabel(QString(), "dim", m_switchContent);
    listHead->addWidget(m_switchListTitle);
    switchColumn->addLayout(listHead);
    auto* listCard = bare(m_switchContent);
    auto* listBody = new QVBoxLayout(listCard);
    listBody->setContentsMargins(0, 0, 0, 0);
    m_switchList = rowList(QStringLiteral("switchCandidates"), listCard);
    m_switchList->setAccessibleName(QStringLiteral("Possible ID switches"));
    m_switchList->setItemDelegate(new SwitchDelegate(m_switchList));
    m_switchList->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    m_switchList->setToolTip(QStringLiteral("Click to inspect; double-click to go there"));
    connect(m_switchList, &QListWidget::currentRowChanged, this, &InsightPanel::showSwitch);
    connect(m_switchList, &QListWidget::itemDoubleClicked, this, [this] {
        if (m_selectedSwitch >= 0 && m_selectedSwitch < int(m_candidates.size()))
            emit frameRequested(int(m_candidates[std::size_t(m_selectedSwitch)].atMs));
    });
    aquatrack::ui::setContextMenu(m_switchList, [this](QMenu& menu, const QModelIndex& index) {
        if (!index.isValid() || index.row() >= int(m_candidates.size()))
            return;
        const auto& candidate = m_candidates[std::size_t(index.row())];
        const qint64 ending = candidate.endingTrack;
        const qint64 starting = candidate.startingTrack;
        menu.addAction(QStringLiteral("Go to frame"), this, [this, at = int(candidate.atMs)] { emit frameRequested(at); });
        menu.addAction(QStringLiteral("Merge tracks %1 and %2").arg(ending).arg(starting), this,
                       [this, ending, starting] { emit mergeTracksRequested(ending, starting); })
            ->setEnabled(m_editingEnabled);
        menu.addSeparator();
        menu.addAction(QStringLiteral("Copy track IDs"), this,
                       [ending, starting] { aquatrack::ui::copyText(QStringLiteral("%1, %2").arg(ending).arg(starting)); });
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
    m_sections->setPageCount(m_switchPage, int(m_candidates.size()));
    m_sections->setPageEnabled(m_switchPage, any);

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

// ------------------------------------------------------------- Duplicates

QWidget* InsightPanel::buildDuplicatePage()
{
    auto* page = bare(nullptr);
    auto* column = new QVBoxLayout(page);
    column->setContentsMargins(12, 12, 12, 8);
    column->setSpacing(8);

    m_pairEmpty = typedLabel(QString(), "dim", page);
    m_pairEmpty->setWordWrap(true);
    m_pairEmpty->setContentsMargins(4, 0, 4, 0);
    column->addWidget(m_pairEmpty);

    m_pairContent = bare(page);
    auto* body = new QVBoxLayout(m_pairContent);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(8);
    m_pairPicture = new PairPicture(m_pairContent);
    body->addWidget(m_pairPicture);
    m_pairFacts = typedLabel(QString(), "dim", m_pairContent);
    m_pairFacts->setObjectName(QStringLiteral("duplicateFacts"));
    m_pairFacts->setWordWrap(true);
    m_pairFacts->setTextFormat(Qt::RichText);
    body->addWidget(m_pairFacts);

    auto* answers = new QHBoxLayout;
    answers->setContentsMargins(0, 0, 0, 0);
    answers->setSpacing(8);
    m_sameFish = textButton(QStringLiteral("Same fish"), m_pairContent, "primary");
    m_sameFish->setObjectName(QStringLiteral("sameFish"));
    m_twoFish = textButton(QStringLiteral("Two fish"), m_pairContent);
    m_twoFish->setObjectName(QStringLiteral("twoFish"));
    m_twoFish->setToolTip(QStringLiteral("Keep both, and do not ask again (D)"));
    answers->addWidget(m_sameFish, 1);
    answers->addWidget(m_twoFish, 1);
    m_noFish = textButton(QStringLiteral("No fish"), m_pairContent);
    m_noFish->setObjectName(QStringLiteral("noFish"));
    answers->addWidget(m_noFish, 1);
    body->addLayout(answers);
    m_swapPair = textButton(QStringLiteral("Keep the other box instead"), m_pairContent, "ghost");
    m_swapPair->setObjectName(QStringLiteral("swapDuplicate"));
    m_swapPair->setToolTip(QStringLiteral("Swap which of the two boxes stays (X)"));
    body->addWidget(m_swapPair);
    column->addWidget(m_pairContent);

    m_pairList = rowList(QStringLiteral("duplicatePairs"), page);
    m_pairList->setAccessibleName(QStringLiteral("Possible duplicates"));
    m_pairList->setItemDelegate(new SwitchDelegate(m_pairList));
    m_pairList->installEventFilter(this);
    m_pairList->setMinimumHeight(kRow * 2);
    column->addWidget(m_pairList, 1);
    m_loosePairs = new QCheckBox(page);
    m_loosePairs->setObjectName(QStringLiteral("loosePairs"));
    m_loosePairs->setToolTip(QStringLiteral("Pairs whose boxes match by less than half. More of these are two fish."));
    column->addWidget(m_loosePairs);

    connect(m_sameFish, &QPushButton::clicked, this, [this] { answerDuplicate(&InsightPanel::sameFishRequested); });
    connect(m_twoFish, &QPushButton::clicked, this, [this] { answerDuplicate(&InsightPanel::twoFishRequested); });
    connect(m_noFish, &QPushButton::clicked, this, [this] { answerDuplicate(&InsightPanel::noFishRequested); });
    connect(m_swapPair, &QPushButton::clicked, this, [this] {
        std::swap(m_pair.keep, m_pair.drop);
        std::swap(m_pair.keepBoxes, m_pair.dropBoxes);
        std::swap(m_pair.keepBox, m_pair.dropBox);
        refreshDuplicate();
        m_pairList->setFocus();
    });
    connect(m_pairList, &QListWidget::currentRowChanged, this, &InsightPanel::showDuplicate);
    // Clicking the pair on show goes back to its frame.
    connect(m_pairList, &QListWidget::itemClicked, this, [this] { emit duplicateShown(); });
    connect(m_loosePairs, &QCheckBox::toggled, this, [this] { fillDuplicates(); });
    const auto pairMenu = [this](QMenu& menu) {
        if (!m_pairShown)
            return;
        // The answers are for the pair on show when the menu was opened.
        const auto still = [this, keep = m_pair.keep, drop = m_pair.drop](QPushButton* button) {
            return [this, keep, drop, button] {
                if (m_pairShown && m_pair.keep == keep && m_pair.drop == drop)
                    button->click();
            };
        };
        menu.addAction(QStringLiteral("Same fish: remove the dashed box\tS"), this, still(m_sameFish))->setEnabled(m_editingEnabled);
        menu.addAction(QStringLiteral("Two fish: keep both\tD"), this, still(m_twoFish))->setEnabled(m_editingEnabled);
        menu.addAction(QStringLiteral("No fish: remove both boxes\tR"), this, still(m_noFish))->setEnabled(m_editingEnabled);
        menu.addAction(QStringLiteral("Keep the other box instead\tX"), this, still(m_swapPair))->setEnabled(m_editingEnabled);
        menu.addSeparator();
        menu.addAction(QStringLiteral("Go to its frame"), this, &InsightPanel::duplicateShown);
        const QList<qint64> both{m_pair.keep, m_pair.drop};
        menu.addAction(QStringLiteral("Delete both tracks from every frame"), this,
                       [this, both] { emit rejectTracksRequested(both); })
            ->setEnabled(m_editingEnabled);
        const QString ids = QStringLiteral("%1, %2").arg(m_pair.keep).arg(m_pair.drop);
        menu.addAction(QStringLiteral("Copy track IDs"), this, [ids] { aquatrack::ui::copyText(ids); });
    };
    aquatrack::ui::setContextMenu(m_pairList, [pairMenu](QMenu& menu, const QModelIndex& index) {
        if (index.isValid())
            pairMenu(menu);
    });
    m_pairPicture->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_pairPicture, &QWidget::customContextMenuRequested, this, [this, pairMenu](const QPoint& at) {
        QMenu* menu = aquatrack::ui::contextMenu(m_pairPicture);
        pairMenu(*menu);
        aquatrack::ui::popUp(menu, m_pairPicture->mapToGlobal(at));
    });
    return page;
}

void InsightPanel::setDuplicates(std::vector<aquatrack::application::DuplicatePair> pairs)
{
    m_pairs = std::move(pairs);
    fillDuplicates();
}

void InsightPanel::fillDuplicates()
{
    // They come first in the list.
    const int likely = int(std::count_if(m_pairs.begin(), m_pairs.end(), [](const auto& pair) { return pair.likely(); }));
    const int loose = int(m_pairs.size()) - likely;
    m_pairsListed = m_loosePairs->isChecked() ? int(m_pairs.size()) : likely;
    const QLocale locale = QLocale::system();
    m_loosePairs->setText(QStringLiteral("Include %1 looser matches").arg(locale.toString(loose)));
    m_loosePairs->setVisible(loose > 0);
    m_sections->setPageCount(m_duplicatePage, likely);

    // Stay on the pair on show, or else at the same place in the list: after
    // an answer that is the next pair.
    int row = std::max(0, m_pairList->currentRow());
    for (int index = 0; index < m_pairsListed && m_pairShown; ++index) {
        const auto& pair = m_pairs[std::size_t(index)];
        if ((pair.keep == m_pair.keep && pair.drop == m_pair.drop) ||
            (pair.keep == m_pair.drop && pair.drop == m_pair.keep)) {
            row = index;
            break;
        }
    }
    {
        const QSignalBlocker blocker(m_pairList);
        m_pairList->clear();
        for (int index = 0; index < m_pairsListed; ++index) {
            const auto& pair = m_pairs[std::size_t(index)];
            auto* item = new QListWidgetItem(QStringLiteral("Tracks %1 and %2").arg(pair.keep).arg(pair.drop), m_pairList);
            item->setData(kTrailingRole, QStringLiteral("%1   %2")
                                             .arg(pair.overlapFrames == 1 ? QStringLiteral("1 frame")
                                                                          : QStringLiteral("%1 frames").arg(pair.overlapFrames),
                                                  pair.inside && !pair.close() ? QStringLiteral("inside")
                                                                               : percent(pair.meanOverlap)));
        }
    }
    const bool any = m_pairsListed > 0;
    m_pairContent->setVisible(any);
    m_pairList->setVisible(any);
    m_pairEmpty->setVisible(!any);
    m_pairEmpty->setText(loose > 0 ? QStringLiteral("No likely pairs left. The looser ones below are more often two "
                                                    "fish side by side.")
                                   : QStringLiteral("No fish looks boxed twice."));
    if (!any) {
        m_pairShown = false;
        return;
    }
    row = std::min(row, m_pairsListed - 1);
    m_pairList->setCurrentRow(row);
    showDuplicate(row);  // the row may be the same and the pair another
}

void InsightPanel::showDuplicate(int row)
{
    if (row < 0 || row >= m_pairsListed)
        return;
    const auto& pair = m_pairs[std::size_t(row)];
    const bool swapped = m_pairShown && pair.keep == m_pair.drop && pair.drop == m_pair.keep;
    const bool same = m_pairShown && pair.bestFrame == m_pair.bestFrame &&
                      (swapped || (pair.keep == m_pair.keep && pair.drop == m_pair.drop));
    if (same)
        return;
    m_pair = pair;
    m_pairShown = true;
    m_pairPicture->setImage({}, {});
    refreshDuplicate();
    if (shownDuplicate())
        emit duplicateShown();
}

void InsightPanel::refreshDuplicate()
{
    const auto area = [](const aquatrack::BoundingBox& box) {
        return QRectF(QPointF(box.x1, box.y1), QPointF(box.x2, box.y2));
    };
    const QColor keep = trackColor(int(m_pair.keep));
    // Two tracks can share a colour; the dashes alone are easy to miss.
    QColor drop = trackColor(int(m_pair.drop));
    if (std::abs(keep.hslHue() - drop.hslHue()) < 25)
        drop = palette::Danger;
    m_pairPicture->setBoxes(area(m_pair.keepBox), area(m_pair.dropBox), keep, drop);
    m_pairFacts->setText(
        QStringLiteral("<span style='color:%1'>\u2501\u2501</span> Track %2 stays &nbsp;&nbsp; "
                       "<span style='color:%3'>\u2505\u2505</span> Track %4 goes<br>"
                       "%7 in %5 of the %6 frames both are in%8")
            .arg(keep.name())
            .arg(m_pair.keep)
            .arg(drop.name())
            .arg(m_pair.drop)
            .arg(m_pair.overlapFrames)
            .arg(m_pair.sharedFrames)
            .arg(m_pair.inside ? QStringLiteral("One inside the other") : QStringLiteral("On each other"),
                 m_pair.inside ? QStringLiteral("<br>If it is one fish, keep the box that fits all of it.") : QString()));
    m_sameFish->setToolTip(QStringLiteral("Remove the double boxes; any others of track %1 join track %2 (S)")
                               .arg(m_pair.drop)
                               .arg(m_pair.keep));
    m_noFish->setToolTip((m_pair.overlapFrames == 1
                              ? QStringLiteral("There is no fish here: remove both boxes from this frame (R).")
                              : QStringLiteral("There is no fish here: remove both boxes from the %1 frames where they "
                                               "overlap (R).")
                                    .arg(m_pair.overlapFrames)) +
                         QStringLiteral("\nAnything these tracks have in other frames stays."));
}

void InsightPanel::answerDuplicate(DuplicateAnswer answer)
{
    // Not before the picture is there to judge by.
    if (!m_editingEnabled || !shownDuplicate() || !m_pairPicture->hasImage())
        return;
    const auto pair = m_pair;
    emit (this->*answer)(pair);
    m_pairList->setFocus();
}

const aquatrack::application::DuplicatePair* InsightPanel::shownDuplicate() const
{
    return m_pairShown && m_sections->currentPage() == m_duplicatePage ? &m_pair : nullptr;
}

void InsightPanel::setFramePicture(int frame, const QImage& image, const QSize& sourceSize)
{
    if (shownDuplicate() && frame == m_pair.bestFrame)
        m_pairPicture->setImage(image, sourceSize);
}

QStringList InsightPanel::sectionOrder() const { return m_sections->order(); }
void InsightPanel::setSectionOrder(const QStringList& ids) { m_sections->setOrder(ids); }

void InsightPanel::showDuplicatesPage() { m_sections->setCurrentPage(m_duplicatePage); }

void InsightPanel::setUncheckedBoxes(int boxes)
{
    m_unchecked = boxes;
    showQueueEmptyState();
    updateQueueAlert();
}

void InsightPanel::updateQueueAlert()
{
    // Tracks to decide; or, when all are, the single boxes left in them.
    const int tracks = m_queue->count();
    m_sections->setPageCount(m_queuePage, tracks > 0 ? tracks : m_unchecked);
    const QLocale locale = QLocale::system();
    m_sections->setPageAlert(
        m_queuePage, tracks > 0 || m_unchecked > 0,
        tracks > 0 ? QStringLiteral("%1 tracks to check, %2 boxes in all.\nMost doubtful first: A accepts, R rejects.")
                         .arg(locale.toString(tracks), locale.toString(m_unchecked))
                   : QStringLiteral("%1 boxes to check. N goes to the next one.").arg(locale.toString(m_unchecked)));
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
    auto* body = bare(page);
    column->addWidget(body);
    auto* layout = new QVBoxLayout(body);
    layout->setContentsMargins(8, 8, 4, 12);
    layout->setSpacing(4);
    m_queueHead = listHead(m_queueSummary, body);
    m_queueHead->setToolTip(QStringLiteral(
        "Pick a track to see it on its best frame, then A to accept or R to reject; the next one "
        "follows. Shift or Ctrl picks several; right-click for more. Ctrl+Z undoes."));
    layout->addWidget(m_queueHead);
    m_queue = rowList(QStringLiteral("reviewQueue"), body);
    m_queue->setAccessibleName(QStringLiteral("Tracks to check"));
    followScrollBar(m_queueHead, m_queue);
    m_queue->setItemDelegate(new ObservationDelegate(m_queue));
    m_queue->setSelectionMode(QAbstractItemView::ExtendedSelection);
    aquatrack::ui::setContextMenu(
        m_queue, [this](QMenu& menu, const QModelIndex& index) { fillTrackMenu(menu, m_queue, index); });
    layout->addWidget(m_queue, 1);
    m_queueEmptyPage = bare(body);
    auto* emptyBody = new QVBoxLayout(m_queueEmptyPage);
    emptyBody->setContentsMargins(24, 0, 24, 0);
    emptyBody->setSpacing(12);
    emptyBody->addStretch();
    m_queueEmpty = typedLabel(QString(), "dim", m_queueEmptyPage);
    m_queueEmpty->setAlignment(Qt::AlignCenter);
    m_queueEmpty->setWordWrap(true);
    emptyBody->addWidget(m_queueEmpty);
    m_nextUnchecked = textButton(QStringLiteral("Show the next one  (N)"), m_queueEmptyPage);
    m_nextUnchecked->setObjectName(QStringLiteral("nextUnchecked"));
    m_nextUnchecked->setToolTip(QStringLiteral("Go to the next frame with a box nobody has checked"));
    connect(m_nextUnchecked, &QPushButton::clicked, this, &InsightPanel::nextUncheckedRequested);
    emptyBody->addWidget(m_nextUnchecked, 0, Qt::AlignHCenter);
    emptyBody->addStretch();
    layout->addWidget(m_queueEmptyPage, 1);
    // Bulk verdicts: one undo step each; the page asks before accepting
    // tracks nobody has looked at.
    auto* bulk = new QHBoxLayout;
    bulk->setContentsMargins(4, 8, 8, 0);
    bulk->setSpacing(8);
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
            item->setData(kSpeciesRole, track->boxes == 1 ? QStringLiteral("1 frame")
                                                          : QStringLiteral("%1 frames").arg(track->boxes));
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
    updateQueueAlert();
    m_queueHead->setVisible(!pending.isEmpty());
    m_queueSummary->setText(QStringLiteral("Most doubtful first  ·  A accepts, R rejects"));
    m_queue->setVisible(!pending.isEmpty());
    m_queueEmptyPage->setVisible(pending.isEmpty());
    m_acceptReliable->setVisible(!pending.isEmpty());
    m_acceptAll->setVisible(!pending.isEmpty());
    showQueueEmptyState();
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

void InsightPanel::showQueueEmptyState()
{
    // A track counts as checked from its first checked box, so single boxes
    // can be left over with no track in the queue.
    m_nextUnchecked->setVisible(m_unchecked > 0);
    m_queueEmpty->setText(
        m_trackQuality.isEmpty() ? QStringLiteral("No tracks yet. Run Detect & track to find the fish.")
        : m_unchecked > 0
            ? QStringLiteral("Every track has been looked at, but %1 of their boxes %2 not checked.")
                  .arg(QLocale::system().toString(m_unchecked),
                       m_unchecked == 1 ? QStringLiteral("is") : QStringLiteral("are"))
            : QStringLiteral("Everything is checked."));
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
        decideQueue(tracks, first < list->count() ? first : list->currentRow(), accept);
        return;
    }
    emitVerdict(tracks, accept);
}

void InsightPanel::decideQueue(const QList<qint64>& tracks, int row, bool accept)
{
    m_advanceQueue = true;
    m_queueRow = row;
    emit accept ? acceptTracksRequested(tracks) : rejectTracksRequested(tracks);
}

bool InsightPanel::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_pairList &&
        (event->type() == QEvent::KeyPress || event->type() == QEvent::ShortcutOverride)) {
        auto* press = static_cast<QKeyEvent*>(event);
        auto* button = press->modifiers() != Qt::NoModifier ? nullptr
                       : press->key() == Qt::Key_S          ? m_sameFish
                       : press->key() == Qt::Key_D          ? m_twoFish
                       : press->key() == Qt::Key_R          ? m_noFish
                       : press->key() == Qt::Key_X          ? m_swapPair
                                                            : nullptr;
        if (button) {
            // A held key must not answer for pairs nobody has looked at.
            if (event->type() == QEvent::KeyPress && !press->isAutoRepeat())
                button->click();
            event->accept();
            return true;
        }
    }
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

void InsightPanel::fillTrackMenu(QMenu& menu, QListWidget* list, const QModelIndex& index)
{
    if (!index.isValid())
        return;
    // Kept in the actions: playing on refills the list while the menu is open.
    const auto tracks = tracksIn(list);
    if (tracks.isEmpty())
        return;
    const bool single = tracks.size() == 1;
    const QString what = single ? QStringLiteral("track %1").arg(tracks.first())
                                : QStringLiteral("%1 tracks").arg(tracks.size());
    int row = list->count();
    for (const auto* item : list->selectedItems())
        row = std::min(row, list->row(item));
    const auto verdict = [this, list, tracks, row](bool accept) {
        if (list == m_queue)
            decideQueue(tracks, row, accept);
        else
            emitVerdict(tracks, accept);
    };
    menu.addAction(QStringLiteral("Accept %1\tA").arg(what), this, [verdict] { verdict(true); })
        ->setEnabled(m_editingEnabled);
    menu.addAction(QStringLiteral("Delete %1 from every frame\tDel").arg(what), this, [verdict] { verdict(false); })
        ->setEnabled(m_editingEnabled);
    if (single) {
        menu.addSeparator();
        menu.addAction(QStringLiteral("Go to its best frame"), this,
                       [this, track = tracks.first()] { emit trackRequested(track); });
        if (list == m_observations) {
            const QString box = index.data(Qt::UserRole).toString();
            menu.addAction(QStringLiteral("Relabel species…"), this, [this, box] { emit relabelRequested(box); })
                ->setEnabled(m_editingEnabled);
            menu.addAction(QStringLiteral("Delete the box in this frame only\tShift+Del"), this, [this, box] { emit deleteRequested(box); })
                ->setEnabled(m_editingEnabled);
        }
    }
    menu.addSeparator();
    if (list == m_observations && list->count() > 1)
        menu.addAction(QStringLiteral("Select all fish in frame\tCtrl+A"), this, &InsightPanel::selectAllInFrame);
    QStringList ids;
    for (const qint64 track : tracks)
        ids << QString::number(track);
    menu.addAction(single ? QStringLiteral("Copy track ID") : QStringLiteral("Copy track IDs"), this,
                   [ids] { aquatrack::ui::copyText(ids.join(QStringLiteral(", "))); });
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
        emitVerdict({m_evidenceTrack}, accept);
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
    m_sections->setCurrentPage(m_queuePage);
}

void InsightPanel::showFramePage()
{
    m_sections->setCurrentPage(m_framePage);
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
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);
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
    // (Accept and Reject are the command bar's, A and R, and the right-click
    // menu's; the card shows the evidence.)
    m_evidence->hide();
    return m_evidence;
}

void InsightPanel::emitVerdict(const QList<qint64>& tracks, bool accept)
{
    // Deciding the review queue's current track, from anywhere, moves the
    // queue on to the next one.
    if (auto* current = m_queue->currentItem();
        current && tracks.contains(current->data(kTrackRole).toLongLong())) {
        m_advanceQueue = true;
        m_queueRow = m_queue->currentRow();
    }
    emit accept ? acceptTracksRequested(tracks) : rejectTracksRequested(tracks);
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
        QString checked = QStringLiteral("Not verified yet");
        if (observation.humanVerified) {
            checked = observation.verifiedBy.empty()
                          ? QStringLiteral("Verified (name not recorded)")
                          : QStringLiteral("Verified by %1").arg(QString::fromStdString(observation.verifiedBy));
            if (observation.verifiedAtMs > 0)
                checked += QStringLiteral(" on ") +
                           QLocale::system().toString(QDateTime::fromMSecsSinceEpoch(observation.verifiedAtMs),
                                                      QLocale::ShortFormat);
        }
        tip << checked;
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
    m_frameHead->setVisible(!observations.empty());
    const auto unchecked = std::count_if(observations.cbegin(), observations.cend(),
                                         [](const auto& item) { return !item.humanVerified; });
    m_frameSummary->setText(unchecked > 0 ? QStringLiteral("%1 of %2 to check").arg(unchecked).arg(observations.size())
                                          : QStringLiteral("All checked"));
    m_sections->setPageCount(m_framePage, int(observations.size()));
}

void InsightPanel::setEditingEnabled(bool enabled)
{
    m_editingEnabled = enabled;
    m_acceptReliable->setEnabled(enabled && m_reliableCount > 0);
    m_acceptAll->setEnabled(enabled && m_queue->count() > 0);
    m_merge->setEnabled(enabled);
    m_merge->setToolTip(enabled ? QStringLiteral("Join the two tracks into one")
                                : QStringLiteral("Create or open a project to edit tracks"));
    m_sameFish->setEnabled(enabled);
    m_twoFish->setEnabled(enabled);
    m_noFish->setEnabled(enabled);
    m_observations->setEnabled(enabled);
    m_editHint->setVisible(!enabled);
}

void InsightPanel::setHistoryState(bool canUndo, bool canRedo, bool dirty)
{
    // Undo and redo are the command bar's; saving is automatic and shows in
    // the status bar. Kept for the page's wiring.
    Q_UNUSED(canUndo);
    Q_UNUSED(canRedo);
    Q_UNUSED(dirty);
}
