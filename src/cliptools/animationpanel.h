/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#pragma once

#include "clipadjustments.h"
#include <QWidget>
#include <functional>

class QButtonGroup;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QScrollArea;
class QTabBar;

namespace ClipTools {
QImage cameraPreview(Preset preset, double time);

class AnimationPanel : public QWidget
{
public:
    enum Tab { In, Out, Combo };
    AnimationPanel(Animation &animation, int length, double fps, int initialTab = -1);
    Tab currentTab() const;
    void reset();
    std::function<void(Tab)> preview;

private:
    void showTab();
    void applyTiming();
    void updateSummary();
    Animation &m_animation;
    const int m_length;
    const double m_fps;
    QTabBar *m_tabs;
    QButtonGroup *m_tiles;
    QScrollArea *m_library;
    QDoubleSpinBox *m_duration;
    QComboBox *m_easing;
    QLabel *m_summary;
    int m_ms{500};
    bool m_updating{false};
};
} // namespace ClipTools
