// SPDX-License-Identifier: GPL-3.0-only
#include "BlobStore.h"

#include <zstd.h>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QMutexLocker>

namespace Sync {

QString sha256Hex(const QByteArray& data)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

QString BlobStore::pathFor(const QString& sha256)
{
    const QString h = sha256.toLower();
    return "blobs/" + h.left(2) + "/" + h + ".zst";
}

QByteArray BlobStore::compress(const QByteArray& raw, int level)
{
    QByteArray out;
    out.resize((qsizetype)ZSTD_compressBound(raw.size()));
    size_t n = ZSTD_compress(out.data(), out.size(), raw.constData(), raw.size(), level);
    if (ZSTD_isError(n))
        return {};
    out.resize((qsizetype)n);
    return out;
}

bool BlobStore::decompress(const QByteArray& packed, QByteArray& raw, QString* error)
{
    unsigned long long size = ZSTD_getFrameContentSize(packed.constData(), packed.size());
    if (size == ZSTD_CONTENTSIZE_ERROR) {
        if (error)
            *error = QCoreApplication::translate("Sync", "Stored file is damaged.");
        return false;
    }
    if (size != ZSTD_CONTENTSIZE_UNKNOWN) {
        raw.resize((qsizetype)size);
        size_t n = ZSTD_decompress(raw.data(), raw.size(), packed.constData(), packed.size());
        if (ZSTD_isError(n) || n != size) {
            if (error)
                *error = QString::fromLatin1(ZSTD_getErrorName(n));
            return false;
        }
        return true;
    }
    // streaming fallback
    raw.clear();
    ZSTD_DStream* ds = ZSTD_createDStream();
    ZSTD_initDStream(ds);
    ZSTD_inBuffer in{ packed.constData(), (size_t)packed.size(), 0 };
    QByteArray chunk(1 << 20, Qt::Uninitialized);
    while (in.pos < in.size) {
        ZSTD_outBuffer o{ chunk.data(), (size_t)chunk.size(), 0 };
        size_t rc = ZSTD_decompressStream(ds, &o, &in);
        if (ZSTD_isError(rc)) {
            ZSTD_freeDStream(ds);
            if (error)
                *error = QString::fromLatin1(ZSTD_getErrorName(rc));
            return false;
        }
        raw.append(chunk.constData(), (qsizetype)o.pos);
    }
    ZSTD_freeDStream(ds);
    return true;
}

bool BlobStore::knownPresent(const QString& sha256)
{
    QMutexLocker l(&m_mutex);
    return m_present.contains(sha256);
}

void BlobStore::markPresent(const QString& sha256)
{
    QMutexLocker l(&m_mutex);
    m_present.insert(sha256);
}

Result BlobStore::upload(CloudBackend& b, const QString& sha256, const QString& localFile, qint64* bytesSent)
{
    if (knownPresent(sha256))
        return Result::success();
    RemoteEntry e;
    auto st = b.stat(pathFor(sha256), e);
    if (st.ok()) {
        markPresent(sha256);
        return Result::success();
    }
    if (st.status != Status::NotFound)
        return st;

    QFile f(localFile);
    if (!f.open(QIODevice::ReadOnly))
        return Result::fail(Status::Error, QCoreApplication::translate("Sync", "Can't read %1: %2").arg(localFile, f.errorString()));
    QByteArray raw = f.readAll();
    if (sha256Hex(raw) != sha256)
        return Result::fail(Status::Error, QCoreApplication::translate("Sync", "%1 changed while syncing. Try again.").arg(localFile));
    QByteArray packed = compress(raw);
    if (packed.isEmpty() && !raw.isEmpty())
        return Result::fail(Status::Error, QCoreApplication::translate("Sync", "Compression failed for %1.").arg(localFile));
    auto r = b.put(pathFor(sha256), packed, nullptr, nullptr);
    if (r.ok()) {
        markPresent(sha256);
        if (bytesSent)
            *bytesSent += packed.size();
    }
    return r;
}

Result BlobStore::download(CloudBackend& b, const QString& sha256, QByteArray& out, qint64* bytesReceived)
{
    QByteArray packed;
    auto r = b.get(pathFor(sha256), packed);
    if (!r.ok())
        return r;
    if (bytesReceived)
        *bytesReceived += packed.size();
    QString err;
    if (!decompress(packed, out, &err))
        return Result::fail(Status::Error, err);
    if (sha256Hex(out) != sha256)
        return Result::fail(Status::Error, QCoreApplication::translate("Sync", "A stored file failed its check (%1).").arg(sha256.left(12)));
    return Result::success();
}

}  // namespace Sync
