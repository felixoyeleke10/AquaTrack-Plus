#include "ui/export/ReportPreview.h"

#include "ui/AppTheme.h"

#include <QImage>
#include <QKeyEvent>
#include <QPainter>
#include <QScrollBar>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace aquatrack::ui {
namespace {

constexpr double kGap = 20.0;
constexpr double kSteps[] = {0.25, 0.33, 0.5, 0.67, 0.75, 0.9, 1.0, 1.25, 1.5, 2.0, 3.0};

}  // namespace

ReportPreview::ReportPreview(QWidget* parent) : QAbstractScrollArea(parent)
{
    setObjectName(QStringLiteral("reportPreview"));
    setAccessibleName(QStringLiteral("Preview of the report"));
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    // Always there: fitting the width must not depend on whether it shows.
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
}

void ReportPreview::setPages(std::shared_ptr<ReportPages> pages, const QString& message)
{
    m_pages = std::move(pages);
    m_message = message;
    m_drawn.clear();
    layOut();
    viewport()->update();
    emit viewChanged();
}

double ReportPreview::zoom() const
{
    if (m_zoom > 0.0 || !m_pages)
        return m_zoom > 0.0 ? m_zoom : 1.0;
    return std::clamp((viewport()->width() - 2 * kGap) / m_pages->sheet().width(), 0.2, 1.6);
}

QSizeF ReportPreview::pageSize() const { return m_pages ? m_pages->sheet() * zoom() : QSizeF(); }

double ReportPreview::topOf(int page) const { return kGap + page * (pageSize().height() + kGap); }

void ReportPreview::layOut()
{
    const QSizeF page = pageSize();
    const int tall = m_pages ? int(std::ceil(topOf(m_pages->count()))) : 0;
    const int wide = m_pages ? int(std::ceil(page.width() + 2 * kGap)) : 0;
    verticalScrollBar()->setRange(0, std::max(0, tall - viewport()->height()));
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(48);
    horizontalScrollBar()->setRange(0, std::max(0, wide - viewport()->width()));
    horizontalScrollBar()->setPageStep(viewport()->width());
}

void ReportPreview::setZoom(double zoom)
{
    // The place at the top of the window stays at the top.
    const double page = m_pages ? pageSize().height() + kGap : 1.0;
    const double place = verticalScrollBar()->value() / page;
    m_zoom = zoom <= 0.0 ? 0.0 : std::clamp(zoom, kSteps[0], *std::prev(std::end(kSteps)));
    m_drawn.clear();
    layOut();
    if (m_pages)
        verticalScrollBar()->setValue(int(std::lround(place * (pageSize().height() + kGap))));
    viewport()->update();
    emit viewChanged();
}

void ReportPreview::zoomBy(int steps)
{
    double now = zoom();
    for (; steps > 0; --steps)
        if (const auto* next = std::upper_bound(std::begin(kSteps), std::end(kSteps), now + 0.01); next != std::end(kSteps))
            now = *next;
    for (; steps < 0; ++steps)
        if (const auto* next = std::lower_bound(std::begin(kSteps), std::end(kSteps), now - 0.01); next != std::begin(kSteps))
            now = *std::prev(next);
    setZoom(now);
}

int ReportPreview::currentPage() const
{
    if (!m_pages)
        return 0;
    // The page under the upper third of the window.
    const double at = verticalScrollBar()->value() + viewport()->height() / 3.0 - kGap;
    return std::clamp(int(at / (pageSize().height() + kGap)), 0, std::max(0, m_pages->count() - 1));
}

void ReportPreview::goToPart(int part)
{
    if (!m_pages)
        return;
    for (const auto& heading : m_pages->headings())
        if (heading.part == part) {
            verticalScrollBar()->setValue(int(topOf(heading.page) + heading.y * zoom() - 40));
            return;
        }
}

QPixmap ReportPreview::picture(int page)
{
    if (const auto found = m_drawn.constFind(page); found != m_drawn.cend())
        return *found;
    // A few pages either way are kept; the rest are drawn again when needed.
    m_drawn.removeIf([page](const auto& drawn) { return std::abs(drawn.key() - page) > 4; });
    const double ratio = devicePixelRatioF();
    // Charts are made for print, several times this size. Drawing the page
    // larger and shrinking all of it keeps their words readable.
    const double wanted = zoom() * ratio;
    const double scale = std::max(wanted, 2.0);
    QImage large((m_pages->sheet() * scale).toSize(), QImage::Format_RGB32);
    large.fill(Qt::white);
    QPainter painter(&large);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
    painter.scale(scale, scale);
    m_pages->paint(painter, page);
    painter.end();
    auto image = QPixmap::fromImage(
        large.scaled((pageSize() * ratio).toSize(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    image.setDevicePixelRatio(ratio);
    m_drawn.insert(page, image);
    return image;
}

void ReportPreview::paintEvent(QPaintEvent*)
{
    QPainter painter(viewport());
    painter.fillRect(viewport()->rect(), palette::Sunken);
    if (!m_pages) {
        painter.setPen(palette::TextDim);
        painter.drawText(viewport()->rect().adjusted(40, 40, -40, -40), Qt::AlignCenter | Qt::TextWordWrap, m_message);
        return;
    }
    const QSizeF size = pageSize();
    const double left = std::max(kGap, (viewport()->width() - size.width()) / 2) - horizontalScrollBar()->value();
    const int from = std::max(0, int((verticalScrollBar()->value() - kGap) / (size.height() + kGap)));
    for (int page = from; page < m_pages->count(); ++page) {
        const double top = topOf(page) - verticalScrollBar()->value();
        if (top > viewport()->height())
            break;
        const QPoint corner(int(std::lround(left)), int(std::lround(top)));
        painter.drawPixmap(corner, picture(page));
        painter.setPen(palette::Line);
        painter.drawRect(QRect(corner, size.toSize()).adjusted(-1, -1, 0, 0));
    }
}

void ReportPreview::resizeEvent(QResizeEvent* event)
{
    QAbstractScrollArea::resizeEvent(event);
    if (fitsWidth())
        setZoom(0.0);
    else
        layOut();
}

void ReportPreview::wheelEvent(QWheelEvent* event)
{
    if (event->modifiers().testFlag(Qt::ControlModifier)) {
        if (event->angleDelta().y() != 0)
            zoomBy(event->angleDelta().y() > 0 ? 1 : -1);
        event->accept();
        return;
    }
    QAbstractScrollArea::wheelEvent(event);
}

void ReportPreview::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Home)
        verticalScrollBar()->setValue(0);
    else if (event->key() == Qt::Key_End)
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
    else if (event->matches(QKeySequence::ZoomIn))
        zoomBy(1);
    else if (event->matches(QKeySequence::ZoomOut))
        zoomBy(-1);
    else
        QAbstractScrollArea::keyPressEvent(event);
}

void ReportPreview::scrollContentsBy(int, int)
{
    viewport()->update();
    emit viewChanged();
}

}  // namespace aquatrack::ui
