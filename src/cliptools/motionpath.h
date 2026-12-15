/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#pragma once

#include "clipadjustments.h"

namespace ClipTools::MotionPath {
// Times are normalized to the duration of one side of the animation.
// Angles are clockwise in screen space, positions are fractions of travel.
struct Point {
    double time, x, y, angle;
    double scale{1.};
};

// Shape-preserving Hermite segments. Stop at each reversal and at rest.
// A correction after an overshoot must not create an extra oscillation.
template<size_t N> Pose interpolate(const Point (&path)[N], double t)
{
    size_t i = 0;
    while (i + 2 < N && t > path[i + 1].time) {
        ++i;
    }
    const double span = path[i + 1].time - path[i].time;
    const double u = (t - path[i].time) / span;
    auto component = [&](double Point::*value) {
        auto slope = [&](size_t j) {
            return (path[j + 1].*value - path[j].*value) / (path[j + 1].time - path[j].time);
        };
        auto tangent = [&](size_t j) {
            if (j == 0) return slope(0);
            if (j == N - 1) return 0.;
            const double a = slope(j - 1), b = slope(j);
            return a * b <= 0 ? 0. : 2 * a * b / (a + b);
        };
        const double a = path[i].*value, b = path[i + 1].*value;
        return a + (b - a) * u * u * (3 - 2 * u) + span * u * (1 - u) * ((1 - u) * tangent(i) - u * tangent(i + 1));
    };
    return {{component(&Point::x), component(&Point::y)}, component(&Point::scale), component(&Point::angle), 1.};
}

QImage directionalBlur(const QImage &source, int radius, bool vertical);
} // namespace ClipTools::MotionPath
