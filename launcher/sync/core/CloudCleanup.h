// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QList>
#include <QMap>
#include <functional>

#include "backends/CloudBackend.h"

namespace Sync {

// Finds stored files (blobs) that no instance needs any more, such as mod jars that
// are now synced as download links, or caches that were switched off. Scanning only
// reads; nothing is deleted until removeUnused() is called with the scan's result.
struct CleanupScan {
    struct Blob {
        QString path;
        qint64 size = 0;
    };
    QList<Blob> unused;
    qint64 unusedBytes = 0;
    int keptFiles = 0;
    qint64 keptBytes = 0;
    int recentSkipped = 0;            // unused but too new to touch (another PC may be mid-sync)
    QMap<QString, qint64> instanceRevs;  // uuid -> manifest rev at scan time
    QString deviceId;
};

class CloudCleanup {
   public:
    static constexpr qint64 kMinAgeMs = 24LL * 60 * 60 * 1000;
    using ProgressFn = std::function<void(const QString&, qint64, qint64)>;

    // Fails (and finds nothing) if any instance can't be read or another PC holds a lock.
    static Result scan(CloudBackend& b,
                       const QString& myDeviceId,
                       CleanupScan& out,
                       const ProgressFn& progress = {},
                       qint64 nowMs = 0,
                       qint64 minAgeMs = kMinAgeMs);

    // Deletes the scan's unused files, after checking that no instance changed since the
    // scan (otherwise nothing is deleted and the caller should scan again).
    static Result removeUnused(CloudBackend& b,
                               const CleanupScan& scan,
                               int* removed,
                               qint64* removedBytes,
                               const ProgressFn& progress = {});
};

}  // namespace Sync
