// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QHash>
#include <QVariantMap>
#include <memory>

#include "sync/core/InstanceLock.h"
#include "sync/core/PlaySessions.h"
#include "sync/core/PlaytimeLedger.h"
#include "sync/core/SyncEngine.h"
#include "tasks/Task.h"

// Everything a sync of one instance needs, copied so the worker thread never
// touches launcher objects.
struct SyncJob {
    enum class Mode { Sync, Pull, ReleaseLockOnly };
    Mode mode = Mode::Sync;
    QString instanceId;  // empty for Pull
    QString root;
    QString uuid;
    QString name;
    QString gameDir;  // empty = detect
    Sync::SyncSelection selection;
    QVariantMap cfg;  // synced instance.cfg keys, snapshot
    QHash<QString, Sync::Choice> resolutions;
    Sync::Choice prefer = Sync::Choice::Unresolved;
    bool acquireLock = false;
    bool releaseLock = false;
    bool publishPlaytime = true;
    qint64 deviceSeconds = 0;  // this PC's playtime for the instance
    // Folders (relative to root) whose mods/packs are looked up on Modrinth/CurseForge
    // first, so they sync as download links. Empty = skip the lookup.
    QStringList metadataFolders;
};

struct SyncJobResult {
    Sync::SyncReport report;
    bool cfgChanged = false;
    QVariantMap cfg;
    bool playtimeOk = false;
    qint64 othersSeconds = 0;
    QList<Sync::PlaytimeEntry> playtime;
    Sync::InstanceLock::Outcome lock = Sync::InstanceLock::Outcome::Failed;
    bool lockTried = false;
    Sync::LockInfo lockHolder;
    QString gameDir;
};

class SyncTask : public Task {
    Q_OBJECT
   public:
    SyncTask(std::unique_ptr<Sync::CloudBackend> backend, Sync::DeviceInfo device, int parallel, SyncJob job);
    ~SyncTask() override;
    const SyncJob& job() const { return m_job; }
    const SyncJobResult& result() const { return m_result; }
    bool abort() override;

   protected:
    void executeTask() override;

   private:
    void startWorker();
    void run();
    std::shared_ptr<Sync::CloudBackend> m_backend;
    Sync::DeviceInfo m_device;
    int m_parallel;
    SyncJob m_job;
    SyncJobResult m_result;
    Sync::CancelToken m_cancel;
    class QThread* m_thread = nullptr;
    Task::Ptr m_metadata;
};
