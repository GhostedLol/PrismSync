// SPDX-License-Identifier: GPL-3.0-only
// PrismSync: detailed playtime. Every time the game runs, one PlaySession is
// recorded with where the time went (a server or a singleplayer world). Each PC
// keeps its own sessions and uploads only its own files, so two PCs never
// overwrite each other, just like the playtime ledger.
#pragma once
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QRegularExpression>
#include <QString>

#include "backends/CloudBackend.h"

namespace Sync {

struct PlaySegment {
    enum class Kind { Singleplayer, Multiplayer };
    Kind kind = Kind::Singleplayer;
    QString target;  // world name, or server address ("host" or "host:port")
    qint64 start = 0;  // ms since epoch
    qint64 end = 0;
    qint64 ms() const { return qMax<qint64>(0, end - start); }
    static QString kindName(Kind k) { return k == Kind::Multiplayer ? QStringLiteral("multiplayer") : QStringLiteral("singleplayer"); }
};

struct PlaySession {
    QString id;  // "<deviceId>-<start ms>"
    QString instanceUuid;
    QString instanceName;
    QString deviceId;
    QString deviceName;
    QString gameVersion;  // Minecraft version when played, may be empty
    qint64 start = 0;     // ms since epoch
    qint64 end = 0;
    qint64 seconds = 0;  // what was added to the instance's playtime for this session
    QList<PlaySegment> segments;

    // Seconds spent on servers and in worlds; the rest is menus and loading.
    qint64 segmentSeconds() const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject& o, PlaySession& out);
    // "yyyy-MM" in UTC: which cloud file the session belongs to.
    QString monthKey() const;
};

QByteArray sessionsToBytes(const QList<PlaySession>& list);
QList<PlaySession> sessionsFromBytes(const QByteArray& data);

// Server addresses are case-insensitive and 25565 is the default port.
QString normalizeServerAddress(const QString& host, int port);

// Works out from game log lines where the time in one game run went.
class PlaySessionTracker {
   public:
    void begin(qint64 nowMs);
    void feedLine(qint64 nowMs, const QString& line);
    // Close the run and return its segments. Singleplayer segments whose world
    // name never showed in the log have an empty target.
    QList<PlaySegment> finish(qint64 nowMs);
    bool active() const { return m_active; }

   private:
    void closeOpen(qint64 nowMs);
    bool m_active = false;
    bool m_open = false;  // the last segment is still running
    QList<PlaySegment> m_segments;
};

// Local files in <instance>/.playtime. ManifestBuilder never syncs root-level
// folders other than the game folder, so these stay out of the file sync.
class SessionStore {
   public:
    explicit SessionStore(const QString& instanceRoot);
    static QString dirFor(const QString& instanceRoot) { return instanceRoot + "/.playtime"; }

    // Sessions played on this PC.
    QList<PlaySession> own() const;
    bool appendOwn(const PlaySession& s);
    bool clearOwn();

    // Sessions from other PCs, as last downloaded.
    QList<PlaySession> others() const;
    // The other PCs' downloaded month files: device id -> month -> version tag.
    QHash<QString, QHash<QString, QString>> othersVersions() const;
    bool replaceOthersMonth(const QString& deviceId, const QString& month, const QString& version, const QList<PlaySession>& sessions);
    bool dropOthersMonth(const QString& deviceId, const QString& month);

    // Which of this PC's month files are already in the cloud: month -> md5.
    QHash<QString, QString> uploaded() const;
    bool setUploaded(const QHash<QString, QString>& m);

    // Last known per-PC totals from the playtime ledger (for undetailed time).
    QByteArray ledgerSnapshot() const;
    bool setLedgerSnapshot(const QByteArray& data);

    void clearCloudState();  // forget other PCs' sessions and what was uploaded

   private:
    QString path(const QString& name) const;
    QString m_dir;
};

// Cloud side: instances/<uuid>/sessions/<deviceId>/<yyyy-MM>.json
class SessionLedger {
   public:
    // Upload this PC's months that changed since the last upload.
    static Result publishOwn(CloudBackend& b, const QString& uuid, const QString& deviceId, SessionStore& store);
    // Download other PCs' months that changed since the last download.
    static Result fetchOthers(CloudBackend& b, const QString& uuid, const QString& deviceId, SessionStore& store);
};

}  // namespace Sync
