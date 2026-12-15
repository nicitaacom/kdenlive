/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "animationpanel.h"
#include "preview.h"

#include <KLocalizedString>
#include <QAbstractButton>
#include <QButtonGroup>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QScrollArea>
#include <QShortcut>
#include <QTabBar>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>

namespace ClipTools {
namespace {
QString label(Preset preset, int tab)
{
    const bool out = tab == AnimationPanel::Out;
    const bool both = tab == AnimationPanel::Combo;
    switch (preset) {
    case Preset::None: return i18n("None");
    case Preset::Fade: return i18n("Fade");
    case Preset::Pop: return i18n("Pop");
    case Preset::Right: return both ? i18n("Right & back") : out ? i18n("To right") : i18n("From right");
    case Preset::Left: return both ? i18n("Left & back") : out ? i18n("To left") : i18n("From left");
    case Preset::Bottom: return both ? i18n("Up & back") : out ? i18n("To bottom") : i18n("From bottom");
    case Preset::Top: return both ? i18n("Down & back") : out ? i18n("To top") : i18n("From top");
    case Preset::ZoomIn: return both ? i18n("In & out") : out ? i18n("Zoom out") : i18n("Zoom in");
    case Preset::ZoomOut: return both ? i18n("Out & in") : out ? i18n("Zoom in") : i18n("Zoom out");
    case Preset::WhooshRight: return out ? i18n("Whoosh →") : i18n("Whoosh ←");
    case Preset::WhooshLeft: return out ? i18n("Whoosh ←") : i18n("Whoosh →");
    case Preset::Rise: return out ? i18n("Sink") : i18n("Rise");
    case Preset::Bounce: return i18n("Bounce");
    case Preset::Spin: return i18n("Spin");
    case Preset::Swing: return i18n("Swing");
    case Preset::PanLeft: return out ? i18n("Pan right") : i18n("Pan left");
    case Preset::PanRight: return out ? i18n("Pan left") : i18n("Pan right");
    case Preset::PanUp: return out ? i18n("Pan down") : i18n("Pan up");
    case Preset::PanDown: return out ? i18n("Pan up") : i18n("Pan down");
    case Preset::RollRight: return out ? i18n("Rotate left") : i18n("Rotate right");
    case Preset::RollLeft: return out ? i18n("Rotate right") : i18n("Rotate left");
    case Preset::Count: break;
    }
    return {};
}

// One fixed subject makes it easy to compare the motion between tiles.
QImage landscape(bool night = false)
{
    QImage scene(240, 132, QImage::Format_ARGB32_Premultiplied);
    QPainter p(&scene);
    p.setRenderHint(QPainter::Antialiasing);
    QLinearGradient sky(0, 0, 0, 132);
    sky.setColorAt(0, night ? QColor(20, 23, 72) : QColor(91, 61, 138));
    sky.setColorAt(.4, night ? QColor(42, 94, 157) : QColor(245, 112, 101));
    sky.setColorAt(.72, night ? QColor(94, 211, 210) : QColor(255, 192, 106));
    sky.setColorAt(1, night ? QColor(39, 81, 162) : QColor(222, 90, 105));
    p.fillRect(scene.rect(), sky);
    p.setPen(Qt::NoPen);
    p.setBrush(night ? QColor(223, 246, 254) : QColor(255, 239, 172));
    if (night) {
        p.translate(240, 0);
        p.scale(-1, 1);
        for (int i = 1; i < 32; ++i) {
            p.drawEllipse(QPointF((73 * i) % 239, (17 * i) % 52), 1., 1.);
        }
        p.drawEllipse(QPointF(149, 40), 17, 17);
    } else {
        p.drawEllipse(QPointF(150, 65), 25, 25);
    }
    p.setBrush(night ? QColor(51, 92, 127) : QColor(144, 70, 114));
    p.drawPolygon(QPolygonF{{0, 45}, {81, 92}, {123, 80}, {160, 95}, {240, 45}, {240, 97}, {0, 97}});
    p.setBrush(night ? QColor(40, 56, 103) : QColor(81, 54, 100));
    p.drawPolygon(QPolygonF{{0, 37}, {48, 62}, {80, 57}, {132, 97}, {0, 97}});
    p.setBrush(night ? QColor(156, 217, 240) : QColor(252, 206, 132));
    for (int i = 0; i < 6; ++i) {
        p.drawRoundedRect(128 + i * 2 + i % 2 * 6, 99 + i * 6, 46 - i * 5, 3, 1, 1);
    }
    p.setBrush(QColor(37, 32, 63));
    p.drawPolygon(QPolygonF{{0, 77}, {38, 90}, {62, 92}, {134, 132}, {0, 132}});
    p.drawPolygon(QPolygonF{{165, 132}, {195, 91}, {225, 75}, {240, 72}, {240, 132}});
    for (const QPoint &tree : {QPoint(16, 54), QPoint(30, 65), QPoint(49, 56), QPoint(65, 77), QPoint(212, 56), QPoint(226, 31), QPoint(238, 46)}) {
        for (int i = 0; i < 3; ++i) {
            const QPointF top = tree + QPoint(0, 10 * i);
            p.drawPolygon(QPolygonF{top, top + QPointF(-6 - i * 2, 24), top + QPointF(6 + i * 2, 24)});
        }
    }
    p.end();
    return scene;
}

// Show the edges of an object on all four sides. That makes banking and
// small changes of scale legible even in a thumbnail. Camera moves retain
// the full frame.
QImage postcard(const QImage &scene)
{
    QImage image(scene.size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF frame(67, 13, 106, 106);
    QPainterPath border;
    border.addRoundedRect(frame, 21, 21);
    p.setClipPath(border);
    p.drawImage(frame, scene, QRectF(76, 0, 132, 132));
    p.setClipping(false);
    p.setPen(QPen(QColor(255, 227, 201, 205), 2.5));
    p.drawPath(border);
    return image;
}

class PresetTile final : public QAbstractButton
{
public:
    PresetTile(Preset preset, const QImage &scene, const Animation &animation)
        : m_preset(preset)
        , m_scene(scene)
        , m_animation(animation)
    {
        setCheckable(true);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::PointingHandCursor);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_timer.setInterval(33);
        connect(&m_timer, &QTimer::timeout, this, [this] { update(); });
    }

    QSize sizeHint() const override { return {102, fontMetrics().height() + 61}; }

    void setTab(int tab)
    {
        m_tab = tab;
        // The labels are painted here, so keep them separate from button
        // mnemonics inserted automatically by the desktop style.
        m_label = label(m_preset, tab);
        setAccessibleName(m_label);
        setToolTip(m_label);
        update();
    }

protected:
    void enterEvent(QEnterEvent *event) override
    {
        QAbstractButton::enterEvent(event);
        if (m_preset != Preset::None) {
            m_clock.restart();
            m_timer.start();
        }
    }
    void leaveEvent(QEvent *event) override
    {
        QAbstractButton::leaveEvent(event);
        m_timer.stop();
        update();
    }
    void hideEvent(QHideEvent *event) override
    {
        m_timer.stop();
        QAbstractButton::hideEvent(event);
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRect rect = this->rect().adjusted(2, 2, -2, -fontMetrics().height() - 6);
        const QColor accent = palette().highlight().color();
        QPainterPath clip;
        clip.addRoundedRect(rect, 7, 7);
        p.setClipPath(clip);
        if (m_preset == Preset::None) {
            p.fillRect(rect, palette().midlight());
            p.setPen(QPen(palette().buttonText().color(), 2));
            p.drawEllipse(rect.center(), 10, 10);
            p.drawLine(rect.center() + QPoint(-7, -7), rect.center() + QPoint(7, 7));
        } else {
            p.fillRect(rect, QColor(16, 17, 22));
            const bool outgoing = m_tab == AnimationPanel::Out;
            const bool slide = m_preset >= Preset::Right && m_preset <= Preset::Top;
            double progress = isCamera(m_preset) ? .13 : slide ? (outgoing ? .16 : .21) : .32;
            if (m_preset == Preset::ZoomIn || m_preset == Preset::Fade) progress = .18;
            if (m_preset == Preset::WhooshLeft || m_preset == Preset::WhooshRight) progress = .22;
            if (m_preset == Preset::Pop) progress = .405;
            Motion motion{m_preset, progress, 0., outgoing};
            if (m_timer.isActive()) {
                // Use the same turn as the full preview. Keep single-direction
                // samples visible briefly so the end of the move is clear.
                const bool combo = m_tab == AnimationPanel::Combo;
                const int duration = m_tab == AnimationPanel::Out ? m_animation.outMs : m_animation.inMs;
                const int cycle = combo ? 2 * std::clamp(duration, 350, 800) : duration + 500;
                const Animation sample{m_tab == AnimationPanel::Out ? Preset::None : m_preset, m_tab == AnimationPanel::In ? Preset::None : m_preset,
                                       duration, duration, m_animation.ease, combo ? AnimationTiming::FitClip : AnimationTiming::Separate};
                motion = motionAt(sample, int(m_clock.elapsed() % cycle), cycle + 1, 1000.);
                motion.step *= m_timer.interval();
                if (combo) motion.comboSeconds = 2. * duration / 1000.;
            }
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            const auto frame = animate(m_scene, motion, m_animation.ease);
            const auto size = frame.size().scaled(rect.size(), Qt::KeepAspectRatioByExpanding);
            QRect target(QPoint(), size);
            target.moveCenter(rect.center());
            p.drawImage(target, frame);
        }
        p.setClipping(false);
        if (isChecked() || underMouse() || hasFocus()) {
            p.setPen(QPen(isChecked() || hasFocus() ? accent : palette().windowText().color(), isChecked() ? 3 : 1.5));
            p.drawPath(clip);
        }
        const QRect textRect(0, rect.bottom() + 4, width(), fontMetrics().height());
        p.setPen(palette().windowText().color());
        p.drawText(textRect, Qt::AlignCenter, fontMetrics().elidedText(m_label, Qt::ElideRight, width() - 2));
    }

private:
    Preset m_preset;
    QString m_label;
    QImage m_scene;
    const Animation &m_animation;
    QElapsedTimer m_clock;
    QTimer m_timer;
    int m_tab{0};
};
} // namespace

QImage cameraPreview(Preset preset, double time)
{
    static const auto day = landscape();
    static const auto night = landscape(true);
    const bool spin = preset == Preset::RollLeft || preset == Preset::RollRight;
    const bool vertical = preset == Preset::PanUp || preset == Preset::PanDown;
    const double cut = spin ? 8. / 27. : vertical ? 7. / 34. : 8. / 33.;
    return time < cut ? cameraImage(day, preset, (cut - time) / cut, CameraMode::Outgoing)
                      : cameraImage(night, preset, (time - cut) / (1. - cut), CameraMode::Incoming);
}

AnimationPanel::AnimationPanel(Animation &animation, int length, double fps, int initialTab)
    : m_animation(animation)
    , m_length(length)
    , m_fps(fps)
    , m_tabs(new QTabBar)
    , m_tiles(new QButtonGroup(this))
    , m_library(new QScrollArea)
    , m_easing(new QComboBox)
    , m_summary(new QLabel)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    m_tabs->setObjectName(QStringLiteral("animationTabs"));
    m_tabs->setExpanding(true);
    m_tabs->addTab(i18nc("clip entrance", "In"));
    m_tabs->addTab(i18nc("clip exit", "Out"));
    m_tabs->addTab(i18nc("clip entrance and reversed exit", "Combo"));
    m_tabs->setTabToolTip(Combo, i18n("Enter and immediately return to the starting side"));
    layout->addWidget(m_tabs);
    for (int tab = In; tab <= Combo; ++tab) {
        auto *key = new QShortcut(QKeySequence(Qt::ALT | Qt::Key(Qt::Key_1 + tab)), this);
        connect(key, &QShortcut::activated, this, [this, tab] { m_tabs->setCurrentIndex(tab); });
    }
    m_library->setFrameShape(QFrame::NoFrame);
    m_library->setWidgetResizable(true);
    m_library->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_library->setMinimumHeight(174);
    auto *tiles = new QWidget;
    auto *grid = new QGridLayout(tiles);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setSpacing(4);
    grid->setAlignment(Qt::AlignTop);
    const auto scene = landscape();
    const auto card = postcard(scene);
    for (int id = 0; id < int(Preset::Count); ++id) {
        auto *tile = new PresetTile(Preset(id), isCamera(Preset(id)) ? scene : card, m_animation);
        tile->setObjectName(QStringLiteral("preset_%1").arg(id));
        if (id == int(Preset::PanLeft)) {
            auto *heading = new QLabel(i18n("Camera moves"));
            auto font = heading->font();
            font.setBold(true);
            heading->setFont(font);
            grid->addWidget(heading, id / 3, 0, 1, 3);
        }
        grid->addWidget(tile, id / 3 + int(isCamera(Preset(id))), id % 3);
        m_tiles->addButton(tile, id);
    }
    m_library->setWidget(tiles);
    layout->addWidget(m_library, 1);
    m_summary->setWordWrap(true);
    layout->addWidget(m_summary);
    m_duration = addSlider(layout, i18n("&Duration"), m_ms, 0, 5000, 50, 1000, i18n(" s"), [this] {
        if (m_updating) return;
        if (m_ms > 0 && m_ms < 40) {
            m_duration->setValue(.04);
            return;
        }
        if (currentTab() != Combo || m_animation.effectiveTiming() != AnimationTiming::Separate) applyTiming();
    });
    auto *easeRow = new QHBoxLayout;
    easeRow->addWidget(new QLabel(i18n("Easing")));
    m_easing->addItems({i18n("Natural"), i18n("Smooth"), i18n("Linear")});
    m_easing->setToolTip(i18n("Natural uses the preset's timing. Smooth eases both ends. Linear gives slides and zooms a constant speed."));
    m_easing->setCurrentIndex(int(animation.ease));
    easeRow->addWidget(m_easing, 1);
    layout->addLayout(easeRow);
    if (initialTab >= In && initialTab <= Combo) {
        m_tabs->setCurrentIndex(initialTab);
    } else if (animation.effectiveTiming() != AnimationTiming::Separate) {
        m_tabs->setCurrentIndex(Combo);
    } else if (animation.in == Preset::None && animation.out != Preset::None) {
        m_tabs->setCurrentIndex(Out);
    }
    connect(m_easing, &QComboBox::activated, this, [this](int index) {
        m_animation.ease = Ease(index);
        for (auto *button : m_tiles->buttons()) {
            button->update();
        }
        if (preview) preview(Tab(m_tabs->currentIndex()));
    });
    connect(m_tabs, &QTabBar::currentChanged, this, &AnimationPanel::showTab);
    connect(m_tiles, &QButtonGroup::idClicked, this, [this](int id) {
        const int tab = m_tabs->currentIndex();
        if (tab != Out) m_animation.in = Preset(id);
        if (tab != In) m_animation.out = Preset(id);
        applyTiming();
    });
    showTab();
}

AnimationPanel::Tab AnimationPanel::currentTab() const
{
    return Tab(m_tabs->currentIndex());
}

void AnimationPanel::reset()
{
    m_animation = Animation{};
    m_animation.in = Preset::None;
    m_easing->setCurrentIndex(int(m_animation.ease));
    showTab();
}

void AnimationPanel::showTab()
{
    m_updating = true;
    const int tab = m_tabs->currentIndex();
    const bool paired = m_animation.effectiveTiming() != AnimationTiming::Separate;
    const bool empty = m_animation.in == Preset::None && m_animation.out == Preset::None;
    const bool noMatch = tab == Combo && !empty && (!paired || m_animation.in != m_animation.out);
    const int selected = noMatch ? -1 : int(tab == Out ? m_animation.out : m_animation.in);
    m_tiles->setExclusive(false);
    for (auto *button : m_tiles->buttons()) {
        static_cast<PresetTile *>(button)->setTab(tab);
        button->setChecked(m_tiles->id(button) == selected);
    }
    m_tiles->setExclusive(true);
    if (auto *button = m_tiles->checkedButton()) {
        QTimer::singleShot(0, button, [this, button] { m_library->ensureWidgetVisible(button, 0, 6); });
    }
    m_duration->setMinimum(tab == Combo ? 0. : .04);
    m_duration->setSpecialValueText(tab == Combo ? i18n("Fit clip") : QString());
    m_duration->setToolTip(tab == Combo ? i18n("Enter seconds per direction (Alt+D). The object stays hidden after it exits. Set to zero to fit the whole clip.")
                                        : i18n("Set the duration in seconds (Alt+D)."));
    m_ms = tab == Out ? m_animation.outMs : m_animation.inMs;
    if (tab == Combo && m_animation.effectiveTiming() != AnimationTiming::PerSide) m_ms = 0;
    m_duration->setValue(m_ms / 1000.);
    updateSummary();
    m_updating = false;
}

void AnimationPanel::applyTiming()
{
    const auto tab = currentTab();
    if (tab == Combo) {
        m_animation.timing = m_ms == 0 ? AnimationTiming::FitClip : AnimationTiming::PerSide;
        const int halfClip = std::clamp(qRound(500. * (m_length - 1) / m_fps), 40, 5000);
        m_animation.inMs = m_animation.outMs = m_ms > 0 ? m_ms : halfClip;
    } else {
        m_animation.timing = AnimationTiming::Separate;
        if (tab == In) m_animation.inMs = m_ms;
        else m_animation.outMs = m_ms;
    }
    updateSummary();
    if (preview) preview(tab);
}

void AnimationPanel::updateSummary()
{
    auto text = i18n("In · %1     Out · %2", label(m_animation.in, In), label(m_animation.out, Out));
    if (currentTab() == Combo) {
        text += QLatin1Char('\n');
        if (m_animation.effectiveTiming() == AnimationTiming::Separate) {
            text += i18n("Choose a preset to move in and back.");
        } else {
            const auto range = motionRange(m_animation, m_length, m_fps);
            const auto turn = locale().toString(range.inEnd / m_fps, 'f', 2);
            if (range.outEnd < m_length - 1) {
                text += i18n("Turns at %1 s · Exits at %2 s", turn, locale().toString(range.outEnd / m_fps, 'f', 2));
            } else {
                text += i18n("Turns at %1 s · No pause", turn);
            }
        }
    }
    m_summary->setText(text);
}
} // namespace ClipTools
