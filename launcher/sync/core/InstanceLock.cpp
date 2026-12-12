// SPDX-License-Identifier: GPL-3.0-only
#include "InstanceLock.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>

#include "RemoteLayout.h"

namespace Sync {

namespace {
QByteArray toBytes(const LockInfo& l)
{
    return QJsonDocument(QJsonObject{ { "deviceId", l.deviceId },
                                      { "deviceName", l.deviceName },
                                      { "since", l.since },
                                      { "heartbeat", l.heartbeat } })
        .toJson();
}
bool fromBytes(const QByteArray& b, LockInfo& l)
{
    auto doc = QJsonDocument::fromJson(b);
    if (!doc.isObject())
        return false;
    auto o = doc.object();
    l.deviceId = o.value("deviceId").toString();
    l.deviceName = o.value("deviceName").toString();
    l.since = o.value("since").toInteger();
    l.heartbeat = o.value("heartbeat").toInteger();
    return !l.deviceId.isEmpty();
}
}  // namespace

bool InstanceLock::isStale(const LockInfo& l, qint64 nowMs)
{
    return nowMs - qMax(l.since, l.heartbeat) > kStaleMs;
}

Result InstanceLock::read(CloudBackend& b, const QString& uuid, LockInfo& out, bool& exists)
{
    QByteArray data;
    auto r = b.get(Remote::lock(uuid), data);
    exists = false;
    if (r.status == Status::NotFound)
        return Result::success();
    if (!r.ok())
        return r;
    exists = fromBytes(data, out);
    return Result::success();
}

InstanceLock::Outcome InstanceLock::acquire(CloudBackend& b, const QString& uuid, const LockInfo& me, LockInfo* holder, QString* error)
{
    const QString path = Remote::lock(uuid);
    for (int attempt = 0; attempt < 3; attempt++) {
        const QString createOnly;
        auto r = b.put(path, toBytes(me), &createOnly);
        if (r.ok())
            return Outcome::Acquired;
        if (r.status != Status::Conflict) {
            if (error)
                *error = r.error;
            return Outcome::Failed;
        }
        RemoteEntry st;
        auto s = b.stat(path, st);
        if (s.status == Status::NotFound)
            continue;  // released meanwhile
        QByteArray data;
        auto g = b.get(path, data);
        if (g.status == Status::NotFound)
            continue;
        if (!s.ok() || !g.ok()) {
            if (error)
                *error = s.ok() ? g.error : s.error;
            return Outcome::Failed;
        }
        LockInfo cur;
        const bool valid = fromBytes(data, cur);
        if (valid && cur.deviceId != me.deviceId && !isStale(cur, QDateTime::currentMSecsSinceEpoch())) {
            if (holder)
                *holder = cur;
            return Outcome::HeldByOther;
        }
        // ours, stale or garbage: take it over if it hasn't changed meanwhile
        auto o = b.put(path, toBytes(me), &st.etag);
        if (o.ok())
            return Outcome::Acquired;
        if (o.status != Status::Conflict) {
            if (error)
                *error = o.error;
            return Outcome::Failed;
        }
    }
    if (error)
        *error = QStringLiteral("The cloud lock kept changing; try again.");
    return Outcome::Failed;
}

Result InstanceLock::release(CloudBackend& b, const QString& uuid, const QString& deviceId)
{
    LockInfo cur;
    bool exists = false;
    auto r = read(b, uuid, cur, exists);
    if (!r.ok())
        return r;
    if (!exists || cur.deviceId != deviceId)
        return Result::success();
    r = b.remove(Remote::lock(uuid));
    return r.status == Status::NotFound ? Result::success() : r;
}

}  // namespace Sync
