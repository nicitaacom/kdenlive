/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#pragma once

#include <QImage>
#include <QMap>
#include <QPointF>
#include <QRectF>

namespace ClipTools {

// Values are stored in projects. Append new presets after the last existing one.
enum class Preset {
    None, Fade, Pop, Right, Left, Bottom, Top, ZoomIn, ZoomOut, WhooshRight, WhooshLeft, Rise, Bounce, Spin, Swing,
    PanLeft, PanRight, PanUp, PanDown, RollRight, RollLeft, Count
};
inline bool isCamera(Preset preset)
{
    return preset >= Preset::PanLeft && preset < Preset::Count;
}
enum class Ease { Natural, Smooth, Linear };
// Older projects stored Combo as matching presets with equal durations.
enum class AnimationTiming { Automatic, Separate, FitClip, PerSide };

struct Animation {
    Preset in{Preset::Fade};
    Preset out{Preset::None};
    int inMs{500};
    int outMs{500};
    Ease ease{Ease::Natural};
    AnimationTiming timing{AnimationTiming::Automatic};

    AnimationTiming effectiveTiming() const;
};

// Each leg counts frame intervals. Combo shares one frame at the turn.
struct MotionRange {
    int inEnd;
    int outStart;
    int outEnd;
};
MotionRange motionRange(const Animation &animation, int length, double fps);

struct Pose {
    QPointF offset;
    double scale{1};
    double degrees{0};
    double opacity{1};
    bool isIdentity() const;
};

Pose pose(Preset preset, double progress, Ease ease, bool outgoing = false);
// Camera curves use distance in time from the cut (zero) to rest (one).
Pose cameraPose(Preset preset, double progress, bool outgoing);
enum class CameraMode { Incoming, Outgoing, Overlay };
QImage cameraImage(const QImage &source, Preset preset, double progress, CameraMode mode, double aspect = 1., double blur = 1., double fringe = 1.);
struct Motion {
    Preset preset{Preset::None};
    double progress{1};
    double step{0};
    bool outgoing{false};
    double comboSeconds{0};

    Pose sample(Ease ease, double frameOffset = 0.) const;
};
Motion motionAt(const Animation &animation, int frame, int length, double fps);
QImage animate(const QImage &source, Motion motion, Ease ease, double pixelAspect = 1.0);

// Source-frame positions survive trims. Coordinates are fractions of the uncropped frame.
using FocusPath = QMap<int, QPointF>;
QByteArray encodePath(const FocusPath &path);
FocusPath decodePath(const QByteArray &json);
QPointF focusAt(const FocusPath &path, int sourceFrame);

struct Zoom {
    int percent{200};
    int inMs{600};
    int outMs{600};
    int first{-1};
    int last{-1};
    FocusPath path;
    QRectF crop(int sourceFrame, int clipIn, int length, double fps) const;
};
QImage zoomImage(const QImage &source, const QRectF &crop);

struct Key {
    QColor color{0, 255, 0};
    int tolerance{35};
    int softness{20};
    int spill{65};
    int shrink{0};
};
QColor sampleColor(const QImage &source, QPointF position);
QColor estimateScreen(const QImage &source);
QImage keyImage(const QImage &source, const Key &key, bool matte = false);

} // namespace ClipTools
