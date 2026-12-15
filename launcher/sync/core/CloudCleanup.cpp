// SPDX-License-Identifier: GPL-3.0-only
#include "CloudCleanup.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QSet>

#include "BlobStore.h"
#include "InstanceLock.h"
#include "Manifest.h"
#include "RemoteLayout.h"

namespace Sync {

namespace {
QString tr(const char* s)
{
    return QCoreApplication::translate("Sync", s);
}

// Strips the game folder ("minecraft/" or ".minecraft/") from an instance-relative path.
QString gameRel(const QString& path)
{
    if (path.startsWith(".minecraft/"))
        return path.mid(11);
    if (path.startsWith("minecraft/"))
        return path.mid(10);
    return {};
}

Result readManifest(CloudBackend& b, const QString& path, Manifest& m, bool& exists)
{
    exists = false;
    QByteArray data;
    auto r = b.get(path, data);
    if (r.status == Status::NotFound)
        return Result::success();
    if (!r.ok())
        return r;
    QString err;
    if (!Manifest::fromBytes(data, m, &err))
        return Result::fail(Status::Error, tr("Couldn't read %1: %2").arg(path, err));
    exists = true;
    return Result::success();
}

struct Refs {
    QSet<QString> needed;     // content that only the cloud copy can provide
    QSet<QString> linked;     // content that current lists fetch from Modrinth/CurseForge
    QSet<QString> oldNeeded;  // content listed only in older versions (history)
};

// Reads every instance's current list and its saved older versions.
Result collect(CloudBackend& b, const QString& myDeviceId, Refs& refs, QMap<QString, qint64>& revs)
{
    QList<RemoteEntry> instances;
    auto r = b.list("instances", instances);
    if (r.status == Status::NotFound)
        return Result::success();
    if (!r.ok())
        return r;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (const auto& inst : instances) {
        if (!inst.isDir)
            continue;
        const QString uuid = inst.name;
        LockInfo lock;
        bool locked = false;
        r = InstanceLock::read(b, uuid, lock, locked);
        if (!r.ok())
            return r;
        if (locked && lock.deviceId != myDeviceId && !InstanceLock::isStale(lock, now))
            return Result::fail(Status::Conflict, tr("%1 is using one of your instances right now. Try again when it's closed.")
                                                      .arg(lock.deviceName.isEmpty() ? tr("Another PC") : lock.deviceName));
        Manifest m;
        bool exists = false;
        r = readManifest(b, Remote::manifest(uuid), m, exists);
        if (!r.ok())
            return r;
        if (exists) {
            revs.insert(uuid, m.rev);
            for (const auto& e : m.files) {
                if (e.download.isValid())
                    refs.linked.insert(e.sha256);
                else
                    refs.needed.insert(e.sha256);
            }
        }
        QList<RemoteEntry> hist;
        r = b.list(Remote::historyDir(uuid), hist);
        if (r.status == Status::NotFound)
            continue;
        if (!r.ok())
            return r;
        for (const auto& h : hist) {
            if (h.isDir || !h.name.endsWith(".json"))
                continue;
            Manifest old;
            bool oldExists = false;
            r = readManifest(b, Remote::historyDir(uuid) + "/" + h.name, old, oldExists);
            if (!r.ok())
                return r;
            for (const auto& e : old.files) {
                // Older versions keep their worlds and settings, but not mod caches,
                // which the mods rebuild.
                if (e.download.isValid() || !Cache::of(gameRel(e.path)).isEmpty())
                    continue;
                refs.oldNeeded.insert(e.sha256);
            }
        }
    }
    return Result::success();
}

bool isNeeded(const Refs& refs, const QString& sha)
{
    if (refs.needed.contains(sha))
        return true;
    // A file an older version needs, unless it can now be fetched from its download link.
    return refs.oldNeeded.contains(sha) && !refs.linked.contains(sha);
}
}  // namespace

Result CloudCleanup::scan(CloudBackend& b, const QString& myDeviceId, CleanupScan& out, const ProgressFn& progress, qint64 nowMs, qint64 minAgeMs)
{
    out = CleanupScan();
    out.deviceId = myDeviceId;
    if (nowMs <= 0)
        nowMs = QDateTime::currentMSecsSinceEpoch();
    if (progress)
        progress(tr("Reading your instances in the cloud"), 0, 0);
    Refs refs;
    auto r = collect(b, myDeviceId, refs, out.instanceRevs);
    if (!r.ok())
        return r;

    if (progress)
        progress(tr("Looking at stored files"), 0, 0);
    QList<RemoteEntry> buckets;
    r = b.list("blobs", buckets);
    if (r.status == Status::NotFound)
        return Result::success();
    if (!r.ok())
        return r;
    int done = 0;
    for (const auto& bucket : buckets) {
        if (progress)
            progress(tr("Looking at stored files"), done++, buckets.size());
        if (!bucket.isDir)
            continue;
        QList<RemoteEntry> files;
        r = b.list("blobs/" + bucket.name, files);
        if (!r.ok())
            return r;
        for (const auto& f : files) {
            if (f.isDir || !f.name.endsWith(".zst"))
                continue;
            const QString sha = f.name.chopped(4).toLower();
            if (sha.size() != 64)
                continue;  // not ours
            if (isNeeded(refs, sha)) {
                out.keptFiles++;
                out.keptBytes += f.size;
                continue;
            }
            // Unknown age counts as new: never delete something we can't date.
            if (f.modified <= 0 || nowMs - f.modified < minAgeMs) {
                out.recentSkipped++;
                continue;
            }
            out.unused.append({ BlobStore::pathFor(sha), f.size });
            out.unusedBytes += f.size;
        }
    }
    return Result::success();
}

Result CloudCleanup::removeUnused(CloudBackend& b, const CleanupScan& scan, int* removed, qint64* removedBytes, const ProgressFn& progress)
{
    if (removed)
        *removed = 0;
    if (removedBytes)
        *removedBytes = 0;
    if (scan.unused.isEmpty())
        return Result::success();
    // Check again right before deleting: if any instance synced since the scan, stop.
    Refs refs;
    QMap<QString, qint64> revs;
    auto r = collect(b, scan.deviceId, refs, revs);
    if (!r.ok())
        return r;
    if (revs != scan.instanceRevs)
        return Result::fail(Status::Conflict, tr("An instance was synced since the check. Nothing was deleted; check again."));
    int i = 0;
    for (const auto& blob : scan.unused) {
        if (progress)
            progress(tr("Deleting unused files"), i++, scan.unused.size());
        const QString sha = blob.path.section('/', -1).chopped(4);
        if (isNeeded(refs, sha))
            continue;
        r = b.remove(blob.path);
        if (!r.ok() && r.status != Status::NotFound)
            return r;
        if (removed)
            (*removed)++;
        if (removedBytes)
            *removedBytes += blob.size;
    }
    return Result::success();
}

}  // namespace Sync
