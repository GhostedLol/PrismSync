// SPDX-License-Identifier: GPL-3.0-only
#include "PlaytimeLedger.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimeZone>

#include "RemoteLayout.h"

namespace Sync {

QByteArray PlaytimeEntry::toBytes() const
{
    QJsonObject o{ { "id", id },           { "deviceId", deviceId },   { "deviceName", deviceName },
                   { "kind", kind },       { "seconds", seconds },     { "updatedAt", updatedAt } };
    return QJsonDocument(o).toJson(QJsonDocument::Indented);
}

bool PlaytimeEntry::fromBytes(const QByteArray& b, PlaytimeEntry& out)
{
    QJsonParseError err;
    auto doc = QJsonDocument::fromJson(b, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return false;
    auto o = doc.object();
    out.id = o.value("id").toString();
    out.deviceId = o.value("deviceId").toString();
    out.deviceName = o.value("deviceName").toString();
    out.kind = o.value("kind").toString("device");
    out.seconds = qMax<qint64>(0, o.value("seconds").toInteger());
    out.updatedAt = o.value("updatedAt").toInteger();
    return !out.id.isEmpty();
}

Result PlaytimeLedger::publish(CloudBackend& b, const QString& uuid, const PlaytimeEntry& e)
{
    return b.put(Remote::playtime(uuid, e.id), e.toBytes());
}

Result PlaytimeLedger::fetchAll(CloudBackend& b, const QString& uuid, QList<PlaytimeEntry>& out)
{
    out.clear();
    QList<RemoteEntry> files;
    auto r = b.list(Remote::playtimeDir(uuid), files);
    if (r.status == Status::NotFound)
        return Result::success();
    if (!r.ok())
        return r;
    for (const auto& f : files) {
        if (f.isDir || !f.name.endsWith(".json"))
            continue;
        QByteArray data;
        auto g = b.get(Remote::playtimeDir(uuid) + "/" + f.name, data);
        if (g.status == Status::NotFound)
            continue;
        if (!g.ok())
            return g;
        PlaytimeEntry e;
        if (PlaytimeEntry::fromBytes(data, e))
            out << e;
    }
    return Result::success();
}

qint64 PlaytimeLedger::total(const QList<PlaytimeEntry>& all)
{
    qint64 t = 0;
    for (const auto& e : all)
        t += e.seconds;
    return t;
}

qint64 PlaytimeLedger::othersTotal(const QList<PlaytimeEntry>& all, const QString& deviceId)
{
    qint64 t = 0;
    for (const auto& e : all)
        if (e.deviceId != deviceId)
            t += e.seconds;
    return t;
}

QString PlaytimeLedger::importedId(const QString& deviceId, qint64 whenMs)
{
    return "imported-" + deviceId + "-" + QDateTime::fromMSecsSinceEpoch(whenMs, QTimeZone::UTC).toString("yyyyMMdd");
}

QByteArray PlaytimeLedger::snapshot(const QList<PlaytimeEntry>& all)
{
    QJsonArray a;
    for (const auto& e : all)
        a.append(QJsonDocument::fromJson(e.toBytes()).object());
    return QJsonDocument(a).toJson(QJsonDocument::Compact);
}

QList<PlaytimeEntry> PlaytimeLedger::fromSnapshot(const QByteArray& data)
{
    QList<PlaytimeEntry> out;
    for (const auto& v : QJsonDocument::fromJson(data).array()) {
        PlaytimeEntry e;
        if (PlaytimeEntry::fromBytes(QJsonDocument(v.toObject()).toJson(), e))
            out << e;
    }
    return out;
}

}  // namespace Sync
