// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "backends/CloudBackend.h"

namespace Sync {

// "Playing on <device>" marker, so a second PC can warn before launching the
// same instance and overwriting progress. Purely advisory.
struct LockInfo {
    QString deviceId;
    QString deviceName;
    qint64 since = 0;      // ms
    qint64 heartbeat = 0;  // ms
};

class InstanceLock {
   public:
    static constexpr qint64 kStaleMs = 12LL * 60 * 60 * 1000;
    enum class Outcome { Acquired, HeldByOther, Failed };

    static Outcome acquire(CloudBackend& b, const QString& uuid, const LockInfo& me, LockInfo* holder, QString* error);
    static Result release(CloudBackend& b, const QString& uuid, const QString& deviceId);
    static Result read(CloudBackend& b, const QString& uuid, LockInfo& out, bool& exists);
    static bool isStale(const LockInfo& l, qint64 nowMs);
};

}  // namespace Sync
