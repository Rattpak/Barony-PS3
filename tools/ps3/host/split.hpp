#pragma once

#include "src/main.hpp"
#include "src/player.hpp"
#include "src/entity.hpp"
#include "src/stat.hpp"
#include "src/input.hpp"
#include "platform/ps3/pad/controller.hpp"

namespace HostScenario {

// Platform-independent split-screen checks. The driver supplies the first
// virtual device, waits between actions, and archives its own frame evidence.
class SplitTest {
public:
    bool enabled = false;
    barony::pad::Port second;
    enum class Action { Wait, MoveOne, MoveTwo, InventoryTwo, CrossOne, CrossTwo, Done, Fail };
    const char* error = nullptr;

    static bool owns(int player, const barony::pad::Port& device) {
        if (!device.connected() || !inputs.hasController(player)) return false;
        auto* controller = inputs.getController(player);
        return controller && device.matches(controller->getControllerDevice());
    }

    bool pair(const barony::pad::Port& first) const {
        return owns(0, first) && owns(1, second) &&
            inputs.getControllerID(0) != inputs.getControllerID(1) &&
            !inputs.hasController(2) && !inputs.hasController(3);
    }

    bool world(const barony::pad::Port& first) const {
        if (!pair(first) || multiplayer != SINGLE || !splitscreen ||
            !client_disconnected[2] || !client_disconnected[3]) return false;
        for (int p = 0; p < 2; ++p) {
            if (client_disconnected[p] || !players[p] || !players[p]->bSplitscreen ||
                !players[p]->entity || !stats[p] || stats[p]->HP <= 0) return false;
            const auto& c = players[p]->camera();
            if (c.winx < 0 || c.winy < 0 || c.winw <= 0 || c.winh <= 0 ||
                c.winx + c.winw > xres || c.winy + c.winh > yres) return false;
        }
        if (players[0]->entity == players[1]->entity || stats[0] == stats[1]) return false;
        const auto& a = players[0]->camera();
        const auto& b = players[1]->camera();
        return a.winx + a.winw <= b.winx || b.winx + b.winw <= a.winx ||
            a.winy + a.winh <= b.winy || b.winy + b.winh <= a.winy;
    }

    // Verify the game's binding while the stick is held. A second character
    // may still coast or collide, so position alone cannot show input isolation.
    void sample() {
        // A high refresh rate can render again before the simulation has
        // consumed the new stick report. Sample only processed ticks.
        if (stage != Stage::Moved || ticks == started) return;
        if (Input::inputs[moving].binary("Move Forward")) movementSeen = true;
        if (Input::inputs[1 - moving].binary("Move Forward")) otherMoved = true;
    }

    template<typename Log>
    Action next(barony::pad::Port& first, Log log) {
        auto& disconnected = unplugged ? second : first;
        auto& remaining = unplugged ? first : second;
        switch (stage) {
        case Stage::Begin:
            if (!world(first)) return fail("split_world");
            log("split_view");
            return startMove(0);
        case Stage::Moved: {
            if (!world(first)) return fail("split_move_assignment");
            const auto* entity = players[moving]->entity;
            if (!movementSeen || otherMoved) return fail("split_stick_binding");
            if (entity->x == x && entity->y == y) return fail("split_no_movement");
            stage = Stage::Neutral;
            started = ticks;
            return Action::Wait;
        }
        case Stage::Neutral: {
            if (!world(first)) return fail("split_neutral_assignment");
            if (ticks - started < 2) return Action::Wait;
            // Each player must release its binding before the next action.
            // Inertia may still move the actor.
            if (Input::inputs[0].binary("Move Forward") || Input::inputs[1].binary("Move Forward"))
                return fail("split_stick_release");
            log(moving ? "p2_moved" : "p1_moved");
            if (!moving) return startMove(1);
            stage = Stage::Inventory;
            return Action::InventoryTwo;
        }
        case Stage::Inventory:
            if (!world(first) || !players[0]->shootmode || gamePaused) return fail("split_ui_leak");
            if (players[1]->shootmode) return Action::Wait;
            log(retested ? "p2_inventory_reopened" : "p2_inventory");
            stage = Stage::Presented;
            return Action::Wait; // the DEX capture runs on the following frame
        case Stage::Presented:
            stage = Stage::Close;
            return Action::InventoryTwo;
        case Stage::Close:
            if (!world(first) || !players[0]->shootmode || gamePaused) return fail("split_ui_close");
            if (!players[1]->shootmode) return Action::Wait;
            if (retested) return Action::Done;
            return remove(first, 1);
        case Stage::Removed:
            if (!owns(1 - unplugged, remaining) ||
                inputs.getControllerID(1 - unplugged) != retained) return fail("split_lost_other");
            if (inputs.hasController(unplugged) || !gamePaused) return Action::Wait;
            log(unplugged ? "p2_disconnect" : "p1_disconnect");
            if (!disconnected.attach()) return fail("split_attach");
            stage = Stage::Reconnect;
            return Action::Wait;
        case Stage::Reconnect:
            stage = Stage::Reclaim;
            return unplugged ? Action::CrossTwo : Action::CrossOne;
        case Stage::Reclaim:
            if (inputs.getControllerID(1 - unplugged) != retained ||
                !owns(1 - unplugged, remaining)) return fail("split_reassigned_other");
            if (gamePaused || !inputs.hasController(unplugged)) return Action::Wait;
            if (!world(first)) return fail("split_reconnect_world");
            log(unplugged ? "p2_reconnect" : "p1_reconnect");
            if (unplugged) return remove(first, 0);
            retested = true;
            stage = Stage::Inventory;
            return Action::InventoryTwo;
        }
        return fail("split_stage");
    }

private:
    enum class Stage { Begin, Moved, Neutral, Inventory, Presented, Close, Removed, Reconnect, Reclaim };
    Stage stage = Stage::Begin;
    Uint32 started = 0;
    int moving = 0, unplugged = 1, retained = -1;
    bool movementSeen = false, otherMoved = false, retested = false;
    double x = 0, y = 0;

    Action startMove(int player) {
        moving = player;
        started = ticks;
        movementSeen = otherMoved = false;
        x = players[player]->entity->x;
        y = players[player]->entity->y;
        stage = Stage::Moved;
        return player ? Action::MoveTwo : Action::MoveOne;
    }
    Action remove(barony::pad::Port& first, int player) {
        unplugged = player;
        retained = inputs.getControllerID(1 - player);
        (player ? second : first).detach();
        stage = Stage::Removed;
        return Action::Wait;
    }
    Action fail(const char* reason) {
        error = reason;
        return Action::Fail;
    }
};

} // namespace HostScenario
