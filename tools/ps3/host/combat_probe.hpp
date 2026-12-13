#pragma once

#include "platform/ps3/storage/native_game.hpp"
#ifdef BARONY_PS3_DEBUG_PROFILE
#include "platform/ps3/debug_marker.hpp"
#include "platform/ps3/game.hpp"
#include "src/main.hpp"
#include "src/game.hpp"
#include "src/collision.hpp"
#include "src/entity.hpp"
#include "src/monster.hpp"
#include "src/player.hpp"
#include "src/stat.hpp"
#include <cstdio>
#include <cstring>

namespace HostScenario {
// Optional four-second crowd test after the transition replay. Never use a
// native profile. Retain only UIDs between frames as actors can die.
struct CombatProbe {
    bool active = false;
    Uint32 rats[10]{};
    unsigned spawned = 0;

    bool begin() {
#if defined(BARONY_NATIVE_GAME) || defined(NDEBUG)
        return false;
#else
        if (active || std::strcmp(barony::platform::testName(), "walk") ||
            multiplayer != SINGLE || splitscreen || !stats[0] || !players[0] ||
            !players[0]->entity || intro || loading || gamePaused) return false;
        auto* marker = std::fopen("/app_home/combat-probe.txt", "rb");
        if (!marker) return false;
        const bool enabled = barony::debug::requested(marker);
        std::fclose(marker);
        if (!enabled) return false;

        Entity& actor = *players[0]->entity;
        // Flood outward on connected dry floor. A follower standing in a
        // doorway can be crossed by the search, but never spawned on.
        struct Cell { int x, y; };
        const int x0 = int(actor.x) >> 4, y0 = int(actor.y) >> 4;
        constexpr int radius = 5, side = radius * 2 + 1;
        bool visited[side][side]{};
        visited[radius][radius] = true;
        Cell cells[side * side] = {{x0, y0}};
        constexpr Cell directions[] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
        int count = 1;
        unsigned allies = list_Size(&stats[0]->FOLLOWERS);
        for (int i = 0; i < count && spawned < 10; ++i) {
            for (auto d : directions) {
                const int x = cells[i].x + d.x, y = cells[i].y + d.y;
                const int dx = x - x0 + radius, dy = y - y0 + radius;
                if (dx < 0 || dy < 0 || dx >= side || dy >= side || visited[dx][dy]) continue;
                visited[dx][dy] = true;
                if (x < 1 || y < 1 || x >= int(map.width) - 1 || y >= int(map.height) - 1) continue;
                const int tile = map.tiles[(x * map.height + y) * MAPLAYERS];
                const int px = x * 16 + 8, py = y * 16 + 8;
                if (!tile || swimmingtiles[tile] || lavatiles[tile] ||
                    checkObstacle(px, py, nullptr, nullptr, true, true, true, false)) continue;
                cells[count++] = {x, y};
                if (checkObstacle(px, py, nullptr, nullptr)) continue;
                if (allies < 3) {
                    auto* ally = summonMonsterNoSmoke(HUMAN, px, py);
                    if (!ally || !forceFollower(actor, *ally)) continue;
                    ally->monsterAllyIndex = 0;
                    ally->flags[USERFLAG2] = true;
                    ++allies;
                } else if (auto* rat = summonMonsterNoSmoke(RAT, px, py)) {
                    rat->monsterAcquireAttackTarget(actor, MONSTER_STATE_PATH);
                    rats[spawned++] = rat->getUID();
                    if (spawned == 10) break;
                }
            }
        }
        active = spawned != 0;
        report();
        return active;
#endif
    }

    void report() const {
        unsigned living = 0, targeted = 0, hurt = 0;
        for (unsigned i = 0; i < spawned; ++i) {
            auto* rat = uidToEntity(rats[i]);
            auto* s = rat ? rat->getStats() : nullptr;
            if (!s || s->HP <= 0) continue;
            ++living;
            if (rat->monsterTarget) ++targeted;
            if (s->HP < s->MAXHP) ++hurt;
        }
        char info[160];
        std::snprintf(info, sizeof info,
            "event=crowd rats=%u live=%u aggro=%u hurt=%u allies=%u hp=%d",
            spawned, living, targeted, hurt, unsigned(list_Size(&stats[0]->FOLLOWERS)), stats[0]->HP);
        barony::platform::milestone("progress", active, info);
    }
};
} // namespace HostScenario
#endif
