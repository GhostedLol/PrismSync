// SPDX-License-Identifier: GPL-3.0-only
#include "LocalFolderBackend.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QSaveFile>
#include <QStorageInfo>

namespace Sync {

QString md5Hex(const QByteArray& data)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Md5).toHex());
}

static QString fileMd5(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash h(QCryptographicHash::Md5);
    h.addData(&f);
    return QString::fromLatin1(h.result().toHex());
}

LocalFolderBackend::LocalFolderBackend(QString rootPath) : m_root(QDir::cleanPath(std::move(rootPath))) {}

QString LocalFolderBackend::describe() const
{
    return QObject::tr("Local folder (%1)").arg(QDir::toNativeSeparators(m_root));
}

QString LocalFolderBackend::abs(const QString& rel) const
{
    QString clean = QDir::cleanPath(rel);
    while (clean.startsWith('/'))
        clean.remove(0, 1);
    if (clean == "." || clean.isEmpty())
        return m_root;
    return m_root + '/' + clean;
}

Result LocalFolderBackend::connect()
{
    if (m_root.isEmpty())
        return Result::fail(Status::Error, QObject::tr("No folder chosen."));
    if (!QDir().mkpath(m_root))
        return Result::fail(Status::Error, QObject::tr("Can't create folder %1.").arg(m_root));
    return Result::success();
}

static RemoteEntry entryFor(const QFileInfo& fi, bool withEtag)
{
    RemoteEntry e;
    e.name = fi.fileName();
    e.isDir = fi.isDir();
    e.size = fi.isDir() ? 0 : fi.size();
    e.modified = fi.lastModified().toMSecsSinceEpoch();
    if (withEtag && !e.isDir)
        e.etag = fileMd5(fi.absoluteFilePath());
    return e;
}

Result LocalFolderBackend::list(const QString& dir, QList<RemoteEntry>& out)
{
    out.clear();
    QDir d(abs(dir));
    if (!d.exists())
        return Result::fail(Status::NotFound);
    for (const auto& fi : d.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden)) {
        if (fi.fileName().endsWith(".pslock") || fi.fileName().endsWith(".pstmp"))
            continue;
        out.append(entryFor(fi, false));
    }
    return Result::success();
}

Result LocalFolderBackend::stat(const QString& path, RemoteEntry& out)
{
    QFileInfo fi(abs(path));
    if (!fi.exists())
        return Result::fail(Status::NotFound);
    out = entryFor(fi, true);
    return Result::success();
}

Result LocalFolderBackend::get(const QString& path, QByteArray& out)
{
    QFile f(abs(path));
    if (!f.exists())
        return Result::fail(Status::NotFound);
    if (!f.open(QIODevice::ReadOnly))
        return Result::fail(Status::Error, f.errorString());
    out = f.readAll();
    return Result::success();
}

Result LocalFolderBackend::put(const QString& path, const QByteArray& data, const QString* expectedEtag, QString* newEtag)
{
    const QString target = abs(path);
    QFileInfo fi(target);
    if (!QDir().mkpath(fi.absolutePath()))
        return Result::fail(Status::Error, QObject::tr("Can't create folder %1.").arg(fi.absolutePath()));

    // Serialise conditional writes between processes sharing the folder.
    QLockFile lock(target + ".pslock");
    lock.setStaleLockTime(30000);
    if (expectedEtag && !lock.tryLock(10000))
        return Result::fail(Status::Error, QObject::tr("Timed out waiting for %1.").arg(path));

    if (expectedEtag) {
        const bool exists = QFileInfo::exists(target);
        if (expectedEtag->isEmpty()) {
            if (exists)
                return Result::fail(Status::Conflict);
        } else if (!exists || fileMd5(target) != *expectedEtag) {
            return Result::fail(Status::Conflict);
        }
    }

    QSaveFile f(target);
    if (!f.open(QIODevice::WriteOnly))
        return Result::fail(Status::Error, f.errorString());
    f.write(data);
    if (!f.commit())
        return Result::fail(Status::Error, f.errorString());
    if (newEtag)
        *newEtag = md5Hex(data);
    return Result::success();
}

Result LocalFolderBackend::remove(const QString& path)
{
    const QString target = abs(path);
    QFileInfo fi(target);
    if (!fi.exists())
        return Result::fail(Status::NotFound);
    bool ok = fi.isDir() ? QDir(target).removeRecursively() : QFile::remove(target);
    return ok ? Result::success() : Result::fail(Status::Error, QObject::tr("Can't remove %1.").arg(path));
}

QuotaInfo LocalFolderBackend::quota()
{
    QStorageInfo si(m_root);
    QuotaInfo q;
    if (si.isValid()) {
        q.total = si.bytesTotal();
        q.used = si.bytesTotal() - si.bytesAvailable();
    }
    return q;
}

std::unique_ptr<CloudBackend> LocalFolderBackend::clone() const
{
    auto b = std::make_unique<LocalFolderBackend>(m_root);
    b->setCancelToken(m_cancel);
    return b;
}

}  // namespace Sync
