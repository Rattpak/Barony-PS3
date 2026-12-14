"""Compare complete PS3 visibility and minimap outputs with the desktop algorithms."""

from pathlib import Path
import subprocess
import tempfile


FIXTURE = r"""
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <set>
#include <vector>
using Uint32 = uint32_t;
using Uint64 = uint64_t;
using Sint32 = int32_t;
using Sint8 = int8_t;
using real_t = double;
constexpr int OBSTACLELAYER = 1, MAPLAYERS = 3, TRANSPARENT_TILE = 246;
constexpr int CLIPNEAR = 2, CLIPFAR = 4000, MAXPLAYERS = 4, MINIMAP_MAX_DIMENSION = 128;
constexpr real_t PI = 3.14159265358979323846;
Uint32 fov = 60;
struct map_t { int width, height; Sint32* tiles; const char* name; const char* filename; } map;
struct view_t { real_t x, y, ang; int winw, winh; bool* vismap; } cameras[MAXPLAYERS];
struct vec4_t { float x, y, z, w; };
std::vector<vec4_t> lightmaps[MAXPLAYERS+1];
int sgn(real_t x) { return (x > 0) - (x < 0); }
bool sequential, parallel;
int rays, batch;
template<class T> struct ConsoleVariable {
    const char* name;
    T value;
    ConsoleVariable(const char* n, T v) : name(n), value(v) {}
    T operator*() const {
        if (!strcmp(name, "/raycast_write_outs_sequentially")) return sequential;
        if (!strcmp(name, "/raycast_multithread")) return parallel;
        if (!strcmp(name, "/raycast_num")) return rays;
        if (!strcmp(name, "/raycast_num_per_job")) return batch;
        return value;
    }
};
struct ConsoleCommand { template<class F> ConsoleCommand(const char*, const char*, F) {} };
constexpr int MESSAGE_DEBUG = 1;
void messageLocalPlayers(int, const char*, ...) {}
namespace barony_tasks {
template<class T> struct Result { T value; T get() {return std::move(value);} };
template<class F, class I> auto start(F f, I i) {
    return Result<decltype(f(std::move(i)))>{f(std::move(i))};
}
}
namespace stock {
#include "draw.inc"
}
#define BARONY_PS3
namespace ppu {
#include "draw.inc"
}

int main() {
    std::mt19937 random(1409);
    constexpr int dim = MINIMAP_MAX_DIMENSION;
    static bool a[dim*dim], b[dim*dim];
    static Sint8 ma[dim][dim], mb[dim][dim];
    static Sint32 tiles[dim*dim*MAPLAYERS];
    auto& cam = cameras[0];
    int cases = 0;
    for (int n = 0; n < 320; ++n) {
        const int w = n < 4 ? 1 : n < 8 ? dim : 2 + random()%79;
        const int h = n < 2 ? 1 : n < 8 ? dim : 2 + random()%79;
        map = {w, h, tiles, (n%3 == 1) ? "Caves" : "Labyrinth", (n%3 == 2) ? "fortress" : ""};
        auto& lights = lightmaps[1];
        lights.resize(w*h);
        const int scene = (n/4)%6;
        for (int i = 0; i < w*h; ++i) {
            auto layer = [&]{ return int(random()%5 == 0 ? TRANSPARENT_TILE : random()%6); };
            tiles[3*i] = scene < 4 ? 1 : layer();
            tiles[3*i+2] = scene < 4 ? 5 : layer();
            switch (scene) {
                case 0: tiles[3*i+1] = 0; break;
                case 1: tiles[3*i+1] = random()%20 == 0 ? 11 : 0; break;
                case 2: tiles[3*i+1] = random()%5 == 0 ? 11 : 0; break;
                case 3: tiles[3*i+1] = (i/h)%5 == 0 && (i%h)%7 ? 11 : 0; break;
                case 4: tiles[3*i+1] = 11; break;
                default: tiles[3*i+1] = layer(); break;
            }
            lights[i] = {float(random()%3), float(random()%3), float(random()%3), 0};
        }
        fov = 55 + random()%55;
        cam = {n%5 == 1 ? 0.0 : n%5 == 2 ? w-0.01 : w*0.5,
               n%5 == 3 ? 0.0 : n%5 == 4 ? h-0.01 : h*0.5,
               (int(random()%40)-20)*PI/8, 1280, n%2 ? 720 : 960, a};
        // Reuse the same tile storage and camera after a wall changes.
        for (int pass = 0; pass < 2; ++pass) {
            auto& wall = tiles[3*(int(cam.x)*h + int(cam.y)) + 1];
            wall = pass ? 7 : 0;
            cam.vismap = a;
            stock::occlusionCulling(map, cam);
            cam.vismap = b;
            ppu::occlusionCulling(map, cam);
            if (memcmp(a,b,w*h)) {
                std::fprintf(stderr, "Visibility mismatch on map %d pass %d\n", n, pass);
                return 1;
            }
            sequential = n & 1;
            parallel = n & 2;
            rays = n%3 ? 100 : 77;
            batch = n%3 ? 50 : 19;
            for (bool color : {true, false}) {
                for (int i = 0; i < h; ++i) for (int j = 0; j < w; ++j) ma[i][j] = random()%5;
                memcpy(mb,ma,sizeof(ma));
                stock::raycast(cam,ma,color);
                ppu::raycast(cam,mb,color);
                if (memcmp(ma,mb,sizeof(ma))) {
                    std::fprintf(stderr, "Minimap mismatch on map %d pass %d color %d\n", n, pass, color);
                    return 1;
                }
            }
            ++cases;
        }
    }
    std::printf("Matched %d visibility grids and %d local/remote minimaps\n", cases, cases*2);
}
"""


def extract(src):
    start = src.index("void raycast(const view_t&")
    rays = src[start:src.index("\n/*---", start)]
    cone = src[src.index("struct ViewCone {"):src.index("\n};", src.index("struct ViewCone {")) + 3]
    start = src.index("bool behindCamera(const view_t&")
    visibility = src[start:src.index("float foverflow()", start)]
    # The reference reads a 64-bit value at a 12-byte stride. Use an
    # equivalent unaligned copy in that branch for the sanitizer run.
    visibility = visibility.replace("const Uint64& t0 = *(Uint64*)&map.tiles[index];",
                                    "Uint64 t0; memcpy(&t0, &map.tiles[index], sizeof t0);")
    return rays + cone + "\n" + visibility


if __name__ == "__main__":
    root = Path(__file__).resolve().parents[3]
    with tempfile.TemporaryDirectory() as tmp:
        Path(tmp, "draw.inc").write_text(extract((root / "src/draw.cpp").read_text()))
        Path(tmp, "test.cpp").write_text(FIXTURE)
        for flags in (["-O2"], ["-O1", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"]):
            subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                            "-Wno-sign-compare", "-ffp-contract=off", *flags, "test.cpp", "-o", "probe"],
                           cwd=tmp, check=True)
            subprocess.run(["./probe"], cwd=tmp, check=True)
