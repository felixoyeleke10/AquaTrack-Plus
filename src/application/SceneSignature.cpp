#include "application/SceneSignature.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace aquatrack::application {
namespace {

constexpr int Width = 64;
constexpr int Height = 36;
constexpr int Reach = 6;  // half the window the surroundings are taken from

// Without the black bars around footage of another shape: they would match
// each other whatever is between them.
QImage withoutBars(const QImage& grey)
{
    const auto lit = [&grey](bool row, int at) {
        const int count = row ? grey.width() : grey.height();
        qint64 sum = 0;
        for (int i = 0; i < count; ++i)
            sum += row ? grey.constScanLine(at)[i] : grey.constScanLine(i)[at];
        return sum > qint64(10) * count;
    };
    int top = 0, bottom = grey.height() - 1, left = 0, right = grey.width() - 1;
    while (top < bottom && !lit(true, top))
        ++top;
    while (bottom > top && !lit(true, bottom))
        --bottom;
    while (left < right && !lit(false, left))
        ++left;
    while (right > left && !lit(false, right))
        --right;
    return grey.copy(left, top, right - left + 1, bottom - top + 1);
}

// To mean 0 and spread 1; false if it is flat.
bool normalize(std::vector<double>& values)
{
    double mean = 0.0;
    for (const double value : values)
        mean += value / double(values.size());
    double spread = 0.0;
    for (double& value : values) {
        value -= mean;
        spread += value * value / double(values.size());
    }
    spread = std::sqrt(spread);
    if (spread < 1e-3)
        return false;
    for (double& value : values)
        value /= spread;
    return true;
}

}  // namespace

QByteArray sceneSignature(const QVector<QImage>& frames)
{
    std::vector<double> total(Width * Height, 0.0);
    for (const QImage& frame : frames) {
        if (frame.isNull())
            continue;
        const QImage small = withoutBars(frame.convertToFormat(QImage::Format_Grayscale8))
                                 .scaled(Width, Height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                                 .convertToFormat(QImage::Format_Grayscale8);
        std::vector<double> outlines(Width * Height);
        for (int y = 0; y < Height; ++y)
            for (int x = 0; x < Width; ++x) {
                double around = 0.0;
                int count = 0;
                for (int v = std::max(0, y - Reach); v <= std::min(Height - 1, y + Reach); ++v)
                    for (int u = std::max(0, x - Reach); u <= std::min(Width - 1, x + Reach); ++u, ++count)
                        around += small.constScanLine(v)[u];
                outlines[std::size_t(y * Width + x)] = small.constScanLine(y)[x] - around / count;
            }
        if (normalize(outlines))
            std::transform(total.begin(), total.end(), outlines.begin(), total.begin(), std::plus<>());
    }
    if (!normalize(total))
        return {};
    QByteArray signature(Width * Height, '\0');
    for (qsizetype at = 0; at < signature.size(); ++at)
        signature[at] = char(std::clamp(std::lround(total[std::size_t(at)] * 32.0), -127L, 127L));
    return signature;
}

bool sameScene(const QByteArray& a, const QByteArray& b)
{
    if (a.isEmpty() || a.size() != b.size())
        return false;
    double both = 0.0, first = 0.0, second = 0.0;
    for (qsizetype at = 0; at < a.size(); ++at) {
        const double x = static_cast<signed char>(a[at]);
        const double y = static_cast<signed char>(b[at]);
        both += x * y;
        first += x * x;
        second += y * y;
    }
    return first > 0 && second > 0 && both / std::sqrt(first * second) > 0.5;
}

}  // namespace aquatrack::application
