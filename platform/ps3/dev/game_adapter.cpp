#include "game_adapter.hpp"
#include "../gpu/gpu.hpp"
#include "../spu/dispatch.hpp"
#include "../ui/cache.hpp"
#include "../storage/startup.hpp"
#include "../audio/mixer.hpp"
#include "src/engine/voxel_mesh.hpp"
#include "src/engine/live_memory.hpp"
#include "src/main.hpp"
#include "src/game.hpp"
#include "src/net.hpp"
#include "src/entity.hpp"
#include "src/player.hpp"
#include "src/stat.hpp"
#include "src/scores.hpp"
#include "src/mod_tools.hpp"
#include "src/ui/MainMenu.hpp"
#include "src/interface/interface.hpp"
#include "src/interface/consolecommand.hpp"
#include "src/magic/magic.hpp"
#ifdef __PPU__
#include <sys/process.h>
#include <sys/systime.h>
#endif
#include <climits>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace barony::dev {
namespace {
#ifdef __PPU__
struct Memory { unsigned total, available; };
int query(Memory* m) {
    // Same LV2 user-memory counters as the game and its frame profiler.
    lv2syscall1(352, (u64)m);
    return_to_user_prog(s32);
}
#endif

const char* state() {
    if (loading || loadnextlevel) return "loading";
    if (!initialized) return "starting";
    if (intro) return "menu";
    return gamePaused ? "paused" : "playing";
}

// Follow map names rather than assuming every five levels form one region.
// Secret maps, bosses and custom maps do not follow that progression.
const char* region(const char* name) {
    static constexpr struct { const char* prefix; const char* region; } names[] = {
        {"Start Map", "Start"}, {"Mages Guild", "Mages Guild"},
        {"The Mines", "Mines"}, {"Minetown", "Mines"}, {"The Gnomish Mines", "Mines"},
        {"The Swamp", "Swamp"}, {"The Temple", "Swamp"},
        {"The Labyrinth", "Labyrinth"}, {"The Minotaur Maze", "Labyrinth"},
        {"The Ruins", "Ruins"}, {"The Mystic Library", "Ruins"},
        {"Underworld", "Underworld"}, {"Hell", "Hell"},
        {"Caves", "Caves"}, {"Cockatrice Lair", "Caves"},
        {"Citadel", "Citadel"}, {"Sanctum", "Citadel"},
        {"The Fortress", "Fortress"}, {"The Keep", "Keep"},
        {"Tutorial ", "Tutorial"}
    };
    if (!std::strncmp(::map.filename, "fortress", 8)) return "Fortress";
    if (!std::strncmp(::map.filename, "keep", 4)) return "Keep";
    for (const auto& entry : names)
        if (!std::strncmp(name, entry.prefix, std::strlen(entry.prefix))) return entry.region;
    return secretlevel ? "Secret" : "Unknown";
}

Stat* localStats() {
    if (clientnum < 0 || clientnum >= MAXPLAYERS || client_disconnected[clientnum] ||
        !players[clientnum] || !players[clientnum]->isLocalPlayer()) return nullptr;
    return ::stats[clientnum];
}

bool canChangeCheats() {
    // The engine also uses SINGLE for local split-screen. Only change
    // flags in an ordinary solo run with a live, fully initialized actor.
    if (!initialized || !mainloop || loading || loadnextlevel || intro || gamePaused ||
        fadeout || fadealpha || victory || multiplayer != SINGLE || splitscreen ||
        gameModeManager.getMode() != GameModeManager_t::GAME_MODE_DEFAULT ||
        gameModeManager.currentSession.challengeRun.isActive() || MainMenu::isCutsceneActive())
        return false;
    const auto* s = localStats();
    const auto* actor = s ? players[clientnum]->entity : nullptr;
    return actor && s->HP > 0 && actor->behavior == &actPlayer && actor->skill[2] == clientnum;
}

enum class Gate { Status, Exit, Display, Cheats, Single, Host };
struct Action {
    const char* name;
    Gate gate;
    int low = -1, high = -1;
};
constexpr Action commands[] = {
    {"/status", Gate::Status},
    {"/xmb", Gate::Exit},
    {"/showfps", Gate::Display}, {"/showgametimer", Gate::Display},
    {"/nolightflicker", Gate::Display}, {"/hidestatusicons", Gate::Display},
    {"/colorblind", Gate::Display}, {"/muteping", Gate::Display},
    {"/fps", Gate::Display, 30, 60}, {"/fov", Gate::Display, 40, 100},
    {"/crosshair", Gate::Display, 0, 11},
    {"/cheats", Gate::Cheats, 0, 1},
    {"/god", Gate::Single}, {"/buddha", Gate::Single}, {"/noclip", Gate::Single},
    {"/heal", Gate::Single}, {"/mana", Gate::Single}, {"/levelup", Gate::Host}
};

constexpr const Action* parse(const char* input, int& number) {
    if (!input || *input != '/') return nullptr;
    unsigned n = 0;
    while (n <= 96 && input[n]) ++n;
    if (n > 96) return nullptr;
    const std::string_view text(input, n);
    const auto space = text.find(' ');
    const auto token = text.substr(0, space);
    for (const auto& cmd : commands) {
        if (token != cmd.name) continue;
        if (cmd.low < 0) return space == text.npos ? &cmd : nullptr;
        if (space == text.npos) return nullptr;
        const auto arg = text.substr(space + 1);
        if (arg.empty() || arg.size() > 3 || (arg.size() > 1 && arg[0] == '0')) return nullptr;
        number = 0;
        for (const char c : arg) {
            if (c < '0' || c > '9') return nullptr;
            number = number * 10 + c - '0';
        }
        return number >= cmd.low && number <= cmd.high ? &cmd : nullptr;
    }
    return nullptr;
}

constexpr bool accepts(const char* input) {
    int value = 0;
    return parse(input, value) != nullptr;
}
static_assert(accepts("/status") && accepts("/heal") && accepts("/levelup"));
static_assert(accepts("/xmb") && !accepts("/xmb 1") && !accepts("/xmb;quit"));
static_assert(accepts("/fov 100") && !accepts("/fov 101") && !accepts("/fov 39"));
static_assert(accepts("/fps 30") && accepts("/fps 60") && !accepts("/fps 61"));
static_assert(accepts("/crosshair 0") && accepts("/crosshair 11") && !accepts("/crosshair 12"));
static_assert(accepts("/cheats 0") && accepts("/cheats 1") && !accepts("/cheats 2"));
static_assert(!accepts("/cheats") && !accepts("/cheats 01") && !accepts("/cheats 1;god"));
static_assert(!accepts("/svflags 1") && !accepts("/god;quit") && !accepts("/mana 1"));
static_assert(!accepts("/fov  50") && !accepts("/fps 030") && !accepts("/status\n"));
#ifdef BARONY_PS3_DEBUG_PROFILE
unsigned poolSamples = 0, poolMicros = 0, slowestPoolMicros = 0;
#endif
void samplePools(PoolStats& p) {
#if defined(BARONY_PS3_DEBUG_PROFILE) && defined(__PPU__)
    const auto before = sysGetSystemTime();
#endif
    // Only read fixed-size counters. Walking Newlib's free lists here would
    // take the allocator lock and compete with the loading and audio threads.
    const auto& images = ui::images.stats();
    const auto& text = ui::text.stats();
    p.images = images.cpu;
    p.text = text.cpu;
    p.names = images.names + text.names;
    p.voxels = voxels::store.stats().resident;
    p.entities = memory::entityBytes();
    p.stats = memory::statBytes();
    p.map = ::map.tiles ? ::map.width * ::map.height * MAPLAYERS * sizeof(*::map.tiles) : 0;
    p.spells = AOEIndicators_t::residentPixels;
    p.audio = audio::effectBankBytes();
    p.saves = storage::workspaceBytes();
    p.rimages = images.rsx;
    p.rtext = text.rsx;
    p.valid = true;
#if defined(BARONY_PS3_DEBUG_PROFILE) && defined(__PPU__)
    const unsigned elapsed = unsigned(sysGetSystemTime() - before);
    ++poolSamples;
    poolMicros += elapsed;
    if (elapsed > slowestPoolMicros) slowestPoolMicros = elapsed;
#endif
}
} // namespace

#ifdef BARONY_PS3_DEBUG_PROFILE
void reportPoolTimes() {
    if (poolSamples)
        std::printf("BNY_POOLS samples=%u total_us=%u max_us=%u\n",
                    poolSamples, poolMicros, slowestPoolMicros);
}
#endif

void sample(GameStats& out) {
    out = {};
    out.level = -1;
    out.spu_jobs = spu::jobs();
    out.ticks = ticks;
    const auto gpu = barony::gpu::stats();
    out.draws = gpu.draws;
    out.triangles = gpu.triangles;
    out.uploads = gpu.uploads;
    out.waits = gpu.waits;
    out.wait_us = gpu.waitUs;
    out.textures = gpu.textureBytes;
    out.rsx_used = gpu.localBytes;
    out.rsx_total = gpu.localCapacity;
#ifdef __PPU__
    Memory memory{};
    if (!query(&memory) && memory.available <= memory.total) {
        out.xdr_total = memory.total;
        out.xdr_free = memory.available;
    }
#endif
    std::snprintf(out.state, sizeof out.state, "%s", state());
    // Loading can replace map storage and the actor lists asynchronously.
    if (!initialized || loading || loadnextlevel) return;
    samplePools(out.pools);
    if (intro) return;
    out.level = currentlevel;
    out.seed = mapseed;
    out.secret = secretlevel;
    out.cheats = (svFlags & SV_FLAG_CHEATS) != 0;
    out.cheats_control = canChangeCheats();
    for (unsigned i = 0; i < sizeof ::map.name && i+1 < sizeof out.map && ::map.name[i]; ++i) {
        const unsigned char c = ::map.name[i];
        out.map[i] = c >= 32 && c <= 126 && c != '"' && c != '\\' ? char(c) : '?';
    }
    std::snprintf(out.region, sizeof out.region, "%s", region(out.map));
    if (const auto* s = localStats()) {
        out.hp = s->HP;
        out.max_hp = s->MAXHP;
        out.mp = s->MP;
        out.max_mp = s->MAXMP;
    }
}

bool execute(const char* command, char* response, unsigned capacity) {
    if (!response || !capacity) return false;
    const auto reply = [&](bool ok, const char* message) {
        std::snprintf(response, capacity, "%s", message);
        return ok;
    };
    int number = 0;
    const auto* cmd = parse(command, number);
    if (!cmd) return reply(false, "Unsupported command or arguments");
    if (cmd->gate == Gate::Status) {
        std::snprintf(response, capacity, "%s tick %u", state(), unsigned(ticks));
        return true;
    }
    if (!initialized || loading || loadnextlevel) return reply(false, "Game not ready");
    if (cmd->gate == Gate::Exit) {
        // Same orderly teardown as an EXIT_GAME event. Let the current
        // frame finish before settings, profile, audio and RSX shutdown.
        if (!mainloop) return reply(false, "Already exiting");
        mainloop = 0;
        return reply(true, "Returning to XMB");
    }
    if (cmd->gate == Gate::Cheats) {
        if (!canChangeCheats()) return reply(false, "Requires active solo gameplay in a normal run");
        // Latch the same conduct and score consequences as scores.cpp now,
        // even when enable and disable arrive before the next game tick.
        // Normal saves retain these markers. Leave the menu defaults alone.
        if (number || (svFlags & SV_FLAG_CHEATS)) {
            conductGameChallenges[CONDUCT_CHEATS_ENABLED] = 1;
            gameStatistics[STATISTICS_DISABLE_UPLOAD] = 1;
        }
        if (number) {
            svFlags |= SV_FLAG_CHEATS;
            return reply(true, "Cheats on. Achievements disabled for this run");
        }
        svFlags &= ~SV_FLAG_CHEATS;
        godmode = buddhamode = noclip = false;
        return reply(true, "Cheats off. Run history preserved");
    }
    if (cmd->gate != Gate::Display) {
        if (intro || gamePaused) return reply(false, "Requires active gameplay");
        if (!(svFlags & SV_FLAG_CHEATS)) return reply(false, "Cheats disabled");
        if (multiplayer != SINGLE && !(multiplayer == SERVER && cmd->gate == Gate::Host))
            return reply(false, "Not permitted in this session");
        const auto* s = localStats();
        const auto* actor = s ? players[clientnum]->entity : nullptr;
        if (!actor || s->HP <= 0 || actor->behavior != &actPlayer || actor->skill[2] != clientnum)
            return reply(false, "Requires living local player");
        if (cmd->gate == Gate::Host && s->EXP > INT_MAX - 100)
            return reply(false, "Experience limit reached");
        // The three upstream toggles also log chat messages. Apply just the
        // same switch here, with no message, file or packet side effects.
        bool* toggle = !std::strcmp(cmd->name, "/god") ? &godmode
                     : !std::strcmp(cmd->name, "/buddha") ? &buddhamode
                     : !std::strcmp(cmd->name, "/noclip") ? &noclip : nullptr;
        if (toggle) {
            *toggle = !*toggle;
            return reply(true, *toggle ? "Enabled" : "Disabled");
        }
    }
    // The console never receives untrusted text. Rebuild the exact command
    // from the closed table and a checked integer, without saving history.
    const char* registered = FindConsoleCommand(cmd->name, 0);
    if (!registered || std::strcmp(registered, cmd->name)) return reply(false, "Unavailable");
    char action[32];
    if (cmd->low < 0) std::snprintf(action, sizeof action, "%s", cmd->name);
    else std::snprintf(action, sizeof action, "%s %d", cmd->name, number);
    consoleCommand(action);
    return reply(true, "Applied");
}
}
