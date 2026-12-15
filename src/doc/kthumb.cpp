/*
SPDX-FileCopyrightText: 2016 Jean-Baptiste Mardelle <jb@kdenlive.org>
This file is part of Kdenlive. See www.kdenlive.org.

SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/

#include "kthumb.h"
#include "core.h"
#include "kdenlivesettings.h"

#include <mlt++/Mlt.h>

#include <QMutex>
#include <QPixmap>

bool KThumb::mayRenderTitle(ClipType::ProducerType type)
{
    return type == ClipType::Text || type == ClipType::TextTemplate || type == ClipType::Timeline || type == ClipType::Playlist;
}

QImage KThumb::renderThumbnail(std::unique_ptr<Mlt::Producer> source, ClipType::ProducerType type, int frameNumber)
{
    if (!source || !source->is_valid()) {
        return {};
    }
    // MLT's title renderer calls QGraphicsItem::setData on a shared Qt data
    // store. Parallel thumbnail jobs can race even for two different titles.
    // Keep scene creation, drawing and destruction under the same lock. Do
    // not hold it during project lookups, cache access or UI notification.
    static QMutex titleMutex;
    QMutexLocker lock(mayRenderTitle(type) ? &titleMutex : nullptr);
    auto producer = std::move(source);
    auto &profile = pCore->thumbProfile();
    if (type != ClipType::Timeline && type != ClipType::Playlist) {
        Mlt::Filter scaler(profile, "swscale");
        Mlt::Filter padder(profile, "resize");
        Mlt::Filter converter(profile, "avcolor_space");
        producer->attach(scaler);
        producer->attach(padder);
        producer->attach(converter);
    }
    producer->seek(frameNumber);
    std::unique_ptr<Mlt::Frame> frame(producer->get_frame());
    if (!frame || !frame->is_valid()) {
        return {};
    }
    frame->set("consumer.deinterlacer", "onefield");
    frame->set("consumer.top_field_first", -1);
    frame->set("consumer.rescale", "nearest");
    return getFrame(frame.get(), profile.width(), profile.height(), qRound(profile.height() * pCore->getCurrentDar()));
}

// static
QPixmap KThumb::getImage(const QUrl &url, int width, int height)
{
    if (!url.isValid()) {
        return QPixmap();
    }
    return getImage(url, 0, width, height);
}

QPixmap KThumb::getImageWithParams(const QUrl &url, QMap<QString, QString> params, int width, int height)
{
    if (!url.isValid()) {
        return QPixmap();
    }
    return getImage(url, 0, width, height, params);
}

// static
QPixmap KThumb::getImage(const QUrl &url, int frame, int width, int height, QMap<QString, QString> params)
{
    QScopedPointer<Mlt::Profile> profile(new Mlt::Profile(pCore->getCurrentProfilePath().toUtf8().constData()));
    if (height == -1) {
        height = int(width * double(profile->height()) / profile->width());
    }
    QPixmap pix(width, height);
    if (!url.isValid()) {
        return pix;
    }
    Mlt::Producer *producer = new Mlt::Producer(*(profile.data()), url.toLocalFile().toUtf8().constData());
    if (producer->is_valid()) {
        for (auto i = params.cbegin(), end = params.cend(); i != end; ++i) {
            producer->set(i.key().toUtf8().constData(), i.value().toUtf8().constData());
        }
    }
    if (KdenliveSettings::gpu_accel()) {
        QString service = producer->get("mlt_service");
        QString res = producer->get("resource");
        delete producer;
        producer = new Mlt::Producer(*(profile.data()), service.toUtf8().constData(), res.toUtf8().constData());
        Mlt::Filter scaler(*(profile.data()), "swscale");
        Mlt::Filter converter(*(profile.data()), "avcolor_space");
        producer->attach(scaler);
        producer->attach(converter);
    }
    pix = QPixmap::fromImage(getFrame(producer, frame, width, height));
    delete producer;
    return pix;
}

// static
QImage KThumb::getFrame(Mlt::Producer *producer, int framepos, int width, int height, int displayWidth)
{
    if (producer == nullptr || !producer->is_valid()) {
        QImage p(displayWidth == 0 ? width : displayWidth, height, QImage::Format_ARGB32_Premultiplied);
        p.fill(QColor(Qt::red).rgb());
        return p;
    }
    if (producer->is_blank()) {
        QImage p(displayWidth == 0 ? width : displayWidth, height, QImage::Format_ARGB32_Premultiplied);
        p.fill(QColor(Qt::black).rgb());
        return p;
    }

    producer->seek(framepos);
    std::unique_ptr<Mlt::Frame> frame(producer->get_frame());
    return getFrame(frame.get(), width, height, displayWidth);
}

// static
QImage KThumb::getFrame(Mlt::Producer &producer, int framepos, int width, int height, int displayWidth)
{
    return getFrame(&producer, framepos, width, height, displayWidth);
}

// static
QImage KThumb::getFrame(Mlt::Frame *frame, int width, int height, int scaledWidth, Qt::TransformationMode scaleMode)
{
    if (frame == nullptr || !frame->is_valid()) {
        qDebug() << "* * * *INVALID FRAME";
        return QImage();
    }
    int ow = width;
    int oh = height;
    mlt_image_format format = mlt_image_rgba;
    const uchar *pixels = frame->get_image(format, ow, oh);
    if (!pixels || ow <= 0 || oh <= 0 || (format != mlt_image_rgba && format != mlt_image_rgb)) {
        return {};
    }
    // get_image can return a different format than requested. MLT's RGB
    // rows are packed even when their length is not a multiple of four.
    const bool rgb = format == mlt_image_rgb;
    const QImage view(pixels, ow, oh, qsizetype(ow) * (rgb ? 3 : 4), rgb ? QImage::Format_RGB888 : QImage::Format_RGBA8888);
    const QSize target(scaledWidth, height > 0 ? height : oh);
    if (scaledWidth > 0 && target != view.size()) {
        return view.scaled(target, Qt::IgnoreAspectRatio, scaleMode).convertToFormat(QImage::Format_ARGB32);
    }
    // Conversion also detaches from MLT's buffer before the frame is released.
    return view.convertToFormat(QImage::Format_ARGB32);
}

// static
int KThumb::imageVariance(const QImage &image)
{
    int delta = 0;
    int avg = 0;
    int bytes = int(image.sizeInBytes());
    int STEPS = bytes / 2;
    QVarLengthArray<uchar> pivot(STEPS);
    const uchar *bits = image.bits();
    // First pass: get pivots and taking average
    for (int i = 0; i < STEPS; ++i) {
        pivot[i] = bits[2 * i];
        avg += pivot.at(i);
    }
    if (STEPS != 0) {
        avg = avg / STEPS;
    }
    // Second Step: calculate delta (average?)
    for (int i = 0; i < STEPS; ++i) {
        int curdelta = abs(int(avg - pivot.at(i)));
        delta += curdelta;
    }
    if (STEPS != 0) {
        return delta / STEPS;
    }
    return 0;
}
