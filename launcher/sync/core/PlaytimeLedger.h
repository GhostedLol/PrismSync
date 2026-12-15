// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QList>

#include "backends/CloudBackend.h"

namespace Sync {

// Universal playtime: each device writes only its own entry per instance, so two
// PCs never overwrite each other. The total is the sum of every entry.
struct PlaytimeEntry {
    QString id;        // device id, or "imported-<device>-<date>" for old Prism totals
    QString deviceId;
    QString deviceName;
    QString kind = "device";  // device | imported
    qint64 seconds = 0;
    qint64 updatedAt = 0;  // ms since epoch
    QByteArray toBytes() const;
    static bool fromBytes(const QByteArray& b, PlaytimeEntry& out);
};

class PlaytimeLedger {
   public:
    static Result publish(CloudBackend& b, const QString& uuid, const PlaytimeEntry& e);
    static Result fetchAll(CloudBackend& b, const QString& uuid, QList<PlaytimeEntry>& out);
    static qint64 total(const QList<PlaytimeEntry>& all);
    // Everything not written by this device (its live entry and its imports excluded).
    static qint64 othersTotal(const QList<PlaytimeEntry>& all, const QString& deviceId);
    static QString importedId(const QString& deviceId, qint64 whenMs);
    // Kept next to an instance so the stats page knows every PC's total offline.
    static QByteArray snapshot(const QList<PlaytimeEntry>& all);
    static QList<PlaytimeEntry> fromSnapshot(const QByteArray& data);
};

}  // namespace Sync
