"""Compare PS3 tile, chunk and minimap visibility with the desktop algorithms."""

from pathlib import Path
import subprocess
import tempfile


FIXTURE = r"""
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <random>
#include <set>
#include <vector>
#include "platform/ps3/spu/abi.h"
#include "platform/ps3/spu/kernel.h"
#include "platform/ps3/spu/opacity.h"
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
#include "platform/ps3/voxel_batch.hpp"
// Replace the hardware mailbox and DMA only. Run the production snapshot,
// worker kernels, tie checks and fallback, including a delayed mask signal.
namespace barony::spu {
enum Mode { Normal, Unavailable, Rejected, Timeout, TooManyTies, WrongTie };
Mode mode;
alignas(128) unsigned char src[inputBytes], dst[outputBytes];
bool pending, publish;
unsigned rawJobs, largeJobs, consumed;
bool ready() { return !pending && mode!=Unavailable; }
void* input() { return src; }
const void* output() { return dst; }
bool done() { return pending; }
bool maskReady() { return pending && publish; }
bool finish(unsigned) {
    assert(pending);
    pending=false;
    return mode!=Timeout;
}
bool submit(unsigned count,unsigned bytes,unsigned result,const void* params,unsigned length) {
    assert(ready() && count==1 && length==sizeof(ViewParams));
    if(mode==Rejected) return false;
    const auto& p=*static_cast<const ViewParams*>(params);
    const unsigned cells=p.w*p.h, padded=(cells+15)&~15u;
    assert(bytes==offsetof(ViewInput,blocked)+(p.rawTiles ? 0 : padded));
    const unsigned chunks=((p.w+3)/4)*((p.h+3)/4);
    assert(result==((offsetof(ViewOutput,visible)+cells+chunks+15)&~15u));
    assert(bytes<=BARONY_SPU_CHUNK && result<=BARONY_SPU_CHUNK);
    ViewInput in{};
    std::memcpy(&in,src,bytes);
    if(p.rawTiles) {
        assert(p.rawTiles==int(cells) && padded<=VIEW_TILE_LIMIT);
        std::vector<int32_t> tiles(3*padded);
        std::memcpy(tiles.data(),src+VIEW_RAW,12*padded);
        barony_opacity(tiles.data(),in.blocked,padded,p.transparent);
        barony_neighbors(in.blocked,dst+VIEW_RAW,cells,p.h);
        if(mode==Normal) ++rawJobs;
    } else {
        assert(padded>VIEW_TILE_LIMIT);
        if(mode==Normal) ++largeJobs;
    }
    auto* out=::new (dst) ViewOutput;
    std::memset(out->visible+cells,0xff,chunks);
    barony_kernel(&in,out,count,0,params);
    if(mode==Timeout || mode==TooManyTies || mode==WrongTie) {
        // An all-zero mask cannot be valid. The camera tile is always visible.
        std::memset(out->visible,0,cells);
        out->ambiguous=mode==TooManyTies ? VIEW_TIES+1 : mode==WrongTie;
        out->ties[0]=(p.x<<16)|(p.y<<8); // camera tile incorrectly marked behind
    }
    pending=true;
    publish=false;
    return true;
}
}
#include "draw.inc"
}

void checkWorker(view_t& cam,const bool* expected,ppu::barony::spu::Mode mode) {
    namespace spu=ppu::barony::spu;
    const unsigned cells=map.width*map.height;
    const unsigned chunks=((map.width+3)/4)*((map.height+3)/4);
    spu::mode=mode;
    // An unfinished ceiling prediction must retire before the next
    // camera can reuse the shared worker input and output buffers.
    auto& voxels=ppu::barony::render::roof::voxelBatch;
    if(mode==spu::Normal && cells<=VIEW_CELLS) {
        assert(!spu::pending && !voxels.pending);
        voxels.submitted=1;
        voxels.pending=spu::pending=true;
    }
    std::fill_n(cam.vismap,cells,false);
    spu::beginVisibility(map,cam);
    assert(!voxels.pending);
    const bool sent=cells<=VIEW_CELLS && mode!=spu::Unavailable && mode!=spu::Rejected;
    assert(spu::pending==sent && !spu::tileMask(map,cam));
    assert(!spu::takeChunkMask(map,cam,chunks));
    spu::publish=true;
    const auto* mask=spu::tileMask(map,cam);
    assert(bool(mask)==(sent && cells<=VIEW_TILE_LIMIT));
    if(mask) {
        const auto blocked=[&](unsigned i){return unsigned(i>=cells || stock::testTileOccludes(map,i*3));};
        for(unsigned i=0;i<cells;++i)
            assert(mask[i]==(blocked(i)|(blocked(i+1)<<1)|(blocked(i+map.height)<<2)|
                              (blocked(i-1)<<3)|(blocked(i-map.height)<<4)));
    }
    spu::finishVisibility(map,cam);
    assert(!spu::pending && !spu::tileMask(map,cam));
    assert(!std::memcmp(cam.vismap,expected,cells));
    // Reuse DMA memory before drawing. Only an accepted snapshot may survive.
    std::memset(spu::dst,0xff,sizeof(spu::dst));
    const auto* flags=spu::takeChunkMask(map,cam,chunks);
    if(flags) {
        assert(sent && mode==spu::Normal);
        ++spu::consumed;
        unsigned index=0;
        for(int x=0;x<map.width;x+=4) for(int y=0;y<map.height;y+=4) {
            bool visible=false;
            for(int i=x;i<std::min(x+4,map.width);++i)
                for(int j=y;j<std::min(y+4,map.height);++j)
                    visible |= expected[i*map.height+j];
            assert(flags[index++]==visible);
        }
        assert(index==chunks);
    }
    assert(!spu::takeChunkMask(map,cam,chunks));
}

void checkChunkReuse(view_t& cam) {
    namespace spu=ppu::barony::spu;
    spu::mode=spu::Normal;
    auto run=[&] { spu::beginVisibility(map,cam); spu::finishVisibility(map,cam); };
    // A 1x1 level always has one visible chunk and no uncertain cone tests.
    run();
    const auto* flags=spu::takeChunkMask(map,cam,1);
    assert(flags && flags[0]==1);
    auto other=map;
    run();
    assert(!spu::takeChunkMask(other,cam,1));
    run();
    assert(!spu::takeChunkMask(map,cameras[1],1));
    run();
    assert(!spu::takeChunkMask(map,cam,2)); // appended custom chunk
    run();
    ppu::occlusionCulling(map,cam);
    assert(!spu::takeChunkMask(map,cam,1));
    run();
    spu::mode=spu::Rejected;
    run();
    assert(!spu::takeChunkMask(map,cam,1));
}

int main() {
    namespace spu=ppu::barony::spu;
    std::mt19937 random(1409);
    constexpr int dim = MINIMAP_MAX_DIMENSION;
    static bool a[dim*dim], b[dim*dim];
    static Sint8 ma[dim][dim], mb[dim][dim];
    static Sint32 tiles[dim*dim*MAPLAYERS];
    auto& cam = cameras[0];
    int cases = 0;
    for (int n = 0; n <= 320; ++n) {
        const int w = n==320 ? 120 : n < 4 ? 1 : n < 8 ? dim : 2 + random()%79;
        const int h = n==320 ? 120 : n < 2 ? 1 : n < 8 ? dim : 2 + random()%79;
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
            checkWorker(cam,a,spu::Normal);
            if(!n && !pass) checkChunkReuse(cam);
            if(n==12 || n==320)
                for(auto mode:{spu::Unavailable,spu::Rejected,spu::Timeout,spu::TooManyTies,spu::WrongTie})
                    checkWorker(cam,a,mode);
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
    assert(spu::rawJobs && spu::largeJobs);
    assert(spu::consumed>cases/2);
    std::printf("Matched %u accepted 4x4 chunk masks\n",spu::consumed);
    std::printf("Checked %u raw and %u precomputed worker jobs plus PPU fallback paths\n",
                spu::rawJobs,spu::largeJobs);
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
            subprocess.run(["g++", "-I", str(root), "-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                            "-Wno-sign-compare", "-ffp-contract=off", *flags, "test.cpp", "-o", "probe"],
                           cwd=tmp, check=True)
            subprocess.run(["./probe"], cwd=tmp, check=True)
