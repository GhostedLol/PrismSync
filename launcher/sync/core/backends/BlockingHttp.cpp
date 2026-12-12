// SPDX-License-Identifier: GPL-3.0-only
#include "BlockingHttp.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QHttpMultiPart>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QTimer>

namespace Sync {

QByteArray HttpResponse::header(const QByteArray& name) const
{
    for (const auto& h : headers)
        if (h.first.compare(name, Qt::CaseInsensitive) == 0)
            return h.second;
    return {};
}

BlockingHttp::BlockingHttp() : m_nam(std::make_unique<QNetworkAccessManager>()), m_userAgent(defaultUserAgent()) {}
BlockingHttp::~BlockingHttp() = default;

QByteArray BlockingHttp::defaultUserAgent()
{
    auto app = QCoreApplication::applicationName();
    if (app.isEmpty())
        app = "PrismSync";
    return (app + "/" + QCoreApplication::applicationVersion() + " (sync)").toUtf8();
}

QNetworkRequest BlockingHttp::makeRequest(const QUrl& url, const QList<QPair<QByteArray, QByteArray>>& headers) const
{
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, m_userAgent);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    for (const auto& h : headers)
        req.setRawHeader(h.first, h.second);
    return req;
}

HttpResponse BlockingHttp::send(const QByteArray& method,
                                const QUrl& url,
                                const QList<QPair<QByteArray, QByteArray>>& headers,
                                const QByteArray& body)
{
    auto req = makeRequest(url, headers);
    QNetworkReply* reply;
    if (method == "GET")
        reply = m_nam->get(req);
    else if (method == "DELETE" && body.isEmpty())
        reply = m_nam->deleteResource(req);
    else
        reply = m_nam->sendCustomRequest(req, method, body);
    return wait(reply);
}

HttpResponse BlockingHttp::sendMultipartFile(const QUrl& url,
                                             const QList<QPair<QByteArray, QByteArray>>& headers,
                                             const QByteArray& field,
                                             const QByteArray& fileName,
                                             const QByteArray& data)
{
    auto* multi = new QHttpMultiPart(QHttpMultiPart::FormDataType);
    QHttpPart part;
    part.setHeader(QNetworkRequest::ContentTypeHeader, QVariant("application/octet-stream"));
    part.setHeader(QNetworkRequest::ContentDispositionHeader,
                   QVariant(QByteArray("form-data; name=\"") + field + "\"; filename=\"" + fileName + "\""));
    part.setBody(data);
    multi->append(part);
    auto req = makeRequest(url, headers);
    QNetworkReply* reply = m_nam->post(req, multi);
    multi->setParent(reply);
    return wait(reply);
}

HttpResponse BlockingHttp::wait(QNetworkReply* reply)
{
    QEventLoop loop;
    QTimer idle;
    idle.setSingleShot(true);
    idle.setInterval(60000);  // abort if nothing moves for 60 s
    QTimer cancelPoll;
    cancelPoll.setInterval(200);

    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(reply, &QNetworkReply::downloadProgress, &idle, [&idle] { idle.start(); });
    QObject::connect(reply, &QNetworkReply::uploadProgress, &idle, [&idle] { idle.start(); });
    QObject::connect(&idle, &QTimer::timeout, reply, &QNetworkReply::abort);
    QObject::connect(&cancelPoll, &QTimer::timeout, reply, [this, reply] {
        if (m_cancel && m_cancel->load())
            reply->abort();
    });
    idle.start();
    cancelPoll.start();
    if (!reply->isFinished())
        loop.exec();

    HttpResponse r;
    r.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (r.status == 0) {
        r.networkError = (m_cancel && m_cancel->load()) ? QStringLiteral("cancelled") : reply->errorString();
    }
    r.body = reply->readAll();
    for (const auto& pair : reply->rawHeaderPairs())
        r.headers.append(pair);
    reply->deleteLater();
    return r;
}

}  // namespace Sync
