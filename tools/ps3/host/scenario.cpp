#include "scenario.hpp"
#include "split.hpp"
#include "tools/ps3/picking/split.hpp"
#include "actions.hpp"
#include "navigation.hpp"
#include "survival.hpp"
#include "slow_probe.hpp"
#include "soak.hpp"
#include "src/main.hpp"
#include "src/game.hpp"
#include "src/net.hpp"
#include "src/ui/Frame.hpp"
#include "src/ui/Field.hpp"
#include "src/stat.hpp"
#include "src/entity.hpp"
#include "src/items.hpp"
#include "src/scores.hpp"
#include "src/player.hpp"
#include "src/mod_tools.hpp"
#include "src/ui/MainMenu.hpp"
#include "src/ui/Button.hpp"
#include "src/interface/interface.hpp"
#include "platform/ps3/pad/controller.hpp"
#include <chrono>
#ifdef BARONY_PS3_DEBUG_PROFILE
#include <cstdio>
#include <cstring>
#include "combat_probe.hpp"
#include "platform/ps3/debug_marker.hpp"
#include "platform/ps3/game.hpp"
#include "platform/ps3/gpu/flip.hpp"
#include "platform/ps3/metrics/engine.hpp"
#include "platform/ps3/metrics/scene_check.hpp"
#include "platform/ps3/world_cover.hpp"
#include "platform/ps3/metrics/metrics.hpp"
#ifdef BARONY_PS3_CONTENT_INDEX
#include "platform/ps3/content/index.h"
#include "platform/ps3/ui/item_prefetch.hpp"
#endif
#include "traversal.hpp"
#else
#include "glyphs.hpp"
#include "platform/ps3/pad/keyboard_ui.hpp"
#include <fstream>
#include <windows.h>
#include <psapi.h>
#endif

namespace HostScenario {
namespace {
using Clock = std::chrono::steady_clock;
enum class Step { Splash, Title, Menu, Play, NewGame, Continue, Confirm, Lobby, Create,
    Start, Descend, Floor, Move, Pause, Resume, Disconnect, Reconnect, Reassign,
    Inventory, Equip, Save, Quit, SplitLogin, SplitReady, SplitInput, Lan, Actions, Walk,
    ChooseClass, SurvivalRun, SoakMove, SoakLeave, SoakConfirm
#ifndef BARONY_PS3_DEBUG_PROFILE
    , EditField, CheckCancel, CheckName, SelectSeed, CheckSeed, Ready
#endif
};
Step step = Step::Splash;
Clock::time_point launched, changed;
std::string run, phase, build;
Uint32 seed;
double x, y;
SDL_Keycode keyDown = SDLK_UNKNOWN;
Uint32 keyTick;
int equipment = -1;
Uint32 floorHash = 0;
bool usePad = false;
barony::pad::Port port;
SplitTest split;
SplitPickTest splitPick;
int keyOwner = 0;
ActionTest actions;
Navigation walk;
Survival survival;
Soak soak;
#ifdef BARONY_PS3_DEBUG_PROFILE
// Count every completed loop, including those outside BNY_LOOP sampling.
unsigned soakExecuted = 0, soakDiscarded = 0;
#endif
#ifndef BARONY_PS3_DEBUG_PROFILE
bool quiet = false;
Uint32 reloadTick = 0, quietFrames = 0;
Clock::time_point sampleStart;
#endif

bool assigned() {
    auto* device = inputs.getController(0);
    return device && port.matches(device->getControllerDevice());
}

bool isLan();

void log(const char* milestone, const char* result = "PASS") {
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - launched);
    // LAN clients own their signed-in slot. Player zero is the remote
    // host there, whose inventory is intentionally absent on this peer.
    const int actor = isLan() && clientnum >= 0 && clientnum < MAXPLAYERS ? clientnum : 0;
    const bool playing = !intro && players[actor] && players[actor]->entity && stats[actor];
    const bool picking = !strcmp(milestone, "p1_pick") || !strcmp(milestone, "p2_pick");
#ifdef BARONY_PS3_DEBUG_PROFILE
    char state[320];
    int n=snprintf(state,sizeof state,"ms=%llu synthetic=1 assigned=%d paused=%d",
        (unsigned long long)elapsed.count(),int(port.connected() && SplitTest::owns(actor, port)),int(gamePaused));
    if (playing && n>0 && n<int(sizeof state)) {
        n+=snprintf(state+n,sizeof state-n," key=%u mapseed=%u level=%d w=%u h=%u tiles=%u hp=%d class=%d inv=%d weapon=%d",
            unsigned(uniqueGameKey),unsigned(mapseed),currentlevel,unsigned(map.width),unsigned(map.height),
            unsigned(floorHash),stats[actor]->HP,int(client_classes[actor]),int(list_Size(&stats[actor]->inventory)),
            stats[actor]->weapon?int(stats[actor]->weapon->type):-1);
    }
    // The preceding walk_floor already carries the route statistics.
    const auto* battleCapture = walk.battle.enabled && !strncmp(milestone,"battle_",7) ? milestone : nullptr;
    if (battleCapture && playing && n>0 && n<int(sizeof state)) {
        const auto& b = walk.battle;
        if (!strcmp(milestone,"battle_guard")) {
            n+=snprintf(state+n,sizeof state-n," event=battle_guard who=%u g=%u up=%d",
                unsigned(b.blocked),b.guards,int(stats[0]->defending));
        } else if (!strcmp(milestone,"battle_defeat")) {
            n+=snprintf(state+n,sizeof state-n,
                " event=battle_defeat who=%u r=%u rt=%u race=%d old=%d end=%d k0=%d k1=%d l0=%d l1=%d xp0=%d xp1=%d",
                unsigned(b.struck),b.releases,unsigned(b.lastRelease),b.species,b.before,b.after,
                b.oldKills,kills[b.species],b.oldLevel,stats[0]->LVL,b.oldXP,stats[0]->EXP);
        } else {
            barony::platform::milestone("battle_error",false,"unknown practice event");
            return;
        }
        milestone = "progress";
    } else if (walk.enabled && step == Step::Walk && strcmp(milestone,"soak_save") && n>0 && n<int(sizeof state)) {
        if (!strcmp(milestone, "walk_door") || !strcmp(milestone, "walk_open") ||
            !strcmp(milestone, "walk_switch") || !strcmp(milestone, "walk_powered")) {
            n+=snprintf(state+n,sizeof state-n," event=%s",milestone);
            milestone = "progress";
        }
        if (n>0 && n<int(sizeof state)) {
            n+=snprintf(state+n,sizeof state-n,
                " uid=%u tip=%u from=%d down=%u plans=%u doors=%u samples=%u dist=%d turn=%d step=%d",
                unsigned(walk.target),unsigned(walk.prompt),walk.origin,walk.descents,walk.replans,
                walk.doors,walk.samples,int(walk.distance*10),int(walk.turns*100),int(walk.largestStep*100));
        }
        if (walk.expedition.enabled && n>0 && n<int(sizeof state)) {
            const auto& e = walk.expedition;
            n+=snprintf(state+n,sizeof state-n," s=%d ps=%d bar=%u mp=%d c=%u p=%u",
                int(secretlevel),int(e.fromSecret),e.reports,stats[0]?stats[0]->MP:-1,e.casts,e.potions);
            if (walk.battle.enabled && n>0 && n<int(sizeof state)) {
                const auto& b = walk.battle;
                n+=snprintf(state+n,sizeof state-n," r=%u g=%u b=%u sc=%u",b.releases,b.guards,b.hits,e.scrolls);
            }
            if (phase == "citadel" && n>0 && n<int(sizeof state)) {
                n+=snprintf(state+n,sizeof state-n," sc=%u",e.scrolls);
            }
        }
    }
    if (survival.enabled && step == Step::SurvivalRun && n>0 && n<int(sizeof state)) {
        if (!strcmp(milestone, "survival_attack") || !strcmp(milestone, "survival_hurt")) {
            n+=snprintf(state+n,sizeof state-n," event=%s",milestone);
            milestone = "progress";
        }
        if (n>0 && n<int(sizeof state)) n+=survival.fields(state+n, sizeof state-n);
#ifdef BARONY_NATIVE_GAME
        if (survival.nativeDeath && n>0 && n<int(sizeof state))
            n+=snprintf(state+n,sizeof state-n," fr=%u dp=%d sc=%u",
                unsigned(barony::metrics::detail::recorder.frameNumber()),survival.pending,survival.scoreTime);
#endif
    }
    if (soak.enabled && (!strncmp(milestone,"soak_",5) || !strcmp(milestone,"reload")) &&
        n>0 && n<int(sizeof state)) {
        n+=soak.fields(state+n,sizeof state-n);
        if (!strcmp(milestone,"soak_sample") && n>0 && n<int(sizeof state)) {
            n+=snprintf(state+n,sizeof state-n," event=soak_sample");
            milestone="progress";
        }
    }
    if (soak.enabled && n>0 && n<int(sizeof state) && step!=Step::Walk) {
        n+=snprintf(state+n,sizeof state-n," fr=%u ran=%u lost=%u",
            unsigned(barony::metrics::detail::recorder.frameNumber()),soakExecuted,soakDiscarded);
    }
    if (actions.enabled && step == Step::Actions && n>0 && n<int(sizeof state)) {
        n+=snprintf(state+n,sizeof state-n," target=%u pixel=%u resolved=%u tooltip=%u at=%d before=%d after=%d",
            unsigned(actions.target),unsigned(actions.pixel),unsigned(actions.resolved),
            unsigned(actions.tooltip),actions.level,actions.before,actions.after);
    }
    if (isLan() && n>0 && n<int(sizeof state)) {
        n+=snprintf(state+n,sizeof state-n," slot=%d localpad=%d peer=%d direct=%d",
            int(clientnum),int(clientnum >= 0 && clientnum < MAXPLAYERS && SplitTest::owns(clientnum, port)),
            int(!client_disconnected[clientnum == 0 ? 1 : 0]),int(directConnect));
    }
    if (picking && n>0 && n<int(sizeof state)) {
        n+=snprintf(state+n,sizeof state-n,
            " event=%s directed=1 player=%d target=%u pixel=%u resolved=%u px=%d py=%d us=%u",
            milestone,splitPick.player,unsigned(splitPick.target),unsigned(splitPick.pixel),
            unsigned(splitPick.resolved),splitPick.x,splitPick.y,unsigned(splitPick.us));
        milestone="progress";
    }
    if (split.enabled && !picking && n>0 && n<int(sizeof state)) {
        n+=snprintf(state+n,sizeof state-n," a2=%d c0=%d c1=%d",
            int(SplitTest::owns(1,split.second)),inputs.getControllerID(0),inputs.getControllerID(1));
        if (playing && players[1] && players[1]->entity && stats[1] && n>0 && n<int(sizeof state)) {
            const auto& a=players[0]->camera();
            const auto& b=players[1]->camera();
            n+=snprintf(state+n,sizeof state-n,
                " split=%d hp2=%d cl2=%d inv2=%d w2=%d ui0=%d ui1=%d cam0=%d,%d,%d,%d cam1=%d,%d,%d,%d",
                int(splitscreen),stats[1]->HP,int(client_classes[1]),int(list_Size(&stats[1]->inventory)),
                stats[1]->weapon?int(stats[1]->weapon->type):-1,
                int(!players[0]->shootmode),int(!players[1]->shootmode),
                int(a.winx),int(a.winy),int(a.winw),int(a.winh),
                int(b.winx),int(b.winy),int(b.winw),int(b.winh));
        }
    }
    if (n<=0 || n>=int(sizeof state)) {
        barony::platform::milestone(milestone,false,"state overflow");
        return;
    }
    barony::platform::milestone(milestone,!strcmp(result,"PASS"),state);
    if (soak.enabled) {
        if (!strcmp(milestone,"soak_ready")) barony::platform::memory("progress");
        if (soak.cycle && !soak.resume()) return;
    }
    if (battleCapture) barony::platform::captureNext(battleCapture);
    if (survival.enabled && (!strcmp(milestone,"survival_cast") ||
        (!survival.nativeDeath && !strcmp(milestone,"survival_hit")) ||
        !strcmp(milestone,"survival_permadeath") || !strcmp(milestone,"survival_restart")))
        barony::platform::captureNext(milestone);
    // A full diagnostic capture blocks this PPU for several seconds.
    // Let both peers reach the movement assertion before the host can
    // receive a normal disconnect during the synchronous file transfer.
    if (!strcmp(milestone,"lan_moved")) barony::platform::captureNext("lan_floor");
    if (!strcmp(milestone,"character") || !strcmp(milestone,"floor") ||
        !strcmp(milestone,"inventory") || !strcmp(milestone,"reload") || !strcmp(milestone,"p2_inventory"))
        barony::platform::captureNext(milestone);
    if (walk.enabled && !strcmp(milestone,"walk_floor") &&
        (walk.first != 0 || currentlevel == 1 || currentlevel == 6 || currentlevel == 11 ||
         ((phase == "detour" || walk.battle.enabled) && currentlevel == 3) ||
         (phase == "citadel" && (currentlevel == 16 || currentlevel == 20)))) {
        static char destination[32];
        snprintf(destination,sizeof destination,"walk_floor-%s%d",secretlevel?"s":"",currentlevel);
        barony::platform::captureNext(destination);
    }
    if (actions.enabled && step == Step::Actions) {
        if (!strcmp(milestone,"uid_ladder")) {
            static char ladder[32];
            snprintf(ladder,sizeof ladder,"uid_ladder-%d",actions.level);
            barony::platform::captureNext(ladder);
        } else if (!strncmp(milestone,"uid_",4) || !strcmp(milestone,"action_npc")) {
            barony::platform::captureNext(milestone);
        }
    }
#else
    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb = sizeof(memory);
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
        sizeof(memory));
    std::ofstream output("events.jsonl", std::ios::app);
    output << "{\"run\":\"" << run << "\",\"scenario\":\"" << phase
        << "\",\"build\":\"" << build
        << "\",\"seed\":" << seed << ",\"ms\":" << elapsed.count()
        << ",\"tick\":" << ticks << ",\"step\":" << static_cast<int>(step)
        << ",\"milestone\":\"" << milestone << "\",\"result\":\"" << result << "\""
        << ",\"private_bytes\":" << memory.PrivateUsage
        << ",\"working_set_bytes\":" << memory.WorkingSetSize
        << ",\"peak_working_set_bytes\":" << memory.PeakWorkingSetSize
        << ",\"pad\":" << (usePad ? 1 : 0)
        << ",\"paused\":" << (gamePaused ? 1 : 0)
        << ",\"assigned\":" << (usePad && port.connected() && SplitTest::owns(actor, port) ? 1 : 0)
        << ",\"width\":" << xres << ",\"height\":" << yres;
    if (playing) {
        output << ",\"game_key\":" << uniqueGameKey << ",\"map_seed\":" << mapseed
            << ",\"level\":" << currentlevel << ",\"map_width\":" << map.width
            << ",\"map_height\":" << map.height << ",\"tiles_fnv1a\":" << floorHash
            << ",\"hp\":" << stats[actor]->HP << ",\"class\":" << client_classes[actor]
            << ",\"inventory\":" << list_Size(&stats[actor]->inventory)
            << ",\"equipped\":" << (stats[actor]->weapon ? int(stats[actor]->weapon->type) : -1)
            << ",\"x\":" << players[actor]->entity->x << ",\"y\":" << players[actor]->entity->y;
    }
    if (isLan()) {
        output << ",\"slot\":" << int(clientnum)
            << ",\"localpad\":" << int(clientnum >= 0 && clientnum < MAXPLAYERS && SplitTest::owns(clientnum,port))
            << ",\"peer\":" << int(!client_disconnected[clientnum == 0 ? 1 : 0])
            << ",\"direct\":" << int(directConnect);
    }
    if (quiet && playing) {
        const auto& camera = players[0]->camera();
        output << ",\"quiet_frames\":" << quietFrames
            << ",\"camera\":[" << camera.x << ',' << camera.y << ',' << camera.z
            << ',' << camera.ang << ',' << camera.vang << ']';
    }
    if (picking) {
        output << ",\"directed\":1,\"player\":" << splitPick.player << ",\"target\":" << splitPick.target
            << ",\"pixel\":" << splitPick.pixel << ",\"resolved\":" << splitPick.resolved
            << ",\"px\":" << splitPick.x << ",\"py\":" << splitPick.y << ",\"us\":" << splitPick.us;
    }
    if (split.enabled) {
        output << ",\"assigned2\":" << int(SplitTest::owns(1, split.second))
            << ",\"controller0\":" << inputs.getControllerID(0)
            << ",\"controller1\":" << inputs.getControllerID(1);
        if (playing && players[1] && players[1]->entity && stats[1]) {
            const auto& a = players[0]->camera();
            const auto& b = players[1]->camera();
            output << ",\"split\":" << int(splitscreen)
                << ",\"camera0\":[" << a.winx << ',' << a.winy << ',' << a.winw << ',' << a.winh << ']'
                << ",\"camera1\":[" << b.winx << ',' << b.winy << ',' << b.winw << ',' << b.winh << ']'
                << ",\"inventory_open\":" << int(!players[0]->shootmode)
                << ",\"inventory_open2\":" << int(!players[1]->shootmode)
                << ",\"hp2\":" << stats[1]->HP << ",\"class2\":" << client_classes[1]
                << ",\"inventory2\":" << list_Size(&stats[1]->inventory)
                << ",\"equipped2\":" << (stats[1]->weapon ? int(stats[1]->weapon->type) : -1)
                << ",\"x2\":" << players[1]->entity->x << ",\"y2\":" << players[1]->entity->y;
        }
    }
    if (walk.enabled && step == Step::Walk) {
        if (walk.expedition.extended()) walk.expedition.fields(output);
        if (walk.battle.enabled) {
            output << ",\"battle_inputs\":" << walk.battle.releases << ",\"battle_hits\":" << walk.battle.hits
                   << ",\"xp\":" << (stats[0] ? stats[0]->EXP : -1)
                   << ",\"battle_guard_inputs\":" << walk.battle.guards;
            const auto& b = walk.battle;
            if (!strcmp(milestone, "battle_guard"))
                output << ",\"defending_now\":" << int(stats[0]->defending) << ",\"against\":" << b.blocked;
            if (!strcmp(milestone, "battle_defeat"))
                output << ",\"against\":" << b.struck << ",\"race\":" << b.species
                       << ",\"enemy_hp_before\":" << b.before << ",\"enemy_hp_after\":" << b.after
                       << ",\"old_kills\":" << b.oldKills << ",\"kills\":" << kills[b.species]
                       << ",\"old_level\":" << b.oldLevel << ",\"old_xp\":" << b.oldXP
                       << ",\"release_tick\":" << b.lastRelease;
        }
        if (walk.boss.enabled) {
            output << ",\"boss_uid\":" << walk.boss.uid << ",\"boss_hp\":" << walk.boss.previous
                   << ",\"boss_initial\":" << walk.boss.initial << ",\"boss_inputs\":" << walk.boss.releases;
        }
        if (walk.pack.enabled && !strncmp(milestone, "pack_", 5)) {
            output << ",\"food_uid\":" << walk.pack.food << ",\"food_count\":" << walk.pack.count()
                   << ",\"shield_uid\":" << walk.pack.shield << ",\"shield_on\":" << int(walk.pack.equipped())
                   << ",\"pack_moves\":" << walk.pack.moves << ",\"pack_inputs\":" << walk.pack.reports
                   << ",\"inventory_open\":" << int(!players[0]->shootmode);
        }
        output << ",\"target_uid\":" << walk.target << ",\"tooltip_uid\":" << walk.prompt
            << ",\"origin\":" << walk.origin << ",\"descents\":" << walk.descents
            << ",\"replans\":" << walk.replans << ",\"doors\":" << walk.doors
            << ",\"samples\":" << walk.samples << ",\"distance\":" << walk.distance
            << ",\"turns\":" << walk.turns << ",\"largest_step\":" << walk.largestStep;
    }
    if (survival.enabled && step == Step::SurvivalRun) survival.fields(output);
    if (soak.enabled && (!strncmp(milestone,"soak_",5) || !strcmp(milestone,"reload"))) {
        char details[160];
        soak.fields(details, sizeof details);
        output << ",\"soak\":\"" << details << "\"";
    }
    if (actions.enabled && step == Step::Actions) {
        output << ",\"target_uid\":" << actions.target << ",\"pixel_uid\":" << actions.pixel
            << ",\"resolved_uid\":" << actions.resolved << ",\"tooltip_uid\":" << actions.tooltip
            << ",\"target_level\":" << actions.level << ",\"before\":" << actions.before
            << ",\"after\":" << actions.after;
    }
    output << "}\n";
    if (soak.enabled && soak.cycle && !soak.resume()) return;
    if (!strcmp(milestone, "menu") || !strcmp(milestone, "character") || !strcmp(milestone, "lan_floor") ||
        !strcmp(milestone, "floor") || !strcmp(milestone, "inventory") ||
        !strcmp(milestone, "reload") || !strcmp(milestone, "pad_keyboard") ||
        !strcmp(milestone, "p2_inventory") || !strcmp(milestone, "quiet_begin") ||
        !strcmp(milestone, "quiet_end") || !strncmp(milestone, "uid_", 4) ||
        !strcmp(milestone, "battle_guard") || !strcmp(milestone, "battle_defeat") ||
        !strcmp(milestone, "boss_spotted") || !strcmp(milestone, "boss_hit") ||
        !strcmp(milestone, "boss_fallen") || !strcmp(milestone, "boss_story") ||
        !strcmp(milestone, "action_npc") || !strcmp(milestone, "pack_target") ||
        !strcmp(milestone, "walk_ladder") ||
        !strcmp(milestone, "walk_portal") || !strcmp(milestone, "walk_floor") ||
        !strcmp(milestone, "survival_cast") ||
        !strcmp(milestone, "survival_hit") || !strcmp(milestone, "survival_permadeath") ||
        !strcmp(milestone, "survival_restart")) {
        // Read the game's last presented frame while the context is current.
        GLint previousFramebuffer, previousBuffer;
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousFramebuffer);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        glGetIntegerv(GL_READ_BUFFER, &previousBuffer);
        glReadBuffer(GL_FRONT);
        const std::string suffix = !strcmp(milestone, "uid_ladder") ? "-" + std::to_string(actions.level) :
            !strncmp(milestone, "walk_", 5) ? (secretlevel ? "-s" : "-") + std::to_string(currentlevel) : "";
        takeScreenshot((phase + "-" + milestone + suffix + ".png").c_str());
        glReadBuffer(previousBuffer);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, previousFramebuffer);
    }
#endif
}

void advance(Step next) {
    step = next;
    changed = Clock::now();
}

void fail(const char* reason) {
    log(reason, "FAIL");
    advance(Step::Quit);
    mainloop = 0;
}

// Deliver to Barony's own SDL queue. No system-wide keyboard or mouse injection.
void key(SDL_Keycode code, bool down = true, int owner = 0) {
    if (usePad) {
        Uint16 words[8]{0, 0, 0, 0, 128, 128, 128, 128};
        if (down) {
            if (code == SDLK_SPACE) words[3] = 64;       // Cross to sign in
            else if (code == SDLK_w) words[7] = 0;       // Left stick forward
            else if (code == SDLK_TAB) words[2] = 1;     // Select opens inventory
            else if (code == SDLK_p) words[2] = 8;       // Start toggles pause
#ifndef BARONY_PS3_DEBUG_PROFILE
            else if (code == SDLK_UP) words[2] = 16;
            else if (code == SDLK_RIGHT) words[2] = 32;
            else if (code == SDLK_DOWN) words[2] = 64;
            else if (code == SDLK_LEFT) words[2] = 128;
            else if (code == SDLK_DELETE) words[3] = 4;   // L1
            else if (code == SDLK_LSHIFT) words[3] = 16; // Triangle
            else if (code == SDLK_ESCAPE) words[3] = 32; // Circle
            else if (code == SDLK_BACKSPACE) words[3] = 128; // Square
#endif
            else return fail("unknown_pad_action");
        }
        keyOwner = owner;
        auto& device = owner ? split.second : port;
        if (!device.submit(barony::pad::decode(words, 8, false))) return fail("pad_update");
        SDL_JoystickUpdate();
        keyDown = down ? code : SDLK_UNKNOWN;
        keyTick = ticks;
        return;
    }
    SDL_Event event{};
    event.type = down ? SDL_KEYDOWN : SDL_KEYUP;
    event.key.windowID = SDL_GetWindowID(screen);
    event.key.state = down ? SDL_PRESSED : SDL_RELEASED;
    event.key.keysym.sym = code;
    event.key.keysym.scancode = SDL_GetScancodeFromKey(code);
    if (SDL_PushEvent(&event) != 1) {
        fail("push_event");
        return;
    }
    keyDown = down ? code : SDLK_UNKNOWN;
    keyTick = ticks;
}

#ifndef BARONY_PS3_DEBUG_PROFILE
std::vector<SDL_Keycode> editKeys;
size_t editIndex;
std::string initialName;
Step afterEdit;

void edit(Field& field, std::vector<SDL_Keycode> keys, Step next) {
    editKeys = std::move(keys);
    editIndex = 0;
    afterEdit = next;
    field.select();
    advance(Step::EditField);
    key(SDLK_SPACE);
}

std::vector<SDL_Keycode> seedKeys() {
    std::vector<SDL_Keycode> keys{SDLK_DELETE, SDLK_UP};
    int x = 0;
    for (char digit : std::to_string(seed)) {
        int target = (digit - '0' + 9) % 10;
        while (x != target) {
            bool right = (target + 10 - x) % 10 <= 5;
            keys.push_back(right ? SDLK_RIGHT : SDLK_LEFT);
            x = (x + (right ? 1 : 9)) % 10;
        }
        keys.push_back(SDLK_SPACE);
    }
    keys.push_back(SDLK_p);
    return keys;
}
#endif

bool press(const char* frameName, const char* action, Step next) {
    auto menu = MainMenu::main_menu_frame;
    auto frame = menu ? menu->findFrame(frameName) : nullptr;
    auto button = frame ? frame->findButton(action) : nullptr;
    if (!button || !button->getCallback() || button->isDisabled() || button->isInvisible()
        || button->isToBeDeleted() || frame->isToBeDeleted()) {
        return false;
    }
    button->activate();
    advance(next);
    return true;
}

Uint32 hashTiles() {
    Uint32 hash = 2166136261u;
    for (size_t i = 0; i < size_t(map.width) * map.height * MAPLAYERS; ++i) {
        Uint32 value = map.tiles[i];
        for (unsigned byte = 0; byte < 4; ++byte) {
            hash = (hash ^ (value & 0xffu)) * 16777619u;
            value >>= 8;
        }
    }
    return hash;
}
#ifdef BARONY_PS3_DEBUG_PROFILE
#if !defined(BARONY_NATIVE_GAME) && !defined(NDEBUG)
#include "labyrinth_probe.hpp"
#endif
// Opt-in walk variant for an isolated copy of a single-player save. Use
// the real skills UI and level loader, without timed screenshot readbacks.
struct TransitionProbe {
    bool enabled = false;
    CombatProbe combat;
    std::string button;
    Uint32 sourceSeed = 0;
    enum Phase { Baseline, Opening, Skills, Closing, Loading, Destination } phase = Baseline;
    bool reopened = false;
    bool stressBars = false;
    unsigned bars = 0;
    Clock::time_point started{};
    unsigned frame = 0, samples = 0;

    void selectSave() {
        if (button.empty()) {
#if !defined(BARONY_NATIVE_GAME) && !defined(NDEBUG)
            if (auto* f = std::fopen("/app_home/bar-probe.txt", "rb")) {
                stressBars = barony::debug::requested(f);
                std::fclose(f);
            }
            if (!labyrinth.configure() || (labyrinth.enabled && stressBars)) return fail("probe_config");
#endif
            for (int i = 0; i < SAVE_GAMES_MAX; ++i) {
                if (!saveGameExists(true, i)) continue;
                const auto info = getSaveGameInfo(true, i);
                if (info.gamekey != seed) continue;
                if (!button.empty()) return fail("probe_ambiguous_save");
                button = "savegame" + std::to_string(i);
                walk.first = info.dungeon_lvl;
                sourceSeed = info.mapseed;
            }
            if (button.empty()) return fail("probe_missing_save");
        }
        press("subwindow", button.c_str(), Step::Confirm);
    }

    void start(Phase next) {
        phase = next;
        samples = 0;
        started = Clock::now();
        frame = barony::metrics::detail::recorder.frameNumber();
    }

    bool sample(const char* event, unsigned count) {
        const auto now = Clock::now();
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(now - started).count();
        if (us < 1000000) return false;
        const unsigned current = barony::metrics::detail::recorder.frameNumber();
        char info[192];
        snprintf(info, sizeof info, "event=%s lv=%d seed=%u a=%u f=%u us=%llu fps10=%u",
            event, currentlevel, unsigned(mapseed), unsigned(list_Size(&stats[0]->FOLLOWERS)),
            current - frame, (unsigned long long)us, unsigned((current - frame) * 10000000ull / us));
        barony::platform::milestone("progress", true, info);
        started = now;
        frame = current;
        return ++samples >= count;
    }

    void update() {
        if (phase == Loading && (loading || loadnextlevel || fadealpha || currentlevel == walk.first)) return;
        const bool landed = phase == Loading || phase == Destination;
        if (intro || loading || secretlevel || multiplayer != SINGLE || splitscreen || uniqueGameKey != seed ||
            currentlevel != walk.first + int(landed) || (!landed && mapseed != sourceSeed) ||
            !players[0] || !players[0]->entity || !stats[0] || stats[0]->HP <= 0 ||
            !map.width || !map.height || !map.tiles || !map.entities->first) return fail("probe_floor");
#if !defined(BARONY_NATIVE_GAME) && !defined(NDEBUG)
        if (labyrinth.enabled) return labyrinth.update();
#endif
        auto& sheet = players[0]->skillSheet;
        switch (phase) {
        case Baseline:
            if (started == Clock::time_point{}) start(Baseline);
            if (!sample("baseline", 1)) return;
            start(Opening);
            sheet.openSkillSheet();
            break;
        case Opening:
        case Skills:
            if (!sheet.bSkillSheetOpen) return fail("probe_closed");
            if (!sheet.skillFrame || sheet.skillFrame->isDisabled() || sheet.skillFrame->isInvisible() ||
                !sheet.bSkillSheetEntryLoaded || sheet.skillsFadeInAnimationY < 0.999) {
                if (phase == Skills || Clock::now() - started > std::chrono::seconds(5))
                    return fail("probe_hidden");
                return;
            }
            if (phase == Opening) {
                const auto us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - started).count();
                const unsigned current = barony::metrics::detail::recorder.frameNumber();
                char info[128];
                snprintf(info, sizeof info, "slide=%s start=%u f=%u us=%llu",
                    reopened ? "repeat" : "first", frame, current - frame, (unsigned long long)us);
                barony::platform::milestone("progress", true, info);
                if (reopened) {
                    sheet.closeSkillSheet();
                    start(Closing);
                    break;
                }
                start(Skills);
            }
            if (!sample("skills", 2)) return;
            sheet.closeSkillSheet();
            start(Closing);
            break;
        case Closing:
            if (sheet.bSkillSheetOpen || !players[0]->shootmode || gamePaused) return fail("probe_close");
            if (!reopened) {
                // Let the closed sheet actually reset the slide before retrying.
                if (sheet.skillsFadeInAnimationY > 0.0 ||
                    barony::metrics::detail::recorder.frameNumber() - frame < 6) return;
                reopened = true;
                start(Opening);
                sheet.openSkillSheet();
                break;
            }
            if (stressBars) {
                // Exercise the actual world-bar compositor without changing
                // any actor or inserting a synthetic bar into the active list.
                auto& hud = players[0]->hud;
                if (!hud.enemyBarFrame) return fail("probe_no_bar");
                if (!bars) barony::platform::memory("progress");
                for (unsigned i = 0; i < 8; ++i) {
                    const int hp = 100 + 3 * (bars % 256);
                    const int prior = hp + 12 * (1 + bars / 256);
                    EnemyHPDamageBarHandler::EnemyHPDetails bar(
                        players[0]->entity->getUID(), hp, 1000, prior, "Slime", false);
                    bar.animator.foregroundValue = hp;
                    bar.animator.backgroundValue = prior;
                    bar.animator.animateTicks = ticks;
                    hud.updateEnemyBar2(hud.enemyBarFrame, &bar);
                    if (!bar.worldTexture || !bar.barState.valid) return fail("probe_bar_upload");
                    ++bars;
                }
                if (!(bars % 512)) barony::platform::memory("progress");
                if (bars < 1536) break;
#ifdef BARONY_PS3_CONTENT_INDEX
                // Check the queued bytes without decoding or warming the live texture.
                const char* key = "images/ui/HUD/lvluptext.png";
                const char* root = PHYSFS_getRealDir(key);
                char path[256];
                std::uint32_t size = 0;
                const int n = root ? std::snprintf(path, sizeof path, "%s/%s", root, key) : 0;
                if (n <= 0 || n >= int(sizeof path) ||
                    barony_lookup(path, path, sizeof path, &size) != BARONY_FILE ||
                    !size || barony::ui::hudIcons.find(path).size != size)
                    return fail("probe_levelup_prefetch");
#endif
                barony::platform::milestone("progress", true, "event=bars updates=1536");
            }
            barony::platform::milestone("progress", true, "event=descend");
            loadnextlevel = true;
            start(Loading);
            break;
        case Loading:
            floorHash = hashTiles();
            barony::platform::milestone("progress", true, "event=arrived");
            start(Destination);
            break;
        case Destination:
            if (gamePaused || fadealpha || loadnextlevel) return fail("probe_interrupted");
            if (combat.active) {
                const auto previous = samples;
                const bool done = sample("combat", 4);
                if (samples != previous) combat.report();
                if (done) advance(Step::Quit);
            } else if (sample("destination", 2)) {
                if (combat.begin()) start(Destination);
                else advance(Step::Quit);
            }
            break;
        }
    }
} probe;
#endif
#include "lan.hpp"
}

bool begin() {
#ifdef BARONY_PS3_DEBUG_PROFILE
    seed=barony::platform::testSeed();
    phase=barony::platform::testName();
    if (phase == "walk") {
        if (auto* marker = std::fopen("/app_home/transition-probe.txt", "rb")) {
            probe.enabled = barony::debug::requested(marker);
            std::fclose(marker);
        }
    }
    if (phase == "nativesave") phase = "floor";
    if (phase == "nativereload") phase = "reload";
    soak.configure(phase);
    actions.enabled = phase == "actions";
    survival.nativeDeath = phase == "nativedeath";
#ifndef BARONY_NATIVE_GAME
    if (survival.nativeDeath) return false;
#endif
    survival.enabled = phase == "survival" || survival.nativeDeath;
    walk.battle.enabled = phase == "battle";
    walk.expedition.enabled = phase == "detour" || phase == "citadel" || walk.battle.enabled;
    walk.enabled = phase == "walk" || phase == "journey" || survival.enabled || walk.expedition.enabled;
    if (phase == "journey" || survival.enabled || walk.expedition.enabled) {
        walk.first = 0;
        walk.destination = survival.enabled ? 1 : phase == "citadel" ? 20 : walk.expedition.enabled ? 3 : 11;
    }
    if (walk.expedition.enabled) {
        walk.expedition.detour = phase == "detour" ? 2 : 0;
        walk.earlyAllies = walk.battle.enabled || (phase == "citadel" && seed == 613009);
        walk.expedition.role = CLASS_CLERIC;
    }
    split.enabled = phase == "split" || phase == "splitreload";
    if(!seed || seed>0x7fffffff) return false;
    usePad=true;
#else
    testPads = {&port, &split.second};
    std::ifstream request("reference.request");
    if (!(request >> run >> phase >> seed >> build) || run.size() != 32 ||
        run.find_first_not_of("0123456789abcdef") != std::string::npos ||
        build.size() != 64 || build.find_first_not_of("0123456789abcdef") != std::string::npos ||
        (phase != "new" && phase != "reload" && !isLan()) || seed == 0 || seed > 0x7fffffffu) {
        return false;
    }
    std::string mode;
    if (request >> mode) {
        if (mode != "pad" && mode != "padtext" && mode != "split" && mode != "quiet" && mode != "actions" &&
            mode != "walk" && mode != "journey" && mode != "survival" &&
            mode != "soak" && mode != "soaksmoke" &&
            mode != "expedition" && mode != "resume") return false;
        if (soak.configure(mode) && phase != "new") return false;
        actions.enabled = mode == "actions" && phase == "reload";
        walk.expedition.enabled = mode == "expedition";
        walk.expedition.resumed = mode == "resume";
        if (walk.expedition.enabled) {
            std::string className;
            if (phase != "new" || !(request >> className)) return false;
            if (className == "cleric-battle") {
                walk.expedition.role = CLASS_CLERIC;
                walk.battle.enabled = true;
                walk.earlyAllies = true;
            } else if (className == "cleric-pack") {
                walk.expedition.role = CLASS_CLERIC;
                walk.pack.enabled = true;
            } else if (className == "cleric-allies") {
                walk.expedition.role = CLASS_CLERIC;
                walk.earlyAllies = true;
            } else if (className == "cleric") walk.expedition.role = CLASS_CLERIC;
            else if (className == "ninja") walk.expedition.role = CLASS_NINJA;
            else if (className == "wizard") walk.expedition.role = CLASS_WIZARD;
            else if (className != "barbarian") return false;
        }
        walk.first = mode == "journey" || walk.expedition.enabled ? 0 : 1;
        walk.enabled = (mode == "walk" && phase == "reload") || (!walk.first && phase == "new");
        if (walk.expedition.resumed) {
            if (phase != "reload" || !(request >> walk.first) || walk.first < 2) return false;
            walk.enabled = true;
        }
        if (walk.expedition.extended() && !(request >> walk.expedition.detour)) return false;
        if (walk.enabled && (!(request >> walk.interval >> walk.destination) ||
                walk.interval < 1 || walk.interval > 5 || walk.destination < 3 ||
                int(walk.destination) <= walk.first || (walk.destination != 25 &&
                walk.destination > (walk.expedition.detour == 18 ? 24u : 20u)))) return false;
        if (walk.enabled && walk.destination == 25) {
            if (!walk.expedition.extended() || walk.expedition.detour || walk.first > 20) return false;
            walk.boss.enabled = true;
        }
        if (mode == "survival") {
            if (phase != "new") return false;
            survival.enabled = walk.enabled = true;
            walk.first = 0;
            walk.destination = 1;
        }
        quiet = mode == "quiet" && phase == "reload";
        split.enabled = mode == "split";
        barony::pad::typing::enabled = mode == "padtext";
        usePad = true;
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    }
    if (isLan() && mode != "pad") return false;
#endif
    if (soak.enabled) {
        walk.enabled = true;
        walk.first = 0;
        walk.destination = 1;
    }
    launched = changed = Clock::now();
#ifndef BARONY_PS3_DEBUG_PROFILE
    log("start");
#endif
    return true;
}

void afterFrame() {
#ifdef BARONY_PS3_DEBUG_PROFILE
    if (soak.enabled) {
        const auto& work=barony::metrics::engine::loop.work;
        soakExecuted+=work.ticks;
        soakDiscarded+=work.dropped;
    }
#endif
    const bool resume = phase == "reload" || phase == "splitreload" || phase == "quiet" ||
        phase == "tour" || phase == "actions" || phase == "walk" || soak.resume();
    const auto elapsed = Clock::now() - changed;
#ifdef BARONY_PS3_DEBUG_PROFILE
    const int timeout = walk.expedition.enabled && step == Step::Walk ? 300 : 180;
#else
    const int timeout = step == Step::Walk ? (int(walk.destination) - walk.first) * 60 +
        (walk.expedition.detour ? 360 : 0) + 5 :
        step == Step::SurvivalRun ? 120 : 45;
#endif
    const int limit = step == Step::SoakMove ? (soak.shortRun ? 60 : 510) : isLan() ? 300 : timeout;
    if (elapsed > std::chrono::seconds(limit) && step != Step::Splash &&
        !(step == Step::Quit && (phase == "quiet" || phase == "tour"))) {
        fail("step_timeout");
        return;
    }
    if (keyDown != SDLK_UNKNOWN) {
        if (step == Step::SplitInput) split.sample();
        Uint32 duration = keyDown == SDLK_w ? 8u : 2u;
        if (step == Step::Actions && actions.hold()) duration = TICKS_PER_SECOND / 2;
        if (ticks - keyTick >= duration ||
            (gamePaused && elapsed > std::chrono::milliseconds(60))) {
            key(keyDown, false, keyOwner);
        }
        return;
    }
    if (step == Step::Walk) {
        if (!assigned()) return fail("walk_controller");
#ifdef BARONY_PS3_DEBUG_PROFILE
        if (probe.enabled) return probe.update();
#endif
        const auto result = walk.update(port, [](const char* label) {
            if (!strcmp(label, "walk_floor")) {
                floorHash = hashTiles();
#ifdef BARONY_PS3_DEBUG_PROFILE
                // The wall timeout applies separately to each descent.
                changed = Clock::now();
                barony::platform::memory("progress");
#endif
            }
            log(label);
        });
        if (result == Navigation::Result::Failed) return fail(walk.error);
        if (soak.enabled && result == Navigation::Result::Complete) {
            if (!soak.checkSlot(seed)) return fail("soak_save_error");
            log("soak_save");
            advance(Step::SoakLeave);
            key(SDLK_p);
            return;
        }
        if (survival.enabled && result == Navigation::Result::Complete) {
            advance(Step::SurvivalRun);
            return;
        }
        if (result == Navigation::Result::Complete) advance(Step::Quit);
        return;
    }
    if (elapsed < std::chrono::milliseconds(160)) {
        return;
    }
    auto menu = MainMenu::main_menu_frame;
    switch (step) {
    case Step::Splash:
        log("first_frame");
        advance(Step::Title);
        if (usePad) {
            if (!port.attach()) return fail("pad_attach");
            if (split.enabled && !split.second.attach()) return fail("pad2_attach");
        } else if (introstage == -1) { key(SDLK_ESCAPE); }
        break;
    case Step::Title:
#ifdef BARONY_NATIVE_GAME
        if (survival.nativeDeath) {
            if (!menu || !menu->findFrame("start") || fadealpha != 0) break;
            // One unassigned DS3 press must both claim the pad and leave
            // the title. Never invoke the widget directly in this test.
            if (assigned()) return fail("title_pad_already_bound");
            log("title");
            advance(Step::Menu);
            key(SDLK_SPACE);
            break;
        }
#endif
        if (fadealpha == 0 && press("start", "button", Step::Menu)) {
            log("title");
        }
        break;
    case Step::Menu:
#ifdef BARONY_NATIVE_GAME
        if (survival.nativeDeath && elapsed > std::chrono::seconds(3)
            && (!assigned() || (menu && menu->findFrame("start"))))
            return fail("title_first_cross");
#endif
        // A clean profile presents a first-run tutorial choice above Play.
        if (press("binary_prompt", "cancel", Step::Menu) ||
            press("mono_prompt", "okay", Step::Menu)) break;
        if (press("buttons", "Play Game", Step::Play)) { log("menu"); }
        break;
    case Step::SoakMove: {
        if (!assigned()) return fail("soak_controller");
        using Command = Soak::Command;
        const auto action = soak.update(port, [](const char* stage) { log(stage); });
        if (action == Command::Fail) return fail(soak.error);
        if (action == Command::Wait) break;
        if (action == Command::Walk) {
            advance(Step::Walk);
        } else {
            advance(Step::SoakMove);
            key(action == Command::Pause ? SDLK_p : SDLK_TAB);
        }
        break;
    }
    case Step::SoakLeave:
        if (gamePaused && press("buttons", "Quit to Main Menu", Step::SoakConfirm))
            log("soak_leave");
        break;
    case Step::SoakConfirm:
        if (press("binary_prompt", "okay", Step::Menu)) {
            ++soak.cycle;
            walk = Navigation{};
            walk.enabled = !soak.resume();
            walk.first = soak.resume() ? 1 : 0;
            walk.destination = 1;
        }
        break;
    case Step::Play:
        if (resume) { press("play_game_window", "continue", Step::Continue); }
        else { press("play_game_window", "new", Step::NewGame); }
        break;
    case Step::NewGame:
        if (isLan()) { advance(Step::Lan); break; }
        press("local_or_network_window", "local", Step::Lobby);
        break;
    case Step::Lan:
        runLan();
        break;
    case Step::Continue:
#ifdef BARONY_PS3_DEBUG_PROFILE
        if (probe.enabled) return probe.selectSave();
#endif
        press("subwindow", "savegame0", Step::Confirm);
        break;
    case Step::Confirm:
        press("binary_prompt", "okay", Step::Lobby);
        break;
    case Step::Lobby:
        if (menu && menu->findFrame("lobby") && menu->findFrame("card0")) {
            if (resume && loadingsavegame != seed) { return fail("wrong_save"); }
            log("lobby");
            advance(split.enabled ? Step::SplitLogin : resume ? Step::Floor : Step::Create);
            key(SDLK_SPACE);
        }
        break;
    case Step::SplitLogin:
        if (!assigned() || !MainMenu::isPlayerSignedIn(0)) break;
        if (inputs.hasController(1) || MainMenu::isPlayerSignedIn(1)) return fail("split_duplicate_login");
        log("p1_login");
        advance(Step::SplitReady);
        key(SDLK_SPACE, true, 1);
        break;
    case Step::SplitReady:
        if (!split.pair(port)) break;
        if (resume) {
            log("p2_login");
            advance(Step::Floor);
        } else if (MainMenu::isPlayerSignedIn(1) && stats[1] && stats[1]->name[0] &&
                   press("card1", "ready", Step::Create)) {
            log("p2_login");
        }
        break;
    case Step::Create:
        if (MainMenu::isPlayerSignedIn(0) && stats[0] && stats[0]->name[0]) {
#ifdef BARONY_NATIVE_GAME
            if (survival.nativeDeath) {
                auto card = menu ? menu->findFrame("card0") : nullptr;
                auto sub = card ? card->findFrame("subframe") : nullptr;
                if (sub && !sub->isToBeDeleted() && sub->findButton("wizard")) {
                    // Never press Ready or the covered class button while
                    // the previous click is still opening the selector.
                    static bool retried = false;
                    if (elapsed > std::chrono::seconds(2)) {
                        auto choice = sub->findButton("wizard");
                        if (retried || !choice->isSelected() || choice->isDisabled())
                            return fail("wizard_not_confirmed");
                        retried = true;
                        barony::platform::log("BNY_WIZARD confirm retry\n");
                        advance(Step::Create);
                        key(SDLK_SPACE);
                    }
                    break;
                }
            }
#endif
            bool changeClass = survival.enabled && client_classes[0] != CLASS_WIZARD;
            changeClass |= walk.expedition.enabled && client_classes[0] != walk.expedition.role;
            if (changeClass) {
                auto card = menu ? menu->findFrame("card0") : nullptr;
                auto button = card ? card->findButton("class") : nullptr;
                if (!button || button->isDisabled()) break;
                button->select();
                advance(Step::ChooseClass);
                key(SDLK_SPACE);
                break;
            }
#ifndef BARONY_PS3_DEBUG_PROFILE
            if (barony::pad::typing::enabled) {
                auto card = menu ? menu->findFrame("card0") : nullptr;
                auto name = card ? card->findField("name") : nullptr;
                if (!name || !assigned()) break;
                initialName = stats[0]->name;
                edit(*name, {SDLK_DELETE, SDLK_SPACE, SDLK_ESCAPE}, Step::CheckCancel);
                break;
            }
#endif
            gameModeManager.currentSession.seededRun.setup(std::to_string(seed));
            if (press("card0", "ready", Step::Start)) { log("character"); }
        }
        break;
    case Step::Actions: {
        if (!assigned()) return fail("action_pad");
#ifdef BARONY_PS3_DEBUG_PROFILE
        // The RSX capture runs on the next presentation. Keep the prompt
        // visible until that frame has been read, then submit Cross.
        static bool pendingPress = false;
        if (pendingPress) {
            pendingPress = false;
            if (!players[0] || players[0]->worldUI.uidForActiveTooltip != actions.target)
                return fail("prompt_changed");
            advance(Step::Actions);
            key(SDLK_SPACE);
            break;
        }
#endif
        auto command = actions.next([](const char* label) {
            if (!strcmp(label, "action_ladder")) floorHash = hashTiles();
            log(label);
        });
        if (command == ActionTest::Command::Fail) return fail(actions.error);
        advance(command == ActionTest::Command::Done ? Step::Quit : Step::Actions);
        if (command == ActionTest::Command::Press) {
#ifdef BARONY_PS3_DEBUG_PROFILE
            pendingPress = true;
#else
            key(SDLK_SPACE);
#endif
        }
        break;
    }
    case Step::ChooseClass: {
        auto card = menu ? menu->findFrame("card0") : nullptr;
        auto sub = card ? card->findFrame("subframe") : nullptr;
        const auto* name = survival.enabled ? "wizard" : "cleric";
#ifndef BARONY_PS3_DEBUG_PROFILE
        if (walk.expedition.role == CLASS_NINJA) name = "ninja";
        if (walk.expedition.role == CLASS_WIZARD) name = "wizard";
#endif
        auto button = sub ? sub->findButton(name) : nullptr;
        if (!button || button->isDisabled()) break;
        button->select();
#ifdef BARONY_NATIVE_GAME
        if (survival.nativeDeath) {
            // New class art can take longer than a DS3 tap. Keep a neutral
            // report for several ticks after the selection actually appears.
            static Uint32 selectedAt = 0;
            if (!selectedAt) selectedAt = ticks;
            if (ticks - selectedAt < TICKS_PER_SECOND / 2) break;
        }
#endif
        advance(Step::Create);
        key(SDLK_SPACE);
        break;
    }
    case Step::SurvivalRun: {
        if (!assigned()) return fail("survival_controller");
        const auto result = survival.update(port, [](const char* label) {
            if (!strcmp(label, "survival_restart")) floorHash = hashTiles();
            log(label);
        });
        if (result == Survival::Result::Failed) return fail(survival.error);
        if (result == Survival::Result::Complete) {
#ifdef BARONY_SLOW_PROBE
            if (survival.nativeDeath) runSlowProbe();
#endif
            advance(Step::Quit);
        }
        break;
    }
#ifndef BARONY_PS3_DEBUG_PROFILE
    case Step::EditField:
        if (!barony::pad::typing::active) return fail("keyboard_closed");
        if (!editIndex && afterEdit == Step::CheckCancel) log("pad_keyboard");
        key(editKeys[editIndex++]);
        advance(editIndex == editKeys.size() ? afterEdit : Step::EditField);
        break;
    case Step::CheckCancel: {
        if (barony::pad::typing::active || !stats[0] || stats[0]->name != initialName)
            return fail("cancel_modified_name");
        log("pad_cancel");
        auto card = menu ? menu->findFrame("card0") : nullptr;
        auto name = card ? card->findField("name") : nullptr;
        if (!name) return fail("name_field");
        // Clear, type P, shift, add as, delete s, type d and Start to accept.
        edit(*name, {SDLK_DELETE, SDLK_LEFT, SDLK_SPACE, SDLK_LSHIFT, SDLK_RIGHT,
             SDLK_DOWN, SDLK_SPACE, SDLK_RIGHT, SDLK_SPACE, SDLK_BACKSPACE,
             SDLK_RIGHT, SDLK_SPACE, SDLK_p}, Step::CheckName);
        break;
    }
    case Step::CheckName:
        if (barony::pad::typing::active || !stats[0] || strcmp(stats[0]->name, "Pad"))
            return fail("name_not_applied");
        if (press("card0", "game_settings", Step::SelectSeed)) log("pad_name");
        break;
    case Step::SelectSeed: {
        auto card = menu ? menu->findFrame("card0") : nullptr;
        auto field = card ? card->findField("seed") : nullptr;
        if (field) edit(*field, seedKeys(), Step::CheckSeed);
        break;
    }
    case Step::CheckSeed:
        if (barony::pad::typing::active ||
            gameModeManager.currentSession.seededRun.seedString != std::to_string(seed))
            return fail("seed_not_applied");
        log("pad_seed");
        advance(Step::Ready);
        key(SDLK_ESCAPE);
        break;
    case Step::Ready:
        if (press("card0", "ready", Step::Start)) log("character");
        break;
#endif
    case Step::Start:
        if (!intro && !loading && players[0]->entity && fadealpha == 0) {
            if (currentlevel != 0 || uniqueGameKey != seed || multiplayer != SINGLE) {
                return fail("wrong_start");
            }
            if (walk.enabled && walk.first == 0) {
                if (!assigned() || !map.tiles || !map.width || !map.height || secretlevel)
                    return fail("journey_start");
                floorHash = hashTiles();
                log("start_map");
                if (soak.enabled && !soak.start(floorHash)) return fail("soak_slot");
                advance(soak.enabled ? Step::SoakMove : Step::Walk);
                break;
            }
            log("start_map");
            // Exercise the normal level transition and generation code. This
            // request deliberately bypasses walking to the ladder on floor 0.
            loadnextlevel = true;
            advance(Step::Descend);
        }
        break;
    case Step::Descend:
        if (currentlevel == 1 && !loading) { advance(Step::Floor); }
        break;
    case Step::Floor:
        if (intro || loading || !players[0]->entity || fadealpha != 0) { break; }
        if (usePad && !assigned()) return fail("pad_unassigned");
        if (currentlevel != walk.first || secretlevel || uniqueGameKey != seed || !mapseed
            || !map.width || !map.height || !map.tiles || !map.entities->first
            || stats[0]->HP <= 0 || !stats[0]->inventory.first) {
            return fail("wrong_floor");
        }
        if (split.enabled && !split.world(port)) return fail("split_floor");
        floorHash = hashTiles();
        if (resume) {
            if (soak.enabled && !soak.checkSlot(seed)) return fail("soak_resume_error");
#ifdef BARONY_PS3_DEBUG_PROFILE
            if (probe.enabled) {
                log("probe_reload");
                advance(Step::Walk);
                break;
            }
#endif
            log("reload");
#ifndef BARONY_PS3_DEBUG_PROFILE
            reloadTick = ticks;
#endif
            if (walk.enabled) {
                advance(Step::Walk);
                break;
            }
            if (actions.enabled) {
                advance(Step::Actions);
                break;
            }
            advance(Step::Quit);
        } else {
            log("floor");
            if (split.enabled) {
                advance(Step::SplitInput);
                break;
            }
            x = players[0]->entity->x;
            y = players[0]->entity->y;
            advance(Step::Move);
            key(SDLK_w);
        }
        break;
    case Step::SplitInput: {
        const auto picked = splitPick.next([](const char* label) { log(label); });
        if (picked == SplitPickTest::Result::Fail) return fail(splitPick.error);
        if (picked == SplitPickTest::Result::Wait) break;
        using Action = SplitTest::Action;
        const auto action = split.next(port, [](const char* label) { log(label); });
        if (action == Action::Wait) break;
        advance(Step::SplitInput);
        switch (action) {
        case Action::MoveOne: key(SDLK_w); break;
        case Action::MoveTwo: key(SDLK_w, true, 1); break;
        case Action::InventoryTwo: key(SDLK_TAB, true, 1); break;
        case Action::CrossOne: key(SDLK_SPACE); break;
        case Action::CrossTwo: key(SDLK_SPACE, true, 1); break;
        case Action::Done: advance(Step::Inventory); key(SDLK_TAB); break;
        case Action::Fail: return fail(split.error);
        case Action::Wait: break;
        }
        break;
    }
    case Step::Move:
        if (!players[0]->entity || (players[0]->entity->x == x && players[0]->entity->y == y)) {
            return fail("no_movement");
        }
        log("movement");
        if (usePad) {
            advance(Step::Pause);
            key(SDLK_p);
            break;
        }
        advance(Step::Inventory);
        key(SDLK_TAB);
        break;
    case Step::Pause:
        if (!gamePaused) break;
        log("pause");
        advance(Step::Resume);
        key(SDLK_p);
        break;
    case Step::Resume:
        if (gamePaused) break;
        log("resume");
        port.detach();
        advance(Step::Disconnect);
        break;
    case Step::Disconnect:
        if (inputs.hasController(0)) break;
        log("disconnect");
        if (!port.attach()) return fail("pad_reattach");
        advance(Step::Reconnect);
        break;
    case Step::Reconnect:
        advance(Step::Reassign);
        key(SDLK_SPACE);
        break;
    case Step::Reassign:
        if (!assigned() || gamePaused) break;
        log("reconnect");
        advance(Step::Inventory);
        key(SDLK_TAB);
        break;
    case Step::Inventory:
        if (!players[0]->shootmode && !gamePaused) {
            if (split.enabled && (!split.world(port) || !players[1]->shootmode))
                return fail("split_inventory_leak");
            auto item = stats[0]->weapon;
            if (!item) { return fail("no_loadout"); }
            equipment = item->type;
            log("inventory");
            useItem(item, 0);
            advance(Step::Equip);
        }
        break;
    case Step::Equip:
        if (equipment < 0 || stats[0]->weapon) { return fail("still_equipped"); }
        log("interaction");
        advance(Step::Save);
        break;
    case Step::Save: {
        if (savegameCurrentFileIndex != 0 || saveGame() != 0 || !saveGameExists(true)) {
            return fail("write");
        }
        const auto saved = getSaveGameInfo(true, 0);
        if (saved.gamekey != seed || saved.mapseed != mapseed || saved.dungeon_lvl != currentlevel
            || saved.players.empty() || saved.players[0].stats.HP != stats[0]->HP) {
            return fail("readback");
        }
        if (split.enabled && (saved.players.size() < 2 || !saved.players_connected[1] ||
            saved.players[1].stats.HP != stats[1]->HP)) return fail("split_readback");
        log("save");
        advance(Step::Quit);
        break;
    }
    case Step::Quit:
#ifdef BARONY_PS3_DEBUG_PROFILE
        if (phase == "tour" && runTraversal()) return;
        if (phase == "quiet") {
            static bool finished = false;
            if (!finished) {
                finished = !holdQuiet();
                // The final capture is queued for the next presentation.
                return;
            }
        }
#else
        if (quiet) {
            if (intro || loading || gamePaused || !assigned() || currentlevel != 1 ||
                !stats[0] || stats[0]->HP <= 0 || !players[0]->entity)
                return fail("quiet_interrupted");
            if (sampleStart == Clock::time_point{}) {
                if (elapsed < std::chrono::seconds(3) || ticks - reloadTick < 120u) return;
                log("quiet_begin");
                sampleStart = Clock::now(); // exclude the first readback from timing
                return;
            }
            ++quietFrames;
            if (Clock::now() - sampleStart < std::chrono::seconds(30)) return;
            log("quiet_end");
        }
#endif
        log("quit_request");
        if (split.enabled) split.second.detach();
        port.detach();
        mainloop = 0;
        break;
    }
}
}
