/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#pragma once

#include "animationpanel.h"
#include "clipparameters.h"
#include <QDialog>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QTimer>
#include <atomic>
#include <memory>

class EffectItemModel;
class TimelineWidget;
class QDialogButtonBox;
class QLabel;
class QSlider;
class QToolButton;
class QTabBar;
class QVBoxLayout;

namespace Mlt {
class Producer;
}

namespace ClipTools {
class Preview;

class ClipEditor final : public QDialog
{
public:
    ClipEditor(TimelineWidget *timeline, int clipId, const QString &assetId, int animationTab);
    ~ClipEditor() override;

private:
    struct TrackResult {
        FocusPath path;
        QString message;
    };
    void buildUi(int animationTab);
    void buildScreen(QVBoxLayout *panel);
    void buildZoom(QVBoxLayout *panel);
    void trackForward();
    void updateZoom();
    void apply();
    void requestFrame();
    void refresh();
    void previewPhase(AnimationPanel::Tab tab);
    void play(int first, int last);
    void stop();
    void togglePlayback();
    QString timecode(int frame) const;

    TimelineWidget *const m_timeline;
    const int m_clipId;
    const QString m_id;
    const int m_in;
    const int m_length;
    const double m_fps;
    const QSize m_size;
    std::shared_ptr<EffectItemModel> m_effect;
    std::shared_ptr<EffectItemModel> m_before;
    QString m_previewBoundary;
    std::shared_ptr<Mlt::Producer> m_source;
    bool m_reusableStill{false};
    Animation m_animation;
    Zoom m_zoom;
    Key m_key;
    Preview *m_preview;
    QTabBar *m_view;
    QLabel *m_clock;
    QLabel *m_hint;
    QToolButton *m_play;
    QSlider *m_seek;
    QWidget *m_panel;
    QDialogButtonBox *m_buttons;
    std::function<void()> m_reset;
    std::function<void()> m_zoomControls;
    QRectF m_box;
    bool m_picking{false};
    int m_shown{-1};
    int m_requested{-1};
    QImage m_frame;
    QFutureWatcher<QImage> m_decoder;
    QTimer m_timer;
    double m_playRate{1.};
    QElapsedTimer m_elapsed;
    int m_playStart{0}, m_playEnd{0};
    QFutureWatcher<TrackResult> m_tracking;
    std::shared_ptr<std::atomic_bool> m_cancel;
};
} // namespace ClipTools
