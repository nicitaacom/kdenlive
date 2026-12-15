/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#pragma once

#include <memory>

class AssetParameterModel;
class QFormLayout;

namespace ClipTools {
void addTransitionSound(QFormLayout *layout, const std::shared_ptr<AssetParameterModel> &model);
} // namespace ClipTools
