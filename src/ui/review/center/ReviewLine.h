#pragma once

#include <QString>
#include <QVector>

class QPainter;
class QRectF;

// Along the position slider: red where something is still to be reviewed,
// green once it has been watched or every box there is checked. Two colours
// and one thickness, so there is nothing to learn. Plain where there are no
// boxes and nobody has looked.
namespace aquatrack::ui {

struct FrameReview {
    int boxes = 0;
    int left = 0;           // not checked by anybody yet
    bool complete = false;  // marked complete, perhaps with no fish in it
    bool watched = false;   // seen by a reviewer, its boxes showing

    [[nodiscard]] bool toReview() const { return left > 0 && !watched; }
};

// One clip of a sequence, or the whole of a single video.
struct ReviewPart {
    QString name;
    int first = 1;  // frames, both included
    int last = 1;
};

// `frames`: one per frame, in order. `parts`: with several, a small gap is
// left between them where there is room.
void paintReviewLine(QPainter& painter, const QRectF& area, const QVector<FrameReview>& frames,
                     const QVector<ReviewPart>& parts = {});
// "12 of its 30 boxes still to check".
[[nodiscard]] QString reviewText(const FrameReview& frame);

}  // namespace aquatrack::ui
