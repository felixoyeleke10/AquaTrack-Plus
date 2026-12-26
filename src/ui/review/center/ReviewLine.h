#pragma once

#include <QVector>

class QPainter;
class QRectF;
class QString;

// Along a timeline: what has been checked, and what is left.
//
// Thick and red where most boxes are still to check, amber where some are,
// thin and green where none is, thin and grey where there is nothing to
// check. The thickness says it without the colours, too.
namespace aquatrack::ui {

struct FrameReview {
    int boxes = 0;
    int left = 0;           // not checked by anybody yet
    bool complete = false;  // marked complete, perhaps with no fish in it
};

// `frames`: one per frame, in order. Drawn across the area's width, centred
// on its height.
void paintReviewLine(QPainter& painter, const QRectF& area, const QVector<FrameReview>& frames);
// "12 of its 30 boxes still to check".
[[nodiscard]] QString reviewText(const FrameReview& frame);

}  // namespace aquatrack::ui
