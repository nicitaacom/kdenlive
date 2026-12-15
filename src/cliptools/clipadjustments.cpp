/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "motionpath.h"
#include "nativeeffects/parallelrows.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QPainter>
#include <algorithm>
#include <array>
#include <cmath>

namespace ClipTools {
namespace {
double unit(double value)
{
    return std::clamp(value, 0., 1.);
}

double smooth(double t)
{
    return t * t * (3 - 2 * t);
}

double cameraTime(double t, Ease ease)
{
    return ease == Ease::Smooth ? smooth(t) : ease == Ease::Linear ? 1 - std::sqrt(1 - t) : t;
}

// Count intervals, not frames. The first and last frame reach the exact end poses.
// Short cuts borrow time proportionally and always keep a fully visible frame.
std::pair<int, int> spans(int inMs, int outMs, int length, double fps)
{
    const int available = length - 1;
    auto frames = [fps](int ms) { return ms <= 0 ? 0 : std::max(1, qRound(std::min(ms, 60000) * fps / 1000.)); };
    int in = frames(inMs);
    int out = frames(outMs);
    if (available < int(in > 0) + int(out > 0)) {
        return {0, 0};
    }
    if (in + out > available) {
        in = std::clamp(qRound(double(in) * available / (in + out)), int(in > 0), available - int(out > 0));
        out = available - in;
    }
    return {in, out};
}

// Distance to the resting point, sampled at the leading edge of the
// reference icon. It brakes early on entry and gathers speed later on exit.
// Time runs from offscreen to rest on both curves, including when seeking.
using MotionPath::Point;
constexpr Point slideIn[] = {
    {0, 1.15, 0, 2.98}, {1./17, .887, 0, 2.78}, {2./17, .683, 0, 2.62}, {3./17, .524, 0, 2.46},
    {4./17, .3995, 0, 2.29}, {5./17, .303, 0, 2.11}, {6./17, .229, 0, 1.94}, {7./17, .172, 0, 1.74},
    {8./17, .1277, 0, 1.55}, {9./17, .0945, 0, 1.40}, {10./17, .0684, 0, 1.23}, {11./17, .0493, 0, 1.06},
    {12./17, .0353, 0, .92}, {13./17, .0245, 0, .76}, {14./17, .0164, 0, .54}, {15./17, .0100, 0, .36},
    {16./17, .005, 0, .15}, {1, 0, 0, 0}
};
constexpr Point slideOut[] = {
    {0, 1.31, 0, -3.0}, {1./18, .888, 0, -2.83}, {2./18, .606, 0, -2.67}, {3./18, .422, 0, -2.49},
    {4./18, .300, 0, -2.32}, {5./18, .217, 0, -2.14}, {6./18, .159, 0, -1.97}, {7./18, .117, 0, -1.81},
    {8./18, .0868, 0, -1.64}, {9./18, .0642, 0, -1.46}, {10./18, .0472, 0, -1.28}, {11./18, .0344, 0, -1.15},
    {12./18, .0247, 0, -.97}, {13./18, .0174, 0, -.78}, {14./18, .0118, 0, -.68}, {15./18, .0074, 0, -.48},
    {16./18, .0041, 0, -.32}, {17./18, .0015, 0, -.16}, {1, 0, 0, 0}
};

// As on the left/right slides, carry momentum with travel and tilt only.
// A change of size makes the horizontal pass read as a zoom.
constexpr Point whoosh[] = {
    {0, 1.12, -.036, 10}, {.14, .585, -.008, 8.6}, {.30, .179, .019, 5.4},
    {.47, -.026, .012, .35}, {.54, -.044, .003, -1.6},
    {.63, -.027, -.007, -2.1}, {.79, .005, -.002, .32}, {1, 0, 0, 0}
};
constexpr Point zoomIn[] = {
    {0, 0, 0, 0, 0}, {.14, 0, 0, 0, .445}, {.32, 0, 0, 0, .84}, {.48, 0, 0, 0, 1.018},
    {.60, 0, 0, 0, 1.055}, {.83, 0, 0, 0, .993}, {1, 0, 0, 0}
};
constexpr Point zoomOut[] = {
    {0, 0, 0, 0, 1.82}, {.19, 0, 0, 0, 1.355}, {.42, 0, 0, 0, 1.016},
    {.58, 0, 0, 0, .947}, {.83, 0, 0, 0, 1.007}, {1, 0, 0, 0}
};
constexpr Point pop[] = {
    {0, 0, .027, -5., 0}, {.20, 0, .012, -2., .77}, {.405, 0, -.008, 1.85, 1.137},
    {.64, 0, .002, -.72, .958}, {.83, 0, -.001, .2, 1.012}, {1, 0, 0, 0}
};
constexpr Point rise[] = {
    {0, 0, .16, -2.5, .95}, {.30, 0, .032, -1.5, .994}, {.56, 0, -.013, .46, 1.012},
    {.78, 0, .001, -.08, .998}, {1, 0, 0, 0}
};
constexpr Point spin[] = {
    {0, 0, 0, -108, .18}, {.19, 0, 0, -53, .59}, {.42, 0, 0, -9, .955},
    {.58, 0, 0, 6.8, 1.062}, {.81, 0, 0, -1.3, .991}, {1, 0, 0, 0}
};
constexpr Point swing[] = {
    {0, -.09, -.038, -26, .84}, {.23, -.008, 0, -4.5, 1.015}, {.40, .033, -.012, 9.2, 1.035},
    {.67, -.010, -.003, -3.1, .989}, {.86, .002, 0, .7, 1.002}, {1, 0, 0, 0}
};
constexpr Point landing[] = {
    {0, 0, 1., -6., .94}, {.28, 0, .48, -3.8, 1.006}, {.39, 0, .0, -.92, .955}, {.42, 0, 0, 0, .945},
    {.56, 0, -.162, 2.5, 1.025}, {.71, 0, 0, -.15, .982}, {.81, 0, -.039, -.73, 1.006},
    {.91, 0, 0, 0, .996}, {.96, 0, -.005, .1, 1.}, {1, 0, 0, 0}
};

bool horizontalSlide(Preset preset)
{
    return preset == Preset::Left || preset == Preset::Right;
}

bool verticalSlide(Preset preset)
{
    return preset == Preset::Top || preset == Preset::Bottom;
}

bool isWhoosh(Preset preset)
{
    return preset == Preset::WhooshLeft || preset == Preset::WhooshRight;
}

// A transparent layer can already be placed in the corner by an earlier
// effect. Rotate and zoom about the subject, not the middle of its padding.
QRect subjectBounds(const QImage &image)
{
    const int w = image.width(), h = image.height();
    if (qAlpha(image.pixel(0, 0)) && qAlpha(image.pixel(w - 1, h - 1))) {
        return image.rect();
    }
    int left = w, top = h, right = -1, bottom = -1;
    for (int y = 0; y < h; ++y) {
        const auto *pixels = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        int x = 0;
        while (x < w && !qAlpha(pixels[x])) ++x;
        if (x == w) continue;
        left = std::min(left, x);
        top = std::min(top, y);
        bottom = y;
        x = w - 1;
        while (x > right && !qAlpha(pixels[x])) --x;
        right = std::max(right, x);
    }
    return QRect(QPoint(left, top), QPoint(right, bottom));
}

QSizeF travel(Preset preset, const QRectF &bounds, const QSize &frame)
{
    QSizeF result(frame);
    switch (preset) {
    case Preset::Left:
    case Preset::WhooshLeft:
        result.setWidth(bounds.right());
        break;
    case Preset::Right:
    case Preset::WhooshRight:
        result.setWidth(frame.width() - bounds.left());
        break;
    case Preset::Top:
        result.setHeight(bounds.bottom());
        break;
    case Preset::Bottom:
    case Preset::Bounce:
        result.setHeight(frame.height() - bounds.top());
        break;
    default:
        break;
    }
    return result;
}

void paintPose(QPainter &painter, const QImage &source, const QRectF &bounds, const QSizeF &distance, const Pose &state, double aspect)
{
    const auto anchor = bounds.center();
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setOpacity(unit(state.opacity));
    painter.translate(anchor.x() + state.offset.x() * distance.width(), anchor.y() + state.offset.y() * distance.height());
    painter.scale(state.scale / aspect, state.scale);
    painter.rotate(state.degrees);
    painter.scale(aspect, 1.);
    painter.translate(-anchor);
    // Include a transparent guard pixel for bilinear sampling.
    const auto area = bounds.adjusted(-1, -1, 1, 1).intersected(source.rect());
    painter.drawImage(area, source, area);
}
} // namespace

bool Pose::isIdentity() const
{
    return offset.isNull() && scale == 1 && degrees == 0 && opacity == 1;
}

Pose pose(Preset preset, double progress, Ease ease, bool outgoing)
{
    Pose state;
    if (preset == Preset::None || progress >= 1.) {
        return state;
    }
    const double time = unit(progress);
    const bool linear = ease == Ease::Linear;
    const double t = ease == Ease::Smooth ? smooth(time) : time;
    const double u = 1 - t;
    switch (preset) {
    case Preset::Fade:
        state.opacity = ease == Ease::Natural ? 1 - u * u * u : t;
        break;
    case Preset::Pop:
        state = interpolate(pop, t);
        state.opacity = smooth(unit(t * 5));
        break;
    case Preset::Left:
    case Preset::Right:
    case Preset::Top:
    case Preset::Bottom: {
        const bool horizontal = horizontalSlide(preset);
        const double side = preset == Preset::Left || preset == Preset::Top ? -1. : 1.;
        const auto sample = outgoing ? interpolate(slideOut, t) : interpolate(slideIn, t);
        const double distance = side * (linear ? u : sample.offset.x());
        state.offset = horizontal ? QPointF(distance, 0) : QPointF(0, distance);
        state.degrees = linear ? 0. : -side * sample.degrees;
        break;
    }
    case Preset::ZoomIn:
    case Preset::ZoomOut: {
        const bool zoomingIn = preset == Preset::ZoomIn;
        state = zoomingIn ? interpolate(zoomIn, t) : interpolate(zoomOut, t);
        if (linear) state.scale = 1. + (zoomingIn ? -.8 : .8) * u;
        state.opacity = smooth(unit(t * (zoomingIn ? 4.5 : 2.75)));
        break;
    }
    case Preset::WhooshLeft:
    case Preset::WhooshRight: {
        const double side = preset == Preset::WhooshRight ? 1 : -1;
        state = interpolate(whoosh, t);
        state.offset.rx() *= side;
        state.degrees *= outgoing ? side : -side;
        break;
    }
    case Preset::Rise:
        state = interpolate(rise, t);
        state.opacity = smooth(unit(t * 1.95));
        break;
    case Preset::Bounce:
        state = interpolate(landing, t);
        // Keep the change in velocity on impact. Hermite interpolation alone
        // would bring the object to a stop just before every bounce.
        if (t <= .4) {
            state.offset.setY(1. - (t / .4) * (t / .4));
        } else {
            const auto arc = [t](double start, double end, double height) {
                const double at = (t - start) / (end - start);
                return -4 * height * at * (1 - at);
            };
            state.offset.setY(t <= .71 ? arc(.4, .71, .162) : t <= .91 ? arc(.71, .91, .039) : arc(.91, 1., .005));
        }
        break;
    case Preset::Spin:
        state = interpolate(spin, t);
        state.opacity = smooth(unit(t * 3.8));
        break;
    case Preset::Swing:
        state = interpolate(swing, t);
        state.opacity = smooth(unit(t * 2.9));
        break;
    case Preset::PanLeft:
    case Preset::PanRight:
    case Preset::PanUp:
    case Preset::PanDown:
    case Preset::RollRight:
    case Preset::RollLeft: {
        const double at = cameraTime(time, ease);
        state = cameraPose(preset, at, false);
        state.opacity = smooth(unit(at * 6));
        break;
    }
    case Preset::None:
    case Preset::Count:
        break;
    }
    if (t <= 0) {
        state.opacity = 0;
    }
    return state;
}

AnimationTiming Animation::effectiveTiming() const
{
    if (in == Preset::None || out == Preset::None) return AnimationTiming::Separate;
    if (timing != AnimationTiming::Automatic) return timing;
    return in == out && inMs == outMs ? AnimationTiming::FitClip : AnimationTiming::Separate;
}

MotionRange motionRange(const Animation &animation, int length, double fps)
{
    const int last = std::max(0, length - 1);
    const auto timing = animation.effectiveTiming();
    if (timing == AnimationTiming::FitClip && length >= 3) {
        return {last / 2, last / 2, last};
    }
    const auto [in, out] = spans(animation.in == Preset::None ? 0 : animation.inMs, animation.out == Preset::None ? 0 : animation.outMs, length, fps);
    if (timing == AnimationTiming::PerSide && in && out) {
        return {in, in, in + out};
    }
    return {in, last - out, last};
}

Motion motionAt(const Animation &animation, int frame, int length, double fps)
{
    const auto range = motionRange(animation, length, fps);
    const double seconds = animation.effectiveTiming() != AnimationTiming::Separate && fps > 0 ? range.outEnd / fps : 0.;
    if (range.inEnd > 0 && frame < range.inEnd) {
        return {animation.in, unit(double(frame) / range.inEnd), 1. / range.inEnd, false, seconds};
    }
    const int out = range.outEnd - range.outStart;
    if (out > 0 && frame > range.outStart) {
        // A shorter, explicitly timed Combo finishes offscreen. Clamping
        // keeps the object hidden during any unused tail of the clip.
        return {animation.out, unit(double(range.outEnd - frame) / out), 1. / out, true, seconds};
    }
    return {};
}

Pose Motion::sample(Ease ease, double frameOffset) const
{
    const double t = unit(progress + frameOffset * step);
    auto state = pose(preset, t, ease, outgoing);
    // The reference slide lasts 1.4 s. Stretching its slowest few pixels
    // across a long clip looks like a hold. Carry more travel into the turn
    // while preserving the original bank and the faster departure.
    if (ease != Ease::Linear && comboSeconds > 1.4 && (horizontalSlide(preset) || verticalSlide(preset) || preset == Preset::Fade)) {
        const double blend = .8 * smooth(unit((comboSeconds - 1.4) / 1.6));
        const double remaining = ease == Ease::Smooth ? smooth(1. - t) : (1. - t) * std::sqrt(1. - t);
        if (preset == Preset::Fade) {
            state.opacity = std::lerp(state.opacity, 1. - remaining, blend);
        } else {
            auto &offset = horizontalSlide(preset) ? state.offset.rx() : state.offset.ry();
            offset = std::lerp(offset, std::copysign(remaining, offset), blend);
        }
    }
    return state;
}

QImage animate(const QImage &source, Motion motion, Ease ease, double pixelAspect)
{
    const auto preset = motion.preset;
    if (isCamera(preset)) {
        const double time = cameraTime(unit(motion.progress), ease);
        return cameraImage(source, preset, time, CameraMode::Overlay, pixelAspect, motion.step > 0 ? 1 : 0);
    }
    const Pose state = motion.sample(ease);
    if (source.isNull() || state.isIdentity()) {
        return source;
    }
    QImage output(source.size(), QImage::Format_ARGB32_Premultiplied);
    output.fill(Qt::transparent);
    if (state.opacity <= 0 || state.scale <= 0 || output.isNull()) {
        return output;
    }
    const auto input = source.convertToFormat(output.format());
    if (input.isNull()) return {};
    const bool linear = ease == Ease::Linear;
    const bool slide = horizontalSlide(preset) || verticalSlide(preset);
    const QRectF subject = preset == Preset::Fade || (linear && slide) ? input.rect() : subjectBounds(input);
    if (subject.isEmpty()) return output;
    const auto distance = travel(preset, subject, input.size());
    QPainter painter(&output);
    paintPose(painter, input, subject, distance, state, std::clamp(pixelAspect, .1, 10.));
    painter.end();

    // A continuous shutter avoids multiple copies of the outline on fast
    // passes. The reference slide has a blurred arrival and a sharp exit.
    if (motion.step > 0 && (isWhoosh(preset) || (slide && !linear && !motion.outgoing))) {
        const auto before = motion.sample(ease, -.5);
        const auto after = motion.sample(ease, .5);
        const auto delta = after.offset - before.offset;
        const bool vertical = verticalSlide(preset);
        const double speed = vertical ? std::abs(delta.y()) * distance.height() : std::abs(delta.x()) * distance.width();
        const double extent = vertical ? subject.height() : subject.width();
        // A small graphic may travel several times its own width in a
        // frame. Keep the moving edges close to the actual silhouette.
        const double maxRadius = (vertical ? .18 : .035) * extent;
        const int radius = qRound(std::min(maxRadius, speed * (isWhoosh(preset) ? .48 : .39)));
        if (radius > 0) return MotionPath::directionalBlur(output, radius, vertical);
    }
    return output;
}

QByteArray encodePath(const FocusPath &path)
{
    QJsonArray rows;
    for (auto it = path.cbegin(); it != path.cend(); ++it) {
        rows.append(QJsonArray{it.key(), it->x(), it->y()});
    }
    return QJsonDocument(rows).toJson(QJsonDocument::Compact);
}

FocusPath decodePath(const QByteArray &json)
{
    FocusPath result;
    const QJsonArray rows = QJsonDocument::fromJson(json).array();
    for (const auto &row : rows) {
        const auto values = row.toArray();
        if (values.size() == 3 && values.at(0).toInt(-1) >= 0 && values.at(1).isDouble() && values.at(2).isDouble()) {
            result.insert(values.at(0).toInt(), QPointF(unit(values.at(1).toDouble()), unit(values.at(2).toDouble())));
        }
    }
    return result;
}

QPointF focusAt(const FocusPath &path, int sourceFrame)
{
    if (path.isEmpty()) {
        return {.5, .5};
    }
    auto right = path.lowerBound(sourceFrame);
    if (right == path.cbegin()) {
        return right.value();
    }
    if (right == path.cend()) {
        return path.last();
    }
    const auto left = std::prev(right);
    const double span = right.key() - left.key();
    const double t = (sourceFrame - left.key()) / span;
    // Monotone cubic interpolation, with zero velocity at direction changes.
    // Dense tracked points keep moving instead of easing to a stop on every frame.
    auto interpolate = [&](auto coordinate) {
        auto tangent = [&](auto it) {
            if (it == path.cbegin() || std::next(it) == path.cend()) {
                return 0.;
            }
            const auto before = std::prev(it);
            const auto after = std::next(it);
            const double a = (coordinate(*it) - coordinate(*before)) / (it.key() - before.key());
            const double b = (coordinate(*after) - coordinate(*it)) / (after.key() - it.key());
            return a * b <= 0 ? 0. : 2 * a * b / (a + b);
        };
        return (1 - smooth(t)) * coordinate(*left) + smooth(t) * coordinate(*right) +
               span * t * (1 - t) * ((1 - t) * tangent(left) - t * tangent(right));
    };
    return {interpolate([](QPointF p) { return p.x(); }), interpolate([](QPointF p) { return p.y(); })};
}

QRectF Zoom::crop(int sourceFrame, int clipIn, int length, double fps) const
{
    const int start = std::max(first, clipIn);
    const int end = last < 0 ? clipIn + length - 1 : std::min(last, clipIn + length - 1);
    if (sourceFrame < start || sourceFrame > end || percent <= 100) {
        return {0, 0, 1, 1};
    }
    const auto [in, out] = spans(inMs, outMs, end - start + 1, fps);
    const double strength = in && sourceFrame < start + in ? smooth(double(sourceFrame - start) / in)
                            : out && sourceFrame > end - out ? smooth(double(end - sourceFrame) / out)
                                                             : 1.;
    const double finalSize = 100. / std::clamp(percent, 100, 1000);
    const double size = 1. / (1 + strength * (1. / finalSize - 1));
    const auto point = focusAt(path, sourceFrame);
    auto origin = [size, finalSize](double focus) { return (1 - size) * unit((focus - .5 * finalSize) / (1 - finalSize)); };
    return {origin(point.x()), origin(point.y()), size, size};
}

QImage zoomImage(const QImage &source, const QRectF &crop)
{
    if (source.isNull() || crop.width() >= 1.) {
        return source;
    }
    QImage result(source.size(), QImage::Format_ARGB32_Premultiplied);
    if (result.isNull()) {
        return {};
    }
    QPainter painter(&result);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(QRectF(result.rect()), source,
                      {crop.x() * source.width(), crop.y() * source.height(), crop.width() * source.width(), crop.height() * source.height()});
    painter.end();
    return result;
}

QColor sampleColor(const QImage &source, QPointF position)
{
    if (source.isNull()) {
        return {};
    }
    const int x = qRound(unit(position.x()) * (source.width() - 1));
    const int y = qRound(unit(position.y()) * (source.height() - 1));
    int r = 0, g = 0, b = 0, n = 0;
    for (int j = std::max(y - 2, 0); j <= std::min(y + 2, source.height() - 1); ++j) {
        for (int i = std::max(x - 2, 0); i <= std::min(x + 2, source.width() - 1); ++i) {
            const auto color = source.pixelColor(i, j);
            if (color.alpha() > 0) {
                r += color.red();
                g += color.green();
                b += color.blue();
                ++n;
            }
        }
    }
    return n ? QColor(r / n, g / n, b / n) : QColor();
}

QColor estimateScreen(const QImage &source)
{
    // Pick the most common saturated hue along the edges. Letterbox bars
    // and a person standing in one corner should not skew the estimate.
    QVector<QColor> samples;
    for (double t : {.06, .25, .5, .75, .94}) {
        for (QPointF p : {QPointF(t, .06), QPointF(t, .94), QPointF(.06, t), QPointF(.94, t)}) {
            const auto c = sampleColor(source, p);
            if (c.isValid() && c.hsvSaturation() > 80 && c.value() > 45) {
                samples.append(c);
            }
        }
    }
    int best = 2;
    QColor key;
    for (const auto &candidate : std::as_const(samples)) {
        int count = 0, r = 0, g = 0, b = 0;
        for (const auto &sample : std::as_const(samples)) {
            const int d = std::abs(candidate.hue() - sample.hue());
            if (std::min(d, 360 - d) < 15) {
                ++count;
                r += sample.red();
                g += sample.green();
                b += sample.blue();
            }
        }
        if (count > best) {
            key = QColor(r / count, g / count, b / count);
            best = count;
        }
    }
    return key;
}

QImage keyImage(const QImage &source, const Key &key, bool matte)
{
    if (source.isNull()) {
        return {};
    }
    const auto input = source.convertToFormat(QImage::Format_RGBA8888);
    QImage output(input.size(), QImage::Format_RGBA8888);
    if (input.isNull() || output.isNull()) {
        return {};
    }
    const int w = input.width(), h = input.height();
    const int stride = int(input.bytesPerLine());
    const auto *pixels = input.constBits();
    auto *result = output.bits();
    // Normalize chroma for changes in screen illumination, limiting gain so
    // noise in nearly black areas does not get keyed as saturated color.
    const std::array<int, 3> rgb{key.color.red(), key.color.green(), key.color.blue()};
    const int primary = int(std::max_element(rgb.begin(), rgb.end()) - rgb.begin());
    const int second = (primary + 1) % 3, third = (primary + 2) % 3;
    const bool chromatic = key.color.hsvSaturation() >= 45;
    const float gain = chromatic ? 255.f / std::max(72, rgb[primary]) : 1.f;
    const float threshold = 2.f * std::clamp(key.tolerance, 0, 100);
    const float feather = std::max(1.f, 1.25f * std::clamp(key.softness, 0, 100));
    const float cleanup = chromatic ? std::clamp(key.spill, 0, 100) / 100.f : 0;
    std::array<float, 256> gains;
    for (int i = 0; i < 256; ++i) {
        gains[i] = 255.f / std::max(72, i);
    }
    const float lower = threshold * threshold;
    const float upper = (threshold + feather) * (threshold + feather);
    const float keyR = rgb[0] * gain, keyG = rgb[1] * gain, keyB = rgb[2] * gain;
    NativeMotion::parallelRows(h, [&](int y) {
        const auto *src = pixels + y * stride;
        auto *dst = result + y * w * 4;
        for (int x = 0; x < w; ++x, src += 4, dst += 4) {
            const float s = chromatic ? gains[std::max({src[0], src[1], src[2]})] : 1.f;
            const float dr = src[0] * s - keyR;
            const float dg = src[1] * s - keyG;
            const float db = src[2] * s - keyB;
            const float sum = dr + dg + db;
            // Only pixels in the feather band need the square root and easing.
            const float squared = dr * dr + dg * dg + db * db - (chromatic ? sum * sum / 3.f : 0.f);
            if (squared <= lower) {
                dst[3] = 0;
            } else if (squared >= upper) {
                dst[3] = src[3];
            } else {
                const float a = float(smooth(unit((std::sqrt(squared) - threshold) / feather)));
                dst[3] = uint8_t(src[3] * a + .5f);
            }
            if (matte) continue;
            dst[0] = src[0];
            dst[1] = src[1];
            dst[2] = src[2];
            // Reduce only the excess key channel. Keep neutral and opposite hues intact.
            const float excess = std::max(0, src[primary] - std::max(src[second], src[third]));
            dst[primary] = uint8_t(src[primary] - cleanup * excess + .5f);
        }
    });
    const int shrink = std::clamp(key.shrink, 0, 100);
    if (shrink > 0) {
        // A square minimum filter is separable. The two line passes avoid
        // revisiting an entire 9x9 neighbourhood for each UHD pixel.
        QImage alpha(input.size(), QImage::Format_Alpha8);
        if (alpha.isNull()) {
            return {};
        }
        auto *mask = alpha.bits();
        const int pitch = int(alpha.bytesPerLine());
        const int radius = std::clamp(qRound(h / 720.), 1, 4);
        NativeMotion::parallelRows(h, [&](int y) {
            const auto *row = result + y * w * 4 + 3;
            auto *dst = mask + y * pitch;
            for (int x = 0; x < w; ++x) {
                int minimum = row[4 * x];
                for (int i = std::max(0, x - radius); minimum && i <= std::min(w - 1, x + radius); ++i) {
                    minimum = std::min<int>(minimum, row[4 * i]);
                }
                dst[x] = uint8_t(minimum);
            }
        });
        NativeMotion::parallelRows(h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                auto &opacity = result[(y * w + x) * 4 + 3];
                if (!opacity) {
                    continue;
                }
                int minimum = opacity;
                for (int j = std::max(0, y - radius); minimum && j <= std::min(h - 1, y + radius); ++j) {
                    minimum = std::min<int>(minimum, mask[j * pitch + x]);
                }
                opacity = uint8_t((opacity * (100 - shrink) + minimum * shrink + 50) / 100);
            }
        });
    }
    if (matte) {
        NativeMotion::parallelRows(h, [&](int y) {
            auto *p = result + 4 * y * w;
            for (int x = 0; x < w; ++x, p += 4) {
                p[0] = p[1] = p[2] = p[3];
                p[3] = 255;
            }
        });
    }
    return output;
}
} // namespace ClipTools
