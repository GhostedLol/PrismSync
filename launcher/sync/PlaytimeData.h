// SPDX-License-Identifier: GPL-3.0-only
// PrismSync: gathers play sessions and undetailed time from instances for the stats page.
#pragma once
#include "sync/core/PlaytimeStats.h"

class BaseInstance;
class InstanceList;

struct PlaytimeData {
    QList<Sync::PlaySession> sessions;
    QList<Sync::UndetailedTime> undetailed;
    void add(const PlaytimeData& o)
    {
        sessions += o.sessions;
        undetailed += o.undetailed;
    }
};

PlaytimeData collectPlaytime(BaseInstance* inst);
PlaytimeData collectPlaytime(InstanceList* list);
