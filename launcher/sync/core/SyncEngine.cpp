// SPDX-License-Identifier: GPL-3.0-only
#include "SyncEngine.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QSaveFile>
#include <QSet>
#include <QThread>
#include <atomic>

#include "ModResolver.h"
#include "RemoteLayout.h"
#include "backends/BlockingHttp.h"

namespace Sync {

namespace {
constexpr int kMaxManifestRetries = 3;
constexpr int kTrashKeep = 5;

QString stagingPath(const QString& root, const QString& sha) { return SyncEngine::syncDir(root) + "/staging/" + sha; }
QString journalPath(const QString& root) { return SyncEngine::syncDir(root) + "/apply.json"; }

bool selEqual(const SyncSelection& a, const SyncSelection& b)
{
    auto norm = [](QStringList l) {
        l.removeDuplicates();
        l.sort();
        return l;
    };
    return norm(a.categories) == norm(b.categories) && norm(a.worlds) == norm(b.worlds) &&
           norm(a.customPaths) == norm(b.customPaths) && norm(a.includeCaches) == norm(b.includeCaches);
}

SyncSelection selOf(const Manifest& m) { return { m.categories, m.worlds, m.customPaths, m.includeCaches }; }

void withCore(SyncSelection& s)
{
    if (!s.categories.contains(Category::Core))
        s.categories.prepend(Category::Core);
}

QString fileSha(const QString& path) { return ManifestBuilder::sha256File(path); }

bool writeJson(const QString& path, const QJsonDocument& doc)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(doc.toJson(QJsonDocument::Indented));
    return f.commit();
}

// Move a file into this sync's trash folder instead of deleting it.
bool moveToTrash(const QString& root, const QString& trashDir, const QString& rel)
{
    const QString src = root + "/" + rel;
    if (!QFileInfo::exists(src))
        return true;
    const QString dst = trashDir + "/" + rel;
    QDir().mkpath(QFileInfo(dst).absolutePath());
    QFile::remove(dst);
    if (QFile::rename(src, dst))
        return true;
    // different volume or locked: copy then remove
    return QFile::copy(src, dst) && QFile::remove(src);
}

void pruneTrash(const QString& root)
{
    QDir t(SyncEngine::syncDir(root) + "/trash");
    auto dirs = t.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    while (dirs.size() > kTrashKeep) {
        QDir(t.absoluteFilePath(dirs.takeFirst())).removeRecursively();
    }
}

void removeEmptyParents(const QString& root, const QString& rel)
{
    QString dir = QFileInfo(rel).path();
    while (!dir.isEmpty() && dir != "." && dir.contains('/')) {
        QDir d(root + "/" + dir);
        if (!d.exists() || !d.isEmpty())
            break;
        d.rmdir(d.absolutePath());
        dir = QFileInfo(dir).path();
    }
}

void updateHashCache(const QString& root, const QList<QPair<QString, QString>>& placed)
{
    const QString cachePath = SyncEngine::syncDir(root) + "/hashes.json";
    QJsonObject cache;
    QFile f(cachePath);
    if (f.open(QIODevice::ReadOnly))
        cache = QJsonDocument::fromJson(f.readAll()).object();
    f.close();
    for (const auto& [rel, sha] : placed) {
        QFileInfo fi(root + "/" + rel);
        if (!fi.exists())
            continue;
        cache[rel] = QJsonArray{ fi.size(), fi.lastModified().toMSecsSinceEpoch(), sha };
    }
    writeJson(cachePath, QJsonDocument(cache));
}
}  // namespace

SyncEngine::SyncEngine(std::shared_ptr<CloudBackend> backend, DeviceInfo device, int parallel)
    : m_backend(std::move(backend)), m_device(std::move(device)), m_parallel(qBound(1, parallel, 16))
{}

void SyncEngine::setCancelToken(CancelToken t)
{
    m_cancel = t;
    m_backend->setCancelToken(t);
}

Result SyncEngine::fetchManifest(CloudBackend& b, const QString& uuid, Manifest& out, QString& etag, bool& exists, QByteArray* raw)
{
    exists = false;
    etag.clear();
    out = Manifest();
    RemoteEntry st;
    auto r = b.stat(Remote::manifest(uuid), st);
    if (r.status == Status::NotFound)
        return Result::success();
    if (!r.ok())
        return r;
    QByteArray data;
    r = b.get(Remote::manifest(uuid), data);
    if (r.status == Status::NotFound)
        return Result::success();
    if (!r.ok())
        return r;
    QString err;
    if (!Manifest::fromBytes(data, out, &err))
        return Result::fail(Status::Error, "The cloud copy of this instance can't be read: " + err);
    exists = true;
    etag = st.etag;
    if (raw)
        *raw = data;
    return Result::success();
}

bool SyncEngine::loadBase(const QString& root, Manifest& out)
{
    QFile f(syncDir(root) + "/base.json");
    if (!f.open(QIODevice::ReadOnly))
        return false;
    return Manifest::fromBytes(f.readAll(), out);
}

bool SyncEngine::saveBase(const QString& root, const Manifest& m)
{
    QDir().mkpath(syncDir(root));
    QSaveFile f(syncDir(root) + "/base.json");
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(m.toBytes());
    return f.commit();
}

LocalStatus SyncEngine::localStatus(InstanceContext& ctx)
{
    LocalStatus s;
    Manifest base;
    if (!loadBase(ctx.root, base))
        return s;
    s.linked = true;
    s.baseRev = base.rev;
    s.lastSync = base.writtenAt;
    SyncSelection sel = ctx.selection;
    withCore(sel);
    if (!selEqual(sel, selOf(base))) {
        s.localChanges = true;
        return s;
    }
    Manifest local;
    ManifestBuilder builder(ctx.root, ctx.gameDir, sel);
    if (!builder.build(local))
        return s;
    if (local.files.size() != base.files.size())
        s.localChanges = true;
    else
        for (auto it = local.files.cbegin(); it != local.files.cend(); ++it)
            if (base.files.value(it.key()).sha256 != it->sha256) {
                s.localChanges = true;
                break;
            }
    if (!s.localChanges && ctx.readCfg) {
        bool w, u;
        QStringList c;
        SyncPlanner::mergeCfg(base.instanceCfg, ctx.readCfg(), base.instanceCfg, w, u, c);
        s.localChanges = u;
    }
    return s;
}

Result SyncEngine::runParallel(int count, const std::function<Result(CloudBackend&, int)>& fn)
{
    if (count == 0)
        return Result::success();
    std::atomic_int next{ 0 };
    QMutex mutex;
    Result firstError;
    std::atomic_bool failed{ false };
    auto worker = [&](CloudBackend& b) {
        while (!failed.load()) {
            const int i = next.fetch_add(1);
            if (i >= count)
                break;
            if (m_cancel && m_cancel->load()) {
                QMutexLocker l(&mutex);
                if (!failed.exchange(true))
                    firstError = Result::fail(Status::Cancelled, "Cancelled");
                break;
            }
            auto r = fn(b, i);
            if (!r.ok()) {
                QMutexLocker l(&mutex);
                if (!failed.exchange(true))
                    firstError = r;
            }
        }
    };
    const int threads = qMin(m_parallel, count);
    QList<QThread*> pool;
    QList<std::shared_ptr<CloudBackend>> clones;
    for (int t = 1; t < threads; t++) {
        std::shared_ptr<CloudBackend> c = m_backend->clone();
        c->setCancelToken(m_cancel);
        clones << c;
        pool << QThread::create([&worker, c]() { worker(*c); });
        pool.last()->start();
    }
    worker(*m_backend);
    for (auto* t : pool) {
        t->wait();
        delete t;
    }
    return failed ? firstError : Result::success();
}

Result SyncEngine::uploadBlobs(const QList<PlanItem>& items, const QString& root, SyncReport& rep, const ProgressFn& progress)
{
    // unique content that needs storing
    QList<FileEntry> todo;
    QSet<QString> seen;
    qint64 total = 0;
    for (const auto& it : items) {
        if (it.action != Action::Upload || it.local.download.isValid() || seen.contains(it.local.sha256))
            continue;
        seen.insert(it.local.sha256);
        todo << it.local;
        total += it.local.size;
    }
    std::atomic<qint64> done{ 0 };
    std::atomic_int files{ 0 };
    QMutex progressMutex;
    auto r = runParallel(todo.size(), [&](CloudBackend& b, int i) {
        const auto& e = todo[i];
        qint64 sent = 0;
        auto res = m_blobs.upload(b, e.sha256, root + "/" + e.path, &sent);
        if (res.ok()) {
            done += e.size;
            files++;
            if (progress) {
                QMutexLocker l(&progressMutex);
                progress(QStringLiteral("Uploading %1").arg(QFileInfo(e.path).fileName()), done, total);
            }
        } else if (res.error.isEmpty()) {
            res.error = "Couldn't upload " + e.path;
        }
        return res;
    });
    rep.bytesUp = done;
    rep.uploaded = files;
    return r;
}

Result SyncEngine::downloadToStaging(const QList<PlanItem>& items, const QString& root, SyncReport& rep, const ProgressFn& progress)
{
    QList<FileEntry> todo;
    QSet<QString> seen;
    qint64 total = 0;
    for (const auto& it : items) {
        if (it.action != Action::Download && it.action != Action::DownloadAs)
            continue;
        const auto& e = it.remote;
        if (seen.contains(e.sha256))
            continue;
        seen.insert(e.sha256);
        // already staged by an earlier, interrupted attempt?
        const QString sp = stagingPath(root, e.sha256);
        if (QFileInfo::exists(sp) && fileSha(sp) == e.sha256)
            continue;
        // already somewhere in the instance with the same content? copy locally
        todo << e;
        total += e.size;
    }
    QDir().mkpath(syncDir(root) + "/staging");
    std::atomic<qint64> done{ 0 };
    std::atomic_int files{ 0 };
    QMutex progressMutex;
    auto r = runParallel(todo.size(), [&](CloudBackend& b, int i) -> Result {
        const auto& e = todo[i];
        QByteArray data;
        if (e.download.isValid()) {
            BlockingHttp http;
            http.setCancelToken(m_cancel);
            auto resp = http.send("GET", QUrl(e.download.url));
            Result linkErr;
            if (resp.status != 200)
                linkErr = Result::fail(Status::Error, QStringLiteral("Couldn't download %1 from %2 (%3)")
                                                          .arg(QFileInfo(e.path).fileName(), QUrl(e.download.url).host(),
                                                               resp.status ? QString::number(resp.status) : resp.networkError));
            else if (!ModResolver::verify(e.download, resp.body) || sha256Hex(resp.body) != e.sha256)
                linkErr = Result::fail(Status::Error, "The downloaded copy of " + QFileInfo(e.path).fileName() + " didn't match");
            else
                data = resp.body;
            if (!linkErr.ok()) {
                if (m_cancel && m_cancel->load())
                    return Result::fail(Status::Cancelled, {});
                // An older copy of the file may still be in the cloud (synced before links were used).
                if (!m_blobs.download(b, e.sha256, data).ok())
                    return linkErr;
            }
        } else {
            auto res = m_blobs.download(b, e.sha256, data);
            if (!res.ok()) {
                if (res.error.isEmpty())
                    res.error = "Couldn't download " + e.path;
                return res;
            }
        }
        QSaveFile f(stagingPath(root, e.sha256));
        if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit())
            return Result::fail(Status::Error, "Couldn't write to the instance folder (disk full?)");
        done += e.size;
        files++;
        if (progress) {
            QMutexLocker l(&progressMutex);
            progress(QStringLiteral("Downloading %1").arg(QFileInfo(e.path).fileName()), done, total);
        }
        return Result::success();
    });
    rep.bytesDown = done;
    return r;
}

// Journal entry: put content `sha` (from staging) at `path`, or remove `path` when it
// still holds `oldSha`. Re-running a journal is harmless.
bool SyncEngine::applyLocal(const QString& root, const QList<PlanItem>& items, SyncReport& rep, QString* error)
{
    QJsonArray ops;
    for (const auto& it : items) {
        if (it.action == Action::Download)
            ops << QJsonObject{ { "path", it.path }, { "sha", it.remote.sha256 }, { "mtime", it.remote.mtime } };
        else if (it.action == Action::DownloadAs)
            ops << QJsonObject{ { "path", it.targetPath }, { "sha", it.remote.sha256 }, { "mtime", it.remote.mtime } };
        else if (it.action == Action::DeleteLocal)
            ops << QJsonObject{ { "path", it.path }, { "oldSha", it.local.sha256 } };
    }
    if (ops.isEmpty())
        return true;
    const QString stamp = QDateTime::currentDateTimeUtc().toString("yyyyMMdd-HHmmss");
    if (!writeJson(journalPath(root), QJsonDocument(QJsonObject{ { "trash", stamp }, { "ops", ops } }))) {
        if (error)
            *error = "Couldn't write to the instance folder";
        return false;
    }
    recoverJournal(root);
    for (const auto& o : ops) {
        const auto obj = o.toObject();
        if (obj.contains("sha"))
            rep.downloaded++;
        else
            rep.removedLocal++;
    }
    if (QFileInfo::exists(journalPath(root))) {
        if (error)
            *error = "Some files couldn't be replaced. Close Minecraft and anything using the instance folder, then sync again.";
        return false;
    }
    return true;
}

void SyncEngine::recoverJournal(const QString& root)
{
    QFile f(journalPath(root));
    if (!f.open(QIODevice::ReadOnly))
        return;
    const auto doc = QJsonDocument::fromJson(f.readAll()).object();
    f.close();
    const QString trashDir = syncDir(root) + "/trash/" + doc.value("trash").toString("unknown");
    bool allOk = true;
    QList<QPair<QString, QString>> placed;
    for (const auto& v : doc.value("ops").toArray()) {
        const auto o = v.toObject();
        const QString rel = o.value("path").toString();
        if (rel.isEmpty() || rel.contains("..") || QDir::isAbsolutePath(rel))
            continue;
        const QString abs = root + "/" + rel;
        if (o.contains("sha")) {
            const QString sha = o.value("sha").toString();
            if (QFileInfo::exists(abs) && fileSha(abs) == sha) {
                placed << qMakePair(rel, sha);
                continue;
            }
            const QString staged = stagingPath(root, sha);
            if (!QFileInfo::exists(staged)) {
                allOk = false;  // next sync downloads it again
                continue;
            }
            if (!moveToTrash(root, trashDir, rel)) {
                allOk = false;
                continue;
            }
            QDir().mkpath(QFileInfo(abs).absolutePath());
            const QString tmp = abs + ".pstmp";
            QFile::remove(tmp);
            if (!QFile::copy(staged, tmp) || !QFile::rename(tmp, abs)) {
                QFile::remove(tmp);
                allOk = false;
                continue;
            }
            QFile out(abs);
            const qint64 mt = o.value("mtime").toInteger();
            if (mt > 0 && out.open(QIODevice::ReadWrite)) {
                out.setFileTime(QDateTime::fromMSecsSinceEpoch(mt), QFileDevice::FileModificationTime);
                out.close();
            }
            placed << qMakePair(rel, sha);
        } else {
            const QString oldSha = o.value("oldSha").toString();
            if (!QFileInfo::exists(abs))
                continue;
            if (!oldSha.isEmpty() && fileSha(abs) != oldSha)
                continue;  // changed again since; leave it for the next sync
            if (!moveToTrash(root, trashDir, rel))
                allOk = false;
            else
                removeEmptyParents(root, rel);
        }
    }
    updateHashCache(root, placed);
    if (allOk) {
        QFile::remove(journalPath(root));
        QDir(syncDir(root) + "/staging").removeRecursively();
        pruneTrash(root);
    }
}

void SyncEngine::writeHistory(const QString& uuid, qint64 oldRev, const QByteArray& oldRaw)
{
    if (oldRaw.isEmpty())
        return;
    m_backend->put(Remote::history(uuid, oldRev), oldRaw);
    QList<RemoteEntry> list;
    if (!m_backend->list(Remote::historyDir(uuid), list).ok())
        return;
    QList<qint64> revs;
    for (const auto& e : list)
        if (!e.isDir && e.name.endsWith(".json"))
            revs << e.name.chopped(5).toLongLong();
    std::sort(revs.begin(), revs.end());
    while (revs.size() > Remote::kHistoryKeep)
        m_backend->remove(Remote::history(uuid, revs.takeFirst()));
}

void SyncEngine::updateIndex(const Manifest& m)
{
    for (int attempt = 0; attempt < 3; attempt++) {
        RemoteEntry st;
        QJsonObject root;
        QString etag;
        bool exists = false;
        auto s = m_backend->stat(Remote::index(), st);
        if (s.ok()) {
            QByteArray data;
            if (!m_backend->get(Remote::index(), data).ok())
                return;
            root = QJsonDocument::fromJson(data).object();
            etag = st.etag;
            exists = true;
        } else if (s.status != Status::NotFound) {
            return;
        }
        root["schema"] = 1;
        auto instances = root.value("instances").toObject();
        instances[m.uuid] = QJsonObject{ { "name", m.name },
                                         { "rev", m.rev },
                                         { "updatedAt", m.writtenAt },
                                         { "updatedBy", m.writtenByName },
                                         { "size", m.totalSize() } };
        root["instances"] = instances;
        const QString createOnly;
        auto r = m_backend->put(Remote::index(), QJsonDocument(root).toJson(), exists ? &etag : &createOnly);
        if (r.status != Status::Conflict)
            return;
    }
}

SyncReport SyncEngine::sync(InstanceContext& ctx, const ProgressFn& progress)
{
    recoverJournal(ctx.root);
    for (int attempt = 0; attempt < kMaxManifestRetries; attempt++) {
        bool retry = false;
        auto rep = syncOnce(ctx, progress, retry);
        if (!retry)
            return rep;
    }
    SyncReport rep;
    rep.error = "Another PC kept changing this instance in the cloud. Try again in a minute.";
    return rep;
}

SyncReport SyncEngine::syncOnce(InstanceContext& ctx, const ProgressFn& progress, bool& retry)
{
    SyncReport rep;
    retry = false;
    auto fail = [&](const Result& r) {
        rep.outcome = r.status == Status::Cancelled ? SyncReport::Outcome::Cancelled : SyncReport::Outcome::Failed;
        rep.error = r.error;
        return rep;
    };
    if (progress)
        progress("Checking the cloud", 0, 0);

    Manifest base;
    const bool baseKnown = loadBase(ctx.root, base);

    Manifest remote;
    QString etag;
    QByteArray remoteRaw;
    bool remoteExists = false;
    auto r = fetchManifest(*m_backend, ctx.uuid, remote, etag, remoteExists, &remoteRaw);
    if (!r.ok())
        return fail(r);
    rep.remoteDeviceName = remote.writtenByName;

    // Which selection applies: a change made here wins, otherwise follow the cloud.
    SyncSelection localSel = ctx.selection;
    withCore(localSel);
    SyncSelection eff;
    if (!baseKnown)
        eff = remoteExists ? selOf(remote) : localSel;
    else if (!selEqual(localSel, selOf(base)))
        eff = localSel;
    else
        eff = remoteExists ? selOf(remote) : localSel;
    withCore(eff);
    rep.selection = eff;

    if (progress)
        progress("Checking files", 0, 0);
    Manifest local;
    ManifestBuilder builder(ctx.root, ctx.gameDir, eff);
    QString err;
    if (!builder.build(local, &err))
        return fail(Result::fail(Status::Error, err));
    for (const auto& c : builder.caseClashes())
        rep.warnings << "Skipped " + c + " (two files differ only by capital letters)";
    ModResolver(ctx.root).resolve(local);
    if (ctx.readCfg)
        local.instanceCfg = ctx.readCfg();

    // Compare only what's selected on all three sides.
    Manifest b2 = base, r2 = remote;
    b2.files = SyncPlanner::filterToSelection(base.files, ctx.gameDir, eff);
    r2.files = SyncPlanner::filterToSelection(remote.files, ctx.gameDir, eff);

    PlanOptions opt;
    opt.baseKnown = baseKnown;
    opt.preferOnConflict = ctx.preferOnConflict;
    opt.remoteDeviceName = remote.writtenByName;
    SyncPlan plan = SyncPlanner::plan(b2, local, r2, opt);
    for (auto it = ctx.resolutions.cbegin(); it != ctx.resolutions.cend(); ++it)
        SyncPlanner::resolve(plan, it.key(), it.value(), remote.writtenByName);
    if (plan.hasUnresolved()) {
        rep.outcome = SyncReport::Outcome::NeedsChoice;
        rep.plan = plan;
        return rep;
    }
    for (const auto& k : plan.cfgConflictKeys)
        rep.warnings << "Setting " + k + " was changed on both PCs; kept this PC's value";

    // Final state: local after the plan runs.
    Manifest next;
    next.uuid = ctx.uuid;
    next.name = ctx.name;
    next.categories = eff.categories;
    next.worlds = eff.worlds;
    next.customPaths = eff.customPaths;
    next.includeCaches = eff.includeCaches;
    next.instanceCfg = plan.mergedCfg;
    next.files = SyncPlanner::finalFiles(plan, local);
    if (!next.worlds.isEmpty())
        for (const auto& it : plan.items)
            if (it.action == Action::DownloadAs) {
                const QString w = CategoryRules::worldOf(it.targetPath.mid(ctx.gameDir.size() + 1));
                if (!w.isEmpty() && !next.worlds.contains(w))
                    next.worlds << w;
            }

    // Mods are stored as download links where Prism's metadata allows it. Keep a link the
    // cloud already has for the same file (this PC may not have looked it up yet), and
    // rewrite the cloud list when this PC found links the cloud didn't have, so old
    // copies of those files stop being needed.
    bool linksAdded = false;
    for (auto it = next.files.begin(); it != next.files.end(); ++it) {
        auto& e = it.value();
        const auto rit = remote.files.constFind(it.key());
        if (rit == remote.files.cend() || rit->sha256 != e.sha256)
            continue;
        if (!e.download.isValid() && rit->download.isValid())
            e.download = rit->download;
        else if (e.download.isValid() && !rit->download.isValid())
            linksAdded = true;
    }

    const bool selChanged = !remoteExists || !selEqual(eff, selOf(remote));
    // Files of categories that were dropped from the selection leave the cloud.
    const bool droppedFiles = remote.files.size() != r2.files.size();
    const bool needWrite = plan.remoteChanges() || selChanged || droppedFiles || linksAdded || remote.name != ctx.name;

    if (!needWrite && !plan.localChanges()) {
        // Nothing to move. Record the base if this is the first time.
        next.rev = remote.rev;
        next.writtenBy = remote.writtenBy;
        next.writtenByName = remote.writtenByName;
        next.writtenAt = remote.writtenAt;
        if (!baseKnown || base.rev != next.rev || !selEqual(selOf(base), eff) || base.files != next.files)
            saveBase(ctx.root, next);
        rep.rev = next.rev;
        rep.outcome = SyncReport::Outcome::UpToDate;
        return rep;
    }

    // 1. upload new content, 2. fetch cloud content into staging (nothing local changes yet)
    r = uploadBlobs(plan.items, ctx.root, rep, progress);
    if (!r.ok())
        return fail(r);
    r = downloadToStaging(plan.items, ctx.root, rep, progress);
    if (!r.ok())
        return fail(r);

    // 3. publish the new cloud state, only if nobody else did meanwhile
    if (needWrite) {
        next.rev = remote.rev + 1;
        next.parentRev = remote.rev;
        next.writtenBy = m_device.id;
        next.writtenByName = m_device.name;
        next.writtenAt = QDateTime::currentMSecsSinceEpoch();
        if (progress)
            progress("Saving to the cloud", 0, 0);
        const QString createOnly;
        QString newEtag;
        r = m_backend->put(Remote::manifest(ctx.uuid), next.toBytes(), remoteExists ? &etag : &createOnly, &newEtag);
        if (r.status == Status::Conflict) {
            retry = true;
            return rep;
        }
        if (!r.ok())
            return fail(r);
        rep.removedRemote = plan.count(Action::DeleteRemote);
        if (remoteExists)
            writeHistory(ctx.uuid, remote.rev, remoteRaw);
        updateIndex(next);
    } else {
        next.rev = remote.rev;
        next.writtenBy = remote.writtenBy;
        next.writtenByName = remote.writtenByName;
        next.writtenAt = remote.writtenAt;
    }
    rep.rev = next.rev;

    // 4. apply cloud changes to the folder
    if (progress)
        progress("Updating the instance", 0, 0);
    if (!applyLocal(ctx.root, plan.items, rep, &err)) {
        rep.outcome = SyncReport::Outcome::Failed;
        rep.error = err;
        return rep;
    }
    if (plan.cfgWriteLocal && ctx.writeCfg && !ctx.writeCfg(plan.mergedCfg))
        rep.warnings << "Couldn't update the instance settings";

    saveBase(ctx.root, next);
    rep.outcome = SyncReport::Outcome::Synced;
    return rep;
}

}  // namespace Sync
