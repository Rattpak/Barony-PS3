#pragma once

#include "src/main.hpp"
#include "src/game.hpp"
#include "src/collision.hpp"
#include "src/draw.hpp"
#include "src/player.hpp"
#include "src/entity.hpp"
#include "src/stat.hpp"
#include "src/shops.hpp"
#include <algorithm>
#include <cmath>
#include <vector>

namespace HostScenario {

// A scripted camera pose is a fixture, not evidence of walking the route.
// Only the player is repositioned. Entities, collision checks, UID buffers,
// controller prompts, Use, inrange and the gameplay effects are all live.
class ActionTest {
public:
    enum class Command { Wait, Press, Done, Fail };
    bool enabled = false;
    Uint32 target = 0, pixel = 0, resolved = 0, tooltip = 0;
    int level = 0, before = 0, after = 0;
    const char* error = nullptr;
    bool hold() const { return goal == Ladder; }

    template<typename Log>
    Command next(Log log) {
        if (loading || fadeout || fadealpha || loadnextlevel) return Command::Wait;
        if (intro || !players[0] || !players[0]->entity || !stats[0] ||
            stats[0]->HP <= 0 || multiplayer != SINGLE || splitscreen)
            return fail("action_interrupted");
        auto& player = *players[0];
        auto& actor = *player.entity;
        if (actor.ticks < TICKS_PER_SECOND / 2) return Command::Wait;
        if (state == Verify) {
            Entity* entity = uidToEntity(target);
            switch (goal) {
            case ItemPickup:
                after = inventoryCount();
                if (entity || after <= before) return awaitEffect("item_effect");
                log("action_item");
                reset(Door);
                break;
            case Door:
                after = entity ? entity->doorStatus : -1;
                if (after <= 0 || after == before) return awaitEffect("door_effect");
                log("action_door");
                reset(Shop);
                break;
            case Ladder:
                after = currentlevel;
                if (currentlevel == level) return awaitEffect("ladder_effect");
                if (secretlevel || currentlevel != level + 1) return fail("ladder_destination");
                log("action_ladder");
                reset(Shop);
                break;
            case Shop:
                after = int(player.shopGUI.bOpen && shopkeeper[0] == target);
                if (!after) return awaitEffect("shop_effect");
                log("action_npc");
                return Command::Done;
            }
        }
        if (gamePaused || !player.shootmode) return fail("action_focus");
        if (state == Find) {
            if (candidates.empty()) {
                collect(actor);
                if (goal == Shop && candidates.empty()) {
                    reset(Ladder);
                    collect(actor);
                }
            }
            if (!position(actor)) return fail("action_no_pose");
            state = Aim;
            return Command::Wait;
        }
        Entity* entity = uidToEntity(target);
        if (!entity || !eligible(*entity) || entityDist(&actor, entity) >= TOUCHRANGE) {
            state = Find;
            return Command::Wait;
        }
        auto& view = player.camera();
        tooltip = player.worldUI.uidForActiveTooltip;
        pixel = GO_GetPixelU32(view.winx + view.winw / 2, yres - view.winy - view.winh / 2, view);
        auto* hit = uidToEntity(pixel);
        resolved = hit ? hit->getUID() : 0;
        // A shopkeeper's limbs have their own UIDs. The normal monster
        // click path resolves the same parent entity via skill[2].
        if (hit && goal == Shop && hit != entity &&
            (hit->parent == target || Uint32(hit->skill[2]) == target)) resolved = target;
        printlog("[aim] goal=%d level=%d uid=%u pixel=%u resolved=%u tooltip=%u yaw=%.3f pitch=%.3f",
            int(goal), currentlevel, unsigned(target), unsigned(pixel), unsigned(resolved),
            unsigned(tooltip), double(view.ang), double(view.vang));
        if (resolved == target && tooltip == target) {
            before = goal == ItemPickup ? inventoryCount() : goal == Door ? entity->doorStatus :
                goal == Ladder ? currentlevel : int(player.shopGUI.bOpen);
            after = -1;
            log(goal == ItemPickup ? "uid_item" : goal == Door ? "uid_door" :
                goal == Ladder ? "uid_ladder" : "uid_npc");
            state = Verify;
            attempts = 0;
            return Command::Press;
        }
        // Small vertical offsets cover hollow ladders and asymmetric models.
        static constexpr double offsets[] = {-.06, .06, -.13, .13};
        if (attempts < 4 && (tooltip == target || resolved == target || attempts == 0)) {
            aim(actor, *entity, offsets[attempts++]);
        } else state = Find;
        return Command::Wait;
    }

private:
    enum Goal { ItemPickup, Door, Ladder, Shop };
    enum State { Find, Aim, Verify };
    Goal goal = ItemPickup;
    State state = Find;
    std::vector<Uint32> candidates;
    size_t index = 0;
    unsigned side = 0, attempts = 0;

    void reset(Goal next) {
        goal = next;
        state = Find;
        candidates.clear();
        index = side = attempts = 0;
    }
    Command fail(const char* reason) {
        error = reason;
        return Command::Fail;
    }
    Command awaitEffect(const char* reason) {
        if (++attempts > 12) return fail(reason);
        return Command::Wait;
    }
    static int inventoryCount() {
        int count = 0;
        for (node_t* n = stats[0]->inventory.first; n; n = n->next)
            if (n->element) count += static_cast<Item*>(n->element)->count;
        return count;
    }
    bool eligible(Entity& entity) const {
        if (entity.flags[INVISIBLE] || entity.flags[UNCLICKABLE] || !entity.getUID()) return false;
        switch (goal) {
        case ItemPickup: return entity.behavior == &actItem;
        case Door: return entity.behavior == &actDoor && !entity.doorLocked && entity.doorStatus == 0;
        case Ladder: return entity.behavior == &actLadder && !entity.skill[3];
        case Shop: return entity.behavior == &actMonster && entity.getStats() &&
            entity.getStats()->type == SHOPKEEPER;
        }
        return false;
    }
    void collect(Entity& actor) {
        level = currentlevel;
        for (node_t* n = map.entities->first; n; n = n->next) {
            auto* e = static_cast<Entity*>(n->element);
            if (e && eligible(*e) && uidToEntity(e->getUID()) == e) candidates.push_back(e->getUID());
        }
        std::stable_sort(candidates.begin(), candidates.end(), [&](Uint32 a, Uint32 b) {
            return entityDist(&actor, uidToEntity(a)) < entityDist(&actor, uidToEntity(b));
        });
        printlog("[aim] level=%d goal=%d candidates=%u", level, int(goal), unsigned(candidates.size()));
    }
    static void aim(Entity& actor, Entity& entity, double offset) {
        const double dx = entity.x - actor.x, dy = entity.y - actor.y;
        actor.yaw = std::atan2(dy, dx);
        if (actor.yaw < 0) actor.yaw += 2 * PI;
        actor.pitch = std::atan2(entity.z + .5 - players[0]->camera().z * .5,
            std::sqrt(dx * dx + dy * dy)) + offset;
    }
    bool position(Entity& actor) {
        static constexpr int adjacent[][2] = {
            {-1,0}, {1,0}, {0,-1}, {0,1}, {-1,-1}, {-1,1}, {1,-1}, {1,1}
        };
        while (index < candidates.size()) {
            target = candidates[index];
            auto* entity = uidToEntity(target);
            while (entity && eligible(*entity) && side < 8) {
                const auto& delta = adjacent[side++];
                bool swap = goal == Door && entity->doorDir;
                const int x = int(entity->x / 16) + delta[swap ? 1 : 0];
                const int y = int(entity->y / 16) + delta[swap ? 0 : 1];
                if (x < 1 || y < 1 || unsigned(x) >= map.width || unsigned(y) >= map.height ||
                    checkObstacle(x * 16 + 8, y * 16 + 8, &actor, nullptr)) continue;
                const double dx = x * 16 + 8 - entity->x, dy = y * 16 + 8 - entity->y;
                const double distance = std::sqrt(dx * dx + dy * dy);
                if (distance < 6 || distance >= (goal == Shop ? 31 : 24) || !actor.teleport(x, y)) continue;
                aim(actor, *entity, 0);
                attempts = 0;
                return true;
            }
            ++index;
            side = 0;
        }
        return false;
    }
};

} // namespace HostScenario
