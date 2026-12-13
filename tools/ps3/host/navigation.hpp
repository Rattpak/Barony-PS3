#pragma once

#include "src/main.hpp"
#include "src/entity.hpp"
#include "src/game.hpp"
#include "src/player.hpp"
#include "src/stat.hpp"
#include "platform/ps3/pad/controller.hpp"
#include "expedition.hpp"
#include "pack.hpp"
#include "battle.hpp"
#ifndef BARONY_PS3_DEBUG_PROFILE
#include "boss.hpp"
#endif
#include <algorithm>
#include <cmath>
#include <functional>
#include <queue>
#include <utility>
#include <vector>

namespace HostScenario {

// Read the loaded level and drive an ordinary virtual DS3. The planner
// knows the full map, including tiles the character has not seen yet.
class Navigation {
public:
    enum class Result { Running, Complete, Failed };
    bool enabled = false;
    Expedition expedition;
    PackTest pack;
    BattlePractice battle;
#ifndef BARONY_PS3_DEBUG_PROFILE
    HerxEncounter boss;
#endif
    bool earlyAllies = false;
    unsigned interval = 1, destination = 3;
    const char* error = nullptr;
    Uint32 target = 0, prompt = 0;
    unsigned descents = 0, replans = 0, doors = 0, samples = 0;
    double distance = 0, turns = 0, largestStep = 0;
    int first = 1, origin = -1;

    template<typename Log>
    Result update(barony::pad::Port& pad, Log log) {
#ifndef BARONY_PS3_DEBUG_PROFILE
        if (boss.enabled && origin == 20 && stage == Stage::Climb && MainMenu::isCutsceneActive()) {
            if (!boss.story) {
                boss.story = true;
                log("boss_story");
            }
            return input(pad);
        }
#endif
        if (samples && ticks - sampled < interval) return Result::Running;
        sampled = ticks;
        if (loading || loadnextlevel || fadeout || fadealpha) return input(pad);
        bool forbidden = secretlevel, changed = origin != currentlevel;
        bool arrived = currentlevel == origin + 1;
        if (expedition.extended()) {
            forbidden = secretlevel && !expedition.detour;
            changed |= secretlevel != expedition.fromSecret;
            arrived = expedition.arrived(origin);
#ifndef BARONY_PS3_DEBUG_PROFILE
            if (boss.enabled && origin == 20)
                arrived = boss.fallen && boss.story && !secretlevel && currentlevel == 25;
#endif
        }
        if (intro || multiplayer != SINGLE || splitscreen || gamePaused || forbidden ||
            !players[0] || !players[0]->entity || !stats[0] || stats[0]->HP <= 0)
            return fail("walk_interrupted");
        auto& player = *players[0];
        const auto& actor = *player.entity;
        if (!player.shootmode && !pack.active()) return fail("walk_ui");
        if (actor.ticks < 15) return input(pad);
        if (changed) {
            if (origin < 0 && (currentlevel != first || secretlevel)) return fail("walk_wrong_start");
            if (origin >= 0) {
                if (stage != Stage::Climb || !arrived)
                    return fail("walk_wrong_level");
                ++descents;
                log("walk_floor");
                if (!secretlevel && unsigned(currentlevel) == destination) return Result::Complete;
            }
            expedition.fromSecret = secretlevel;
            expedition.portal = false;
            origin = currentlevel;
            start = progressed = ticks;
            initialPlans = replans;
            previousX = actor.x;
            previousY = actor.y;
            previousYaw = actor.yaw;
            target = prompt = opponent = 0;
            avoid.assign(map.width * map.height, 0);
            stage = Stage::Plan;
            log("walk_start");
        }
        ++samples;
        const double delta = length(actor.x - previousX, actor.y - previousY);
        distance += delta;
        largestStep = std::max(largestStep, delta);
        turns += std::abs(angle(actor.yaw - previousYaw));
        previousX = actor.x;
        previousY = actor.y;
        previousYaw = actor.yaw;
        unsigned budget = 50;
        // A secret exit may need multiple distant levers before it opens.
        if (expedition.detour && (expedition.detour == currentlevel || secretlevel)) budget = 120;
        if (battle.enabled && currentlevel < 16) {
            budget = 75;
            battle.observe(log);
        }
#ifndef BARONY_PS3_DEBUG_PROFILE
        if (boss.enabled && currentlevel == 20) {
            budget = 210;
            const bool previous = boss.fallen;
            boss.observe(log);
            if (previous != boss.fallen) stage = Stage::Plan;
            if (boss.fallen && stage == Stage::Plan) {
                bool ready = false;
                for (auto* n = map.entities->first; n; n = n->next) {
                    auto* e = static_cast<Entity*>(n->element);
                    if (e && boss.exiting(*e)) ready = true;
                }
                if (!ready && ticks - start < budget * TICKS_PER_SECOND) return input(pad);
            }
        }
#endif
        if (ticks - start > budget * TICKS_PER_SECOND || replans - initialPlans > 15)
            return fail("walk_timeout");
        if (stage == Stage::Climb || stage == Stage::Open || stage == Stage::Switch) {
            const bool climb = stage == Stage::Climb;
            if (ticks - pressed < unsigned(climb ? TICKS_PER_SECOND / 2 : 3))
                return input(pad, 0, 0, 0, 0, true);
            if (climb) {
                if (ticks - pressed > 4 * TICKS_PER_SECOND) return fail("walk_ladder_failed");
                // A tooltip can survive a blocked selection at a corner.
                // Retry only that same exit, with a neutral sample between
                // taps, while its interaction prompt is still active.
                if (destination > 16 && player.worldUI.uidForActiveTooltip == target &&
                    (ticks - pressed) % TICKS_PER_SECOND < 8) {
                    return input(pad, 0, 0, 0, 0, true);
                }
                return input(pad);
            }
            const auto* entity = uidToEntity(target);
            if (stage == Stage::Switch) {
                // Leave enough time for the gate's normal lift animation.
                if (ticks - pressed < TICKS_PER_SECOND) return input(pad);
                if (!entity || entity->behavior != &actSwitch || !entity->skill[0])
                    return fail("walk_switch_failed");
                log("walk_powered");
                target = 0;
                stage = Stage::Plan;
            } else if (entity && entity->doorStatus) {
                ++doors;
                log("walk_open");
                stage = Stage::Follow;
                progressed = ticks;
                target = 0;
            } else if (ticks - pressed > TICKS_PER_SECOND) {
                retry();
            }
            return input(pad);
        }
        if (pack.update(player, log)) {
            if (pack.error) return fail(pack.error);
            progressed = ticks;
            return input(pad, 0, 0, 0, 0, false, false, pack.face, pack.menu);
        }
        if (expedition.extended() && client_classes[0] != CLASS_BARBARIAN && expedition.update(player, earlyAllies || (destination > 16 && (pack.enabled || expedition.detour)))) {
            if (expedition.error) return fail(expedition.error);
            progressed = ticks;
            return input(pad, 0, 0, 0, 0, false, false, expedition.button);
        }
        if (const auto* enemy = battle.target(actor, destination == 3)) {
            const auto ex = enemy->x - actor.x, ey = enemy->y - actor.y;
            const auto range = length(ex, ey);
            const auto error = angle(std::atan2(ey, ex) - actor.yaw);
            const auto* hud = player.hud.weapon;
            const auto charge = hud ? hud->skill[3] : 0;
            const bool release = std::abs(error) < .15 && range < 25 &&
                charge >= Stat::getMaxAttackCharge(stats[0]);
            if (release && ticks - battle.lastRelease > 6) battle.opening(*enemy);
            if (stats[0]->shield && !charge && (!battle.blocked || enemy->monsterAttack >= MONSTER_POSE_MELEE_WINDUP1) &&
                ticks - battle.started < 18) {
                ++battle.guards;
                ++expedition.guardReports;
                if (!battle.blocked && stats[0]->defending) {
                    battle.blocked = enemy->getUID();
                    log("battle_guard");
                }
                progressed = ticks;
                return input(pad, 0., 0., steer(error), steer(-actor.pitch), false, false, Expedition::L2);
            }
            const auto future = length(ex + 5*(enemy->vel_x - actor.vel_x),
                                       ey + 5*(enemy->vel_y - actor.vel_y));
            auto forward = std::abs(error) > .65 ? 0. : future > 24 ? 1. : future < 22 ? -1. : 0.;
            if (!BattlePractice::safe(actor, forward, 0.)) forward = 0.;
            progressed = ticks;
            return input(pad, forward, 0., steer(2*error), steer(-actor.pitch), false, !release);
        }
#ifndef BARONY_PS3_DEBUG_PROFILE
        if (boss.enabled && currentlevel == 20 && boss.uid && !boss.fallen) {
            const auto* e = uidToEntity(boss.uid);
            if (e) {
                const double ex = e->x - actor.x, ey = e->y - actor.y;
                const double range = length(ex, ey);
                if (range < 94 && Expedition::visible(actor, *e, range)) {
                    const auto error = angle(std::atan2(ey + 2*(e->vel_y - actor.vel_y),
                                                        ex + 2*(e->vel_x - actor.vel_x)) - actor.yaw);
                    const auto aim = angle(std::atan2(ey, ex) - actor.yaw);
                    const auto* hud = player.hud.weapon;
                    const int charge = hud ? int(hud->skill[3]) : 0;
                    bool hold = true;
                    if (std::abs(aim) < .14 && charge >= Stat::getMaxAttackCharge(stats[0]) && range < 26) {
                        hold = false;
                        if (ticks - boss.lastRelease > 6) {
                            ++boss.releases;
                            boss.lastRelease = ticks;
                            printlog("[encounter] tick=%u R2=%u hp=%d player=%d range=%.1f",
                                     unsigned(ticks),boss.releases,boss.previous,stats[0]->HP,range);
                        }
                    }
                    if ((ticks - start) % 10 == 0)
                        printlog("[encounter] tick=%u player=%d pos=%.1f,%.1f range=%.1f yaw=%.2f charge=%d/%d state=%d attack=%d",
                            unsigned(ticks), stats[0]->HP, actor.x, actor.y, range, error, charge,
                            Stat::getMaxAttackCharge(stats[0]), e->monsterState, e->monsterAttack);
                    progressed = ticks;
                    // Aim ahead while holding the edge of ordinary strike range.
                    // Retreat earlier as a moving target closes the gap.
                    const auto future = length(ex + 5*(e->vel_x - actor.vel_x),
                                               ey + 5*(e->vel_y - actor.vel_y));
                    const bool striking = charge >= Stat::getMaxAttackCharge(stats[0]) - 5;
                    const auto band = striking ? 25. : 31.;
                    auto forward = std::abs(error) > .65 ? 0. : future > band+5 ? 1. :
                        future > band+1 ? .55 : future < band ? -1. : 0.;
                    double side = range < 39 ? boss.sidestep : 0.;
                    if (!BattlePractice::safe(actor, forward, side)) {
                        if (side && BattlePractice::safe(actor, forward, -side)) side = boss.sidestep = -side;
                        else side = 0.;
                    }
                    if (!BattlePractice::safe(actor, forward, side)) forward = 0.;
                    return input(pad, forward, side, steer(3*error), steer(-actor.pitch), false, hold);
                }
            }
        }
#endif
        if (stage == Stage::Backoff) {
            if (ticks - progressed < 14) return input(pad, -1);
            stage = Stage::Plan;
        }
        // Moving actors can occupy a corridor long after the initial plan.
        // Reconsider it a few times on long floors without thrashing.
        if (expedition.extended() && currentlevel >= 11 && stage == Stage::Follow &&
            ticks - planned > 180 && route.size() - at > 5 && replans - initialPlans < 8)
            stage = Stage::Plan;
        if (stage == Stage::Plan) {
            planned = ticks;
            ++replans;
            progressed = ticks;
            if (!plan(actor)) {
                stage = Stage::Backoff;
                return input(pad);
            }
            stage = Stage::Follow;
        }
        const auto* objective = uidToEntity(goalUid);
        if (!objective || (objective->behavior != &actSwitch && !objectiveEntity(*objective)))
            return fail("walk_missing_exit");
        while (at + 1 < route.size() && !closedDoor(route[at]) &&
               length(actor.x - cx(route[at]), actor.y - cy(route[at])) < 4.5) {
            ++at;
            progressed = ticks;
        }
        const int tile = route[at];
        const Entity* use = at + 1 == route.size() &&
            (exitEntity(*objective) || objective->behavior == &actSwitch) ? objective : closedDoor(tile);
        double reach = 22;
        if (expedition.extended() && exitEntity(*objective) && !use &&
            length(actor.x - objective->x, actor.y - objective->y) < TOUCHRANGE - 1 &&
            player.worldUI.uidForActiveTooltip == objective->getUID() &&
            (destination <= 16 || (!earlyAllies && !pack.enabled && !expedition.detour) || std::min(std::abs(actor.x - objective->x),
                                           std::abs(actor.y - objective->y)) < 7)) {
            use = objective;
            if (destination <= 16 || (!earlyAllies && !pack.enabled && !expedition.detour)) reach = TOUCHRANGE - 1;
        }
        const double dx = (use ? use->x : cx(tile)) - actor.x;
        const double dy = (use ? use->y : cy(tile)) - actor.y;
        const double dist = length(dx, dy);
        const double yaw = angle(std::atan2(dy, dx) - actor.yaw);
        const bool aim = use && dist < reach;
        const double pitch = (aim ? std::atan2(use->z + .5 - player.camera().z * .5,
                                               std::max(6., dist)) : 0.) - actor.pitch;
#ifndef BARONY_PS3_DEBUG_PROFILE
        if ((ticks - start) % 25 == 0) {
            printlog("[walk] tick=%u hp=%d at=%d/%d pos=%.1f,%.1f yaw=%.2f pitch=%.2f to=%d,%d dyaw=%.2f dpitch=%.2f uid=%u prompt=%u",
                unsigned(ticks), stats[0]->HP, int(at), int(route.size()), double(actor.x), double(actor.y),
                double(actor.yaw), double(actor.pitch), cx(tile), cy(tile), yaw, pitch,
                unsigned(use ? use->getUID() : 0), unsigned(player.worldUI.uidForActiveTooltip));
        }
#endif
        if (expedition.extended() && use && Expedition::obstacleHealth(*use) > 0 && dist < STRIKERANGE) {
            const auto* hud = player.hud.weapon;
            const auto charge = hud ? hud->skill[3] : 0;
            const bool hold = charge < Stat::getMaxAttackCharge(stats[0]) || std::abs(yaw) > .15 || dist > 19;
            if (!hold) printlog("[expedition] obstruction uid=%u hp=%d dist=%.1f", unsigned(use->getUID()),
                                 Expedition::obstacleHealth(*use), dist);
            if (ticks - progressed > 9 * TICKS_PER_SECOND) {
                retry();
                return input(pad);
            }
            return input(pad, dist > 19 ? .7 : dist < 12 ? -.6 : 0, 0, steer(yaw), steer(-actor.pitch), false, hold);
        }
        if (aim && std::abs(yaw) < .35 && player.worldUI.uidForActiveTooltip == use->getUID()) {
            target = use->getUID();
            prompt = player.worldUI.uidForActiveTooltip;
            pressed = ticks;
            stage = exitEntity(*use) ? Stage::Climb :
                use->behavior == &actSwitch ? Stage::Switch : Stage::Open;
            const char* exitLabel = "walk_ladder";
            if (stage == Stage::Climb && use->behavior != &actLadder) {
                expedition.portal = true;
                exitLabel = "walk_portal";
            }
            log(stage == Stage::Climb ? exitLabel :
                stage == Stage::Switch ? "walk_switch" : "walk_door");
            return input(pad, 0, 0, 0, 0, true);
        }
        bool prepare = false;
        bool defend = first != 1 && !aim;
        if (expedition.extended() && stats[0]->getEffectActive(EFF_INVISIBLE)) defend = false;
        if (defend && expedition.extended() && client_classes[0] == CLASS_WIZARD &&
            player.magic.selectedSpell() && player.magic.selectedSpell()->ID == SPELL_FIREBALL &&
            stats[0]->MP >= 7) {
            if (const auto* threat = expedition.threat(actor)) {
                const auto ex = threat->x - actor.x, ey = threat->y - actor.y;
                const double range = length(ex, ey);
                const auto error = angle(std::atan2(ey, ex) - actor.yaw);
                const auto elevation = std::atan2(threat->z - player.camera().z * .5, std::max(10., range));
                progressed = ticks;
                return input(pad, range < 50 && std::abs(error) < .6 ? -.85 : 0, 0,
                    steer(error), steer(elevation - actor.pitch), false, false,
                    expedition.cast(error) ? Expedition::L1 : 0);
            }
        }
        // Keep moving toward the exit under cover while summoned allies
        // engage a nearby attacker. The ordinary L2 action slows the player
        // and can fail when the shield is damaged or another action is busy.
        bool guard = false;
        if (defend && expedition.extended() && currentlevel >= 16 &&
            client_classes[0] == CLASS_CLERIC && stats[0]->shield) {
            if (const auto* threat = expedition.threat(actor))
                guard = threat->monsterAttack && length(threat->x - actor.x, threat->y - actor.y) < 36;
        }
        if (defend && !guard) {
            // A creature closing the corridor can pin the character. React
            // only to one already targeting this player. R2 is ordinary
            // player input, so range, cooldown and damage remain live.
            if (const auto* enemy = blocker(actor)) {
                const double ex = enemy->x - actor.x, ey = enemy->y - actor.y;
                const double range = length(ex, ey);
                const double facing = angle(std::atan2(ey, ex) - actor.yaw);
                prepare = true;
                if (range <= STRIKERANGE) {
                    const auto* hud = player.hud.weapon;
                    const int charge = hud ? int(hud->skill[3]) : 0;
                    const bool hold = charge < Stat::getMaxAttackCharge(stats[0]) ||
                                      std::abs(facing) > .18 || range > 20;
                    if (!hold) {
                        const auto* status = enemy->getStats();
                        printlog("[walk] tick=%u R2 released uid=%u hp=%d charge=%d",
                            unsigned(ticks), unsigned(opponent), status ? status->HP : -1, charge);
                    }
                    progressed = ticks;
                    return input(pad, range < 13 ? -.85 : range > 20 ? .55 : 0, 0,
                                 steer(facing), steer(-actor.pitch), false, hold);
                }
            }
        }
        if (ticks - progressed > 2 * TICKS_PER_SECOND ||
            (!aim && ticks - progressed > 24 && std::abs(yaw) < .5 && delta < .15)) {
            retry();
            return input(pad);
        }
        double forward = 0, strafe = 0;
        if (!aim || dist > 18) {
            // Account for a few ticks of coasting when lining up corners.
            const double x = dx - actor.vel_x * 2.5, y = dy - actor.vel_y * 2.5;
            const double dir = angle(std::atan2(y, x) - actor.yaw);
            if (std::abs(dir) < 1.1) {
                forward = std::cos(dir);
                strafe = std::sin(dir);
            }
        } else if (dist < 11) forward = -1;
        if (guard) ++expedition.guardReports;
        return input(pad, forward, strafe, steer(yaw), steer(pitch), false, prepare,
                     guard ? Expedition::L2 : 0);
    }

private:
    enum class Stage { Plan, Follow, Open, Climb, Switch, Backoff };
    Stage stage = Stage::Plan;
    unsigned initialPlans = 0;
    Uint32 opponent = 0, engaged = 0;
    Uint32 start = 0, pressed = 0, progressed = 0, sampled = 0, goalUid = 0, planned = 0;
    double previousX = 0, previousY = 0, previousYaw = 0;
    std::vector<int> route, avoid;
    std::vector<Uint32> doorIds;
    size_t at = 0;

    static double length(double x, double y) { return std::sqrt(x*x + y*y); }
    static double angle(double a) {
        while (a > PI) a -= 2 * PI;
        while (a < -PI) a += 2 * PI;
        return a;
    }
    static int cx(int tile) { return int(tile / map.height) * 16 + 8; }
    static int cy(int tile) { return int(tile % map.height) * 16 + 8; }
    static int cell(const Entity& e) { return int(e.x / 16) * int(map.height) + int(e.y / 16); }
    static double steer(double error) {
        if (std::abs(error) < .035) return 0;
        return (error < 0 ? -1. : 1.) * std::min(1., .38 + 1.6 * std::abs(error));
    }
    Result fail(const char* reason) {
        error = reason;
        return Result::Failed;
    }
    Result input(barony::pad::Port& port, double forward = 0, double strafe = 0,
                 double turn = 0, double pitch = 0, bool cross = false, bool attack = false,
                 Uint16 hotbar = 0, Uint16 menu = 0) {
        // Confusion reverses the left stick and horizontal gaze. With
        // smoothing enabled the vertical gaze also reverses. Compensate at
        // the pad, leaving the spell, its effects and duration untouched.
        if (expedition.extended() && stats[0] && stats[0]->getEffectActive(EFF_CONFUSED) &&
            (forward || strafe || turn || pitch)) {
            ++expedition.reversedReports;
            forward = -forward;
            strafe = -strafe;
            turn = -turn;
            if (playerSettings[0].smoothmouse) pitch = -pitch;
        }
        auto axis = [](double v) { return Uint16((v + 1.) * 127.5 + .5); };
        Uint16 words[8]{0, 0, menu, Uint16(cross ? 64 : attack ? 2 : hotbar), axis(turn), axis(pitch),
                        axis(strafe), axis(-forward)};
        if (!port.submit(barony::pad::decode(words, 8, false))) return fail("walk_pad");
        SDL_JoystickUpdate();
        return Result::Running;
    }
    const Entity* blocker(const Entity& actor) {
        const Entity* closest = nullptr;
        double best = 2 * STRIKERANGE;
        for (auto* node = map.creatures ? map.creatures->first : nullptr; node; node = node->next) {
            const auto* e = static_cast<Entity*>(node->element);
            if (!e || e->behavior != &actMonster || Uint32(e->monsterTarget) != actor.getUID() ||
                e->flags[PASSABLE] || e->flags[INVISIBLE]) continue;
            const double dx = e->x - actor.x, dy = e->y - actor.y;
            const double dist = length(dx, dy);
            if (dist >= best || std::abs(angle(std::atan2(dy, dx) - actor.yaw)) > 1.1) continue;
            closest = e;
            best = dist;
        }
        const Uint32 id = closest ? closest->getUID() : 0;
        if (opponent != id) {
            printlog("[walk] tick=%u encounter=%u previous=%u hp=%d", unsigned(ticks),
                     unsigned(id), unsigned(opponent), stats[0]->HP);
            opponent = id;
            engaged = ticks;
        }
        return ticks - engaged < 3 * TICKS_PER_SECOND ? closest : nullptr;
    }
    bool objectiveEntity(const Entity& e) const {
#ifndef BARONY_PS3_DEBUG_PROFILE
        if (boss.enabled && currentlevel == 20) return boss.objective(e) || boss.exiting(e);
#endif
        return exitEntity(e);
    }
    bool exitEntity(const Entity& e) const {
#ifndef BARONY_PS3_DEBUG_PROFILE
        if (boss.enabled && currentlevel == 20) return boss.exiting(e);
#endif
        if (expedition.extended()) return expedition.eligible(e);
        return e.behavior == &actLadder && !e.skill[3];
    }
    const Entity* closedDoor(int tile) const {
        const auto* door = doorIds[tile] ? uidToEntity(doorIds[tile]) : nullptr;
        if (door && expedition.extended() && door->behavior != &actDoor && door->behavior != &actIronDoor)
            return Expedition::obstacleHealth(*door) > 0 && !door->flags[PASSABLE] ? door : nullptr;
        return door && !door->doorStatus ? door : nullptr;
    }
    void retry() {
        avoid[route[at]] += 100;
        if (at + 1 < route.size()) avoid[route[at + 1]] += 25;
        printlog("[walk] blocked at %d,%d", cx(route[at]), cy(route[at]));
        progressed = ticks;
        stage = Stage::Backoff;
    }
    bool plan(const Entity& actor) {
        const int count = int(map.width * map.height);
        std::vector<int> cost(count, 1), parent(count, -1), best(count, 1000000);
        doorIds.assign(count, 0);
        int end = -1;
        std::vector<const Entity*> switches;
        for (int i = 0; i < count; ++i) {
            const int floor = map.tiles[i * MAPLAYERS];
            if (!floor || map.tiles[i * MAPLAYERS + OBSTACLELAYER] || lavatiles[floor]) cost[i] = 0;
            else if (swimmingtiles[floor]) cost[i] = 6;
        }
        for (auto* n = map.entities->first; n; n = n->next) {
            const auto* e = static_cast<Entity*>(n->element);
            if (!e || e == &actor || e->x < 0 || e->y < 0 ||
                e->x >= 16 * map.width || e->y >= 16 * map.height) continue;
            const int i = cell(*e);
            // The longer route can afford a wide detour around hazardous
            // tiles, even if that means clearing a breakable obstruction.
            if (expedition.extended() && cost[i]) {
                if (e->behavior == &actBoulderTrapHole || e->behavior == &actBoulder ||
                    e->behavior == &actSpearTrap || e->behavior == &actMagicTrapCeiling)
                    cost[i] += 1000;
                else if (e->behavior == &actTrap || e->behavior == &actTrapPermanent)
                    cost[i] += 150;
            }
            if (objectiveEntity(*e)) {
                end = i;
                goalUid = e->getUID();
            } else if (e->behavior == &actSwitch && !e->skill[0] && !e->flags[INVISIBLE]) {
                switches.push_back(e);
            } else if (expedition.extended() && !e->flags[PASSABLE] && cost[i] &&
                       Expedition::obstacleHealth(*e) > 0) {
                doorIds[i] = e->getUID();
                cost[i] += 100 + Expedition::obstacleHealth(*e);
            } else if ((e->behavior == &actDoor || e->behavior == &actIronDoor) && !e->doorStatus) {
                doorIds[i] = e->getUID();
                if (e->doorLocked) cost[i] = 0;
                else if (cost[i]) cost[i] += 2;
            } else if (!e->flags[PASSABLE] && e->behavior != &actDoorFrame &&
                       e->behavior != &actDoor && e->behavior != &actIronDoor) {
                if (e->behavior == &actMonster) {
                    // Leave space to pass while a moving creature closes in.
                    for (int dx = -2; dx <= 2; ++dx) for (int dy = -2; dy <= 2; ++dy) {
                        const int j = i + dx * int(map.height) + dy;
                        if (j < 0 || j >= count || !cost[j] || std::abs(cy(i) - cy(j)) > 32) continue;
                        if (expedition.extended() && currentlevel >= 11 && e->monsterAllyIndex < 0) {
                            cost[j] += i == j ? 110 : std::abs(dx) + std::abs(dy) <= 1 ? 25 : 5;
                            continue;
                        }
                        cost[j] += i == j ? 30 : std::abs(dx) + std::abs(dy) <= 1 ? 6 : 2;
                    }
                } else if (std::abs(cx(i) - e->x) < e->sizex + actor.sizex &&
                           std::abs(cy(i) - e->y) < e->sizey + actor.sizey) cost[i] = 0;
            }
        }
        const int begin = cell(actor);
        if (end < 0 || begin < 0 || begin >= count) return false;
        cost[end] = 1;
        using Entry = std::pair<int, int>;
        std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> queue;
        best[begin] = 0;
        queue.emplace(0, begin);
        while (!queue.empty()) {
            const auto [score, i] = queue.top();
            queue.pop();
            if (i == end) break;
            if (score > best[i]) continue;
            for (int j : {i - int(map.height), i + int(map.height), i - 1, i + 1}) {
                if (j < 0 || j >= count || !cost[j] || std::abs(cy(i) - cy(j)) > 16) continue;
                int next = score + cost[j] + avoid[j];
                if (best[j] <= next) continue;
                best[j] = next;
                parent[j] = i;
                queue.emplace(next, j);
            }
        }
#ifndef BARONY_PS3_DEBUG_PROFILE
        // The Lich starts sheltered behind walls. Approach the nearest
        // reachable side and let the room's own trigger open the chamber.
        if (boss.enabled && currentlevel == 20 && !boss.fallen &&
            parent[end] < 0 && begin != end) {
            int nearest = -1;
            int score = 145;
            for (int i = 0; i < count; ++i) {
                if (best[i] >= 1000000) continue;
                const int distance = std::abs(cx(i)-cx(end)) + std::abs(cy(i)-cy(end));
                if (distance >= score) continue;
                nearest = i;
                score = distance;
            }
            if (nearest >= 0) end = nearest;
        }
#endif
        // A shut gate can isolate the exit. Choose a reachable lever
        // through the same cost map and replan once it is actually on.
        if (parent[end] < 0 && begin != end) {
            int score = 1000000;
            const int exitTile = end;
            for (const auto* lever : switches) {
                const int candidate = cell(*lever);
                int priority = best[candidate];
                if (expedition.extended()) {
                    // Prefer switches in the exit room over unrelated
                    // mechanisms near the player's starting position.
                    priority += (std::abs(cx(candidate) - cx(exitTile)) +
                                 std::abs(cy(candidate) - cy(exitTile))) / 2;
                }
                if (priority >= score) continue;
                score = priority;
                end = candidate;
                goalUid = lever->getUID();
            }
        }
        route.clear();
        at = 0;
        if (parent[end] >= 0 || begin == end) {
            for (int i = end; i != begin; i = parent[i]) route.push_back(i);
            if (route.empty()) route.push_back(end);
            std::reverse(route.begin(), route.end());
        }
        printlog("[walk] level=%d route=%d from=%d,%d to=%d,%d cost=%d", currentlevel,
            int(route.size()), cx(begin), cy(begin), cx(end), cy(end), best[end]);
#ifndef BARONY_PS3_DEBUG_PROFILE
        if (expedition.extended() && route.empty() && replans == initialPlans + 1) {
            for (int y = 0; y < int(map.height); ++y) {
                std::string row;
                for (int x = 0; x < int(map.width); ++x) {
                    const auto i = x * int(map.height) + y;
                    row.push_back(i == begin ? 'S' : i == end ? 'E' : !map.tiles[i*MAPLAYERS] ? '-' :
                         map.tiles[i*MAPLAYERS+OBSTACLELAYER] ? '#' : !cost[i] ? 'X' : best[i] < 1000000 ? '.' : '?');
                }
                printlog("[expedition] %s", row.c_str());
            }
            for (auto* n = map.entities->first; n; n = n->next) {
                auto* e = static_cast<Entity*>(n->element);
                if (e && !e->flags[PASSABLE] && e->behavior != &actDoorFrame &&
                    e->behavior != &actMonster && e != &actor)
                    printlog("[expedition] solid uid=%u sprite=%d tile=%d,%d gate=%d", unsigned(e->getUID()),
                        int(e->sprite), int(e->x / 16), int(e->y / 16), int(e->behavior == &actGate));
            }
        }
#endif
        return !route.empty();
    }
};
} // namespace HostScenario
