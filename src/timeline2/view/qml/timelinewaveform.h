/*
    SPDX-FileCopyrightText: 2015-2016 Meltytech LLC
    SPDX-FileCopyrightText: 2019 Jean-Baptiste Mardelle <jb@kdenlive.org>
    SPDX-FileCopyrightText: 2024 Étienne André <eti.andre@gmail.com>

    SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/

#pragma once
#include <QVariant>
#include <QtQuick/QQuickPaintedItem>

class TimelineWaveform : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QColor bgColorEven MEMBER m_bgColorEven NOTIFY needRedraw REQUIRED)
    Q_PROPERTY(QColor bgColorOdd MEMBER m_bgColorOdd NOTIFY needRedraw REQUIRED)
    Q_PROPERTY(QColor fgColorEven MEMBER m_fgColorEven NOTIFY needRedraw REQUIRED)
    Q_PROPERTY(QColor fgColorOdd MEMBER m_fgColorOdd NOTIFY needRedraw REQUIRED)
    Q_PROPERTY(int channels MEMBER m_channels NOTIFY channelsChanged REQUIRED)
    Q_PROPERTY(QString binId MEMBER m_binId NOTIFY binIdChanged REQUIRED)
    Q_PROPERTY(double waveInPoint MEMBER m_inPoint NOTIFY waveInPointChanged REQUIRED)
    Q_PROPERTY(double waveOutPoint MEMBER m_outPoint NOTIFY waveOutPointChanged REQUIRED)
    Q_PROPERTY(int audioStream MEMBER m_stream NOTIFY audioStreamChanged REQUIRED)
    Q_PROPERTY(double scaleFactor MEMBER m_scale NOTIFY scaleFactorChanged REQUIRED)
    Q_PROPERTY(double speed MEMBER m_speed NOTIFY speedChanged)
    Q_PROPERTY(bool format MEMBER m_separateChannels NOTIFY formatChanged REQUIRED)
    Q_PROPERTY(bool normalize MEMBER m_normalize NOTIFY normalizationChanged REQUIRED)
    Q_PROPERTY(int verticalZoom MEMBER m_verticalZoom NOTIFY needRedraw)
    Q_PROPERTY(int peakRevision MEMBER m_peakRevision NOTIFY peaksChanged)
    Q_PROPERTY(double gain MEMBER m_gain NOTIFY needRedraw)
    Q_PROPERTY(bool muted MEMBER m_muted NOTIFY needRedraw)
    Q_PROPERTY(QVariantList clipFilters MEMBER m_clipFilters NOTIFY filtersChanged)
    Q_PROPERTY(QVariantList trackFilters MEMBER m_trackFilters NOTIFY filtersChanged)
    Q_PROPERTY(int trackFrameOffset MEMBER m_trackFrameOffset NOTIFY trackFrameOffsetChanged)
    Q_PROPERTY(bool drawChannelNames MEMBER m_drawChannelNames NOTIFY needRedraw)
    Q_PROPERTY(bool isOpaque MEMBER m_opaquePaint REQUIRED)

public:
    TimelineWaveform(QQuickItem *parent = nullptr);
    void paint(QPainter *painter) override;

Q_SIGNALS:
    void formatChanged();
    void audioStreamChanged();
    void waveInPointChanged();
    void waveOutPointChanged();
    void scaleFactorChanged();
    void binIdChanged();
    void speedChanged();
    void channelsChanged();
    void needRedraw();
    void normalizationChanged();
    void peaksChanged();
    void filtersChanged();
    void trackFrameOffsetChanged();

private:
    QVector<float> m_audioLevels;
    QVariantList m_clipFilters;
    QVariantList m_trackFilters;
    double m_inPoint{0};
    double m_outPoint{0};
    QString m_binId;
    QColor m_bgColorEven;
    QColor m_bgColorOdd;
    QColor m_fgColorEven;
    QColor m_fgColorOdd;
    bool m_separateChannels{true};
    bool m_normalize{false};
    int m_channels{1};
    int m_stream{0};
    double m_scale{1};
    double m_speed{1};
    double m_gain{1};
    int m_verticalZoom{1};
    int m_peakRevision{0};
    int m_trackFrameOffset{0};
    int m_sourcePeak{0};
    bool m_muted{false};
    bool m_needSourcePeak{true};
    bool m_opaquePaint{false};
    bool m_needRecompute{true};
    bool m_drawChannelNames{false};
    bool m_hasPeaks{false};
    double m_pointsPerPixel{1};
    double m_pixelOffset{0};

    void drawWaveformLines(QPainter *painter, int ch, int channels, qreal yMiddle, qreal channelHeight, double scale);
    void drawWaveformPath(QPainter *painter, int ch, int channels, qreal yMiddle, qreal channelHeight, double scale);
    void compute();

private Q_SLOTS:
    void requestRecompute();
};
