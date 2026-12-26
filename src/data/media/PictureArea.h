#pragma once

#include <QImage>
#include <QRect>
#include <QSize>

namespace aquatrack::media {

// The part of a frame that holds picture, in source pixels, when the video
// was recorded with black bars at its sides (4:3 footage saved as 16:9) or
// above and below. The whole frame when it has none, and an empty rectangle
// when the frame is too dark to tell.
//
// `source` is the frame's size in the video; `image` may be decoded smaller.
[[nodiscard]] QRect pictureArea(const QImage& image, const QSize& source);

}  // namespace aquatrack::media
