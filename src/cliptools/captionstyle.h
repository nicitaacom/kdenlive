/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#pragma once

#include <QSize>
#include <QString>

namespace ClipTools {
// Persisted in ASS comments. Keep the existing numbers when adding presets.
struct CaptionStyle {
    enum Motion { None, Fade, Pop, Rise, Slide, Words, Typewriter };
    enum Look { Original, Outline, Gold, Shadow };

    Motion motion{None};
    Look look{Original};
    int alignment{0}; // 0 inherits the layer style, otherwise ASS alignment (2, 5 or 8).
    int sizePercent{0};
    int durationMs{0}; // 0 adapts to the cue length.
    QSize resolution{1920, 1080};

    bool operator==(const CaptionStyle &) const = default;
    bool isDefault() const;
    QString toAss(const QString &text, int lengthMs) const;
    static CaptionStyle fromAss(QString &text);
};
} // namespace ClipTools
