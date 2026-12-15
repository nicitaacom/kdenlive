/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "captionplan.h"

#include <QRegularExpression>
#include <algorithm>
#include <limits>

namespace ClipTools {
QStringList splitCaptions(const QString &input, CaptionSplit split)
{
    if (split == CaptionSplit::Single) {
        const auto text = input.trimmed();
        return text.isEmpty() ? QStringList{} : QStringList{text};
    }
    static const QRegularExpression punctuation(QStringLiteral(R"([.!?…。，！？][”"’']?$)"));
    QStringList captions;
    const auto lines = input.split(u'\n', Qt::SkipEmptyParts);
    for (const auto &line : lines) {
        if (line.trimmed().isEmpty()) {
            continue;
        }
        if (split == CaptionSplit::Lines) {
            captions.append(line.trimmed());
            continue;
        }
        const auto words = line.simplified().split(u' ');
        QStringList phrase;
        int length = 0;
        for (const auto &word : words) {
            if (!phrase.isEmpty() && (phrase.size() >= 6 || length + word.size() > 36)) {
                captions.append(phrase.join(u' '));
                phrase.clear();
                length = 0;
            }
            phrase.append(word);
            length += int(word.size()) + 1;
            if (punctuation.match(word).hasMatch()) {
                captions.append(phrase.join(u' '));
                phrase.clear();
                length = 0;
            }
        }
        if (!phrase.isEmpty()) {
            captions.append(phrase.join(u' '));
        }
    }
    return captions;
}

QList<Cue> timeCaptions(const QStringList &lines, int start, int end, int perCaption, double fps)
{
    if (lines.isEmpty() || start < 0 || perCaption < 0 || fps <= 0.) {
        return {};
    }
    if (perCaption) {
        if (lines.size() > (std::numeric_limits<int>::max() - start) / perCaption) {
            return {};
        }
        end = start + perCaption * int(lines.size());
    }
    if (end <= start || end - start < lines.size()) {
        return {};
    }
    // Reserve reading time for brief cues, then distribute the remaining frames
    // by text length. Cumulative rounding avoids gaps or drift at fractional fps.
    const int minimum = std::clamp((end - start) / (2 * int(lines.size())), 1, std::max(1, qRound(fps * 0.6)));
    const int remaining = end - start - minimum * int(lines.size());
    qint64 total = 0;
    for (const auto &line : lines) {
        if (line.trimmed().isEmpty()) {
            return {};
        }
        total += line.size();
    }
    QList<Cue> result;
    int position = start;
    qint64 chars = 0;
    for (const auto &line : lines) {
        const int count = int(result.size()) + 1;
        chars += line.size();
        const int next = perCaption ? position + perCaption : start + minimum * count + qRound(double(remaining) * chars / total);
        result.append({line, position, next});
        position = next;
    }
    return result;
}
} // namespace ClipTools
