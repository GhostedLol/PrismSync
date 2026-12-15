// SPDX-License-Identifier: GPL-3.0-only
// PrismSync: tests for detailed playtime (session tracking, cloud files, stats).
#include <QDateTime>
#include <QTemporaryDir>
#include <QTest>
#include <ctime>

#include "sync/core/PlaySessions.h"
#include "sync/core/PlaytimeStats.h"
#include "sync/core/backends/LocalFolderBackend.h"

using namespace Sync;

namespace {
constexpr qint64 T0 = 1765800000000;  // 2025-12-15 12:00:00 UTC
constexpr qint64 MIN = 60 * 1000;

PlaySession session(const QString& dev, qint64 start, qint64 seconds, QList<PlaySegment> segs = {}, const QString& uuid = "u1")
{
    PlaySession s;
    s.deviceId = dev;
    s.deviceName = dev == "devA" ? "Desktop" : "Laptop";
    s.instanceUuid = uuid;
    s.instanceName = "Pack";
    s.start = start;
    s.end = start + seconds * 1000;
    s.seconds = seconds;
    s.id = dev + "-" + QString::number(start);
    s.segments = segs;
    return s;
}
PlaySegment seg(PlaySegment::Kind k, const QString& target, qint64 start, qint64 end)
{
    PlaySegment s;
    s.kind = k;
    s.target = target;
    s.start = start;
    s.end = end;
    return s;
}
const StatRow* row(const QList<StatRow>& rows, const QString& label)
{
    for (const auto& r : rows)
        if (r.label == label)
            return &r;
    return nullptr;
}
}  // namespace

class PlaySessionsTest : public QObject {
    Q_OBJECT
   private slots:
    void initTestCase()
    {
        qputenv("TZ", "UTC");
        tzset();
    }

    void trackerServersAndWorlds()
    {
        PlaySessionTracker t;
        t.begin(T0);
        t.feedLine(T0 + 1 * MIN, "[12:01:00] [Render thread/INFO]: Setting user: Steve");
        t.feedLine(T0 + 2 * MIN, "[12:02:00] [Render thread/INFO]: Connecting to Mc.Hypixel.NET, 25565");
        t.feedLine(T0 + 5 * MIN, "[12:05:00] [Render thread/INFO]: [System] [CHAT] Connecting to fake.server, 25565");
        t.feedLine(T0 + 20 * MIN, "[Netty Client IO #1/INFO]: Client disconnected with reason: Kicked");
        t.feedLine(T0 + 22 * MIN, "[12:22:00] [Server thread/INFO]: Starting integrated minecraft server version 1.21.4");
        t.feedLine(T0 + 50 * MIN, "[12:50:00] [Server thread/INFO]: Stopping server");
        t.feedLine(T0 + 50 * MIN, "[12:50:00] [Server thread/INFO]: Saving chunks for level 'ServerLevel[Bob's Base]'/minecraft:overworld");
        t.feedLine(T0 + 52 * MIN, "[12:52:00] [Render thread/INFO]: Connecting to play.example.org, 25570");
        t.feedLine(T0 + 53 * MIN, "[12:53:00] [Render thread/INFO]: Connecting to 10.0.0.5, 25565");
        const auto segs = t.finish(T0 + 60 * MIN);
        QCOMPARE(segs.size(), 4);
        QCOMPARE(segs[0].kind, PlaySegment::Kind::Multiplayer);
        QCOMPARE(segs[0].target, QString("mc.hypixel.net"));
        QCOMPARE(segs[0].end - segs[0].start, 18 * MIN);  // ended by the disconnect, chat ignored
        QCOMPARE(segs[1].kind, PlaySegment::Kind::Singleplayer);
        QCOMPARE(segs[1].target, QString("Bob's Base"));  // named while saving on the way out
        QCOMPARE(segs[1].end - segs[1].start, 28 * MIN);
        QCOMPARE(segs[2].target, QString("play.example.org:25570"));
        QCOMPARE(segs[2].end - segs[2].start, 1 * MIN);  // replaced by the next connection
        QCOMPARE(segs[3].target, QString("10.0.0.5"));
        QCOMPARE(segs[3].end, T0 + 60 * MIN);  // still on it when the game closed
        QVERIFY(!t.active());
    }

    void trackerOldVersionsAndUnknownWorld()
    {
        PlaySessionTracker t;
        t.begin(T0);
        t.feedLine(T0 + MIN, "[Server thread/INFO]: Starting integrated minecraft server version 1.12.2");
        t.feedLine(T0 + 2 * MIN, "[Server thread/INFO]: Saving chunks for level 'Old World'/overworld");
        t.feedLine(T0 + 3 * MIN, "[Server thread/INFO]: Stopping server");
        t.feedLine(T0 + 4 * MIN, "[Server thread/INFO]: Starting integrated minecraft server version 1.12.2");
        auto segs = t.finish(T0 + 10 * MIN);
        QCOMPARE(segs.size(), 2);
        QCOMPARE(segs[0].target, QString("Old World"));
        QVERIFY(segs[1].target.isEmpty());  // left for the level.dat fallback
        // lines before begin() or after finish() are ignored
        t.feedLine(T0, "Connecting to a.b, 25565");
        QVERIFY(t.finish(T0 + MIN).isEmpty());
    }

    void jsonRoundTrip()
    {
        auto s = session("devA", T0, 3600, { seg(PlaySegment::Kind::Multiplayer, "mc.hypixel.net", T0, T0 + 30 * MIN) });
        s.gameVersion = "1.21.4";
        const auto back = sessionsFromBytes(sessionsToBytes({ s }));
        QCOMPARE(back.size(), 1);
        QCOMPARE(back[0].id, s.id);
        QCOMPARE(back[0].gameVersion, QString("1.21.4"));
        QCOMPARE(back[0].segments.size(), 1);
        QCOMPARE(back[0].segments[0].target, QString("mc.hypixel.net"));
        QCOMPARE(back[0].segmentSeconds(), 1800);
        QCOMPARE(back[0].monthKey(), QString("2025-12"));
    }

    void cloudSyncBetweenPCs()
    {
        QTemporaryDir cloud, pcA, pcB;
        LocalFolderBackend b(cloud.path());
        QVERIFY(b.connect().ok());
        SessionStore a(pcA.path()), lap(pcB.path());

        // Laptop played offline twice; nothing reaches the cloud until it syncs
        QVERIFY(lap.appendOwn(session("devB", T0, 600)));
        QVERIFY(lap.appendOwn(session("devB", T0 + 40LL * 24 * 3600 * 1000, 900)));  // next month
        QVERIFY(lap.appendOwn(session("devB", T0, 600)));                              // duplicates ignored
        QCOMPARE(lap.own().size(), 2);
        QVERIFY(a.appendOwn(session("devA", T0 + 2 * 3600 * 1000, 1200)));
        QVERIFY(a.appendOwn(session("devA", T0 + 3 * 3600 * 1000, 300, {}, "copied-from-other")));

        QVERIFY(SessionLedger::publishOwn(b, "u1", "devA", a).ok());
        QVERIFY(SessionLedger::fetchOthers(b, "u1", "devA", a).ok());
        QCOMPARE(a.others().size(), 0);

        QVERIFY(SessionLedger::publishOwn(b, "u1", "devB", lap).ok());
        QCOMPARE(lap.uploaded().size(), 2);  // one file per month
        QVERIFY(SessionLedger::fetchOthers(b, "u1", "devB", lap).ok());
        QCOMPARE(lap.others().size(), 1);  // the copied session stayed on the desktop
        QCOMPARE(lap.others()[0].deviceId, QString("devA"));

        QVERIFY(SessionLedger::fetchOthers(b, "u1", "devA", a).ok());
        QCOMPARE(a.others().size(), 2);

        // a new session changes only its month; the other PC picks it up
        QVERIFY(lap.appendOwn(session("devB", T0 + 5 * 3600 * 1000, 60)));
        QVERIFY(SessionLedger::publishOwn(b, "u1", "devB", lap).ok());
        QVERIFY(SessionLedger::fetchOthers(b, "u1", "devA", a).ok());
        QCOMPARE(a.others().size(), 3);

        // a PC can't write sessions in another PC's name
        QVERIFY(b.put("instances/u1/sessions/devB/2025-12.json",
                      sessionsToBytes({ session("devB", T0, 600), session("devA", T0 + 9 * MIN, 999) }))
                    .ok());
        QVERIFY(SessionLedger::fetchOthers(b, "u1", "devA", a).ok());
        for (const auto& s : a.others())
            QCOMPARE(s.deviceId, QString("devB"));

        // resetting playtime empties the uploaded months too
        QVERIFY(lap.clearOwn());
        QVERIFY(SessionLedger::publishOwn(b, "u1", "devB", lap).ok());
        QVERIFY(SessionLedger::fetchOthers(b, "u1", "devA", a).ok());
        QCOMPARE(a.others().size(), 0);

        // a PC whose folder is gone is forgotten
        QVERIFY(b.remove("instances/u1/sessions/devB").ok());
        QVERIFY(SessionLedger::fetchOthers(b, "u1", "devA", a).ok());
        QVERIFY(a.othersVersions().isEmpty());
        a.clearCloudState();
        QVERIFY(a.uploaded().isEmpty());
        QCOMPARE(a.own().size(), 2);
    }

    void stats()
    {
        using K = PlaySegment::Kind;
        const qint64 h = 3600 * 1000;
        QList<PlaySession> list{
            session("devA", T0, 3600,
                    { seg(K::Multiplayer, "mc.hypixel.net", T0 + 5 * MIN, T0 + 35 * MIN),
                      seg(K::Singleplayer, "Survival", T0 + 40 * MIN, T0 + 55 * MIN) }),
            session("devB", T0 + 2 * h, 1800, { seg(K::Multiplayer, "mc.hypixel.net", T0 + 2 * h, T0 + 2 * h + 30 * MIN) }),
            // 23:30 to 00:30 UTC: half on each day
            session("devB", T0 + 11 * h + 30 * MIN, 3600, {}, "u2"),
        };
        list << list[0];  // the same session twice only counts once
        list.last().instanceName = "Pack";
        list[2].instanceName = "Other";
        list[2].gameVersion = "1.20.1";
        QList<UndetailedTime> old{ { "u1", "Pack", "devA", "Desktop", 7200 } };

        auto r = computePlaytime(list, old);
        QCOMPARE(r.sessionCount, 3);
        QCOMPARE(r.detailedSeconds, 3600 + 1800 + 3600);
        QCOMPARE(r.undetailedSeconds, 7200);
        QCOMPARE(r.totalSeconds, 9000 + 7200);
        QCOMPARE(r.multiplayerSeconds, 1800 + 1800);
        QCOMPARE(r.singleplayerSeconds, 900);
        QCOMPARE(r.menuSeconds, 3600 - 2700 + 3600);
        QCOMPARE(r.longestSession, 3600);
        QCOMPARE(r.daysPlayed, 2);

        auto* hyp = row(r.byServer, "mc.hypixel.net");
        QVERIFY(hyp);
        QCOMPARE(hyp->seconds, 3600);
        QCOMPARE(hyp->sessions, 2);
        QCOMPARE(hyp->longest, 1800);
        auto* world = row(r.byWorld, "Survival");
        QVERIFY(world);
        QCOMPARE(world->detail, QString("Pack"));
        QCOMPARE(world->seconds, 900);

        auto* pack = row(r.byInstance, "Pack");
        QVERIFY(pack);
        QCOMPARE(pack->seconds, 3600 + 1800 + 7200);  // old time counts for the instance
        auto* desktop = row(r.byDevice, "Desktop");
        QVERIFY(desktop);
        QCOMPARE(desktop->seconds, 3600 + 7200);
        QCOMPARE(r.byInstance.first().label, QString("Pack"));  // most time first

        QCOMPARE(r.byDay.size(), 2);
        qint64 daySum = 0;
        for (const auto& d : r.byDay)
            daySum += d.seconds;
        QCOMPARE(daySum, r.detailedSeconds);
        QVERIFY(r.byDay[0].sortKey > r.byDay[1].sortKey);  // newest day first
        QCOMPARE(r.byDay[0].seconds, 1800);                // after midnight
        QVERIFY(row(r.byVersion, "1.20.1"));

        // one instance, and a period: old undetailed time drops out of dated views
        PlaytimeFilter f;
        f.instanceUuid = "u1";
        f.fromMs = T0 + h;
        auto r2 = computePlaytime(list, old, f);
        QCOMPARE(r2.sessionCount, 1);
        QCOMPARE(r2.totalSeconds, 1800);
        QCOMPARE(r2.undetailedSeconds, 0);
        QCOMPARE(r2.sessions.first().deviceId, QString("devB"));

        QCOMPARE(detailedSecondsByDevice(list, "u1").value("devA"), 7200);  // includes the duplicate
        QCOMPARE(sessionWhere(list[0]), QString("mc.hypixel.net (+1 more)"));
        QCOMPARE(sessionWhere(list[2]), QString("Menus only"));
    }
};

QTEST_GUILESS_MAIN(PlaySessionsTest)

#include "PlaySessions_test.moc"
