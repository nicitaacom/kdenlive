/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "captionstyle.h"

#include <QRegularExpression>
#include <QTextBoundaryFinder>

namespace ClipTools {
namespace {
// Leave line breaks, hand-written ASS overrides and grapheme clusters intact.
// Each reveal uses full text layout so later words never reflow earlier ones.
QString reveal(const QString &text, int duration, bool letters)
{
    static const QRegularExpression chunks(QStringLiteral(R"(\{[^}\n]*\}|\\[Nnh]|\s+|[^\s{\\]+|.)"));
    QList<qsizetype> starts;
    auto match = chunks.globalMatch(text);
    while (match.hasNext()) {
        const auto token = match.next();
        const auto value = token.capturedView();
        if (value.front().isSpace() || (value.startsWith(u'{') && value.endsWith(u'}')) || (value.startsWith(u'\\') && value.size() == 2)) {
            continue;
        }
        starts.append(token.capturedStart());
        if (letters) {
            QTextBoundaryFinder grapheme(QTextBoundaryFinder::Grapheme, value);
            while (grapheme.toNextBoundary() > 0 && grapheme.position() < value.size()) {
                starts.append(token.capturedStart() + grapheme.position());
            }
        }
    }

    QString result;
    qsizetype previous = 0;
    int previousTime = -1;
    const int fade = letters ? 1 : std::clamp(int(duration / std::max<qsizetype>(1, starts.size())), 1, 100);
    for (qsizetype i = 0; i < starts.size(); ++i) {
        const int time = int(i * duration / starts.size());
        // The first word or character is already legible on the cue's first frame.
        if (i == 0 && starts.size() > 1) {
            previousTime = 0;
            continue;
        }
        // A very long pasted cue can have more characters than milliseconds.
        if (time == previousTime) {
            continue;
        }
        result += QStringView(text).sliced(previous, starts.at(i) - previous);
        result += QStringLiteral(R"({KdReveal}{\alpha&HFF&\t(%1,%2,\alpha&H00&)})").arg(time).arg(time + fade);
        previous = starts.at(i);
        previousTime = time;
    }
    result += QStringView(text).sliced(previous);
    return result;
}
} // namespace

bool CaptionStyle::isDefault() const
{
    return motion == None && look == Original && alignment == 0 && sizePercent == 0;
}

QString CaptionStyle::toAss(const QString &text, int lengthMs) const
{
    if (isDefault()) {
        return text;
    }

    const int w = resolution.width(), h = resolution.height();
    const int length = std::max(1, lengthMs);
    // A one-frame caption must remain visible. Keep its saved entrance so
    // extending the clip later restores the animation.
    const Motion entrance = length < 100 ? None : motion;
    const bool progressive = entrance == Words || entrance == Typewriter;
    const int automatic = progressive ? qRound(0.85 * length) : std::min(400, length / 2);
    const int duration = std::clamp(durationMs > 0 ? durationMs : automatic, 1, std::max(1, length - 40));
    // ASS comments survive project saves and copy/paste. Keep generated tags
    // out of the editable text, search results and plain SRT exports.
    const QString header = QStringLiteral("{KdenliveCaption:1:%1:%2:%3:%4:%5:%6:%7}")
                               .arg(int(motion)).arg(int(look)).arg(alignment).arg(sizePercent).arg(durationMs).arg(w).arg(h);
    QString tags;
    if (alignment) {
        tags += QStringLiteral("\\an%1").arg(alignment);
    }
    if (sizePercent) {
        tags += QStringLiteral("\\fs%1").arg(std::max(1, qRound(sizePercent * h / 100.)));
    }
    if (look != Original) {
        tags += QStringLiteral("\\b1\\1c%1\\3c&H000000&\\4c&H000000&\\bord%2\\shad%3")
                    .arg(look == Gold ? QStringLiteral("&H39DDFF&") : QStringLiteral("&HFFFFFF&"))
                    .arg(std::max(1, qRound(h * (look == Shadow ? 0.0015 : 0.004))))
                    .arg(look == Shadow ? std::max(1, qRound(h * 0.004)) : 0);
    }
    switch (entrance) {
    case Fade:
        tags += QStringLiteral("\\fad(%1,0)").arg(duration);
        break;
    case Pop: {
        const int peak = duration * 2 / 3;
        tags += QStringLiteral("\\fscx65\\fscy65\\t(0,%1,\\fscx112\\fscy112)\\t(%1,%2,\\fscx100\\fscy100)\\fad(%3,0)")
                    .arg(peak).arg(duration).arg(duration / 4);
        break;
    }
    case Rise:
    case Slide: {
        const int x = w / 2;
        const int y = alignment == 8 ? h / 16 : alignment == 5 ? h / 2 : h - h / 16;
        if (!alignment) {
            tags += QStringLiteral("\\an2");
        }
        tags += QStringLiteral("\\move(%1,%2,%3,%4,0,%5)\\fad(%6,0)")
                    .arg(x + (motion == Slide ? w / 7 : 0)).arg(y + (motion == Rise ? h / 12 : 0))
                    .arg(x).arg(y).arg(duration).arg(duration * 2 / 3);
        break;
    }
    default:
        break;
    }
    return header + u'{' + tags + u'}' + (progressive ? reveal(text, duration, motion == Typewriter) : text);
}

CaptionStyle CaptionStyle::fromAss(QString &text)
{
    if (!text.startsWith(QLatin1String("{KdenliveCaption:1:"))) {
        return {};
    }
    static const QRegularExpression header(QStringLiteral(
        R"(^\{KdenliveCaption:1:([0-6]):([0-3]):([0258]):(\d{1,2}):(\d{1,5}):(\d{1,6}):(\d{1,6})\}\{[^{}\n]*\})"));
    const auto match = header.match(text);
    if (!match.hasMatch()) {
        return {};
    }
    CaptionStyle style;
    style.motion = Motion(match.capturedView(1).toInt());
    style.look = Look(match.capturedView(2).toInt());
    style.alignment = match.capturedView(3).toInt();
    style.sizePercent = match.capturedView(4).toInt();
    style.durationMs = match.capturedView(5).toInt();
    style.resolution = QSize(match.capturedView(6).toInt(), match.capturedView(7).toInt());
    if (style.resolution.isEmpty() || style.resolution.width() > 65536 || style.resolution.height() > 65536 || style.sizePercent > 30 || style.durationMs > 60000) {
        return {};
    }
    text.remove(0, match.capturedEnd());
    if (style.motion == Words || style.motion == Typewriter) {
        static const QRegularExpression revealTag(QStringLiteral(R"(\{KdReveal\}\{\\alpha&HFF&\\t\(\d+,\d+,\\alpha&H00&\)\})"));
        text.remove(revealTag);
    }
    return style;
}
} // namespace ClipTools
