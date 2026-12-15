// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QString>

// Where things live in the cloud folder (paths are relative to the backend root).
namespace Sync::Remote {
inline QString index() { return "index.json"; }
inline QString device(const QString& id) { return "devices/" + id + ".json"; }
inline QString instanceDir(const QString& uuid) { return "instances/" + uuid; }
inline QString manifest(const QString& uuid) { return instanceDir(uuid) + "/manifest.json"; }
inline QString historyDir(const QString& uuid) { return instanceDir(uuid) + "/history"; }
inline QString history(const QString& uuid, qint64 rev) { return historyDir(uuid) + "/" + QString::number(rev) + ".json"; }
inline QString lock(const QString& uuid) { return instanceDir(uuid) + "/lock.json"; }
inline QString playtimeDir(const QString& uuid) { return instanceDir(uuid) + "/playtime"; }
inline QString playtime(const QString& uuid, const QString& entryId) { return playtimeDir(uuid) + "/" + entryId + ".json"; }
inline QString sessionsDir(const QString& uuid) { return instanceDir(uuid) + "/sessions"; }
inline QString sessionsDeviceDir(const QString& uuid, const QString& deviceId) { return sessionsDir(uuid) + "/" + deviceId; }
inline QString sessionsMonth(const QString& uuid, const QString& deviceId, const QString& month)
{
    return sessionsDeviceDir(uuid, deviceId) + "/" + month + ".json";
}
inline constexpr int kHistoryKeep = 5;
}  // namespace Sync::Remote
