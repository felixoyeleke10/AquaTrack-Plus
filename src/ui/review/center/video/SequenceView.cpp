#include "ui/review/center/video/SequenceView.h"

#include "ui/AppTheme.h"
#include "ui/common/Glyphs.h"
#include "ui/common/Widgets.h"

#include <QContextMenuEvent>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QLineF>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QPainterPath>
#include <QPaintEvent>
#include <QSizePolicy>

#include <algorithm>
#include <optional>
#include <utility>

using namespace aquatrack::ui;

SequenceView::SequenceView(QWidget* parent) : QWidget(parent)
{
    // Small enough that a 720 px tall window fits the canvas card's header
    // and transport around it.
    setMinimumSize(320, 130);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true);              // cursor hints over boxes and handles
    setFocusPolicy(Qt::ClickFocus);      // Esc cancels a drag

    m_open = new QPushButton(QStringLiteral("Choose a video"), this);
    m_open->setObjectName(QStringLiteral("reviewOpenMedia"));
    m_open->setProperty("role", "primary");
    aquatrack::ui::setLabelIcon(m_open, aquatrack::ui::Glyph::Video, 16, Qt::white, Qt::white);
    m_open->setCursor(Qt::PointingHandCursor);
    connect(m_open, &QPushButton::clicked, this, &SequenceView::openRequested);
}

void SequenceView::setNothingOpen(bool nothing)
{
    m_open->setVisible(nothing);
    update();
}

void SequenceView::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    m_open->adjustSize();
    m_open->move((width() - m_open->width()) / 2, height() / 2 + 6);
}

// ------------------------------------------------------- Working on the picture

void SequenceView::setTool(Tool tool)
{
    if (tool == m_tool)
        return;
    m_tool = tool;
    m_drag = Drag::None;
    setCursor(tool == Tool::Draw && m_editable ? Qt::CrossCursor : Qt::ArrowCursor);
    emit toolChanged(tool);
    update();
}

void SequenceView::setEditable(bool editable)
{
    m_editable = editable;
    if (!editable)
        m_drag = Drag::None;
    update();
}

void SequenceView::setSelectedTrack(int track)
{
    if (track == m_selectedTrack)
        return;
    m_selectedTrack = track;
    update();
}

void SequenceView::setSelectedTracks(QSet<int> tracks)
{
    m_selectedTracks = std::move(tracks);
    update();
}

void SequenceView::setFrameComplete(bool complete)
{
    if (complete == m_frameComplete)
        return;
    m_frameComplete = complete;
    update();
}

void SequenceView::contextMenuEvent(QContextMenuEvent* event)
{
    if (m_image.isNull())
        return;
    m_drag = Drag::None;
    const auto* fish = fishAt(event->pos());
    emit contextMenuRequested(event->globalPos(), fish ? fish->trackId : 0);
}

QRect SequenceView::shownArea() const
{
    const QRect frame(QPoint(0, 0), m_sourceSize.isValid() ? m_sourceSize : m_image.size());
    const QRect area = m_area & frame;
    return area.isEmpty() ? frame : area;
}

QRect SequenceView::pictureRect() const
{
    const QSize scaled = shownArea().size().scaled(size(), Qt::KeepAspectRatio);
    return {(width() - scaled.width()) / 2, (height() - scaled.height()) / 2, scaled.width(),
            scaled.height()};
}

QPointF SequenceView::toSource(const QPointF& view) const
{
    const QRect target = pictureRect();
    const QRectF area = shownArea();
    if (target.isEmpty() || area.isEmpty())
        return {};
    const double x = area.x() + (view.x() - target.x()) * area.width() / double(target.width());
    const double y = area.y() + (view.y() - target.y()) * area.height() / double(target.height());
    return {std::clamp(x, area.left(), area.right()), std::clamp(y, area.top(), area.bottom())};
}

QRectF SequenceView::toView(const QRectF& source) const
{
    const QRect target = pictureRect();
    const QRectF area = shownArea();
    if (area.isEmpty())
        return {};
    const double sx = target.width() / area.width();
    const double sy = target.height() / area.height();
    return {target.x() + (source.x() - area.x()) * sx, target.y() + (source.y() - area.y()) * sy,
            source.width() * sx, source.height() * sy};
}

const aquatrack::GroundTruth* SequenceView::fishAt(const QPointF& view) const
{
    const aquatrack::GroundTruth* best = nullptr;
    double bestArea = 0.0;
    for (const auto& annotation : m_annotations) {
        if (!passes(annotation))
            continue;
        // A little slack around small boxes, so tiny fish can be clicked.
        const QRectF box = toView(annotation.box).adjusted(-3, -3, 3, 3);
        const double area = box.width() * box.height();
        if (box.contains(view) && (!best || area < bestArea)) {
            best = &annotation;
            bestArea = area;
        }
    }
    return best;
}

const aquatrack::GroundTruth* SequenceView::selectedBox() const
{
    if (m_selectedTrack <= 0)
        return nullptr;
    for (const auto& annotation : m_annotations)
        if (annotation.trackId == m_selectedTrack)
            return &annotation;
    return nullptr;
}

int SequenceView::handleAt(const QPointF& view) const
{
    const auto* selected = selectedBox();
    if (!selected || !m_editable || m_tool != Tool::Select)
        return -1;
    const QRectF box = toView(selected->box);
    const QPointF corners[4] = {box.topLeft(), box.topRight(), box.bottomRight(), box.bottomLeft()};
    for (int i = 0; i < 4; ++i)
        if (QLineF(corners[i], view).length() <= 7.0)
            return i;
    return -1;
}

void SequenceView::updateCursor(const QPointF& view)
{
    if (m_tool == Tool::Draw) {
        setCursor(m_editable ? Qt::CrossCursor : Qt::ForbiddenCursor);
        return;
    }
    const int corner = handleAt(view);
    if (corner == 0 || corner == 2)
        setCursor(Qt::SizeFDiagCursor);
    else if (corner == 1 || corner == 3)
        setCursor(Qt::SizeBDiagCursor);
    else if (const auto* selected = selectedBox();
             selected && m_editable && toView(selected->box).contains(view))
        setCursor(Qt::SizeAllCursor);
    else
        setCursor(fishAt(view) ? Qt::PointingHandCursor : Qt::ArrowCursor);
}

void SequenceView::mousePressEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || m_image.isNull()) {
        QWidget::mousePressEvent(event);
        return;
    }
    const QPointF view = event->position();
    m_dragStart = toSource(view);
    if (m_tool == Tool::Draw) {
        if (m_editable && pictureRect().contains(view.toPoint())) {
            m_drag = Drag::Draw;
            m_dragBox = QRectF(m_dragStart, m_dragStart);
        }
        return;
    }
    // Select: a corner resizes the selected box, its inside moves it, and
    // anywhere else picks whichever fish is there (or none).
    if (const int corner = handleAt(view); corner >= 0) {
        m_drag = Drag::Resize;
        m_dragCorner = corner;
        m_dragOrigin = m_dragBox = selectedBox()->box;
        return;
    }
    if (const auto* selected = selectedBox();
        selected && m_editable && toView(selected->box).contains(view)) {
        m_drag = Drag::Move;
        m_dragOrigin = m_dragBox = selected->box;
        return;
    }
    const auto* fish = fishAt(view);
    const int track = fish ? fish->trackId : 0;
    const bool toggle = event->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier);
    if (!toggle)
        setSelectedTrack(track);
    emit fishClicked(track, toggle);
}

void SequenceView::mouseMoveEvent(QMouseEvent* event)
{
    const QPointF view = event->position();
    if (m_drag == Drag::None) {
        updateCursor(view);
        return;
    }
    const QPointF point = toSource(view);
    const QSize space = m_sourceSize.isValid() ? m_sourceSize : m_image.size();
    if (m_drag == Drag::Draw) {
        m_dragBox = QRectF(m_dragStart, point).normalized();
    } else if (m_drag == Drag::Move) {
        QRectF moved = m_dragOrigin.translated(point - m_dragStart);
        // Keep the whole box on the picture.
        moved.moveLeft(std::clamp(moved.left(), 0.0, space.width() - moved.width()));
        moved.moveTop(std::clamp(moved.top(), 0.0, space.height() - moved.height()));
        m_dragBox = moved;
    } else {  // Resize: the dragged corner follows, the opposite one stays put
        const QPointF corners[4] = {m_dragOrigin.topLeft(), m_dragOrigin.topRight(),
                                    m_dragOrigin.bottomRight(), m_dragOrigin.bottomLeft()};
        m_dragBox = QRectF(corners[(m_dragCorner + 2) % 4], point).normalized();
    }
    update();
}

void SequenceView::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || m_drag == Drag::None) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    const Drag drag = std::exchange(m_drag, Drag::None);
    const QRectF box = m_dragBox.normalized();
    update();
    // Ignore slips: a box needs some size, and a move or resize must change it.
    if (box.width() < 3.0 || box.height() < 3.0)
        return;
    if (drag == Drag::Draw)
        emit boxDrawn(box);
    else if (box != m_dragOrigin)
        emit boxAdjusted(m_selectedTrack, box);
}

void SequenceView::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Escape && m_drag != Drag::None) {
        m_drag = Drag::None;  // cancel the drag, nothing changes
        update();
        return;
    }
    QWidget::keyPressEvent(event);
}

void SequenceView::setFrame(QImage image, QVector<aquatrack::GroundTruth> annotations,
                            QSize sourceSize, QRect area)
{
    m_area = area;
    m_sourceSize = sourceSize.isValid() ? sourceSize : image.size();
    m_image = std::move(image);
    m_annotations = std::move(annotations);
    update();
}

void SequenceView::setOverlays(const Overlays& overlays)
{
    m_overlays = overlays;
    update();
}

void SequenceView::setFrameInfo(int frame, int total, qint64 timeMs)
{
    m_frame = frame;
    m_total = total;
    m_timeMs = timeMs;
    update();
}

void SequenceView::setTrails(QHash<int, QVector<QPointF>> trails)
{
    m_trails = std::move(trails);
    update();
}

void SequenceView::clear()
{
    m_image = QImage();
    m_sourceSize = QSize();
    m_area = QRect();
    m_annotations.clear();
    m_trails.clear();
    m_lastTagged.clear();
    m_frame = m_total = 0;
    m_timeMs = 0;
    update();
}

bool SequenceView::passes(const aquatrack::GroundTruth& annotation) const
{
    if (m_overlays.speciesClassId >= 0 && annotation.classId != m_overlays.speciesClassId)
        return false;
    return double(annotation.confidence) >= m_overlays.minConfidence;
}

QVector<aquatrack::GroundTruth> SequenceView::visibleAnnotations() const
{
    QVector<aquatrack::GroundTruth> visible;
    for (const auto& annotation : m_annotations)
        if (passes(annotation))
            visible.push_back(annotation);
    return visible;
}

void SequenceView::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);

    // What the picture leaves free belongs to the card around it: no bars.
    painter.fillRect(rect(), aquatrack::ui::palette::Surface);

    if (m_image.isNull()) {
        painter.setPen(palette::TextDim);
        QFont font = painter.font();
        font.setPixelSize(13);
        painter.setFont(font);
        if (!m_open->isHidden())
            painter.drawText(QRect(0, 0, width(), height() / 2 - 8), Qt::AlignHCenter | Qt::AlignBottom,
                             QStringLiteral("Choose a video or sequence to review"));
        return;
    }

    const QRect target = pictureRect();
    // Annotations are in source pixels, which differ from the decoded image's
    // when a large video was scaled down for display.
    const QRectF area = shownArea();
    const QSizeF space = m_sourceSize.isValid() ? m_sourceSize : m_image.size();
    const qreal decodedX = m_image.width() / space.width();
    const qreal decodedY = m_image.height() / space.height();
    painter.drawImage(QRectF(target), m_image,
                      QRectF(area.x() * decodedX, area.y() * decodedY, area.width() * decodedX, area.height() * decodedY));
    const qreal scaleX = target.width() / area.width();
    const qreal scaleY = target.height() / area.height();
    const auto pointToView = [&](const QPointF& point) {
        return QPointF(target.x() + (point.x() - area.x()) * scaleX, target.y() + (point.y() - area.y()) * scaleY);
    };
    // A box may reach a little over the edge of the picture.
    painter.setClipRect(target);

    // ---- Track trails, drawn under the boxes --------------------------
    if (m_overlays.showTracks) {
        for (auto it = m_trails.cbegin(); it != m_trails.cend(); ++it) {
            const auto& points = it.value();
            if (points.size() < 2)
                continue;
            const QColor colour = trackColor(it.key());
            QPainterPath path;
            path.moveTo(pointToView(points.first()));
            for (int i = 1; i < points.size(); ++i)
                path.lineTo(pointToView(points.at(i)));
            // Fade the tail so the newest motion reads strongest.
            QPen pen(colour, 1.8, Qt::DashLine, Qt::RoundCap);
            QColor faded = colour;
            faded.setAlpha(150);
            pen.setColor(faded);
            pen.setDashPattern({4, 3});
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(path);
        }
    }

    // ---- Boxes -------------------------------------------------------
    // Species on screen and how many of each. Their colour only means
    // something when boxes are coloured by species (track colours off).
    struct LegendEntry {
        QString name;
        QColor colour;
        int count = 0;
    };
    QVector<LegendEntry> legend;
    struct Tag {
        QRectF box;
        QColor colour;
        int trackId = 0;
        float confidence = 0.0F;
    };
    QVector<Tag> tags;
    for (const auto& annotation : m_annotations) {
        if (!passes(annotation))
            continue;
        QColor colour = m_overlays.showTracks ? trackColor(annotation.trackId)
                                              : speciesColor(annotation.classId);
        // With fish selected, they stand out and the others step back.
        const bool primary = m_selectedTrack > 0 && annotation.trackId == m_selectedTrack;
        const bool selected = primary || m_selectedTracks.contains(annotation.trackId);
        if ((m_selectedTrack > 0 || !m_selectedTracks.isEmpty()) && !selected)
            colour.setAlpha(90);
        // The primary box follows a move or resize while it is dragged.
        const bool dragging = primary && (m_drag == Drag::Move || m_drag == Drag::Resize);
        const QRectF box = dragging ? toView(m_dragBox)
                                    : toView(annotation.box);

        if (m_overlays.showDetections || selected) {
            painter.setBrush(Qt::NoBrush);
            // A box the tracker kept below the detection threshold is its
            // guess at where the fish went: dashed, so it reads as weaker.
            QPen outline(colour, selected ? 2.6 : 1.5);
            if (annotation.keptByTracker)
                outline.setDashPattern({3, 3});
            painter.setPen(outline);
            painter.drawRoundedRect(box, 2.5, 2.5);
            // Corner ticks read as a targeting reticle at small box sizes.
            const qreal tick = std::min<qreal>(6.0, std::min(box.width(), box.height()) / 3.0);
            painter.setPen(QPen(colour, 2.4, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(box.topLeft(), box.topLeft() + QPointF(tick, 0));
            painter.drawLine(box.topLeft(), box.topLeft() + QPointF(0, tick));
            painter.drawLine(box.bottomRight(), box.bottomRight() - QPointF(tick, 0));
            painter.drawLine(box.bottomRight(), box.bottomRight() - QPointF(0, tick));
        }
        if (m_overlays.showIds)
            tags.push_back({box, colour, annotation.trackId, annotation.confidence});

        const QString species = aquatrack::BrackishMotSequence::className(annotation.classId);
        const auto known = std::find_if(legend.begin(), legend.end(),
                                        [&](const auto& item) { return item.name == species; });
        if (known == legend.end())
            legend.push_back({species, speciesColor(annotation.classId), 1});
        else
            ++known->count;
    }

    // ---- ID tags ------------------------------------------------------
    // Small tags hugging a corner of their box. Each tries above-left,
    // below-left, above-right and below-right; a tag that would cover
    // another is left out (its box keeps its colour), so a school of fish
    // stays readable instead of turning into a pile of labels. Tags shown
    // on the last frame are placed first, so in a crowd a name stays on its
    // fish instead of hopping between neighbours as their scores trade
    // places; then the most confident detections.
    QFont tagFont = painter.font();
    tagFont.setPixelSize(11);
    tagFont.setWeight(QFont::DemiBold);
    painter.setFont(tagFont);
    const QFontMetricsF tagMetrics(tagFont);
    std::stable_sort(tags.begin(), tags.end(), [this](const Tag& left, const Tag& right) {
        const bool leftShown = m_lastTagged.contains(left.trackId);
        const bool rightShown = m_lastTagged.contains(right.trackId);
        if (leftShown != rightShown)
            return leftShown;
        return left.confidence > right.confidence;
    });
    QSet<int> tagged;
    QVector<QRectF> placed;
    const QRectF bounds = QRectF(target).adjusted(2, 2, -2, -2);
    for (const Tag& tag : tags) {
        const QString text = QString::number(tag.trackId);
        const QSizeF size(tagMetrics.horizontalAdvance(text) + 8, tagMetrics.height() + 1);
        const QRectF& box = tag.box;
        const QPointF candidates[] = {
            {box.left(), box.top() - size.height() - 2},
            {box.left(), box.bottom() + 2},
            {box.right() - size.width(), box.top() - size.height() - 2},
            {box.right() - size.width(), box.bottom() + 2},
        };
        std::optional<QRectF> spot;
        for (const QPointF& corner : candidates) {
            const QRectF rect(corner, size);
            if (!bounds.contains(rect))
                continue;
            const bool clash = std::any_of(placed.cbegin(), placed.cend(), [&](const QRectF& other) {
                return other.adjusted(-1, -1, 1, 1).intersects(rect);
            });
            if (!clash) {
                spot = rect;
                break;
            }
        }
        if (!spot)
            continue;
        placed.push_back(*spot);
        tagged.insert(tag.trackId);
        painter.setPen(Qt::NoPen);
        painter.setBrush(tag.colour);
        painter.drawRoundedRect(*spot, 4, 4);
        // Dark text on light tags, white on dark ones.
        painter.setPen(tag.colour.lightnessF() > 0.55 ? QColor(8, 10, 14) : QColor(Qt::white));
        painter.drawText(*spot, Qt::AlignCenter, text);
    }

    m_lastTagged = std::move(tagged);
    painter.setClipping(false);

    // ---- Editing feedback -------------------------------------------------
    // Corner handles on the selected box (drag to resize, inside to move).
    if (const auto* chosen = selectedBox(); chosen && m_editable && m_tool == Tool::Select) {
        const QRectF box = (m_drag == Drag::Move || m_drag == Drag::Resize) ? toView(m_dragBox)
                                                                            : toView(chosen->box);
        painter.setPen(QPen(palette::Canvas, 1));
        painter.setBrush(Qt::white);
        for (const QPointF& corner : {box.topLeft(), box.topRight(), box.bottomRight(), box.bottomLeft()})
            painter.drawRect(QRectF(corner - QPointF(3.5, 3.5), QSizeF(7, 7)));
    }
    // A frame marked complete says so, top left: it is training data now.
    if (m_frameComplete) {
        QFont chipFont = painter.font();
        chipFont.setPixelSize(11);
        chipFont.setWeight(QFont::DemiBold);
        painter.setFont(chipFont);
        const QString text = QStringLiteral("✓  Frame complete");
        const QRectF chip(target.left() + 10, target.top() + 10,
                          QFontMetricsF(chipFont).horizontalAdvance(text) + 20, 22);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(22, 120, 72, 220));
        painter.drawRoundedRect(chip, 11, 11);
        painter.setPen(Qt::white);
        painter.drawText(chip, Qt::AlignCenter, text);
    }
    // The box being drawn around a missed fish.
    if (m_drag == Drag::Draw) {
        QPen pen(palette::Accent, 2, Qt::DashLine);
        painter.setPen(pen);
        painter.setBrush(QColor(255, 255, 255, 25));
        painter.drawRect(toView(m_dragBox));
    }

    // ---- Species count, top right -------------------------------------
    // One quiet chip per species; the frame number and time are already in
    // the transport bar, so nothing else covers the picture.
    if (!legend.isEmpty()) {
        QFont chipFont = painter.font();
        chipFont.setPixelSize(11);
        chipFont.setWeight(QFont::Medium);
        painter.setFont(chipFont);
        const QFontMetricsF chipMetrics(chipFont);
        const bool dots = !m_overlays.showTracks;
        qreal right = target.right() - 10;
        const qreal top = target.top() + 10;
        const qreal height = chipMetrics.height() + 8;
        for (auto it = legend.crbegin(); it != legend.crend(); ++it) {
            const QString count = QLocale::system().toString(it->count);
            const qreal width = 10 + (dots ? 12 : 0) + chipMetrics.horizontalAdvance(it->name) + 6 +
                                chipMetrics.horizontalAdvance(count) + 10;
            const QRectF chip(right - width, top, width, height);
            if (chip.left() < target.left() + 10)
                break;
            painter.setPen(QPen(QColor(255, 255, 255, 26), 1.0));
            painter.setBrush(palette::Plate);
            painter.drawRoundedRect(chip, height / 2, height / 2);
            qreal x = chip.left() + 10;
            if (dots) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(it->colour);
                painter.drawEllipse(QRectF(x, chip.center().y() - 3.5, 7, 7));
                x += 12;
            }
            painter.setPen(palette::OnPlate);
            const QRectF nameRect(x, chip.top(), chipMetrics.horizontalAdvance(it->name) + 1, height);
            painter.drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter, it->name);
            painter.drawText(QRectF(nameRect.right() + 6, chip.top(),
                                    chipMetrics.horizontalAdvance(count) + 1, height),
                             Qt::AlignLeft | Qt::AlignVCenter, count);
            right = chip.left() - 6;
        }
    }
}
