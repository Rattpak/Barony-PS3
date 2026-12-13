#pragma once

#include "src/ui/MainMenu.hpp"
#include "src/monster.hpp"

namespace HostScenario {
// Observe the real encounter. The driver supplies pad reports only. No
// change of level, boss state, hit points, player attributes or timers.
struct HerxEncounter {
    Uint32 uid = 0, firstSeen = 0, lastRelease = 0;
    int initial = 0, previous = 0;
    double sidestep = 1.;
    unsigned releases = 0;
    bool hurt = false, fallen = false, story = false;
    bool enabled = false;

    template<typename Log>
    void observe(Log log) {
        if (!enabled || currentlevel != 20 || fallen) return;
        for (auto* n = map.creatures->first; n; n = n->next) {
            const auto* e = static_cast<Entity*>(n->element);
            if (!e || e->behavior != &actMonster) continue;
            const auto* st = e->getStats();
            if (!st || st->type != LICH) continue;
            if (!uid) {
                uid = e->getUID();
                firstSeen = ticks;
                initial = previous = st->HP;
                log("boss_spotted");
            }
            if (st->HP != previous) {
                printlog("[encounter] tick=%u uid=%u hp=%d->%d player=%d releases=%u",
                    unsigned(ticks), unsigned(uid), previous, st->HP, stats[0]->HP, releases);
                previous = st->HP;
                if (!hurt && st->HP < initial) {
                    hurt = true;
                    log("boss_hit");
                }
            }
            if (st->HP <= 0) {
                fallen = true;
                log("boss_fallen");
            }
            return;
        }
        if (uid && hurt && !uidToEntity(uid)) {
            fallen = true;
            previous = 0;
            log("boss_fallen");
        }
    }

    bool objective(const Entity& e) const {
        return !fallen && uid && e.getUID() == uid;
    }

    bool exiting(const Entity& e) const {
        return fallen && e.behavior == &actMidGamePortal && !e.flags[INVISIBLE];
    }
};
} // namespace HostScenario
