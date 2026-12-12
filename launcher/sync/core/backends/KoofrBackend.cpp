// SPDX-License-Identifier: GPL-3.0-only
#include "KoofrBackend.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutexLocker>
#include <QUrlQuery>

namespace Sync {

KoofrBackend::KoofrBackend(Config cfg) : KoofrBackend(std::move(cfg), std::make_shared<Session>()) {}

KoofrBackend::KoofrBackend(Config cfg, std::shared_ptr<Session> session) : m_cfg(std::move(cfg)), m_session(std::move(session))
{
    while (m_cfg.baseUrl.endsWith('/'))
        m_cfg.baseUrl.chop(1);
    m_cfg.rootFolder = m_cfg.rootFolder.trimmed();
    while (m_cfg.rootFolder.startsWith('/'))
        m_cfg.rootFolder.remove(0, 1);
    while (m_cfg.rootFolder.endsWith('/'))
        m_cfg.rootFolder.chop(1);
}

QString KoofrBackend::describe() const
{
    return QObject::tr("Koofr (%1)").arg(m_cfg.email);
}

BlockingHttp& KoofrBackend::http()
{
    if (!m_http) {
        m_http = std::make_unique<BlockingHttp>();
        m_http->setCancelToken(m_cancel);
    }
    return *m_http;
}

QString KoofrBackend::remotePath(const QString& rel) const
{
    QString r = rel;
    while (r.startsWith('/'))
        r.remove(0, 1);
    QString base = m_cfg.rootFolder.isEmpty() ? QString() : "/" + m_cfg.rootFolder;
    if (r.isEmpty())
        return base.isEmpty() ? "/" : base;
    return base + "/" + r;
}

QUrl KoofrBackend::apiUrl(const QString& endpoint, const QList<QPair<QString, QString>>& query) const
{
    QUrl url(m_cfg.baseUrl + endpoint);
    QUrlQuery q;
    for (const auto& kv : query)
        q.addQueryItem(kv.first, QString::fromLatin1(QUrl::toPercentEncoding(kv.second)));
    url.setQuery(q.query(QUrl::FullyEncoded), QUrl::StrictMode);
    return url;
}

QList<QPair<QByteArray, QByteArray>> KoofrBackend::authHeaders() const
{
    QMutexLocker l(&m_session->mutex);
    return { { "Authorization", "Token token=" + m_session->token.toUtf8() } };
}

Result KoofrBackend::statusToResult(const HttpResponse& r, const QString& what) const
{
    if (r.status >= 200 && r.status < 300)
        return Result::success();
    if (r.status == 0) {
        if (cancelled())
            return Result::fail(Status::Cancelled);
        return Result::fail(Status::Error, QObject::tr("Network error during %1: %2").arg(what, r.networkError));
    }
    if (r.status == 404)
        return Result::fail(Status::NotFound);
    if (r.status == 409 || r.status == 412)
        return Result::fail(Status::Conflict);
    if (r.status == 401 || r.status == 403)
        return Result::fail(Status::AuthFailed, QObject::tr("Koofr refused access (HTTP %1).").arg(r.status));
    if (r.status == 429)
        return Result::fail(Status::AuthFailed, QObject::tr("Koofr is rate limiting this account. Wait an hour, then check the app password."));
    QString msg = QString::fromUtf8(r.body.left(300)).simplified();
    return Result::fail(Status::Error, QObject::tr("Koofr error during %1 (HTTP %2) %3").arg(what).arg(r.status).arg(msg));
}

Result KoofrBackend::authenticate()
{
    {
        QMutexLocker l(&m_session->mutex);
        if (m_session->authFailed)
            return Result::fail(Status::AuthFailed, m_session->authError);
    }
    QJsonObject body{ { "email", m_cfg.email }, { "password", m_cfg.appPassword } };
    auto r = http().send("POST", QUrl(m_cfg.baseUrl + "/token"), { { "Content-Type", "application/json" } },
                         QJsonDocument(body).toJson(QJsonDocument::Compact));
    if (r.status == 200) {
        auto token = QJsonDocument::fromJson(r.body).object().value("token").toString();
        if (token.isEmpty())
            token = QString::fromUtf8(r.header("X-Koofr-Token"));
        if (!token.isEmpty()) {
            QMutexLocker l(&m_session->mutex);
            m_session->token = token;
            return Result::success();
        }
        return Result::fail(Status::Error, QObject::tr("Koofr sign-in returned no token."));
    }
    auto res = statusToResult(r, QObject::tr("sign-in"));
    if (r.status == 401 || r.status == 403 || r.status == 400 || r.status == 429) {
        QMutexLocker l(&m_session->mutex);
        m_session->authFailed = true;
        m_session->authError = r.status == 429 ? res.error
                                               : QObject::tr("Koofr didn't accept the email or app password. Make an app password in "
                                                             "Koofr (Preferences > Password > App passwords) and enter that.");
        return Result::fail(Status::AuthFailed, m_session->authError);
    }
    return res;
}

HttpResponse KoofrBackend::call(const QByteArray& method, const QUrl& url, const QByteArray& body, bool json)
{
    auto headers = authHeaders();
    if (json)
        headers.emplace_back("Content-Type", "application/json");
    auto r = http().send(method, url, headers, body);
    if (r.status == 401) {
        // token expired: sign in again once
        if (authenticate().ok()) {
            headers = authHeaders();
            if (json)
                headers.emplace_back("Content-Type", "application/json");
            r = http().send(method, url, headers, body);
        }
    }
    return r;
}

Result KoofrBackend::fetchMount()
{
    auto r = call("GET", QUrl(m_cfg.baseUrl + "/api/v2/mounts"));
    auto res = statusToResult(r, QObject::tr("listing storage"));
    if (!res.ok())
        return res;
    const auto mounts = QJsonDocument::fromJson(r.body).object().value("mounts").toArray();
    QJsonObject chosen;
    for (const auto& m : mounts) {
        auto o = m.toObject();
        if (o.value("isPrimary").toBool()) {
            chosen = o;
            break;
        }
        if (chosen.isEmpty() && o.value("type").toString() == "device")
            chosen = o;
    }
    if (chosen.isEmpty())
        return Result::fail(Status::Error, QObject::tr("No Koofr storage found on this account."));
    QMutexLocker l(&m_session->mutex);
    m_session->mountId = chosen.value("id").toString();
    // Koofr reports space in MiB
    auto total = (qint64)chosen.value("spaceTotal").toDouble(-1);
    auto used = (qint64)chosen.value("spaceUsed").toDouble(-1);
    m_session->quota.total = total >= 0 ? total * 1024 * 1024 : -1;
    m_session->quota.used = used >= 0 ? used * 1024 * 1024 : -1;
    return Result::success();
}

Result KoofrBackend::connect()
{
    if (m_cfg.email.isEmpty() || m_cfg.appPassword.isEmpty())
        return Result::fail(Status::AuthFailed, QObject::tr("Enter your Koofr email and app password."));
    {
        QMutexLocker l(&m_session->mutex);
        if (!m_session->token.isEmpty() && !m_session->mountId.isEmpty())
            return Result::success();
    }
    auto res = authenticate();
    if (!res.ok())
        return res;
    res = fetchMount();
    if (!res.ok())
        return res;
    return ensureDir(remotePath(""));
}

static RemoteEntry entryFromJson(const QJsonObject& o)
{
    RemoteEntry e;
    e.name = o.value("name").toString();
    e.isDir = o.value("type").toString() == "dir";
    e.size = (qint64)o.value("size").toDouble();
    e.modified = (qint64)o.value("modified").toDouble();
    e.etag = o.value("hash").toString().toLower();
    return e;
}

Result KoofrBackend::list(const QString& dir, QList<RemoteEntry>& out)
{
    out.clear();
    auto r = call("GET", apiUrl("/api/v2/mounts/" + m_session->mountId + "/files/list", { { "path", remotePath(dir) } }));
    auto res = statusToResult(r, QObject::tr("listing %1").arg(dir));
    if (!res.ok())
        return res;
    for (const auto& f : QJsonDocument::fromJson(r.body).object().value("files").toArray())
        out.append(entryFromJson(f.toObject()));
    return Result::success();
}

Result KoofrBackend::stat(const QString& path, RemoteEntry& out)
{
    auto r = call("GET", apiUrl("/api/v2/mounts/" + m_session->mountId + "/files/info", { { "path", remotePath(path) } }));
    auto res = statusToResult(r, QObject::tr("checking %1").arg(path));
    if (!res.ok())
        return res;
    out = entryFromJson(QJsonDocument::fromJson(r.body).object());
    return Result::success();
}

Result KoofrBackend::get(const QString& path, QByteArray& out)
{
    auto r = call("GET", apiUrl("/content/api/v2/mounts/" + m_session->mountId + "/files/get", { { "path", remotePath(path) } }));
    auto res = statusToResult(r, QObject::tr("downloading %1").arg(path));
    if (!res.ok())
        return res;
    out = r.body;
    return Result::success();
}

Result KoofrBackend::ensureDir(const QString& remoteDir)
{
    if (remoteDir.isEmpty() || remoteDir == "/")
        return Result::success();
    {
        QMutexLocker l(&m_session->mutex);
        if (m_session->knownDirs.contains(remoteDir))
            return Result::success();
    }
    const int slash = remoteDir.lastIndexOf('/');
    const QString parent = slash <= 0 ? "/" : remoteDir.left(slash);
    const QString name = remoteDir.mid(slash + 1);
    auto res = ensureDir(parent);
    if (!res.ok())
        return res;
    auto r = call("POST", apiUrl("/api/v2/mounts/" + m_session->mountId + "/files/folder", { { "path", parent } }),
                  QJsonDocument(QJsonObject{ { "name", name } }).toJson(QJsonDocument::Compact), true);
    if (!(r.status >= 200 && r.status < 300)) {
        // Koofr answers 400 (and sometimes 409) when the folder already exists, so check before calling it an error.
        if (r.status == 0)
            return statusToResult(r, QObject::tr("creating folder %1").arg(remoteDir));
        auto info = call("GET", apiUrl("/api/v2/mounts/" + m_session->mountId + "/files/info", { { "path", remoteDir } }));
        const bool isDir = info.status >= 200 && info.status < 300 &&
                           QJsonDocument::fromJson(info.body).object().value("type").toString() == "dir";
        if (!isDir) {
            if (info.status >= 200 && info.status < 300)
                return Result::fail(Status::Error, QObject::tr("Koofr has a file named %1 where PrismSync needs a folder.").arg(remoteDir));
            return statusToResult(r, QObject::tr("creating folder %1").arg(remoteDir));
        }
    }
    QMutexLocker l(&m_session->mutex);
    m_session->knownDirs.insert(remoteDir);
    return Result::success();
}

Result KoofrBackend::put(const QString& path, const QByteArray& data, const QString* expectedEtag, QString* newEtag)
{
    const QString full = remotePath(path);
    const int slash = full.lastIndexOf('/');
    const QString dir = slash <= 0 ? "/" : full.left(slash);
    const QString name = full.mid(slash + 1);
    auto res = ensureDir(dir);
    if (!res.ok())
        return res;

    QList<QPair<QString, QString>> q{ { "path", dir }, { "filename", name }, { "info", "true" }, { "autorename", "false" } };
    if (!expectedEtag) {
        q.emplace_back("overwrite", "true");
    } else if (!expectedEtag->isEmpty()) {
        q.emplace_back("overwriteIfHash", *expectedEtag);
    }
    // empty expectedEtag: no overwrite flag, so an existing file makes Koofr answer 409

    const QUrl url = apiUrl("/content/api/v2/mounts/" + m_session->mountId + "/files/put", q);
    auto r = http().sendMultipartFile(url, authHeaders(), "file", "upload", data);
    if (r.status == 401 && authenticate().ok())
        r = http().sendMultipartFile(url, authHeaders(), "file", "upload", data);
    res = statusToResult(r, QObject::tr("uploading %1").arg(path));
    if (!res.ok())
        return res;
    if (newEtag) {
        auto o = QJsonDocument::fromJson(r.body).object();
        *newEtag = o.value("hash").toString().toLower();
        if (newEtag->isEmpty())
            *newEtag = md5Hex(data);
    }
    return Result::success();
}

Result KoofrBackend::remove(const QString& path)
{
    auto r = call("DELETE", apiUrl("/api/v2/mounts/" + m_session->mountId + "/files/remove", { { "path", remotePath(path) } }));
    {
        QMutexLocker l(&m_session->mutex);
        const QString full = remotePath(path);
        for (auto it = m_session->knownDirs.begin(); it != m_session->knownDirs.end();) {
            if (*it == full || it->startsWith(full + "/"))
                it = m_session->knownDirs.erase(it);
            else
                ++it;
        }
    }
    return statusToResult(r, QObject::tr("removing %1").arg(path));
}

QuotaInfo KoofrBackend::quota()
{
    fetchMount();
    QMutexLocker l(&m_session->mutex);
    return m_session->quota;
}

std::unique_ptr<CloudBackend> KoofrBackend::clone() const
{
    auto b = std::unique_ptr<KoofrBackend>(new KoofrBackend(m_cfg, m_session));
    b->setCancelToken(m_cancel);
    return b;
}

}  // namespace Sync
