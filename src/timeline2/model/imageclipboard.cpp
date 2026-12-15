/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "imageclipboard.hpp"

#include "bin/clipcreator.hpp"
#include "bin/projectclip.h"
#include "bin/projectfolder.h"
#include "bin/projectitemmodel.h"
#include "core.h"
#include "doc/kdenlivedoc.h"
#include "kdenlivesettings.h"
#include "timelineitemmodel.hpp"

#include <KLocalizedString>
#include <QBuffer>
#include <QByteArrayView>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QMimeData>
#include <QTemporaryFile>
#include <algorithm>
#include <array>
#include <limits>
#include <mlt++/MltProducer.h>

namespace ImageClipboard {
namespace {
QByteArray readPng(const QMimeData &data)
{
    // Browsers also advertise HTML and the page URL. Only use the pixels
    // supplied by the clipboard, never a link or an external image source.
    const auto pngType = QStringLiteral("image/png");
    if (data.hasFormat(pngType)) {
        // Check the header here. The image producer decodes the pixels once
        // on first import. A repeat paste can reuse it without decoding.
        QBuffer bytes;
        bytes.setData(data.data(pngType));
        if (bytes.open(QIODevice::ReadOnly) && !QImageReader(&bytes, "PNG").size().isEmpty()) {
            return bytes.data();
        }
    }
    auto image = qvariant_cast<QImage>(data.imageData());
    // Some clipboard providers offer encoded bytes without a Qt image.
    if (image.isNull()) {
        const auto formats = data.formats();
        for (const auto &format : formats) {
            if (format != pngType && format.startsWith(QLatin1String("image/"))) {
                image = QImage::fromData(data.data(format));
                if (!image.isNull()) {
                    break;
                }
            }
        }
    }
    QByteArray png;
    QBuffer buffer(&png);
    if (image.isNull() || !buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG")) {
        return {};
    }
    return png;
}

bool matchesFile(const QString &path, QByteArrayView data)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() != data.size()) {
        return false;
    }
    // Detect external edits without allocating or hashing a second full PNG.
    std::array<char, 64 * 1024> buffer;
    while (!data.isEmpty()) {
        const auto count = file.read(buffer.data(), std::min(qsizetype(buffer.size()), data.size()));
        if (count <= 0 || data.first(count) != QByteArrayView(buffer.data(), count)) {
            return false;
        }
        data = data.sliced(count);
    }
    return true;
}

QString storeImage(const QByteArray &png, const QDir &folder, QTemporaryFile &pending)
{
    if (!folder.mkpath(QStringLiteral("."))) {
        return {};
    }
    // Repeated pastes can share the source file and the project bin item.
    const auto hash = QCryptographicHash::hash(png, QCryptographicHash::Sha256).toHex();
    const auto stem = folder.filePath(QString::fromLatin1(hash));
    QString path = stem + QStringLiteral(".png");
    // Keep an edited original and reuse the next identical copy on later
    // pastes. Never follow a link or open a special file as an image.
    for (int version = 2;; ++version) {
        const QFileInfo candidate(path);
        if (!candidate.isSymLink()) {
            if (!candidate.exists()) {
                break;
            }
            if (candidate.isFile() && matchesFile(path, png)) {
                return path;
            }
        }
        path = stem + QStringLiteral("-%1.png").arg(version);
    }
    pending.setFileTemplate(folder.filePath(QStringLiteral("image-XXXXXX.png")));
    if (!pending.open() || pending.write(png) != png.size() || !pending.flush()) {
        return {};
    }
    pending.close();
    // Publish only the completed file. A failed rename may leave an unnamed
    // temporary file, which cannot be used as a persistent media source.
    return pending.rename(path) ? path : QString();
}

QString addImage(const QString &path, int duration, Fun &undo, Fun &redo)
{
    const auto model = pCore->projectItemModel();
    const auto matches = model->getClipByUrl(QFileInfo(path));
    for (const auto &id : matches) {
        const auto clip = model->getClipByBinID(id);
        if (clip && clip->statusReady() && clip->clipType() == ClipType::Image) {
            return id;
        }
    }
    // Construct the still immediately so that import and placement share
    // one undo command, even when the clipboard owner exits straight away.
    auto producer = ClipCreator::createImageProducer(pCore->getProjectProfile(), path);
    // A truncated PNG can make the generic loader fall back to another
    // service. Only commit the file once the still decoder accepted it.
    if (!producer->is_valid() || producer->is_blank() || qstrcmp(producer->get("mlt_service"), "qimage") != 0) {
        return {};
    }
    QString id = QString::number(model->getFreeClipId());
    producer->set("kdenlive:id", id.toInt());
    producer->set("kdenlive:clipname", i18n("Pasted image %1", id).toUtf8().constData());
    producer->set("length", duration);
    producer->set("kdenlive:duration", producer->frames_to_time(duration, mlt_time_clock));
    producer->set_in_and_out(0, duration - 1);
    return model->requestAddBinClip(id, producer, model->getRootFolder()->clipId(), undo, redo) ? id : QString();
}

int imageTrack(const std::shared_ptr<TimelineItemModel> &timeline, int preferred, int position, int duration)
{
    // Walk down to the preferred track, stopping above any visible footage.
    // A free track below that footage would hide the pasted image.
    int target = -1;
    const auto tracks = timeline->getTracksIds(false);
    for (const int id : tracks) {
        const bool hidden = timeline->getTrackProperty(id, QStringLiteral("hide")).toInt() & 1;
        if (!hidden) {
            if (!timeline->trackIsAvailable(id, position, duration, -1)) {
                break;
            }
            if (!timeline->trackIsLocked(id)) {
                target = id;
            }
        }
        if (id == preferred) {
            break;
        }
    }
    return target;
}
} // namespace

bool canPaste(const QMimeData &data)
{
    if (data.hasImage()) {
        return true;
    }
    const auto formats = data.formats();
    return std::any_of(formats.cbegin(), formats.cend(), [](const QString &format) { return format.startsWith(QLatin1String("image/")); });
}

std::optional<int> paste(const std::shared_ptr<TimelineItemModel> &timeline, const QMimeData &data, int trackId, int position)
{
    const auto *doc = pCore->currentDoc();
    const int duration = qMax(1, pCore->getDurationFromString(KdenliveSettings::image_duration()));
    if (!doc || !timeline || position < 0 || position > std::numeric_limits<int>::max() - duration) {
        return std::nullopt;
    }
    const auto png = readPng(data);
    if (png.isEmpty()) {
        pCore->displayMessage(i18n("Could not read the image from the clipboard."), ErrorMessage, 3000);
        return std::nullopt;
    }
    const auto base = doc->projectDataFolder();
    const QDir folder(QDir(base).filePath(QStringLiteral("pasted-images")));
    QTemporaryFile pending;
    const QString path = base.isEmpty() ? QString() : storeImage(png, folder, pending);
    if (path.isEmpty()) {
        pCore->displayMessage(i18n("Could not save the pasted image in %1.", folder.absolutePath()), ErrorMessage, 4000);
        return std::nullopt;
    }
    Fun undo = [] { return true; };
    Fun redo = [] { return true; };
    const auto binId = addImage(path, duration, undo, redo);
    if (binId.isEmpty()) {
        undo();
        pCore->displayMessage(i18n("Could not import the clipboard image. Try copying it again."), ErrorMessage, 3000);
        return std::nullopt;
    }
    int target = imageTrack(timeline, trackId, position, duration);
    int clipId = -1;
    // A reused bin item may have a different duration from the current preference.
    const auto source = QStringLiteral("%1/0/%2").arg(binId).arg(duration - 1);
    if ((target == -1 && !timeline->requestTrackInsertion(-1, target, QString(), false, undo, redo)) ||
        !timeline->requestClipInsertion(source, target, position, clipId, true, true, false, undo, redo)) {
        undo();
        pCore->displayMessage(i18n("Could not paste the image on the timeline."), ErrorMessage, 3000);
        return std::nullopt;
    }
    timeline->requestClearSelection(false, undo, redo);
    timeline->requestSetSelection({clipId}, undo, redo);
    // Keep the source through undo, redo, and reopening a saved project.
    pending.setAutoRemove(false);
    pCore->pushUndo(undo, redo, i18nc("@action", "Paste image"));
    return target;
}
} // namespace ImageClipboard
