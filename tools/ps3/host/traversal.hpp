#pragma once
#include "src/prng.hpp"
#include <chrono>
#include <cstdio>

// Stress the real transition, generators, autosave, restore state and scene
// lifetime. Deliberately request normal descents, without claiming player
// navigation, a victory, or any physical controller actions.
namespace HostScenario {
inline bool runTraversal() {
    using namespace barony::platform;
    using Clock = std::chrono::steady_clock;
    static int expected = 1;
    static int settled = 0;
    static bool ready = false;
    static auto since = Clock::now();
    static unsigned first = 0;
    auto stop = [](const char* reason) {
        milestone("tour_failed",false,reason);
        mainloop = 0;
        return false;
    };
    const auto elapsed = Clock::now() - since;
    if (elapsed > std::chrono::seconds(120)) return stop("transition timeout");
    if (loading || fadealpha || loadnextlevel) return true;
    if (intro || secretlevel || gamePaused || multiplayer != SINGLE ||
        uniqueGameKey != testSeed() || skipLevelsOnLoad) return stop("unexpected session state");
    if (currentlevel != expected) {
        if (currentlevel == expected - 1 && elapsed < std::chrono::seconds(3)) return true;
        return stop("incorrect next level");
    }
    if (!players[0] || !players[0]->entity || !stats[0] || stats[0]->HP <= 0 ||
        !map.tiles || !map.width || !map.height || !map.entities || !map.entities->first)
        return stop("invalid map or player");
    if (ready) {
        if (expected == 11) return false;
        loadnextlevel = true;
        ++expected;
        settled = 0;
        ready = false;
        since = Clock::now();
        return true;
    }
    if (!settled) first = ticks;
    if (++settled < 16 || ticks-first < 50u) return true;
    BaronyRNG reference;
    reference.seedInteger(uint32_t(testSeed()));
    uint32_t next = 0;
    for (int j = 0; j <= expected; ++j) next = reference.rand();
    if (next != mapseed) return stop("map sequence diverged");
    const auto saved = getSaveGameInfo(true,0);
    if (saved.gamekey != testSeed() || saved.dungeon_lvl != expected ||
        saved.mapseed != mapseed || saved.players.empty() || saved.players[0].stats.HP <= 0)
        return stop("autosave readback mismatch");
    uint32_t tiles = 2166136261u;
    for (size_t n = 0; n < size_t(map.width)*map.height*MAPLAYERS; ++n) {
        uint32_t value = map.tiles[n];
        for (unsigned i = 0; i < 4; ++i, value >>= 8)
            tiles = (tiles ^ (value & 255u))*16777619u;
    }
    char summary[230];
    std::snprintf(summary,sizeof summary,
        "synthetic=1 level=%d key=%u mapseed=%u w=%u h=%u tiles=%u hp=%d saved=%d frames=%d ticks=%u ms=%llu",
        expected,unsigned(uniqueGameKey),unsigned(mapseed),unsigned(map.width),unsigned(map.height),
        unsigned(tiles),stats[0]->HP,int(saved.dungeon_lvl),settled,unsigned(ticks-first),
        (unsigned long long)std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
    milestone("tour_floor",true,summary);
    memory("progress");
    if (expected == 5) captureNext("region05");
    if (expected == 10) captureNext("region10");
    if (expected == 11) captureNext("region11");
    ready = true;
    return true;
}
} // namespace HostScenario
