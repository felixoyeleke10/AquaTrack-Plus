#include "ui/review/center/ReviewLine.h"

#include "ui/AppTheme.h"

#include <QPainter>
#include <QRectF>
#include <QString>

#include <algorithm>

namespace aquatrack::ui {

void paintReviewLine(QPainter& painter, const QRectF& area, const QVector<FrameReview>& frames)
{
    // Short blocks, not single pixels: those flicker between colours.
    constexpr int kBlock = 4;
    const int width = int(area.width());
    const int blocks = (width + kBlock - 1) / kBlock;
    if (blocks < 1 || frames.isEmpty())
        return;
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, false);
    const int thick = int(area.height());
    const int thin = std::min(3, thick);
    const int middle = (thick + thin) / 2;
    for (int block = 0; block < blocks; ++block) {
        // Every frame in the block counts: a single unchecked box shows.
        const auto first = qsizetype(qint64(block) * kBlock * frames.size() / width);
        const auto last = std::max(first + 1, qsizetype(qint64(block + 1) * kBlock * frames.size() / width));
        qint64 boxes = 0;
        qint64 left = 0;
        bool complete = false;
        for (auto at = first; at < last && at < frames.size(); ++at) {
            boxes += frames[at].boxes;
            left += frames[at].left;
            complete = complete || frames[at].complete;
        }
        const bool mostly = left * 2 >= boxes;
        const int height = left == 0 ? thin : mostly ? thick : middle;
        const QColor colour = left > 0                ? (mostly ? palette::Danger : palette::Warning)
                              : boxes > 0 || complete ? palette::Success
                                                      : palette::LineStrong;
        const int x = int(area.left()) + block * kBlock;
        painter.fillRect(QRect(x, int(area.top()) + (thick - height) / 2, std::min(kBlock, width - block * kBlock), height),
                         colour);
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
