/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "transitionduration.h"
#include "core.h"
#include "doc/docundostack.hpp"
#include "doc/kdenlivedoc.h"
#include "effects/effectstack/model/effectitemmodel.hpp"
#include "effects/effectstack/model/effectstackmodel.hpp"
#include "timeline2/model/timelineitemmodel.hpp"

#include <KLocalizedString>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <algorithm>

namespace ClipTools {
namespace {
using Timeline = std::shared_ptr<TimelineItemModel>;
using Camera = std::shared_ptr<EffectItemModel>;

bool outgoing(const Camera &camera)
{
    return qstrcmp(camera->filter().get("native_event_role"), "outgoing") == 0;
}

int span(const Timeline &timeline, const Camera &camera)
{
    const int length = timeline->getClipPlaytime(camera->getOwnerId().itemId);
    const int frames = camera->filter().get_int("native_event_frames");
    return frames > 0 ? std::min(frames, length) : length;
}

// Find the other half from the actual cut, including after saving and reopening.
Camera partner(const Timeline &timeline, const Camera &camera)
{
    const QByteArray preset(camera->filter().get("native_preset_id"));
    if (!preset.startsWith("camera.")) return {};
    const int id = camera->getOwnerId().itemId;
    const int pos = timeline->getClipPosition(id) + (outgoing(camera) ? timeline->getClipPlaytime(id) : -1);
    if (pos < 0) return {};
    const int neighbour = timeline->getClipByPosition(timeline->getClipTrackId(id), pos);
    if (!timeline->isClip(neighbour)) return {};
    const auto stack = timeline->getClipEffectStack(neighbour);
    const auto expected = preset.left(preset.lastIndexOf('.')) + (outgoing(camera) ? ".in" : ".out");
    for (int i = 0; i < stack->rowCount(); ++i) {
        auto other = std::dynamic_pointer_cast<EffectItemModel>(stack->getEffectStackRow(i));
        if (other && other->getAssetId() == camera->getAssetId() && expected == other->filter().get("native_preset_id")) return other;
    }
    return {};
}

// Only roll an outer boundary between contiguous pieces of the same source.
// The cut between the two shots never moves.
int continuation(const Timeline &timeline, int id, bool right)
{
    const int track = timeline->getClipTrackId(id);
    if (track < 0 || timeline->trackIsLocked(track)) return -1;
    const int pos = timeline->getClipPosition(id) + (right ? timeline->getClipPlaytime(id) : -1);
    if (pos < 0) return -1;
    const int other = timeline->getClipByPosition(track, pos);
    if (!timeline->isClip(other) || timeline->getClipBinId(other) != timeline->getClipBinId(id) ||
        timeline->getClipSpeed(other) != timeline->getClipSpeed(id)) return -1;
    const int first = right ? id : other;
    const int second = right ? other : id;
    if (timeline->hasClipEndMix(first) || timeline->getMixDuration(second) > 0 ||
        timeline->getClipIn(first) + timeline->getClipPlaytime(first) != timeline->getClipIn(second)) return -1;
    return other;
}

struct Side {
    Camera camera;
    int id, outer, available;
    bool right;
};

Side side(const Timeline &timeline, const Camera &camera, bool paired)
{
    const int id = camera->getOwnerId().itemId;
    const bool right = !outgoing(camera);
    int outer = paired ? continuation(timeline, id, right) : -1;
    if (outer >= 0) {
        const int audio = timeline->getClipSplitPartner(id);
        const int outerAudio = timeline->getClipSplitPartner(outer);
        if ((audio >= 0 || outerAudio >= 0) && (audio < 0 || outerAudio < 0 || continuation(timeline, audio, right) != outerAudio)) {
            outer = -1;
        }
    }
    return {camera, id, outer, timeline->getClipPlaytime(id) + (outer < 0 ? 0 : timeline->getClipPlaytime(outer) - 1), right};
}

bool resizeSide(const Timeline &timeline, const Side &part, int frames, Fun &undo, Fun &redo)
{
    const int delta = frames - timeline->getClipPlaytime(part.id);
    if (delta && part.outer >= 0) {
        auto resize = [&](int id, int change, bool right) {
            int length = timeline->getClipPlaytime(id) + change;
            const int audio = timeline->getClipSplitPartner(id);
            if (audio >= 0) {
                int soundLength = timeline->getClipPlaytime(audio) + change;
                if (!timeline->requestItemResize(audio, soundLength, right, true, undo, redo)) return false;
            }
            return timeline->requestItemResize(id, length, right, true, undo, redo);
        };
        // Free the space before extending its neighbour.
        if (delta > 0) {
            if (!resize(part.outer, -delta, !part.right) || !resize(part.id, delta, part.right)) return false;
        } else if (!resize(part.id, delta, part.right) || !resize(part.outer, -delta, !part.right)) return false;
    }
    // A whole shot has no outside piece. Keep the footage intact and limit
    // the motion to the requested frames at the appropriate end of the shot.
    const int was = part.camera->filter().get_int("native_event_frames");
    if (was != frames) {
        auto update = [camera = part.camera](int value) {
            camera->setParameters({{QStringLiteral("native_event_frames"), value}}, true);
            return true;
        };
        Fun apply = [update, frames] { return update(frames); };
        Fun restore = [update, was] { return update(was); };
        apply();
        PUSH_LAMBDA(apply, redo);
        PUSH_FRONT_LAMBDA(restore, undo);
    }
    return true;
}

Timeline sequence(const Camera &camera)
{
    if (!camera || camera->getAssetId() != QLatin1String("kdenlive_camera_motion") || !pCore->currentDoc()) return {};
    const auto owner = camera->getOwnerId();
    const auto timeline = pCore->currentDoc()->getTimeline(owner.uuid, true);
    if (!timeline || !timeline->isClip(owner.itemId) || timeline->getClipTrackId(owner.itemId) < 0) return {};
    return timeline;
}
} // namespace

int cameraDurationFrames(const std::shared_ptr<AssetParameterModel> &model)
{
    const auto camera = std::dynamic_pointer_cast<EffectItemModel>(model);
    const auto timeline = sequence(camera);
    if (!timeline) return 0;
    const auto other = partner(timeline, camera);
    return span(timeline, camera) + (other ? span(timeline, other) : 0);
}

bool setCameraDurationFrames(const std::shared_ptr<AssetParameterModel> &model, int frames)
{
    const auto camera = std::dynamic_pointer_cast<EffectItemModel>(model);
    const auto timeline = sequence(camera);
    const double fps = pCore->getCurrentFps();
    if (!timeline || frames < qRound(MinTransitionSeconds * fps) || frames > qRound(MaxTransitionSeconds * fps) ||
        timeline->trackIsLocked(timeline->getClipTrackId(camera->getOwnerId().itemId))) return false;
    const auto other = partner(timeline, camera);
    const Side first = side(timeline, other && !outgoing(camera) ? other : camera, bool(other));
    Fun undo = [] { return true; };
    Fun redo = [] { return true; };
    if (other) {
        const Side second = side(timeline, outgoing(camera) ? other : camera, true);
        if (frames < 2 || frames > first.available + second.available) return false;
        const int before = std::max(1, first.camera->filter().get_int("native_nominal_frames"));
        const int after = std::max(1, second.camera->filter().get_int("native_nominal_frames"));
        const int left = std::clamp(qRound(double(frames) * before / (before + after)), std::max(1, frames - second.available),
                                    std::min(first.available, frames - 1));
        if (!resizeSide(timeline, first, left, undo, redo) || !resizeSide(timeline, second, frames - left, undo, redo)) {
            undo();
            return false;
        }
    } else if (frames > first.available || !resizeSide(timeline, first, frames, undo, redo)) {
        return false;
    }
    pCore->pushUndo(undo, redo, i18n("Change transition duration"));
    return true;
}

QDoubleSpinBox *transitionDurationBox(QWidget *parent)
{
    auto *box = new QDoubleSpinBox(parent);
    box->setRange(MinTransitionSeconds, MaxTransitionSeconds);
    box->setSingleStep(.05);
    box->setSuffix(i18n(" s"));
    box->setAccessibleName(i18n("Transition duration"));
    return box;
}

void addCameraDuration(QFormLayout *layout, const std::shared_ptr<AssetParameterModel> &model)
{
    auto *row = new QHBoxLayout;
    row->setSpacing(6);
    auto *duration = transitionDurationBox(layout->parentWidget());
    auto *apply = new QPushButton(i18n("Apply"), layout->parentWidget());
    auto *hint = new QLabel(layout->parentWidget());
    duration->setToolTip(i18n("Total duration across the cut. Press Enter to apply."));
    row->addWidget(duration);
    row->addWidget(apply);
    row->addWidget(hint);
    row->addStretch();
    layout->insertRow(0, i18n("Duration"), row);
    auto refresh = [model, duration, hint] {
        const int frames = cameraDurationFrames(model);
        const double fps = pCore->getCurrentFps();
        const double seconds = frames / fps;
        duration->setValue(seconds);
        // Older presets could be shorter than the minimum editable time.
        hint->setText(qRound(duration->value() * fps) == frames ? i18n("1–5 s") : i18n("Now %1 s", duration->locale().toString(seconds, 'f', 2)));
    };
    refresh();
    QObject::connect(pCore->undoStack().get(), &QUndoStack::indexChanged, duration, refresh);
    QObject::connect(duration->findChild<QLineEdit *>(), &QLineEdit::returnPressed, apply, &QPushButton::click);
    QObject::connect(apply, &QPushButton::clicked, duration, [model, duration, refresh] {
        const int frames = qRound(duration->value() * pCore->getCurrentFps());
        if (frames == cameraDurationFrames(model)) return;
        if (!setCameraDurationFrames(model, frames)) {
            refresh();
            pCore->displayMessage(i18n("This duration needs more adjacent footage on unlocked tracks."), InformationMessage, 3500);
        }
    });
}
} // namespace ClipTools
