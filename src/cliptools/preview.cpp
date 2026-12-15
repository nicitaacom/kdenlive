/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "preview.h"
#include "bin/projectclip.h"
#include "doc/kthumb.h"
#include "timeline2/model/timelineitemmodel.hpp"

#include <KLocalizedString>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmapCache>
#include <QSignalBlocker>
#include <QSlider>
#include <QStyleOptionSlider>
#include <QVBoxLayout>
#include <algorithm>
#include <mlt++/Mlt.h>

namespace ClipTools {
std::shared_ptr<Mlt::Producer> previewSource(const std::shared_ptr<TimelineItemModel> &timeline, int clipId, const QString &excludeEffect)
{
    auto producer = ProjectClip::cloneProducer(timeline->getClipProducer(clipId));
    if (!producer || !producer->is_valid()) {
        return {};
    }
    // Cloning a cut through XML can recover its entire parent. Restore the
    // selected source range and never seek or disable effects on the live cut.
    const int in = timeline->getClipIn(clipId);
    producer->set_in_and_out(in, in + timeline->getClipPlaytime(clipId) - 1);
    producer->set("set.test_audio", 1);
    bool reachedEffect = false;
    for (int i = 0; i < producer->filter_count() && !excludeEffect.isEmpty(); ++i) {
        std::unique_ptr<Mlt::Filter> filter(producer->filter(i));
        if (!filter) continue;
        const auto id = QString::fromUtf8(filter->get("kdenlive_id"));
        // Show the input to this row in the effect stack. Keep MLT's internal
        // image converters, which have no Kdenlive effect ID.
        reachedEffect |= id == excludeEffect;
        if (reachedEffect && !id.isEmpty()) {
            filter->set("disable", 1);
        }
    }
    return producer;
}

QSize previewSize(QSize project, int resolution)
{
    const QSize size = project.scaled(resolution, resolution, Qt::KeepAspectRatio);
    return {std::max(2, size.width() & ~1), std::max(2, size.height() & ~1)};
}

QImage frameAt(const std::shared_ptr<Mlt::Producer> &producer, int position, QSize size)
{
    if (!producer || !producer->is_valid()) {
        return {};
    }
    producer->seek(position);
    std::unique_ptr<Mlt::Frame> frame(producer->get_frame());
    if (!frame || !frame->is_valid()) {
        return {};
    }
    frame->set("consumer_deinterlace", 1);
    frame->set("consumer_tff", 1);
    frame->set("rescale.interp", "bilinear");
    frame->set("consumer_aspect_ratio", 1.);
    return KThumb::getFrame(frame.get(), size.width(), size.height(), size.width(), Qt::SmoothTransformation);
}

void checkerboard(QPainter &painter, QRect rect, int tile)
{
    const auto key = QStringLiteral("cliptools.checkerboard.%1").arg(tile);
    QPixmap pattern;
    if (!QPixmapCache::find(key, &pattern)) {
        pattern = QPixmap(2 * tile, 2 * tile);
        pattern.fill(QColor(47, 49, 55));
        QPainter p(&pattern);
        p.fillRect(0, 0, tile, tile, QColor(65, 67, 74));
        p.fillRect(tile, tile, tile, tile, QColor(65, 67, 74));
        p.end();
        QPixmapCache::insert(key, pattern);
    }
    painter.drawTiledPixmap(rect, pattern);
}

QDoubleSpinBox *addSlider(QVBoxLayout *layout, const QString &label, int &value, int min, int max, int step, int divisor, const QString &suffix,
                          const std::function<void()> &changed)
{
    auto *row = new QHBoxLayout;
    auto *caption = new QLabel(label);
    auto *slider = new QSlider(Qt::Horizontal);
    auto *number = new QDoubleSpinBox;
    // Let the label's mnemonic select the numeric entry for precise edits.
    // A second shortcut on the slider would conflict with KDE's mnemonics.
    caption->setBuddy(number);
    const auto name = QString(label).remove(QLatin1Char('&'));
    slider->setAccessibleName(name);
    number->setAccessibleName(name);
    slider->setRange(min, max);
    slider->setSingleStep(step);
    slider->setPageStep(step * 5);
    slider->setValue(value);
    number->setDecimals(divisor > 1 ? 2 : 0);
    number->setRange(double(min) / divisor, double(max) / divisor);
    number->setSingleStep(double(step) / divisor);
    number->setValue(double(value) / divisor);
    number->setSuffix(suffix);
    number->setKeyboardTracking(false);
    row->addWidget(caption);
    row->addStretch();
    row->addWidget(number);
    layout->addLayout(row);
    layout->addWidget(slider);
    QObject::connect(slider, &QSlider::valueChanged, number, [=](int v) { number->setValue(double(v) / divisor); });
    QObject::connect(number, &QDoubleSpinBox::valueChanged, slider, [=, &value](double v) {
        value = qRound(v * divisor);
        const QSignalBlocker blocker(slider);
        slider->setValue(value);
        changed();
    });
    return number;
}

PreviewSlider::PreviewSlider(const Zoom *zoom, int clipIn)
    : QSlider(Qt::Horizontal)
    , m_zoom(zoom)
    , m_in(clipIn)
{
    setLayoutDirection(Qt::LeftToRight);
    if (m_zoom) {
        setMinimumHeight(sizeHint().height() + 14);
        setToolTip(i18n("The line shows the zoom range. Click a mark below the slider to visit a focus point."));
    } else {
        setToolTip(i18n("Click or drag to preview a frame"));
    }
}

int PreviewSlider::handleWidth() const
{
    QStyleOptionSlider option;
    initStyleOption(&option);
    return style()->subControlRect(QStyle::CC_Slider, &option, QStyle::SC_SliderHandle, this).width();
}

void PreviewSlider::paintEvent(QPaintEvent *event)
{
    QSlider::paintEvent(event);
    if (!m_zoom || maximum() <= minimum()) return;
    const int handle = handleWidth();
    const int span = std::max(1, width() - handle);
    const auto x = [this, handle, span](int frame) {
        return handle / 2 + QStyle::sliderPositionFromValue(minimum(), maximum(), frame, span);
    };
    const int start = std::max(0, m_zoom->first - m_in);
    const int end = m_zoom->last < 0 ? maximum() : std::min(maximum(), m_zoom->last - m_in);
    const int baseline = height() - 3;
    QPainter painter(this);
    if (start <= end) {
        painter.setPen(QPen(palette().highlight().color(), 2));
        painter.drawLine(x(start), baseline, x(end), baseline);
    }
    // At most one mark per pixel, even for long, densely tracked clips.
    auto color = palette().windowText().color();
    const bool dense = m_zoom->path.size() > span / 14;
    color.setAlpha(dense ? 130 : 230);
    painter.setPen(QPen(color, dense ? 1 : 2));
    auto it = m_zoom->path.lowerBound(m_in);
    while (it != m_zoom->path.cend() && it.key() <= m_in + maximum()) {
        const int at = x(it.key() - m_in);
        painter.drawLine(at, baseline - 3, at, baseline + 2);
        if (at >= handle / 2 + span) break;
        if (maximum() > span * 2) {
            const int next = QStyle::sliderValueFromPosition(minimum(), maximum(), at - handle / 2 + 1, span);
            it = m_zoom->path.lowerBound(std::max(it.key() + 1, next + m_in));
        } else {
            ++it;
        }
    }
}

void PreviewSlider::seek(QPoint position)
{
    const int handle = handleWidth();
    const int span = std::max(1, width() - handle);
    const int frame = QStyle::sliderValueFromPosition(minimum(), maximum(), position.x() - handle / 2, span);
    if (m_zoom && position.y() >= height() - 9 && !m_zoom->path.isEmpty()) {
        auto point = m_zoom->path.lowerBound(frame + m_in);
        if (point != m_zoom->path.cbegin() &&
            (point == m_zoom->path.cend() || frame + m_in - std::prev(point).key() < point.key() - m_in - frame)) {
            --point;
        }
        const int nearby = point.key() - m_in;
        if (nearby >= minimum() && nearby <= maximum() && std::abs(nearby - frame) <= 5. * maximum() / span) {
            setSliderPosition(nearby);
            return;
        }
    }
    setSliderPosition(frame);
}

void PreviewSlider::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) return QSlider::mousePressEvent(event);
    setSliderDown(true);
    seek(event->position().toPoint());
    event->accept();
}

void PreviewSlider::mouseMoveEvent(QMouseEvent *event)
{
    if (!isSliderDown()) return QSlider::mouseMoveEvent(event);
    seek(event->position().toPoint());
    event->accept();
}

void PreviewSlider::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) return QSlider::mouseReleaseEvent(event);
    setSliderDown(false);
    event->accept();
}

Preview::Preview(QWidget *parent)
    : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMinimumSize(270, 160);
    setAccessibleName(i18n("Clip preview"));
}

void Preview::setImage(const QImage &frame, Mode mode)
{
    if (m_frame.cacheKey() == frame.cacheKey() && m_mode == mode) return;
    m_frame = frame;
    m_mode = mode;
    if (mode != SetFocus) {
        m_dragging = false;
    }
    setCursor(mode == Result ? Qt::ArrowCursor : Qt::CrossCursor);
    update();
}

void Preview::setTarget(const FocusPath &path, QPointF point, QRectF crop, QRectF box)
{
    m_path = path;
    m_point = point;
    m_crop = crop;
    m_box = box;
    update();
}

void Preview::setBackdrop(QColor color)
{
    m_background = color;
    update();
}

QRect Preview::screen() const
{
    const QSize size = m_frame.size().scaled(this->size(), Qt::KeepAspectRatio);
    return QRect((width() - size.width()) / 2, (height() - size.height()) / 2, size.width(), size.height());
}

QPointF Preview::normalized(QPointF pos) const
{
    const auto r = screen();
    return {std::clamp((pos.x() - r.x()) / std::max(1, r.width()), 0., 1.), std::clamp((pos.y() - r.y()) / std::max(1, r.height()), 0., 1.)};
}

void Preview::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.fillRect(rect(), QColor(15, 16, 19));
    if (m_frame.isNull()) {
        painter.setPen(Qt::white);
        painter.drawText(rect(), Qt::AlignCenter, i18n("Loading preview…"));
        return;
    }
    const QRect r = screen();
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    if (m_background.isValid()) {
        painter.fillRect(r, m_background);
    } else {
        checkerboard(painter, r);
    }
    painter.drawImage(r, m_frame);
    if (m_mode != SetFocus) {
        return;
    }
    painter.setClipRect(r);
    auto pixel = [r](QPointF p) { return QPointF(r.left() + p.x() * r.width(), r.top() + p.y() * r.height()); };
    auto rectangle = [&](const QRectF &region) { return QRectF(pixel(region.topLeft()), pixel(region.bottomRight())); };
    const QRectF crop = rectangle(m_crop);
    painter.setClipRegion(QRegion(r).subtracted(crop.toRect()));
    painter.fillRect(r, QColor(0, 0, 0, 88));
    painter.setClipRect(r);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(QColor(255, 255, 255, 210), 1.5));
    painter.drawRect(crop.adjusted(1, 1, -1, -1));
    const QColor accent(52, 227, 217);
    QPolygonF points;
    for (const auto &point : std::as_const(m_path)) {
        points.append(pixel(point));
    }
    painter.setPen(QPen(accent, 1.5));
    painter.drawPolyline(points);
    if (points.size() < 36) {
        painter.setBrush(accent);
        for (const QPointF &point : points) {
            painter.drawEllipse(point, 3, 3);
        }
    }
    const QRectF box = m_dragging ? QRectF(m_start, m_end).normalized() : m_box;
    if (!box.isEmpty()) {
        painter.setPen(QPen(accent, 2, Qt::DashLine));
        painter.setBrush(QColor(52, 227, 217, 25));
        painter.drawRect(rectangle(box));
    }
    const QPointF center = pixel(m_dragging ? box.center() : m_point);
    painter.setPen(QPen(Qt::black, 4));
    painter.setBrush(Qt::NoBrush);
    painter.drawEllipse(center, 8, 8);
    painter.setPen(QPen(accent, 2));
    painter.drawEllipse(center, 8, 8);
    painter.setBrush(accent);
    painter.drawEllipse(center, 2, 2);
}

void Preview::mousePressEvent(QMouseEvent *event)
{
    if (m_frame.isNull() || event->button() != Qt::LeftButton || !screen().contains(event->position().toPoint())) {
        return;
    }
    if (m_mode == PickColor && sampled) {
        sampled(normalized(event->position()));
    } else if (m_mode == SetFocus) {
        m_dragging = true;
        m_start = m_end = normalized(event->position());
        update();
    }
}

void Preview::mouseMoveEvent(QMouseEvent *event)
{
    if (m_dragging) {
        m_end = normalized(event->position());
        update();
    }
}

void Preview::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_dragging && event->button() == Qt::LeftButton) {
        m_dragging = false;
        QRectF box = QRectF(m_start, normalized(event->position())).normalized();
        if (box.width() * screen().width() < 6 || box.height() * screen().height() < 6) {
            const double size = .19 * std::min(screen().width(), screen().height());
            box = QRectF(0, 0, size / screen().width(), size / screen().height());
            box.moveCenter(m_start);
        }
        if (targeted) {
            targeted(box.intersected({0, 0, 1, 1}));
        }
        update();
    }
}
} // namespace ClipTools
