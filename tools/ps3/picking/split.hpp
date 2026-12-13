#pragma once

#include "src/main.hpp"
#include "src/game.hpp"
#include "src/draw.hpp"
#include "src/player.hpp"
#include "src/entity.hpp"
#include <chrono>
#include <cmath>

namespace HostScenario {

// Direct both players' gaze for the diagnostic. Their positions, models and
// visibility are live. No Use event is generated here. Leave one swap between
// desktop queries because its UID framebuffer is cached until GO_SwapBuffers.
class SplitPickTest {
public:
    enum class Result { Wait, Done, Fail };
    const char* error = nullptr;
    int player = 0, x = 0, y = 0;
    Uint32 target = 0, pixel = 0, resolved = 0, us = 0;

    template<typename Log>
    Result next(Log log) {
        if (finished) return error ? Result::Fail : Result::Done;
        if (!splitscreen || multiplayer != SINGLE || !players[0] || !players[1] ||
            !players[0]->entity || !players[1]->entity || gamePaused || loading || intro)
            return fail("split_pick_world");
        if (!started) {
            for (int i = 0; i < 2; ++i) {
                auto& actor = *players[i]->entity;
                ids[i] = actor.getUID();
                if (!ids[i] || uidToEntity(ids[i]) != &actor) return fail("split_pick_actor");
                yaw[i] = actor.yaw;
                pitch[i] = actor.pitch;
            }
            if (ids[0] == ids[1]) return fail("split_pick_duplicate");
            started = true;
            since = ticks;
        }
        for (int i = 0; i < 2; ++i) {
            if (uidToEntity(ids[i]) != players[i]->entity) return fail("split_pick_changed");
        }
        if (restoring) {
            if (ticks - since < 10) return Result::Wait;
            finished = true;
            return Result::Done;
        }

        for (int i = 0; i < 2; ++i) {
            auto& actor = *players[i]->entity;
            auto& other = *players[1 - i]->entity;
            const double dx = other.x - actor.x, dy = other.y - actor.y;
            const double distance = std::sqrt(dx * dx + dy * dy);
            if (distance < 8) return fail("split_pick_overlap");
            actor.yaw = std::atan2(dy, dx);
            if (actor.yaw < 0) actor.yaw += 2 * PI;
            actor.pitch = std::atan2(other.z - players[i]->camera().z * .5, distance);
        }
        // Let camera interpolation and the per-view visibility dither converge.
        if (ticks - since < 12 || ++frames < 10) return Result::Wait;
        if (player == 0 && firstHit) player = 1;
        auto& view = players[player]->camera();
        x = view.winx + view.winw / 2;
        y = view.winy + view.winh / 2;
        if (view.winw <= 0 || view.winh <= 0 || x < 0 || x >= xres || y < 0 || y >= yres)
            return fail("split_pick_view");
        target = ids[1 - player];
        const auto start = std::chrono::steady_clock::now();
        pixel = GO_GetPixelU32(x, yres - y, view);
        us = Uint32(std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start).count());
        auto* hit = uidToEntity(pixel);
        resolved = hit ? hit->getUID() : 0;
        // A player limb stores its owner's slot in skill[2] and UID in parent.
        if (hit && hit->behavior == &actPlayerLimb &&
            hit->parent == target && hit->skill[2] == 1 - player)
            resolved = target;
        printlog("[split pick] directed=1 player=%d target=%u pixel=%u resolved=%u x=%d y=%d us=%u",
                 player, unsigned(target), unsigned(pixel), unsigned(resolved), x, y, unsigned(us));
        if (!pixel || resolved != target) {
            if (++attempts < 6) return Result::Wait;
            return fail(player ? "p2_pick_target" : "p1_pick_target");
        }
        attempts = 0;
        if (!player) {
            firstHit = pixel;
            log("p1_pick");
        } else {
            if (firstHit == pixel) return fail("split_pick_stale");
            log("p2_pick");
            restore();
            restoring = true;
            since = ticks;
        }
        return Result::Wait;
    }

private:
    Uint32 ids[2]{}, firstHit = 0, since = 0;
    real_t yaw[2]{}, pitch[2]{};
    bool started = false, restoring = false, finished = false;
    unsigned frames = 0, attempts = 0;

    void restore() {
        if (!started) return;
        for (int i = 0; i < 2; ++i) {
            auto* actor = uidToEntity(ids[i]);
            if (actor && players[i] && actor == players[i]->entity) {
                actor->yaw = yaw[i];
                actor->pitch = pitch[i];
            }
        }
    }
    Result fail(const char* why) {
        restore();
        finished = true;
        error = why;
        return Result::Fail;
    }
};

} // namespace HostScenario
