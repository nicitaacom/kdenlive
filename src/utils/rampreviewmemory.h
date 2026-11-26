/*
    SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/

#pragma once

#include <QFile>
#include <QStorageInfo>
#include <algorithm>

struct RamPreviewMemory
{
    static constexpr qint64 MiB = 1024 * 1024;
    static constexpr qint64 chunkOverhead = MiB;
    static constexpr qint64 systemReserve = 1024 * MiB;

    qint64 availableRam = 0;
    qint64 sharedMemory = 0;
    qint64 limit = 0;

    qint64 usableRam() const { return std::max(qint64(0), availableRam - systemReserve); }
    qint64 available() const { return std::min(usableRam(), sharedMemory); }
    qint64 budget() const { return std::min(available(), limit); }

    static RamPreviewMemory read(qint64 limitBytes)
    {
        RamPreviewMemory result;
        result.limit = limitBytes;
#if defined(Q_OS_LINUX)
        QFile memoryInfo(QStringLiteral("/proc/meminfo"));
        if (memoryInfo.open(QIODevice::ReadOnly)) {
            for (const QByteArray &line : memoryInfo.readAll().split('\n')) {
                if (line.startsWith("MemAvailable:")) {
                    result.availableRam = line.mid(sizeof("MemAvailable:") - 1).trimmed().split(' ').first().toLongLong() * 1024;
                    break;
                }
            }
        }
        const QStorageInfo storage(QStringLiteral("/dev/shm"));
        if (storage.isValid() && storage.fileSystemType() == QByteArrayLiteral("tmpfs")) {
            result.sharedMemory = std::max(qint64(0), storage.bytesAvailable());
        }
#endif
        return result;
    }
};
