/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#pragma once

#include <QMap>
#include <QVariant>
#include <memory>

class EffectItemModel;
class QUndoCommand;
class TimelineItemModel;

namespace ClipTools {
/** One on-monitor edit. Selection changes keep the live edit, Esc cancels it. */
class TransformEdit
{
public:
    TransformEdit(std::shared_ptr<EffectItemModel> effect, const QVariantList &inserted = {});
    const std::shared_ptr<EffectItemModel> &effect() const { return m_effect; }
    void cancel();

private:
    std::shared_ptr<EffectItemModel> m_effect;
    std::weak_ptr<TimelineItemModel> m_timeline;
    QMap<std::shared_ptr<EffectItemModel>, QVector<QPair<QString, QVariant>>> m_original;
    QList<std::shared_ptr<EffectItemModel>> m_added;
    int m_start;
    const QUndoCommand *m_insertion{nullptr};
};
} // namespace ClipTools
