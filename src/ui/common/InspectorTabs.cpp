#include "ui/common/InspectorTabs.h"

#include "ui/AppTheme.h"

#include <QFontMetrics>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QStackedWidget>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>

namespace aquatrack::ui {
namespace {

constexpr int kBarHeight = 44;
constexpr int kTabGap = 10;   // the least between two tabs
constexpr int kCountGap = 5;  // between a tab's name and its count

QString countText(int count)
{
    return count > 999 ? QStringLiteral("999+") : count > 0 ? QString::number(count) : QString();
}

QColor withAlpha(QColor colour, int alpha)
{
    colour.setAlpha(alpha);
    return colour;
}

}  // namespace

// The row of tabs. Painted as one widget so the slots share the width
// exactly and the underline sits on the bar's bottom rule.
class InspectorTabs::TabBar final : public QWidget {
public:
    explicit TabBar(InspectorTabs* owner) : QWidget(owner), m_owner(owner)
    {
        setFixedHeight(kBarHeight);
        setMouseTracking(true);
        setFocusPolicy(Qt::TabFocus);
        setAttribute(Qt::WA_Hover);
        setProperty("role", "bare");
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.fillRect(QRect(0, height() - 1, width(), 1), palette::Line);
        const auto& tabs = m_owner->m_tabs;
        if (tabs.isEmpty())
            return;

        const QFont label = tabFont(false);
        const QFont strong = tabFont(true);
        for (int index = 0; index < tabs.size(); ++index) {
            const auto& tab = tabs[index];
            const QRectF slot = slotRect(index);
            const bool current = index == m_owner->m_current;
            const bool hovered = index == m_hovered && tab.enabled && !current;
            const QColor tone = !tab.enabled ? withAlpha(palette::TextDim, 120)
                                : current    ? palette::TextPrimary
                                : hovered    ? palette::TextPrimary
                                             : palette::TextSecondary;

            if (hovered) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(palette::Surface);
                painter.drawRoundedRect(slot.adjusted(2, 4, -2, -4), 8, 8);
            }
            if (current) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(palette::Accent);
                painter.drawRoundedRect(QRectF(slot.left() + 6, height() - 2.5, slot.width() - 12, 2.5),
                                        1.2, 1.2);
            }

            const QFont& named = current ? strong : label;
            const QString count = countShown(index);
            const int nameWidth = QFontMetrics(named).horizontalAdvance(tab.label);
            const int countWidth =
                count.isEmpty() ? 0 : kCountGap + QFontMetrics(label).horizontalAdvance(count);
            QRectF text(slot.center().x() - (nameWidth + countWidth) / 2.0, 0, nameWidth + 2, height() - 1);
            painter.setFont(named);
            painter.setPen(tone);
            painter.drawText(text, Qt::AlignLeft | Qt::AlignVCenter, tab.label);
            if (!count.isEmpty()) {
                text.translate(nameWidth + kCountGap, 0);
                text.setWidth(countWidth + 2);
                painter.setFont(label);
                painter.setPen(current ? palette::AccentHover : palette::TextDim);
                painter.drawText(text, Qt::AlignLeft | Qt::AlignVCenter, count);
            }
        }

        if (m_keyboardFocus && hasFocus() && m_owner->m_current >= 0) {
            painter.setPen(QPen(palette::Accent, 1));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(slotRect(m_owner->m_current).adjusted(2.5, 3.5, -2.5, -4.5), 8, 8);
        }
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton)
            return;
        const int index = indexAt(event->position().toPoint());
        if (index >= 0 && m_owner->m_tabs[index].enabled)
            m_owner->setCurrentPage(index);
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        const int index = indexAt(event->position().toPoint());
        if (index != m_hovered) {
            m_hovered = index;
            setCursor(index >= 0 && m_owner->m_tabs[index].enabled ? Qt::PointingHandCursor
                                                                    : Qt::ArrowCursor);
            update();
        }
    }

    void leaveEvent(QEvent*) override
    {
        m_hovered = -1;
        update();
    }

    bool event(QEvent* event) override
    {
        if (event->type() == QEvent::ToolTip) {
            auto* help = static_cast<QHelpEvent*>(event);
            const int index = indexAt(help->pos());
            if (index >= 0) {
                const auto& tab = m_owner->m_tabs[index];
                QString text = tab.tooltip.isEmpty() ? tab.label : tab.tooltip;
                if (!tab.enabled)
                    text += QStringLiteral("\nNothing to show yet");
                QToolTip::showText(help->globalPos(), text, this);
            } else {
                QToolTip::hideText();
            }
            return true;
        }
        return QWidget::event(event);
    }

    // The focus ring is for keyboard users: shown when Tab lands here, not
    // when focus arrives some other way (a click, the window opening).
    void focusInEvent(QFocusEvent* event) override
    {
        m_keyboardFocus = event->reason() == Qt::TabFocusReason ||
                          event->reason() == Qt::BacktabFocusReason;
        QWidget::focusInEvent(event);
        update();
    }

    void focusOutEvent(QFocusEvent* event) override
    {
        m_keyboardFocus = false;
        QWidget::focusOutEvent(event);
        update();
    }

    void keyPressEvent(QKeyEvent* event) override
    {
        const int step = event->key() == Qt::Key_Left ? -1 : event->key() == Qt::Key_Right ? 1 : 0;
        if (step == 0) {
            QWidget::keyPressEvent(event);
            return;
        }
        const auto& tabs = m_owner->m_tabs;
        for (int index = m_owner->m_current + step; index >= 0 && index < tabs.size(); index += step)
            if (tabs[index].enabled) {
                m_owner->setCurrentPage(index);
                return;
            }
    }

private:
    QFont tabFont(bool current) const
    {
        QFont result = font();
        result.setPixelSize(12);
        result.setWeight(current ? QFont::DemiBold : QFont::Normal);
        return result;
    }

    // The count to draw on a tab. With no room for them all, only the chosen
    // tab shows its count, so that the names stay apart.
    QString countShown(int index) const
    {
        const auto& tabs = m_owner->m_tabs;
        const QFontMetrics metrics(tabFont(true));
        qreal total = 0;
        for (const auto& tab : tabs) {
            const QString count = tab.enabled ? countText(tab.count) : QString();
            total += metrics.horizontalAdvance(tab.label) + kTabGap +
                     (count.isEmpty() ? 0 : kCountGap + metrics.horizontalAdvance(count));
        }
        const auto& tab = tabs[index];
        return tab.enabled && (total <= width() || index == m_owner->m_current) ? countText(tab.count) : QString();
    }

    // Each tab is as wide as its words, and the spare width is shared out
    // equally. Measured in the heavier face, so choosing a tab moves nothing.
    QRectF slotRect(int index) const
    {
        const auto& tabs = m_owner->m_tabs;
        const QFontMetrics metrics(tabFont(true));
        qreal left = 0;
        qreal own = 0;
        qreal total = 0;
        for (int at = 0; at < tabs.size(); ++at) {
            const QString count = countShown(at);
            const qreal width = metrics.horizontalAdvance(tabs[at].label) +
                                (count.isEmpty() ? 0 : kCountGap + metrics.horizontalAdvance(count));
            if (at < index)
                left += width;
            if (at == index)
                own = width;
            total += width;
        }
        const qreal spare = (width() - total) / std::max<qreal>(1, qreal(tabs.size()));
        return {left + index * spare, 0, own + spare, qreal(height())};
    }

    int indexAt(const QPoint& point) const
    {
        for (int index = 0; index < m_owner->m_tabs.size(); ++index)
            if (slotRect(index).contains(point))
                return index;
        return -1;
    }

    InspectorTabs* m_owner;
    int m_hovered = -1;
    bool m_keyboardFocus = false;
};

InspectorTabs::InspectorTabs(QWidget* parent) : QWidget(parent)
{
    setProperty("role", "bare");
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    m_bar = new TabBar(this);
    column->addWidget(m_bar);
    m_stack = new QStackedWidget(this);
    m_stack->setProperty("role", "bare");
    column->addWidget(m_stack, 1);
}

int InspectorTabs::addPage(const QString& label, QWidget* page, const QString& tooltip)
{
    m_tabs.push_back({label, tooltip});
    m_stack->addWidget(page);
    const int index = int(m_tabs.size()) - 1;
    if (m_current < 0)
        setCurrentPage(index);
    m_bar->update();
    return index;
}

void InspectorTabs::setPageCount(int index, int count)
{
    if (index < 0 || index >= m_tabs.size() || m_tabs[index].count == count)
        return;
    m_tabs[index].count = count;
    m_bar->update();
}

void InspectorTabs::setPageEnabled(int index, bool enabled)
{
    if (index < 0 || index >= m_tabs.size() || m_tabs[index].enabled == enabled)
        return;
    m_tabs[index].enabled = enabled;
    if (!enabled && index == m_current) {
        for (int other = 0; other < m_tabs.size(); ++other)
            if (m_tabs[other].enabled) {
                setCurrentPage(other);
                break;
            }
    }
    m_bar->update();
}

void InspectorTabs::setCurrentPage(int index)
{
    if (index < 0 || index >= m_tabs.size() || index == m_current)
        return;
    m_current = index;
    m_stack->setCurrentIndex(index);
    m_bar->update();
    emit currentPageChanged(index);
}

}  // namespace aquatrack::ui
