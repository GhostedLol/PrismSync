// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QMutex>
#include <QSet>

#include "backends/CloudBackend.h"

namespace Sync {

// Content-addressed, zstd-compressed file storage: blobs/ab/abcdef....zst
class BlobStore {
   public:
    static QString pathFor(const QString& sha256);
    static QByteArray compress(const QByteArray& raw, int level = 3);
    static bool decompress(const QByteArray& packed, QByteArray& raw, QString* error = nullptr);

    // Thread-safe cache of blobs known to exist, shared by workers in one run.
    bool knownPresent(const QString& sha256);
    void markPresent(const QString& sha256);

    // Upload unless already present. Reads the local file itself.
    Result upload(CloudBackend& b, const QString& sha256, const QString& localFile, qint64* bytesSent = nullptr);
    // Download, decompress and verify into `out`.
    Result download(CloudBackend& b, const QString& sha256, QByteArray& out, qint64* bytesReceived = nullptr);

   private:
    QMutex m_mutex;
    QSet<QString> m_present;
};

QString sha256Hex(const QByteArray& data);

}  // namespace Sync
