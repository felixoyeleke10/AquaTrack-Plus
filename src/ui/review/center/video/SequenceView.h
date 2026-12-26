#pragma once

#include "data/BrackishMotSequence.h"

#include <QHash>
#include <QImage>
#include <QPointF>
#include <QSet>
#include <QVector>
#include <QWidget>

class QPushButton;

// The review canvas: the frame, its boxes, recent track trails, and the
// read-outs that belong on top of the video rather than beside it.
class SequenceView final : public QWidget {
    Q_OBJECT

public:
    struct Overlays {
        bool showDetections = true;
        bool showTracks = true;
        bool showIds = true;
        int speciesClassId = -1;  // -1 = every species
        double minConfidence = 0.0;
    };

    explicit SequenceView(QWidget* parent = nullptr);

    // `sourceSize` is the pixel space the annotations are in; it differs from
    // the image's size when a large video was decoded scaled down.
    // `area` is the part of it to show, when the video has black bars
    // recorded into it (see media::pictureArea); empty: all of it.
    void setFrame(QImage image, QVector<aquatrack::GroundTruth> annotations,
                  QSize sourceSize = {}, QRect area = {});
    // What is on screen, without the room around the picture.
    [[nodiscard]] QPixmap grabPicture() { return grab(pictureRect()); }
    void setOverlays(const Overlays& overlays);
    void setFrameInfo(int frame, int total, qint64 timeMs);
    // Recent centre points per track, in image coordinates, oldest first.
    void setTrails(QHash<int, QVector<QPointF>> trails);
    void clear();

    [[nodiscard]] QVector<aquatrack::GroundTruth> visibleAnnotations() const;

    // ---- Working on the picture
    // Select picks a fish (and drags its box to fix it); Draw adds a box
    // for a fish the detector missed.
    enum class Tool { Select, Draw };
    void setTool(Tool tool);
    [[nodiscard]] Tool tool() const { return m_tool; }
    // Whether boxes may be drawn or changed (a project is open).
    void setEditable(bool editable);
    // The fish shown as selected (0: none): its box stands out, others dim.
    // It gets the handles; `setSelectedTracks` highlights the rest of a
    // multiple selection.
    void setSelectedTrack(int track);
    void setSelectedTracks(QSet<int> tracks);
    // Nothing is open (rather than a frame still on its way).
    void setNothingOpen(bool nothing);
    // The frame on screen was marked complete (every fish boxed and checked).
    void setFrameComplete(bool complete);

signals:
    // The empty view's button: choose something to review.
    void openRequested();
    // Clicked on a fish's box (0: on open water); `toggle` with Shift or Ctrl
    // held (add it to the selection, or take it out).
    void fishClicked(int track, bool toggle);
    // Right-click: the fish under the pointer (0: open water), and where.
    void contextMenuRequested(QPoint globalPosition, int track);
    // A box drawn with the Draw tool, in source pixels.
    void boxDrawn(QRectF box);
    // The selected fish's box moved or resized on this frame, in source pixels.
    void boxAdjusted(int track, QRectF box);
    void toolChanged(SequenceView::Tool tool);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    // The source pixels on show: the frame without its black bars.
    [[nodiscard]] QRect shownArea() const;
    // Where the picture is drawn, and the mapping between it and source pixels.
    [[nodiscard]] QRect pictureRect() const;
    [[nodiscard]] QPointF toSource(const QPointF& view) const;
    [[nodiscard]] QRectF toView(const QRectF& source) const;
    // The visible fish whose box is under `view` (the smallest, if nested).
    [[nodiscard]] const aquatrack::GroundTruth* fishAt(const QPointF& view) const;
    [[nodiscard]] const aquatrack::GroundTruth* selectedBox() const;
    // Which corner handle of the selected box is under `view`: 0-3, or -1.
    [[nodiscard]] int handleAt(const QPointF& view) const;
    void updateCursor(const QPointF& view);
    [[nodiscard]] bool passes(const aquatrack::GroundTruth& annotation) const;

    QPushButton* m_open = nullptr;  // shown while nothing is open
    Tool m_tool = Tool::Select;
    bool m_editable = false;
    int m_selectedTrack = 0;
    QSet<int> m_selectedTracks;  // every selected fish (Shift/Ctrl-click)
    bool m_frameComplete = false;
    // A drag in progress, in source pixels: drawing, moving or resizing.
    enum class Drag { None, Draw, Move, Resize };
    Drag m_drag = Drag::None;
    QPointF m_dragStart;   // source pixels
    QRectF m_dragBox;      // the box as dragged so far
    QRectF m_dragOrigin;   // the selected box when the drag began
    int m_dragCorner = -1;

    QImage m_image;
    QSize m_sourceSize;
    QRect m_area;  // in source pixels; empty: the whole frame
    QVector<aquatrack::GroundTruth> m_annotations;
    QHash<int, QVector<QPointF>> m_trails;
    Overlays m_overlays;
    // Tracks whose ID tag was drawn on the last frame (they keep their tag
    // first next frame, see paintEvent).
    QSet<int> m_lastTagged;
    int m_frame = 0;
    int m_total = 0;
    qint64 m_timeMs = 0;
};
