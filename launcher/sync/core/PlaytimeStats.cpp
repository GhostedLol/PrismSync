// SPDX-License-Identifier: GPL-3.0-only
#include "PlaytimeStats.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QHash>
#include <QLocale>
#include <QSet>
#include <algorithm>
#include <functional>

namespace Sync {

QString unknownWorldLabel()
{
    return QCoreApplication::translate("PlaytimeStats", "Unknown world");
}

namespace {

QString tr(const char* s)
{
    return QCoreApplication::translate("PlaytimeStats", s);
}

struct Acc {
    StatRow row;
    QSet<QString> sessionIds;
};

class Table {
   public:
    StatRow& add(const QString& key, const QString& label, const QString& detail, qint64 seconds, const PlaySession* s, qint64 stretch)
    {
        auto& a = m_rows[key];
        if (a.row.key.isEmpty()) {
            a.row.key = key;
            a.row.label = label;
            a.row.detail = detail;
        }
        a.row.seconds += seconds;
        if (s) {
            if (!a.sessionIds.contains(s->id)) {
                a.sessionIds.insert(s->id);
                a.row.sessions++;
            }
            a.row.lastPlayed = qMax(a.row.lastPlayed, s->end);
            a.row.longest = qMax(a.row.longest, stretch);
        }
        return a.row;
    }
    QList<StatRow> rows() const
    {
        QList<StatRow> out;
        for (const auto& a : m_rows)
            if (a.row.seconds > 0 || a.row.sessions > 0)
                out << a.row;
        return out;
    }

   private:
    QHash<QString, Acc> m_rows;
};

void sortBySeconds(QList<StatRow>& rows)
{
    std::sort(rows.begin(), rows.end(), [](const StatRow& a, const StatRow& b) {
        if (a.seconds != b.seconds)
            return a.seconds > b.seconds;
        return a.label.localeAwareCompare(b.label) < 0;
    });
}

void sortByKeyDesc(QList<StatRow>& rows)
{
    std::sort(rows.begin(), rows.end(), [](const StatRow& a, const StatRow& b) { return a.sortKey > b.sortKey; });
}

void sortByKeyAsc(QList<StatRow>& rows)
{
    std::sort(rows.begin(), rows.end(), [](const StatRow& a, const StatRow& b) { return a.sortKey < b.sortKey; });
}

// Spreads a session's seconds over the local-time buckets its wall time touched.
// bucketStart(t) gives the start of the bucket holding t, nextBucket(b) the one after.
void spread(const PlaySession& s,
            const std::function<QDateTime(const QDateTime&)>& bucketStart,
            const std::function<QDateTime(const QDateTime&)>& nextBucket,
            const std::function<void(const QDateTime& bucket, qint64 seconds)>& add)
{
    const QDateTime start = QDateTime::fromMSecsSinceEpoch(s.start);
    const QDateTime end = QDateTime::fromMSecsSinceEpoch(qMax(s.start, s.end));
    const qint64 wall = start.msecsTo(end);
    if (wall <= 0 || s.seconds <= 0) {
        add(bucketStart(start), s.seconds);
        return;
    }
    qint64 given = 0;
    QDateTime b = bucketStart(start);
    while (b < end) {
        const QDateTime n = nextBucket(b);
        const QDateTime from = qMax(b, start);
        const QDateTime to = qMin(n, end);
        const qint64 part = from.msecsTo(to);
        if (part > 0) {
            qint64 secs = s.seconds * part / wall;
            if (to == end)
                secs = s.seconds - given;  // rounding goes to the last bucket
            given += secs;
            add(b, secs);
        }
        b = n;
    }
}

QDateTime dayStart(const QDateTime& t)
{
    return QDateTime(t.date(), QTime(0, 0));
}

QDateTime weekStart(const QDateTime& t)
{
    return QDateTime(t.date().addDays(1 - t.date().dayOfWeek()), QTime(0, 0));
}

QDateTime hourStart(const QDateTime& t)
{
    return QDateTime(t.date(), QTime(t.time().hour(), 0));
}

}  // namespace

QString sessionWhere(const PlaySession& s)
{
    QHash<QString, qint64> ms;
    QString best;
    for (const auto& seg : s.segments) {
        const QString t = seg.target.isEmpty() ? unknownWorldLabel() : seg.target;
        ms[t] += seg.ms();
        if (best.isEmpty() || ms[t] > ms[best])
            best = t;
    }
    if (best.isEmpty())
        return tr("Menus only");
    const int others = ms.size() - 1;
    return others > 0 ? tr("%1 (+%2 more)").arg(best).arg(others) : best;
}

QHash<QString, qint64> detailedSecondsByDevice(const QList<PlaySession>& sessions, const QString& instanceUuid)
{
    QHash<QString, qint64> out;
    for (const auto& s : sessions)
        if (s.instanceUuid == instanceUuid)
            out[s.deviceId] += s.seconds;
    return out;
}

PlaytimeReport computePlaytime(const QList<PlaySession>& sessions, const QList<UndetailedTime>& undetailed, const PlaytimeFilter& filter)
{
    PlaytimeReport r;
    Table inst, server, world, device, version, day, week, hour, weekday;
    QSet<QString> seen;
    QSet<QDate> days;
    const QLocale loc;

    for (const auto& s : sessions) {
        if (seen.contains(s.id))
            continue;
        seen.insert(s.id);
        if (!filter.instanceUuid.isEmpty() && s.instanceUuid != filter.instanceUuid)
            continue;
        if (filter.fromMs > 0 && s.end <= filter.fromMs)
            continue;
        if (filter.toMs > 0 && s.start >= filter.toMs)
            continue;

        r.sessions << s;
        r.sessionCount++;
        r.detailedSeconds += s.seconds;
        r.firstPlayed = r.firstPlayed == 0 ? s.start : qMin(r.firstPlayed, s.start);
        r.lastPlayed = qMax(r.lastPlayed, s.end);
        if (s.seconds > r.longestSession) {
            r.longestSession = s.seconds;
            r.longestSessionWhere = sessionWhere(s);
            r.longestSessionAt = s.start;
        }

        inst.add(s.instanceUuid, s.instanceName.isEmpty() ? s.instanceUuid : s.instanceName, {}, s.seconds, &s, s.seconds);
        device.add(s.deviceId, s.deviceName.isEmpty() ? s.deviceId : s.deviceName, {}, s.seconds, &s, s.seconds);
        version.add(s.gameVersion, s.gameVersion.isEmpty() ? tr("Unknown version") : s.gameVersion, {}, s.seconds, &s, s.seconds);

        // where the time went, clipped to the session and to its counted seconds
        QHash<QString, qint64> perTarget;  // key -> seconds in this session
        qint64 placed = 0;
        for (const auto& seg : s.segments) {
            const qint64 from = qMax(seg.start, s.start);
            const qint64 to = qMin(seg.end, s.end);
            qint64 secs = qMax<qint64>(0, to - from) / 1000;
            secs = qMin(secs, s.seconds - placed);
            if (secs <= 0)
                continue;
            placed += secs;
            if (seg.kind == PlaySegment::Kind::Multiplayer) {
                r.multiplayerSeconds += secs;
                perTarget["m\n" + seg.target] += secs;
            } else {
                r.singleplayerSeconds += secs;
                perTarget["s\n" + s.instanceUuid + "\n" + seg.target] += secs;
            }
        }
        r.menuSeconds += s.seconds - placed;
        for (auto it = perTarget.cbegin(); it != perTarget.cend(); ++it) {
            const auto parts = it.key().split('\n');
            if (parts[0] == "m") {
                server.add(it.key(), parts[1], {}, it.value(), &s, it.value());
            } else {
                const QString name = parts[2].isEmpty() ? unknownWorldLabel() : parts[2];
                world.add(it.key(), name, s.instanceName, it.value(), &s, it.value());
            }
        }

        spread(s, dayStart, [](const QDateTime& b) { return QDateTime(b.date().addDays(1), QTime(0, 0)); },
               [&](const QDateTime& b, qint64 secs) {
                   days.insert(b.date());
                   auto& row = day.add(b.date().toString(Qt::ISODate), loc.toString(b.date(), QLocale::ShortFormat), {}, secs, &s, secs);
                   row.sortKey = b.toMSecsSinceEpoch();
               });
        spread(s, weekStart, [](const QDateTime& b) { return QDateTime(b.date().addDays(7), QTime(0, 0)); },
               [&](const QDateTime& b, qint64 secs) {
                   auto& row = week.add(b.date().toString(Qt::ISODate), tr("Week of %1").arg(loc.toString(b.date(), QLocale::ShortFormat)), {},
                                        secs, &s, secs);
                   row.sortKey = b.toMSecsSinceEpoch();
               });
        spread(s, hourStart, [](const QDateTime& b) { return b.addSecs(3600); },
               [&](const QDateTime& b, qint64 secs) {
                   const int h = b.time().hour();
                   auto& row = hour.add(QString::number(h), loc.toString(QTime(h, 0), QLocale::ShortFormat), {}, secs, &s, secs);
                   row.sortKey = h;
                   const int wd = b.date().dayOfWeek();
                   auto& wrow = weekday.add(QString::number(wd), loc.dayName(wd), {}, secs, &s, secs);
                   wrow.sortKey = wd;
               });
    }

    if (filter.fromMs <= 0) {
        for (const auto& u : undetailed) {
            if (u.seconds <= 0)
                continue;
            if (!filter.instanceUuid.isEmpty() && u.instanceUuid != filter.instanceUuid)
                continue;
            r.undetailedSeconds += u.seconds;
            inst.add(u.instanceUuid, u.instanceName.isEmpty() ? u.instanceUuid : u.instanceName, {}, u.seconds, nullptr, 0);
            device.add(u.deviceId, u.deviceName.isEmpty() ? u.deviceId : u.deviceName, {}, u.seconds, nullptr, 0);
        }
    }

    r.totalSeconds = r.detailedSeconds + r.undetailedSeconds;
    r.daysPlayed = days.size();
    r.byInstance = inst.rows();
    r.byServer = server.rows();
    r.byWorld = world.rows();
    r.byDevice = device.rows();
    r.byVersion = version.rows();
    r.byDay = day.rows();
    r.byWeek = week.rows();
    r.byHour = hour.rows();
    r.byWeekday = weekday.rows();
    for (auto* rows : { &r.byInstance, &r.byServer, &r.byWorld, &r.byDevice, &r.byVersion })
        sortBySeconds(*rows);
    sortByKeyDesc(r.byDay);
    sortByKeyDesc(r.byWeek);
    sortByKeyAsc(r.byHour);
    sortByKeyAsc(r.byWeekday);
    std::sort(r.sessions.begin(), r.sessions.end(), [](const PlaySession& a, const PlaySession& b) { return a.start > b.start; });
    return r;
}

}  // namespace Sync
