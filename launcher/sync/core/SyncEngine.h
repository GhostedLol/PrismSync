// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QHash>
#include <functional>
#include <memory>

#include "BlobStore.h"
#include "Manifest.h"
#include "ManifestBuilder.h"
#include "SyncPlanner.h"
#include "backends/CloudBackend.h"

namespace Sync {

struct DeviceInfo {
    QString id;
    QString name;
};

struct InstanceContext {
    QString root;     // the instance folder
    QString uuid;
    QString name;
    QString gameDir;  // ".minecraft" or "minecraft"
    SyncSelection selection;  // this copy's current choice
    std::function<QVariantMap()> readCfg;               // synced instance.cfg keys
    std::function<bool(const QVariantMap&)> writeCfg;   // apply synced keys
    QHash<QString, Choice> resolutions;                  // conflict key -> choice
    Choice preferOnConflict = Choice::Unresolved;        // e.g. KeepRemote for "use the cloud copy"
};

struct SyncReport {
    enum class Outcome { UpToDate, Synced, NeedsChoice, Failed, Cancelled };
    Outcome outcome = Outcome::Failed;
    QString error;
    SyncPlan plan;  // filled for NeedsChoice
    QString remoteDeviceName;
    SyncSelection selection;  // the selection now in effect; the app should store it
    qint64 rev = 0;
    int uploaded = 0, downloaded = 0, removedLocal = 0, removedRemote = 0;
    qint64 bytesUp = 0, bytesDown = 0;
    QStringList warnings;
    bool ok() const { return outcome == Outcome::UpToDate || outcome == Outcome::Synced; }
};

struct LocalStatus {
    bool linked = false;      // synced at least once
    bool localChanges = false;
    qint64 baseRev = 0;
    qint64 lastSync = 0;
};

using ProgressFn = std::function<void(const QString& status, qint64 done, qint64 total)>;

class SyncEngine {
   public:
    SyncEngine(std::shared_ptr<CloudBackend> backend, DeviceInfo device, int parallel = 4);
    void setCancelToken(CancelToken t);

    // Push and pull one instance. Blocking: run on a worker thread.
    SyncReport sync(InstanceContext& ctx, const ProgressFn& progress = {});

    // Compare the folder against the last sync without touching the network.
    static LocalStatus localStatus(InstanceContext& ctx);

    static Result fetchManifest(CloudBackend& b, const QString& uuid, Manifest& out, QString& etag, bool& exists, QByteArray* raw = nullptr);
    static bool loadBase(const QString& root, Manifest& out);
    static bool saveBase(const QString& root, const Manifest& m);
    static QString syncDir(const QString& root) { return root + "/.sync"; }
    // Finish an interrupted apply step (after a crash). Safe to call any time.
    static void recoverJournal(const QString& root);

   private:
    SyncReport syncOnce(InstanceContext& ctx, const ProgressFn& progress, bool& retry);
    Result uploadBlobs(const QList<PlanItem>& items, const QString& root, SyncReport& rep, const ProgressFn& progress);
    Result downloadToStaging(const QList<PlanItem>& items, const QString& root, SyncReport& rep, const ProgressFn& progress);
    Result runParallel(int count, const std::function<Result(CloudBackend&, int)>& fn);
    static bool applyLocal(const QString& root, const QList<PlanItem>& items, SyncReport& rep, QString* error);
    void writeHistory(const QString& uuid, qint64 oldRev, const QByteArray& oldRaw);
    void updateIndex(const Manifest& m);

    std::shared_ptr<CloudBackend> m_backend;
    DeviceInfo m_device;
    int m_parallel;
    CancelToken m_cancel;
    BlobStore m_blobs;
};

}  // namespace Sync
