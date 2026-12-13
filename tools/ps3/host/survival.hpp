#pragma once

#include "src/game.hpp"
#include "src/magic/magic.hpp"
#include "src/player.hpp"
#include "src/scores.hpp"
#include "src/ui/Button.hpp"
#include "src/ui/GameUI.hpp"
#include "platform/ps3/pad/controller.hpp"
#include <algorithm>
#include <cmath>
#ifdef BARONY_PS3_DEBUG_PROFILE
#include "platform/ps3/storage/native_game.hpp"
#include "platform/ps3/storage/device.hpp"
#ifdef BARONY_NATIVE_GAME
#include "rapidjson/document.h"
#endif
#else
#include <fstream>
#endif
#include <queue>

namespace HostScenario {
// A private host-profile run. Read the full level for navigation, but submit
// only virtual DS3 reports to the running game's input path.
struct Survival {
    enum class Result { Running, Complete, Failed };
    bool enabled = false;
    const char* error = nullptr;

#ifdef BARONY_PS3_DEBUG_PROFILE
    bool nativeDeath = false;
#ifdef BARONY_NATIVE_GAME
    int pending = -1;
    unsigned scoreTime = 0;
#endif
    int fields(char* text, size_t size) const {
        return snprintf(text, size,
            " tr=%u b=%d a=%d r=%d mi=%u sp=%d mm=%d mp=%d ph=%d c=%d ku=%u"
            " sw=%d hr=%d sl=%d di=%d ct=%u wd=%d at=%u",
            unsigned(target), before, after, int(range * 100), unsigned(missile), spell, mana,
            stats[0] ? stats[0]->MP : -1, stats[0] ? stats[0]->HP : -1,
            stats[0] ? int(stats[0]->killer) : -1, stats[0] ? unsigned(stats[0]->killer_uid) : 0,
            swing, hurt, slot, disk, reports, int(walked * 10), attempts);
    }
#else
    void fields(std::ostream& output) const {
        output << ",\"survival_step\":" << int(state) << ",\"target_uid\":" << target
            << ",\"before\":" << before << ",\"after\":" << after
            << ",\"target_distance\":" << range << ",\"cast_uid\":" << missile
            << ",\"spell\":" << spell << ",\"initial_mp\":" << mana
            << ",\"current_mp\":" << (stats[0] ? stats[0]->MP : -1)
            << ",\"player_hp\":" << (stats[0] ? stats[0]->HP : -1)
            << ",\"cause\":" << (stats[0] ? int(stats[0]->killer) : -1)
            << ",\"killer_uid\":" << (stats[0] ? stats[0]->killer_uid : 0)
            << ",\"swing\":" << swing << ",\"hurt\":" << hurt
            << ",\"slot_live\":" << slot << ",\"slot_disk\":" << disk
            << ",\"input_count\":" << reports << ",\"walked\":" << walked
            << ",\"doors_opened\":" << doors << ",\"attempts\":" << attempts;
    }
#endif

    template<typename Log>
    Result update(barony::pad::Port& pad, Log log) {
        if (reports && ticks == sampled) return Result::Running;
        sampled = ticks;
        if (!enabled || !players[0] || !stats[0] || multiplayer != SINGLE || splitscreen)
            return fail("survival_session");
        auto& player = *players[0];
        auto& status = *stats[0];
        auto* actor = player.entity;
        if (state == Phase::Restart) {
            if (age() < 3 && !actor) return input(pad, cross);
            if (loading || fadeout || fadealpha || intro || !actor || status.HP <= 0 ||
                    currentlevel != 0 || actor->ticks < 15) return input(pad);
            if (!player.shootmode || client_classes[0] != CLASS_WIZARD ||
                    status.HP != status.MAXHP || status.MP != status.MAXMP)
                return fail("restart_character");
            inspectSlot();
#ifdef BARONY_NATIVE_GAME
            if (nativeDeath) {
                if (slot != 1 || disk != 1 || savegameCurrentFileIndex != 0) return fail("restart_no_save");
                const auto save = getSaveGameInfo(true, 0);
                if (save.dungeon_lvl != 0 || save.gamekey != uniqueGameKey || save.mapseed != mapseed ||
                        save.players.empty() || save.players[0].stats.HP != status.HP)
                    return fail("restart_old_save");
                if (!readScore()) return fail("restart_score");
            } else
#endif
            if (slot && getSaveGameInfo(true, 0).dungeon_lvl != 0) return fail("restart_old_save");
            log("survival_restart");
            return Result::Complete;
        }
        if (currentlevel != 1 || secretlevel || intro || loading || gamePaused)
            return fail("survival_world");
        if (!actor || status.HP <= 0) {
            if (state != Phase::WaitDeath && state != Phase::Death) return fail("died_before_hit");
            if (!hurt || status.HP > 0) return fail("survival_death_hp");
            if (state == Phase::WaitDeath) {
                if (actor) return input(pad);
#ifdef BARONY_NATIVE_GAME
                if (nativeDeath) {
                    // Measure first, without making any storage queries that
                    // would force a cold read or join the writer.
                    slot = disk = -1;
                    pending = int(barony::storage::deathPending());
                } else
#endif
                {
                    inspectSlot();
                    if (slot || disk) return fail("permadeath_retained_save");
                }
                set(Phase::Death);
                log("survival_death");
            }
            auto gameover = gameUIFrame[0] ? gameUIFrame[0]->findFrame("gameover") : nullptr;
            auto window = gameover ? gameover->findFrame("window") : nullptr;
            auto button = window ? window->findButton("restart") : nullptr;
            if (!button || !button->isSelected() || button->isDisabled() ||
                    window->getSize().y < (gameover->getSize().h - window->getSize().h) / 2)
                return input(pad);
#ifdef BARONY_NATIVE_GAME
            if (nativeDeath) {
                if (!captured) {
                    pending = int(barony::storage::deathPending());
                    if (!openedGameOver) {
                        openedGameOver = true;
                        log("survival_gameover");
                        return input(pad);
                    }
                    if (pending) return input(pad);
                    log("survival_settled");
                    inspectSlot();
                    if (slot || disk) return fail("permadeath_retained_save");
                }
            } else
#endif
            {
                if (age() < TICKS_PER_SECOND) return input(pad);
                inspectSlot();
                if (slot || disk) return fail("permadeath_reappeared");
            }
#ifdef BARONY_PS3_DEBUG_PROFILE
            // Keep the window visible until the queued RSX capture finishes.
            if (!captured) {
                captured = true;
                log("survival_permadeath");
                return input(pad);
            }
#else
            log("survival_permadeath");
#endif
            set(Phase::Restart);
            return input(pad, cross);
        }
        if (!player.shootmode || !status.weapon) return fail("survival_loadout");
        if (state != Phase::Enter && age() > 55 * TICKS_PER_SECOND) return fail("survival_timeout");
        if (state != Phase::Enter && status.HP < previousHp) {
            hurt += previousHp - status.HP;
            log("survival_hurt");
        }
        previousHp = status.HP;
        if (ticks % 40 == 0)
            printlog("[survival] phase=%d tick=%u pos=%.1f,%.1f hp=%d mp=%d spell=%d bar=%d target=%u range=%.1f",
                int(state), unsigned(ticks), double(actor->x), double(actor->y), status.HP, status.MP,
                player.magic.selectedSpell() ? player.magic.selectedSpell()->ID : -1,
                player.hotbar.current_hotbar, unsigned(target), range);
        switch (state) {
        case Phase::Enter: {
            if (actor->ticks < 25) return input(pad);
            if (client_classes[0] != CLASS_WIZARD || savegameCurrentFileIndex != 0 ||
                    !player.hotbar.useHotbarFaceMenu) return fail("survival_not_wizard");
            inspectSlot();
            if (slot != 1 || disk != 1) return fail("survival_no_save");
            auto save = getSaveGameInfo(true, 0);
            if (save.gamekey != uniqueGameKey || save.dungeon_lvl != currentlevel ||
                    save.mapseed != mapseed || save.players.empty() ||
                    save.players[0].stats.HP != status.HP) return fail("survival_wrong_save");
            auto* book = uidToItem(player.hotbar.slots()[4].item);
            if (!book || book->type != SPELLBOOK_FIREBALL) return fail("survival_no_book");
            log("survival_ready");
            set(Phase::Book);
            return input(pad, triangle);
        }
        case Phase::Book: {
            if (age() < 3) return input(pad, triangle);
            if (age() < 7) return input(pad);
            auto* item = uidToItem(player.hotbar.slots()[4].item);
            if (player.hotbar.current_hotbar != 4 || !item || item->type != SPELL_ITEM)
                return fail("survival_book_not_learned");
            log("survival_learn");
            set(Phase::Select);
            return input(pad, triangle);
        }
        case Phase::Select:
            if (age() < 3) return input(pad, triangle);
            if (age() < 12) return input(pad);
            if (!player.magic.selectedSpell() || player.magic.selectedSpell()->ID != SPELL_FIREBALL)
                return fail("survival_spell_select");
            spell = SPELL_FIREBALL;
            mana = status.MP;
            log("survival_select");
            set(Phase::Cast);
            return input(pad, l1);
        case Phase::Cast:
            for (auto* node = map.entities->first; node; node = node->next) {
                auto* e = static_cast<Entity*>(node->element);
                if (e && e->behavior == &actMagicMissile && e->parent == actor->getUID())
                    missile = e->getUID();
            }
            if (missile && status.MP < mana) {
                log("survival_cast");
                set(Phase::Approach);
                previousX = actor->x;
                previousY = actor->y;
                return input(pad);
            }
            if (age() > 4 * TICKS_PER_SECOND) return fail("survival_spell_effect");
            return input(pad, age() < 3 ? l1 : 0);
        case Phase::Approach:
        case Phase::Swing:
        case Phase::WaitDeath:
            return approach(pad, *actor, log);
        default: return fail("survival_state");
        }
    }

private:
    enum class Phase { Enter, Book, Select, Cast, Approach, Swing, WaitDeath, Death, Restart };
    Phase state = Phase::Enter;
    static constexpr Uint16 cross = 64, triangle = 16, l1 = 4, r2 = 2;
    Uint32 sampled = 0, since = 0, target = 0, missile = 0, door = 0, opened = 0;
    unsigned reports = 0, attempts = 0, doors = 0;
    int mana = 0, spell = -1, before = 0, after = 0, swing = 0, hurt = 0, previousHp = 0;
    int slot = -1, disk = -1;
#ifdef BARONY_PS3_DEBUG_PROFILE
    bool captured = false;
#endif
#ifdef BARONY_NATIVE_GAME
    bool openedGameOver = false;
    bool readScore() {
        namespace storage = barony::storage;
        storage::Bytes bytes;
        std::time_t stamp = 0;
        if (storage::detail::Journal{storage::detail::device()}.load(201,bytes,stamp) !=
                storage::Result::ok || bytes.empty() || stamp <= 0) return false;
        rapidjson::Document doc;
        doc.Parse(reinterpret_cast<const char*>(bytes.data()),bytes.size());
        if (doc.HasParseError() || !doc.IsObject() || !doc.HasMember("scores_list")) return false;
        const auto& list = doc["scores_list"];
        if (!list.IsArray() || list.Size() != 1 || !list[0].IsObject()) return false;
        const auto& s = list[0];
        auto field = [&](const char* name,int value) {
            return s.HasMember(name) && s[name].IsInt() && s[name].GetInt() == value;
        };
        if (!field("classnum", CLASS_WIZARD) || !field("dungeonlevel",1) || !field("victory",0) ||
                !field("killer",1) || !field("HP",0) || !s.HasMember("completionTime") ||
                !s["completionTime"].IsUint()) return false;
        scoreTime = s["completionTime"].GetUint();
        return scoreTime > 0;
    }
#endif
    double previousX = 0, previousY = 0, walked = 0, range = 0;
    Uint32 age() const { return ticks - since; }
    void set(Phase next) { state = next; since = ticks; }
    Result fail(const char* reason) { error = reason; return Result::Failed; }
    void inspectSlot() {
        slot = int(saveGameExists(true, 0));
#ifdef BARONY_PS3_DEBUG_PROFILE
        using namespace barony::storage;
        const auto name = std::string(profileRoot()) + "/savegames/savegame0.baronysave";
        Bytes data;
        std::time_t timestamp = 0;
        const auto result = barony::storage::read(name.c_str(), data, timestamp);
        disk = -1;
#ifdef BARONY_NATIVE_GAME
        if (nativeDeath) {
            // saveGameExists above synchronizes with the writer. Compare the
            // gameplay payload with an independent, CRC-checked device fetch.
            Bytes cold;
            std::time_t stamp = 0;
            const auto found = detail::Journal{detail::device()}.load(0,cold,stamp);
            if (result != found || cold != data || timestamp != stamp) return;
        }
#endif
        if (result == barony::storage::Result::ok && !data.empty()) disk = 1;
        if (result == barony::storage::Result::missing) {
            detail::Pair pair;
            if (detail::device().fetch(0, pair) == barony::storage::Result::ok &&
                    pair[0] == pair[1] && pair[0].size() == detail::headerSize) disk = 0;
        }
#else
        disk = int(std::ifstream("savegames/savegame0.baronysave", std::ios::binary).good());
#endif
    }
    Result input(barony::pad::Port& pad, Uint16 buttons = 0, double forward = 0,
                 double strafe = 0, double turn = 0, double pitch = 0) {
        auto axis = [](double value) { return Uint16((value + 1.) * 127.5 + .5); };
        Uint16 words[8]{0, 0, 0, buttons, axis(turn), axis(pitch), axis(strafe), axis(-forward)};
        if (!pad.submit(barony::pad::decode(words, 8, false))) return fail("survival_pad");
        SDL_JoystickUpdate();
        ++reports;
        return Result::Running;
    }
    static double angle(double a) {
        while (a > PI) a -= 2 * PI;
        while (a < -PI) a += 2 * PI;
        return a;
    }
    static double turn(double a) {
        if (std::abs(a) < .04) return 0;
        return (a < 0 ? -1. : 1.) * std::min(1., .38 + 1.6 * std::abs(a));
    }
    static double length(double x, double y) { return std::sqrt(x * x + y * y); }
    static int tile(const Entity& actor) { return int(actor.x / 16) * map.height + int(actor.y / 16); }
    static int x(int index) { return index / int(map.height) * 16 + 8; }
    static int y(int index) { return index % int(map.height) * 16 + 8; }
    // Recompute a shortest walk to a hostile creature as it moves.
    int plan(Entity& actor, Entity*& gate) {
        int n = int(map.width * map.height);
        std::vector<int> parent(n, -1);
        std::vector<Entity*> doors(n), foes(n);
        for (int i = 0; i < n; ++i) {
            int f = map.tiles[i * MAPLAYERS];
            if (!f || map.tiles[i * MAPLAYERS + OBSTACLELAYER] || lavatiles[f]) parent[i] = -2;
        }
        for (auto* node = map.entities->first; node; node = node->next) {
            auto* e = static_cast<Entity*>(node->element);
            if (!e || e == &actor || e->x < 0 || e->y < 0 || e->x >= map.width * 16 ||
                    e->y >= map.height * 16) continue;
            auto i = tile(*e);
            if (e->behavior == &actMonster) {
                auto* s = e->getStats();
                if (s && s->HP > 0 && (s->type == RAT || s->type == SKELETON ||
                        s->type == SLIME || s->type == GOBLIN || s->type == SPIDER) &&
                        e->checkEnemy(&actor)) foes[i] = e;
            } else if (e->behavior == &actDoor || e->behavior == &actIronDoor) {
                if (e->doorLocked) parent[i] = -2;
                else if (!e->doorStatus) doors[i] = e;
            } else if (!e->flags[PASSABLE] && e->behavior != &actDoorFrame &&
                    std::abs(x(i) - e->x) < actor.sizex + e->sizex &&
                    std::abs(y(i) - e->y) < actor.sizey + e->sizey) parent[i] = -2;
        }
        const int start = tile(actor);
        if (start < 0 || start >= n) return -1;
        std::queue<int> queue;
        queue.push(start);
        parent[start] = start;
        while (!queue.empty()) {
            auto here = queue.front();
            queue.pop();
            if (foes[here]) {
                target = foes[here]->getUID();
                while (parent[here] != start) here = parent[here];
                gate = doors[here];
                return here;
            }
            for (int i : {here - int(map.height), here + int(map.height), here - 1, here + 1}) {
                if (i < 0 || i >= n || parent[i] != -1 || std::abs(y(i) - y(here)) > 16) continue;
                parent[i] = here;
                queue.push(i);
            }
        }
        return -1;
    }

    template<typename Log>
    Result approach(barony::pad::Port& pad, Entity& actor, Log log) {
        walked += length(actor.x - previousX, actor.y - previousY);
        previousX = actor.x;
        previousY = actor.y;
        if (door) {
            if (ticks - opened < 3) return input(pad, cross);
            auto* e = uidToEntity(door);
            if (!e || e->doorStatus) { ++doors; door = 0; }
            else if (ticks - opened > TICKS_PER_SECOND) door = 0;
            return input(pad);
        }
        if (state == Phase::Swing) {
            auto* e = uidToEntity(target);
            if (actor.skill[9]) swing = actor.skill[9];
            if (e && e->getStats()) after = e->getStats()->HP;
            else after = 0;
            if (swing && after < before) {
                log("survival_hit");
                set(Phase::WaitDeath);
                return input(pad);
            }
            if (age() > TICKS_PER_SECOND) set(Phase::Approach);
            return input(pad, age() < 5 && state == Phase::Swing ? r2 : 0);
        }
        Entity* gate = nullptr;
        int next = plan(actor, gate);
        if (next < 0) return fail("survival_no_enemy");
        auto* e = uidToEntity(target);
        if (!e || !e->getStats()) return fail("survival_target");
        range = length(e->x - actor.x, e->y - actor.y);
        bool near = !gate && range < 22;
        auto dx = (gate ? gate->x : near ? e->x : x(next)) - actor.x;
        auto dy = (gate ? gate->y : near ? e->y : y(next)) - actor.y;
        double yaw = angle(std::atan2(dy, dx) - actor.yaw);
        if (gate && std::abs(yaw) < .35 && players[0]->worldUI.uidForActiveTooltip == gate->getUID()) {
            door = gate->getUID();
            opened = ticks;
            return input(pad, cross);
        }
        if (near && range < 15 && std::abs(yaw) < .15 && state == Phase::Approach && age() > 12) {
            before = after = e->getStats()->HP;
            swing = 0;
            ++attempts;
            log("survival_attack");
            set(Phase::Swing);
            return input(pad, r2);
        }
        const bool moving = std::abs(yaw) < 1.2 && (!near || range > 10) &&
            (!gate || length(dx, dy) > 15);
        return input(pad, 0, moving ? std::cos(yaw) : 0, moving ? std::sin(yaw) : 0,
            turn(yaw), turn(-actor.pitch));
    }
};
}
