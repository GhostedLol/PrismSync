// SPDX-License-Identifier: GPL-3.0-only
#include "Manifest.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>

namespace Sync {

QStringList Category::all()
{
    return { Core, Mods, Config, Options, Packs, Saves, Screenshots, Custom };
}

QStringList Category::defaults()
{
    return { Core, Mods, Config, Options, Packs };
}

QString Category::displayName(const QString& id)
{
    if (id == Core)
        return QCoreApplication::translate("Sync", "Instance setup (version, loader, settings)");
    if (id == Mods)
        return QCoreApplication::translate("Sync", "Mods");
    if (id == Config)
        return QCoreApplication::translate("Sync", "Mod config");
    if (id == Options)
        return QCoreApplication::translate("Sync", "Game options and server list");
    if (id == Packs)
        return QCoreApplication::translate("Sync", "Resource and shader packs");
    if (id == Saves)
        return QCoreApplication::translate("Sync", "Worlds");
    if (id == Screenshots)
        return QCoreApplication::translate("Sync", "Screenshots");
    if (id == Custom)
        return QCoreApplication::translate("Sync", "Extra folders");
    if (id == Caches)
        return QCoreApplication::translate("Sync", "Mod caches");
    return id;
}

QStringList Cache::all()
{
    return { DistantHorizons, Bobby, Voxy };
}

QString Cache::displayName(const QString& id)
{
    if (id == DistantHorizons)
        return QCoreApplication::translate("Sync", "Distant Horizons LOD data");
    if (id == Bobby)
        return QCoreApplication::translate("Sync", "Bobby chunk cache");
    if (id == Voxy)
        return QCoreApplication::translate("Sync", "Voxy LOD data");
    return id;
}

QString Cache::description(const QString& id)
{
    if (id == DistantHorizons)
        return QCoreApplication::translate("Sync", "Distant_Horizons_server_data and DistantHorizons files in each world's data folder.");
    if (id == Bobby)
        return QCoreApplication::translate("Sync", "The .bobby folder.");
    if (id == Voxy)
        return QCoreApplication::translate("Sync", "The .voxy folder and voxy folders inside worlds.");
    return {};
}

QString Cache::of(const QString& g)
{
    const QString first = g.section('/', 0, 0);
    if (first.compare("Distant_Horizons_server_data", Qt::CaseInsensitive) == 0)
        return DistantHorizons;
    if (first.compare(".bobby", Qt::CaseInsensitive) == 0)
        return Bobby;
    if (first.compare(".voxy", Qt::CaseInsensitive) == 0)
        return Voxy;
    if (first == "saves") {
        // saves/<world>/data/DistantHorizons... and saves/<world>/voxy...
        const QString inWorld = g.section('/', 2);
        if (inWorld.isEmpty())
            return {};
        if (inWorld.section('/', 0, 0).compare("voxy", Qt::CaseInsensitive) == 0)
            return Voxy;
        if (inWorld.section('/', 0, 0) == "data") {
            const QString name = inWorld.section('/', 1, 1);
            if (name.startsWith("DistantHorizons", Qt::CaseInsensitive) || name.startsWith("Distant_Horizons", Qt::CaseInsensitive))
                return DistantHorizons;
        }
    }
    return {};
}

bool Cache::isInWorld(const QString& g)
{
    return g.startsWith("saves/") && !of(g).isEmpty();
}

QJsonObject DownloadRef::toJson() const
{
    QJsonObject o{ { "url", url }, { "hashFormat", hashFormat }, { "hash", hash } };
    if (!provider.isEmpty())
        o["provider"] = provider;
    if (!projectId.isEmpty())
        o["projectId"] = projectId;
    if (!fileId.isEmpty())
        o["fileId"] = fileId;
    return o;
}

DownloadRef DownloadRef::fromJson(const QJsonObject& o)
{
    DownloadRef d;
    d.url = o.value("url").toString();
    d.hashFormat = o.value("hashFormat").toString();
    d.hash = o.value("hash").toString();
    d.provider = o.value("provider").toString();
    d.projectId = o.value("projectId").toString();
    d.fileId = o.value("fileId").toString();
    return d;
}

QJsonObject FileEntry::toJson() const
{
    QJsonObject o{ { "size", size }, { "mtime", mtime }, { "sha256", sha256 }, { "cat", category } };
    if (download.isValid())
        o["dl"] = download.toJson();
    return o;
}

FileEntry FileEntry::fromJson(const QString& path, const QJsonObject& o)
{
    FileEntry e;
    e.path = path;
    e.size = (qint64)o.value("size").toDouble();
    e.mtime = (qint64)o.value("mtime").toDouble();
    e.sha256 = o.value("sha256").toString();
    e.category = o.value("cat").toString();
    if (o.contains("dl"))
        e.download = DownloadRef::fromJson(o.value("dl").toObject());
    return e;
}

qint64 Manifest::totalSize() const
{
    qint64 t = 0;
    for (const auto& f : files)
        t += f.size;
    return t;
}

QJsonObject Manifest::toJson() const
{
    QJsonObject fo;
    for (auto it = files.cbegin(); it != files.cend(); ++it)
        fo[it.key()] = it->toJson();
    return QJsonObject{
        { "schema", schema },
        { "uuid", uuid },
        { "name", name },
        { "rev", rev },
        { "parentRev", parentRev },
        { "writtenBy", writtenBy },
        { "writtenByName", writtenByName },
        { "writtenAt", writtenAt },
        { "categories", QJsonArray::fromStringList(categories) },
        { "worlds", QJsonArray::fromStringList(worlds) },
        { "customPaths", QJsonArray::fromStringList(customPaths) },
        { "includeCaches", QJsonArray::fromStringList(includeCaches) },
        { "instanceCfg", QJsonObject::fromVariantMap(instanceCfg) },
        { "files", fo },
    };
}

QByteArray Manifest::toBytes() const
{
    return QJsonDocument(toJson()).toJson(QJsonDocument::Compact);
}

static QStringList toStringList(const QJsonValue& v)
{
    QStringList out;
    for (const auto& x : v.toArray())
        out.append(x.toString());
    return out;
}

Manifest Manifest::fromJson(const QJsonObject& o)
{
    Manifest m;
    m.schema = o.value("schema").toInt(1);
    m.uuid = o.value("uuid").toString();
    m.name = o.value("name").toString();
    m.rev = (qint64)o.value("rev").toDouble();
    m.parentRev = (qint64)o.value("parentRev").toDouble();
    m.writtenBy = o.value("writtenBy").toString();
    m.writtenByName = o.value("writtenByName").toString();
    m.writtenAt = (qint64)o.value("writtenAt").toDouble();
    m.categories = toStringList(o.value("categories"));
    m.worlds = toStringList(o.value("worlds"));
    m.customPaths = toStringList(o.value("customPaths"));
    m.includeCaches = toStringList(o.value("includeCaches"));
    m.instanceCfg = o.value("instanceCfg").toObject().toVariantMap();
    const auto fo = o.value("files").toObject();
    for (auto it = fo.begin(); it != fo.end(); ++it)
        m.files.insert(it.key(), FileEntry::fromJson(it.key(), it.value().toObject()));
    return m;
}

bool Manifest::fromBytes(const QByteArray& data, Manifest& out, QString* error)
{
    QJsonParseError err;
    auto doc = QJsonDocument::fromJson(data, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error)
            *error = err.errorString();
        return false;
    }
    out = fromJson(doc.object());
    if (out.schema > 1) {
        if (error)
            *error = QCoreApplication::translate("Sync", "This instance was synced by a newer version of the launcher. Update it on this PC.");
        return false;
    }
    return true;
}

QString instanceCfgHash(const QVariantMap& cfg)
{
    // QJsonObject keeps keys sorted, so this is canonical.
    auto bytes = QJsonDocument(QJsonObject::fromVariantMap(cfg)).toJson(QJsonDocument::Compact);
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

}  // namespace Sync
