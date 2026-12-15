/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "motionpath.h"
#include "nativeeffects/parallelrows.hpp"

#include <QPainter>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace ClipTools {
namespace {
// Normalized time, screen-space centre displacement and clockwise rotation.
// The small second arc after crossing the centre is visible even on a still.
// These are separate arrival and departure paths, sampled from the reference
// motion. The last fifth of each arrival eases into a subpixel correction.
using MotionPath::Point;
constexpr Point horizontalIn[] = {
    {0, -.870, -.018, -5.2}, {.084, -.476, .003, -3.1}, {.167, -.237, .024, -1.7},
    {.208, -.164, .034, -1.1}, {.250, -.1023, .0421, -.69}, {.292, -.0524, .0424, -.30},
    {.333, -.0153, .0381, -.15}, {.375, .0102, .0303, -.08}, {.417, .0229, .0204, -.03},
    {.458, .0246, .0103, .01}, {.541, .0201, -.0073, .01}, {.625, .0132, -.0161, .01},
    {.708, .010, -.0164, -.02}, {.792, .0031, -.0096, .07}, {.86, .0008, -.0034, .035},
    {.92, .00015, -.00075, .008}, {.96, .000025, -.00012, .001}, {1, 0, 0, 0}
};
constexpr Point horizontalOut[] = {
    {0, .795, -.016, -4.8}, {.143, .509, -.017, -1.4}, {.286, .3298, -.0173, -.54},
    {.429, .199, -.0127, -.04}, {.571, .107, -.0106, -.02}, {.714, .0481, -.007, -.04},
    {.857, .0138, -.0029, .01}, {1, 0, 0, 0}
};
constexpr Point verticalIn[] = {
    {0, .058, -.916, 17}, {.077, .053, -.503, 10.1}, {.115, .043, -.333, 6.8},
    {.154, .036, -.2144, 3.4}, {.192, .032, -.1334, 2.1}, {.231, .0274, -.0713, 1.45},
    {.269, .0212, -.0253, 1.15}, {.308, .0169, .0054, .59}, {.385, .0011, .0207, .09},
    {.462, -.0161, -.0015, .04}, {.577, -.0262, -.0271, .05}, {.673, -.0187, -.0364, .06},
    {.769, -.0077, -.022, .05}, {.835, -.0024, -.008, .024}, {.90, -.00048, -.0016, .005},
    {.95, -.00006, -.0002, .0006}, {1, 0, 0, 0}
};
constexpr Point verticalOut[] = {
    {0, -.014, .704, 15.2}, {.167, -.002, .4395, 10.19}, {.333, .0064, .273, 5.43},
    {.5, .0079, .1582, 3.17}, {.667, .0053, .0787, 1.58}, {.833, .0026, .0283, .6}, {1, 0, 0, 0}
};
constexpr Point rotationIn[] = {
    {0, 0, 0, -53.6}, {.056, 0, 0, -45.27}, {.111, 0, 0, -37.08}, {.222, 0, 0, -24.72},
    {.333, 0, 0, -16.37}, {.444, 0, 0, -10.15}, {.556, 0, 0, -5.78}, {.667, 0, 0, -2.85},
    {.778, 0, 0, -.97}, {.84, 0, 0, -.30}, {.90, 0, 0, -.065}, {.95, 0, 0, -.008}, {1, 0, 0, 0}
};
constexpr Point rotationOut[] = {
    {0, 0, 0, 38.82}, {.143, 0, 0, 27.62}, {.286, 0, 0, 19.42}, {.429, 0, 0, 13.21},
    {.571, 0, 0, 8.42}, {.714, 0, 0, 4.77}, {.857, 0, 0, 2.01}, {1, 0, 0, 0}
};

// Rotated neighbouring quadrilaterals can round opposite ways at a shared
// edge. Extend the border by one texel so a pixel can never fall between
// them. CompositionMode_Source also keeps translucent borders single-layer.
QImage bordered(const QImage &source)
{
    const auto pixels = source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int w = source.width(), h = source.height();
    QImage padded(w + 2, h + 2, pixels.format());
    if (pixels.isNull() || padded.isNull()) return {};
    for (int y = 0; y < h; ++y) {
        auto *dst = reinterpret_cast<QRgb *>(padded.scanLine(y + 1));
        std::memcpy(dst + 1, pixels.constScanLine(y), w * sizeof(QRgb));
        dst[0] = dst[1];
        dst[w + 1] = dst[w];
    }
    std::memcpy(padded.scanLine(0), padded.constScanLine(1), padded.bytesPerLine());
    std::memcpy(padded.scanLine(h + 1), padded.constScanLine(h), padded.bytesPerLine());
    return padded;
}

void drawCamera(QImage &output, const QImage &input, const Pose &pose, double aspect, bool overlay)
{
    const int w = output.width(), h = output.height();
    if (overlay) {
        output.fill(Qt::transparent);
    }
    QPainter painter(&output);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    QTransform camera;
    camera.translate(w * (.5 + pose.offset.x()), h * (.5 + pose.offset.y()));
    camera.scale(1. / aspect, 1.);
    camera.rotate(pose.degrees);
    camera.scale(aspect, 1.);
    camera.translate(-.5 * w, -.5 * h);
    if (overlay) {
        // A standalone image or title should enter once over the layer below.
        // Reflections are only for filling the frame across a cut.
        painter.setTransform(camera);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setOpacity(pose.opacity);
        painter.drawImage(0, 0, input);
        return;
    }
    const auto visible = camera.inverted().mapRect(QRectF(output.rect()));
    // Repeat by reflection about each source edge, including the corners
    // exposed by rotation. The source itself never needs to be expanded.
    for (int y = int(std::floor(visible.top() / h)); y < int(std::ceil(visible.bottom() / h)); ++y) {
        for (int x = int(std::floor(visible.left() / w)); x < int(std::ceil(visible.right() / w)); ++x) {
            QTransform tile = camera;
            tile.translate((x + (x & 1)) * w, (y + (y & 1)) * h);
            tile.scale((x & 1) ? -1. : 1., (y & 1) ? -1. : 1.);
            painter.setTransform(tile);
            painter.drawImage(-1, -1, input);
        }
    }
}

} // namespace

// One running sum per channel. A fast pan at UHD costs the same number of
// reads per pixel as a slow pan, independently of the shutter distance.
QImage MotionPath::directionalBlur(const QImage &source, int radius, bool vertical)
{
    if (radius < 1) return source;
    const int w = source.width(), h = source.height();
    const int length = vertical ? h : w;
    const int lines = vertical ? w : h;
    const int stride = vertical ? w : 1;
    const int divisor = 2 * radius + 1;
    QImage output(source.size(), source.format());
    if (output.isNull()) return {};
    const auto *pixels = reinterpret_cast<const QRgb *>(source.constBits());
    auto *result = reinterpret_cast<QRgb *>(output.bits());
    NativeMotion::parallelRows(lines, [&](int row) {
        const int base = vertical ? row : row * w;
        const auto *src = pixels + base;
        auto *dst = result + base;
        int r = radius, g = radius, b = radius, a = radius;
        auto accumulate = [&](QRgb pixel, int sign) {
            r += sign * qRed(pixel);
            g += sign * qGreen(pixel);
            b += sign * qBlue(pixel);
            a += sign * qAlpha(pixel);
        };
        for (int j = -radius; j <= radius; ++j) {
            accumulate(src[std::clamp(j, 0, length - 1) * stride], 1);
        }
        for (int i = 0; i < length; ++i) {
            dst[i * stride] = qRgba(r / divisor, g / divisor, b / divisor, a / divisor);
            accumulate(src[std::max(0, i - radius) * stride], -1);
            accumulate(src[std::min(length - 1, i + radius + 1) * stride], 1);
        }
    });
    return output;
}

namespace {
QImage colorSplit(const QImage &source, int shift)
{
    if (!shift || source.isNull()) return source;
    QImage output(source.size(), source.format());
    if (output.isNull()) return {};
    const int width = source.width();
    const auto *pixels = reinterpret_cast<const QRgb *>(source.constBits());
    auto *result = reinterpret_cast<QRgb *>(output.bits());
    NativeMotion::parallelRows(source.height(), [&](int y) {
        const auto *src = pixels + y * width;
        auto *dst = result + y * width;
        for (int x = 0; x < width; ++x) {
            const QRgb left = src[std::clamp(x - shift, 0, width - 1)];
            const QRgb right = src[std::clamp(x + shift, 0, width - 1)];
            const int a = qAlpha(src[x]);
            dst[x] = qRgba(std::min(a, qRed(left)), qGreen(src[x]), std::min(a, qBlue(right)), a);
        }
    });
    return output;
}
} // namespace

Pose cameraPose(Preset preset, double progress, bool outgoing)
{
    const double t = std::clamp(progress, 0., 1.);
    if (!isCamera(preset) || t == 1) return {};
    Pose state;
    if (preset == Preset::PanLeft || preset == Preset::PanRight) {
        state = outgoing ? interpolate(horizontalOut, t) : interpolate(horizontalIn, t);
        if (preset == Preset::PanRight) {
            state.offset.rx() *= -1.;
            state.degrees *= -1.;
        }
    } else if (preset == Preset::PanUp || preset == Preset::PanDown) {
        state = outgoing ? interpolate(verticalOut, t) : interpolate(verticalIn, t);
        if (preset == Preset::PanDown) {
            state.offset.ry() *= -1.;
            state.degrees *= -1.;
        }
    } else {
        state = outgoing ? interpolate(rotationOut, t) : interpolate(rotationIn, t);
        if (preset == Preset::RollLeft) state.degrees *= -1.;
    }
    return state;
}

QImage cameraImage(const QImage &source, Preset preset, double progress, CameraMode mode, double aspect, double blur, double fringe)
{
    if (source.isNull() || !isCamera(preset) || progress >= 1.) return source;
    const double t = std::clamp(progress, 0., 1.);
    const bool spin = preset == Preset::RollLeft || preset == Preset::RollRight;
    const bool vertical = preset == Preset::PanUp || preset == Preset::PanDown;
    const bool outgoing = mode == CameraMode::Outgoing;
    const bool overlay = mode == CameraMode::Overlay;
    const auto state = overlay ? pose(preset, t, Ease::Natural) : cameraPose(preset, t, outgoing);
    QImage result(source.size(), QImage::Format_ARGB32_Premultiplied);
    if (result.isNull()) return {};
    if (state.opacity == 0) {
        result.fill(Qt::transparent);
        return result;
    }
    const double step = 1. / (outgoing ? (vertical ? 6. : 7.) : (spin ? 18. : vertical ? 26. : 24.));
    const auto previous = cameraPose(preset, t - step * .5, outgoing);
    const auto next = cameraPose(preset, t + step * .5, outgoing);
    const double span = std::min(1., t + step * .5) - std::max(0., t - step * .5);
    const auto speed = (next.offset - previous.offset) * (step / span);
    const double rotation = (next.degrees - previous.degrees) * (step / span);
    const double strength = std::clamp(blur, 0., 2.);
    const double arc = spin ? std::abs(rotation) * strength : 0.;
    const int samples = arc > 2. ? 5 : arc > .4 ? 3 : 1;
    const QImage input = overlay ? source.convertToFormat(result.format()) : bordered(source);
    if (input.isNull()) return {};
    aspect = std::clamp(aspect, .1, 10.);
    if (samples == 1) {
        drawCamera(result, input, state, aspect, overlay);
    } else {
        QImage layer(result.size(), result.format());
        if (layer.isNull()) return {};
        result.fill(Qt::transparent);
        QPainter painter(&result);
        // Incremental mean. Plus with a global opacity clips bright pixels
        // before weighting them and turns an opaque frame translucent.
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        for (int i = 0; i < samples; ++i) {
            auto sample = state;
            sample.degrees += ((i + .5) / samples - .5) * arc * .64;
            drawCamera(layer, input, sample, aspect, overlay);
            painter.setOpacity(1. / (i + 1));
            painter.drawImage(0, 0, layer);
        }
    }
    if (!spin && strength > 0) {
        const double extent = vertical ? std::abs(speed.y()) * source.height() : std::abs(speed.x()) * source.width();
        const int radius = qRound(std::min(.09 * (vertical ? source.height() : source.width()), .35 * extent * strength));
        result = MotionPath::directionalBlur(result, radius, vertical);
    }
    const double split = spin ? .012 * std::min(1., std::abs(rotation) / 8.)
                              : (vertical ? .015 : .008) * std::min(1., (std::abs(speed.x()) + std::abs(speed.y())) * 8.);
    return colorSplit(result, qRound(source.width() * split * std::clamp(fringe, 0., 2.)));
}
} // namespace ClipTools
