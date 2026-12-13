#pragma once

#include "src/main.hpp"
#include "src/entity.hpp"
#include "src/game.hpp"
#include "src/player.hpp"
#include "src/stat.hpp"
#include "src/scores.hpp"
#include "platform/ps3/pad/controller.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>

namespace HostScenario {
// This controller exercises the real starting corridor. Navigation takes
// over for the switch, door and ladder. Each new character gets its own
// slot and the final menu selection loads the first autosave again.
class Soak {
public:
    enum class Command { Wait, Inventory, Pause, Walk, Fail };
    bool enabled = false, shortRun = false;
    unsigned cycle = 0;
    const char* error = nullptr;
    unsigned cycles() const { return shortRun ? 2 : 12; }
    bool resume() const { return enabled && cycle == cycles(); }
    bool configure(const std::string& name) {
        shortRun = name == "soaksmoke";
        enabled = shortRun || name == "soak";
        return enabled;
    }
    bool start(Uint32 hash) {
        static_assert(SAVE_GAMES_MAX >= 12);
        if (cycle >= cycles() || hash != 3999251325u || mapseed || savegameCurrentFileIndex != int(cycle))
            return false;
        state = Phase::Open;
        active = distance = largest = samples = legs = 0;
        nextSample = sampleInterval();
        return true;
    }
    bool checkSlot(Uint32 seed) const {
        const int slot = resume() ? 0 : int(cycle);
        if (savegameCurrentFileIndex != slot || !saveGameExists(true, slot)) return false;
        const auto saved = getSaveGameInfo(true, slot);
        return currentlevel == 1 && !secretlevel && saved.gamekey == seed && uniqueGameKey == seed &&
            saved.mapseed == mapseed && saved.dungeon_lvl == currentlevel && !saved.players.empty() &&
            stats[0] && saved.players[0].stats.HP == stats[0]->HP && stats[0]->HP > 0;
    }
    int fields(char* dest, int length) const {
        return snprintf(dest, length,
            " cy=%u slot=%d active=%u nm=%u legs=%u dist10=%u gap=%u shoot=%d",
            cycle, int(savegameCurrentFileIndex), unsigned(active), samples, legs,
            unsigned(distance * 10), largest, int(players[0] && players[0]->shootmode));
    }
    template<typename Log>
    Command update(barony::pad::Port& pad, Log log) {
        if (intro || loading || secretlevel || multiplayer != SINGLE || splitscreen ||
                currentlevel || loadnextlevel || !players[0] || !players[0]->entity ||
                !stats[0] || stats[0]->HP <= 0 || savegameCurrentFileIndex != int(cycle))
            return fail("soak_world");
        const bool shoot = players[0]->shootmode;
        switch (state) {
        case Phase::Open:
            if (gamePaused || !shoot) return fail("soak_initial_ui");
            state = Phase::Opened;
            return Command::Inventory;
        case Phase::Opened:
            if (gamePaused || shoot) return Command::Wait;
            log("soak_inventory");
            state = Phase::Closed;
            return Command::Inventory;
        case Phase::Closed:
            if (gamePaused || !shoot) return Command::Wait;
            log("soak_closed");
            state = Phase::Paused;
            return Command::Pause;
        case Phase::Paused:
            if (!gamePaused) return Command::Wait;
            log("soak_pause");
            state = Phase::Resume;
            return Command::Pause;
        case Phase::Resume:
            if (gamePaused || !shoot) return Command::Wait;
            log("soak_resume");
            state = Phase::Move;
            break;
        case Phase::Move:
            if (gamePaused || !shoot || fadealpha || fadeout) return fail("soak_interrupted");
            break;
        }
        auto& entity = *players[0]->entity;
        const double x = entity.x, y = entity.y;
        if (!std::isfinite(x + y + entity.yaw) || x < 75 || x > 101 || y < 122 || y > 205)
            return fail("soak_corridor");
        const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        if (samples) {
            const auto elapsed = now - previous;
            if (elapsed < 0 || elapsed > 2000) return fail("soak_stall");
            if (ticks == previousTick) return Command::Wait;
            largest = std::max(largest, unsigned(elapsed));
            const double moved = length(x - previousX, y - previousY);
            if (moved > 2. * (ticks - previousTick) + 1.) return fail("soak_jump");
            // Credit only observed, tick-driven movement. Do not count
            // stationary input, menus, loading or long frame gaps.
            if (moved >= .01 && elapsed <= 250) {
                active += unsigned(elapsed);
                distance += moved;
            }
            if (now - lastLeg > 10000) return fail("soak_blocked");
        } else {
            lastLeg = now;
        }
        previous = now;
        previousTick = ticks;
        previousX = x;
        previousY = y;
        ++samples;
        const auto target = [&] { return legs % 2 ? 139. : 185.; };
        if (length(88. - x, target() - y) < 4.) {
            ++legs;
            lastLeg = now;
        }
        if (active >= nextSample) {
            log("soak_sample");
            nextSample += sampleInterval();
        }
        if (active >= (shortRun ? 15000u : 300000u)) {
            if (!neutral(pad)) return fail("soak_release");
            log("soak_ready");
            return Command::Walk;
        }
        // Steer toward alternating corridor endpoints in world space
        // through both analog sticks. Allow for the character's inertia.
        const double dx = 88. - x - entity.vel_x * 2.;
        const double dy = target() - y - entity.vel_y * 2.;
        const double dir = std::atan2(dy, dx) - entity.yaw;
        const double angle = std::atan2(std::sin(dir), std::cos(dir));
        const double yaw = std::abs(angle) < .04 ? 0. :
            (angle < 0 ? -1. : 1.) * std::min(1., .38 + std::abs(angle) * 1.6);
        auto axis = [](double value) { return Uint16((value + 1.) * 127.5 + .5); };
        Uint16 words[8]{0,0,0,0,axis(yaw),128,axis(std::sin(dir)),axis(-std::cos(dir))};
        if (!pad.submit(barony::pad::decode(words, 8, false))) return fail("soak_input");
        SDL_JoystickUpdate();
        return Command::Wait;
    }
private:
    enum class Phase { Open, Opened, Closed, Paused, Resume, Move };
    Phase state = Phase::Open;
    std::int64_t previous = 0, lastLeg = 0;
    Uint32 previousTick = 0;
    unsigned active = 0, nextSample = 0, samples = 0, legs = 0, largest = 0;
    double distance = 0, previousX = 0, previousY = 0;
    static double length(double x, double y) { return std::sqrt(x * x + y * y); }
    unsigned sampleInterval() const { return shortRun ? 5000 : 30000; }
    Command fail(const char* reason) { error = reason; return Command::Fail; }
    bool neutral(barony::pad::Port& pad) {
        Uint16 words[8]{0,0,0,0,128,128,128,128};
        const bool ok = pad.submit(barony::pad::decode(words, 8, false));
        SDL_JoystickUpdate();
        return ok;
    }
};
} // namespace HostScenario
