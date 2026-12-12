// SPDX-License-Identifier: GPL-3.0-only
// PrismSync: tests for the sync core, run against a local folder "cloud".
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include "sync/core/BlobStore.h"
#include "sync/core/InstanceLock.h"
#include "sync/core/ManifestBuilder.h"
#include "sync/core/ModResolver.h"
#include "sync/core/PlaytimeLedger.h"
#include "sync/core/SyncEngine.h"
#include "sync/core/SyncPlanner.h"
#include "sync/core/backends/KoofrBackend.h"
#include "sync/core/backends/LocalFolderBackend.h"
#include "sync/core/backends/WebDavBackend.h"

using namespace Sync;

namespace {
void writeFile(const QString& path, const QByteArray& data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(data);
}
QByteArray readFile(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return f.readAll();
}
FileEntry fe(const QString& path, const QString& sha, const QString& cat = Category::Config)
{
    FileEntry e;
    e.path = path;
    e.sha256 = sha;
    e.category = cat;
    e.size = 1;
    return e;
}
Manifest mf(std::initializer_list<FileEntry> files)
{
    Manifest m;
    m.rev = 1;
    for (const auto& f : files)
        m.files.insert(f.path, f);
    return m;
}
InstanceContext ctxFor(const QString& root, QVariantMap* cfg = nullptr)
{
    InstanceContext c;
    c.root = root;
    c.uuid = "11111111-2222-3333-4444-555555555555";
    c.name = "Test pack";
    c.gameDir = ".minecraft";
    c.selection.categories = Category::defaults();
    if (cfg) {
        c.readCfg = [cfg]() { return *cfg; };
        c.writeCfg = [cfg](const QVariantMap& m) {
            *cfg = m;
            return true;
        };
    }
    return c;
}
}  // namespace

class SyncCoreTest : public QObject {
    Q_OBJECT

   private slots:
    void categories()
    {
        SyncSelection sel{ Category::defaults(), {}, {} };
        CategoryRules r(".minecraft", sel);
        QCOMPARE(r.classify("mmc-pack.json"), Category::Core);
        QCOMPARE(r.classify(".minecraft/mods/a.jar"), Category::Mods);
        QCOMPARE(r.classify(".minecraft/config/x.toml"), Category::Config);
        QCOMPARE(r.classify(".minecraft/options.txt"), Category::Options);
        QCOMPARE(r.classify(".minecraft/resourcepacks/p.zip"), Category::Packs);
        QCOMPARE(r.classify(".minecraft/logs/latest.log"), QString());
        QCOMPARE(r.classify(".minecraft/saves/W/level.dat"), QString());  // saves off by default
        QCOMPARE(r.classify(".minecraft/mods/a.jar.from-cloud"), QString());
    }

    void builderAndHashCache()
    {
        QTemporaryDir tmp;
        const QString root = tmp.path();
        writeFile(root + "/instance.cfg", "name=Test\n");
        writeFile(root + "/mmc-pack.json", "{}");
        writeFile(root + "/.minecraft/mods/a.jar", "jar");
        writeFile(root + "/.minecraft/logs/latest.log", "log");
        writeFile(root + "/.minecraft/options.txt", "fov:70");
        writeFile(root + "/.minecraft/saves/W/level.dat", "lvl");
        writeFile(root + "/.minecraft/config/x.toml", "a=1");
        QCOMPARE(ManifestBuilder::detectGameDir(root), QString(".minecraft"));

        SyncSelection sel{ Category::defaults(), {}, {} };
        Manifest m;
        ManifestBuilder b(root, ".minecraft", sel);
        QVERIFY(b.build(m));
        QVERIFY(m.files.contains("mmc-pack.json"));
        QVERIFY(m.files.contains(".minecraft/mods/a.jar"));
        QVERIFY(m.files.contains(".minecraft/options.txt"));
        QVERIFY(m.files.contains(".minecraft/config/x.toml"));
        QVERIFY(!m.files.contains("instance.cfg"));
        QVERIFY(!m.files.contains(".minecraft/logs/latest.log"));
        QVERIFY(!m.files.contains(".minecraft/saves/W/level.dat"));
        QCOMPARE(b.hashedFiles(), 4);

        Manifest m2;
        ManifestBuilder b2(root, ".minecraft", sel);
        QVERIFY(b2.build(m2));
        QCOMPARE(b2.cachedFiles(), 4);

        sel.categories << Category::Saves;
        Manifest m3;
        ManifestBuilder b3(root, ".minecraft", sel);
        QVERIFY(b3.build(m3));
        QVERIFY(m3.files.contains(".minecraft/saves/W/level.dat"));
    }

    void plannerTable()
    {
        // base / local / remote
        Manifest base = mf({ fe("a", "1"), fe("b", "1"), fe("c", "1"), fe("d", "1"), fe("e", "1") });
        Manifest local = mf({ fe("a", "1"), fe("b", "2"), fe("d", "1"), fe("e", "3"), fe("n", "1") });
        Manifest remote = mf({ fe("a", "2"), fe("b", "1"), fe("c", "1"), fe("e", "4"), fe("r", "1") });
        PlanOptions opt;
        auto plan = SyncPlanner::plan(base, local, remote, opt);
        auto actionOf = [&](const QString& p) {
            for (const auto& i : plan.items)
                if (i.path == p)
                    return i.action;
            return Action::None;
        };
        QCOMPARE(actionOf("a"), Action::Download);      // cloud changed
        QCOMPARE(actionOf("b"), Action::Upload);        // local changed
        QCOMPARE(actionOf("c"), Action::DeleteRemote);  // deleted here
        QCOMPARE(actionOf("d"), Action::DeleteLocal);   // deleted in cloud
        QCOMPARE(actionOf("e"), Action::Conflict);      // both changed
        QCOMPARE(actionOf("n"), Action::Upload);        // new here
        QCOMPARE(actionOf("r"), Action::Download);      // new in cloud
        QCOMPARE(plan.conflicts.size(), 1);
        QVERIFY(plan.hasUnresolved());

        QVERIFY(SyncPlanner::resolve(plan, "file:e", Choice::KeepBoth, "Laptop"));
        QVERIFY(!plan.hasUnresolved());
        bool sawCopy = false;
        for (const auto& i : plan.items)
            if (i.action == Action::DownloadAs && i.targetPath == "e.from-cloud")
                sawCopy = true;
        QVERIFY(sawCopy);
        QCOMPARE(SyncPlanner::keepBothName(".minecraft/config/x.toml"), QString(".minecraft/config/x.from-cloud.toml"));
    }

    void plannerWorldGroup()
    {
        const QString w = ".minecraft/saves/W/";
        Manifest base = mf({ fe(w + "level.dat", "1", Category::Saves), fe(w + "region/r.mca", "1", Category::Saves),
                             fe(w + "stats.json", "1", Category::Saves) });
        Manifest local = mf({ fe(w + "level.dat", "2", Category::Saves), fe(w + "region/r.mca", "2", Category::Saves),
                              fe(w + "stats.json", "1", Category::Saves) });
        Manifest remote = mf({ fe(w + "level.dat", "3", Category::Saves), fe(w + "region/r.mca", "1", Category::Saves),
                               fe(w + "stats.json", "1", Category::Saves) });
        auto plan = SyncPlanner::plan(base, local, remote, {});
        QCOMPARE(plan.conflicts.size(), 1);
        QVERIFY(plan.conflicts[0].isWorld);
        QCOMPARE(plan.conflicts[0].label, QString("W"));
        QCOMPARE(plan.conflicts[0].paths.size(), 2);  // level.dat and the region file
        QVERIFY(SyncPlanner::resolve(plan, plan.conflicts[0].key, Choice::KeepBoth, "Laptop"));
        int copies = 0;
        for (const auto& i : plan.items)
            if (i.action == Action::DownloadAs) {
                QVERIFY(i.targetPath.startsWith(".minecraft/saves/W (from Laptop)/"));
                copies++;
            }
        QCOMPARE(copies, 3);  // the whole cloud world is copied
    }

    void cfgMerge()
    {
        QVariantMap base{ { "name", "A" }, { "notes", "x" }, { "MaxMemAlloc_sync", "4096" } };
        QVariantMap local{ { "name", "A" }, { "notes", "local" }, { "MaxMemAlloc_sync", "4096" } };
        QVariantMap remote{ { "name", "B" }, { "notes", "remote" }, { "MaxMemAlloc_sync", "4096" }, { "iconKey", "i" } };
        bool w, u;
        QStringList c;
        auto out = SyncPlanner::mergeCfg(base, local, remote, w, u, c);
        QCOMPARE(out.value("name").toString(), QString("B"));
        QCOMPARE(out.value("notes").toString(), QString("local"));
        QCOMPARE(out.value("iconKey").toString(), QString("i"));
        QCOMPARE(c, QStringList{ "notes" });
        QVERIFY(w);
        QVERIFY(u);
    }

    void blobRoundTrip()
    {
        QTemporaryDir cloud, src;
        LocalFolderBackend b(cloud.path());
        QVERIFY(b.connect().ok());
        const QByteArray data = QByteArray(100000, 'z') + "tail";
        writeFile(src.path() + "/f", data);
        const QString sha = sha256Hex(data);
        BlobStore store;
        QVERIFY(store.upload(b, sha, src.path() + "/f").ok());
        QVERIFY(QFileInfo(cloud.path() + "/" + BlobStore::pathFor(sha)).size() < 2000);
        QByteArray out;
        BlobStore store2;
        QVERIFY(store2.download(b, sha, out).ok());
        QCOMPARE(out, data);
    }

    void conditionalPut()
    {
        QTemporaryDir cloud;
        LocalFolderBackend b(cloud.path());
        QVERIFY(b.connect().ok());
        const QString createOnly;
        QString etag;
        QVERIFY(b.put("x/y.json", "1", &createOnly, &etag).ok());
        QCOMPARE(b.put("x/y.json", "2", &createOnly).status, Status::Conflict);
        QVERIFY(b.put("x/y.json", "2", &etag).ok());
        QCOMPARE(b.put("x/y.json", "3", &etag).status, Status::Conflict);  // etag is stale now
        QByteArray got;
        QVERIFY(b.get("x/y.json", got).ok());
        QCOMPARE(got, QByteArray("2"));
    }

    void modResolver()
    {
        QTemporaryDir tmp;
        const QString root = tmp.path();
        const QByteArray jar = "pretend mod jar";
        writeFile(root + "/.minecraft/mods/sodium.jar", jar);
        const QString sha1 = QCryptographicHash::hash(jar, QCryptographicHash::Sha1).toHex();
        writeFile(root + "/.minecraft/mods/.index/sodium.pw.toml",
                  QStringLiteral("name = \"Sodium\"\nfilename = \"sodium.jar\"\n[download]\nurl = \"https://cdn.modrinth.com/x/sodium.jar\"\n"
                                 "hash-format = \"sha1\"\nhash = \"%1\"\n[update.modrinth]\nmod-id = \"AANobbMI\"\nversion = \"v1\"\n")
                      .arg(sha1)
                      .toUtf8());
        writeFile(root + "/.minecraft/mods/custom.jar", "hand made");
        Manifest m;
        ManifestBuilder b(root, ".minecraft", { Category::defaults(), {}, {} });
        QVERIFY(b.build(m));
        ModResolver(root).resolve(m);
        const auto& e = m.files.value(".minecraft/mods/sodium.jar");
        QVERIFY(e.download.isValid());
        QCOMPARE(e.download.provider, QString("modrinth"));
        QVERIFY(!m.files.value(".minecraft/mods/custom.jar").download.isValid());
        QVERIFY(ModResolver::verify(e.download, jar));
        QVERIFY(!ModResolver::verify(e.download, "other"));
    }

    void pushPullTwoCopies()
    {
        QTemporaryDir cloudDir, aDir, bDir;
        auto backend = std::make_shared<LocalFolderBackend>(cloudDir.path() + "/PrismSync");
        QVERIFY(backend->connect().ok());
        const QString A = aDir.path(), B = bDir.path();
        writeFile(A + "/mmc-pack.json", "{\"components\":[]}");
        writeFile(A + "/.minecraft/config/x.toml", "a=1");
        writeFile(A + "/.minecraft/options.txt", "fov:70");
        writeFile(A + "/.minecraft/logs/latest.log", "never synced");

        QVariantMap cfgA{ { "name", "Test pack" }, { "notes", "hi" } };
        QVariantMap cfgB;
        SyncEngine engA(backend, { "devA", "Desktop" }, 3);
        SyncEngine engB(backend, { "devB", "Laptop" }, 3);
        auto ca = ctxFor(A, &cfgA);
        auto cb = ctxFor(B, &cfgB);

        auto r = engA.sync(ca);
        QVERIFY2(r.ok(), qPrintable(r.error));
        QCOMPARE(r.outcome, SyncReport::Outcome::Synced);
        QCOMPARE(r.rev, 1);

        // fresh PC: pulls everything, adopts cloud settings
        r = engB.sync(cb);
        QVERIFY2(r.ok(), qPrintable(r.error));
        QCOMPARE(readFile(B + "/.minecraft/config/x.toml"), QByteArray("a=1"));
        QCOMPARE(readFile(B + "/mmc-pack.json"), QByteArray("{\"components\":[]}"));
        QVERIFY(!QFileInfo::exists(B + "/.minecraft/logs/latest.log"));
        QCOMPARE(cfgB.value("notes").toString(), QString("hi"));

        // second run is a no-op
        r = engB.sync(cb);
        QCOMPARE(r.outcome, SyncReport::Outcome::UpToDate);

        // edit on B, delete on B -> A follows; deleted file goes to A's trash
        writeFile(B + "/.minecraft/config/x.toml", "a=2");
        QFile::remove(B + "/.minecraft/options.txt");
        QVERIFY(engB.sync(cb).ok());
        r = engA.sync(ca);
        QVERIFY2(r.ok(), qPrintable(r.error));
        QCOMPARE(readFile(A + "/.minecraft/config/x.toml"), QByteArray("a=2"));
        QVERIFY(!QFileInfo::exists(A + "/.minecraft/options.txt"));
        QVERIFY(!QDir(A + "/.sync/trash").entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty());

        // both edit the same file -> needs a choice; keep both
        writeFile(A + "/.minecraft/config/x.toml", "a=A");
        writeFile(B + "/.minecraft/config/x.toml", "a=B");
        QVERIFY(engB.sync(cb).ok());
        r = engA.sync(ca);
        QCOMPARE(r.outcome, SyncReport::Outcome::NeedsChoice);
        QCOMPARE(r.plan.conflicts.size(), 1);
        ca.resolutions.insert(r.plan.conflicts[0].key, Choice::KeepBoth);
        r = engA.sync(ca);
        QVERIFY2(r.ok(), qPrintable(r.error));
        ca.resolutions.clear();
        QCOMPARE(readFile(A + "/.minecraft/config/x.toml"), QByteArray("a=A"));
        QCOMPARE(readFile(A + "/.minecraft/config/x.from-cloud.toml"), QByteArray("a=B"));
        QVERIFY(engB.sync(cb).ok());
        QCOMPARE(readFile(B + "/.minecraft/config/x.toml"), QByteArray("a=A"));
        QVERIFY(!QFileInfo::exists(B + "/.minecraft/config/x.from-cloud.toml"));

        // turning on saves on A spreads to B
        writeFile(A + "/.minecraft/saves/W/level.dat", "world");
        ca.selection.categories << Category::Saves;
        r = engA.sync(ca);
        QVERIFY2(r.ok(), qPrintable(r.error));
        r = engB.sync(cb);
        QVERIFY(r.selection.categories.contains(Category::Saves));
        QCOMPARE(readFile(B + "/.minecraft/saves/W/level.dat"), QByteArray("world"));

        // history keeps old revisions
        QVERIFY(QFileInfo::exists(cloudDir.path() + "/PrismSync/instances/" + ca.uuid + "/history/1.json"));
    }

    void staleManifestRetries()
    {
        // A writes after B published: A's etag is stale, so A re-plans instead of overwriting.
        QTemporaryDir cloudDir, aDir, bDir;
        auto backend = std::make_shared<LocalFolderBackend>(cloudDir.path());
        QVERIFY(backend->connect().ok());
        writeFile(aDir.path() + "/mmc-pack.json", "{}");
        SyncEngine engA(backend, { "devA", "Desktop" });
        SyncEngine engB(backend, { "devB", "Laptop" });
        auto ca = ctxFor(aDir.path());
        auto cb = ctxFor(bDir.path());
        QVERIFY(engA.sync(ca).ok());
        QVERIFY(engB.sync(cb).ok());
        writeFile(bDir.path() + "/.minecraft/config/b.txt", "b");
        writeFile(aDir.path() + "/.minecraft/config/a.txt", "a");
        QVERIFY(engB.sync(cb).ok());
        auto r = engA.sync(ca);
        QVERIFY2(r.ok(), qPrintable(r.error));
        QCOMPARE(readFile(aDir.path() + "/.minecraft/config/b.txt"), QByteArray("b"));
        QVERIFY(engB.sync(cb).ok());
        QCOMPARE(readFile(bDir.path() + "/.minecraft/config/a.txt"), QByteArray("a"));
    }

    void playtime()
    {
        QTemporaryDir cloud;
        LocalFolderBackend b(cloud.path());
        QVERIFY(b.connect().ok());
        const QString uuid = "u1";
        PlaytimeEntry a{ "devA", "devA", "Desktop", "device", 3600, 1 };
        PlaytimeEntry imp{ PlaytimeLedger::importedId("devA", 0), "devA", "Desktop", "imported", 7200, 1 };
        PlaytimeEntry l{ "devB", "devB", "Laptop", "device", 600, 1 };
        QVERIFY(PlaytimeLedger::publish(b, uuid, a).ok());
        QVERIFY(PlaytimeLedger::publish(b, uuid, imp).ok());
        QVERIFY(PlaytimeLedger::publish(b, uuid, l).ok());
        a.seconds = 4000;  // same device updates its own entry
        QVERIFY(PlaytimeLedger::publish(b, uuid, a).ok());
        QList<PlaytimeEntry> all;
        QVERIFY(PlaytimeLedger::fetchAll(b, uuid, all).ok());
        QCOMPARE(all.size(), 3);
        QCOMPARE(PlaytimeLedger::total(all), 4000 + 7200 + 600);
        QCOMPARE(PlaytimeLedger::othersTotal(all, "devA"), 600);
        QCOMPARE(PlaytimeLedger::othersTotal(all, "devB"), 4000 + 7200);
    }

    void lock()
    {
        QTemporaryDir cloud;
        LocalFolderBackend b(cloud.path());
        QVERIFY(b.connect().ok());
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        LockInfo a{ "devA", "Desktop", now, now };
        LockInfo l{ "devB", "Laptop", now, now };
        LockInfo holder;
        QCOMPARE(InstanceLock::acquire(b, "u", a, &holder, nullptr), InstanceLock::Outcome::Acquired);
        QCOMPARE(InstanceLock::acquire(b, "u", a, &holder, nullptr), InstanceLock::Outcome::Acquired);  // re-entrant
        QCOMPARE(InstanceLock::acquire(b, "u", l, &holder, nullptr), InstanceLock::Outcome::HeldByOther);
        QCOMPARE(holder.deviceName, QString("Desktop"));
        QVERIFY(InstanceLock::release(b, "u", "devB").ok());  // not ours: no-op
        QCOMPARE(InstanceLock::acquire(b, "u", l, &holder, nullptr), InstanceLock::Outcome::HeldByOther);
        QVERIFY(InstanceLock::release(b, "u", "devA").ok());
        QCOMPARE(InstanceLock::acquire(b, "u", l, &holder, nullptr), InstanceLock::Outcome::Acquired);
        LockInfo old{ "devA", "Desktop", now - InstanceLock::kStaleMs - 1000, now - InstanceLock::kStaleMs - 1000 };
        QVERIFY(InstanceLock::isStale(old, now));
    }

    void journalRecovery()
    {
        // A crash between staging and apply: the journal finishes the job next time.
        QTemporaryDir tmp;
        const QString root = tmp.path();
        const QByteArray content = "new content";
        const QString sha = sha256Hex(content);
        writeFile(root + "/.sync/staging/" + sha, content);
        writeFile(root + "/.minecraft/config/x.toml", "old");
        writeFile(root + "/.minecraft/config/gone.txt", "bye");
        const QString goneSha = sha256Hex("bye");
        writeFile(root + "/.sync/apply.json",
                  QStringLiteral("{\"trash\":\"t1\",\"ops\":[{\"path\":\".minecraft/config/x.toml\",\"sha\":\"%1\",\"mtime\":0},"
                                 "{\"path\":\".minecraft/config/gone.txt\",\"oldSha\":\"%2\"}]}")
                      .arg(sha, goneSha)
                      .toUtf8());
        SyncEngine::recoverJournal(root);
        QCOMPARE(readFile(root + "/.minecraft/config/x.toml"), content);
        QVERIFY(!QFileInfo::exists(root + "/.minecraft/config/gone.txt"));
        QCOMPARE(readFile(root + "/.sync/trash/t1/.minecraft/config/x.toml"), QByteArray("old"));
        QVERIFY(!QFileInfo::exists(root + "/.sync/apply.json"));
        SyncEngine::recoverJournal(root);  // second run is harmless
        QCOMPARE(readFile(root + "/.minecraft/config/x.toml"), content);
    }

    // Runs against a Koofr-compatible test server when PRISMSYNC_TEST_KOOFR_URL is set
    // (tools/fakekoofr.py in development). Never points at the real Koofr.
    void koofrBackendContract()
    {
        const QString url = qEnvironmentVariable("PRISMSYNC_TEST_KOOFR_URL");
        if (url.isEmpty())
            QSKIP("PRISMSYNC_TEST_KOOFR_URL not set");
        KoofrBackend::Config bad{ url, "test@example.com", "wrong", "PrismSync" };
        KoofrBackend wrong(bad);
        QCOMPARE(wrong.connect().status, Status::AuthFailed);
        QCOMPARE(wrong.connect().status, Status::AuthFailed);  // remembered, no second login try

        KoofrBackend::Config cfg{ url, "test@example.com", "app-pass", "PrismSync" };
        auto b = std::make_shared<KoofrBackend>(cfg);
        QVERIFY2(b->connect().ok(), "connect");
        for (const auto& leftover : { "a", "instances", "blobs", "index.json" })
            b->remove(leftover);
        const QString createOnly;
        QString etag;
        QVERIFY(b->put("a/b/c.json", "1", &createOnly, &etag).ok());
        QCOMPARE(etag, md5Hex("1"));
        QCOMPARE(b->put("a/b/c.json", "x", &createOnly).status, Status::Conflict);
        QVERIFY(b->put("a/b/c.json", "2", &etag).ok());
        QCOMPARE(b->put("a/b/c.json", "3", &etag).status, Status::Conflict);
        RemoteEntry st;
        QVERIFY(b->stat("a/b/c.json", st).ok());
        QCOMPARE(st.etag, md5Hex("2"));
        QCOMPARE(b->stat("a/nope", st).status, Status::NotFound);
        QList<RemoteEntry> list;
        QVERIFY(b->list("a/b", list).ok());
        QCOMPARE(list.size(), 1);
        QVERIFY(b->remove("a").ok());
        QCOMPARE(b->stat("a/b/c.json", st).status, Status::NotFound);
        QVERIFY(b->put("a/b/c.json", "again").ok());  // folders are re-created after a remove

        // a full two-PC sync over the Koofr API
        QTemporaryDir aDir, bDir;
        writeFile(aDir.path() + "/mmc-pack.json", "{}");
        writeFile(aDir.path() + "/.minecraft/config/x.toml", QByteArray(300000, 'q'));
        SyncEngine engA(b, { "devA", "Desktop" }, 4);
        SyncEngine engB(std::shared_ptr<CloudBackend>(b->clone()), { "devB", "Laptop" }, 4);
        auto ca = ctxFor(aDir.path());
        auto cb = ctxFor(bDir.path());
        auto r = engA.sync(ca);
        QVERIFY2(r.ok(), qPrintable(r.error));
        r = engB.sync(cb);
        QVERIFY2(r.ok(), qPrintable(r.error));
        QCOMPARE(readFile(bDir.path() + "/.minecraft/config/x.toml"), QByteArray(300000, 'q'));

        // a new session (another PC, or the app restarted) must accept folders that already exist,
        // at the root and nested, as Koofr answers HTTP 400 when asked to create them again
        KoofrBackend again(cfg);
        auto c = again.connect();
        QVERIFY2(c.ok(), qPrintable(c.error));
        QVERIFY(again.put("a/b/d.json", "nested").ok());
        KoofrBackend::Config nestedCfg{ url, "test@example.com", "app-pass", "Games/PrismSync" };
        for (int i = 0; i < 2; ++i) {
            KoofrBackend nested(nestedCfg);
            c = nested.connect();
            QVERIFY2(c.ok(), qPrintable(c.error));
            QVERIFY(nested.put("x/y.json", "1").ok());
        }
    }

    // Runs against a WebDAV test server when PRISMSYNC_TEST_WEBDAV_URL is set.
    void webdavBackendContract()
    {
        const QString url = qEnvironmentVariable("PRISMSYNC_TEST_WEBDAV_URL");
        if (url.isEmpty())
            QSKIP("PRISMSYNC_TEST_WEBDAV_URL not set");
        WebDavBackend::Config cfg{ url, "tester", "secret", "PrismSync" };
        auto b = std::make_shared<WebDavBackend>(cfg);
        auto c = b->connect();
        QVERIFY2(c.ok(), qPrintable(c.error));
        for (const auto& leftover : { "a", "instances", "blobs", "index.json" })
            b->remove(leftover);
        const QString createOnly;
        QString etag;
        QVERIFY(b->put("a/b/c.json", "1", &createOnly, &etag).ok());
        QCOMPARE(b->put("a/b/c.json", "x", &createOnly).status, Status::Conflict);
        RemoteEntry st;
        QVERIFY(b->stat("a/b/c.json", st).ok());
        // sizes differ so servers with size+mtime etags still see a change
        QVERIFY(b->put("a/b/c.json", "22", &st.etag).ok());
        QCOMPARE(b->put("a/b/c.json", "333", &st.etag).status, Status::Conflict);
        QByteArray got;
        QVERIFY(b->get("a/b/c.json", got).ok());
        QCOMPARE(got, QByteArray("22"));
        QList<RemoteEntry> list;
        QVERIFY(b->list("a/b", list).ok());
        QCOMPARE(list.size(), 1);
        QCOMPARE(list[0].name, QString("c.json"));
        QVERIFY(b->remove("a").ok());
        QCOMPARE(b->stat("a/b/c.json", st).status, Status::NotFound);

        QTemporaryDir aDir, bDir;
        writeFile(aDir.path() + "/mmc-pack.json", "{}");
        writeFile(aDir.path() + "/.minecraft/config/x.toml", "webdav");
        SyncEngine engA(b, { "devA", "Desktop" }, 4);
        SyncEngine engB(std::shared_ptr<CloudBackend>(b->clone()), { "devB", "Laptop" }, 4);
        auto ca = ctxFor(aDir.path());
        auto cb = ctxFor(bDir.path());
        auto r = engA.sync(ca);
        QVERIFY2(r.ok(), qPrintable(r.error));
        r = engB.sync(cb);
        QVERIFY2(r.ok(), qPrintable(r.error));
        QCOMPARE(readFile(bDir.path() + "/.minecraft/config/x.toml"), QByteArray("webdav"));
    }
};

QTEST_GUILESS_MAIN(SyncCoreTest)

#include "SyncCore_test.moc"
