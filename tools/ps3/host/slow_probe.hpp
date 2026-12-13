#pragma once

#include "platform/ps3/storage/native_game.hpp"
#ifdef BARONY_SLOW_PROBE
#if !defined(BARONY_NATIVE_GAME) || !defined(BARONY_PS3_DEBUG_PROFILE) || defined(NDEBUG)
#error Slow probe requires a disposable native Debug game
#endif

#include "platform/ps3/game.hpp"
#include "src/main.hpp"
#include "src/game.hpp"
#include "src/entity.hpp"
#include "src/magic/magic.hpp"
#include "src/player.hpp"
#include "src/stat.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>

namespace HostScenario {
// Invoke only after the disposable nativedeath restart assertions. Real casts
// can change counters, sounds and RNG state. Never run on a player's profile.
inline void runSlowProbe() {
    if (std::strcmp(barony::platform::testName(), "nativedeath") || !players[0]) return;
    Entity* actor = players[0]->entity;
    if (!actor || !stats[0] || multiplayer != SINGLE || currentlevel != 0) return;
    const auto previousHit = hit;
    for (int staff = 1; staff >= 0; --staff) {
        const int remaining = cast_animation[0].mana_left;
        cast_animation[0].mana_left = 0;
        // A novice Wizard can fumble before a projectile exists. This probe
        // tests collision on a successful cast, after all gameplay assertions.
        const int skill = spell_slow.skillID;
        const int prior = stats[0]->getProficiency(skill);
        if (!staff) stats[0]->setProficiency(skill, 100);
        Entity* bolt = castSpell(actor->getUID(), &spell_slow, staff != 0, false);
        if (!staff) stats[0]->setProficiency(skill, prior);
        cast_animation[0].mana_left = remaining;
        const bool valid = bolt && bolt->behavior == &actMagicMissile && bolt->sprite == 171 &&
            bolt->actmagicCastByMagicstaff == staff && bolt->parent == actor->getUID() &&
            std::abs(bolt->vel_x * bolt->vel_x + bolt->vel_y * bolt->vel_y - 16.) < 1.e-8;
        bool moved = false;
        if (valid) {
            // Exact speed-4 step at 17 degrees. The old Release comparison
            // evaluated 3.9999999999999996 != 4.0 and consumed this bolt.
            constexpr double vx = 0x1.e9a0c6e7bdb1fp+1, vy = 0x1.2b637cf83d5c8p+0;
            bolt->vel_x = vx;
            bolt->vel_y = vy;
            const auto uid = bolt->getUID();
            const double x = bolt->x, y = bolt->y;
            actMagicMissile(bolt);
            bolt = uidToEntity(uid);
            moved = bolt && bolt->skill[4] == 1 &&
                std::abs(bolt->x - x - vx) < 1.e-8 && std::abs(bolt->y - y - vy) < 1.e-8;
        }
        if (bolt && bolt->behavior == &actMagicMissile) {
            bolt->removeLightField();
            list_RemoveNode(bolt->mynode);
        }
        char line[96];
        snprintf(line, sizeof line, "BNY_SLOW staff=%d valid=%d moved=%d\n", staff, int(valid), int(moved));
        barony::platform::log(line);
    }
    hit = previousHit;
}
}
#endif
