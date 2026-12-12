// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QMutex>
#include <QSet>
#include <memory>

#include "BlockingHttp.h"
#include "CloudBackend.h"

namespace Sync {

// Generic WebDAV storage (Koofr: https://app.koofr.net/dav/Koofr, Nextcloud, ...).
// Conditional writes use If-Match / If-None-Match on the server's ETag.
class WebDavBackend : public CloudBackend {
   public:
    struct Config {
        QString url;  // collection that holds the sync root
        QString user;
        QString password;
        QString rootFolder = "PrismSync";
    };
    explicit WebDavBackend(Config cfg);

    QString kind() const override { return "webdav"; }
    QString describe() const override;
    Result connect() override;
    Result list(const QString& dir, QList<RemoteEntry>& out) override;
    Result stat(const QString& path, RemoteEntry& out) override;
    Result get(const QString& path, QByteArray& out) override;
    Result put(const QString& path, const QByteArray& data, const QString* expectedEtag = nullptr, QString* newEtag = nullptr) override;
    Result remove(const QString& path) override;
    std::unique_ptr<CloudBackend> clone() const override;

   private:
    struct Shared {
        QMutex mutex;
        QMutex mkdirMutex;  // one folder creation at a time: parallel MKCOLs of one path upset some servers
        QSet<QString> knownDirs;
        QSet<QString> createdChain;  // server-relative folders known to exist
    };
    WebDavBackend(Config cfg, std::shared_ptr<Shared> shared);
    QUrl urlFor(const QString& rel, bool dir = false) const;
    QList<QPair<QByteArray, QByteArray>> headers() const;
    Result propfind(const QString& rel, int depth, QList<RemoteEntry>& out);
    Result ensureDir(const QString& relDir);
    Result toResult(const HttpResponse& r, const QString& what) const;
    BlockingHttp& http();

    Config m_cfg;
    std::shared_ptr<Shared> m_shared;
    std::unique_ptr<BlockingHttp> m_http;
};

}  // namespace Sync
