/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#pragma once

#include <memory>
#include <optional>

class QMimeData;
class TimelineItemModel;

namespace ImageClipboard {
bool canPaste(const QMimeData &data);
// Returns the video track containing the paste, which may be above the active track.
std::optional<int> paste(const std::shared_ptr<TimelineItemModel> &timeline, const QMimeData &data, int trackId, int position);
} // namespace ImageClipboard
