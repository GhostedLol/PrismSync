// SPDX-License-Identifier: GPL-3.0-only
#include "SyncManager.h"
#include "SyncMetadata.h"

#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QSysInfo>
#include <QThread>
#include <QTimer>
#include <QUuid>

#include "Application.h"
#include "BaseInstance.h"
#include "FileSystem.h"
#include "InstanceList.h"
#include "SyncSecrets.h"
#include "minecraft/MinecraftInstance.h"
#include "settings/INIFile.h"
#include "settings/SettingsObject.h"
#include "sync/core/RemoteLayout.h"
#include "sync/core/backends/KoofrBackend.h"
#include "sync/core/backends/LocalFolderBackend.h"
#include "sync/core/backends/WebDavBackend.h"
#include "ui/dialogs/ProgressDialog.h"
#include "ui/dialogs/SyncConflictDialog.h"

using namespace Sync;

namespace {
constexpr int kMaxActive = 2;
const QString kGroupKey = QStringLiteral("__group");

QStringList splitList(const QString& s)
{
    return s.split(',', Qt::SkipEmptyParts);
}

// Run fn on a worker thread while keeping the UI responsive.
template <typename F>
void runBlocking(F fn)
{
    QEventLoop loop;
    auto* t = QThread::create(fn);
    QObject::connect(t, &QThread::finished, &loop, &QEventLoop::quit);
    t->start();
    loop.exec();
    t->wait();
    delete t;
}
}  // namespace

SyncManager::SyncManager(SettingsObject* settings, InstanceList* instances, QObject* parent)
    : QObject(parent), m_settings(settings), m_instances(instances)
{
    registerSettings(settings);
    if (m_settings->get("SyncDeviceId").toString().isEmpty())
        m_settings->set("SyncDeviceId", QUuid::createUuid().toString(QUuid::Id128).left(12));
    if (m_settings->get("SyncDeviceName").toString().isEmpty())
        m_settings->set("SyncDeviceName", QSysInfo::machineHostName());

    connect(m_instances, &InstanceList::instancesChanged, this, [this] {
        // New instances (created, imported, copied) get linked when that's switched on.
        if (!isEnabled())
            return;
        checkCopiedInstances();
        const bool linkNew = m_settings->get("SyncLinkNewInstances").toBool();
        for (int i = 0; i < m_instances->count(); i++) {
            auto* inst = m_instances->at(i);
            if (!m_info.contains(inst->id())) {
                if (linkNew && !isLinked(inst) && !inst->settings()->get("SyncOptOut").toBool() && m_started)
                    setLinked(inst, true);
                m_info.insert(inst->id(), InstanceSyncInfo{ isLinked(inst) ? SyncState::Unknown : SyncState::Off });
            }
        }
        emit summaryChanged();
    });
}

SyncManager::~SyncManager()
{
    for (auto& t : m_queue)
        if (t)
            t->abort();
}

void SyncManager::registerSettings(SettingsObject* s)
{
    if (s->contains("SyncEnabled"))
        return;
    s->registerSetting("SyncEnabled", false);
    s->registerSetting("SyncProvider", "koofr");  // koofr | webdav | folder
    s->registerSetting("SyncKoofrEmail", "");
    s->registerSetting("SyncKoofrUrl", "https://app.koofr.net");
    s->registerSetting("SyncWebDavUrl", "");
    s->registerSetting("SyncWebDavUser", "");
    s->registerSetting("SyncFolderPath", "");
    s->registerSetting("SyncRootFolder", "PrismSync");
    s->registerSetting("SyncDeviceId", "");
    s->registerSetting("SyncDeviceName", "");
    s->registerSetting("SyncOnStartup", true);
    s->registerSetting("SyncBeforeLaunch", true);
    s->registerSetting("SyncAfterExit", true);
    s->registerSetting("SyncLinkNewInstances", true);
    s->registerSetting("SyncDefaultCategories", Category::defaults().join(','));
    s->registerSetting("SyncMemorySettings", false);
    s->registerSetting("SyncParallel", 4);
    s->registerSetting("SyncModLinks", true);
}

void SyncManager::registerInstanceSettings(SettingsObject* s)
{
    s->registerSetting("SyncLinked", false);
    s->registerSetting("SyncOptOut", false);
    s->registerSetting("SyncCategories", "");
    s->registerSetting("SyncWorlds", "");
    s->registerSetting("SyncCustomPaths", "");
    s->registerSetting("SyncIncludeCaches", "");
    s->registerSetting("SyncPlaytimeOthers", 0);
}

bool SyncManager::isLocalOnlyKey(const QString& key, bool syncMemory)
{
    // Machine-specific settings never leave this PC: Java install, OS-specific
    // launch commands and native library tweaks, window size, playtime counters.
    static const QSet<QString> local = {
        "uuid", "JavaPath", "OverrideJavaLocation", "OverrideJava", "AutomaticJava", "JavaVersion", "JavaArchitecture",
        "JavaRealArchitecture", "JavaVendor", "JavaSignature", "IgnoreJavaCompatibility", "IgnoreJavaWizard",
        "lastLaunchTime", "lastTimePlayed", "totalTimePlayed", "linkedInstances", "shortcuts", "InstanceAccountId",
        "UseAccountForInstance", "PreLaunchCommand", "WrapperCommand", "PostExitCommand", "OverrideCommands",
        "EnableFeralGamemode", "EnableMangoHud", "UseDiscreteGpu", "UseZink", "UseNativeOpenAL", "UseNativeGLFW",
        "CustomOpenALPath", "CustomGLFWPath", "OverrideNativeWorkarounds", "Env", "OverrideEnv", "LaunchMaximized",
        "MinecraftWinWidth", "MinecraftWinHeight", "OverrideWindow", "OverrideConsole", "ShowConsole", "AutoCloseConsole",
        "ShowConsoleOnError", "OverrideGameTime", "RecordGameTime", "ShowGameTime",
    };
    static const QSet<QString> memory = { "MinMemAlloc", "MaxMemAlloc", "PermGen", "OverrideMemory", "LowMemWarning" };
    if (key.startsWith("Sync") || local.contains(key))
        return true;
    return !syncMemory && memory.contains(key);
}

bool SyncManager::isEnabled() const
{
    return m_settings->get("SyncEnabled").toBool() && isConfigured();
}

bool SyncManager::isConfigured() const
{
    const QString p = m_settings->get("SyncProvider").toString();
    if (p == "koofr")
        return !m_settings->get("SyncKoofrEmail").toString().isEmpty();
    if (p == "webdav")
        return !m_settings->get("SyncWebDavUrl").toString().isEmpty();
    if (p == "folder")
        return !m_settings->get("SyncFolderPath").toString().isEmpty();
    return false;
}

QString SyncManager::secretAccount(const QString& provider, const QString& user)
{
    return provider + ":" + user;
}

QString SyncManager::providerDescription() const
{
    const QString p = m_settings->get("SyncProvider").toString();
    if (p == "koofr")
        return tr("Koofr (%1)").arg(m_settings->get("SyncKoofrEmail").toString());
    if (p == "webdav")
        return tr("WebDAV (%1)").arg(QUrl(m_settings->get("SyncWebDavUrl").toString()).host());
    return tr("Folder (%1)").arg(m_settings->get("SyncFolderPath").toString());
}

DeviceInfo SyncManager::device() const
{
    return { m_settings->get("SyncDeviceId").toString(), m_settings->get("SyncDeviceName").toString() };
}

std::unique_ptr<CloudBackend> SyncManager::makeBackend(QString* error) const
{
    const QString p = m_settings->get("SyncProvider").toString();
    const QString root = m_settings->get("SyncRootFolder").toString().trimmed().isEmpty() ? "PrismSync"
                                                                                           : m_settings->get("SyncRootFolder").toString().trimmed();
    if (p == "koofr") {
        KoofrBackend::Config c;
        c.baseUrl = m_settings->get("SyncKoofrUrl").toString();
        c.email = m_settings->get("SyncKoofrEmail").toString();
        c.appPassword = SyncSecrets::load(secretAccount(p, c.email));
        c.rootFolder = root;
        if (c.email.isEmpty() || c.appPassword.isEmpty()) {
            if (error)
                *error = tr("Enter your Koofr email and app password in Settings > Sync.");
            return nullptr;
        }
        return std::make_unique<KoofrBackend>(c);
    }
    if (p == "webdav") {
        WebDavBackend::Config c;
        c.url = m_settings->get("SyncWebDavUrl").toString();
        c.user = m_settings->get("SyncWebDavUser").toString();
        c.password = SyncSecrets::load(secretAccount(p, c.user + "@" + QUrl(c.url).host()));
        c.rootFolder = root;
        if (c.url.isEmpty()) {
            if (error)
                *error = tr("Enter the WebDAV address in Settings > Sync.");
            return nullptr;
        }
        return std::make_unique<WebDavBackend>(c);
    }
    const QString folder = m_settings->get("SyncFolderPath").toString();
    if (folder.isEmpty()) {
        if (error)
            *error = tr("Choose a sync folder in Settings > Sync.");
        return nullptr;
    }
    return std::make_unique<LocalFolderBackend>(QDir(folder).filePath(root));
}

bool SyncManager::isLinked(BaseInstance* inst) const
{
    return inst && inst->settings()->get("SyncLinked").toBool();
}

void SyncManager::setLinked(BaseInstance* inst, bool linked)
{
    inst->settings()->set("SyncLinked", linked);
    inst->settings()->set("SyncOptOut", !linked);
    if (!linked) {
        inst->settings()->set("SyncPlaytimeOthers", 0);
        QDir(SyncEngine::syncDir(inst->instanceRoot())).removeRecursively();
        SessionStore(inst->instanceRoot()).clearCloudState();
    }
    setState(inst->id(), linked ? SyncState::Unknown : SyncState::Off);
    emit inst->propertiesChanged();
    if (linked)
        syncInstance(inst);
}

SyncSelection SyncManager::selection(BaseInstance* inst) const
{
    SyncSelection sel;
    QString cats = inst->settings()->get("SyncCategories").toString();
    if (cats.isEmpty())
        cats = m_settings->get("SyncDefaultCategories").toString();
    sel.categories = splitList(cats);
    sel.categories.removeAll(QStringLiteral("none"));
    sel.worlds = inst->settings()->get("SyncWorlds").toString().split('\n', Qt::SkipEmptyParts);
    sel.customPaths = inst->settings()->get("SyncCustomPaths").toString().split('\n', Qt::SkipEmptyParts);
    sel.includeCaches = splitList(inst->settings()->get("SyncIncludeCaches").toString());
    return sel;
}

void SyncManager::setSelection(BaseInstance* inst, const SyncSelection& sel)
{
    QStringList cats = sel.categories;
    cats.removeAll(Category::Core);
    inst->settings()->set("SyncCategories", cats.isEmpty() ? QStringLiteral("none") : cats.join(','));
    inst->settings()->set("SyncWorlds", sel.worlds.join('\n'));
    inst->settings()->set("SyncCustomPaths", sel.customPaths.join('\n'));
    inst->settings()->set("SyncIncludeCaches", sel.includeCaches.join(','));
}

QVariantMap SyncManager::readCfg(BaseInstance* inst) const
{
    const bool mem = m_settings->get("SyncMemorySettings").toBool();
    INIFile ini;
    ini.loadFile(FS::PathCombine(inst->instanceRoot(), "instance.cfg"));
    QVariantMap out;
    for (auto it = ini.cbegin(); it != ini.cend(); ++it)
        if (!isLocalOnlyKey(it.key(), mem))
            out.insert(it.key(), it.value().toString());
    out.insert(kGroupKey, m_instances->getInstanceGroup(inst->id()));
    return out;
}

bool SyncManager::writeCfg(BaseInstance* inst, const QVariantMap& merged)
{
    const bool mem = m_settings->get("SyncMemorySettings").toBool();
    const QString path = FS::PathCombine(inst->instanceRoot(), "instance.cfg");
    INIFile ini;
    ini.loadFile(path);
    for (const auto& k : ini.keys())
        if (!isLocalOnlyKey(k, mem) && !merged.contains(k))
            ini.remove(k);
    for (auto it = merged.cbegin(); it != merged.cend(); ++it)
        if (it.key() != kGroupKey && !isLocalOnlyKey(it.key(), mem))
            ini.set(it.key(), it.value());
    if (!ini.saveFile(path))
        return false;
    inst->settings()->reload();
    if (merged.contains(kGroupKey)) {
        const QString group = merged.value(kGroupKey).toString();
        if (group != m_instances->getInstanceGroup(inst->id()))
            m_instances->setInstanceGroup(inst->id(), group);
    }
    emit inst->propertiesChanged();
    return true;
}

SyncJob SyncManager::makeJob(BaseInstance* inst) const
{
    SyncJob job;
    job.instanceId = inst->id();
    job.root = inst->instanceRoot();
    job.uuid = inst->uuid();
    job.name = inst->name();
    const QString rel = QDir(job.root).relativeFilePath(inst->gameRoot());
    job.gameDir = (rel.isEmpty() || rel == "." || rel.contains('/')) ? QString() : rel;
    job.selection = selection(inst);
    job.cfg = readCfg(inst);
    job.deviceSeconds = inst->settings()->get("totalTimePlayed").toLongLong();
    // Look mods up on Modrinth/CurseForge so they sync as links (Prism's own lookup).
    if (m_settings->get("SyncModLinks").toBool() && !APPLICATION->settings()->get("ModMetadataDisabled").toBool()) {
        const QString gameDir = job.gameDir.isEmpty() ? ManifestBuilder::detectGameDir(job.root) : job.gameDir;
        job.metadataFolders = SyncMetadataTask::foldersFor(gameDir, job.selection.categories.contains(Category::Mods),
                                                           job.selection.categories.contains(Category::Packs));
    }
    return job;
}

SyncTask* SyncManager::createTask(const SyncJob& job)
{
    QString err;
    auto backend = makeBackend(&err);
    if (!backend)
        return nullptr;
    return new SyncTask(std::move(backend), device(), m_settings->get("SyncParallel").toInt(), job);
}

void SyncManager::syncInstance(BaseInstance* inst, Choice prefer, const QHash<QString, Choice>& resolutions)
{
    if (!inst || !isEnabled() || !isLinked(inst))
        return;
    if (inst->isRunning())
        return;  // never change files under a running game; it syncs after it closes
    if (m_running.contains(inst->id())) {
        m_rerun.insert(inst->id());
        return;
    }
    SyncJob job = makeJob(inst);
    job.prefer = prefer;
    job.resolutions = resolutions;
    auto* task = createTask(job);
    if (!task) {
        setState(inst->id(), SyncState::Error, tr("Sync isn't set up yet"));
        return;
    }
    m_running.insert(inst->id());
    setState(inst->id(), SyncState::Busy);
    m_queue << task;
    pumpQueue();
}

void SyncManager::pumpQueue()
{
    while (m_active < kMaxActive && !m_queue.isEmpty()) {
        QPointer<SyncTask> t = m_queue.takeFirst();
        if (!t)
            continue;
        m_active++;
        connect(t, &Task::finished, this, [this, t] {
            m_active--;
            finishTask(t);
            t->deleteLater();
            pumpQueue();
        });
        t->start();
    }
    emit summaryChanged();
}

void SyncManager::finishTask(SyncTask* task)
{
    const auto& job = task->job();
    m_running.remove(job.instanceId);
    auto* inst = m_instances->getInstanceById(job.instanceId);
    if (!inst)
        return;
    applyResult(inst, task->result());
    if (m_rerun.remove(job.instanceId))
        QTimer::singleShot(0, this, [this, id = job.instanceId] { syncInstance(m_instances->getInstanceById(id)); });
}

void SyncManager::applyResult(BaseInstance* inst, const SyncJobResult& res)
{
    const auto& rep = res.report;
    auto& info = m_info[inst->id()];
    info.remoteDevice = rep.remoteDeviceName;
    using O = SyncReport::Outcome;
    switch (rep.outcome) {
        case O::NeedsChoice:
            info.pendingPlan = rep.plan;
            setState(inst->id(), SyncState::NeedsChoice,
                     tr("Changed here and on %1. Right-click > Resolve sync conflict.")
                         .arg(rep.remoteDeviceName.isEmpty() ? tr("another PC") : rep.remoteDeviceName));
            break;
        case O::Failed:
            setState(inst->id(), SyncState::Error, rep.error);
            break;
        case O::Cancelled:
            setState(inst->id(), SyncState::Unknown, tr("Sync was cancelled"));
            break;
        case O::UpToDate:
        case O::Synced: {
            if (res.cfgChanged)
                writeCfg(inst, res.cfg);
            const auto cur = selection(inst);
            if (QSet<QString>(cur.categories.begin(), cur.categories.end()) !=
                    QSet<QString>(rep.selection.categories.begin(), rep.selection.categories.end()) || cur.worlds != rep.selection.worlds ||
                cur.customPaths != rep.selection.customPaths || cur.includeCaches != rep.selection.includeCaches)
                setSelection(inst, rep.selection);
            info.pendingPlan = {};
            info.lastSync = QDateTime::currentMSecsSinceEpoch();
            setState(inst->id(), SyncState::Synced, rep.warnings.join('\n'));
            break;
        }
    }
    if (res.playtimeOk) {
        info.playtime = res.playtime;
        if (inst->settings()->get("SyncPlaytimeOthers").toLongLong() != res.othersSeconds) {
            inst->settings()->set("SyncPlaytimeOthers", res.othersSeconds);
            emit inst->propertiesChanged();
        }
    }
}

void SyncManager::setState(const QString& id, SyncState s, const QString& message)
{
    auto& info = m_info[id];
    info.state = s;
    info.message = message;
    emit stateChanged(id);
    emit summaryChanged();
    if (auto idx = m_instances->getInstanceIndexById(id); idx.isValid())
        emit m_instances->dataChanged(idx, idx);
}

void SyncManager::syncAll()
{
    for (int i = 0; i < m_instances->count(); i++)
        syncInstance(m_instances->at(i));
    refreshCloudList();
}

BaseInstance* SyncManager::instanceByUuid(const QString& uuid) const
{
    for (int i = 0; i < m_instances->count(); i++)
        if (m_instances->at(i)->uuid() == uuid)
            return m_instances->at(i);
    return nullptr;
}

void SyncManager::checkCopiedInstances()
{
    // A copied folder carries the original's .sync data; it must start fresh.
    QSet<QString> seen;
    for (int i = 0; i < m_instances->count(); i++) {
        auto* inst = m_instances->at(i);
        Manifest base;
        const bool hasBase = SyncEngine::loadBase(inst->instanceRoot(), base);
        const bool duplicateUuid = seen.contains(inst->uuid());
        seen.insert(inst->uuid());
        if ((hasBase && base.uuid != inst->uuid()) || (duplicateUuid && isLinked(inst))) {
            QDir(SyncEngine::syncDir(inst->instanceRoot())).removeRecursively();
            if (duplicateUuid)
                inst->regenerateUuid();
            inst->settings()->set("SyncLinked", false);
            inst->settings()->set("SyncPlaytimeOthers", 0);
            SessionStore(inst->instanceRoot()).clearCloudState();
        }
    }
}

void SyncManager::startup()
{
    for (int i = 0; i < m_instances->count(); i++) {
        auto* inst = m_instances->at(i);
        m_info[inst->id()].state = isLinked(inst) ? SyncState::Unknown : SyncState::Off;
    }
    m_started = true;
    if (!isEnabled()) {
        emit summaryChanged();
        return;
    }
    checkCopiedInstances();
    if (m_settings->get("SyncOnStartup").toBool())
        syncAll();
    else
        refreshCloudList();
}

void SyncManager::settingsChanged()
{
    for (int i = 0; i < m_instances->count(); i++) {
        auto* inst = m_instances->at(i);
        setState(inst->id(), isLinked(inst) && isEnabled() ? SyncState::Unknown : SyncState::Off);
    }
    if (isEnabled())
        refreshCloudList();
    else {
        m_cloud.clear();
        emit cloudListChanged();
    }
    emit summaryChanged();
}

void SyncManager::afterGameExit(BaseInstance* inst)
{
    if (!isEnabled() || !isLinked(inst))
        return;
    const bool lockHeld = m_lockHeld.remove(inst->id());
    if (!m_settings->get("SyncAfterExit").toBool()) {
        if (lockHeld) {
            SyncJob job = makeJob(inst);
            job.mode = SyncJob::Mode::ReleaseLockOnly;
            if (auto* t = createTask(job)) {
                connect(t, &Task::finished, t, &QObject::deleteLater);
                t->start();
            }
        }
        return;
    }
    if (m_running.contains(inst->id())) {
        m_rerun.insert(inst->id());
        return;
    }
    SyncJob job = makeJob(inst);
    job.releaseLock = lockHeld;
    auto* task = createTask(job);
    if (!task)
        return;
    m_running.insert(inst->id());
    setState(inst->id(), SyncState::Busy);
    m_queue << task;
    pumpQueue();
}

bool SyncManager::syncBeforeLaunch(BaseInstance* inst, QWidget* parent)
{
    if (!isEnabled() || !isLinked(inst) || !m_settings->get("SyncBeforeLaunch").toBool())
        return true;
    // let a background sync of this instance finish first
    while (m_running.contains(inst->id())) {
        QEventLoop loop;
        auto c = connect(this, &SyncManager::stateChanged, &loop, [&](const QString& id) {
            if (id == inst->id() && !m_running.contains(id))
                loop.quit();
        });
        QTimer::singleShot(500, &loop, &QEventLoop::quit);
        loop.exec();
        disconnect(c);
    }

    QHash<QString, Choice> resolutions;
    for (int attempt = 0; attempt < 3; attempt++) {
        SyncJob job = makeJob(inst);
        job.acquireLock = true;
        job.resolutions = resolutions;
        std::unique_ptr<SyncTask> task(createTask(job));
        if (!task)
            return true;
        m_running.insert(inst->id());
        setState(inst->id(), SyncState::Busy);
        ProgressDialog dlg(parent);
        dlg.showSkipButton(tr("Skip sync"));
        dlg.execWithTask(task.get());
        m_running.remove(inst->id());
        const auto res = task->result();
        applyResult(inst, res);
        const auto& rep = res.report;
        using O = SyncReport::Outcome;
        if (rep.outcome == O::Cancelled)
            return true;  // the user skipped the sync and wants to play
        if (rep.outcome == O::Failed) {
            return QMessageBox::question(parent, tr("Sync failed"),
                                         tr("%1 couldn't be synced before launch:\n%2\n\nPlay anyway with this PC's copy?")
                                             .arg(inst->name(), rep.error),
                                         QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes) == QMessageBox::Yes;
        }
        if (rep.outcome == O::NeedsChoice) {
            SyncConflictDialog d(inst->name(), rep.plan, rep.remoteDeviceName, parent);
            if (d.exec() != QDialog::Accepted) {
                return QMessageBox::question(parent, tr("Play without syncing?"),
                                             tr("Play %1 with this PC's copy for now? It will ask again at the next sync.").arg(inst->name()),
                                             QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
            }
            resolutions = d.choices();
            continue;
        }
        if (res.lockTried && res.lock == InstanceLock::Outcome::HeldByOther) {
            const auto since = QDateTime::fromMSecsSinceEpoch(res.lockHolder.since).toString("ddd h:mm ap");
            setState(inst->id(), SyncState::PlayingElsewhere, tr("Open on %1").arg(res.lockHolder.deviceName));
            const auto answer = QMessageBox::warning(
                parent, tr("Open on another PC"),
                tr("%1 has been open on %2 since %3. If you play here too, progress from one PC can be lost.\n\nPlay anyway?")
                    .arg(inst->name(), res.lockHolder.deviceName, since),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
            if (answer != QMessageBox::Yes)
                return false;
            setState(inst->id(), SyncState::Synced);
        } else if (res.lockTried && res.lock == InstanceLock::Outcome::Acquired) {
            m_lockHeld.insert(inst->id());
        }
        return true;
    }
    return true;
}

void SyncManager::resolveInteractively(BaseInstance* inst, QWidget* parent)
{
    auto info = m_info.value(inst->id());
    if (info.state != SyncState::NeedsChoice || info.pendingPlan.conflicts.isEmpty()) {
        syncInstance(inst);
        return;
    }
    SyncConflictDialog d(inst->name(), info.pendingPlan, info.remoteDevice, parent);
    if (d.exec() == QDialog::Accepted)
        syncInstance(inst, Choice::Unresolved, d.choices());
}

void SyncManager::refreshCloudList()
{
    if (!isEnabled())
        return;
    QString err;
    std::shared_ptr<CloudBackend> backend(makeBackend(&err).release());
    if (!backend) {
        m_cloudError = err;
        emit cloudListChanged();
        return;
    }
    auto* worker = QThread::create([this, backend] {
        QList<CloudInstance> list;
        QString error;
        auto r = backend->connect();
        if (r.ok()) {
            QByteArray data;
            auto g = backend->get(Remote::index(), data);
            if (g.ok()) {
                const auto instances = QJsonDocument::fromJson(data).object().value("instances").toObject();
                for (auto it = instances.begin(); it != instances.end(); ++it) {
                    const auto o = it.value().toObject();
                    CloudInstance c;
                    c.uuid = it.key();
                    c.name = o.value("name").toString();
                    c.rev = o.value("rev").toInteger();
                    c.updatedAt = o.value("updatedAt").toInteger();
                    c.updatedBy = o.value("updatedBy").toString();
                    c.size = o.value("size").toInteger();
                    list << c;
                }
            } else if (g.status != Status::NotFound) {
                error = g.error;
            }
            // instances whose index entry was lost still count
            QList<RemoteEntry> dirs;
            if (backend->list("instances", dirs).ok()) {
                for (const auto& d : dirs) {
                    if (!d.isDir)
                        continue;
                    bool known = false;
                    for (const auto& c : list)
                        known |= c.uuid == d.name;
                    if (known)
                        continue;
                    Manifest m;
                    QString etag;
                    bool exists = false;
                    if (SyncEngine::fetchManifest(*backend, d.name, m, etag, exists).ok() && exists)
                        list << CloudInstance{ m.uuid, m.name, m.rev, m.writtenAt, m.writtenByName, m.totalSize(), false };
                }
            }
        } else {
            error = r.error;
        }
        QMetaObject::invokeMethod(this, [this, list, error] {
            m_cloud = list;
            for (auto& c : m_cloud)
                c.presentHere = instanceByUuid(c.uuid) != nullptr;
            m_cloudError = error;
            emit cloudListChanged();
            emit summaryChanged();
        });
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
}

int SyncManager::cloudOnlyCount() const
{
    int n = 0;
    for (const auto& c : m_cloud)
        if (!c.presentHere)
            n++;
    return n;
}

void SyncManager::downloadCloudInstance(const QString& uuid, QWidget* parent)
{
    if (instanceByUuid(uuid))
        return;
    CloudInstance ci;
    for (const auto& c : m_cloud)
        if (c.uuid == uuid)
            ci = c;
    if (ci.uuid.isEmpty())
        return;
    const QString base = m_instances->primaryDir();
    const QString dirName = FS::DirNameFromString(ci.name.isEmpty() ? QStringLiteral("instance") : ci.name, { base });
    SyncJob job;
    job.mode = SyncJob::Mode::Pull;
    job.root = FS::PathCombine(base, dirName);
    job.uuid = uuid;
    job.name = ci.name;
    job.publishPlaytime = true;
    std::unique_ptr<SyncTask> task(createTask(job));
    if (!task)
        return;
    ProgressDialog dlg(parent);
    dlg.execWithTask(task.get());
    const auto& res = task->result();
    if (!res.report.ok()) {
        QDir(job.root).removeRecursively();
        if (res.report.outcome != SyncReport::Outcome::Cancelled)
            QMessageBox::warning(parent, tr("Download failed"), tr("Couldn't download %1:\n%2").arg(ci.name, res.report.error));
        return;
    }
    // Write instance.cfg: synced keys from the cloud plus this PC's sync state.
    const QString cfgPath = FS::PathCombine(job.root, "instance.cfg");
    INIFile ini;
    ini.loadFile(cfgPath);
    for (auto it = res.cfg.cbegin(); it != res.cfg.cend(); ++it)
        if (it.key() != kGroupKey)
            ini.set(it.key(), it.value());
    ini.set("uuid", uuid);
    ini.set("SyncLinked", true);
    ini.set("SyncPlaytimeOthers", res.othersSeconds);
    QStringList cats = res.report.selection.categories;
    cats.removeAll(Category::Core);
    ini.set("SyncCategories", cats.isEmpty() ? QStringLiteral("none") : cats.join(','));
    ini.set("SyncWorlds", res.report.selection.worlds.join('\n'));
    ini.set("SyncCustomPaths", res.report.selection.customPaths.join('\n'));
    ini.set("SyncIncludeCaches", res.report.selection.includeCaches.join(','));
    if (!ini.contains("InstanceType"))
        ini.set("InstanceType", "OneSix");
    ini.saveFile(cfgPath);
    m_instances->loadList();
    if (auto* inst = m_instances->getInstanceById(dirName)) {
        const QString group = res.cfg.value(kGroupKey).toString();
        if (!group.isEmpty())
            m_instances->setInstanceGroup(inst->id(), group);
        m_info[inst->id()].playtime = res.playtime;
        m_info[inst->id()].lastSync = QDateTime::currentMSecsSinceEpoch();
        setState(inst->id(), SyncState::Synced);
    }
    for (auto& c : m_cloud)
        if (c.uuid == uuid)
            c.presentHere = true;
    emit cloudListChanged();
    emit summaryChanged();
}

bool SyncManager::removeCloudInstance(const QString& uuid, QString* error)
{
    auto backend = makeBackend(error);
    if (!backend)
        return false;
    Sync::Result r;
    runBlocking([&] {
        r = backend->connect();
        if (!r.ok())
            return;
        r = backend->remove(Remote::instanceDir(uuid));
        if (r.status == Status::NotFound)
            r = Sync::Result::success();
        if (!r.ok())
            return;
        // drop it from the index
        for (int attempt = 0; attempt < 3; attempt++) {
            RemoteEntry st;
            if (!backend->stat(Remote::index(), st).ok())
                return;
            QByteArray data;
            if (!backend->get(Remote::index(), data).ok())
                return;
            auto root = QJsonDocument::fromJson(data).object();
            auto inst = root.value("instances").toObject();
            inst.remove(uuid);
            root["instances"] = inst;
            if (backend->put(Remote::index(), QJsonDocument(root).toJson(), &st.etag).status != Status::Conflict)
                return;
        }
    });
    if (!r.ok()) {
        if (error)
            *error = r.error;
        return false;
    }
    if (auto* inst = instanceByUuid(uuid))
        setLinked(inst, false);
    m_cloud.erase(std::remove_if(m_cloud.begin(), m_cloud.end(), [&](const CloudInstance& c) { return c.uuid == uuid; }), m_cloud.end());
    emit cloudListChanged();
    emit summaryChanged();
    return true;
}

QString SyncManager::summary() const
{
    if (!m_settings->get("SyncEnabled").toBool())
        return tr("Sync off");
    if (!isConfigured())
        return tr("Sync not set up");
    int busy = 0, attention = 0;
    for (const auto& i : m_info) {
        if (i.state == SyncState::Busy)
            busy++;
        else if (i.state == SyncState::NeedsChoice || i.state == SyncState::Error)
            attention++;
    }
    if (busy)
        return tr("Syncing %n instance(s)…", "", busy);
    QStringList parts;
    if (attention)
        parts << tr("%n need(s) attention", "", attention);
    if (const int c = cloudOnlyCount())
        parts << tr("%n only in the cloud", "", c);
    if (!m_cloudError.isEmpty())
        parts << tr("can't reach the cloud");
    return parts.isEmpty() ? tr("All synced") : tr("Sync: %1").arg(parts.join(", "));
}
