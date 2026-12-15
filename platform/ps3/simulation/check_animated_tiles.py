"""Compare both animated tile loops against the desktop implementation."""
from pathlib import Path
import re
import subprocess
import tempfile

SRC = Path(__file__).resolve().parents[3] / "src"

STUBS = r"""
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <set>
#include <vector>
constexpr double PI = 3.14159265358979323846;
constexpr int MAXPLAYERS = 4, CLIENT = 2;
enum { PASSABLE, SPRITE, NOUPDATE, UPDATENEEDED, UNCLICKABLE };
struct Map {
    unsigned width, height;
    std::vector<int> tiles;
    std::set<int> liquidSfxPlayedTiles;
    int entities;
} map;
struct Player { bool isLocalPlayer() const { return true; } } player, *players[]{&player};
struct Camera { std::vector<bool> vismap; } cameras[1];
bool client_disconnected[MAXPLAYERS]{false, true, true, true};
bool gamePaused, gameloopFreezeEntities, intro, bubbles, useVis;
bool *cvar_lava_bubbles_enabled = &bubbles, *cvar_lava_use_vismap = &useVis;
const bool lavatiles[]{false, true, false, false};
const bool swimmingtiles[]{false, false, true, false};
struct Animated {
    unsigned reads;
    bool operator[](int id) { ++reads; return id != 0; }
} animatedtiles;
unsigned ticks, entity_uids;
int multiplayer;
using Events = std::vector<std::array<int, 4>>;
Events events;
struct {
    std::mt19937 rng;
    unsigned rand(int index) {
        auto n = rng() & 0xffff;
        events.push_back({0, int(ticks), index, int(n)});
        return n;
    }
} local_rng;
void playSoundPosLocal(int x, int y, int sound, int volume) {
    events.push_back({sound, x, y, volume});
}
void actGib() {}
struct Entity {
    void (*behavior)();
    double x, y, z, vel_x, vel_y, vel_z, yaw, pitch, roll, fskill[4];
    bool ditheringDisabled, flags[5];
    int sizex, sizey;
    void setUID(int id) { events.push_back({id, int(x), int(y), int(entity_uids)}); }
} particle;
Entity* newEntity(int, int, int, void*) {
    if (multiplayer != CLIENT) ++entity_uids;
    particle = {};
    return &particle;
}
"""

TEST = r"""
using Visit = void (*)();
auto run(Visit visit, bool optimized) {
    map.liquidSfxPlayedTiles.clear();
    entity_uids = 401;
    events.clear();
    local_rng.rng.seed(777);
    for (unsigned i = 0; i < 460; ++i) {
        ticks = i - 60; // include unsigned wrap, then run two sound periods
        gamePaused = i % 79 == 3;
        gameloopFreezeEntities = i % 11 == 1;
        bubbles = i % 13 != 7;
        useVis = i % 17 < 6;
        intro = i % 23 == 0;
        animatedtiles.reads = 0;
        visit();
        auto count = map.width * map.height;
        auto expected = !optimized ? count * MAPLAYERS : (count + 39 - ticks % 40) / 40;
        if (animatedtiles.reads != (gamePaused ? 0 : expected)) std::abort();
    }
    return std::make_pair(events, map.liquidSfxPlayedTiles);
}
int main() {
    std::mt19937 rng(1729);
    for (auto [width, height] : {std::pair{1u,1u}, {40u,1u}, {1u,41u}, {39u,40u},
        {43u,39u}, {47u,41u}, {48u,48u}, {23u,83u}, {255u,256u}}) {
        map.width = width;
        map.height = height;
        map.tiles.resize(width * height * MAPLAYERS);
        for (auto& tile : map.tiles) tile = rng() % 4;
        cameras[0].vismap.resize(width * height);
        for (unsigned i = 0; i < width * height; ++i) cameras[0].vismap[i] = rng() % 2;
        for (int mode : {0,1,CLIENT}) {
            multiplayer = mode;
            const auto before = run(mode == CLIENT ? desktop1 : desktop0, false);
            if (before != run(mode == CLIENT ? console1 : console0, true)) return 1;
        }
    }
    std::puts("PASS 12420 tile ticks, matching RNG calls, sounds, particles and played tiles");
}
"""


def main():
    game = (SRC / "game.cpp").read_text()
    code = STUBS
    for name, source in (("TICKS_PER_SECOND", "game.hpp"), ("MAPLAYERS", "main.hpp")):
        value = re.search(r"#define\s+" + name + r"\s+(\d+)", (SRC / source).read_text())[1]
        code += f"#define {name} {value}\n"
    blocks = game.split("// animate tiles\n")[1:]
    assert len(blocks) == 2
    for target in ("desktop", "console"):
        if target == "console":
            code += "#define BARONY_PS3\n"
        for i, block in enumerate(blocks):
            # Record the requesting tile as well as every random result.
            body = block[:block.index("\n\t\t\t}\n") + 5]
            code += f"void {target}{i}() {{\n" + body.replace("local_rng.rand()", "local_rng.rand(index)") + "\n}\n"
    with tempfile.TemporaryDirectory() as temp:
        source = Path(temp) / "tiles.cpp"
        source.write_text(code + TEST)
        exe = source.with_suffix("")
        subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Wno-sign-compare", "-Werror",
                        "-O2", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                        "-no-pie", source, "-o", exe], check=True)
        subprocess.run([exe], check=True)


if __name__ == "__main__":
    main()
