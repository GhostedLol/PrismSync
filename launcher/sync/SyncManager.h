// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QHash>
#include <QObject>
#include <QSet>
#include <QPointer>
#include <memory>

#include "SyncTask.h"
#include "sync/core/backends/CloudBackend.h"

class SettingsObject;
class InstanceList;
class BaseInstance;
class QWidget;

enum class SyncState {
    Off,               // not synced
    Unknown,           // linked, not checked yet
    Synced,
    LocalChanges,      // changed here since the last sync
    Busy,
    NeedsChoice,       // changed on two PCs
    Error,
    PlayingElsewhere,  // another PC holds the play lock
};

struct InstanceSyncInfo {
    SyncState state = SyncState::Off;
    QString message;
    qint64 lastSync = 0;
    QString remoteDevice;
    Sync::SyncPlan pendingPlan;  // for NeedsChoice
    QList<Sync::PlaytimeEntry> playtime;
};

struct CloudInstance {
    QString uuid;
    QString name;
    qint64 rev = 0;
    qint64 updatedAt = 0;
    QString updatedBy;
    qint64 size = 0;
    bool presentHere = false;
};

class SyncManager : public QObject {
    Q_OBJECT
   public:
    SyncManager(SettingsObject* settings, InstanceList* instances, QObject* parent = nullptr);
    ~SyncManager() override;

    static void registerSettings(SettingsObject* settings);
    static void registerInstanceSettings(SettingsObject* instanceSettings);
    static bool isLocalOnlyKey(const QString& key, bool syncMemory);

    bool isEnabled() const;
    bool isConfigured() const;
    QString providerDescription() const;
    Sync::DeviceInfo device() const;

    // A fresh backend built from the current settings, or nullptr if not set up.
    std::unique_ptr<Sync::CloudBackend> makeBackend(QString* error = nullptr) const;
    static QString secretAccount(const QString& provider, const QString& user);

    bool isLinked(BaseInstance* inst) const;
    void setLinked(BaseInstance* inst, bool linked);
    Sync::SyncSelection selection(BaseInstance* inst) const;
    void setSelection(BaseInstance* inst, const Sync::SyncSelection& sel);
    InstanceSyncInfo info(const QString& instanceId) const { return m_info.value(instanceId); }

    // Background work
    void syncInstance(BaseInstance* inst,
                      Sync::Choice prefer = Sync::Choice::Unresolved,
                      const QHash<QString, Sync::Choice>& resolutions = {});
    void syncAll();
    void startup();
    void afterGameExit(BaseInstance* inst);
    void refreshCloudList();
    QList<CloudInstance> cloudInstances() const { return m_cloud; }
    int cloudOnlyCount() const;

    // Interactive: shows progress, conflicts and the play-lock warning. Returns false
    // when the user chose not to launch.
    bool syncBeforeLaunch(BaseInstance* inst, QWidget* parent);
    // Ask the user about conflicts and sync again with their choices.
    void resolveInteractively(BaseInstance* inst, QWidget* parent);
    // Download a cloud-only instance into the instances folder.
    void downloadCloudInstance(const QString& uuid, QWidget* parent);
    bool removeCloudInstance(const QString& uuid, QString* error);

    QString summary() const;  // one line for the status bar

   signals:
    void stateChanged(const QString& instanceId);
    void summaryChanged();
    void cloudListChanged();

   public slots:
    void settingsChanged();

   private:
    SyncJob makeJob(BaseInstance* inst) const;
    SyncTask* createTask(const SyncJob& job);
    void startTask(SyncTask* task);
    void pumpQueue();
    void finishTask(SyncTask* task);
    void applyResult(BaseInstance* inst, const SyncJobResult& res);
    QVariantMap readCfg(BaseInstance* inst) const;
    bool writeCfg(BaseInstance* inst, const QVariantMap& merged);
    void setState(const QString& id, SyncState s, const QString& message = {});
    void refreshLocalStates();
    void checkCopiedInstances();
    BaseInstance* instanceByUuid(const QString& uuid) const;

    SettingsObject* m_settings;
    InstanceList* m_instances;
    QHash<QString, InstanceSyncInfo> m_info;
    QList<QPointer<SyncTask>> m_queue;
    QSet<QString> m_running;      // instance ids being synced
    QSet<QString> m_rerun;        // sync again when the current run ends
    QList<CloudInstance> m_cloud;
    QString m_cloudError;
    int m_active = 0;
    bool m_started = false;
    QSet<QString> m_lockHeld;  // instances whose play lock this PC holds
};
