/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#pragma once

#include <QStringList>

namespace ClipTools {
enum class CaptionSplit { Lines, Phrases, Single };

struct Cue {
    QString text;
    int start;
    int end;
};

QStringList splitCaptions(const QString &input, CaptionSplit split);
// End is exclusive. A positive duration per caption overrides the fitted range.
QList<Cue> timeCaptions(const QStringList &lines, int start, int end, int perCaption, double fps);
} // namespace ClipTools
