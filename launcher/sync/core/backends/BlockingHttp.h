// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QByteArray>
#include <QList>
#include <QNetworkRequest>
#include <QPair>
#include <QString>
#include <QUrl>
#include <memory>

#include "CloudBackend.h"

class QNetworkAccessManager;
class QHttpMultiPart;
class QNetworkReply;

namespace Sync {

struct HttpResponse {
    int status = 0;          // HTTP status, 0 on network failure
    QString networkError;    // set when status == 0
    QByteArray body;
    QList<QPair<QByteArray, QByteArray>> headers;
    QByteArray header(const QByteArray& name) const;
};

// Minimal blocking HTTP client for worker threads. Each instance owns its own
// QNetworkAccessManager, so one per thread.
class BlockingHttp {
   public:
    BlockingHttp();
    ~BlockingHttp();
    void setUserAgent(QByteArray ua) { m_userAgent = std::move(ua); }
    void setCancelToken(CancelToken t) { m_cancel = std::move(t); }

    HttpResponse send(const QByteArray& method,
                      const QUrl& url,
                      const QList<QPair<QByteArray, QByteArray>>& headers = {},
                      const QByteArray& body = {});
    // multipart/form-data upload with one file field
    HttpResponse sendMultipartFile(const QUrl& url,
                                   const QList<QPair<QByteArray, QByteArray>>& headers,
                                   const QByteArray& field,
                                   const QByteArray& fileName,
                                   const QByteArray& data);

    static QByteArray defaultUserAgent();

   private:
    HttpResponse wait(QNetworkReply* reply);
    QNetworkRequest makeRequest(const QUrl& url, const QList<QPair<QByteArray, QByteArray>>& headers) const;
    std::unique_ptr<QNetworkAccessManager> m_nam;
    QByteArray m_userAgent;
    CancelToken m_cancel;
};

}  // namespace Sync
