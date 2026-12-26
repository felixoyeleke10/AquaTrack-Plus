#include "ui/common/SectionHeader.h"

#include "ui/AppTheme.h"
#include "ui/common/Widgets.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>

#include <cstdlib>

namespace aquatrack::ui {

namespace {
constexpr int kChevronBox = 18;  // room the chevron is drawn in, at the left
}

SectionHeader::SectionHeader(const QString& title, QWidget* parent)
    : QWidget(parent), m_chevronOnly(title.isEmpty())
{
    setProperty("role", "bare");
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
    setAttribute(Qt::WA_Hover);
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(kChevronBox + 2, 3, 6, 3);
    row->setSpacing(8);
    if (m_chevronOnly) {
        setFixedSize(kChevronBox + 8, 26);
        row->setContentsMargins(0, 0, 0, 0);
    } else {
        m_title = sectionLabel(title, this);
        row->addWidget(m_title);
        m_detail = typedLabel(QString(), "dim", this);
        m_detail->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        m_detail->hide();
        row->addWidget(m_detail, 1);
    }
    updateTip();
}

void SectionHeader::setExpanded(bool expanded)
{
    if (expanded == m_expanded)
        return;
    m_expanded = expanded;
    updateTip();
    update();
}

void SectionHeader::setDivider(bool divider)
{
    m_divider = divider;
    update();
}

void SectionHeader::setAlert(bool alert)
{
    if (alert == m_alert || !m_detail)
        return;
    m_alert = alert;
    m_detail->setContentsMargins(0, 0, alert ? 8 : 0, 0);  // the tag's own edge
    m_detail->setStyleSheet(alert ? QStringLiteral("color:%1;font-weight:600").arg(palette::Warning.name()) : QString());
    update();
}

void SectionHeader::setChevronAtEnd()
{
    m_chevronAtEnd = true;
    update();
}

void SectionHeader::setContentsInset(int left)
{
    layout()->setContentsMargins(left, 3, kChevronBox + 14, 3);
}

void SectionHeader::setTip(const QString& tip)
{
    m_tip = tip;
    updateTip();
}

void SectionHeader::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::EnabledChange) {
        if (m_title)
            m_title->setStyleSheet(isEnabled() ? QString()
                                               : QStringLiteral("color:%1").arg(palette::TextDim.name()));
        setCursor(isEnabled() ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
    QWidget::changeEvent(event);
}

void SectionHeader::toggle()
{
    m_expanded = !m_expanded;
    updateTip();
    update();
    emit toggled(m_expanded);
}

void SectionHeader::updateTip()
{
    QString tip = !m_tip.isEmpty() ? m_tip : m_expanded ? QStringLiteral("Collapse") : QStringLiteral("Expand");
    if (m_movable)
        tip += QStringLiteral("\nDrag to move this section");
    setToolTip(tip);
}

void SectionHeader::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    if (isEnabled() && (m_hovered || m_dragging || hasFocus())) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(m_dragging ? palette::AccentTint : palette::SurfaceRaised);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0, m_divider ? 2 : 0, 0, 0), 8, 8);
    }
    if (m_divider)
        painter.fillRect(QRectF(0, 0, width(), 1), palette::LineSoft);
    if (m_alert && m_detail->isVisible() && !m_detail->text().isEmpty()) {
        // Behind the right-aligned detail, as wide as its text.
        const QRectF label = m_detail->geometry();
        const double wide = m_detail->fontMetrics().horizontalAdvance(m_detail->text()) + 16;
        QColor tint = palette::Warning;
        tint.setAlpha(40);
        painter.setPen(Qt::NoPen);
        painter.setBrush(tint);
        painter.drawRoundedRect(QRectF(label.right() - wide, label.center().y() - 9.5, wide, 20), 10, 10);
    }
    // The chevron: pointing down when open, right when folded.
    const QPointF centre(m_chevronOnly    ? width() / 2.0
                         : m_chevronAtEnd ? width() - kChevronBox / 2.0 - 8
                                          : kChevronBox / 2.0 + 2,
                         m_title ? m_title->geometry().center().y() + 1.0 : height() / 2.0);
    QPen pen(!isEnabled() ? palette::Line : m_hovered ? palette::TextPrimary : palette::TextSecondary, 1.6, Qt::SolidLine,
             Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    if (m_expanded)
        painter.drawPolyline(QVector<QPointF>{centre + QPointF(-3.5, -1.5), centre + QPointF(0, 2),
                                              centre + QPointF(3.5, -1.5)});
    else
        painter.drawPolyline(QVector<QPointF>{centre + QPointF(-1.5, -3.5), centre + QPointF(2, 0),
                                              centre + QPointF(-1.5, 3.5)});
}

void SectionHeader::setMovable()
{
    m_movable = true;
    updateTip();
}

void SectionHeader::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        m_pressed = true;
        m_pressedAt = int(event->globalPosition().y());
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void SectionHeader::mouseMoveEvent(QMouseEvent* event)
{
    if (!m_pressed || !m_movable)
        return;
    const int y = int(event->globalPosition().y());
    if (!m_dragging && std::abs(y - m_pressedAt) >= QApplication::startDragDistance()) {
        m_dragging = true;
        setCursor(Qt::ClosedHandCursor);
        update();
    }
    if (m_dragging)
        emit dragged(y);
}

void SectionHeader::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || !m_pressed)
        return;
    // A click folds; the end of a drag does not.
    const bool click = !m_dragging && rect().contains(event->position().toPoint());
    m_pressed = false;
    m_dragging = false;
    setCursor(Qt::PointingHandCursor);
    update();
    if (click)
        toggle();
}

void SectionHeader::contextMenuEvent(QContextMenuEvent* event)
{
    if (m_movable)
        emit menuRequested(event->globalPos());
    else
        QWidget::contextMenuEvent(event);
}

void SectionHeader::keyPressEvent(QKeyEvent* event)
{
    if (m_movable && event->modifiers().testFlag(Qt::AltModifier) &&
        (event->key() == Qt::Key_Up || event->key() == Qt::Key_Down)) {
        emit moveRequested(event->key() == Qt::Key_Up ? -1 : 1);
        return;
    }
    if (event->key() == Qt::Key_Space || event->key() == Qt::Key_Return ||
        event->key() == Qt::Key_Enter) {
        toggle();
        return;
    }
    QWidget::keyPressEvent(event);
}

void SectionHeader::enterEvent(QEnterEvent* event)
{
    m_hovered = true;
    update();
    QWidget::enterEvent(event);
}

void SectionHeader::leaveEvent(QEvent* event)
{
    m_hovered = false;
    update();
    QWidget::leaveEvent(event);
}

}  // namespace aquatrack::ui
