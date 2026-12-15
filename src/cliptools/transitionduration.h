/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#pragma once

#include <memory>

class AssetParameterModel;
class QDoubleSpinBox;
class QFormLayout;
class QWidget;

namespace ClipTools {
inline constexpr int MinTransitionSeconds = 1;
inline constexpr int MaxTransitionSeconds = 5;

QDoubleSpinBox *transitionDurationBox(QWidget *parent);
void addCameraDuration(QFormLayout *layout, const std::shared_ptr<AssetParameterModel> &model);
int cameraDurationFrames(const std::shared_ptr<AssetParameterModel> &model);
bool setCameraDurationFrames(const std::shared_ptr<AssetParameterModel> &model, int frames);
} // namespace ClipTools
