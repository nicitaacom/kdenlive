/*
    SPDX-FileCopyrightText: 2015-2016 Meltytech LLC
    SPDX-FileCopyrightText: 2019 Jean-Baptiste Mardelle <jb@kdenlive.org>
    SPDX-FileCopyrightText: 2024 Étienne André <eti.andre@gmail.com>

    SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/

#include "timelinewaveform.h"
#include "bin/projectitemmodel.h"
#include "core.h"
#include "jobs/audiolevels/generators.h"

#include <QPainter>
#include <QPainterPath>
#include <cmath>
#include <limits>
#include <mlt++/MltProperties.h>
#include <vector>

namespace
{
constexpr int fullScale = std::numeric_limits<int16_t>::max();

double amplitude(double db)
{
    return std::pow(10., db / 20.);
}

double readGain(QByteArray value, double fallback)
{
    value = value.trimmed();
    if (value.isEmpty() || value.startsWith("normali")) {
        return fallback;
    }
    if (value.toLower().endsWith("db")) {
        value.chop(2);
        return amplitude(value.trimmed().toDouble());
    }
    return std::abs(value.toDouble());
}

class VolumeFilter
{
public:
    explicit VolumeFilter(const QVariantMap &settings)
        : m_in(settings.value(QStringLiteral("in")).toInt())
        , m_out(settings.value(QStringLiteral("out")).toInt())
        , m_length(settings.value(QStringLiteral("length")).toInt())
        , m_gain(readGain(settings.value(QStringLiteral("gain")).toByteArray(), 1.))
        , m_end(readGain(settings.value(QStringLiteral("end")).toByteArray(), m_gain))
        , m_maxGain(readGain(settings.value(QStringLiteral("maxGain")).toByteArray(), 0.))
    {
        const auto level = settings.value(QStringLiteral("level")).toByteArray();
        if (level.contains('=')) {
            m_animation = std::make_unique<Mlt::Properties>();
            m_animation->set("level", level.constData());
        } else if (!level.isEmpty()) {
            m_gain = m_end = amplitude(level.toDouble());
        }
    }

    double gainAt(int frame) const
    {
        if (frame < m_in || (m_out > 0 && frame > m_out)) {
            return 1.;
        }
        const int position = frame - m_in;
        double gain = m_end;
        if (m_animation) {
            gain = amplitude(m_animation->anim_get_double("level", position, m_length));
        } else if (m_gain != m_end && m_length > 1) {
            gain = std::lerp(m_gain, m_end, double(position) / (m_length - 1));
        }
        return m_maxGain > 0 ? std::min(gain, m_maxGain) : gain;
    }

private:
    int m_in;
    int m_out;
    int m_length;
    double m_gain;
    double m_end;
    double m_maxGain;
    std::unique_ptr<Mlt::Properties> m_animation;
};

std::vector<VolumeFilter> volumeFilters(const QVariantList &settings)
{
    std::vector<VolumeFilter> filters;
    filters.reserve(settings.size());
    for (const auto &filter : settings) {
        filters.emplace_back(filter.toMap());
    }
    return filters;
}
}

TimelineWaveform::TimelineWaveform(QQuickItem *parent)
    : QQuickPaintedItem(parent)
{
    setAntialiasing(false);
    setOpaquePainting(m_opaquePaint);
    setEnabled(false);
    connect(this, &TimelineWaveform::channelsChanged, this, &TimelineWaveform::requestRecompute);
    connect(this, &TimelineWaveform::scaleFactorChanged, this, &TimelineWaveform::requestRecompute);
    connect(this, &TimelineWaveform::speedChanged, this, &TimelineWaveform::requestRecompute);
    connect(this, &TimelineWaveform::waveInPointChanged, this, &TimelineWaveform::requestRecompute);
    connect(this, &TimelineWaveform::waveOutPointChanged, this, &TimelineWaveform::requestRecompute);
    connect(this, &TimelineWaveform::formatChanged, this, &TimelineWaveform::requestRecompute);
    connect(this, &TimelineWaveform::filtersChanged, this, &TimelineWaveform::requestRecompute);
    connect(this, &TimelineWaveform::trackFrameOffsetChanged, this, [this] {
        if (!m_trackFilters.isEmpty()) {
            requestRecompute();
        }
    });
    const auto reloadSource = [this] {
        m_needSourcePeak = true;
        requestRecompute();
    };
    connect(this, &TimelineWaveform::binIdChanged, this, reloadSource);
    connect(this, &TimelineWaveform::audioStreamChanged, this, reloadSource);
    connect(this, &TimelineWaveform::peaksChanged, this, reloadSource);
    connect(this, &TimelineWaveform::normalizationChanged, this, &QQuickItem::update);
    connect(this, &TimelineWaveform::needRedraw, this, &QQuickItem::update);
}

void TimelineWaveform::drawWaveformLines(QPainter *painter, int ch, int channels, qreal yMiddle, qreal channelHeight, double scale)
{
    QList<QLineF> lines;
    QList<QPointF> quietPoints;
    const int points = m_audioLevels.size() / channels;
    lines.reserve(points);
    for (int i = 0; i < points; ++i) {
        const auto lineHeight = std::min(channelHeight, m_audioLevels[i * channels + ch] * scale);
        if (lineHeight >= 1.) {
            lines.emplaceBack(i, yMiddle - lineHeight / 2, i, yMiddle + lineHeight / 2);
        } else if (lineHeight > 0.) {
            quietPoints.emplaceBack(i, yMiddle);
        }
    }
    if (!lines.isEmpty()) {
        painter->drawLines(lines);
    }
    if (!quietPoints.isEmpty()) {
        auto color = painter->pen().color();
        color.setAlphaF(color.alphaF() * 0.4);
        painter->setPen(color);
        painter->drawPoints(quietPoints);
    }
}

void TimelineWaveform::drawWaveformPath(QPainter *painter, int ch, int channels, qreal yMiddle, qreal channelHeight, double scale)
{
    QPainterPath path;
    path.moveTo(0, yMiddle);

    const int points = m_audioLevels.size() / channels;
    for (int i = 0; i < points; ++i) {
        const auto lineHeight = std::min(channelHeight, m_audioLevels[i * channels + ch] * scale);
        path.lineTo(i / m_pointsPerPixel, yMiddle + lineHeight / 2);
    }
    const auto end = points / m_pointsPerPixel;
    path.lineTo(end, path.currentPosition().y());
    path.lineTo(end, yMiddle);
    path.closeSubpath();
    painter->drawPath(path);
    const QTransform mirror(1, 0, 0, -1, 0, 2 * yMiddle);
    painter->drawPath(mirror.map(path));
}

void TimelineWaveform::requestRecompute()
{
    m_needRecompute = true;
    update();
}

void TimelineWaveform::compute()
{
    m_needRecompute = false;
    m_audioLevels.clear();
    m_hasPeaks = false;
    const double speed = std::abs(m_speed);
    if (m_binId.isEmpty() || m_stream < 0 || m_channels <= 0 || m_scale <= 0 || speed <= 0 || m_outPoint <= m_inPoint) {
        return;
    }
    const auto levels = pCore->projectItemModel()->getAudioLevelsByBinID(m_binId, m_stream);
    const qsizetype sourcePoints = levels.size() / m_channels;
    const double start = std::clamp(m_inPoint * AUDIOLEVELS_POINTS_PER_FRAME, 0., double(sourcePoints));
    const double end = std::clamp(m_outPoint * AUDIOLEVELS_POINTS_PER_FRAME, start, double(sourcePoints));
    if (end <= start) {
        return;
    }

    m_pointsPerPixel = AUDIOLEVELS_POINTS_PER_FRAME * speed / m_scale;
    const bool downsample = m_pointsPerPixel > 1;
    const qsizetype firstPoint = std::floor(start);
    const qsizetype lastPoint = std::ceil(end);
    const qsizetype outputPoints = downsample ? std::ceil((end - start) / m_pointsPerPixel) : lastPoint - firstPoint;
    const int channels = m_separateChannels ? m_channels : 1;
    m_audioLevels.resize(outputPoints * channels);
    m_pixelOffset = downsample ? 0. : (start - firstPoint) / m_pointsPerPixel;

    const auto clipFilters = volumeFilters(m_clipFilters);
    const auto trackFilters = volumeFilters(m_trackFilters);
    const bool applyFilters = !clipFilters.empty() || !trackFilters.empty();
    const double pointsPerFrame = AUDIOLEVELS_POINTS_PER_FRAME * speed;
    const bool reverse = m_speed < 0;
    int previousFrame = -1;
    double gain = 1.;
    auto input = firstPoint;

    // Apply time-varying gain before taking the peak of each pixel so zoomed-out
    // waveforms retain short transients at their actual gain.
    for (qsizetype output = 0; output < outputPoints; ++output) {
        const auto limit = downsample && output + 1 < outputPoints ? qsizetype(start + (output + 1) * m_pointsPerPixel) : lastPoint;
        const auto bucketEnd = downsample ? limit : input + 1;
        float *peaks = m_audioLevels.data() + output * channels;
        for (; input < bucketEnd; ++input) {
            if (applyFilters) {
                const int frame = int(input / pointsPerFrame);
                if (frame != previousFrame) {
                    previousFrame = frame;
                    gain = 1.;
                    for (const auto &filter : clipFilters) {
                        gain *= filter.gainAt(frame);
                    }
                    for (const auto &filter : trackFilters) {
                        gain *= filter.gainAt(frame + m_trackFrameOffset);
                    }
                }
            }
            const auto *samples = levels.constData() + (reverse ? sourcePoints - 1 - input : input) * m_channels;
            for (int ch = 0; ch < m_channels; ++ch) {
                float &peak = peaks[m_separateChannels ? ch : 0];
                const auto sourcePeak = std::min(fullScale, std::abs(int(samples[ch])));
                peak = std::max(peak, float(sourcePeak * gain));
            }
        }
    }
    m_hasPeaks = std::any_of(m_audioLevels.cbegin(), m_audioLevels.cend(), [](float peak) { return peak > 0; });
}

void TimelineWaveform::paint(QPainter *painter)
{
    if (m_needRecompute) {
        compute();
    }
    if (m_audioLevels.isEmpty()) {
        return;
    }
    if (m_normalize && m_needSourcePeak) {
        m_sourcePeak = pCore->projectItemModel()->getAudioMaxLevel(m_binId, m_stream);
        m_needSourcePeak = false;
    }

    const int channels = m_separateChannels ? m_channels : 1;
    const QStringList channelNames{QStringLiteral("L"), QStringLiteral("R"), QStringLiteral("C"), QStringLiteral("LFE"), QStringLiteral("BL"),
                                   QStringLiteral("BR")};
    const auto channelHeight = height() / channels;
    const int referencePeak = m_normalize && m_sourcePeak > 0 ? m_sourcePeak : fullScale;
    const double scale = channelHeight * m_gain * std::max(1, m_verticalZoom) / referencePeak;
    const bool drawPeaks = !m_muted && scale > 0 && m_hasPeaks;

    for (int ch = 0; ch < channels; ++ch) {
        const auto yOrigin = ch * channelHeight;
        const auto fgColor = ch % 2 == 0 ? m_fgColorEven : m_fgColorOdd;
        const auto bgColor = ch % 2 == 0 ? m_bgColorEven : m_bgColorOdd;
        const auto yMiddle = yOrigin + channelHeight / 2;

        painter->fillRect(QRectF(0, yOrigin, width(), channelHeight), bgColor);
        auto centerColor = fgColor;
        centerColor.setAlphaF(fgColor.alphaF() * 0.45);
        painter->setPen(centerColor);
        painter->drawLine(QLineF(0, yMiddle, width(), yMiddle));

        if (drawPeaks) {
            painter->save();
            painter->translate(-m_pixelOffset, 0);
            if (!m_opaquePaint) {
                painter->setCompositionMode(QPainter::CompositionMode_SourceIn);
            }
            if (m_pointsPerPixel > 1) {
                painter->setPen(fgColor);
                drawWaveformLines(painter, ch, channels, yMiddle, channelHeight, scale);
            } else {
                painter->setRenderHint(QPainter::Antialiasing);
                painter->setPen(Qt::NoPen);
                painter->setBrush(fgColor);
                drawWaveformPath(painter, ch, channels, yMiddle, channelHeight, scale);
            }
            painter->restore();
        }

        if (m_drawChannelNames && channels > 1 && m_channels < 7) {
            painter->setPen(fgColor);
            painter->drawText(2, yOrigin + channelHeight, channelNames[ch]);
        }
    }
}
