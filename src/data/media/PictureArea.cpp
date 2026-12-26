#include "PictureArea.h"

#include <algorithm>
#include <cmath>

namespace aquatrack::media {
namespace {

// Recorded bars are flat black; the darkest water is not, because of the
// camera's noise.
constexpr int kBlack = 12;
// Every eighth pixel along a line is enough to tell.
constexpr int kStep = 8;

bool isBlack(QRgb pixel)
{
    return qRed(pixel) <= kBlack && qGreen(pixel) <= kBlack && qBlue(pixel) <= kBlack;
}

// Lines from one edge that are black from end to end. One speck in a hundred
// is compression, more is picture.
template <typename Pixel>
int blackLines(int lines, int length, const Pixel& pixel)
{
    const int allowed = length / kStep / 100;
    for (int line = 0; line < lines; ++line) {
        int bright = 0;
        for (int at = kStep / 2; at < length; at += kStep)
            if (!isBlack(pixel(line, at)) && ++bright > allowed)
                return line;
    }
    return lines;
}

}  // namespace

QRect pictureArea(const QImage& image, const QSize& source)
{
    if (image.isNull() || source.isEmpty())
        return {};
    const int width = image.width();
    const int height = image.height();
    const int left = blackLines(width, height, [&](int x, int y) { return image.pixel(x, y); });
    if (left == width)
        return {};
    const int right = blackLines(width, height, [&](int x, int y) { return image.pixel(width - 1 - x, y); });
    const int top = blackLines(height, width, [&](int y, int x) { return image.pixel(x, y); });
    const int bottom = blackLines(height, width, [&](int y, int x) { return image.pixel(x, height - 1 - y); });
    // Little picture in much black is a torch in the dark, not bars.
    if (width - left - right < width / 2 || height - top - bottom < height / 2)
        return {};
    // Outwards to whole source pixels: never a pixel of picture lost.
    const double x = double(source.width()) / width;
    const double y = double(source.height()) / height;
    const int firstX = int(std::floor(left * x));
    const int firstY = int(std::floor(top * y));
    const int lastX = std::min(source.width(), int(std::ceil((width - right) * x)));
    const int lastY = std::min(source.height(), int(std::ceil((height - bottom) * y)));
    return {firstX, firstY, lastX - firstX, lastY - firstY};
}

}  // namespace aquatrack::media
