/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#pragma once

#include "undohelper.hpp"
#include <QDomElement>
#include <memory>

class ProjectClip;

namespace TitleClipboard {
bool isTitle(const std::shared_ptr<ProjectClip> &clip);
void markCopy(QDomElement &producer);
bool isCopy(const QDomElement &producer);
void resetIdentity(QDomElement &producer);
bool pasteTitle(const std::shared_ptr<ProjectClip> &source, const QDomElement &snapshot, QString &id, Fun &undo, Fun &redo, const QString &folderId = {});

// Use the normal timeline clipboard format so a bin title can also be
// pasted directly onto a video track.
QString binScene(const std::shared_ptr<ProjectClip> &clip);
} // namespace TitleClipboard
