// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QHash>
#include <QStringList>
#include <functional>

#include "Manifest.h"

namespace Sync {

// What to include for one instance.
struct SyncSelection {
    QStringList categories;   // Category ids; Core is always added
    QStringList worlds;       // world folder names; empty = all worlds (when Saves is on)
    QStringList customPaths;  // paths relative to the game folder
    QStringList includeCaches;  // Cache ids to sync; caches are skipped unless listed
};

// Decides which category (if any) a path belongs to. Paths are relative to the instance root.
class CategoryRules {
   public:
    CategoryRules(QString gameDirName, SyncSelection sel);
    // Returns the category, or an empty string if the path is never synced.
    QString classify(const QString& relPath) const;
    // True if nothing below this folder can ever be synced (lets the scanner skip it).
    bool prunesDir(const QString& relDir) const;
    // Category ignoring the user's selection (used to tell "excluded" from "not selected").
    QString naturalCategory(const QString& relPath) const;
    QString gameDir() const { return m_game; }
    bool selected(const QString& category) const { return m_sel.categories.contains(category); }
    static bool isAlwaysExcludedName(const QString& fileName);
    static QString worldOf(const QString& gameRelPath);  // "saves/W/x" -> "W"
    // Whether a cache path (Cache::of non-empty) is synced under this selection.
    static bool cacheSelected(const QString& gameRelPath, const SyncSelection& sel);

   private:
    QString m_game;
    SyncSelection m_sel;
};

// Scans an instance folder and produces the file list of a manifest.
class ManifestBuilder {
   public:
    ManifestBuilder(QString instanceRoot, QString gameDirName, SyncSelection sel);

    // Fills m.files (and nothing else). Uses and refreshes <root>/.sync/hashes.json.
    bool build(Manifest& m, QString* error = nullptr);

    // Paths that differ only by letter case (Koofr can't store both).
    QStringList caseClashes() const { return m_caseClashes; }
    int hashedFiles() const { return m_hashed; }
    int cachedFiles() const { return m_cached; }

    static QString sha256File(const QString& path, QString* error = nullptr);
    static QString detectGameDir(const QString& instanceRoot);

   private:
    void walk(const QString& relDir, QList<QString>& out);
    QString m_root;
    CategoryRules m_rules;
    QStringList m_caseClashes;
    int m_hashed = 0;
    int m_cached = 0;
};

}  // namespace Sync
