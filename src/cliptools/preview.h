/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#pragma once

#include "clipadjustments.h"
#include <QSlider>
#include <QWidget>
#include <functional>
#include <memory>

class QVBoxLayout;
class QDoubleSpinBox;
class TimelineItemModel;
namespace Mlt {
class Producer;
}

namespace ClipTools {

std::shared_ptr<Mlt::Producer> previewSource(const std::shared_ptr<TimelineItemModel> &timeline, int clipId, const QString &excludeEffect);
QImage frameAt(const std::shared_ptr<Mlt::Producer> &producer, int position, QSize size);
QSize previewSize(QSize project, int resolution);
void checkerboard(QPainter &painter, QRect rect, int tile = 12);
QDoubleSpinBox *addSlider(QVBoxLayout *layout, const QString &label, int &value, int min, int max, int step, int divisor, const QString &suffix,
                          const std::function<void()> &changed);

/** A click anywhere on the rail seeks directly to that frame. */
class PreviewSlider final : public QSlider
{
public:
    explicit PreviewSlider(const Zoom *zoom = nullptr, int clipIn = 0);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    int handleWidth() const;
    void seek(QPoint position);
    const Zoom *const m_zoom;
    const int m_in;
};

class Preview : public QWidget
{
public:
    explicit Preview(QWidget *parent = nullptr);
    enum Mode { Result, PickColor, SetFocus };
    void setImage(const QImage &frame, Mode mode = Result);
    void setTarget(const FocusPath &path, QPointF point, QRectF crop, QRectF box);
    void setBackdrop(QColor color);
    std::function<void(QPointF)> sampled;
    std::function<void(QRectF)> targeted;

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    QRect screen() const;
    QPointF normalized(QPointF pos) const;
    QImage m_frame;
    QColor m_background;
    Mode m_mode{Result};
    bool m_dragging{false};
    QPointF m_start, m_end, m_point;
    QRectF m_crop, m_box;
    FocusPath m_path;
};
} // namespace ClipTools
