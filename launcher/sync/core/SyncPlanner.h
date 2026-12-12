// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QList>
#include <QMap>
#include <QVariantMap>

#include "Manifest.h"
#include "ManifestBuilder.h"

namespace Sync {

enum class Action {
    None,
    Upload,        // local content goes to the cloud
    Download,      // cloud content replaces/creates the local file
    DownloadAs,    // cloud content is saved next to the local one (keep both)
    DeleteLocal,   // removed in the cloud: move the local file to .sync/trash
    DeleteRemote,  // removed here: drop it from the cloud manifest
    Conflict       // changed on both sides; needs a choice
};

enum class Choice { Unresolved, KeepLocal, KeepRemote, KeepBoth };

struct PlanItem {
    QString path;
    Action action = Action::None;
    bool hasLocal = false;
    bool hasRemote = false;
    FileEntry local;
    FileEntry remote;
    QString targetPath;  // for DownloadAs
};

// One decision the user makes: a single file, a whole world, or instance settings.
struct ConflictGroup {
    QString key;    // "file:<path>" or "world:<game>/saves/<name>"
    QString label;  // what to show: file path or world name
    bool isWorld = false;
    QString worldDir;          // "<game>/saves/<name>"
    QStringList paths;         // items in the plan that belong to this group
    QList<FileEntry> remoteAll;  // for worlds: every cloud file of that world
    Choice choice = Choice::Unresolved;
};

struct SyncPlan {
    QList<PlanItem> items;  // only items whose action isn't None
    QList<ConflictGroup> conflicts;
    QVariantMap mergedCfg;
    bool cfgWriteLocal = false;
    bool cfgUpload = false;
    QStringList cfgConflictKeys;  // changed on both sides; this device's value was kept

    int count(Action a) const;
    bool hasUnresolved() const;
    bool remoteChanges() const;  // does the cloud manifest need rewriting
    bool localChanges() const;
};

struct PlanOptions {
    bool baseKnown = true;              // false on the first sync of this copy
    Choice preferOnConflict = Choice::Unresolved;  // apply to every conflict
    QString remoteDeviceName;           // used to name "keep both" copies
};

class SyncPlanner {
   public:
    // All three manifests must already be filtered to the effective selection
    // (see filterToSelection).
    static SyncPlan plan(const Manifest& base, const Manifest& local, const Manifest& remote, const PlanOptions& opt);

    // Apply a choice to one conflict group (by key). Returns false if unknown.
    static bool resolve(SyncPlan& plan, const QString& key, Choice choice, const QString& remoteDeviceName);

    // The local file state after the plan runs: the new base and cloud manifest.
    static QMap<QString, FileEntry> finalFiles(const SyncPlan& plan, const Manifest& local);

    static QMap<QString, FileEntry> filterToSelection(const QMap<QString, FileEntry>& files,
                                                      const QString& gameDir,
                                                      const SyncSelection& sel);
    static QString keepBothName(const QString& path);                          // a.json -> a.from-cloud.json
    static QString keepBothWorld(const QString& worldDir, const QString& device);  // W -> "W (from Laptop)"

    static QVariantMap mergeCfg(const QVariantMap& base,
                                const QVariantMap& local,
                                const QVariantMap& remote,
                                bool& writeLocal,
                                bool& upload,
                                QStringList& conflictKeys);
};

}  // namespace Sync
