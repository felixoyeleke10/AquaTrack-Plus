#include "ui/review/center/ReviewPanel.h"

#include "data/media/FrameDecoder.h"
#include "ui/AppTheme.h"
#include "ui/common/Glyphs.h"
#include "ui/common/SectionHeader.h"
#include "ui/common/Widgets.h"
#include "ui/review/center/LogView.h"
#include "ui/review/center/video/SequenceView.h"
#include "ui/common/ContextMenu.h"
#include "ui/review/center/ReviewLine.h"

#include <QContextMenuEvent>
#include <QHelpEvent>
#include <QToolTip>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QSlider>
#include <QSplitter>
#include <QSplitterHandle>
#include <QStyle>
#include <QTabBar>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

using namespace aquatrack::ui;
namespace analytics = aquatrack::analytics;

// A one-line label that shortens its text with an ellipsis as it paints,
// at whatever width the layout gives it. Its size hint is the whole text,
// so a layout can let it hug short names and squeeze long ones, all in the
// same pass (no fix-up after the resize, which made the header jump).
class ElidedLabel final : public QLabel {
public:
    ElidedLabel(const QString& text, Qt::TextElideMode mode, QWidget* parent)
        : QLabel(parent), m_mode(mode)
    {
        setFullText(text);
    }

    void setFullText(const QString& text)
    {
        m_full = text;
        setText(text);  // text() stays the whole text; painting elides it
        updateGeometry();
        updateToolTip();
        update();
    }
    [[nodiscard]] QString fullText() const { return m_full; }
    // More to say on hover.
    void setDetails(const QString& details)
    {
        m_details = details;
        updateToolTip();
    }

    [[nodiscard]] QSize sizeHint() const override
    {
        const QMargins margins = contentsMargins();
        return {fontMetrics().horizontalAdvance(m_full) + 2 + margins.left() + margins.right(),
                fontMetrics().height() + margins.top() + margins.bottom()};
    }
    [[nodiscard]] QSize minimumSizeHint() const override
    {
        const QSize full = sizeHint();
        return {std::min(full.width(), 48), full.height()};
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setFont(font());
        painter.setPen(palette().color(isEnabled() ? QPalette::Active : QPalette::Disabled,
                                       QPalette::WindowText));
        const QRect area = contentsRect();
        painter.drawText(area, Qt::AlignLeft | Qt::AlignVCenter,
                         fontMetrics().elidedText(m_full, m_mode, area.width()));
    }
    void resizeEvent(QResizeEvent* event) override
    {
        QLabel::resizeEvent(event);
        updateToolTip();
    }

private:
    void updateToolTip()
    {
        // The whole text on hover, only when some of it is hidden.
        const bool cut = fontMetrics().horizontalAdvance(m_full) > contentsRect().width();
        const QString full = cut ? m_full : QString();
        setToolTip(full.isEmpty() || m_details.isEmpty() ? full + m_details : full + QLatin1Char('\n') + m_details);
    }

    QString m_full;
    QString m_details;
    Qt::TextElideMode m_mode;
};

// What the open footage is, as short facts in a row at the right, a hairline
// between them. The last ones go first when there is no room for all.
class FactStrip final : public QWidget {
public:
    explicit FactStrip(QWidget* parent) : QWidget(parent)
    {
        setProperty("role", "bare");
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }
    void setFacts(const QStringList& facts)
    {
        m_facts = facts;
        setAccessibleName(facts.join(QStringLiteral(", ")));
        fit();
    }

protected:
    void resizeEvent(QResizeEvent*) override { fit(); }
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setFont(captionFont());
        const QFontMetrics metrics(painter.font());
        int right = width();
        for (int index = m_shown - 1; index >= 0; --index) {
            const int wide = metrics.horizontalAdvance(m_facts[index]);
            painter.setPen(palette::TextDim);
            painter.drawText(QRect(right - wide, 0, wide + 1, height()), Qt::AlignVCenter | Qt::AlignLeft,
                             m_facts[index]);
            right -= wide + 2 * kGap + 1;
            if (index > 0)
                painter.fillRect(right + kGap, height() / 2 - 6, 1, 12, palette::Line);
        }
    }

private:
    static constexpr int kGap = 12;
    [[nodiscard]] QFont captionFont() const
    {
        QFont caption = font();
        caption.setPixelSize(12);
        return caption;
    }
    void fit()
    {
        const QFontMetrics metrics(captionFont());
        int used = 24;  // clear of the status
        m_shown = 0;
        for (const auto& fact : std::as_const(m_facts)) {
            used += metrics.horizontalAdvance(fact) + (m_shown > 0 ? 2 * kGap + 1 : 0);
            if (used > width())
                break;
            ++m_shown;
        }
        setToolTip(m_shown < m_facts.size() ? m_facts.join(QStringLiteral("  ·  ")) : QString());
        update();
    }

    QStringList m_facts;
    int m_shown = 0;
};

namespace {

// Goes straight to where it is clicked (a plain slider moves by a few
// frames), and follows the pointer from there.
class Scrubber final : public QSlider {
public:
    using QSlider::QSlider;

    void setReview(QVector<aquatrack::ui::FrameReview> frames, QVector<aquatrack::ui::ReviewPart> parts)
    {
        m_review = std::move(frames);
        m_parts = std::move(parts);
        m_known = std::any_of(m_review.cbegin(), m_review.cend(),
                              [](const auto& frame) { return frame.boxes > 0 || frame.complete; });
        // Added up once: asked for on every frame that plays.
        m_sums.clear();
        for (const auto& part : std::as_const(m_parts)) {
            Sum all;
            for (int frame = std::max(1, part.first); frame <= part.last && frame <= m_review.size(); ++frame) {
                all.boxes += m_review[frame - 1].boxes;
                all.left += m_review[frame - 1].left;
                all.watched += m_review[frame - 1].watched;
                ++all.frames;
            }
            m_sums.push_back(all);
        }
        update();
    }

    void setWatched(int frame)
    {
        if (frame < 1 || frame > m_review.size() || m_review[frame - 1].watched)
            return;
        m_review[frame - 1].watched = true;
        if (const auto* part = partAt(frame))
            ++m_sums[part - m_parts.constData()].watched;
        update();
    }

    // What there is in a part, and how much of it is done.
    struct Sum {
        int boxes = 0;
        int left = 0;
        int frames = 0;
        int watched = 0;

        // Rounded down: 100 means all of it.
        [[nodiscard]] int percentWatched() const { return frames > 0 ? int(qint64(watched) * 100 / frames) : 0; }
    };

    [[nodiscard]] bool isKnown() const { return m_known; }
    [[nodiscard]] bool hasClips() const { return m_parts.size() > 1; }
    [[nodiscard]] const aquatrack::ui::ReviewPart* partAt(int frame) const
    {
        const auto found = std::find_if(m_parts.cbegin(), m_parts.cend(), [frame](const auto& part) {
            return frame >= part.first && frame <= part.last;
        });
        return found == m_parts.cend() ? nullptr : &*found;
    }
    [[nodiscard]] Sum sum(const aquatrack::ui::ReviewPart& part) const
    {
        return m_sums.value(&part - m_parts.constData());
    }
    // Short: for a narrow panel. Shortest: how much was watched, no counts.
    enum class Words { Full, Short, Shortest };
    [[nodiscard]] static QString text(const Sum& all, Words words = Words::Full)
    {
        if (all.left == 0 && all.boxes > 0)
            return QStringLiteral("All checked");
        const QString left = all.boxes > 0 ? (words == Words::Short ? QStringLiteral("%1 left") : QStringLiteral("%1 to check"))
                                                 .arg(QLocale::system().toString(all.left))
                                           : QStringLiteral("no boxes");
        if (words == Words::Shortest)
            return QStringLiteral("%1% watched").arg(all.percentWatched());
        return QStringLiteral("%1% watched  ·  %2").arg(all.percentWatched()).arg(left);
    }

    std::function<void(const aquatrack::ui::ReviewPart&)> markReviewed;
    std::function<void(const aquatrack::ui::ReviewPart&)> forget;

    // The next frame after this one still red, going round to the
    // start; 0 when there is none.
    [[nodiscard]] int nextToCheck() const
    {
        const auto count = m_review.size();
        for (qsizetype step = 1; step <= count; ++step) {
            const auto at = (value() - 1 + step) % count;
            if (m_review[at].toReview())
                return int(at) + 1;
        }
        return 0;
    }

protected:
    // What is left to check, with a knob where the video is.
    void paintEvent(QPaintEvent* event) override
    {
        if (!isEnabled() || !m_known) {
            QSlider::paintEvent(event);
            return;
        }
        QPainter painter(this);
        aquatrack::ui::paintReviewLine(painter, QRectF(kHandle / 2, height() / 2 - 3, width() - kHandle, 6), m_review);
        const double x = kHandle / 2.0 + double(value() - minimum()) / std::max(1, maximum() - minimum()) * (width() - kHandle);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(palette::Accent, 3));
        painter.setBrush(Qt::white);
        painter.drawEllipse(QPointF(x, height() / 2.0), 6, 6);
    }

    bool event(QEvent* event) override
    {
        if (event->type() == QEvent::ToolTip && !m_review.isEmpty()) {
            const auto* help = static_cast<QHelpEvent*>(event);
            const int frame = std::clamp(frameAt(help->pos().x()), 1, int(m_review.size()));
            QString text = QStringLiteral("Frame %1: %2")
                               .arg(QLocale::system().toString(frame), aquatrack::ui::reviewText(m_review[frame - 1]));
            if (const auto* part = partAt(frame); part && hasClips())
                text.prepend(QStringLiteral("%1: %2\n").arg(part->name, Scrubber::text(sum(*part))));
            if (m_known)
                text += QStringLiteral("\n\nRed: not reviewed yet. Play it and it turns green.");
            QToolTip::showText(help->globalPos(), text, this);
            return true;
        }
        return QSlider::event(event);
    }

    void contextMenuEvent(QContextMenuEvent* event) override
    {
        if (!isEnabled())
            return;
        QMenu* menu = aquatrack::ui::contextMenu(this);
        const int here = frameAt(event->pos().x());
        menu->addAction(QStringLiteral("Go to frame %1").arg(QLocale::system().toString(here)), this,
                        [this, here] { setValue(here); });
        const int next = nextToCheck();
        menu->addAction(QStringLiteral("Go to the next part to review"), this, [this, next] { setValue(next); })
            ->setEnabled(next > 0);
        if (const auto* part = partAt(here); part && markReviewed && sum(*part).left > 0) {
            menu->addSeparator();
            menu->addAction(hasClips() ? QStringLiteral("Mark %1 as checked").arg(QString(part->name).replace(QLatin1Char('&'), QStringLiteral("&&")))
                                       : QStringLiteral("Mark this video as checked"),
                            this, [this, chosen = *part] { markReviewed(chosen); });
        }
        if (const auto* part = partAt(here); part && forget && sum(*part).watched > 0)
            menu->addAction(QStringLiteral("Mark as not watched"), this, [this, chosen = *part] { forget(chosen); });
        aquatrack::ui::popUp(menu, event->globalPos());
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton)
            return;
        setSliderDown(true);
        follow(event);
    }
    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (isSliderDown())
            follow(event);
    }
    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton)
            setSliderDown(false);
    }

private:
    static constexpr int kHandle = 12;  // its width in the style sheet

    [[nodiscard]] int frameAt(int x) const
    {
        return QStyle::sliderValueFromPosition(minimum(), maximum(), x - kHandle / 2, width() - kHandle);
    }
    void follow(const QMouseEvent* event) { setValue(frameAt(int(event->position().x()))); }

    QVector<aquatrack::ui::FrameReview> m_review;
    QVector<aquatrack::ui::ReviewPart> m_parts;
    QVector<Sum> m_sums;  // one per part
    bool m_known = false;
};

// The handle between the picture and the log: a short grip in the middle
// of the gap, so it reads as something to drag, brighter while hovered or
// dragged.
class GripHandle final : public QSplitterHandle {
public:
    GripHandle(Qt::Orientation orientation, QSplitter* parent)
        : QSplitterHandle(orientation, parent)
    {
        setAttribute(Qt::WA_Hover);
        setToolTip(QStringLiteral("Drag to resize; drag all the way to hide the panel"));
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const bool active = underMouse() || m_dragging;
        if (active) {
            // A hairline across, so it is clear the whole gap is the handle.
            painter.fillRect(QRectF(0, height() / 2.0 - 0.5, width(), 1),
                             QColor(palette::Accent.red(), palette::Accent.green(),
                                    palette::Accent.blue(), 90));
        }
        const QRectF grip(width() / 2.0 - 18, height() / 2.0 - 2, 36, 4);
        painter.setPen(Qt::NoPen);
        painter.setBrush(active ? palette::AccentHover : palette::Line);
        painter.drawRoundedRect(grip, 2, 2);
    }
    void mousePressEvent(QMouseEvent* event) override
    {
        m_dragging = true;
        update();
        QSplitterHandle::mousePressEvent(event);
    }
    void mouseReleaseEvent(QMouseEvent* event) override
    {
        m_dragging = false;
        update();
        QSplitterHandle::mouseReleaseEvent(event);
    }

private:
    bool m_dragging = false;
};

class GripSplitter final : public QSplitter {
public:
    using QSplitter::QSplitter;

protected:
    QSplitterHandle* createHandle() override { return new GripHandle(orientation(), this); }
};

constexpr int kDefaultActivityHeight = 200;
constexpr int kDefaultLogHeight = 200;
// Panel widths at which the words under the picture fit:
// shortest, short and in full.
constexpr int kRoomForPart = 730;
constexpr int kRoomForCounts = 838;
constexpr int kRoomInFull = 930;
constexpr int kRoomForLog = 760;  // panel height that fits picture, activity and log
constexpr int kRoomForLogAndPicture = 1000;  // the same with a picture worth its name
constexpr int kLogMinimum = 96;  // the tab strip and a few lines

// HH:MM:SS:FF, the frame within its second, as editing software shows it.
QString timecode(qint64 milliseconds, int frameRate)
{
    const qint64 safe = std::max<qint64>(0, milliseconds);
    const qint64 seconds = safe / 1000;
    const int frame = int((safe % 1000) * std::max(1, frameRate) / 1000);
    return QStringLiteral("%1:%2:%3:%4")
        .arg(seconds / 3600, 2, 10, QLatin1Char('0'))
        .arg((seconds / 60) % 60, 2, 10, QLatin1Char('0'))
        .arg(seconds % 60, 2, 10, QLatin1Char('0'))
        .arg(frame, 2, 10, QLatin1Char('0'));
}

QString clock(qint64 milliseconds)
{
    const qint64 seconds = std::max<qint64>(0, milliseconds) / 1000;
    return QStringLiteral("%1:%2:%3")
        .arg(seconds / 3600, 2, 10, QLatin1Char('0'))
        .arg((seconds / 60) % 60, 2, 10, QLatin1Char('0'))
        .arg(seconds % 60, 2, 10, QLatin1Char('0'));
}

QString shortClock(qint64 milliseconds)
{
    const qint64 seconds = std::max<qint64>(0, milliseconds) / 1000;
    return QStringLiteral("%1:%2")
        .arg(seconds / 60, 2, 10, QLatin1Char('0'))
        .arg(seconds % 60, 2, 10, QLatin1Char('0'));
}

// One analytics card: a titled panel wrapping a chart.
// Text columns read from the left, figures line up on the right; headers
// follow their column. `numeric` lists the right-aligned columns.
QTableWidget* buildTable(const QStringList& headers, const QList<int>& numeric, QWidget* parent)
{
    auto* table = new QTableWidget(0, headers.size(), parent);
    table->setHorizontalHeaderLabels(headers);
    for (int column = 0; column < headers.size(); ++column)
        table->horizontalHeaderItem(column)->setTextAlignment(
            (numeric.contains(column) ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
    table->verticalHeader()->setVisible(false);
    table->verticalHeader()->setDefaultSectionSize(30);
    table->setCursor(Qt::PointingHandCursor);
    table->setShowGrid(false);
    table->setAlternatingRowColors(true);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->horizontalHeader()->setHighlightSections(false);
    table->setWordWrap(false);
    return table;
}

QTableWidgetItem* textCell(const QString& text)
{
    auto* item = new QTableWidgetItem(text);
    item->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    return item;
}

}  // namespace

ReviewPanel::ReviewPanel(QWidget* parent) : QWidget(parent)
{
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);

    // The frame and the material below it compete for the same vertical
    // space, and how much each deserves depends on the task: scrubbing wants
    // a large frame, auditing tracks wants a large table. A splitter lets the
    // reviewer decide, and stops the transport bar being squeezed out when
    // the window is short.
    // Three panes, each with a handle on its top edge: the picture, the
    // fish activity, then Log and Events.
    auto* split = new GripSplitter(Qt::Vertical, this);
    m_logSplit = split;
    split->setObjectName(QStringLiteral("reviewSplit"));
    split->setHandleWidth(10);
    column->addWidget(split);

    // ---- Canvas ------------------------------------------------------
    auto* canvasCard = card(split);
    auto* canvasBody = new QVBoxLayout(canvasCard);
    canvasBody->setContentsMargins(1, 1, 1, 1);
    canvasBody->setSpacing(0);
    canvasBody->addWidget(buildHeader());
    m_view = new SequenceView(canvasCard);
    m_view->installEventFilter(this);  // its height decides widthForPicture()
    canvasBody->addWidget(m_view, 1);
    canvasBody->addWidget(buildTransport());
    // Header (52) + the frame's minimum (130) + transport (54) + border: the card
    // never claims less than its parts need, so a short window cannot
    // squeeze the frame under the transport.
    canvasCard->setMinimumHeight(238);
    split->addWidget(canvasCard);

    // ---- Sequence timeline -------------------------------------------
    auto* timelineCard = card(split);
    timelineCard->setObjectName(QStringLiteral("activityCard"));
    auto* timelineBody = new QVBoxLayout(timelineCard);
    timelineBody->setContentsMargins(16, 12, 16, 8);
    timelineBody->setSpacing(4);

    // Fish activity across the sequence as a heat strip, with the track
    // lanes as one of its modes. Clicking either seeks.
    m_activity = new ActivityPanel(timelineCard);
    m_timeline = m_activity->lanes();
    connect(m_timeline, &TrackLanes::frameRequested, this, &ReviewPanel::frameRequested);
    connect(m_activity, &ActivityPanel::timestampRequested, this, &ReviewPanel::timestampRequested);
    // The timeline (frames with the activity under them, or the lanes)
    // takes whatever height the pane is given.
    timelineBody->addWidget(m_activity, 1);
    split->addWidget(timelineCard);
    connect(m_activity, &ActivityPanel::foldToggled, this, [this](bool folded) {
        foldPane(1, folded);
        emit foldingChanged();
    });

    // ---- Log and events ----------------------------------------------
    auto* tabCard = card(split);
    auto* tabBody = new QVBoxLayout(tabCard);
    tabBody->setContentsMargins(12, 8, 12, 12);
    // The strip is built from parts rather than a QTabWidget: a tab widget
    // with a corner widget draws its own light rule across the corner,
    // which no style sheet reaches.
    auto* strip = new QWidget(tabCard);
    strip->setProperty("role", "bare");
    auto* stripRow = new QHBoxLayout(strip);
    stripRow->setContentsMargins(0, 0, 0, 0);
    stripRow->setSpacing(4);
    // Folds the log to its tab strip, VS Code style.
    m_logFold = new SectionHeader(QString(), strip);
    m_logFold->setObjectName(QStringLiteral("fold_log"));
    connect(m_logFold, &SectionHeader::toggled, this,
            [this](bool expanded) { setLogFolded(!expanded, true); });
    stripRow->addWidget(m_logFold, 0, Qt::AlignVCenter);
    m_tabs = new QTabBar(strip);
    m_tabs->setObjectName(QStringLiteral("reviewLowerTabs"));
    m_tabs->setDrawBase(false);
    m_tabs->setExpanding(false);
    m_tabs->setDocumentMode(true);
    stripRow->addWidget(m_tabs, 0, Qt::AlignBottom);
    stripRow->addStretch(1);
    m_tabPages = new QStackedWidget(tabCard);
    m_tabPages->setObjectName(QStringLiteral("reviewLowerPages"));
    m_tabPages->setProperty("role", "bare");

    // The log first: what the app is doing, Detect & track runs in full.
    // The track list and summary charts live in the inspector and on the
    // Analytics page, so they are not repeated here.
    m_log = new LogView(m_tabPages);
    m_tabs->addTab(QStringLiteral("Log"));
    m_tabPages->addWidget(m_log);
    stripRow->addWidget(m_log->tools(), 0, Qt::AlignVCenter);
    // A problem brings the log forward, wherever the reviewer was.
    connect(m_log, &LogView::errorLogged, this, [this] {
        m_tabs->setCurrentIndex(0);
        if (m_logAutoFolded) {
            setLogFolded(false, false);
            m_logChosen = true;  // stays open to be read
        }
    });

    m_eventTable = buildTable({QStringLiteral("Time"), QStringLiteral("Event")}, {}, m_tabPages);
    m_eventTable->setObjectName(QStringLiteral("eventTable"));
    m_eventTable->setAccessibleName(QStringLiteral("Events"));
    m_eventTable->setToolTip(QStringLiteral("Click an event to go to it"));
    m_eventTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    connect(m_eventTable, &QTableWidget::cellClicked, this, [this](int row, int) {
        if (auto* item = m_eventTable->item(row, 0))
            emit timestampRequested(item->data(Qt::UserRole).toLongLong());
    });
    aquatrack::ui::setContextMenu(m_eventTable, [this](QMenu& menu, const QModelIndex& index) {
        const auto textOf = [this](int row) {
            QStringList cells;
            for (int column = 0; column < m_eventTable->columnCount(); ++column)
                cells << (m_eventTable->item(row, column) ? m_eventTable->item(row, column)->text() : QString());
            return cells.join(QLatin1Char('\t'));
        };
        if (index.isValid()) {
            const qint64 at = index.siblingAtColumn(0).data(Qt::UserRole).toLongLong();
            menu.addAction(QStringLiteral("Go to this event"), this, [this, at] { emit timestampRequested(at); });
            menu.addSeparator();
            menu.addAction(QStringLiteral("Copy event"), this, [text = textOf(index.row())] { aquatrack::ui::copyText(text); });
        }
        QStringList all;
        for (int row = 0; row < m_eventTable->rowCount(); ++row)
            all << textOf(row);
        if (all.size() > 1)
            menu.addAction(QStringLiteral("Copy all events"), this, [all] { aquatrack::ui::copyText(all.join(QLatin1Char('\n'))); });
    });
    m_tabs->addTab(QStringLiteral("Events"));
    m_tabPages->addWidget(m_eventTable);
    connect(m_tabs, &QTabBar::currentChanged, this, [this](int index) {
        m_tabPages->setCurrentIndex(index);
        // Copy and Clear belong to the log only.
        m_log->tools()->setVisible(index == 0 && !m_logFolded);
    });
    // Clicking a tab of a folded panel opens it, as in VS Code.
    connect(m_tabs, &QTabBar::tabBarClicked, this, [this](int index) {
        if (index >= 0 && m_logFolded)
            setLogFolded(false, true);
    });
    tabBody->addWidget(strip);
    tabBody->addWidget(m_tabPages, 1);
    // Room for the tabs and a few lines when open.
    tabCard->setMinimumHeight(kLogMinimum);
    split->addWidget(tabCard);

    // Panels fold to their header with the chevron; dragging stops at a
    // panel's minimum, so a header never disappears.
    for (int index = 0; index < 3; ++index)
        split->setCollapsible(index, false);
    // A taller window grows the picture, not the panels under it.
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 0);
    split->setStretchFactor(2, 0);
    // Readable from the start, so every handle can move both ways. Saved
    // heights replace these once settings load (setPanelHeights).
    split->setSizes({1000, kDefaultActivityHeight, kDefaultLogHeight});
    // Only drags emit splitterMoved; restoring heights does not.
    connect(split, &QSplitter::splitterMoved, this, &ReviewPanel::panelHeightsChanged);
}

ReviewPanel::PanelHeights ReviewPanel::panelHeights() const
{
    // The open height of each panel: a folded one keeps the height it will
    // open to, and heights not yet applied are still the ones to keep.
    PanelHeights heights{m_openHeight[1], m_openHeight[2]};
    if (m_pendingHeights)
        return *m_pendingHeights;
    const auto sizes = m_logSplit->sizes();
    if (sizes.size() == 3 && m_logSplit->isVisible()) {
        if (!isPaneFolded(1))
            heights.activity = sizes.at(1);
        if (!isPaneFolded(2))
            heights.log = sizes.at(2);
    }
    return heights;
}

void ReviewPanel::setPanelHeights(PanelHeights heights)
{
    heights.activity = std::max(0, heights.activity);
    heights.log = std::max(0, heights.log);
    m_openHeight[1] = heights.activity;
    m_openHeight[2] = heights.log;
    m_pendingHeights = heights;
    applyPanelHeights();
}

void ReviewPanel::applyPanelHeights()
{
    if (!m_pendingHeights)
        return;
    const auto sizes = m_logSplit->sizes();
    if (sizes.size() < 3)
        return;
    const int total = sizes.at(0) + sizes.at(1) + sizes.at(2);
    // Until the splitter is on screen its size is a placeholder (built,
    // or laid out on a hidden page), and heights applied then are squeezed
    // to the minimum; wait until it is shown at its real size.
    if (!m_logSplit->isVisible() || total <= 0)
        return;
    // A folded panel is its header's height, whatever it opens to; measured
    // now, on screen, since a fold restored before the page was shown was
    // sized by a layout that had not settled.
    const auto height = [this](int index, int open) {
        return isPaneFolded(index) ? fitFoldedPane(index) : open;
    };
    const int activity = std::min(height(1, m_pendingHeights->activity), total);
    const int log = std::min(height(2, m_pendingHeights->log), total - activity);
    m_logSplit->setSizes({total - activity - log, activity, log});
    m_pendingHeights.reset();
}

int ReviewPanel::fitFoldedPane(int index)
{
    QWidget* pane = m_logSplit->widget(index);
    pane->setMinimumHeight(0);
    pane->setMaximumHeight(QWIDGETSIZE_MAX);
    // Settle the hidden body out of every nested layout before measuring.
    // A widget with a layout of its own is remembered by the layout around it
    // at its old size until updateGeometry(), which otherwise comes too late.
    for (QLayout* layout : pane->findChildren<QLayout*>()) {
        layout->invalidate();
        if (QWidget* owner = layout->parentWidget(); owner && owner != pane)
            owner->updateGeometry();
    }
    if (pane->layout()) {
        pane->layout()->invalidate();
        pane->layout()->activate();
    }
    const int header = pane->minimumSizeHint().height();
    pane->setFixedHeight(header);
    return header;
}

bool ReviewPanel::isPaneFolded(int index) const
{
    return index == 1 ? m_activity->isFolded() : index == 2 ? m_logFolded : false;
}

void ReviewPanel::foldPane(int index, bool folded)
{
    QWidget* pane = m_logSplit->widget(index);
    auto sizes = m_logSplit->sizes();
    const bool laidOut = m_logSplit->isVisible() && sizes.size() == 3;
    if (folded) {
        // Remember what it opens back to (only a real, open height).
        if (laidOut && pane->maximumHeight() == QWIDGETSIZE_MAX && sizes.at(index) > 0)
            m_openHeight[index] = sizes.at(index);
        // Just the header: its body is hidden by now.
        const int header = fitFoldedPane(index);
        if (laidOut) {
            // The picture takes the room the panel gave up.
            sizes[0] += sizes.at(index) - header;
            sizes[index] = header;
            m_logSplit->setSizes(sizes);
        }
    } else {
        pane->setMinimumHeight(index == 2 ? kLogMinimum : 0);
        pane->setMaximumHeight(QWIDGETSIZE_MAX);
        if (laidOut) {
            // Open to its last height, taken from the picture down to its
            // minimum.
            sizes = m_logSplit->sizes();
            const int spare = std::max(0, sizes.at(0) - m_logSplit->widget(0)->minimumHeight());
            const int grow = std::clamp(m_openHeight[index] - sizes.at(index), 0, spare);
            sizes[0] -= grow;
            sizes[index] += grow;
            m_logSplit->setSizes(sizes);
        }
    }
}

void ReviewPanel::setLogFolded(bool folded, bool fromUser)
{
    if (fromUser)
        m_logChosen = true;
    m_logAutoFolded = false;
    if (folded == m_logFolded)
        return;
    m_logFolded = folded;
    m_logFold->setExpanded(!folded);
    m_tabPages->setVisible(!folded);
    m_log->tools()->setVisible(!folded && m_tabs->currentIndex() == 0);
    foldPane(2, folded);
    if (fromUser)
        emit foldingChanged();
}

void ReviewPanel::fitLogToHeight()
{
    // In a short window the picture comes first: the log waits as its tab
    // strip until there is room, unless the user opened or folded it.
    if (m_logChosen || !isVisible())
        return;
    const bool shortWindow = height() < (m_pictureSize.isEmpty() ? kRoomForLog : kRoomForLogAndPicture);
    if (shortWindow && !m_logFolded) {
        setLogFolded(true, false);
        m_logAutoFolded = true;
    } else if (!shortWindow && m_logAutoFolded) {
        setLogFolded(false, false);
    }
}

QStringList ReviewPanel::foldedPanels() const
{
    QStringList folded;
    if (m_activity->isFolded())
        folded << QStringLiteral("activity");
    if (m_logFolded)
        folded << QStringLiteral("log");
    if (m_logAutoFolded)  // the window's size, not the user's choice
        folded.removeAll(QStringLiteral("log"));
    return folded;
}

void ReviewPanel::setFoldedPanels(const QStringList& ids)
{
    const bool activity = ids.contains(QStringLiteral("activity"));
    if (activity != m_activity->isFolded()) {
        m_activity->setFolded(activity);
        foldPane(1, activity);
    }
    setLogFolded(ids.contains(QStringLiteral("log")), false);
}

QWidget* ReviewPanel::buildHeader()
{
    auto* header = new QWidget(this);
    header->setObjectName(QStringLiteral("reviewHeader"));
    header->setAttribute(Qt::WA_StyledBackground, true);
    header->setStyleSheet(QStringLiteral("#reviewHeader{background:%1;border-bottom:1px solid %2}")
                              .arg(palette::Chrome.name(), palette::Line.name()));
    auto* column = new QVBoxLayout(header);
    column->setContentsMargins(16, 0, 16, 0);
    column->setSpacing(0);

    // One line: what is open and how far its checking is, then its facts.
    auto* line = new QWidget(header);
    line->setProperty("role", "bare");
    line->setFixedHeight(44);
    auto* row = new QHBoxLayout(line);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(16);
    // Middle elision keeps both ends of names like "video_001 to video_054".
    m_title = new ElidedLabel(QStringLiteral("Nothing open"), Qt::ElideMiddle, line);
    m_title->setObjectName(QStringLiteral("reviewTitle"));
    m_title->setProperty("role", "reviewTitle");
    m_title->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    row->addWidget(m_title, 0, Qt::AlignVCenter);
    m_status = new QWidget(line);
    m_status->setProperty("role", "bare");
    auto* statusRow = new QHBoxLayout(m_status);
    statusRow->setContentsMargins(0, 0, 0, 0);
    statusRow->setSpacing(8);
    m_statusDot = new QWidget(m_status);
    m_statusDot->setAttribute(Qt::WA_StyledBackground, true);
    m_statusDot->setFixedSize(8, 8);
    statusRow->addWidget(m_statusDot, 0, Qt::AlignVCenter);
    m_source = typedLabel(QString(), "small", m_status);
    m_source->setObjectName(QStringLiteral("annotationSource"));
    statusRow->addWidget(m_source, 0, Qt::AlignVCenter);
    m_status->hide();
    row->addWidget(m_status, 0, Qt::AlignVCenter);
    m_facts = new FactStrip(line);
    row->addWidget(m_facts, 1);
    column->addWidget(line);

    // Analysis of this footage found elsewhere (a sequence it is a clip of,
    // another project): offered, never applied without asking.
    m_reuseRow = new QWidget(header);
    m_reuseRow->setObjectName(QStringLiteral("reuseOffer"));
    auto* reuseLayout = new QHBoxLayout(m_reuseRow);
    reuseLayout->setContentsMargins(0, 0, 0, 10);
    reuseLayout->setSpacing(8);
    m_reuseText = typedLabel(QString(), "small", m_reuseRow);
    m_reuseText->setWordWrap(true);
    reuseLayout->addWidget(m_reuseText, 1);
    auto* reuse = textButton(QStringLiteral("Use these detections"), m_reuseRow, "primary");
    reuse->setObjectName(QStringLiteral("acceptReuse"));
    connect(reuse, &QPushButton::clicked, this, &ReviewPanel::reuseAccepted);
    reuseLayout->addWidget(reuse);
    auto* dismiss = textButton(QStringLiteral("Dismiss"), m_reuseRow);
    connect(dismiss, &QPushButton::clicked, this, &ReviewPanel::reuseDismissed);
    reuseLayout->addWidget(dismiss);
    m_reuseRow->hide();
    column->addWidget(m_reuseRow);

    m_drawRow = new QWidget(header);
    m_drawRow->setObjectName(QStringLiteral("drawHint"));
    m_drawRow->setProperty("role", "bare");
    m_drawRow->setFixedHeight(44);  // with or without buttons: the picture must not jump
    auto* drawLayout = new QHBoxLayout(m_drawRow);
    drawLayout->setContentsMargins(0, 0, 0, 10);
    drawLayout->setSpacing(8);
    m_drawText = typedLabel(QString(), "small", m_drawRow);
    m_drawText->setObjectName(QStringLiteral("drawHintText"));
    m_drawText->setWordWrap(true);
    drawLayout->addWidget(m_drawText, 1);
    m_drawTrack = textButton(QStringLiteral("Continue track"), m_drawRow);
    m_drawTrack->setObjectName(QStringLiteral("drawTrackAction"));
    connect(m_drawTrack, &QPushButton::clicked, this, &ReviewPanel::drawTrackActionRequested);
    drawLayout->addWidget(m_drawTrack);
    m_drawComplete = textButton(QStringLiteral("Frame complete (F)"), m_drawRow, "primary");
    m_drawComplete->setObjectName(QStringLiteral("drawFrameComplete"));
    connect(m_drawComplete, &QPushButton::clicked, this, &ReviewPanel::frameCompleteRequested);
    drawLayout->addWidget(m_drawComplete);
    // The keys (F, B, Space…) stay with the page after a click here.
    m_drawTrack->setFocusPolicy(Qt::TabFocus);
    m_drawComplete->setFocusPolicy(Qt::TabFocus);
    m_drawRow->hide();
    column->addWidget(m_drawRow);

    return header;
}

void ReviewPanel::setReuseOffer(const QString& text)
{
    m_reuseText->setText(text);
    m_reuseRow->setVisible(!text.isEmpty());
}

void ReviewPanel::setDrawHint(const DrawHint& hint)
{
    if (hint == m_drawHint)  // asked on every frame of playback
        return;
    m_drawHint = hint;
    m_drawText->setText(hint.text);
    m_drawTrack->setText(hint.trackAction);
    m_drawTrack->setVisible(!hint.trackAction.isEmpty());
    m_drawComplete->setVisible(hint.canComplete);
    m_drawRow->setVisible(!hint.text.isEmpty());
}

void ReviewPanel::setMediaTitle(const QString& title, const QStringList& facts)
{
    m_title->setFullText(title);
    m_facts->setFacts(facts);
}

void ReviewPanel::setAnnotationSource(const QString& text, const QColor& accent,
                                      const QString& details)
{
    m_sourceText = text;
    m_title->setDetails(details);
    m_status->setToolTip(details.isEmpty() ? text : text + QStringLiteral("\n") + details);
    m_status->setVisible(!text.isEmpty() && !m_compactHeader);
    m_source->setText(m_source->fontMetrics().elidedText(text, Qt::ElideMiddle, 320));
    // A colour only where it says something.
    m_statusDot->setVisible(accent != palette::TextDim);
    m_statusDot->setStyleSheet(QStringLiteral("background:%1;border-radius:4px").arg(accent.name()));
}

void ReviewPanel::clearPicture()
{
    m_view->clear();
    m_pictureSize = {};
    fitLogToHeight();
    emit pictureSpaceChanged();
}

int ReviewPanel::widthForPicture() const
{
    if (m_pictureSize.isEmpty())
        return 0;
    // Hints above the picture come and go; the columns stay where they are.
    int room = m_view->height();
    for (const QWidget* hint : {m_drawRow, m_reuseRow})
        if (hint->isVisible())
            room += hint->height();
    return int(std::ceil(double(room) * m_pictureSize.width() / m_pictureSize.height())) + 2;
}

bool ReviewPanel::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_view && event->type() == QEvent::Resize) {
        const auto* resize = static_cast<QResizeEvent*>(event);
        if (resize->size().height() != resize->oldSize().height())
            emit pictureSpaceChanged();
    }
    return QWidget::eventFilter(watched, event);
}

void ReviewPanel::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    applyPanelHeights();
    fitLogToHeight();
}

void ReviewPanel::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    setCompactHeader(width() < 640);
    // Heights saved last session go in at the first real layout.
    applyPanelHeights();
    fitLogToHeight();
    // A narrow transport keeps step and play; Home and End still jump.
    const bool narrow = width() < 600;
    if (!m_transport.isEmpty()) {
        m_transport.first()->setVisible(!narrow);
        m_transport.last()->setVisible(!narrow);
        m_frameCounter->setVisible(width() >= 680);
        refreshPart();
    }
}

void ReviewPanel::setCompactHeader(bool compact)
{
    if (compact == m_compactHeader)
        return;
    m_compactHeader = compact;
    m_status->setVisible(!m_sourceText.isEmpty() && !compact);
}

QWidget* ReviewPanel::buildTransport()
{
    auto* bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("transportBar"));
    bar->setAttribute(Qt::WA_StyledBackground, true);
    bar->setFixedHeight(68);
    auto* column = new QVBoxLayout(bar);
    column->setContentsMargins(16, 6, 16, 6);
    column->setSpacing(0);

    // The whole width under the picture, so a pixel is as few frames as it
    // can be.
    m_frameSlider = new Scrubber(Qt::Horizontal, bar);
    m_frameSlider->setObjectName(QStringLiteral("frameScrubber"));
    m_frameSlider->setAccessibleName(QStringLiteral("Position in the video"));
    m_frameSlider->setFixedHeight(18);
    m_frameSlider->setEnabled(false);
    m_frameSlider->setCursor(Qt::PointingHandCursor);
    connect(m_frameSlider, &QSlider::valueChanged, this, &ReviewPanel::frameRequested);
    column->addWidget(m_frameSlider);

    // Under it, the time at the left, the controls in the exact middle, and
    // the frame with the picture's own actions at the right.
    auto* row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(0);
    column->addLayout(row, 1);
    const auto side = [bar, row] {
        auto* part = new QWidget(bar);
        part->setProperty("role", "bare");
        part->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);  // equal halves
        auto* parts = new QHBoxLayout(part);
        parts->setContentsMargins(0, 0, 0, 0);
        parts->setSpacing(4);
        return std::pair(part, parts);
    };

    const auto [left, leftRow] = side();
    m_clock = new QLabel(QStringLiteral("00:00"), left);
    m_clock->setProperty("role", "clock");
    m_clock->setEnabled(false);
    leftRow->addWidget(m_clock);
    m_clockTotal = new QLabel(QStringLiteral("/ 00:00"), left);
    m_clockTotal->setProperty("role", "clockTotal");
    m_clockTotal->setToolTip(QStringLiteral("Duration"));
    leftRow->addWidget(m_clockTotal);
    // What the colours above mean here, in words, and how to change them.
    m_partRow = new QWidget(left);
    m_partRow->setProperty("role", "bare");
    m_partRow->setObjectName(QStringLiteral("reviewPart"));
    auto* partRow = new QHBoxLayout(m_partRow);
    partRow->setContentsMargins(12, 0, 0, 0);
    partRow->setSpacing(6);
    m_partDot = new QLabel(m_partRow);
    m_partDot->setFixedSize(8, 8);
    partRow->addWidget(m_partDot);
    m_partText = new QLabel(m_partRow);
    m_partText->setObjectName(QStringLiteral("reviewPartText"));
    m_partText->setProperty("role", "clockTotal");
    partRow->addWidget(m_partText);
    m_partDone = textButton(QStringLiteral("Mark as checked"), m_partRow, "ghost");
    m_partDone->setObjectName(QStringLiteral("reviewPartDone"));
    m_partDone->setFocusPolicy(Qt::TabFocus);
    partRow->addWidget(m_partDone);
    leftRow->addWidget(m_partRow);
    m_partRow->hide();
    leftRow->addStretch(1);
    const auto markReviewed = [this](const aquatrack::ui::ReviewPart& part) {
        emit partReviewed(part.first, part.last,
                          static_cast<Scrubber*>(m_frameSlider)->hasClips() ? part.name : QString());
    };
    static_cast<Scrubber*>(m_frameSlider)->markReviewed = markReviewed;
    static_cast<Scrubber*>(m_frameSlider)->forget = [this](const aquatrack::ui::ReviewPart& part) {
        emit partForgotten(part.first, part.last);
    };
    connect(m_partDone, &QPushButton::clicked, this, [this, markReviewed] {
        if (const auto* part = static_cast<Scrubber*>(m_frameSlider)->partAt(m_frameSlider->value()))
            markReviewed(aquatrack::ui::ReviewPart(*part));  // (the line is redrawn on the way)
    });
    connect(m_frameSlider, &QSlider::valueChanged, this, &ReviewPanel::refreshPart);
    row->addWidget(left, 1);

    auto* deck = new QWidget(bar);
    deck->setProperty("role", "bare");
    auto* controls = new QHBoxLayout(deck);
    controls->setContentsMargins(0, 0, 0, 0);
    controls->setSpacing(4);
    const auto control = [this, deck, controls](Glyph glyph, const QString& tip, auto&& action) {
        auto* button = new QPushButton(deck);
        button->setProperty("role", "transport");
        // Phosphor's carets are drawn smaller than its skip marks; size them
        // up so the four controls read as one family.
        const bool step = glyph == Glyph::StepBack || glyph == Glyph::StepForward;
        const int size = step ? 18 : 14;
        button->setIcon(glyphIcon(glyph, size, palette::TextSecondary, palette::TextPrimary));
        button->setIconSize(QSize(size, size));
        button->setToolTip(tip);
        button->setCursor(Qt::PointingHandCursor);
        button->setFocusPolicy(Qt::NoFocus);
        button->setEnabled(false);
        connect(button, &QPushButton::clicked, this, action);
        controls->addWidget(button);
        m_transport << button;
        return button;
    };
    control(Glyph::JumpStart, QStringLiteral("Go to the first frame  (Home)"),
            [this] { emit frameRequested(1); })
        ->setObjectName(QStringLiteral("transportStart"));
    control(Glyph::StepBack, QStringLiteral("Back one frame  (Left)\nShift+Left: back one second"),
            [this] { emit stepRequested(-1); })
        ->setObjectName(QStringLiteral("transportBack"));

    m_play = new QPushButton(deck);
    m_play->setObjectName(QStringLiteral("transportPlay"));
    m_play->setProperty("role", "play");
    m_play->setIconSize(QSize(16, 16));
    m_play->setToolTip(QStringLiteral("Play / pause  (Space or K)"));
    m_play->setCursor(Qt::PointingHandCursor);
    m_play->setFocusPolicy(Qt::NoFocus);
    m_play->setEnabled(false);
    connect(m_play, &QPushButton::clicked, this, &ReviewPanel::playToggled);
    controls->addSpacing(4);
    controls->addWidget(m_play);
    controls->addSpacing(4);
    setPlaying(false);

    control(Glyph::StepForward,
            QStringLiteral("Forward one frame  (Right)\nShift+Right: forward one second"),
            [this] { emit stepRequested(1); })
        ->setObjectName(QStringLiteral("transportForward"));
    control(Glyph::JumpEnd, QStringLiteral("Go to the last frame  (End)"),
            [this] { emit frameRequested(std::max(1, m_totalFrames)); })
        ->setObjectName(QStringLiteral("transportEnd"));
    row->addWidget(deck, 0, Qt::AlignVCenter);

    const auto [right, rightRow] = side();
    rightRow->addStretch(1);
    m_frameCounter = new QLabel(QStringLiteral("No frames"), right);
    m_frameCounter->setObjectName(QStringLiteral("frameCounter"));
    m_frameCounter->setProperty("role", "clockTotal");
    rightRow->addWidget(m_frameCounter);
    rightRow->addSpacing(8);
    m_resolution = textButton(QStringLiteral("Full"), right, "ghost");
    m_resolution->setObjectName(QStringLiteral("playbackResolution"));
    m_resolution->setFocusPolicy(Qt::TabFocus);
    auto* sizes = new QMenu(m_resolution);
    aquatrack::ui::roundMenu(sizes);
    // Filled when opened: the sizes depend on the video.
    connect(sizes, &QMenu::aboutToShow, this, [this, sizes] {
        sizes->clear();
        sizes->addSection(QStringLiteral("Playback resolution"));
        const std::pair<const char*, double> choices[] = {{"full", 1.0}, {"half", 0.5}, {"quarter", 0.25}};
        for (const auto& [id, scale] : choices) {
            const QString key = QString::fromLatin1(id);
            QString text = key.left(1).toUpper() + key.mid(1);
            if (!m_pictureSize.isEmpty()) {
                const QSize size = aquatrack::media::decodedSize(m_pictureSize, 1920, scale);
                text += QStringLiteral("\t%1 × %2").arg(size.width()).arg(size.height());
            }
            auto* action = sizes->addAction(text, this, [this, key] { emit playbackResolutionChosen(key); });
            action->setCheckable(true);
            action->setChecked(m_resolution->property("resolution").toString() == key);
        }
        sizes->addSeparator();
        sizes->addAction(QStringLiteral("Paused pictures are always full"))->setEnabled(false);
    });
    m_resolution->setMenu(sizes);
    setPlaybackResolution(QStringLiteral("full"));
    rightRow->addWidget(m_resolution);
    auto* snapshot = iconButton(Glyph::Camera, QStringLiteral("Save a snapshot of this frame"), right);
    connect(snapshot, &QPushButton::clicked, this, &ReviewPanel::snapshotRequested);
    rightRow->addWidget(snapshot);
    auto* fullscreen = iconButton(Glyph::Fullscreen, QStringLiteral("Toggle full screen"), right);
    connect(fullscreen, &QPushButton::clicked, this, &ReviewPanel::fullscreenRequested);
    rightRow->addWidget(fullscreen);
    row->addWidget(right, 1);
    return bar;
}

void ReviewPanel::configureSequence(int frames, int frameRate, qint64 durationMs)
{
    m_totalFrames = frames;
    m_frameRate = std::max(1, frameRate);
    m_durationMs = durationMs >= 0 ? durationMs : qint64(frames) * 1000 / m_frameRate;
    m_play->setEnabled(frames > 0);
    for (auto* button : m_transport)
        button->setEnabled(frames > 0);
    m_frameSlider->setEnabled(frames > 0);
    m_clock->setEnabled(frames > 0);
    if (frames <= 0) {
        showClock(0, 0, 0);
        setPlaying(false);
    }
    const QSignalBlocker blocker(m_frameSlider);
    m_frameSlider->setRange(1, std::max(1, frames));
    m_timeline->setSequenceLength(frames, m_frameRate);
    m_activity->setDuration(frames > 0 ? m_durationMs : 0);
}

void ReviewPanel::showFrame(const QImage& image, const QVector<aquatrack::GroundTruth>& annotations,
                            int frame, int total, qint64 timeMs, QSize sourceSize, QRect area)
{
    const QSize size = sourceSize.isValid() ? sourceSize : image.size();
    m_view->setFrame(image, annotations, sourceSize, area);
    if (size != m_pictureSize) {
        m_pictureSize = size;
        fitLogToHeight();
        emit pictureSpaceChanged();
    }
    m_view->setFrameInfo(frame, total, timeMs);
    {
        const QSignalBlocker blocker(m_frameSlider);
        m_frameSlider->setValue(frame);
    }
    m_timeline->setCurrentFrame(frame);
    m_activity->setPlayhead(timeMs);
    showClock(frame, total, timeMs);
}

void ReviewPanel::showClock(int frame, int total, qint64 timeMs)
{
    if (total <= 0) {
        m_clock->setText(QStringLiteral("00:00"));
        m_clock->setToolTip(QString());
        m_clockTotal->setText(QStringLiteral("/ 00:00"));
        m_frameCounter->setText(QStringLiteral("No frames"));
        return;
    }
    // Hours only in footage that has them.
    const qint64 length = m_durationMs > 0 ? m_durationMs : qint64(total) * 1000 / m_frameRate;
    const auto brief = [length](qint64 ms) { return clock(ms).mid(length < 3'600'000 ? 3 : 0); };
    m_clock->setText(brief(timeMs));
    m_clock->setToolTip(QStringLiteral("Timecode %1  (hours:minutes:seconds:frames)").arg(timecode(timeMs, m_frameRate)));
    m_clockTotal->setText(QStringLiteral("/ ") + brief(length));
    refreshPart();  // (the slider follows the video without a signal)
}

void ReviewPanel::setPlaybackResolution(const QString& id)
{
    m_resolution->setProperty("resolution", id);
    m_resolution->setText(id.left(1).toUpper() + id.mid(1));
    m_resolution->setToolTip(QStringLiteral("Playback resolution: choose Half or Quarter if video plays slowly.\n"
                                            "Detection, exports and paused pictures are not affected."));
}

void ReviewPanel::setPlaying(bool playing)
{
    m_play->setIcon(glyphIcon(playing ? Glyph::Pause : Glyph::Play, 16, palette::TextPrimary, palette::TextPrimary));
    m_play->setToolTip(playing ? QStringLiteral("Pause  (Space or K)")
                               : QStringLiteral("Play  (Space or K)"));
    m_play->setProperty("playing", playing);
    m_play->style()->unpolish(m_play);
    m_play->style()->polish(m_play);
}

void ReviewPanel::setEventsTable(const std::vector<analytics::SurveyEvent>& events)
{
    m_eventTable->setRowCount(int(events.size()));
    for (int row = 0; row < int(events.size()); ++row) {
        const auto& event = events.at(std::size_t(row));
        auto* time = textCell(shortClock(event.atMs));
        time->setData(Qt::UserRole, qlonglong(event.atMs));
        time->setForeground(palette::TextSecondary);
        m_eventTable->setItem(row, 0, time);
        auto* description = textCell(QString::fromStdString(event.description));
        switch (event.severity) {
        case analytics::EventSeverity::Alert:
            description->setForeground(palette::Danger);
            break;
        case analytics::EventSeverity::Warning:
            description->setForeground(palette::Warning);
            break;
        case analytics::EventSeverity::Info:
            description->setForeground(palette::TextSecondary);
            break;
        }
        m_eventTable->setItem(row, 1, description);
    }
    m_tabs->setTabText(1, events.empty() ? QStringLiteral("Events")
                                         : QStringLiteral("Events (%1)").arg(events.size()));
}

void ReviewPanel::setReviewLine(const QVector<aquatrack::ui::FrameReview>& frames,
                                const QVector<aquatrack::ui::ReviewPart>& parts)
{
    static_cast<Scrubber*>(m_frameSlider)->setReview(frames, parts);
    refreshPart();
}

void ReviewPanel::setFrameWatched(int frame) { static_cast<Scrubber*>(m_frameSlider)->setWatched(frame); }

void ReviewPanel::refreshPart()
{
    // The duration is also under Fish activity.
    m_clockTotal->setVisible(width() >= kRoomInFull);
    if (m_totalFrames > 0) {
        const QLocale locale = QLocale::system();
        const QString frame = locale.toString(m_frameSlider->value());
        const QString total = locale.toString(m_totalFrames);
        const QString full = QStringLiteral("Frame %1 of %2").arg(frame, total);
        m_frameCounter->setText(width() < kRoomInFull ? QStringLiteral("%1 / %2").arg(frame, total) : full);
        m_frameCounter->setToolTip(full);
    }
    const auto* line = static_cast<Scrubber*>(m_frameSlider);
    const auto* part = line->partAt(m_frameSlider->value());
    const bool shown = part && line->isKnown() && width() >= kRoomForPart;
    m_partRow->setVisible(shown);
    if (!shown)
        return;
    const auto all = line->sum(*part);
    const QString where = line->hasClips() ? QStringLiteral("this clip") : QStringLiteral("this video");
    const bool brief = width() < kRoomInFull;
    m_partText->setText(Scrubber::text(all, width() < kRoomForCounts ? Scrubber::Words::Shortest
                                            : brief                  ? Scrubber::Words::Short
                                                                     : Scrubber::Words::Full));
    m_partDone->setText(brief ? QStringLiteral("Mark checked") : QStringLiteral("Mark as checked"));
    m_partText->setToolTip((brief ? Scrubber::text(all) + QLatin1Char('\n') : QString()) + (line->hasClips() ? part->name + QLatin1Char('\n') : QString()) +
                           QStringLiteral("Playing %1 turns the line above green.\n"
                                          "Its boxes count as real fish once they are checked.")
                               .arg(where));
    m_partDot->setStyleSheet(QStringLiteral("background:%1;border-radius:4px")
                                 .arg((all.left == 0 && all.boxes > 0) || all.watched == all.frames
                                          ? palette::Success.name()
                                      : all.boxes > 0 ? palette::Danger.name()
                                                      : palette::LineStrong.name()));
    m_partDone->setVisible(all.left > 0);
    m_partDone->setToolTip(QStringLiteral("You have watched %1 and its boxes are right:\n"
                                          "count the ones left as real fish.")
                               .arg(where));
}

void ReviewPanel::clearAnalytics()
{
    m_eventTable->setRowCount(0);
    m_activity->setActivity({}, {}, 0);
    m_tabs->setTabText(1, QStringLiteral("Events"));
}
