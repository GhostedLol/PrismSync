// SPDX-License-Identifier: GPL-3.0-only
// PrismSync: storage backend interface. All calls are blocking and are meant
// to run on a worker thread owned by a sync task, never on the GUI thread.
#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <atomic>
#include <memory>

namespace Sync {

struct RemoteEntry {
    QString name;      // last path component
    bool isDir = false;
    qint64 size = 0;
    qint64 modified = 0;  // ms since epoch, 0 if unknown
    QString etag;         // opaque version tag used for conditional writes
};

enum class Status { Ok, NotFound, Conflict, AuthFailed, Error, Cancelled };

struct Result {
    Status status = Status::Ok;
    QString error;
    bool ok() const { return status == Status::Ok; }
    static Result success() { return {}; }
    static Result fail(Status s, QString e = {}) { return { s, std::move(e) }; }
};

struct QuotaInfo {
    qint64 used = -1;
    qint64 total = -1;
};

// Shared flag the UI can flip to stop work quickly.
using CancelToken = std::shared_ptr<std::atomic_bool>;

class CloudBackend {
   public:
    virtual ~CloudBackend() = default;

    // Short machine id: "koofr", "webdav", "local".
    virtual QString kind() const = 0;
    // Human readable description, e.g. "Koofr (me@example.com)".
    virtual QString describe() const = 0;

    // Verify credentials and reachability. Must be called once before any other call.
    virtual Result connect() = 0;

    // Paths are relative to the backend root, '/'-separated, without a leading slash.
    virtual Result list(const QString& dir, QList<RemoteEntry>& out) = 0;
    virtual Result stat(const QString& path, RemoteEntry& out) = 0;
    virtual Result get(const QString& path, QByteArray& out) = 0;

    // Write a file, creating parent folders as needed.
    //  - expectedEtag == nullptr: overwrite unconditionally.
    //  - *expectedEtag empty: only create; Conflict if the file exists.
    //  - otherwise: only replace if the current etag matches; Conflict if not.
    // On success newEtag (if given) receives the etag of the written file.
    virtual Result put(const QString& path, const QByteArray& data, const QString* expectedEtag = nullptr, QString* newEtag = nullptr) = 0;

    // Remove a file or folder (recursively). NotFound is reported but harmless.
    virtual Result remove(const QString& path) = 0;

    virtual QuotaInfo quota() { return {}; }

    // A new backend object with the same settings and session, safe to use from another thread.
    virtual std::unique_ptr<CloudBackend> clone() const = 0;

    void setCancelToken(CancelToken t) { m_cancel = std::move(t); }
    bool cancelled() const { return m_cancel && m_cancel->load(); }

   protected:
    CancelToken m_cancel;
};

// The etag scheme every backend uses where it can compute it itself: lowercase hex MD5 of the content.
QString md5Hex(const QByteArray& data);

}  // namespace Sync
