// SPDX-License-Identifier: GPL-3.0-only
#include "PlaytimeData.h"

#include "Application.h"
#include "BaseInstance.h"
#include "InstanceList.h"
#include "sync/SyncManager.h"
#include "sync/core/PlaytimeLedger.h"

using namespace Sync;

PlaytimeData collectPlaytime(BaseInstance* inst)
{
    PlaytimeData out;
    if (!inst)
        return out;
    const QString uuid = inst->uuid();
    const auto me = APPLICATION->sync()->device();
    SessionStore store(inst->instanceRoot());

    QHash<QString, qint64> detailed;
    for (const auto& s : store.own()) {
        if (s.instanceUuid != uuid)
            continue;  // copied from another instance
        PlaySession c = s;
        c.instanceName = inst->name();  // show the current name after a rename
        detailed[c.deviceId] += c.seconds;
        out.sessions << c;
    }
    // This PC's counter: whatever the recorded sessions don't explain is older play.
    const qint64 local = inst->settings()->get("totalTimePlayed").toLongLong();
    const qint64 ownDetailed = detailed.value(me.id) + detailed.value(QStringLiteral("this-pc"));
    if (local > ownDetailed)
        out.undetailed << UndetailedTime{ uuid, inst->name(), me.id, me.name, local - ownDetailed };

    // Other PCs count only while the instance is synced, matching the total shown elsewhere.
    if (!inst->settings()->get("SyncLinked").toBool())
        return out;
    for (const auto& s : store.others()) {
        if (s.instanceUuid != uuid || s.deviceId == me.id)
            continue;
        PlaySession c = s;
        c.instanceName = inst->name();
        detailed[c.deviceId] += c.seconds;
        out.sessions << c;
    }
    auto ledger = APPLICATION->sync()->info(inst->id()).playtime;
    if (ledger.isEmpty())
        ledger = PlaytimeLedger::fromSnapshot(store.ledgerSnapshot());
    for (const auto& e : ledger) {
        if (e.deviceId == me.id)
            continue;
        const bool device = e.kind == QLatin1String("device") && e.id == e.deviceId;
        const qint64 rest = device ? e.seconds - detailed.value(e.deviceId) : e.seconds;
        if (rest > 0)
            out.undetailed << UndetailedTime{ uuid, inst->name(), e.deviceId, e.deviceName, rest };
    }
    return out;
}

PlaytimeData collectPlaytime(InstanceList* list)
{
    PlaytimeData out;
    for (int i = 0; i < list->count(); i++)
        out.add(collectPlaytime(list->at(i)));
    return out;
}
