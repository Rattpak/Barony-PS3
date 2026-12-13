#pragma once
#include "expedition.hpp"
#include "src/monster.hpp"
#include <cmath>

namespace HostScenario {
// Optional practice on the ordinary route. Intercept local hostile
// creatures. Do not command followers or set targets.
struct BattlePractice {
    bool enabled = false;
    static bool safe(const Entity& actor, double forward, double side) {
        const double vx = forward*std::cos(actor.yaw) - side*std::sin(actor.yaw);
        const double vy = forward*std::sin(actor.yaw) + side*std::cos(actor.yaw);
        const int x = int((actor.x + 9*vx + 3*actor.vel_x) / 16);
        const int y = int((actor.y + 9*vy + 3*actor.vel_y) / 16);
        if (x < 0 || y < 0 || x >= int(map.width) || y >= int(map.height)) return false;
        const int tile = map.tiles[(x * map.height + y) * MAPLAYERS];
        return tile && !lavatiles[tile] && !map.tiles[(x * map.height + y) * MAPLAYERS + OBSTACLELAYER];
    }
    Uint32 engaged = 0, started = 0, lastRelease = 0, ignore = 0;
    unsigned releases = 0, hits = 0;
    int previous = 0, lastFloor = -1;
    Uint32 struck = 0, blocked = 0;
    int species = 0, before = 0, after = 0, oldKills = 0, oldLevel = 0, oldXP = 0;
    bool defeated = false;
    unsigned guards = 0;
    void opening(const Entity& enemy) {
        ++releases;
        lastRelease = ticks;
        if (defeated) return;
        const auto& st = *enemy.getStats();
        struck = enemy.getUID();
        species = int(st.type);
        before = st.HP;
        oldKills = kills[species];
        oldLevel = stats[0]->LVL;
        oldXP = stats[0]->EXP;
    }
    template<typename Log>
    void observe(Log log) {
        if (!enabled || defeated || !struck || currentlevel != lastFloor ||
            ticks <= lastRelease || ticks - lastRelease > 10) return;
        const auto* e = uidToEntity(struck);
        const auto* state = e ? e->getStats() : nullptr;
        if (e && (!state || state->HP > 0 || int(state->type) != species)) return;
        const auto& player = *stats[0];
        if (kills[species] != oldKills + 1 || (player.LVL-oldLevel)*100 + player.EXP <= oldXP) return;
        after = state ? state->HP : 0;
        defeated = true;
        log("battle_defeat");
    }
    const Entity* target(const Entity& actor, bool practice) {
        if (!enabled || currentlevel < 1 || currentlevel >= 16 ||
            (practice && defeated && blocked)) return nullptr;
        if (currentlevel != lastFloor) {
            engaged = ignore = 0;
            lastFloor = currentlevel;
        }
        const Entity* closest = nullptr;
        double nearest = 120.;
        for (auto* n = map.creatures->first; n; n = n->next) {
            auto* e = static_cast<Entity*>(n->element);
            if (!e || e->behavior != &actMonster || e->flags[INVISIBLE] || e->flags[PASSABLE] ||
                e->monsterAllyIndex >= 0 || e->getUID() == ignore) continue;
            const double dx = e->x - actor.x, dy = e->y - actor.y;
            const double distance = std::sqrt(dx * dx + dy * dy);
            if (distance >= nearest || !Expedition::visible(actor, *e, distance)) continue;
            const auto* st = e->getStats();
            // A low-level Cleric cannot trade hits with a wandering troll.
            if (!st || st->HP <= 0 || st->MAXHP > 42 + 5 * stats[0]->LVL ||
                !e->checkEnemy(players[0]->entity)) continue;
            const auto* foe = e->monsterTarget ? uidToEntity(e->monsterTarget) : nullptr;
            if (foe != &actor && !(foe && foe->behavior == &actMonster && foe->monsterAllyIndex == 0) &&
                st->type != RAT && st->type != SKELETON && st->type != SLIME) continue;
            closest = e;
            nearest = distance;
        }
        // Losing sight behind a corner must not reset a pursuit timer.
        if (!closest) return nullptr;
        const auto id = closest->getUID();
        if (id != engaged) {
            engaged = id;
            started = ticks;
            previous = closest->getStats()->HP;
#ifndef BARONY_PS3_DEBUG_PROFILE
            printlog("[battle] level=%d uid=%u type=%d hp=%d player=%d lv=%d xp=%d", currentlevel,
                     unsigned(id), int(closest->getStats()->type), previous, stats[0]->HP,
                     stats[0]->LVL, stats[0]->EXP);
#endif
        }
        const auto hp = closest->getStats()->HP;
        if (hp < previous && ticks - lastRelease < 5 && releases) {
            ++hits;
#ifndef BARONY_PS3_DEBUG_PROFILE
            printlog("[battle] tick=%u uid=%u hp=%d->%d", unsigned(ticks), unsigned(id), previous, hp);
#endif
        }
        previous = hp;
        if (ticks - started > 7 * TICKS_PER_SECOND) {
            ignore = engaged;
            return nullptr;
        }
        return closest;
    }
};
} // namespace HostScenario
