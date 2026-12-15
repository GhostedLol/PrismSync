// SPDX-License-Identifier: GPL-3.0-only
#include "ManifestBuilder.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

namespace Sync {

static const QSet<QString> kExcludedGameDirs = { "logs",   "crash-reports", ".cache", "natives", "libraries",  "assets",
                                                  "versions", ".fabric",     ".mixin.out", "debug", ".sync", "downloads" };

CategoryRules::CategoryRules(QString gameDirName, SyncSelection sel) : m_game(std::move(gameDirName)), m_sel(std::move(sel))
{
    if (!m_sel.categories.contains(Category::Core))
        m_sel.categories.prepend(Category::Core);
    for (auto& p : m_sel.customPaths) {
        p = QDir::cleanPath(p.trimmed());
        while (p.startsWith('/'))
            p.remove(0, 1);
    }
    m_sel.customPaths.removeAll(QString());
    m_sel.customPaths.removeAll(".");
}

bool CategoryRules::isAlwaysExcludedName(const QString& n)
{
    return n.endsWith(".lock") || n.endsWith(".tmp") || n == ".DS_Store" || n == "Thumbs.db" || n == "desktop.ini" ||
           n.contains(".from-cloud") || n.endsWith(".pslock") || n.endsWith(".pstmp");
}

QString CategoryRules::worldOf(const QString& gameRel)
{
    if (!gameRel.startsWith("saves/"))
        return {};
    const int next = gameRel.indexOf('/', 6);
    return next < 0 ? gameRel.mid(6) : gameRel.mid(6, next - 6);
}

QString CategoryRules::naturalCategory(const QString& rel) const
{
    const QString name = rel.mid(rel.lastIndexOf('/') + 1);
    if (isAlwaysExcludedName(name))
        return {};

    const QString gamePrefix = m_game + "/";
    if (!rel.startsWith(gamePrefix)) {
        // instance root
        if (rel == kInstanceCfgPath)
            return {};  // handled separately (filtered keys)
        if (rel == "mmc-pack.json" || rel.startsWith("patches/") || rel.startsWith("jarmods/") || rel.startsWith("libraries/"))
            return Category::Core;
        return {};
    }

    const QString g = rel.mid(gamePrefix.size());
    const QString first = g.section('/', 0, 0);
    const bool isTopFile = !g.contains('/');
    if (kExcludedGameDirs.contains(first))
        return {};
    // Mod caches come before extra folders, so listing ".bobby" there doesn't sync it
    // unless the cache itself is ticked.
    if (!Cache::of(g).isEmpty())
        return isTopFile ? QString() : Category::Caches;

    for (const auto& c : m_sel.customPaths)
        if (g == c || g.startsWith(c + "/"))
            return Category::Custom;

    if (first == "mods" || first == "coremods" || first == "nilmods")
        return isTopFile ? QString() : Category::Mods;
    if (first == "resourcepacks" || first == "shaderpacks" || first == "texturepacks")
        return isTopFile ? QString() : Category::Packs;
    if (first == "config" || first == "defaultconfigs" || first == "kubejs" || first == "scripts" || first == "global_packs")
        return isTopFile ? QString() : Category::Config;
    if (isTopFile && ((g.startsWith("options") && g.endsWith(".txt")) || g == "servers.dat" || g == "hotbar.nbt"))
        return Category::Options;
    if (first == "saves" && !isTopFile)
        return Category::Saves;
    if (first == "screenshots" && !isTopFile)
        return Category::Screenshots;
    return {};
}

bool CategoryRules::cacheSelected(const QString& g, const SyncSelection& sel)
{
    const QString cache = Cache::of(g);
    if (cache.isEmpty() || !sel.includeCaches.contains(cache))
        return false;
    if (Cache::isInWorld(g)) {
        // follows the world: only when worlds sync and this world is chosen
        if (!sel.categories.contains(Category::Saves))
            return false;
        if (!sel.worlds.isEmpty() && !sel.worlds.contains(worldOf(g)))
            return false;
    }
    return true;
}

QString CategoryRules::classify(const QString& rel) const
{
    const QString cat = naturalCategory(rel);
    if (cat == Category::Caches)
        return cacheSelected(rel.mid(m_game.size() + 1), m_sel) ? cat : QString();
    if (cat.isEmpty() || !m_sel.categories.contains(cat))
        return {};
    if (cat == Category::Saves && !m_sel.worlds.isEmpty()) {
        const QString w = worldOf(rel.mid(m_game.size() + 1));
        if (!m_sel.worlds.contains(w))
            return {};
    }
    return cat;
}

bool CategoryRules::prunesDir(const QString& relDir) const
{
    if (relDir == ".sync")
        return true;
    const QString gamePrefix = m_game + "/";
    if (relDir == m_game)
        return false;
    if (!relDir.startsWith(gamePrefix)) {
        const QString first = relDir.section('/', 0, 0);
        return !(first == "patches" || first == "jarmods" || first == "libraries" || first == m_game);
    }
    const QString g = relDir.mid(gamePrefix.size());
    const QString first = g.section('/', 0, 0);
    if (!Cache::of(g).isEmpty())
        return !cacheSelected(g, m_sel);
    for (const auto& c : m_sel.customPaths)
        if (g == c || g.startsWith(c + "/") || c.startsWith(g + "/"))
            return false;
    if (kExcludedGameDirs.contains(first))
        return true;
    auto selectedCat = [&](const QString& c) { return !m_sel.categories.contains(c); };
    if (first == "mods" || first == "coremods" || first == "nilmods")
        return selectedCat(Category::Mods);
    if (first == "resourcepacks" || first == "shaderpacks" || first == "texturepacks")
        return selectedCat(Category::Packs);
    if (first == "config" || first == "defaultconfigs" || first == "kubejs" || first == "scripts" || first == "global_packs")
        return selectedCat(Category::Config);
    if (first == "saves") {
        if (selectedCat(Category::Saves))
            return true;
        const QString w = worldOf(g);
        return !w.isEmpty() && !m_sel.worlds.isEmpty() && !m_sel.worlds.contains(w);
    }
    if (first == "screenshots")
        return selectedCat(Category::Screenshots);
    return true;
}

ManifestBuilder::ManifestBuilder(QString instanceRoot, QString gameDirName, SyncSelection sel)
    : m_root(QDir::cleanPath(std::move(instanceRoot))), m_rules(std::move(gameDirName), std::move(sel))
{}

QString ManifestBuilder::detectGameDir(const QString& root)
{
    if (QFileInfo(root + "/.minecraft").isDir())
        return ".minecraft";
    if (QFileInfo(root + "/minecraft").isDir())
        return "minecraft";
    return ".minecraft";
}

QString ManifestBuilder::sha256File(const QString& path, QString* error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = f.errorString();
        return {};
    }
    QCryptographicHash h(QCryptographicHash::Sha256);
    if (!h.addData(&f)) {
        if (error)
            *error = f.errorString();
        return {};
    }
    return QString::fromLatin1(h.result().toHex());
}

void ManifestBuilder::walk(const QString& relDir, QList<QString>& out)
{
    QDir d(relDir.isEmpty() ? m_root : m_root + "/" + relDir);
    const auto entries = d.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDir::Name);
    for (const auto& fi : entries) {
        if (fi.isSymLink())
            continue;
        const QString rel = relDir.isEmpty() ? fi.fileName() : relDir + "/" + fi.fileName();
        if (fi.isDir()) {
            if (!m_rules.prunesDir(rel))
                walk(rel, out);
        } else if (fi.isFile()) {
            if (!m_rules.classify(rel).isEmpty())
                out.append(rel);
        }
    }
}

bool ManifestBuilder::build(Manifest& m, QString* error)
{
    m.files.clear();
    m_caseClashes.clear();
    m_hashed = m_cached = 0;

    // load hash cache
    const QString cachePath = m_root + "/.sync/hashes.json";
    QHash<QString, QJsonArray> cache;
    {
        QFile f(cachePath);
        if (f.open(QIODevice::ReadOnly)) {
            const auto o = QJsonDocument::fromJson(f.readAll()).object();
            for (auto it = o.begin(); it != o.end(); ++it)
                cache.insert(it.key(), it.value().toArray());
        }
    }

    QList<QString> paths;
    walk(QString(), paths);

    QHash<QString, QString> lowerSeen;
    QJsonObject newCache;
    for (const auto& rel : paths) {
        const QString lower = rel.toLower();
        if (lowerSeen.contains(lower)) {
            m_caseClashes.append(rel);
            continue;  // keep the first; Koofr would merge these
        }
        lowerSeen.insert(lower, rel);

        QFileInfo fi(m_root + "/" + rel);
        FileEntry e;
        e.path = rel;
        e.size = fi.size();
        e.mtime = fi.lastModified().toMSecsSinceEpoch();
        e.category = m_rules.classify(rel);
        auto c = cache.value(rel);
        if (c.size() == 3 && (qint64)c[0].toDouble() == e.size && (qint64)c[1].toDouble() == e.mtime) {
            e.sha256 = c[2].toString();
            ++m_cached;
        } else {
            QString err;
            e.sha256 = sha256File(fi.absoluteFilePath(), &err);
            if (e.sha256.isEmpty()) {
                // file vanished or is unreadable (e.g. locked by the game); skip it this round
                continue;
            }
            ++m_hashed;
        }
        newCache[rel] = QJsonArray{ e.size, e.mtime, e.sha256 };
        m.files.insert(rel, e);
    }

    QDir().mkpath(m_root + "/.sync");
    QSaveFile f(cachePath);
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(newCache).toJson(QJsonDocument::Compact));
        f.commit();
    } else if (error) {
        *error = f.errorString();
    }
    return true;
}

}  // namespace Sync
