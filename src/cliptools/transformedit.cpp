/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "transformedit.h"
#include "cliptool.h"
#include "assets/model/assetcommand.hpp"
#include "core.h"
#include "doc/docundostack.hpp"
#include "doc/kdenlivedoc.h"
#include "effects/effectstack/model/effectitemmodel.hpp"
#include "effects/effectstack/model/effectstackmodel.hpp"
#include "kdenlivesettings.h"
#include "timeline2/model/timelineitemmodel.hpp"

#include <KLocalizedString>
#include <utility>

namespace ClipTools {
TransformEdit::TransformEdit(std::shared_ptr<EffectItemModel> effect, const QVariantList &inserted)
    : m_effect(std::move(effect))
    , m_start(pCore->undoStack()->index())
{
    const auto owner = m_effect->getOwnerId();
    const auto timeline = pCore->currentDoc()->getTimeline(owner.uuid, true);
    if (!timeline || !timeline->isClip(owner.itemId)) return;
    m_timeline = timeline;
    if (inserted.isEmpty() || m_start == 0) {
        m_original.insert(m_effect, m_effect->getAllParameters());
        if (KdenliveSettings::applyEffectParamsToGroup() && timeline->isInGroup(owner.itemId)) {
            for (const int id : timeline->getGroupElements(owner.itemId)) {
                if (id == owner.itemId || !timeline->isClip(id)) continue;
                const int row = timeline->clipAssetRow(id, TransformId);
                if (row < 0) continue;
                const auto item = std::dynamic_pointer_cast<EffectItemModel>(timeline->getClipEffectStack(id)->getEffectStackRow(row));
                if (item) m_original.insert(item, item->getAllParameters());
            }
        }
        return;
    }
    // The usual insertion may have added one Transform to each video in a
    // group. Keep the actual instances so an older Transform is never removed.
    for (const auto &id : inserted) {
        const auto stack = timeline->getClipEffectStack(id.toInt());
        if (!stack || !stack->rowCount()) continue;
        auto item = std::dynamic_pointer_cast<EffectItemModel>(stack->getEffectStackRow(stack->rowCount() - 1));
        if (item && item->getAssetId() == TransformId && !item->isBuiltIn()) m_added.append(item);
    }
    if (m_added.contains(m_effect)) {
        m_insertion = pCore->undoStack()->command(m_start - 1);
    }
}

void TransformEdit::cancel()
{
    const auto timeline = m_timeline.lock();
    if (!timeline) return;
    // Undo an uninterrupted series of edits to this exact instance. This
    // also rolls back linked parameters and restores the document clean flag.
    const auto history = pCore->undoStack();
    bool ownEdits = history->index() >= m_start;
    for (int i = m_start; ownEdits && i < history->index(); ++i) {
        const auto *edit = dynamic_cast<const AssetParameterCommand *>(history->command(i));
        ownEdits = edit && edit->target() == m_effect.get();
    }
    if (ownEdits && m_insertion && history->command(m_start - 1) == m_insertion) {
        history->setIndex(m_start - 1);
        return;
    }
    // A marker, save/undo, or keyframe insertion can interleave with a
    // transform. Leave unrelated history alone and restore only this edit.
    if (!m_insertion) {
        if (ownEdits && history->index() > m_start) history->setIndex(m_start);
        auto restore = std::make_unique<QUndoCommand>(i18n("Cancel Transform"));
        for (auto it = m_original.cbegin(); it != m_original.cend(); ++it) {
            const auto &item = it.key();
            if (timeline->isClip(item->getOwnerId().itemId) && item->getAllParameters() != it.value()) {
                new AssetUpdateCommand(item, it.value(), restore.get());
            }
        }
        if (restore->childCount()) pCore->pushUndo(restore.release());
        return;
    }
    Fun undo = [] { return true; };
    Fun redo = [] { return true; };
    QString name;
    for (const auto &item : std::as_const(m_added)) {
        const int id = item->getOwnerId().itemId;
        if (!timeline->isClip(id)) continue;
        const auto stack = timeline->getClipEffectStack(id);
        const int row = item->row();
        if (row >= 0 && row < stack->rowCount() && stack->getEffectStackRow(row) == item) {
            stack->removeEffectWithUndo(item, name, undo, redo);
        }
    }
    if (!name.isEmpty()) pCore->pushUndo(undo, redo, i18n("Cancel Transform"));
}

} // namespace ClipTools
