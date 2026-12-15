// SPDX-License-Identifier: GPL-3.0-only
#include "PlaySessions.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>
#include <QTimeZone>
#include <algorithm>

#include "RemoteLayout.h"

namespace Sync {

// ---------------------------------------------------------------- PlaySession

qint64 PlaySession::segmentSeconds() const
{
    qint64 ms = 0;
    for (const auto& s : segments)
        ms += s.ms();
    return qMin(seconds, ms / 1000);
}

QJsonObject PlaySession::toJson() const
{
    QJsonArray segs;
    for (const auto& s : segments)
        segs.append(QJsonObject{ { "kind", PlaySegment::kindName(s.kind) }, { "target", s.target }, { "start", s.start }, { "end", s.end } });
    QJsonObject o{ { "id", id },         { "instanceUuid", instanceUuid }, { "instanceName", instanceName },
                   { "deviceId", deviceId }, { "deviceName", deviceName },   { "start", start },
                   { "end", end },       { "seconds", seconds },           { "segments", segs } };
    if (!gameVersion.isEmpty())
        o.insert("gameVersion", gameVersion);
    return o;
}

bool PlaySession::fromJson(const QJsonObject& o, PlaySession& out)
{
    out = {};
    out.id = o.value("id").toString();
    out.instanceUuid = o.value("instanceUuid").toString();
    out.instanceName = o.value("instanceName").toString();
    out.deviceId = o.value("deviceId").toString();
    out.deviceName = o.value("deviceName").toString();
    out.gameVersion = o.value("gameVersion").toString();
    out.start = o.value("start").toInteger();
    out.end = o.value("end").toInteger();
    out.seconds = qMax<qint64>(0, o.value("seconds").toInteger());
    for (const auto& v : o.value("segments").toArray()) {
        const auto so = v.toObject();
        PlaySegment s;
        s.kind = so.value("kind").toString() == "multiplayer" ? PlaySegment::Kind::Multiplayer : PlaySegment::Kind::Singleplayer;
        s.target = so.value("target").toString();
        s.start = so.value("start").toInteger();
        s.end = so.value("end").toInteger();
        out.segments << s;
    }
    return !out.id.isEmpty() && out.start > 0 && out.end >= out.start;
}

QString PlaySession::monthKey() const
{
    return QDateTime::fromMSecsSinceEpoch(start, QTimeZone::UTC).toString("yyyy-MM");
}

QByteArray sessionsToBytes(const QList<PlaySession>& list)
{
    QJsonArray a;
    for (const auto& s : list)
        a.append(s.toJson());
    return QJsonDocument(QJsonObject{ { "format", 1 }, { "sessions", a } }).toJson(QJsonDocument::Compact);
}

QList<PlaySession> sessionsFromBytes(const QByteArray& data)
{
    QList<PlaySession> out;
    const auto doc = QJsonDocument::fromJson(data);
    const auto arr = doc.isArray() ? doc.array() : doc.object().value("sessions").toArray();
    for (const auto& v : arr) {
        PlaySession s;
        if (PlaySession::fromJson(v.toObject(), s))
            out << s;
    }
    return out;
}

QString normalizeServerAddress(const QString& host, int port)
{
    QString h = host.trimmed().toLower();
    while (h.endsWith('.'))
        h.chop(1);
    if (port > 0 && port != 25565)
        return h + ":" + QString::number(port);
    return h;
}

// ---------------------------------------------------------------- tracker

namespace {
// ConnectScreen: "Connecting to mc.example.net, 25565" (all versions since 1.7)
const QRegularExpression kConnect(QStringLiteral(R"(Connecting to ([^\s,]+), ?(\d{1,5})\b)"));
// Integrated server start: "Starting integrated minecraft server version 1.21"
const QRegularExpression kIntegrated(QStringLiteral(R"(Starting integrated minecraft server version)"), QRegularExpression::CaseInsensitiveOption);
// "Saving chunks for level 'ServerLevel[My World]'/minecraft:overworld" (1.17+),
// "Saving chunks for level 'My World'/overworld" (older), "Preparing level "My World""
const QRegularExpression kLevel(QStringLiteral(R"(ServerLevel\[(.+?)\]'|Saving chunks for level '(?!ServerLevel\[)([^']+)'/|Preparing level \"([^\"]+)\")"));
// Integrated server shutdown when leaving the world
const QRegularExpression kStopServer(QStringLiteral(R"(\bStopping (singleplayer )?server\b)"));
// Leaving a server back to the menus, where the game says so
const QRegularExpression kDisconnect(QStringLiteral(R"(Client disconnected with reason|Disconnected from server|Lost connection to server)"),
                                     QRegularExpression::CaseInsensitiveOption);

bool isChat(const QString& line)
{
    return line.contains(QLatin1String("[CHAT]")) || line.contains(QLatin1String("[System] [CHAT]"));
}
}  // namespace

void PlaySessionTracker::begin(qint64 nowMs)
{
    m_active = true;
    m_open = false;
    m_segments.clear();
    Q_UNUSED(nowMs)
}

void PlaySessionTracker::closeOpen(qint64 nowMs)
{
    if (m_open && !m_segments.isEmpty())
        m_segments.last().end = qMax(m_segments.last().start, nowMs);
    m_open = false;
}

void PlaySessionTracker::feedLine(qint64 nowMs, const QString& line)
{
    if (!m_active || isChat(line))
        return;
    if (auto m = kConnect.match(line); m.hasMatch()) {
        closeOpen(nowMs);
        PlaySegment s;
        s.kind = PlaySegment::Kind::Multiplayer;
        s.target = normalizeServerAddress(m.captured(1), m.captured(2).toInt());
        s.start = s.end = nowMs;
        m_segments << s;
        m_open = true;
        return;
    }
    if (kIntegrated.match(line).hasMatch()) {
        closeOpen(nowMs);
        PlaySegment s;
        s.kind = PlaySegment::Kind::Singleplayer;
        s.start = s.end = nowMs;
        m_segments << s;
        m_open = true;
        return;
    }
    if (auto m = kLevel.match(line); m.hasMatch()) {
        QString name = m.captured(1);
        if (name.isEmpty())
            name = m.captured(2);
        if (name.isEmpty())
            name = m.captured(3);
        // the newest singleplayer segment takes the name, also when the name only
        // shows while the world is saved on the way out
        for (int i = m_segments.size() - 1; i >= 0; i--) {
            auto& seg = m_segments[i];
            if (seg.kind != PlaySegment::Kind::Singleplayer)
                continue;
            if (seg.target.isEmpty())
                seg.target = name.trimmed();
            break;
        }
        return;
    }
    if (m_open && !m_segments.isEmpty()) {
        const auto kind = m_segments.last().kind;
        if (kind == PlaySegment::Kind::Singleplayer && kStopServer.match(line).hasMatch())
            closeOpen(nowMs);
        else if (kind == PlaySegment::Kind::Multiplayer && kDisconnect.match(line).hasMatch())
            closeOpen(nowMs);
    }
}

QList<PlaySegment> PlaySessionTracker::finish(qint64 nowMs)
{
    closeOpen(nowMs);
    m_active = false;
    auto out = m_segments;
    m_segments.clear();
    // drop zero-length noise (e.g. a failed connection attempt that was replaced at once)
    out.erase(std::remove_if(out.begin(), out.end(), [](const PlaySegment& s) { return s.ms() < 1000; }), out.end());
    return out;
}

// ---------------------------------------------------------------- local store

namespace {
QByteArray readAll(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return f.readAll();
}
bool writeAll(const QString& path, const QByteArray& data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(data);
    return f.commit();
}
}  // namespace

SessionStore::SessionStore(const QString& instanceRoot) : m_dir(dirFor(instanceRoot)) {}

QString SessionStore::path(const QString& name) const
{
    return m_dir + "/" + name;
}

QList<PlaySession> SessionStore::own() const
{
    return sessionsFromBytes(readAll(path("sessions.json")));
}

bool SessionStore::clearOwn()
{
    return writeAll(path("sessions.json"), sessionsToBytes({}));
}

bool SessionStore::appendOwn(const PlaySession& s)
{
    auto list = own();
    for (const auto& e : list)
        if (e.id == s.id)
            return true;
    list << s;
    return writeAll(path("sessions.json"), sessionsToBytes(list));
}

QList<PlaySession> SessionStore::others() const
{
    QList<PlaySession> out;
    const auto devices = QJsonDocument::fromJson(readAll(path("others.json"))).object();
    for (const auto& dev : devices) {
        const auto months = dev.toObject();
        for (const auto& m : months) {
            for (const auto& v : m.toObject().value("sessions").toArray()) {
                PlaySession s;
                if (PlaySession::fromJson(v.toObject(), s))
                    out << s;
            }
        }
    }
    return out;
}

QHash<QString, QHash<QString, QString>> SessionStore::othersVersions() const
{
    QHash<QString, QHash<QString, QString>> out;
    const auto devices = QJsonDocument::fromJson(readAll(path("others.json"))).object();
    for (auto d = devices.begin(); d != devices.end(); ++d) {
        const auto months = d.value().toObject();
        for (auto m = months.begin(); m != months.end(); ++m)
            out[d.key()][m.key()] = m.value().toObject().value("version").toString();
    }
    return out;
}

bool SessionStore::replaceOthersMonth(const QString& deviceId, const QString& month, const QString& version, const QList<PlaySession>& sessions)
{
    auto root = QJsonDocument::fromJson(readAll(path("others.json"))).object();
    auto dev = root.value(deviceId).toObject();
    QJsonArray arr;
    for (const auto& s : sessions)
        arr.append(s.toJson());
    dev.insert(month, QJsonObject{ { "version", version }, { "sessions", arr } });
    root.insert(deviceId, dev);
    return writeAll(path("others.json"), QJsonDocument(root).toJson(QJsonDocument::Compact));
}

bool SessionStore::dropOthersMonth(const QString& deviceId, const QString& month)
{
    auto root = QJsonDocument::fromJson(readAll(path("others.json"))).object();
    auto dev = root.value(deviceId).toObject();
    if (month.isEmpty())
        dev = {};
    else
        dev.remove(month);
    if (dev.isEmpty())
        root.remove(deviceId);
    else
        root.insert(deviceId, dev);
    return writeAll(path("others.json"), QJsonDocument(root).toJson(QJsonDocument::Compact));
}

QHash<QString, QString> SessionStore::uploaded() const
{
    QHash<QString, QString> out;
    const auto o = QJsonDocument::fromJson(readAll(path("uploaded.json"))).object();
    for (auto it = o.begin(); it != o.end(); ++it)
        out.insert(it.key(), it.value().toString());
    return out;
}

bool SessionStore::setUploaded(const QHash<QString, QString>& m)
{
    QJsonObject o;
    for (auto it = m.cbegin(); it != m.cend(); ++it)
        o.insert(it.key(), it.value());
    return writeAll(path("uploaded.json"), QJsonDocument(o).toJson(QJsonDocument::Compact));
}

QByteArray SessionStore::ledgerSnapshot() const
{
    return readAll(path("ledger.json"));
}

bool SessionStore::setLedgerSnapshot(const QByteArray& data)
{
    return writeAll(path("ledger.json"), data);
}

void SessionStore::clearCloudState()
{
    QFile::remove(path("others.json"));
    QFile::remove(path("uploaded.json"));
    QFile::remove(path("ledger.json"));
}

// ---------------------------------------------------------------- cloud

Result SessionLedger::publishOwn(CloudBackend& b, const QString& uuid, const QString& deviceId, SessionStore& store)
{
    QHash<QString, QList<PlaySession>> byMonth;
    for (const auto& s : store.own())
        if (s.instanceUuid == uuid)  // a copied instance keeps its old sessions to itself
            byMonth[s.monthKey()] << s;
    auto done = store.uploaded();
    // months uploaded before that now have nothing (playtime was reset) are emptied
    for (auto it = done.cbegin(); it != done.cend(); ++it)
        if (!byMonth.contains(it.key()))
            byMonth.insert(it.key(), {});
    bool changed = false;
    Result result = Result::success();
    for (auto it = byMonth.begin(); it != byMonth.end(); ++it) {
        auto list = it.value();
        std::sort(list.begin(), list.end(), [](const PlaySession& a, const PlaySession& c) { return a.start < c.start; });
        const QByteArray data = sessionsToBytes(list);
        const QString sum = md5Hex(data);
        if (done.value(it.key()) == sum)
            continue;
        auto r = b.put(Remote::sessionsMonth(uuid, deviceId, it.key()), data);
        if (!r.ok()) {
            result = r;
            break;
        }
        done.insert(it.key(), sum);
        changed = true;
    }
    if (changed)
        store.setUploaded(done);
    return result;
}

Result SessionLedger::fetchOthers(CloudBackend& b, const QString& uuid, const QString& deviceId, SessionStore& store)
{
    const auto known = store.othersVersions();
    QList<RemoteEntry> devices;
    auto r = b.list(Remote::sessionsDir(uuid), devices);
    if (r.status == Status::NotFound)
        devices.clear();
    else if (!r.ok())
        return r;

    QSet<QString> seenDevices;
    for (const auto& d : devices) {
        if (!d.isDir || d.name == deviceId)
            continue;
        seenDevices.insert(d.name);
        QList<RemoteEntry> files;
        auto l = b.list(Remote::sessionsDeviceDir(uuid, d.name), files);
        if (l.status == Status::NotFound)
            continue;
        if (!l.ok())
            return l;
        QSet<QString> seenMonths;
        for (const auto& f : files) {
            if (f.isDir || !f.name.endsWith(".json"))
                continue;
            const QString month = f.name.chopped(5);
            seenMonths.insert(month);
            const QString version = f.etag.isEmpty() ? QString("%1:%2").arg(f.size).arg(f.modified) : f.etag;
            if (known.value(d.name).value(month) == version)
                continue;
            QByteArray data;
            auto g = b.get(Remote::sessionsMonth(uuid, d.name, month), data);
            if (g.status == Status::NotFound)
                continue;
            if (!g.ok())
                return g;
            QList<PlaySession> list;
            for (const auto& s : sessionsFromBytes(data))
                if (s.deviceId == d.name)  // a PC only speaks for itself
                    list << s;
            store.replaceOthersMonth(d.name, month, version, list);
        }
        for (const auto& month : known.value(d.name).keys())
            if (!seenMonths.contains(month))
                store.dropOthersMonth(d.name, month);
    }
    for (const auto& dev : known.keys())
        if (!seenDevices.contains(dev))
            store.dropOthersMonth(dev, {});
    return Result::success();
}

}  // namespace Sync
