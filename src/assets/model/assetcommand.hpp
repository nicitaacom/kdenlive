/*
    SPDX-FileCopyrightText: 2017 Jean-Baptiste Mardelle
    SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/

#pragma once

#include "assetparametermodel.hpp"
#include <QElapsedTimer>
#include <QPersistentModelIndex>
#include <QUndoCommand>

/** Parameter edits belong to one particular effect, even when a clip has
 * several instances of the same effect. */
class AssetParameterCommand : public QUndoCommand
{
public:
    const AssetParameterModel *target() const { return m_model.get(); }

protected:
    AssetParameterCommand(const std::shared_ptr<AssetParameterModel> &model, QUndoCommand *parent)
        : QUndoCommand(parent)
        , m_model(model)
    {
        m_stamp.start();
    }

    bool canMerge(const AssetParameterCommand *next, int limitMs = 3000) const
    {
        return next && next->m_model == m_model && m_stamp.msecsTo(next->m_stamp) <= limitMs;
    }

    std::shared_ptr<AssetParameterModel> m_model;
    QElapsedTimer m_stamp;
};

class AssetCommand : public AssetParameterCommand
{
public:
    AssetCommand(const std::shared_ptr<AssetParameterModel> &model, const QModelIndex &index, QString value, QUndoCommand *parent = nullptr);
    void undo() override;
    void redo() override;
    int id() const override;
    bool mergeWith(const QUndoCommand *other) override;

private:
    QPersistentModelIndex m_index;
    QString m_value;
    QString m_name;
    QString m_oldValue;
    bool m_updateView;
};

/** @class AssetMultiCommand
    @brief \@todo Describe class AssetMultiCommand
    @todo Describe class AssetMultiCommand
 */
class AssetMultiCommand : public AssetParameterCommand
{
public:
    AssetMultiCommand(const std::shared_ptr<AssetParameterModel> &model, const QList<QModelIndex> &indexes, const QStringList &values,
                      QUndoCommand *parent = nullptr);
    void undo() override;
    void redo() override;
    int id() const override;
    bool mergeWith(const QUndoCommand *other) override;

private:
    QList<QModelIndex> m_indexes;
    QStringList m_values;
    QString m_name;
    QStringList m_oldValues;
    bool m_updateView;
};

/** @class AssetKeyframeCommand
    @brief \@todo Describe class AssetKeyframeCommand
    @todo Describe class AssetKeyframeCommand
 */
class AssetKeyframeCommand : public AssetParameterCommand
{
public:
    AssetKeyframeCommand(const std::shared_ptr<AssetParameterModel> &model, const QModelIndex &index, QVariant value, GenTime pos,
                         QUndoCommand *parent = nullptr);
    void undo() override;
    void redo() override;
    int id() const override;
    bool mergeWith(const QUndoCommand *other) override;

private:
    QMap<QPersistentModelIndex, std::pair<QVariant, QVariant>> m_indexedValues;
    GenTime m_pos;
    bool m_updateView;
};

/** @class AssetMultiKeyframeCommand
    @brief \@todo Describe class AssetKeyframeCommand
    @todo Describe class AssetKeyframeCommand
 */
class AssetMultiKeyframeCommand : public AssetParameterCommand
{
public:
    AssetMultiKeyframeCommand(const std::shared_ptr<AssetParameterModel> &model, const QList<QModelIndex> &indexes, const QStringList &sourceValues,
                              const QStringList &values, GenTime pos, QUndoCommand *parent = nullptr);
    void undo() override;
    void redo() override;
    int id() const override;
    bool mergeWith(const QUndoCommand *other) override;

private:
    QList<QModelIndex> m_indexes;
    QStringList m_values;
    QStringList m_oldValues;
    GenTime m_pos;
};

/** @class AssetUpdateCommand
    @brief \@todo Describe class AssetUpdateCommand
    @todo Describe class AssetUpdateCommand
 */
class AssetUpdateCommand : public AssetParameterCommand
{
public:
    AssetUpdateCommand(const std::shared_ptr<AssetParameterModel> &model, QVector<QPair<QString, QVariant>> parameters, QUndoCommand *parent = nullptr);
    void undo() override;
    void redo() override;
    int id() const override;

private:
    QVector<QPair<QString, QVariant>> m_value;
    QVector<QPair<QString, QVariant>> m_oldValue;
};
