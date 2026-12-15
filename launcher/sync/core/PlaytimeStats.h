// SPDX-License-Identifier: GPL-3.0-only
// PrismSync: adds up play sessions into the numbers the stats page shows.
#pragma once
#include <QList>
#include <QString>

#include "PlaySessions.h"

namespace Sync {

// Time that counts in the totals but has no session details: play from before
// sessions were recorded, or from a PC that hasn't uploaded details.
struct UndetailedTime {
    QString instanceUuid;
    QString instanceName;
    QString deviceId;
    QString deviceName;
    qint64 seconds = 0;
};

struct StatRow {
    QString key;
    QString label;
    QString detail;  // e.g. the instance a world belongs to
    qint64 seconds = 0;
    int sessions = 0;
    qint64 lastPlayed = 0;  // ms since epoch, 0 if unknown
    qint64 longest = 0;     // longest stretch in one session, seconds
    qint64 sortKey = 0;     // for date rows: start of the day or week
};

struct PlaytimeFilter {
    qint64 fromMs = 0;  // 0 = from the start
    qint64 toMs = 0;    // 0 = until now
    QString instanceUuid;  // empty = all instances
};

struct PlaytimeReport {
    qint64 totalSeconds = 0;       // detailed + undetailed
    qint64 detailedSeconds = 0;    // in recorded sessions
    qint64 undetailedSeconds = 0;  // counted, but with no session details
    qint64 singleplayerSeconds = 0;
    qint64 multiplayerSeconds = 0;
    qint64 menuSeconds = 0;  // launching, menus and loading screens
    int sessionCount = 0;
    int daysPlayed = 0;
    qint64 longestSession = 0;
    QString longestSessionWhere;
    qint64 longestSessionAt = 0;
    qint64 firstPlayed = 0;
    qint64 lastPlayed = 0;
    QList<StatRow> byInstance, byServer, byWorld, byDevice, byVersion, byDay, byWeek, byHour, byWeekday;
    QList<PlaySession> sessions;  // newest first

    qint64 averageSession() const { return sessionCount ? detailedSeconds / sessionCount : 0; }
};

// Labels used for segments with no name.
QString unknownWorldLabel();

// A session's main place: the server or world it spent the most time in.
QString sessionWhere(const PlaySession& s);

// Sessions should already be one list (this PC's and other PCs'), without duplicates.
// Undetailed time only counts when the filter has no start date.
PlaytimeReport computePlaytime(const QList<PlaySession>& sessions, const QList<UndetailedTime>& undetailed, const PlaytimeFilter& filter = {});

// Detailed seconds per device for one instance, to work out undetailed time.
QHash<QString, qint64> detailedSecondsByDevice(const QList<PlaySession>& sessions, const QString& instanceUuid);

}  // namespace Sync
