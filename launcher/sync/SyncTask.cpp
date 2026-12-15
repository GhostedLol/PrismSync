// SPDX-License-Identifier: GPL-3.0-only
#include "SyncTask.h"

#include <QDateTime>
#include <QDir>
#include <QThread>

#include "SyncMetadata.h"

using namespace Sync;

SyncTask::SyncTask(std::unique_ptr<CloudBackend> backend, DeviceInfo device, int parallel, SyncJob job)
    : m_backend(std::move(backend)), m_device(std::move(device)), m_parallel(parallel), m_job(std::move(job))
{
    m_cancel = std::make_shared<std::atomic_bool>(false);
    m_backend->setCancelToken(m_cancel);
    setAbortable(true);
}

SyncTask::~SyncTask()
{
    if (m_thread) {
        m_cancel->store(true);
        m_thread->wait();
        delete m_thread;
    }
}

bool SyncTask::abort()
{
    m_cancel->store(true);
    if (m_metadata) {
        m_metadata->abort();
        return true;
    }
    return true;
}

void SyncTask::executeTask()
{
    if (!m_job.metadataFolders.isEmpty() && m_job.mode == SyncJob::Mode::Sync) {
        auto md = makeShared<SyncMetadataTask>(m_job.root, m_job.metadataFolders);
        m_metadata = md;
        connect(md.get(), &Task::status, this, [this](const QString& s) { setStatus(s); });
        connect(md.get(), &Task::finished, this, [this] {
            m_metadata.reset();
            if (m_cancel->load()) {
                emitAborted();
                return;
            }
            startWorker();
        });
        md->start();
        return;
    }
    startWorker();
}

void SyncTask::startWorker()
{
    setStatus(tr("Connecting to the cloud…"));
    m_thread = QThread::create([this] { run(); });
    connect(m_thread, &QThread::finished, this, [this] {
        const auto& rep = m_result.report;
        using O = SyncReport::Outcome;
        if (rep.outcome == O::Cancelled)
            emitAborted();
        else if (rep.outcome == O::Failed)
            emitFailed(rep.error);
        else
            emitSucceeded();  // NeedsChoice is a successful run that the caller inspects
    });
    m_thread->start();
}

void SyncTask::run()
{
    auto progress = [this](const QString& status, qint64 done, qint64 total) {
        QMetaObject::invokeMethod(this, [this, status, done, total] {
            setStatus(status);
            if (total > 0)
                setProgress(done, total);
        });
    };
    auto& rep = m_result.report;
    auto con = m_backend->connect();
    if (!con.ok()) {
        rep.outcome = con.status == Status::Cancelled ? SyncReport::Outcome::Cancelled : SyncReport::Outcome::Failed;
        rep.error = con.error;
        return;
    }

    if (m_job.mode == SyncJob::Mode::ReleaseLockOnly) {
        InstanceLock::release(*m_backend, m_job.uuid, m_device.id);
        rep.outcome = SyncReport::Outcome::UpToDate;
        return;
    }

    QString gameDir = m_job.gameDir;
    if (m_job.mode == SyncJob::Mode::Pull) {
        Manifest remote;
        QString etag;
        bool exists = false;
        auto r = SyncEngine::fetchManifest(*m_backend, m_job.uuid, remote, etag, exists);
        if (!r.ok() || !exists) {
            rep.outcome = SyncReport::Outcome::Failed;
            rep.error = r.ok() ? tr("This instance is no longer in the cloud.") : r.error;
            return;
        }
        gameDir = ".minecraft";
        for (const auto& path : remote.files.keys()) {
            if (path.startsWith("minecraft/")) {
                gameDir = "minecraft";
                break;
            }
            if (path.startsWith(".minecraft/"))
                break;
        }
        QDir().mkpath(m_job.root);
    }
    if (gameDir.isEmpty())
        gameDir = ManifestBuilder::detectGameDir(m_job.root);
    m_result.gameDir = gameDir;

    InstanceContext ctx;
    ctx.root = m_job.root;
    ctx.uuid = m_job.uuid;
    ctx.name = m_job.name;
    ctx.gameDir = gameDir;
    ctx.selection = m_job.selection;
    ctx.resolutions = m_job.resolutions;
    ctx.preferOnConflict = m_job.prefer;
    const QVariantMap snapshot = m_job.cfg;
    ctx.readCfg = [snapshot] { return snapshot; };
    ctx.writeCfg = [this](const QVariantMap& m) {
        m_result.cfg = m;
        m_result.cfgChanged = true;
        return true;
    };

    SyncEngine engine(m_backend, m_device, m_parallel);
    engine.setCancelToken(m_cancel);
    rep = engine.sync(ctx, progress);
    if (!rep.ok())
        return;

    if (m_job.publishPlaytime) {
        progress(tr("Updating playtime"), 0, 0);
        bool ok = true;
        if (m_job.deviceSeconds > 0) {
            PlaytimeEntry e;
            e.id = m_device.id;
            e.deviceId = m_device.id;
            e.deviceName = m_device.name;
            e.seconds = m_job.deviceSeconds;
            e.updatedAt = QDateTime::currentMSecsSinceEpoch();
            ok = PlaytimeLedger::publish(*m_backend, m_job.uuid, e).ok();
        }
        if (ok && PlaytimeLedger::fetchAll(*m_backend, m_job.uuid, m_result.playtime).ok()) {
            m_result.playtimeOk = true;
            m_result.othersSeconds = PlaytimeLedger::othersTotal(m_result.playtime, m_device.id);
        }

        // Session details: this PC's own files up, the other PCs' changed files down.
        progress(tr("Updating playtime details"), 0, 0);
        SessionStore store(m_job.root);
        auto up = SessionLedger::publishOwn(*m_backend, m_job.uuid, m_device.id, store);
        auto down = up.ok() ? SessionLedger::fetchOthers(*m_backend, m_job.uuid, m_device.id, store) : up;
        if (m_result.playtimeOk)
            store.setLedgerSnapshot(PlaytimeLedger::snapshot(m_result.playtime));
        if (!down.ok() && down.status != Status::Cancelled)
            rep.warnings << tr("Playtime details didn't sync: %1").arg(down.error);
    }

    if (m_job.acquireLock) {
        LockInfo me;
        me.deviceId = m_device.id;
        me.deviceName = m_device.name;
        me.since = me.heartbeat = QDateTime::currentMSecsSinceEpoch();
        m_result.lockTried = true;
        m_result.lock = InstanceLock::acquire(*m_backend, m_job.uuid, me, &m_result.lockHolder, nullptr);
    }
    if (m_job.releaseLock)
        InstanceLock::release(*m_backend, m_job.uuid, m_device.id);
}
