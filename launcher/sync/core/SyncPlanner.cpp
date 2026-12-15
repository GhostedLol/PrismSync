// SPDX-License-Identifier: GPL-3.0-only
#include "SyncPlanner.h"

#include <QFileInfo>
#include <QSet>

namespace Sync {

int SyncPlan::count(Action a) const
{
    int n = 0;
    for (const auto& i : items)
        if (i.action == a)
            n++;
    return n;
}

bool SyncPlan::hasUnresolved() const
{
    for (const auto& c : conflicts)
        if (c.choice == Choice::Unresolved)
            return true;
    return false;
}

bool SyncPlan::remoteChanges() const
{
    if (cfgUpload)
        return true;
    for (const auto& i : items)
        if (i.action == Action::Upload || i.action == Action::DeleteRemote || i.action == Action::DownloadAs)
            return true;
    return false;
}

bool SyncPlan::localChanges() const
{
    if (cfgWriteLocal)
        return true;
    for (const auto& i : items)
        if (i.action == Action::Download || i.action == Action::DownloadAs || i.action == Action::DeleteLocal)
            return true;
    return false;
}

namespace {
// "<game>/saves/<W>/..." -> "<game>/saves/<W>", else empty
QString worldDirOf(const QString& path)
{
    const auto parts = path.split('/');
    if (parts.size() >= 4 && parts[1] == "saves")
        return parts[0] + "/saves/" + parts[2];
    return {};
}
}  // namespace

QString SyncPlanner::keepBothName(const QString& path)
{
    const int slash = path.lastIndexOf('/');
    const QString dir = slash >= 0 ? path.left(slash + 1) : QString();
    const QString file = path.mid(slash + 1);
    const int dot = file.lastIndexOf('.');
    if (dot <= 0)
        return dir + file + ".from-cloud";
    return dir + file.left(dot) + ".from-cloud" + file.mid(dot);
}

QString SyncPlanner::keepBothWorld(const QString& worldDir, const QString& device)
{
    const QString dev = device.isEmpty() ? QStringLiteral("cloud") : device;
    QString d = dev;
    d.replace('/', '_').replace('\\', '_');
    return worldDir + " (from " + d + ")";
}

QMap<QString, FileEntry> SyncPlanner::filterToSelection(const QMap<QString, FileEntry>& files,
                                                        const QString& gameDir,
                                                        const SyncSelection& sel)
{
    QMap<QString, FileEntry> out;
    for (auto it = files.cbegin(); it != files.cend(); ++it) {
        const auto& e = it.value();
        if (e.category == Category::Core) {
            out.insert(it.key(), e);
            continue;
        }
        // Caches are recognised by path, so entries that older versions stored as
        // worlds or extra folders drop out the same way (without being deleted anywhere).
        {
            const QString gameRel = e.path.startsWith(gameDir + "/") ? e.path.mid(gameDir.size() + 1) : e.path;
            if (e.category == Category::Caches || !Cache::of(gameRel).isEmpty()) {
                if (CategoryRules::cacheSelected(gameRel, sel)) {
                    FileEntry c = e;
                    c.category = Category::Caches;
                    out.insert(it.key(), c);
                }
                continue;
            }
        }
        if (!sel.categories.contains(e.category))
            continue;
        if (e.category == Category::Saves && !sel.worlds.isEmpty()) {
            const QString gameRel = e.path.startsWith(gameDir + "/") ? e.path.mid(gameDir.size() + 1) : e.path;
            if (!sel.worlds.contains(CategoryRules::worldOf(gameRel)))
                continue;
        }
        if (e.category == Category::Custom) {
            const QString gameRel = e.path.startsWith(gameDir + "/") ? e.path.mid(gameDir.size() + 1) : e.path;
            bool ok = false;
            for (const auto& c : sel.customPaths)
                if (gameRel == c || gameRel.startsWith(c + "/"))
                    ok = true;
            if (!ok)
                continue;
        }
        out.insert(it.key(), e);
    }
    return out;
}

QVariantMap SyncPlanner::mergeCfg(const QVariantMap& base,
                                  const QVariantMap& local,
                                  const QVariantMap& remote,
                                  bool& writeLocal,
                                  bool& upload,
                                  QStringList& conflictKeys)
{
    writeLocal = false;
    upload = false;
    QVariantMap out;
    QSet<QString> keys;
    for (const auto& k : base.keys())
        keys.insert(k);
    for (const auto& k : local.keys())
        keys.insert(k);
    for (const auto& k : remote.keys())
        keys.insert(k);
    for (const auto& k : keys) {
        const bool inB = base.contains(k), inL = local.contains(k), inR = remote.contains(k);
        const QVariant b = base.value(k), l = local.value(k), r = remote.value(k);
        auto same = [](bool hasA, const QVariant& a, bool hasB, const QVariant& b2) {
            return hasA == hasB && (!hasA || a.toString() == b2.toString());
        };
        bool takeLocal;
        if (same(inL, l, inR, r))
            takeLocal = true;
        else if (same(inL, l, inB, b))
            takeLocal = false;  // only the cloud changed
        else if (same(inR, r, inB, b))
            takeLocal = true;  // only this copy changed
        else {
            takeLocal = true;  // both changed: the device syncing now wins
            conflictKeys << k;
        }
        if (takeLocal) {
            if (inL)
                out.insert(k, l);
            if (!same(inL, l, inR, r))
                upload = true;
        } else {
            if (inR)
                out.insert(k, r);
            writeLocal = true;
        }
    }
    conflictKeys.sort();
    return out;
}

SyncPlan SyncPlanner::plan(const Manifest& base, const Manifest& local, const Manifest& remote, const PlanOptions& opt)
{
    SyncPlan plan;
    const QMap<QString, FileEntry> empty;
    const auto& B = opt.baseKnown ? base.files : empty;
    const auto& L = local.files;
    const auto& R = remote.files;

    QSet<QString> paths;
    for (const auto& k : B.keys())
        paths.insert(k);
    for (const auto& k : L.keys())
        paths.insert(k);
    for (const auto& k : R.keys())
        paths.insert(k);
    QStringList sorted(paths.begin(), paths.end());
    sorted.sort();

    auto sameState = [](const QMap<QString, FileEntry>& a, const QMap<QString, FileEntry>& b, const QString& p) {
        auto ia = a.constFind(p), ib = b.constFind(p);
        const bool ha = ia != a.cend(), hb = ib != b.cend();
        if (ha != hb)
            return false;
        return !ha || ia->sha256 == ib->sha256;
    };

    for (const auto& p : sorted) {
        PlanItem it;
        it.path = p;
        it.hasLocal = L.contains(p);
        it.hasRemote = R.contains(p);
        if (it.hasLocal)
            it.local = L.value(p);
        if (it.hasRemote)
            it.remote = R.value(p);

        if (sameState(L, R, p))
            continue;  // already in step
        if (sameState(L, B, p))
            it.action = it.hasRemote ? Action::Download : Action::DeleteLocal;
        else if (sameState(R, B, p))
            it.action = it.hasLocal ? Action::Upload : Action::DeleteRemote;
        else
            it.action = Action::Conflict;
        plan.items << it;
    }

    // Group conflicts: whole worlds, or single files.
    QMap<QString, int> worldGroup;
    for (const auto& it : plan.items) {
        if (it.action != Action::Conflict)
            continue;
        const QString w = worldDirOf(it.path);
        if (!w.isEmpty()) {
            if (!worldGroup.contains(w)) {
                ConflictGroup g;
                g.key = "world:" + w;
                g.isWorld = true;
                g.worldDir = w;
                g.label = w.section('/', 2);
                worldGroup.insert(w, plan.conflicts.size());
                plan.conflicts << g;
            }
        } else {
            ConflictGroup g;
            g.key = "file:" + it.path;
            g.label = it.path;
            g.paths << it.path;
            plan.conflicts << g;
        }
    }
    // Every changed item inside a conflicted world joins that world's group.
    for (auto& it : plan.items) {
        const QString w = worldDirOf(it.path);
        if (w.isEmpty() || !worldGroup.contains(w))
            continue;
        it.action = Action::Conflict;
        plan.conflicts[worldGroup.value(w)].paths << it.path;
    }
    for (auto& g : plan.conflicts) {
        if (!g.isWorld)
            continue;
        for (auto rit = R.cbegin(); rit != R.cend(); ++rit)
            if (rit.key().startsWith(g.worldDir + "/"))
                g.remoteAll << rit.value();
    }

    plan.mergedCfg = mergeCfg(opt.baseKnown ? base.instanceCfg : QVariantMap(), local.instanceCfg, remote.instanceCfg,
                              plan.cfgWriteLocal, plan.cfgUpload, plan.cfgConflictKeys);
    if (!opt.baseKnown && remote.isEmpty())
        plan.cfgWriteLocal = false;

    if (opt.preferOnConflict != Choice::Unresolved) {
        QStringList keys;
        for (const auto& g : plan.conflicts)
            keys << g.key;
        for (const auto& k : keys)
            resolve(plan, k, opt.preferOnConflict, opt.remoteDeviceName);
    }
    return plan;
}

bool SyncPlanner::resolve(SyncPlan& plan, const QString& key, Choice choice, const QString& remoteDeviceName)
{
    int gi = -1;
    for (int i = 0; i < plan.conflicts.size(); i++)
        if (plan.conflicts[i].key == key)
            gi = i;
    if (gi < 0 || choice == Choice::Unresolved)
        return false;
    ConflictGroup& g = plan.conflicts[gi];
    g.choice = choice;
    const QSet<QString> members(g.paths.begin(), g.paths.end());
    QList<PlanItem> extra;
    for (auto& it : plan.items) {
        if (!members.contains(it.path))
            continue;
        switch (choice) {
            case Choice::KeepLocal:
                it.action = it.hasLocal ? Action::Upload : Action::DeleteRemote;
                break;
            case Choice::KeepRemote:
                it.action = it.hasRemote ? Action::Download : Action::DeleteLocal;
                break;
            case Choice::KeepBoth:
                if (g.isWorld) {
                    // local world is kept as is and uploaded; the cloud world is copied below
                    it.action = it.hasLocal ? Action::Upload : Action::DeleteRemote;
                } else if (it.hasLocal && it.hasRemote) {
                    it.action = Action::Upload;
                    PlanItem copy = it;
                    copy.action = Action::DownloadAs;
                    copy.targetPath = keepBothName(it.path);
                    extra << copy;
                } else {
                    // deleted on one side, edited on the other: keep the edit
                    it.action = it.hasLocal ? Action::Upload : Action::Download;
                }
                break;
            case Choice::Unresolved:
                break;
        }
    }
    if (choice == Choice::KeepBoth && g.isWorld) {
        const QString target = keepBothWorld(g.worldDir, remoteDeviceName);
        for (const auto& e : g.remoteAll) {
            PlanItem copy;
            copy.path = e.path;
            copy.hasRemote = true;
            copy.remote = e;
            copy.action = Action::DownloadAs;
            copy.targetPath = target + e.path.mid(g.worldDir.size());
            extra << copy;
        }
    }
    plan.items << extra;
    return true;
}

QMap<QString, FileEntry> SyncPlanner::finalFiles(const SyncPlan& plan, const Manifest& local)
{
    QMap<QString, FileEntry> out = local.files;
    for (const auto& it : plan.items) {
        switch (it.action) {
            case Action::Download:
                out.insert(it.path, it.remote);
                break;
            case Action::DeleteLocal:
                out.remove(it.path);
                break;
            case Action::DownloadAs: {
                FileEntry e = it.remote;
                e.path = it.targetPath;
                // copies of single files (.from-cloud) are never synced
                if (!CategoryRules::isAlwaysExcludedName(QFileInfo(e.path).fileName()))
                    out.insert(e.path, e);
                break;
            }
            default:
                break;
        }
    }
    return out;
}

}  // namespace Sync
