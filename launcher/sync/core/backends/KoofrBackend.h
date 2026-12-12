// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QMutex>
#include <QSet>
#include <memory>

#include "BlockingHttp.h"
#include "CloudBackend.h"

namespace Sync {

// Koofr REST API v2 (app.koofr.net). Signs in with the account email and an
// application-specific password made in Koofr's web app.
class KoofrBackend : public CloudBackend {
   public:
    struct Config {
        QString baseUrl = "https://app.koofr.net";
        QString email;
        QString appPassword;
        QString rootFolder = "PrismSync";  // folder inside the primary Koofr mount
    };

    explicit KoofrBackend(Config cfg);

    QString kind() const override { return "koofr"; }
    QString describe() const override;
    Result connect() override;
    Result list(const QString& dir, QList<RemoteEntry>& out) override;
    Result stat(const QString& path, RemoteEntry& out) override;
    Result get(const QString& path, QByteArray& out) override;
    Result put(const QString& path, const QByteArray& data, const QString* expectedEtag = nullptr, QString* newEtag = nullptr) override;
    Result remove(const QString& path) override;
    QuotaInfo quota() override;
    std::unique_ptr<CloudBackend> clone() const override;

   private:
    // State shared between clones (token, mount, known folders).
    struct Session {
        QMutex mutex;
        QString token;
        QString mountId;
        bool authFailed = false;  // never retry a refused sign-in (Koofr blocks repeat failures for an hour)
        QString authError;
        QSet<QString> knownDirs;
        QuotaInfo quota;
    };

    KoofrBackend(Config cfg, std::shared_ptr<Session> session);
    QString remotePath(const QString& rel) const;
    QUrl apiUrl(const QString& endpoint, const QList<QPair<QString, QString>>& query) const;
    QList<QPair<QByteArray, QByteArray>> authHeaders() const;
    Result authenticate();
    Result fetchMount();
    Result ensureDir(const QString& remoteDir);
    Result statusToResult(const HttpResponse& r, const QString& what) const;
    HttpResponse call(const QByteArray& method, const QUrl& url, const QByteArray& body = {}, bool json = false);
    BlockingHttp& http();

    Config m_cfg;
    std::shared_ptr<Session> m_session;
    std::unique_ptr<BlockingHttp> m_http;  // created on first use, in the calling thread
};

}  // namespace Sync
