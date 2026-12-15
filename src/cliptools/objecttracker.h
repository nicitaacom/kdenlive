/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#pragma once

#include <QImage>
#include <QRectF>
#include <QVector>

namespace ClipTools {

// Local template tracking on small preview frames. Keep a fixed reference to
// reject drift and a slowly adapting template for lighting and pose changes.
class ObjectTracker
{
public:
    bool start(const QImage &frame, QRectF normalizedBox);
    bool advance(const QImage &frame);
    QPointF center() const;

private:
    struct Sample {
        QPoint offset;
        QRgb original;
        QRgb recent;
    };
    QVector<Sample> m_samples;
    QSize m_size;
    QPointF m_position;
    QPointF m_centerOffset;
    QPointF m_velocity;
    double m_limit{0};
};

} // namespace ClipTools
