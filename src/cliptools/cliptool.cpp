/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "cliptool.h"
#include "clipeditor.h"
#include "bin/projectclip.h"
#include "bin/projectitemmodel.h"
#include "core.h"
#include "effects/effectsrepository.hpp"
#include "effects/effectstack/model/effectitemmodel.hpp"
#include "effects/effectstack/model/effectstackmodel.hpp"
#include "mainwindow.h"
#include "monitor/monitormanager.h"
#include "preview.h"
#include "timeline2/view/timelinewidget.h"

#include <KLocalizedString>
#include <KMessageBox>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSlider>
#include <QStyle>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

namespace ClipTools {
namespace {
bool videoClip(const std::shared_ptr<TimelineItemModel> &model, int id)
{
    return model->isClip(id) && model->getClipTrackId(id) >= 0 && !model->isAudioTrack(model->getClipTrackId(id))
           && model->getClipState(id).first == PlaylistState::VideoOnly;
}

bool reusableStill(const std::shared_ptr<TimelineItemModel> &model, int clipId, Mlt::Producer &source)
{
    const auto bin = pCore->projectItemModel()->getClipByBinID(model->getClipBinId(clipId));
    if (!bin || (bin->clipType() != ClipType::Image && bin->clipType() != ClipType::Color)) return false;
    const QByteArray service(source.get("mlt_service"));
    if (service != "color" && service != "qimage" && service != "pixbuf") return false;
    // An earlier effect can animate a still. Only MLT's format converters
    // and effects disabled on this private preview producer are safe to skip.
    for (int i = 0; i < source.filter_count(); ++i) {
        std::unique_ptr<Mlt::Filter> filter(source.filter(i));
        if (filter && !filter->get_int("disable") && !filter->get_int("_loader")) return false;
    }
    return true;
}

std::shared_ptr<EffectItemModel> findEffect(TimelineWidget *timeline, int id, const QString &asset)
{
    const auto stack = timeline->model()->getClipEffectStack(id);
    for (int i = 0; i < stack->rowCount(); ++i) {
        const auto item = std::dynamic_pointer_cast<EffectItemModel>(stack->getEffectStackRow(i));
        if (item && item->getAssetId() == asset) {
            return item;
        }
    }
    return {};
}

// Sample the background before cropping it, and track the subject before its
// entrance moves it off screen. Respect an existing effect's user-chosen row.
std::shared_ptr<EffectItemModel> insertBefore(TimelineWidget *timeline, int id, const QString &asset)
{
    if (asset == AnimationId) return {};
    auto animation = findEffect(timeline, id, AnimationId);
    if (asset == ScreenId) {
        auto zoom = findEffect(timeline, id, ZoomId);
        if (zoom && (!animation || zoom->row() < animation->row())) return zoom;
    }
    return animation;
}

void refreshClip(const ObjectId &owner)
{
    pCore->invalidateItem(owner);
    pCore->refreshProjectItem(owner);
    QTimer::singleShot(0, pCore->window(), [owner] {
        if (pCore->currentTimelineId() == owner.uuid && pCore->window()->getCurrentTimeline()) {
            pCore->monitorManager()->refreshTimelineAfterEffect(pCore->getMonitorPosition());
        }
    });
}
} // namespace

void openEditor(TimelineWidget *timeline, const QString &assetId, int clipId, int animationTab)
{
    if (!timeline || !timeline->model()) {
        return;
    }
    const auto model = timeline->model();
    if (clipId < 0) {
        clipId = timeline->controller()->getMainSelectedClip();
        if (!videoClip(model, clipId)) {
            // Clicking a linked audio/video pair can make its audio part primary.
            for (int id : model->getCurrentSelection()) {
                if (videoClip(model, id)) {
                    clipId = id;
                    break;
                }
            }
        }
    }
    if (!videoClip(model, clipId)) {
        pCore->displayMessage(i18n("Select a video, image or title on the timeline."), InformationMessage, 3500);
        return;
    }
    if (model->trackIsLocked(model->getClipTrackId(clipId))) {
        pCore->displayMessage(i18n("Unlock the video track to edit this clip."), InformationMessage, 3500);
        return;
    }
    if (assetId == TransformId) {
        timeline->controller()->addEffectToClip(assetId, clipId);
        return;
    }
    if (!EffectsRepository::get()->exists(assetId)) {
        KMessageBox::error(timeline, i18n("The clip effect is unavailable. Check that the Kdenlive native effects and data are installed together."));
        return;
    }
    pCore->monitorManager()->pauseActiveMonitor();
    ClipEditor dialog(timeline, clipId, assetId, animationTab);
    dialog.exec();
}

ClipEditor::ClipEditor(TimelineWidget *timeline, int clipId, const QString &assetId, int animationTab)
    : QDialog(timeline->window())
    , m_timeline(timeline)
    , m_clipId(clipId)
    , m_id(assetId)
    , m_in(timeline->model()->getClipIn(clipId))
    , m_length(timeline->model()->getClipPlaytime(clipId))
    , m_fps(pCore->getCurrentFps())
    , m_size(previewSize(pCore->getCurrentFrameDisplaySize(), 800))
    , m_effect(findEffect(timeline, clipId, assetId))
    , m_before(m_effect ? nullptr : insertBefore(timeline, clipId, assetId))
    , m_previewBoundary(m_before ? m_before->getAssetId() : assetId)
    , m_source(previewSource(timeline->model(), clipId, m_previewBoundary))
{
    m_animation.in = Preset::None;
    if (m_effect) {
        auto &filter = m_effect->filter();
        filter.lock();
        if (m_id == AnimationId) m_animation = readAnimation(filter.get_properties());
        if (m_id == ZoomId) m_zoom = readZoom(filter.get_properties());
        if (m_id == ScreenId) m_key = readKey(filter.get_properties());
        filter.unlock();
    }
    buildUi(animationTab);
    if (!m_source || m_length < 1) {
        m_hint->setText(i18n("Cannot preview the selected media. Check the source file."));
        m_buttons->button(QDialogButtonBox::Ok)->setEnabled(false);
        m_panel->setEnabled(false);
        return;
    }
    m_reusableStill = reusableStill(timeline->model(), clipId, *m_source);
    connect(&m_decoder, &QFutureWatcher<QImage>::finished, this, [this] {
        m_frame = m_decoder.result();
        m_shown = std::exchange(m_requested, -1);
        if (m_frame.isNull()) {
            stop();
            m_hint->setText(i18n("Could not read this frame. Try another point in the clip."));
        } else if (m_reusableStill) {
            // Convert an unchanged still once, then use the latest seek position
            // even if playback advanced while the initial image was loading.
            m_frame.convertTo(m_id == ScreenId ? QImage::Format_RGBA8888 : QImage::Format_ARGB32_Premultiplied);
            m_shown = m_seek->value();
        }
        refresh();
        if (m_shown != m_seek->value()) {
            requestFrame();
        }
    });
    connect(m_view, &QTabBar::currentChanged, this, [this] {
        if (m_view->currentIndex() > 0) {
            stop();
        }
        refresh();
    });
    const int position = pCore->getMonitorPosition() - timeline->model()->getClipPosition(clipId);
    m_seek->setValue(position >= 0 && position < m_length ? position : 0);
    connect(m_seek, &QSlider::valueChanged, this, &ClipEditor::requestFrame);
    requestFrame();
}

ClipEditor::~ClipEditor()
{
    if (m_cancel) m_cancel->store(true);
    m_tracking.waitForFinished();
    m_decoder.waitForFinished();
}

void ClipEditor::buildUi(int animationTab)
{
    const QString title = EffectsRepository::get()->getName(m_id);
    setWindowTitle(title);
    setObjectName(m_id + QStringLiteral("_editor"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 12, 16, 12);
    layout->setSpacing(12);
    auto *columns = new QHBoxLayout;
    columns->setSpacing(16);
    layout->addLayout(columns, 1);
    auto *left = new QVBoxLayout;
    columns->addLayout(left, 1);
    auto *header = new QHBoxLayout;
    auto *name = new QLabel;
    name->setTextFormat(Qt::PlainText);
    const QString clipName = m_timeline->model()->getClipName(m_clipId);
    name->setText(name->fontMetrics().elidedText(clipName, Qt::ElideMiddle, 220));
    name->setToolTip(clipName);
    name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    header->addWidget(name, 1);
    m_view = new QTabBar;
    m_view->setObjectName(QStringLiteral("previewMode"));
    m_view->addTab(i18n("Preview"));
    if (m_id == ZoomId) {
        m_view->addTab(i18n("Set focus"));
        m_view->setCurrentIndex(1);
    } else {
        m_view->addTab(i18n("Original"));
        if (m_id == ScreenId) m_view->addTab(i18n("Matte"));
    }
    header->addWidget(m_view);
    left->addLayout(header);
    m_preview = new Preview;
    left->addWidget(m_preview, 1);
    m_seek = new PreviewSlider(m_id == ZoomId ? &m_zoom : nullptr, m_in);
    m_seek->setObjectName(QStringLiteral("previewPosition"));
    m_seek->setAccessibleName(i18n("Scrub clip"));
    m_seek->setRange(0, std::max(0, m_length - 1));
    m_seek->setPageStep(qRound(m_fps));
    left->addWidget(m_seek);
    connect(m_seek, &QSlider::sliderPressed, this, &ClipEditor::stop);
    auto *transport = new QHBoxLayout;
    auto addButton = [&](const QString &icon, const QString &text) {
        auto *button = new QToolButton;
        button->setIcon(QIcon::fromTheme(icon));
        button->setToolTip(text);
        button->setAccessibleName(text);
        button->setAutoRaise(true);
        transport->addWidget(button);
        return button;
    };
    auto *first = addButton(QStringLiteral("media-skip-backward"), i18n("Go to start"));
    auto *back = addButton(QStringLiteral("media-seek-backward"), i18n("Previous frame"));
    m_play = addButton(QStringLiteral("media-playback-start"), i18n("Play or pause (Space)"));
    auto *forward = addButton(QStringLiteral("media-seek-forward"), i18n("Next frame"));
    auto *end = addButton(QStringLiteral("media-skip-forward"), i18n("Go to end"));
    transport->addStretch();
    m_clock = new QLabel;
    m_clock->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    transport->addWidget(m_clock);
    left->addLayout(transport);
    m_hint = new QLabel;
    m_hint->setWordWrap(true);
    m_hint->setMinimumHeight(m_hint->fontMetrics().height() * 2 + 4);
    left->addWidget(m_hint);
    connect(first, &QToolButton::clicked, this, [this] { stop(); m_seek->setValue(0); });
    connect(back, &QToolButton::clicked, this, [this] { stop(); m_seek->setValue(m_seek->value() - 1); });
    connect(forward, &QToolButton::clicked, this, [this] { stop(); m_seek->setValue(m_seek->value() + 1); });
    connect(end, &QToolButton::clicked, this, [this] { stop(); m_seek->setValue(m_length - 1); });
    connect(m_play, &QToolButton::clicked, this, &ClipEditor::togglePlayback);
    new QShortcut(QKeySequence(Qt::Key_Space), this, [this] { togglePlayback(); });
    m_timer.setTimerType(Qt::PreciseTimer);
    m_timer.setInterval(int(1000. / std::clamp(m_fps, 1., 60.)));
    connect(&m_timer, &QTimer::timeout, this, [this] {
        const int position = m_playStart + qRound(m_elapsed.elapsed() * m_fps * m_playRate / 1000.);
        m_seek->setValue(std::min(m_playEnd, position));
        if (position >= m_playEnd) stop();
    });

    auto *scroll = new QScrollArea;
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_panel = new QWidget;
    auto *panel = new QVBoxLayout(m_panel);
    panel->setContentsMargins(2, 0, 8, 0);
    panel->setSpacing(8);
    auto *heading = new QLabel(title);
    QFont font = heading->font();
    font.setBold(true);
    font.setPointSizeF(font.pointSizeF() * 1.18);
    heading->setFont(font);
    panel->addWidget(heading);
    scroll->setWidget(m_panel);
    columns->addWidget(scroll);
    m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Reset);
    auto *applyButton = m_buttons->button(QDialogButtonBox::Ok);
    applyButton->setText(i18nc("@action:button", "Apply  (Ctrl+Enter)"));
    applyButton->setToolTip(i18n("Apply (Ctrl+Enter)"));
    applyButton->setDefault(true);
    layout->addWidget(m_buttons);

    if (m_id == AnimationId) {
        auto *library = new AnimationPanel(m_animation, m_length, m_fps, animationTab);
        panel->addWidget(library);
        m_hint->setText(i18n("Preview the selected motion with R. Use ½× to check the timing. Preview speed does not affect the clip."));
        auto *replay = new QToolButton;
        replay->setIcon(QIcon::fromTheme(QStringLiteral("media-playlist-repeat")));
        replay->setText(i18n("Replay"));
        replay->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        replay->setToolTip(i18n("Replay the selected motion (R)"));
        replay->setAutoRaise(true);
        auto *slow = new QToolButton;
        slow->setText(QStringLiteral("½×"));
        slow->setAccessibleName(i18n("Half-speed preview"));
        slow->setToolTip(i18n("Preview at half speed"));
        slow->setCheckable(true);
        slow->setAutoRaise(true);
        transport->insertWidget(5, replay);
        transport->insertWidget(6, slow);
        connect(replay, &QToolButton::clicked, this, [this, library] { previewPhase(library->currentTab()); });
        new QShortcut(QKeySequence(Qt::Key_R), this, [replay] { replay->click(); });
        connect(slow, &QToolButton::toggled, this, [this, library](bool checked) {
            m_playRate = checked ? .5 : 1.;
            m_timer.setInterval(int(1000. / std::clamp(m_fps * m_playRate, 1., 60.)));
            previewPhase(library->currentTab());
        });
        library->preview = [this](AnimationPanel::Tab tab) { previewPhase(tab); };
        m_reset = [library] { library->reset(); };
    } else if (m_id == ZoomId) {
        buildZoom(panel);
    } else {
        buildScreen(panel);
    }
    // Reserve room for the vertical scrollbar even at a short window height.
    const int panelWidth = panel->minimumSize().width() + style()->pixelMetric(QStyle::PM_ScrollBarExtent);
    scroll->setFixedWidth(std::max({360, fontMetrics().horizontalAdvance(QStringLiteral("From bottom")) * 3 + 80, panelWidth}));
    connect(m_buttons->button(QDialogButtonBox::Reset), &QPushButton::clicked, this, [this] {
        stop();
        m_reset();
        refresh();
    });
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_buttons, &QDialogButtonBox::accepted, this, &ClipEditor::apply);
    const QSize available = screen()->availableGeometry().size() - QSize(40, 70);
    resize(QSize(1100, m_id == AnimationId ? 740 : 640).boundedTo(available));
}

QString ClipEditor::timecode(int frame) const
{
    return m_timeline->controller()->timecode(frame);
}

void ClipEditor::requestFrame()
{
    const int position = m_seek->value();
    m_clock->setText(i18n("%1 / %2", timecode(position), timecode(m_length - 1)));
    if (m_id == ZoomId) updateZoom();
    if (position == m_shown || m_requested != -1) return;
    if (m_reusableStill && !m_frame.isNull()) {
        m_shown = position;
        if (m_id != ScreenId) refresh();
        return;
    }
    m_requested = position;
    m_decoder.setFuture(QtConcurrent::run(frameAt, m_source, position, m_size));
}

void ClipEditor::refresh()
{
    if (m_frame.isNull()) return;
    const int view = m_view->currentIndex();
    if (m_id == ZoomId && view == 1) {
        const int frame = m_in + m_shown;
        const QPointF target = focusAt(m_zoom.path, frame);
        Zoom targetZoom = m_zoom;
        targetZoom.first = targetZoom.last = -1;
        targetZoom.inMs = targetZoom.outMs = 0;
        m_preview->setTarget(m_zoom.path, target, targetZoom.crop(frame, m_in, m_length, m_fps), m_box);
        m_preview->setImage(m_frame, Preview::SetFocus);
    } else if (m_id == ScreenId && m_picking) {
        m_preview->setImage(m_frame, Preview::PickColor);
    } else if (view == 1) {
        m_preview->setImage(m_frame);
    } else if (m_id == AnimationId) {
        m_preview->setImage(animate(m_frame, motionAt(m_animation, m_shown, m_length, m_fps), m_animation.ease));
    } else if (m_id == ZoomId) {
        m_preview->setImage(zoomImage(m_frame, m_zoom.crop(m_in + m_shown, m_in, m_length, m_fps)));
    } else {
        m_preview->setImage(keyImage(m_frame, m_key, view == 2));
    }
}

void ClipEditor::previewPhase(AnimationPanel::Tab tab)
{
    if (m_animation.in == Preset::None && m_animation.out == Preset::None) {
        stop();
        refresh();
        return;
    }
    const auto range = motionRange(m_animation, m_length, m_fps);
    const int padding = m_animation.effectiveTiming() == AnimationTiming::Separate ? qRound(.45 * m_fps) : 0;
    if (tab == AnimationPanel::In) {
        play(0, std::min(range.outEnd, range.inEnd + padding));
    } else if (tab == AnimationPanel::Out) {
        play(std::max(0, range.outStart - padding), range.outEnd);
    } else {
        play(0, range.outEnd);
    }
}

void ClipEditor::play(int first, int last)
{
    if (!m_source || m_tracking.isRunning()) return;
    if (m_id != ScreenId || m_view->currentIndex() != 2) {
        const QSignalBlocker blocker(m_view);
        m_view->setCurrentIndex(0);
    }
    m_playStart = first;
    m_playEnd = last;
    // A changed seek position already triggers rendering. A stationary frame
    // still needs to show a newly selected preset or preview mode.
    const bool redraw = m_shown == first || (m_reusableStill && m_id == ScreenId);
    m_seek->setValue(first);
    if (redraw) refresh();
    m_elapsed.restart();
    m_timer.start();
    m_play->setIcon(QIcon::fromTheme(QStringLiteral("media-playback-pause")));
}

void ClipEditor::stop()
{
    m_timer.stop();
    m_play->setIcon(QIcon::fromTheme(QStringLiteral("media-playback-start")));
}

void ClipEditor::togglePlayback()
{
    if (m_timer.isActive()) {
        stop();
    } else {
        const int last = m_id == AnimationId ? motionRange(m_animation, m_length, m_fps).outEnd : m_length - 1;
        play(m_seek->value() < last ? m_seek->value() : 0, last);
    }
}
void ClipEditor::apply()
{
    stop();
    auto model = m_timeline->model();
    if (!videoClip(model, m_clipId) || model->trackIsLocked(model->getClipTrackId(m_clipId)) || m_tracking.isRunning()) {
        return;
    }
    const auto stack = model->getClipEffectStack(m_clipId);
    const bool clear = m_id == AnimationId && m_animation.in == Preset::None && m_animation.out == Preset::None;
    if (clear && !m_effect) {
        accept();
        return;
    }
    const bool creating = !m_effect;
    Fun undo = [] { return true; }, redo = [] { return true; };
    if (clear) {
        QString removed;
        stack->removeEffectWithUndo(m_effect, removed, undo, redo);
        if (removed.isEmpty()) return;
    } else {
        const auto values = m_id == AnimationId ? parameters(m_animation) : m_id == ZoomId ? parameters(m_zoom) : parameters(m_key);
        if (creating) {
            if (!stack->appendEffectWithUndo(m_id, undo, redo).first) {
                m_hint->setText(i18n("Could not add this effect to the selected clip."));
                return;
            }
            m_effect = findEffect(m_timeline, m_clipId, m_id);
            if (!m_effect || (m_before && !stack->moveEffectWithUndo(m_before->row(), m_effect, undo, redo))) {
                undo();
                m_effect.reset();
                m_hint->setText(i18n("Could not place this effect on the selected clip."));
                return;
            }
        }
        paramVector previous, updated;
        for (auto it = values.cbegin(); it != values.cend(); ++it) {
            const QString old = QString::fromUtf8(m_effect->filter().get(it.key().toUtf8().constData()));
            if (old != it.value()) {
                previous.append({it.key(), old});
                updated.append({it.key(), it.value()});
            }
        }
        const bool enabled = m_effect->isAssetEnabled();
        if (!creating && updated.isEmpty() && enabled) {
            accept();
            return;
        }
        auto set = [effect = m_effect](const paramVector &params, bool enable) {
            effect->setParameters(params, false);
            if (effect->isAssetEnabled() != enable) effect->setAssetEnabled(enable);
            if (params.isEmpty()) Q_EMIT effect->modelChanged();
            return true;
        };
        // A newly added row is retained by the stack's undo command, including
        // its values. Editing an existing row only changes those values.
        if (!creating) {
            undo = [set, previous, enabled] { return set(previous, enabled); };
            redo = [set, updated] { return set(updated, true); };
        }
        set(updated, true);
        stack->setActiveEffect(m_effect->row());
    }

    const auto owner = m_effect->getOwnerId();
    auto refreshAfter = [owner](const Fun &operation) {
        return [operation, owner] {
            if (!operation()) return false;
            refreshClip(owner);
            return true;
        };
    };
    const QString name = EffectsRepository::get()->getName(m_id);
    pCore->pushUndo(refreshAfter(undo), refreshAfter(redo), clear ? i18n("Remove %1", name) : creating ? i18n("Add %1", name) : i18n("Edit %1", name));
    refreshClip(owner);
    if (!clear) {
        m_timeline->controller()->showAsset(m_clipId);
        pCore->window()->raiseEffectStack();
    }
    accept();
}
} // namespace ClipTools
