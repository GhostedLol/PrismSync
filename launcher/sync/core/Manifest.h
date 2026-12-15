// SPDX-License-Identifier: GPL-3.0-only
// PrismSync: description of one instance as stored in the cloud.
#pragma once

#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVariantMap>

namespace Sync {

namespace Category {
inline const QString Core = "core";
inline const QString Mods = "mods";
inline const QString Config = "config";
inline const QString Options = "options";
inline const QString Packs = "packs";
inline const QString Saves = "saves";
inline const QString Screenshots = "screenshots";
inline const QString Custom = "custom";
// Rebuildable mod caches (Distant Horizons, Bobby, Voxy). Never in a selection's
// category list; each cache is switched on with SyncSelection::includeCaches.
inline const QString Caches = "caches";
QStringList all();
QStringList defaults();  // what a new instance syncs unless the user changes it
QString displayName(const QString& id);
}  // namespace Category

// Large caches that mods rebuild by themselves. Skipped unless the user ticks them.
namespace Cache {
inline const QString DistantHorizons = "distanthorizons";
inline const QString Bobby = "bobby";
inline const QString Voxy = "voxy";
QStringList all();
QString displayName(const QString& id);
QString description(const QString& id);
// Which cache a path inside the game folder belongs to ("" if none).
// Works for files and folders, e.g. ".bobby/x" or "saves/W/data/DistantHorizons.sqlite".
QString of(const QString& gameRelPath);
// True for caches that live inside a world folder.
bool isInWorld(const QString& gameRelPath);
}  // namespace Cache

// A way to fetch a file from its original source instead of storing it.
struct DownloadRef {
    QString url;
    QString hashFormat;  // sha1, sha512, ...
    QString hash;
    QString provider;  // modrinth, curseforge
    QString projectId;
    QString fileId;
    bool isValid() const { return !url.isEmpty(); }
    QJsonObject toJson() const;
    static DownloadRef fromJson(const QJsonObject& o);
};

struct FileEntry {
    QString path;  // relative to the instance root, '/' separated
    qint64 size = 0;
    qint64 mtime = 0;  // ms since epoch
    QString sha256;
    QString category;
    DownloadRef download;  // when set, content isn't stored as a blob
    bool sameContent(const FileEntry& o) const { return sha256 == o.sha256; }
    bool operator==(const FileEntry& o) const { return path == o.path && sha256 == o.sha256 && category == o.category; }
    QJsonObject toJson() const;
    static FileEntry fromJson(const QString& path, const QJsonObject& o);
};

// Path used in manifests for the synced part of instance.cfg (kept in instanceCfg, not as a blob).
inline const QString kInstanceCfgPath = "instance.cfg";

struct Manifest {
    int schema = 1;
    QString uuid;
    QString name;
    qint64 rev = 0;
    qint64 parentRev = 0;
    QString writtenBy;  // device id
    QString writtenByName;
    qint64 writtenAt = 0;  // ms since epoch
    QStringList categories;
    QStringList worlds;  // empty with saves on = all worlds
    QStringList customPaths;
    QStringList includeCaches;  // Cache ids the user chose to sync (default: none)
    QVariantMap instanceCfg;  // synced instance.cfg keys
    QMap<QString, FileEntry> files;

    bool isEmpty() const { return rev == 0 && files.isEmpty(); }
    qint64 totalSize() const;
    QJsonObject toJson() const;
    QByteArray toBytes() const;
    static Manifest fromJson(const QJsonObject& o);
    static bool fromBytes(const QByteArray& data, Manifest& out, QString* error = nullptr);
};

// Hash of the canonical JSON form of synced instance.cfg values.
QString instanceCfgHash(const QVariantMap& cfg);

}  // namespace Sync
