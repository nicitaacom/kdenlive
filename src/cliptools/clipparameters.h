/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#pragma once

#include "clipadjustments.h"
extern "C" {
#include <framework/mlt.h>
}

namespace ClipTools {

using Parameters = QMap<QString, QString>;
Parameters parameters(const Animation &animation);
Parameters parameters(const Zoom &zoom);
Parameters parameters(const Key &key);
Animation readAnimation(mlt_properties props);
Zoom readZoom(mlt_properties props);
Key readKey(mlt_properties props);

} // namespace ClipTools
