/*
    SPDX-FileCopyrightText: 2016 Jean-Baptiste Mardelle <jb@kdenlive.org>

    SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/

#include "previewmanager.h"
#include "bin/projectitemmodel.h"
#include "core.h"
#include "dialogs/wizard.h"
#include "doc/docundostack.hpp"
#include "doc/kdenlivedoc.h"
#include "kdenlivesettings.h"
#include "mainwindow.h"
#include "timeline2/model/timelineitemmodel.hpp"
#include "utils/rampreviewmemory.h"
#include "xml/xml.hpp"

#include <KLocalizedString>
#include <KMessageBox>
#include <QCollator>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QMutexLocker>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QRegularExpression>
#include <limits>

#if defined(Q_OS_LINUX)
#include <cerrno>
#include <csignal>
#include <unistd.h>
#endif

namespace {
qint64 projectFrameBytes()
{
    const QSize size = pCore->getCurrentFrameSize();
    return qint64(size.width()) * size.height() * 4;
}

void cleanupAbandonedRamPreviews()
{
#if defined(Q_OS_LINUX)
    const QDir sharedMemory(QStringLiteral("/dev/shm"));
    const QRegularExpression pattern(QStringLiteral("^kdenlive-ram-preview-([0-9]+)-[A-Za-z0-9]+$"));
    for (const QFileInfo &info : sharedMemory.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
        const QRegularExpressionMatch match = pattern.match(info.fileName());
        if (!match.hasMatch() || info.ownerId() != getuid()) {
            continue;
        }
        bool ok = false;
        const qint64 pid = match.captured(1).toLongLong(&ok);
        if (!ok || pid <= 0 || pid > std::numeric_limits<pid_t>::max() || (::kill(pid_t(pid), 0) == 0 || errno != ESRCH)) {
            continue;
        }
        QDir(info.absoluteFilePath()).removeRecursively();
    }
#endif
}
} // namespace

PreviewManager::PreviewManager(Mlt::Tractor *tractor, QUuid uuid, QObject *parent)
    : QObject(parent)
    , workingPreview(-1)
    , m_tractor(tractor)
    , m_uuid(uuid)
    , m_previewTrack(nullptr)
    , m_overlayTrack(nullptr)
    , m_warnOnCrash(true)
    , m_previewTrackIndex(-1)
    , m_initialized(false)
{
    m_ramProgressTimer.setInterval(100);
    m_ramProgressTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_ramProgressTimer, &QTimer::timeout, this, &PreviewManager::publishRamProgress);
    connect(&m_ramProcess, &QProcess::readyReadStandardError, this, &PreviewManager::readRamOutput);
    connect(&m_ramProcess, &QProcess::started, this, [this]() {
        if (m_ramStopping) {
            m_ramProcess.kill();
        }
    });
    connect(&m_ramProcess, &QProcess::finished, this, &PreviewManager::finishRamProcess);
    connect(&m_ramProcess, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            finishRamProcess(-1, QProcess::CrashExit);
        }
    });
    connect(&m_previewProcess, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart && m_pendingRamPreview) {
            QTimer::singleShot(0, this, &PreviewManager::startPendingRamPreview);
        }
    });
    m_previewGatherTimer.setSingleShot(true);
    m_previewGatherTimer.setInterval(200);
    QObject::connect(&m_previewProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, &PreviewManager::processEnded);

    if (KdenliveSettings::kdenliverendererpath().isEmpty() || !QFileInfo::exists(KdenliveSettings::kdenliverendererpath())) {
        KdenliveSettings::setKdenliverendererpath(QString());
        Wizard::fixKdenliveRenderPath();
        if (KdenliveSettings::kdenliverendererpath().isEmpty()) {
            KMessageBox::error(QApplication::activeWindow(),
                               i18n("Could not find the kdenlive_render application, something is wrong with your installation. Rendering will not work"));
        }
    }

    connect(this, &PreviewManager::abortPreview, &m_previewProcess, &QProcess::kill, Qt::DirectConnection);
    connect(&m_previewProcess, &QProcess::readyReadStandardError, this, &PreviewManager::receivedStderr);
}

PreviewManager::~PreviewManager()
{
    blockSignals(true);
    disconnect(&m_ramProcess, nullptr, this, nullptr);
    clearRamCache(false);
    if (m_ramProcess.state() != QProcess::NotRunning) {
        m_ramProcess.kill();
        m_ramProcess.waitForFinished();
    }
    if (m_initialized) {
        abortRendering();
        if (m_undoDir.dirName() == QLatin1String("undo")) {
            m_undoDir.removeRecursively();
        }
        if ((pCore->currentDoc()->url().isEmpty() && m_cacheDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty()) ||
            m_cacheDir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty()) {
            if (m_cacheDir.dirName() == QLatin1String("preview")) {
                m_cacheDir.removeRecursively();
            }
        }
    }
    delete m_overlayTrack;
    delete m_previewTrack;
}

bool PreviewManager::initialize()
{
    // Make sure our document id does not contain .. tricks
    bool ok;
    KdenliveDoc *doc = pCore->currentDoc();
    QString documentId = QDir::cleanPath(doc->getDocumentProperty(QStringLiteral("documentid")));
    documentId.toLongLong(&ok, 10);
    if (!ok || documentId.isEmpty()) {
        // Something is wrong, documentId should be a number (ms since epoch), abort
        pCore->displayMessage(i18n("Wrong document ID, cannot create temporary folder"), ErrorMessage);
        return false;
    }
    m_cacheDir = doc->getCacheDir(CachePreview, &ok, m_uuid);
    qDebug() << ":: GOT CACHE DIR: " << m_cacheDir.absolutePath();
    if (!ok || !m_cacheDir.exists()) {
        pCore->displayMessage(i18n("Cannot read folder %1", m_cacheDir.absolutePath()), ErrorMessage);
        return false;
    }
    if (m_uuid == doc->uuid()) {
        if (m_cacheDir.dirName() != QLatin1String("preview") || m_cacheDir == QDir() ||
            (!m_cacheDir.exists(QStringLiteral("undo")) && !m_cacheDir.mkdir(QStringLiteral("undo"))) || !m_cacheDir.absolutePath().contains(documentId)) {
            pCore->displayMessage(i18n("Something is wrong with cache folder %1", m_cacheDir.absolutePath()), ErrorMessage);
            return false;
        }
    } else {
        if (m_cacheDir.dirName().toLatin1() != QCryptographicHash::hash(m_uuid.toByteArray(), QCryptographicHash::Md5).toHex() || m_cacheDir == QDir() ||
            (!m_cacheDir.exists(QStringLiteral("undo")) && !m_cacheDir.mkdir(QStringLiteral("undo"))) || !m_cacheDir.absolutePath().contains(documentId)) {
            pCore->displayMessage(i18n("Something is wrong with cache folder %1", m_cacheDir.absolutePath()), ErrorMessage);
            return false;
        }
    }
    if (!loadParams()) {
        pCore->displayMessage(i18n("Invalid timeline preview parameters"), ErrorMessage);
        return false;
    }
    m_undoDir = QDir(m_cacheDir.absoluteFilePath(QStringLiteral("undo")));

    // Make sure our cache dirs are inside the temporary folder
    if (!m_cacheDir.makeAbsolute() || !m_undoDir.makeAbsolute() || !m_undoDir.mkpath(QStringLiteral("."))) {
        pCore->displayMessage(i18n("Something is wrong with cache folders"), ErrorMessage);
        return false;
    }

    connect(this, &PreviewManager::cleanupOldPreviews, this, &PreviewManager::doCleanupOldPreviews);
    connect(doc, &KdenliveDoc::removeInvalidUndo, this, &PreviewManager::slotRemoveInvalidUndo, Qt::DirectConnection);
    m_previewTimer.setSingleShot(true);
    m_previewTimer.setInterval(3000);
    connect(&m_previewTimer, &QTimer::timeout, this, &PreviewManager::startPreviewRender);
    connect(this, &PreviewManager::previewRender, this, &PreviewManager::gotPreviewRender, Qt::DirectConnection);
    connect(&m_previewGatherTimer, &QTimer::timeout, this, &PreviewManager::slotProcessDirtyChunks);
    m_initialized = true;
    return true;
}

bool PreviewManager::buildPreviewTrack()
{
    if (m_previewTrack != nullptr) {
        return false;
    }
    // Create overlay track
    qDebug() << "/// BUILDING PREVIEW TRACK\n----------------------\n----------------__";
    m_previewTrack = new Mlt::Playlist(pCore->getProjectProfile());
    m_previewTrack->set("kdenlive:playlistid", "timeline_preview");
    m_tractor->lock();
    reconnectTrack();
    m_tractor->unlock();
    return true;
}

void PreviewManager::loadChunks(QVariantList previewChunks, QVariantList dirtyChunks, Mlt::Playlist &playlist)
{
    if (previewChunks.isEmpty()) {
        previewChunks = m_renderedChunks;
    }
    if (dirtyChunks.isEmpty()) {
        dirtyChunks = m_dirtyChunks;
    }

    QStringList existingChuncks;
    if (!previewChunks.isEmpty()) {
        existingChuncks = m_cacheDir.entryList(QDir::Files);
    }

    int max = playlist.count();
    std::shared_ptr<Mlt::Producer> clip;
    m_tractor->lock();
    if (max == 0) {
        // Empty timeline preview, mark all as dirty
        for (auto &prev : previewChunks) {
            dirtyChunks << prev;
        }
    }
    for (int i = 0; i < max; i++) {
        if (playlist.is_blank(i)) {
            continue;
        }
        int position = playlist.clip_start(i);
        if (previewChunks.contains(QString::number(position))) {
            if (existingChuncks.contains(QStringLiteral("%1.%2").arg(position).arg(m_extension))) {
                clip.reset(playlist.get_clip(i));
                m_renderedChunks << position;
                m_previewTrack->insert_at(position, clip.get(), 1);
            } else {
                dirtyChunks << position;
            }
        }
    }
    m_previewTrack->consolidate_blanks();
    m_tractor->unlock();
    if (!dirtyChunks.isEmpty()) {
        std::sort(dirtyChunks.begin(), dirtyChunks.end(), chunkSort);
        QMutexLocker lock(&m_dirtyMutex);
        for (const auto &i : std::as_const(dirtyChunks)) {
            if (!m_dirtyChunks.contains(i)) {
                m_dirtyChunks << i;
            }
        }
        Q_EMIT dirtyChunksChanged();
    }
    if (!previewChunks.isEmpty()) {
        Q_EMIT renderedChunksChanged();
    }
}

void PreviewManager::deletePreviewTrack()
{
    clearRamPreview();
    m_tractor->lock();
    disconnectTrack();
    delete m_previewTrack;
    m_previewTrack = nullptr;
    m_dirtyChunks.clear();
    m_renderedChunks.clear();
    Q_EMIT dirtyChunksChanged();
    Q_EMIT renderedChunksChanged();
    m_tractor->unlock();
}

const QDir PreviewManager::getCacheDir() const
{
    return m_cacheDir;
}

void PreviewManager::setPreviewEnabled(bool enabled)
{
    m_tractor->lock();
    m_previewEnabled = enabled;
    reconnectTrack();
    m_tractor->unlock();
}

void PreviewManager::reconnectTrack()
{
    disconnectTrack();
    if ((!m_previewTrack || !m_previewEnabled) && !m_overlayTrack) {
        m_previewTrackIndex = -1;
        return;
    }
    m_previewTrackIndex = m_tractor->count();
    int increment = 0;
    if (m_previewTrack && m_previewEnabled) {
        m_tractor->insert_track(*m_previewTrack, m_previewTrackIndex);
        std::shared_ptr<Mlt::Producer> tk(m_tractor->track(m_previewTrackIndex));
        tk->set("hide", 2);
        // tk->set("kdenlive:playlistid", "timeline_preview");
        increment++;
    }
    if (m_overlayTrack) {
        m_tractor->insert_track(*m_overlayTrack, m_previewTrackIndex + increment);
        std::shared_ptr<Mlt::Producer> tk(m_tractor->track(m_previewTrackIndex + increment));
        tk->set("hide", 2);
        // tk->set("kdenlive:playlistid", "timeline_overlay");
    }
}

void PreviewManager::disconnectTrack()
{
    if (m_previewTrackIndex > -1) {
        Mlt::Producer *prod = m_tractor->track(m_previewTrackIndex);
        if (strcmp(prod->get("kdenlive:playlistid"), "timeline_preview") == 0 || strcmp(prod->get("kdenlive:playlistid"), "timeline_overlay") == 0) {
            m_tractor->remove_track(m_previewTrackIndex);
        }
        delete prod;
        if (m_tractor->count() == m_previewTrackIndex + 1) {
            // overlay track still here, remove
            Mlt::Producer *trkprod = m_tractor->track(m_previewTrackIndex);
            if (strcmp(trkprod->get("kdenlive:playlistid"), "timeline_overlay") == 0) {
                m_tractor->remove_track(m_previewTrackIndex);
            }
            delete trkprod;
        }
    }
    m_previewTrackIndex = -1;
}

void PreviewManager::disable()
{
    if (m_previewTrackIndex > -1) {
        if (m_previewTrack) {
            m_previewTrack->set("hide", 3);
        }
        if (m_overlayTrack) {
            m_overlayTrack->set("hide", 3);
        }
    }
}

void PreviewManager::enable()
{
    if (m_previewTrackIndex > -1) {
        if (m_previewTrack) {
            m_previewTrack->set("hide", 2);
        }
        if (m_overlayTrack) {
            m_overlayTrack->set("hide", 2);
        }
    }
}

bool PreviewManager::loadParams()
{
    KdenliveDoc *doc = pCore->currentDoc();
    m_extension = doc->getDocumentProperty(QStringLiteral("previewextension"));
    m_consumerParams = doc->getDocumentProperty(QStringLiteral("previewparameters")).split(QLatin1Char(' '), Qt::SkipEmptyParts);

    if (m_consumerParams.isEmpty() || m_extension.isEmpty()) {
        doc->selectPreviewProfile();
        m_consumerParams = doc->getDocumentProperty(QStringLiteral("previewparameters")).split(QLatin1Char(' '), Qt::SkipEmptyParts);
        m_extension = doc->getDocumentProperty(QStringLiteral("previewextension"));
    }
    if (m_consumerParams.isEmpty() || m_extension.isEmpty()) {
        return false;
    }
    // Remove the r= and s= parameter (forcing framerate / frame size) as it causes rendering failure.
    // These parameters should be provided by MLT's profile
    // NOTE: this is still required for DNxHD so leave it
    /*for (int i = 0; i < m_consumerParams.count(); i++) {
        if (m_consumerParams.at(i).startsWith(QStringLiteral("r=")) || m_consumerParams.at(i).startsWith(QStringLiteral("s="))) {
            m_consumerParams.removeAt(i);
            i--;
        }
    }*/
    if (doc->getDocumentProperty(QStringLiteral("resizepreview")).toInt() != 0) {
        int resizeWidth = doc->getDocumentProperty(QStringLiteral("previewheight")).toInt();
        m_consumerParams << QStringLiteral("s=%1x%2").arg(int(resizeWidth * pCore->getCurrentDar())).arg(resizeWidth);
    }
    m_consumerParams << QStringLiteral("an=1");
    m_consumerParams << QStringLiteral("audio_off=1");
    if (KdenliveSettings::gpu_accel()) {
        m_consumerParams << QStringLiteral("glsl.=1");
    }
    return true;
}

void PreviewManager::invalidatePreviews()
{
    if (m_ramActive || m_pendingRamPreview) {
        clearRamPreview();
        pCore->currentDoc()->setModified(true);
        return;
    }
    QMutexLocker lock(&m_previewMutex);
    bool timer = KdenliveSettings::autopreview();
    if (m_previewTimer.isActive()) {
        m_previewTimer.stop();
        timer = true;
    }
    KdenliveDoc *doc = pCore->currentDoc();
    int stackIx = doc->commandStack()->index();
    int stackMax = doc->commandStack()->count();
    if (stackIx == stackMax && !m_undoDir.exists(QString::number(stackIx - 1))) {
        // We just added a new command in stack, archive existing chunks
        int ix = stackIx - 1;
        m_undoDir.mkdir(QString::number(ix));
        bool foundPreviews = false;
        for (const auto &i : m_dirtyChunks) {
            QString current = QStringLiteral("%1.%2").arg(i.toInt()).arg(m_extension);
            if (m_cacheDir.rename(current, QStringLiteral("undo/%1/%2").arg(ix).arg(current))) {
                foundPreviews = true;
            }
        }
        if (!foundPreviews) {
            // No preview files found, remove undo folder
            m_undoDir.rmdir(QString::number(ix));
        } else {
            // new chunks archived, cleanup old ones
            Q_EMIT cleanupOldPreviews();
        }
        if (!m_dirtyChunksToRemove.isEmpty()) {
            for (int ix : std::as_const(m_dirtyChunksToRemove)) {
                m_dirtyChunks.removeAll(ix);
            }
            m_dirtyChunksToRemove.clear();
            Q_EMIT dirtyChunksChanged();
        }
    } else {
        // Restore existing chunks, delete others
        // Check if we just undo the last stack action, then backup, otherwise delete
        bool lastUndo = false;
        if (stackIx + 1 == stackMax) {
            if (!m_undoDir.exists(QString::number(stackMax))) {
                lastUndo = true;
                bool foundPreviews = false;
                m_undoDir.mkdir(QString::number(stackMax));
                for (const auto &i : m_dirtyChunks) {
                    QString current = QStringLiteral("%1.%2").arg(i.toInt()).arg(m_extension);
                    if (m_cacheDir.rename(current, QStringLiteral("undo/%1/%2").arg(stackMax).arg(current))) {
                        foundPreviews = true;
                    }
                }
                if (!foundPreviews) {
                    m_undoDir.rmdir(QString::number(stackMax));
                }
            }
        }
        bool moveFile = true;
        QDir tmpDir = m_undoDir;
        if (!tmpDir.cd(QString::number(stackIx))) {
            moveFile = false;
        }
        QVariantList foundChunks;
        for (const auto &i : m_dirtyChunks) {
            QString cacheFileName = QStringLiteral("%1.%2").arg(i.toInt()).arg(m_extension);
            if (!lastUndo) {
                m_cacheDir.remove(cacheFileName);
            }
            if (moveFile) {
                if (QFile::copy(tmpDir.absoluteFilePath(cacheFileName), m_cacheDir.absoluteFilePath(cacheFileName))) {
                    foundChunks << i;
                } else {
                    qDebug() << "// ERROR PROCESSE CHUNK: " << i << ", " << cacheFileName;
                }
            }
        }
        if (!m_dirtyChunksToRemove.isEmpty()) {
            for (int ix : std::as_const(m_dirtyChunksToRemove)) {
                m_dirtyChunks.removeAll(ix);
            }
            m_dirtyChunksToRemove.clear();
            Q_EMIT dirtyChunksChanged();
        }
        if (!foundChunks.isEmpty()) {
            std::sort(foundChunks.begin(), foundChunks.end(), chunkSort);
            m_dirtyMutex.lock();
            for (auto &ck : foundChunks) {
                m_dirtyChunks.removeAll(ck);
                m_renderedChunks << ck;
            }
            m_dirtyMutex.unlock();
            Q_EMIT dirtyChunksChanged();
            reloadChunks(foundChunks);
            Q_EMIT renderedChunksChanged();
        }
    }
    doc->setModified(true);
    if (timer) {
        m_previewTimer.start();
    }
}

void PreviewManager::doCleanupOldPreviews()
{
    if (m_undoDir.dirName() != QLatin1String("undo")) {
        return;
    }
    QStringList dirs = m_undoDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);

    // Use QCollator to do a natural sorting so that 10 is after 2
    QCollator collator;
    collator.setNumericMode(true);
    std::sort(dirs.begin(), dirs.end(), [&collator](const QString &file1, const QString &file2) { return collator.compare(file1, file2) < 0; });
    bool ok;
    while (dirs.count() > 5) {
        QDir tmp = m_undoDir;
        QString dirName = dirs.takeFirst();
        dirName.toInt(&ok);
        if (ok && tmp.cd(dirName)) {
            tmp.removeRecursively();
        }
    }
}

void PreviewManager::clearPreviewRange(bool resetZones)
{
    if (m_ramActive || m_pendingRamPreview) {
        clearRamPreview();
        return;
    }
    m_previewGatherTimer.stop();
    abortRendering();

    // Mark all chunks as dirty
    QList<int> toRemove;
    QMutexLocker lock(&m_dirtyMutex);
    for (auto &frame : m_renderedChunks) {
        toRemove << frame.toInt();
    }
    if (!toRemove.isEmpty() && !resetZones) {
        loadParams();
        return;
    }
    for (auto &frame : m_dirtyChunks) {
        toRemove << frame.toInt();
    }
    Fun undo = [this, dirty = toRemove]() {
        for (int ix : std::as_const(dirty)) {
            m_dirtyChunks << ix;
        }
        m_previewGatherTimer.start();
        return true;
    };
    Fun redo = [this, dirty = toRemove, resetZones]() {
        QList<int> changedChunks;
        m_tractor->lock();
        bool hasPreview = m_previewTrack != nullptr;
        for (auto &frame : dirty) {
            if (m_renderedChunks.contains(frame)) {
                m_renderedChunks.removeAll(frame);
                m_dirtyChunks << frame;
            } else if (resetZones) {
                m_dirtyChunks.removeAll(frame);
            }
            if (!hasPreview) {
                continue;
            }
            int trackIx = m_previewTrack->get_clip_index_at(frame);
            if (!m_previewTrack->is_blank(trackIx)) {
                Mlt::Producer *prod = m_previewTrack->replace_with_blank(trackIx);
                delete prod;
                changedChunks << frame;
            }
        }
        if (resetZones) {
            m_dirtyChunksToRemove = dirty;
        } else {
            // Reload preview params
            loadParams();
            Q_EMIT dirtyChunksChanged();
        }
        if (hasPreview) {
            m_previewTrack->consolidate_blanks();
        }
        m_tractor->unlock();
        Q_EMIT renderedChunksChanged();
        for (int frame : std::as_const(changedChunks)) {
            Q_EMIT previewChunkChanged(frame, KdenliveSettings::timelinechunks());
        }
        m_previewGatherTimer.start();
        return true;
    };

    m_previewGatherTimer.stop();
    abortRendering();
    redo();
    pCore->pushUndo(undo, redo, i18n("Remove All Preview Zones"));
}

void PreviewManager::addPreviewRange(const QPoint zone, bool add)
{
    clearRamPreview();
    int chunkSize = KdenliveSettings::timelinechunks();
    int startChunk = zone.x() / chunkSize;
    int endChunk = int(rintl(zone.y() / chunkSize));
    QList<int> toRemove;
    QMutexLocker lock(&m_dirtyMutex);
    for (int i = startChunk; i <= endChunk; i++) {
        int frame = i * chunkSize;
        if (add) {
            if (!m_renderedChunks.contains(frame) && !m_dirtyChunks.contains(frame)) {
                m_dirtyChunks << frame;
            }
        } else {
            toRemove << frame;
        }
    }
    if (add) {
        Q_EMIT dirtyChunksChanged();
        if (m_previewProcess.state() == QProcess::NotRunning && KdenliveSettings::autopreview()) {
            m_previewTimer.start();
        }
    } else {
        // Remove processed chunks
        if (toRemove.isEmpty()) {
            // Nothing to do, abort
            return;
        }
        bool isRendering = m_previewProcess.state() != QProcess::NotRunning;
        Fun undo = [this, dirty = toRemove]() {
            for (int ix : std::as_const(dirty)) {
                m_dirtyChunks << ix;
            }
            m_previewGatherTimer.start();
            return true;
        };
        Fun redo = [this, dirty = toRemove, isRendering]() {
            QList<int> changedChunks;
            m_tractor->lock();
            bool hasPreview = m_previewTrack != nullptr;
            for (auto &frame : dirty) {
                if (m_renderedChunks.contains(frame)) {
                    m_renderedChunks.removeAll(frame);
                    m_dirtyChunks << frame;
                } else {
                    m_dirtyChunks.removeAll(frame);
                }
                if (!hasPreview) {
                    continue;
                }
                int trackIx = m_previewTrack->get_clip_index_at(frame);
                if (!m_previewTrack->is_blank(trackIx)) {
                    Mlt::Producer *prod = m_previewTrack->replace_with_blank(trackIx);
                    delete prod;
                    changedChunks << frame;
                }
            }
            m_dirtyChunksToRemove = dirty;
            if (hasPreview) {
                m_previewTrack->consolidate_blanks();
            }
            m_tractor->unlock();
            Q_EMIT renderedChunksChanged();
            for (int frame : std::as_const(changedChunks)) {
                Q_EMIT previewChunkChanged(frame, KdenliveSettings::timelinechunks());
            }
            m_previewGatherTimer.start();
            if (isRendering || KdenliveSettings::autopreview()) {
                m_previewTimer.start();
            }
            return true;
        };

        m_previewGatherTimer.stop();
        abortRendering();
        redo();
        pCore->pushUndo(undo, redo, i18n("Remove Preview Zone"));
    }
}

void PreviewManager::abortRendering()
{
    if (m_pendingRamPreview || m_ramProgress >= 0) {
        const QString message = i18n("RAM preview cancelled");
        if (m_pendingRamPreview) {
            m_pendingRamPreview.reset();
            Q_EMIT ramPreviewNotice(message, true);
        } else {
            stopRamProcess(message);
        }
        return;
    }
    if (m_previewProcess.state() == QProcess::NotRunning) {
        return;
    }
    // Don't display error message on voluntary abort
    m_warnOnCrash = false;
    m_previewProcess.kill();
    m_previewProcess.waitForFinished();
    if (m_previewProcess.state() != QProcess::NotRunning) {
        m_previewProcess.kill();
        m_previewProcess.waitForFinished();
    }
    // Re-init time estimation
    Q_EMIT previewRender(-1, QString(), 1000);
}

bool PreviewManager::hasDefinedRange() const
{
    return (m_ramRenderedEnd > m_ramZoneStart || !m_renderedChunks.isEmpty() || !m_dirtyChunks.isEmpty());
}

void PreviewManager::clearRamPreview()
{
    clearRamCache(true);
}

void PreviewManager::clearRamCache(bool showNotice)
{
    const bool hadPreview = m_ramActive || m_pendingRamPreview.has_value();
    m_pendingRamPreview.reset();
    if (!m_ramActive) {
        if (showNotice && hadPreview) {
            Q_EMIT ramPreviewNotice(i18n("RAM preview cleared"), true);
        }
        return;
    }

    if (m_ramProcess.state() != QProcess::NotRunning) {
        stopRamProcess(QString());
    }
    const int start = m_ramZoneStart;
    const int length = m_ramRenderedEnd - start;
    const qint64 released = m_ramUsedBytes;
    if (m_previewTrack && length > 0) {
        m_tractor->lock();
        m_previewTrack->clear();
        m_tractor->unlock();
    }
    m_ramActive = false;
    m_ramUsedBytes = 0;
    m_ramZoneStart = m_ramRequestedEnd = m_ramPlannedEnd = m_ramRenderedEnd = -1;
    m_ramChunkLengths.clear();
    if (!m_ramStopping) {
        m_ramDir.reset();
    }
    Q_EMIT ramPreviewRangeChanged();
    if (length > 0) {
        Q_EMIT previewChunkChanged(start, length);
    }
    if (showNotice) {
        Q_EMIT ramPreviewNotice(released ? i18n("RAM preview cleared · %1 MiB released", QLocale().toString(double(released) / RamPreviewMemory::MiB, 'f', 1))
                                         : i18n("RAM preview cleared"),
                                true);
    }
}

bool PreviewManager::startRamPreviewRender(const QPoint &zone, int limitMB)
{
#if !defined(Q_OS_LINUX)
    Q_UNUSED(zone)
    Q_UNUSED(limitMB)
    Q_EMIT ramPreviewNotice(i18n("RAM preview requires Linux shared memory"), true);
    return false;
#else
    if (!m_previewTrack || zone.x() < 0 || zone.y() <= zone.x()) {
        Q_EMIT ramPreviewNotice(i18n("Set a valid timeline In and Out zone before rendering to RAM"), true);
        return false;
    }
    m_previewTimer.stop();
    m_previewGatherTimer.stop();
    clearRamCache(false);
    m_pendingRamPreview = RamRequest{zone, limitMB};
    if (m_previewProcess.state() != QProcess::NotRunning) {
        m_warnOnCrash = false;
        m_previewProcess.kill();
        return true;
    }
    return m_ramStopping || startPendingRamPreview();
#endif
}

bool PreviewManager::startPendingRamPreview()
{
    if (!m_pendingRamPreview || m_ramStopping || m_previewProcess.state() != QProcess::NotRunning) {
        return false;
    }
    const RamRequest request = *m_pendingRamPreview;
    m_pendingRamPreview.reset();
    cleanupAbandonedRamPreviews();
    m_ramLimitBytes = qint64(request.limitMB) * RamPreviewMemory::MiB;
    const auto memory = RamPreviewMemory::read(m_ramLimitBytes);
    const qint64 frameBytes = projectFrameBytes();
    const qint64 minimumBytes = frameBytes + RamPreviewMemory::chunkOverhead;
    if (frameBytes <= 0 || memory.budget() < minimumBytes) {
        QString message;
        if (memory.limit <= memory.available()) {
            message = i18n("RAM preview limit is too small for one frame");
        } else if (memory.sharedMemory <= memory.usableRam()) {
            message = i18n("Shared memory too low for one frame");
        } else {
            message = i18n("Available RAM too low for one frame");
        }
        Q_EMIT ramPreviewNotice(message, true);
        return false;
    }

    m_ramDir = std::make_unique<QTemporaryDir>(QStringLiteral("/dev/shm/kdenlive-ram-preview-%1-XXXXXX").arg(QCoreApplication::applicationPid()));
    const QDir directory(m_ramDir->path());
    const QString scene = directory.filePath(QStringLiteral("preview.mlt"));
    if (!m_ramDir->isValid()) {
        m_ramDir.reset();
        Q_EMIT ramPreviewNotice(i18n("Could not create the RAM preview directory"), true);
        return false;
    }

    const bool hadDiskPreview = !m_renderedChunks.isEmpty();
    m_tractor->lock();
    m_previewTrack->clear();
    m_tractor->unlock();
    m_renderedChunks.clear();
    {
        QMutexLocker lock(&m_dirtyMutex);
        m_dirtyChunks.clear();
        m_dirtyChunksToRemove.clear();
    }
    Q_EMIT renderedChunksChanged();
    Q_EMIT dirtyChunksChanged();
    if (hadDiskPreview) {
        Q_EMIT previewChunkChanged(0, std::numeric_limits<int>::max());
    }
    if (!writeScene(directory, scene)) {
        m_ramDir.reset();
        Q_EMIT ramPreviewNotice(i18n("Could not prepare the RAM preview"), true);
        return false;
    }

    m_ramActive = true;
    m_ramZoneStart = request.zone.x();
    m_ramRequestedEnd = request.zone.y();
    m_ramRenderedEnd = m_ramPlannedEnd = m_ramZoneStart;
    m_ramUsedBytes = 0;
    m_ramOutput.clear();
    m_errorLog.clear();
    m_ramStopMessage.clear();
    m_ramProgress = 0;
    m_ramReceivedFrames = m_ramProgressFrames = 0;

    qint64 remaining = memory.budget();
    QStringList chunks;
    const int chunkSize = std::max(1, KdenliveSettings::timelinechunks());
    while (remaining >= minimumBytes && m_ramPlannedEnd < m_ramRequestedEnd) {
        const int length = int(std::min({qint64(chunkSize), qint64(m_ramRequestedEnd - m_ramPlannedEnd),
                                         (remaining - RamPreviewMemory::chunkOverhead) / frameBytes}));
        m_ramChunkLengths.insert(m_ramPlannedEnd, length);
        chunks << QStringLiteral("%1:%2").arg(m_ramPlannedEnd).arg(length);
        remaining -= qint64(length) * frameBytes + RamPreviewMemory::chunkOverhead;
        m_ramPlannedEnd += length;
    }
    Q_EMIT ramPreviewRangeChanged();
    Q_EMIT ramPreviewProgressChanged();
    const QStringList args{QStringLiteral("preview-ram-chunks"), scene, directory.absolutePath(), chunks.join(QLatin1Char(',')),
                           QStringLiteral("0"), pCore->getCurrentProfilePath(), QStringLiteral("nut"),
                           QStringLiteral("f=nut vcodec=rawvideo pix_fmt=bgra an=1 audio_off=1 real_time=-1")};
    m_ramProgressTimer.start();
    startRenderer(m_ramProcess, args);
    return true;
}

QVariantList PreviewManager::ramPreviewRange() const
{
    return {m_ramZoneStart, m_ramRenderedEnd, m_ramPlannedEnd};
}

int PreviewManager::ramPreviewProgress() const
{
    return m_ramProgress;
}

qreal PreviewManager::ramChunkProgress() const
{
    const int length = m_ramChunkLengths.value(workingPreview);
    return length > 0 ? qreal(m_ramProgressFrames) / length : 0;
}

int PreviewManager::workingPreviewLength() const
{
    return m_ramChunkLengths.value(workingPreview, KdenliveSettings::timelinechunks());
}

void PreviewManager::publishRamProgress()
{
    if (m_ramReceivedFrames != m_ramProgressFrames) {
        m_ramProgressFrames = m_ramReceivedFrames;
        Q_EMIT ramChunkProgressChanged();
    }
    const int completed = m_ramRenderedEnd - m_ramZoneStart + m_ramReceivedFrames;
    const int progress = int(std::min<qint64>(100, qint64(100) * completed / (m_ramPlannedEnd - m_ramZoneStart)));
    if (progress != m_ramProgress) {
        m_ramProgress = progress;
        Q_EMIT ramPreviewProgressChanged();
    }
    const auto memory = RamPreviewMemory::read(m_ramLimitBytes);
    if (m_ramRenderedEnd < m_ramPlannedEnd && memory.available() < RamPreviewMemory::chunkOverhead) {
        stopRamProcess(i18n("RAM preview stopped · low memory"));
    }
}

void PreviewManager::stopRamProcess(const QString &message)
{
    m_ramProgressTimer.stop();
    if (m_ramProgress >= 0) {
        m_ramProgress = -1;
        workingPreview = -1;
        Q_EMIT workingPreviewChanged();
        Q_EMIT ramPreviewProgressChanged();
    }
    if (m_ramProcess.state() != QProcess::NotRunning) {
        m_ramStopMessage = message;
        m_ramStopping = true;
        m_ramProcess.kill();
    }
}

void PreviewManager::readRamOutput()
{
    m_ramOutput += m_ramProcess.readAllStandardError();
    if (m_ramStopping || !m_ramActive) {
        m_ramOutput.clear();
        return;
    }
    while (const auto newline = m_ramOutput.indexOf('\n') + 1) {
        const QByteArray line = m_ramOutput.left(newline).trimmed();
        m_ramOutput.remove(0, newline);
        if (line == "RAM_LOW_MEMORY") {
            m_ramStopMessage = i18n("RAM preview stopped · low memory");
        } else if (line.startsWith("START:")) {
            workingPreview = line.mid(6).toInt();
            m_ramReceivedFrames = m_ramProgressFrames = 0;
            Q_EMIT workingPreviewChanged();
            Q_EMIT ramChunkProgressChanged();
        } else if (line.startsWith("FRAMES:")) {
            m_ramReceivedFrames = qBound(0, line.mid(7).toInt(), m_ramChunkLengths.value(workingPreview));
        } else if (line.startsWith("DONE:")) {
            if (!cacheRamChunk(line.mid(5).toInt())) {
                m_ramStopMessage = i18n("RAM preview could not finish the current chunk");
                stopRamProcess(m_ramStopMessage);
                break;
            }
            workingPreview = -1;
            m_ramReceivedFrames = m_ramProgressFrames = 0;
            Q_EMIT workingPreviewChanged();
        } else if (m_errorLog.size() < 16384) {
            m_errorLog += QString::fromLocal8Bit(line) + QLatin1Char('\n');
        }
    }
}

bool PreviewManager::cacheRamChunk(int frame)
{
    const int length = m_ramChunkLengths.value(frame);
    if (frame != m_ramRenderedEnd || length <= 0 || !m_previewTrack || !m_previewTrack->is_blank_at(frame)) {
        return false;
    }
    const QString file = QDir(m_ramDir->path()).filePath(QStringLiteral("%1.nut").arg(frame));
    const qint64 size = QFileInfo(file).size();
    auto &profile = pCore->getProjectProfile();
    const qint64 frameBytes = projectFrameBytes();
    if (size < qint64(length) * frameBytes || size > m_ramLimitBytes - m_ramUsedBytes) {
        qCWarning(KDENLIVE_LOG) << "Unexpected RAM preview file size" << size << "for" << length << "frames at" << frameBytes << "bytes per frame";
        return false;
    }
    Mlt::Producer producer(profile, QStringLiteral("avformat:%1").arg(file).toUtf8().constData());
    if (!producer.is_valid()) {
        qCWarning(KDENLIVE_LOG) << "Cannot open RAM preview file" << file;
        return false;
    }
    // The renderer verifies the frame count. Raw NUT duration is derived from
    // timestamps and may round differently from the planned frame range.
    producer.set("length", length);
    producer.set("out", length - 1);
    producer.set("mlt_service", "avformat-novalidate");
    m_tractor->lock();
    const int clipIndex = m_previewTrack->insert_at(frame, &producer, 1);
    m_previewTrack->consolidate_blanks();
    m_tractor->unlock();
    if (clipIndex < 0) {
        return false;
    }
    m_ramUsedBytes += size;
    m_ramRenderedEnd = frame + length;
    Q_EMIT ramPreviewRangeChanged();
    Q_EMIT previewChunkChanged(frame, length);
    return true;
}

void PreviewManager::finishRamProcess(int exitCode, QProcess::ExitStatus status)
{
    readRamOutput();
    m_ramStopping = false;
    stopRamProcess(QString());
    if (m_ramActive && !m_pendingRamPreview) {
        const bool failed = status != QProcess::NormalExit || exitCode != 0 || m_ramRenderedEnd < m_ramPlannedEnd;
        const bool partial = m_ramRenderedEnd < m_ramRequestedEnd;
        const QString message = !m_ramStopMessage.isEmpty() ? m_ramStopMessage : failed ? i18n("RAM preview rendering failed")
                                                                                       : i18n("RAM preview ready");
        if (failed && m_ramStopMessage.isEmpty()) {
            qCWarning(KDENLIVE_LOG).noquote() << m_ramProcess.errorString() << m_errorLog;
        }
        const QDir directory(m_ramDir->path());
        for (auto it = m_ramChunkLengths.cbegin(); it != m_ramChunkLengths.cend(); ++it) {
            if (it.key() >= m_ramRenderedEnd) {
                QFile::remove(directory.filePath(QStringLiteral("%1.nut").arg(it.key())));
            }
        }
        QFile::remove(directory.filePath(QStringLiteral("preview.mlt")));
        m_ramPlannedEnd = m_ramRenderedEnd;
        Q_EMIT ramPreviewRangeChanged();
        const int cachedFrames = m_ramRenderedEnd - m_ramZoneStart;
        const QString notice = partial ? i18n("%1 · %2 of %3 frames cached", message, cachedFrames, m_ramRequestedEnd - m_ramZoneStart)
                                       : i18n("%1 · %2 frames cached", message, cachedFrames);
        Q_EMIT ramPreviewNotice(notice, failed || partial);
    } else {
        m_ramDir.reset();
    }
    m_ramStopMessage.clear();
    if (m_pendingRamPreview) {
        QTimer::singleShot(0, this, &PreviewManager::startPendingRamPreview);
    }
}

bool PreviewManager::writeScene(const QDir &dir, const QString &scene)
{
    if (!KdenliveSettings::proxypreview() && pCore->currentDoc()->useProxy()) {
        const QString playlist = pCore->projectItemModel()->sceneList(dir.absolutePath(), QString(), m_tractor, -1).first;
        QDomDocument doc;
        doc.setContent(playlist);
        KdenliveDoc::useOriginals(doc);
        return Xml::docContentToFile(doc, scene);
    }
    pCore->currentDoc()->getTimeline(m_uuid)->sceneList(dir.absolutePath(), scene);
    return QFileInfo(scene).size() > 0;
}

void PreviewManager::startPreviewRender()
{
    QMutexLocker lock(&m_previewMutex);
    if (m_ramActive || m_pendingRamPreview || m_dirtyChunks.isEmpty()) {
        return;
    }
    abortRendering();
    m_waitingThumbs.clear();
    m_errorLog.clear();
    const QString scene = m_cacheDir.absoluteFilePath(QStringLiteral("preview.mlt"));
    if (writeScene(m_cacheDir, scene)) {
        m_previewTimer.stop();
        doPreviewRender(scene);
    }
}

void PreviewManager::receivedStderr()
{
    const QStringList results = QString::fromLocal8Bit(m_previewProcess.readAllStandardError()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &result : results) {
        if (result.startsWith(QLatin1String("START:"))) {
            if (m_previewProcess.state() == QProcess::Running) {
                workingPreview = result.mid(6).trimmed().toInt();
                Q_EMIT workingPreviewChanged();
            }
        } else if (result.startsWith(QLatin1String("DONE:"))) {
            const int chunk = result.mid(5).trimmed().toInt();
            const QString fileName = QStringLiteral("%1.%2").arg(chunk).arg(m_extension);
            Q_EMIT previewRender(chunk, m_cacheDir.absoluteFilePath(fileName), 1000 * ++m_processedChunks / m_chunksToRender);
        } else {
            m_errorLog.append(result);
        }
    }
}

void PreviewManager::startRenderer(QProcess &process, const QStringList &args)
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    if (!KdenliveSettings::hwDecoding().isEmpty()) {
        env.insert(QLatin1String("MLT_AVFORMAT_HWACCEL"), KdenliveSettings::hwDecoding());
    }
    process.setProcessEnvironment(env);
    process.start(KdenliveSettings::kdenliverendererpath(), args);
}

void PreviewManager::doPreviewRender(const QString &scene)
{
    if (m_dirtyChunks.isEmpty()) {
        return;
    }
    QMutexLocker lock(&m_dirtyMutex);
    Q_ASSERT(m_previewProcess.state() == QProcess::NotRunning);
    std::sort(m_dirtyChunks.begin(), m_dirtyChunks.end(), chunkSort);
    const QStringList dirtyChunks = getCompressedList(m_dirtyChunks);
    m_chunksToRender = m_dirtyChunks.count();
    m_processedChunks = 0;
    const QStringList args{QStringLiteral("preview-chunks"), scene, m_cacheDir.absolutePath(), dirtyChunks.join(QLatin1Char(',')),
                           QString::number(KdenliveSettings::timelinechunks() - 1), pCore->getCurrentProfilePath(), m_extension,
                           m_consumerParams.join(QLatin1Char(' '))};
    pCore->currentDoc()->previewProgress(0);
    startRenderer(m_previewProcess, args);
    if (m_previewProcess.waitForStarted()) {
        qDebug() << " -  - -STARTING PREVIEW JOBS . . . STARTED: " << args;
    }
}

void PreviewManager::processEnded(int exitCode, QProcess::ExitStatus status)
{
    QFile::remove(m_cacheDir.absoluteFilePath(QStringLiteral("preview.mlt")));
    if (status == QProcess::CrashExit || exitCode != 0) {
        if (pCore->window()) {
            Q_EMIT previewRender(0, m_errorLog, -1);
        }
        if (workingPreview >= 0) {
            m_cacheDir.remove(QStringLiteral("%1.%2").arg(workingPreview).arg(m_extension));
        }
    } else {
        pCore->currentDoc()->previewProgress(1000);
    }
    workingPreview = -1;
    m_warnOnCrash = true;
    Q_EMIT workingPreviewChanged();
    if (m_pendingRamPreview) {
        QTimer::singleShot(0, this, &PreviewManager::startPendingRamPreview);
    }
}

void PreviewManager::slotProcessDirtyChunks()
{
    if (m_dirtyChunks.isEmpty()) {
        return;
    }
    invalidatePreviews();
    if (KdenliveSettings::autopreview()) {
        m_previewTimer.start();
    }
}

void PreviewManager::slotRemoveInvalidUndo(int ix)
{
    QMutexLocker lock(&m_previewMutex);
    if (m_undoDir.dirName() != QLatin1String("undo")) {
        // Make sure we delete correct folder
        return;
    }
    QStringList dirs = m_undoDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    bool ok;
    for (const QString &dir : std::as_const(dirs)) {
        if (dir.toInt(&ok) >= ix && ok) {
            QDir tmp = m_undoDir;
            if (tmp.cd(dir)) {
                tmp.removeRecursively();
            }
        }
    }
}

void PreviewManager::invalidatePreview(int startFrame, int endFrame)
{
    if (m_ramActive || m_pendingRamPreview) {
        clearRamPreview();
        return;
    }
    if (m_previewTrack == nullptr) {
        return;
    }
    int chunkSize = KdenliveSettings::timelinechunks();
    int start = startFrame - startFrame % chunkSize;
    int end = endFrame - endFrame % chunkSize;
    bool timerWasRunning = m_previewGatherTimer.isActive();
    m_previewGatherTimer.stop();
    bool previewWasRunning = m_previewProcess.state() == QProcess::Running;
    bool alreadyRendered = false;
    bool wasInDirtyZone = false;
    if (!m_renderedChunks.isEmpty()) {
        // Check if the invalidated zone was already rendered
        std::sort(m_renderedChunks.begin(), m_renderedChunks.end(), chunkSort);
        if (start <= m_renderedChunks.last().toInt() && end >= m_renderedChunks.first().toInt()) {
            alreadyRendered = true;
        } else if (workingPreview >= start && workingPreview <= end) {
            alreadyRendered = true;
        }
    }
    if (!alreadyRendered && !m_dirtyChunks.isEmpty()) {
        // Check if the invalidate zone is in the current todo list (dirtychunks)
        std::sort(m_dirtyChunks.begin(), m_dirtyChunks.end(), chunkSort);
        if (start <= m_dirtyChunks.last().toInt() && end >= m_dirtyChunks.first().toInt()) {
            wasInDirtyZone = true;
        }
    }
    if (alreadyRendered) {
        if (previewWasRunning) {
            abortRendering();
        }
        m_tractor->lock();
        bool chunksChanged = false;
        QList<int> changedChunks;
        for (int i = start; i <= end; i += chunkSize) {
            if (m_renderedChunks.contains(i)) {
                int ix = m_previewTrack->get_clip_index_at(i);
                if (m_previewTrack->is_blank(ix)) {
                    continue;
                }
                Mlt::Producer *prod = m_previewTrack->replace_with_blank(ix);
                delete prod;
                changedChunks << i;
                QVariant val(i);
                m_renderedChunks.removeAll(val);
                if (!m_dirtyChunks.contains(val)) {
                    QMutexLocker lock(&m_dirtyMutex);
                    m_dirtyChunks << val;
                    chunksChanged = true;
                }
            }
        }
        if (!changedChunks.isEmpty()) {
            m_previewTrack->consolidate_blanks();
        }
        m_tractor->unlock();
        if (!changedChunks.isEmpty()) {
            Q_EMIT renderedChunksChanged();
            for (int frame : std::as_const(changedChunks)) {
                Q_EMIT previewChunkChanged(frame, KdenliveSettings::timelinechunks());
            }
        }
        if (chunksChanged) {
            Q_EMIT dirtyChunksChanged();
        }
    } else if (wasInDirtyZone) {
        // Abort rendering, playlist needs to be recreated
        if (previewWasRunning) {
            abortRendering();
        }
    } else if (!timerWasRunning) {
        // Invalidated zone outside our rendered zones
        return;
    }
    m_previewGatherTimer.start();
}

void PreviewManager::reloadChunks(const QVariantList &chunks)
{
    if (m_previewTrack == nullptr || chunks.isEmpty()) {
        return;
    }
    QList<int> changedChunks;
    m_tractor->lock();
    for (const auto &ix : chunks) {
        if (m_previewTrack->is_blank_at(ix.toInt())) {
            QString fileName = m_cacheDir.absoluteFilePath(QStringLiteral("%1.%2").arg(ix.toInt()).arg(m_extension));
            fileName.prepend(QStringLiteral("avformat:"));
            Mlt::Producer prod(pCore->getProjectProfile(), fileName.toUtf8().constData());
            if (prod.is_valid()) {
                // m_ruler->updatePreview(ix, true);
                prod.set("mlt_service", "avformat-novalidate");
                m_previewTrack->insert_at(ix.toInt(), &prod, 1);
                changedChunks << ix.toInt();
            }
        }
    }
    m_previewTrack->consolidate_blanks();
    m_tractor->unlock();
    for (int frame : std::as_const(changedChunks)) {
        Q_EMIT previewChunkChanged(frame, KdenliveSettings::timelinechunks());
    }
}

void PreviewManager::gotPreviewRender(int frame, const QString &file, int progress)
{
    if (m_previewTrack == nullptr) {
        return;
    }
    if (frame < 0) {
        pCore->currentDoc()->previewProgress(1000);
        return;
    }
    if (file.isEmpty() || progress < 0) {
        pCore->currentDoc()->previewProgress(progress);
        if (progress < 0) {
            if (m_warnOnCrash) {
                pCore->displayMessage(i18n("Preview rendering failed, check your parameters. %1Show details...%2",
                                           QStringLiteral("<a href=\"%1\">").arg(QUrl::toPercentEncoding(file)), QStringLiteral("</a>")),
                                      MltError);
            } else {
                // TODO display info about stopped preview job
            }
        }
        return;
    }
    if (m_previewTrack->is_blank_at(frame)) {
        Mlt::Producer prod(pCore->getProjectProfile(), QStringLiteral("avformat:%1").arg(file).toUtf8().constData());
        const int expectedLength = KdenliveSettings::timelinechunks();
        if (prod.is_valid() && prod.get_length() == expectedLength) {
            m_dirtyMutex.lock();
            m_dirtyChunks.removeAll(QVariant(frame));
            m_dirtyMutex.unlock();
            m_renderedChunks << frame;
            prod.set("mlt_service", "avformat-novalidate");
            m_tractor->lock();
            m_previewTrack->insert_at(frame, &prod, 1);
            m_previewTrack->consolidate_blanks();
            m_tractor->unlock();
            Q_EMIT renderedChunksChanged();
            Q_EMIT previewChunkChanged(frame, KdenliveSettings::timelinechunks());
            pCore->currentDoc()->previewProgress(progress);
            pCore->currentDoc()->setModified(true);
        } else {
            qCDebug(KDENLIVE_LOG) << "* * * INVALID PROD: " << file;
            corruptedChunk(frame, file);
        }
    } else {
        qCDebug(KDENLIVE_LOG) << "* * * NON EMPTY PROD: " << frame;
    }
}

void PreviewManager::corruptedChunk(int frame, const QString &fileName)
{
    Q_EMIT abortPreview();
    m_previewProcess.waitForFinished();
    if (workingPreview >= 0) {
        workingPreview = -1;
        Q_EMIT workingPreviewChanged();
    }
    Q_EMIT previewRender(0, m_errorLog, -1);
    m_cacheDir.remove(fileName);
    if (!m_dirtyChunks.contains(frame)) {
        QMutexLocker lock(&m_dirtyMutex);
        m_dirtyChunks << frame;
        std::sort(m_dirtyChunks.begin(), m_dirtyChunks.end(), chunkSort);
    }
}

int PreviewManager::setOverlayTrack(Mlt::Playlist *overlay)
{
    m_overlayTrack = overlay;
    m_overlayTrack->set("kdenlive:playlistid", "timeline_overlay");
    reconnectTrack();
    return m_previewTrackIndex;
}

void PreviewManager::removeOverlayTrack()
{
    delete m_overlayTrack;
    m_overlayTrack = nullptr;
    reconnectTrack();
}

QPair<QStringList, QStringList> PreviewManager::previewChunks()
{
    // RAM previews are session-only. Never persist their chunk positions in a project.
    if (m_ramActive) {
        return {};
    }
    QMutexLocker lock(&m_dirtyMutex);
    std::sort(m_renderedChunks.begin(), m_renderedChunks.end(), chunkSort);
    const QStringList renderedChunks = getCompressedList(m_renderedChunks);
    std::sort(m_dirtyChunks.begin(), m_dirtyChunks.end(), chunkSort);
    const QStringList dirtyChunks = getCompressedList(m_dirtyChunks);
    lock.unlock();
    return {renderedChunks, dirtyChunks};
}

const QStringList PreviewManager::getCompressedList(const QVariantList items) const
{
    QStringList resultString;
    int lastFrame = -1;
    QString currentString;
    for (const QVariant &frame : items) {
        int current = frame.toInt();
        if (current - KdenliveSettings::timelinechunks() == lastFrame) {
            lastFrame = current;
            if (frame == items.last()) {
                currentString.append(QStringLiteral("-%1").arg(lastFrame));
                resultString << currentString;
                currentString.clear();
            }
            continue;
        }
        if (currentString.isEmpty()) {
            currentString = frame.toString();
        } else if (currentString == QString::number(lastFrame)) {
            // Only one chunk, store it
            resultString << currentString;
            currentString = frame.toString();
        } else {
            // Range, store
            currentString.append(QStringLiteral("-%1").arg(lastFrame));
            resultString << currentString;
            currentString = frame.toString();
        }
        lastFrame = current;
    }
    if (!currentString.isEmpty()) {
        resultString << currentString;
    }
    return resultString;
}

bool PreviewManager::hasOverlayTrack() const
{
    return m_overlayTrack != nullptr;
}

bool PreviewManager::hasPreviewTrack() const
{
    return m_previewTrack != nullptr;
}

int PreviewManager::addedTracks() const
{
    if (m_previewTrack && m_previewEnabled) {
        if (m_overlayTrack) {
            return 2;
        }
        return 1;
    } else if (m_overlayTrack) {
        return 1;
    }
    return -1;
}

bool PreviewManager::isRunning() const
{
    return workingPreview >= 0 || m_previewProcess.state() != QProcess::NotRunning || m_ramProcess.state() != QProcess::NotRunning
        || m_pendingRamPreview.has_value();
}
