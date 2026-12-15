// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QHash>
#include <QJsonObject>
#include <QSet>
#include <memory>

#include "minecraft/mod/Resource.h"
#include "modplatform/ResourceAPI.h"
#include "tasks/Task.h"

// Before a sync, asks Modrinth and then CurseForge (with Prism's own metadata lookup,
// the one "Check for updates" uses) about mods, resource packs and shaders that have no
// Prism metadata yet. Found ones get a normal .index/*.pw.toml file, so the sync stores
// a download link for them instead of the file. Files nobody knows are remembered for
// a week so they aren't looked up on every launch. Never fails the sync: anything not
// found is simply synced as a file.
class SyncMetadataTask : public Task {
    Q_OBJECT
   public:
    // folders: paths relative to the instance root, e.g. "minecraft/mods"
    SyncMetadataTask(QString instanceRoot, QStringList folders);
    int identified() const { return m_identified; }
    int unknown() const { return m_unknown; }

    // Folders worth checking for a selection (mods and/or packs), relative to the root.
    static QStringList foldersFor(const QString& gameDir, bool mods, bool packs);

   protected:
    void executeTask() override;
    bool abort() override;

   private:
    struct Step {
        QString folder;
        ModPlatform::ResourceProvider provider;
    };
    void nextStep();
    void finish();
    QString cachePath() const;

    QString m_root;
    QStringList m_folders;
    QList<Step> m_steps;
    QHash<QString, QList<std::shared_ptr<Resource>>> m_pending;  // folder -> still unknown
    QJsonObject m_cache;
    Task::Ptr m_current;
    int m_identified = 0;
    int m_unknown = 0;
    bool m_aborted = false;
    bool m_lookupFailed = false;  // a lookup failed (e.g. offline): don't remember misses
};
