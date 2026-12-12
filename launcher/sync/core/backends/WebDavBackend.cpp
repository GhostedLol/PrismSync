// SPDX-License-Identifier: GPL-3.0-only
#include "WebDavBackend.h"

#include <QDateTime>
#include <QMutexLocker>
#include <QXmlStreamReader>

namespace Sync {

WebDavBackend::WebDavBackend(Config cfg) : WebDavBackend(std::move(cfg), std::make_shared<Shared>()) {}
WebDavBackend::WebDavBackend(Config cfg, std::shared_ptr<Shared> shared) : m_cfg(std::move(cfg)), m_shared(std::move(shared))
{
    while (m_cfg.url.endsWith('/'))
        m_cfg.url.chop(1);
    m_cfg.rootFolder = m_cfg.rootFolder.trimmed();
    while (m_cfg.rootFolder.startsWith('/'))
        m_cfg.rootFolder.remove(0, 1);
    while (m_cfg.rootFolder.endsWith('/'))
        m_cfg.rootFolder.chop(1);
}

QString WebDavBackend::describe() const
{
    return QObject::tr("WebDAV (%1)").arg(QUrl(m_cfg.url).host());
}

BlockingHttp& WebDavBackend::http()
{
    if (!m_http) {
        m_http = std::make_unique<BlockingHttp>();
        m_http->setCancelToken(m_cancel);
    }
    return *m_http;
}

QUrl WebDavBackend::urlFor(const QString& rel, bool dir) const
{
    QStringList parts;
    if (!m_cfg.rootFolder.isEmpty())
        parts += m_cfg.rootFolder.split('/', Qt::SkipEmptyParts);
    parts += rel.split('/', Qt::SkipEmptyParts);
    QString path;
    for (const auto& p : parts)
        path += "/" + QString::fromLatin1(QUrl::toPercentEncoding(p));
    if (dir || path.isEmpty())
        path += "/";
    return QUrl(m_cfg.url + path, QUrl::StrictMode);
}

QList<QPair<QByteArray, QByteArray>> WebDavBackend::headers() const
{
    auto cred = (m_cfg.user + ":" + m_cfg.password).toUtf8().toBase64();
    return { { "Authorization", "Basic " + cred } };
}

Result WebDavBackend::toResult(const HttpResponse& r, const QString& what) const
{
    if (r.status >= 200 && r.status < 300)
        return Result::success();
    if (r.status == 0)
        return cancelled() ? Result::fail(Status::Cancelled) : Result::fail(Status::Error, QObject::tr("Network error during %1: %2").arg(what, r.networkError));
    if (r.status == 404)
        return Result::fail(Status::NotFound);
    if (r.status == 412 || r.status == 409)
        return Result::fail(Status::Conflict);
    if (r.status == 401 || r.status == 403)
        return Result::fail(Status::AuthFailed, QObject::tr("The WebDAV server refused the user name or password."));
    return Result::fail(Status::Error, QObject::tr("WebDAV error during %1 (HTTP %2)").arg(what).arg(r.status));
}

Result WebDavBackend::connect()
{
    if (m_cfg.url.isEmpty())
        return Result::fail(Status::Error, QObject::tr("Enter the WebDAV address."));
    return ensureDir("");
}

Result WebDavBackend::propfind(const QString& rel, int depth, QList<RemoteEntry>& out)
{
    static const QByteArray body =
        "<?xml version=\"1.0\"?><d:propfind xmlns:d=\"DAV:\"><d:prop><d:resourcetype/><d:getcontentlength/>"
        "<d:getlastmodified/><d:getetag/></d:prop></d:propfind>";
    auto h = headers();
    h.emplace_back("Depth", QByteArray::number(depth));
    h.emplace_back("Content-Type", "application/xml");
    auto r = http().send("PROPFIND", urlFor(rel, depth > 0), h, body);
    auto res = toResult(r, QObject::tr("listing %1").arg(rel));
    if (!res.ok())
        return res;

    out.clear();
    QXmlStreamReader xml(r.body);
    RemoteEntry cur;
    QString href;
    bool inResponse = false;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement()) {
            const auto n = xml.name();
            if (n == QLatin1String("response")) {
                inResponse = true;
                cur = {};
                href.clear();
            } else if (inResponse && n == QLatin1String("href")) {
                href = QUrl::fromPercentEncoding(xml.readElementText().toUtf8());
            } else if (inResponse && n == QLatin1String("collection")) {
                cur.isDir = true;
            } else if (inResponse && n == QLatin1String("getcontentlength")) {
                cur.size = xml.readElementText().toLongLong();
            } else if (inResponse && n == QLatin1String("getetag")) {
                cur.etag = xml.readElementText().trimmed();
            } else if (inResponse && n == QLatin1String("getlastmodified")) {
                cur.modified = QDateTime::fromString(xml.readElementText(), Qt::RFC2822Date).toMSecsSinceEpoch();
            }
        } else if (xml.isEndElement() && xml.name() == QLatin1String("response")) {
            inResponse = false;
            QString h = href;
            while (h.endsWith('/'))
                h.chop(1);
            cur.name = h.mid(h.lastIndexOf('/') + 1);
            out.append(cur);
        }
    }
    return Result::success();
}

Result WebDavBackend::list(const QString& dir, QList<RemoteEntry>& out)
{
    QList<RemoteEntry> all;
    auto res = propfind(dir, 1, all);
    if (!res.ok())
        return res;
    out.clear();
    // first entry is the folder itself
    for (int i = 1; i < all.size(); ++i)
        out.append(all[i]);
    return Result::success();
}

Result WebDavBackend::stat(const QString& path, RemoteEntry& out)
{
    QList<RemoteEntry> all;
    auto res = propfind(path, 0, all);
    if (!res.ok())
        return res;
    if (all.isEmpty())
        return Result::fail(Status::NotFound);
    out = all.first();
    return Result::success();
}

Result WebDavBackend::get(const QString& path, QByteArray& out)
{
    auto r = http().send("GET", urlFor(path), headers());
    auto res = toResult(r, QObject::tr("downloading %1").arg(path));
    if (res.ok())
        out = r.body;
    return res;
}

Result WebDavBackend::ensureDir(const QString& relDir)
{
    {
        QMutexLocker l(&m_shared->mutex);
        if (m_shared->knownDirs.contains(relDir))
            return Result::success();
    }
    QMutexLocker mk(&m_shared->mkdirMutex);
    QStringList parts = relDir.split('/', Qt::SkipEmptyParts);
    QStringList rootParts = m_cfg.rootFolder.split('/', Qt::SkipEmptyParts);
    // Create the root folder chain first (paths relative to the server url)
    QString acc;
    for (const auto& p : rootParts + parts) {
        acc = acc.isEmpty() ? p : acc + "/" + p;
        {
            QMutexLocker l(&m_shared->mutex);
            if (m_shared->createdChain.contains(acc))
                continue;
        }
        QString encoded;
        for (const auto& seg : acc.split('/'))
            encoded += "/" + QString::fromLatin1(QUrl::toPercentEncoding(seg));
        const QUrl url(m_cfg.url + encoded + "/", QUrl::StrictMode);
        auto r = http().send("MKCOL", url, headers());
        // 201 created, 405 already exists
        if (!(r.status == 201 || r.status == 405 || r.status == 301 || (r.status >= 200 && r.status < 300))) {
            // Some servers answer oddly when the folder appeared meanwhile: check before failing.
            auto h = headers();
            h.emplace_back("Depth", "0");
            auto check = http().send("PROPFIND", url, h);
            if (check.status != 207 && check.status != 200)
                return toResult(r, QObject::tr("creating folder %1").arg(acc));
        }
        QMutexLocker l(&m_shared->mutex);
        m_shared->createdChain.insert(acc);
    }
    QMutexLocker l(&m_shared->mutex);
    m_shared->knownDirs.insert(relDir);
    return Result::success();
}

Result WebDavBackend::put(const QString& path, const QByteArray& data, const QString* expectedEtag, QString* newEtag)
{
    const int slash = path.lastIndexOf('/');
    auto res = ensureDir(slash < 0 ? QString() : path.left(slash));
    if (!res.ok())
        return res;
    auto h = headers();
    h.emplace_back("Content-Type", "application/octet-stream");
    if (expectedEtag) {
        if (expectedEtag->isEmpty())
            h.emplace_back("If-None-Match", "*");
        else
            h.emplace_back("If-Match", expectedEtag->toUtf8());
    }
    auto r = http().send("PUT", urlFor(path), h, data);
    res = toResult(r, QObject::tr("uploading %1").arg(path));
    if (res.ok() && newEtag) {
        *newEtag = QString::fromUtf8(r.header("ETag"));
        if (newEtag->isEmpty()) {
            RemoteEntry e;
            if (stat(path, e).ok())
                *newEtag = e.etag;
        }
    }
    return res;
}

Result WebDavBackend::remove(const QString& path)
{
    auto r = http().send("DELETE", urlFor(path), headers());
    QMutexLocker l(&m_shared->mutex);
    m_shared->knownDirs.clear();
    m_shared->createdChain.clear();
    return toResult(r, QObject::tr("removing %1").arg(path));
}

std::unique_ptr<CloudBackend> WebDavBackend::clone() const
{
    auto b = std::unique_ptr<WebDavBackend>(new WebDavBackend(m_cfg, m_shared));
    b->setCancelToken(m_cancel);
    return b;
}

}  // namespace Sync
