/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "objecttracker.h"

#include <algorithm>
#include <cmath>

namespace ClipTools {
namespace {
int distance(QRgb a, QRgb b)
{
    return std::abs(qRed(a) - qRed(b)) + std::abs(qGreen(a) - qGreen(b)) + std::abs(qBlue(a) - qBlue(b));
}
} // namespace

bool ObjectTracker::start(const QImage &frame, QRectF normalizedBox)
{
    m_samples.clear();
    const auto box = normalizedBox.normalized().intersected({0, 0, 1, 1});
    m_size = frame.size();
    if (frame.isNull() || box.width() * frame.width() < 5 || box.height() * frame.height() < 5) {
        return false;
    }
    const QImage image = frame.convertToFormat(QImage::Format_RGB32);
    const QPointF selected(box.center().x() * image.width(), box.center().y() * image.height());
    const QPoint origin = selected.toPoint();
    // Sample at integer pixel coordinates but keep the precise user anchor.
    m_position = origin;
    m_centerOffset = selected - m_position;
    m_velocity = {};
    // Include a narrow rim outside the box to distinguish an otherwise flat
    // object from its background. Bound the work independently of box size.
    const int halfW = qRound(box.width() * image.width() * .56);
    const int halfH = qRound(box.height() * image.height() * .56);
    const int nx = std::min(7, halfW), ny = std::min(7, halfH);
    int red = 0, green = 0, blue = 0;
    for (int j = -ny; j <= ny; ++j) {
        for (int i = -nx; i <= nx; ++i) {
            const QPoint offset(qRound(double(i * halfW) / nx), qRound(double(j * halfH) / ny));
            if (image.rect().contains(origin + offset)) {
                const QRgb pixel = image.pixel(origin + offset);
                m_samples.append({offset, pixel, pixel});
                red += qRed(pixel);
                green += qGreen(pixel);
                blue += qBlue(pixel);
            }
        }
    }
    const int count = int(m_samples.size());
    if (count < 12) {
        return false;
    }
    const QRgb mean = qRgb(red / count, green / count, blue / count);
    double contrast = 0;
    for (const Sample &sample : std::as_const(m_samples)) {
        contrast += distance(mean, sample.original);
    }
    contrast /= 3. * count;
    if (contrast < 6) {
        m_samples.clear();
        return false;
    }
    // A flat logo can move several pixels without crossing a grid sample.
    // In each of at most 8x8 cells, anchor both sides of the strongest edge.
    // This scan only runs on the first frame and keeps per-frame work bounded.
    if (halfW > nx || halfH > ny) {
        const auto bounds = QRect(origin - QPoint(halfW, halfH), origin + QPoint(halfW, halfH)).intersected(image.rect());
        const int cellWidth = (bounds.width() + 7) / 8;
        const int cellHeight = (bounds.height() + 7) / 8;
        for (int top = bounds.top(); top <= bounds.bottom(); top += cellHeight) {
            for (int left = bounds.left(); left <= bounds.right(); left += cellWidth) {
                int strongest = 45;
                QPoint a, b;
                for (int y = top; y < std::min(top + cellHeight, bounds.bottom() + 1); ++y) {
                    const auto *row = reinterpret_cast<const QRgb *>(image.constScanLine(y));
                    const auto *above = y > bounds.top() ? reinterpret_cast<const QRgb *>(image.constScanLine(y - 1)) : nullptr;
                    for (int x = left; x < std::min(left + cellWidth, bounds.right() + 1); ++x) {
                        const int dx = x > bounds.left() ? distance(row[x], row[x - 1]) : 0;
                        const int dy = above ? distance(row[x], above[x]) : 0;
                        if (std::max(dx, dy) > strongest) {
                            strongest = std::max(dx, dy);
                            a = {x, y};
                            b = dx > dy ? QPoint(x - 1, y) : QPoint(x, y - 1);
                        }
                    }
                }
                if (a != b) {
                    for (const QPoint &point : {a, b}) {
                        const auto pixel = image.pixel(point);
                        m_samples.append({point - origin, pixel, pixel});
                    }
                }
            }
        }
    }
    m_limit = std::clamp(.65 * contrast, 8., 46.);
    return true;
}

bool ObjectTracker::advance(const QImage &frame)
{
    if (m_samples.isEmpty() || frame.size() != m_size) {
        return false;
    }
    const QImage image = frame.convertToFormat(QImage::Format_RGB32);
    const auto *pixels = reinterpret_cast<const QRgb *>(image.constBits());
    const int stride = int(image.bytesPerLine() / 4);
    const int width = image.width(), height = image.height();
    const QPoint predicted = (m_position + m_velocity).toPoint();
    auto score = [&](QPoint center) {
        if (!image.rect().contains(center)) {
            return 1000.;
        }
        int error = 0, count = 0;
        for (const Sample &s : std::as_const(m_samples)) {
            const int x = center.x() + s.offset.x(), y = center.y() + s.offset.y();
            if (unsigned(x) < unsigned(width) && unsigned(y) < unsigned(height)) {
                const auto color = pixels[y * stride + x];
                error += distance(color, s.original) + 2 * distance(color, s.recent);
                ++count;
            }
        }
        if (count * 4 < m_samples.size() * 3) {
            return 1000.;
        }
        return double(error) / (9 * count) + .045 * (center - predicted).manhattanLength();
    };
    QPoint best = predicted;
    double minimum = score(best);
    auto search = [&](QPoint origin, int radius, int step) {
        for (int y = -radius; y <= radius; y += step) {
            for (int x = -radius; x <= radius; x += step) {
                const QPoint candidate = origin + QPoint(x, y);
                const double cost = score(candidate);
                if (cost < minimum) {
                    minimum = cost;
                    best = candidate;
                }
            }
        }
    };
    // Small displacements are common. Only expand the search for fast motion.
    search(predicted, 4, 1);
    if (minimum > 3.) {
        search(predicted, std::clamp(std::max(width, height) / 32, 6, 16) * 2, 2);
        search(best, 2, 1);
    }
    if (minimum > m_limit) {
        return false;
    }
    auto refine = [&](QPoint delta) {
        const double a = score(best - delta), b = score(best + delta);
        const double curvature = a + b - 2 * minimum;
        return curvature > .01 ? std::clamp(.5 * (a - b) / curvature, -.5, .5) : 0.;
    };
    const QPointF next = QPointF(best) + QPointF(refine({1, 0}), refine({0, 1}));
    m_velocity = .4 * m_velocity + .6 * (next - m_position);
    m_position = next;
    if (minimum < .8 * m_limit) {
        for (Sample &s : m_samples) {
            if (image.rect().contains(best + s.offset)) {
                const auto pixel = image.pixel(best + s.offset);
                s.recent = qRgb((7 * qRed(s.recent) + qRed(pixel) + 4) / 8, (7 * qGreen(s.recent) + qGreen(pixel) + 4) / 8,
                                (7 * qBlue(s.recent) + qBlue(pixel) + 4) / 8);
            }
        }
    }
    return true;
}

QPointF ObjectTracker::center() const
{
    const auto at = m_position + m_centerOffset;
    return {std::clamp(at.x() / m_size.width(), 0., 1.), std::clamp(at.y() / m_size.height(), 0., 1.)};
}
} // namespace ClipTools
