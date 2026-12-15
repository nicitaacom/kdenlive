/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#pragma once

#include <QString>

class TimelineWidget;

namespace ClipTools {
inline const QString TransformId = QStringLiteral("qtblend");
inline const QString AnimationId = QStringLiteral("clip_animation");
inline const QString ZoomId = QStringLiteral("smooth_zoom");
inline const QString ScreenId = QStringLiteral("green_screen");

void showQuickEffects(TimelineWidget *timeline, int clipId = -1);
void openEditor(TimelineWidget *timeline, const QString &assetId, int clipId = -1, int animationTab = -1);
void openCaptions(TimelineWidget *timeline, int clipId = -1);
void editCaptions(TimelineWidget *timeline);
} // namespace ClipTools
