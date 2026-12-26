#include "ui/review/center/ReviewLine.h"

#include "ui/AppTheme.h"

#include <QPainter>
#include <QPainterPath>
#include <QRectF>
#include <QString>

#include <algorithm>

namespace aquatrack::ui {

void paintReviewLine(QPainter& painter, const QRectF& area, const QVector<FrameReview>& frames)
{
    // Short blocks, not single pixels: those flicker between colours.
    constexpr int kBlock = 2;
    const int width = int(area.width());
    if (width < 1 || frames.isEmpty())
        return;
    painter.save();
    QPainterPath rounded;
    rounded.addRoundedRect(area, area.height() / 2, area.height() / 2);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setClipPath(rounded);
    painter.fillRect(area, palette::LineStrong);
    painter.setRenderHint(QPainter::Antialiasing, false);
    for (int x = 0; x < width; x += kBlock) {
        // Every frame in the block counts: it is green only when all of them
        // are done.
        const auto first = qsizetype(qint64(x) * frames.size() / width);
        const auto last = std::max(first + 1, qsizetype(qint64(x + kBlock) * frames.size() / width));
        bool left = false;
        bool done = false;
        for (auto at = first; at < last && at < frames.size(); ++at) {
            left = left || frames[at].toReview();
            done = done || frames[at].boxes > 0 || frames[at].complete || frames[at].watched;
        }
        if (left || done)
            painter.fillRect(QRectF(area.left() + x, area.top(), std::min(kBlock, width - x), area.height()),
                             left ? palette::Danger : palette::Success);
    }
    painter.restore();
}

QString reviewText(const FrameReview& frame)
{
    if (frame.left > 0)
        return frame.left == frame.boxes
                   ? QStringLiteral("%1 to check").arg(frame.left == 1 ? QStringLiteral("1 box")
                                                                       : QStringLiteral("%1 boxes").arg(frame.left))
                   : QStringLiteral("%1 of its %2 boxes still to check").arg(frame.left).arg(frame.boxes);
    if (frame.complete)
        return QStringLiteral("marked complete");
    return frame.boxes > 0 ? QStringLiteral("all checked") : QStringLiteral("no boxes");
}

}  // namespace aquatrack::ui
