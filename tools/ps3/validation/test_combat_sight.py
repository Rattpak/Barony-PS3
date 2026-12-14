"""Compare the PS3 and desktop line-of-sight paths with identical entities."""
from pathlib import Path
import subprocess
import tempfile


FIXTURE = r"""
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>
using real_t = double;
constexpr real_t PI = 3.14159265358979323846;
struct node_t { void* element; node_t* next; };
struct list_t { node_t* first; };
struct TileEntityListHandler {
    static const int kMaxMapDimension = 256;
    list_t gridEntities[kMaxMapDimension][kMaxMapDimension];
    list_t* getTileList(int,int);
    std::vector<list_t*> getEntitiesWithinRadius(int,int,int);
} TileEntityList;
list_t all{}, subset{};
struct { int width, height; list_t* entities; } map{48, 40, &all};
enum { PASSABLE, BLOCKSIGHT, INVISIBLE };
enum { CLIENT=2, SHOPKEEPER, MINOTAUR, BAT_SMALL, REVENANT_SKULL,
       MONSTER_ADORCISED_WEAPON, MOTH_SMALL, FLAME_ELEMENTAL };
int multiplayer;
float scale=4, *cvar_linetrace_smallcollision=&scale;
void actMonster() {} void actPlayer() {} void actDoor() {} void actIronDoor() {}
void actGate() {} void actParticleTimer() {} void actFurniture() {}
void actDaedalusShrine() {} void actSpriteWorldTooltip() {}
struct Stat { int type; };
struct Entity {
    real_t x, y, sizex, sizey;
    int id, parent, sprite;
    bool flags[3];
    void (*behavior)();
    Stat stats;
    Stat* getStats() { return &stats; }
    int getUID() { return id; }
    bool isUntargetableBat() { return id%7==3; }
    bool isDamageableCollider() { return id%17==4; }
    bool monsterIsTargetable(bool) { return !flags[PASSABLE] && id%29!=14; }
};
bool entityInsideEntity(Entity* a, Entity* b) { return a->id==b->id; }
bool useSmallCollision(Entity& a, Stat&, Entity& b, Stat&) { return a.id%3==b.id%3; }
#include "flags.inc"
namespace stock {
#include "sight.inc"
}
#define BARONY_PS3
namespace ppu {
#include "sight.inc"
}
#include "grid.inc"
#include "collision_tiles.inc"
struct Ray {
    Entity* actor;
    double x,y,angle;
    int flags;
    Entity* target;
    list_t* custom;
    int mode;
};
int main() {
    for (int r=-1; r<=9; ++r) for (int x : {-10, -1, 0, 1, 20, 254, 255, 256, 280})
        for (int y : {-2, 0, 3, 137, 255, 258}) {
            std::vector<list_t*> expected;
            for (int u=x-r; u<=x+r; ++u) for (int v=y-r; v<=y+r; ++v)
                if (auto* list = TileEntityList.getTileList(u,v)) expected.push_back(list);
            const auto actual = TileEntityList.getEntitiesWithinRadius(x,y,r);
            if (actual != expected) std::abort();
            if (r==2 && x==20 && y==137)
                std::printf("PASS 5x5 probe capacity %zu -> %zu\n",expected.capacity(),actual.capacity());
        }
    for (double x : {-80., -33., -16.5, -0.9, 0., 14.5, 16., 255., 4079., 4096., 4128.})
        for (int y = -64; y <= 4160; ++y) {
            const auto expected = TileEntityList.getEntitiesWithinRadius(int(x)>>4, y>>4, 2);
            const CollisionTiles nearby(x,y), client(x,y,true);
            if (!std::equal(expected.begin(), expected.end(), nearby.begin(), nearby.end())
                || client.end()-client.begin() != 1 || *client.begin() != map.entities) std::abort();
        }
    std::puts("PASS 46475 matching collision probes and client fallbacks");
    std::mt19937 rng(371970);
    Entity actors[640]{};
    node_t entries[640][3]{};
    for (int i=0; i<640; ++i) {
        Entity& e=actors[i];
        e.id = i;
        e.x = (rng()%(map.width*32))*.5;
        e.y = (rng()%(map.height*32))*.5;
        e.sizex = rng()%12;
        e.sizey = rng()%12;
        e.sprite = i%11==7 ? 1408 : i;
        e.flags[PASSABLE] = i%4==3;
        e.flags[INVISIBLE] = i%11==2;
        e.flags[BLOCKSIGHT] = i%3!=0;
        e.behavior = i%17==1 ? actIronDoor : i%13==2 ? actDoor : i%11==4 ? actGate :
            i%5==2 ? actFurniture : i%19==3 ? actParticleTimer : actMonster;
        if (i<20) {
            e.x = 350 + rng()%82;
            e.y = 280 + rng()%82;
            e.behavior = i==0 ? actPlayer : actMonster;
            e.flags[PASSABLE] = false;
            e.stats.type = i==18 ? MINOTAUR : 0;
        }
        if (i==19) e.behavior=actSpriteWorldTooltip;
        if (i==4) { e.x=actors[3].x; e.y=actors[3].y; } // distance tie
        auto add = [&](list_t& list, int slot) {
            entries[i][slot] = {&e, list.first};
            list.first = &entries[i][slot];
        };
        add(TileEntityList.gridEntities[int(e.x)>>4][int(e.y)>>4],0);
        add(all,1);
        if (i%4==0) add(subset,2);
        if (i%23==11) e.x+=24; // position updated before tile membership
    }
    std::vector<Ray> rays;
    for (int i=0; i<16384; ++i) {
        auto& a=actors[i%20];
        auto& b=actors[rng()%640];
        double x=a.x+(int(rng()%9)-4)*.5, y=a.y+(int(rng()%9)-4)*.5;
        const double corner = atan2(b.y-y+b.sizey,b.x-x-b.sizex);
        double angle = i%7==0 ? (int(rng()%16)-8)*PI*.5 :
                       i%3==1 ? corner+(int(rng()%3)-1)*1e-12 :
                       i%3==2 ? atan2(b.y-y,b.x-x) : (int(rng()%8192)-4096)*PI/1024;
        rays.push_back({&a,x,y,angle,i%13==1 ? LINETRACE_TELEKINESIS :
                i%20==19 ? LINETRACE_TOOLTIP_INTERACT : int(rng()%4),
                i%20==19 ? actors : i%3==0 ? &b : nullptr,
                i%61==0 ? &subset : nullptr, i%59==7 ? CLIENT : 0});
    }
    std::vector<Entity*> expected;
    auto bench = [&](auto fn, bool check) {
        const auto start=std::chrono::steady_clock::now();
        size_t i=0;
        for (const auto& r : rays) {
            multiplayer=r.mode;
            auto* hit=fn(r.actor,r.x,r.y,r.angle,r.flags,r.target,r.custom);
            if (check && hit!=expected[i]) {
                std::fprintf(stderr,"sight mismatch at %zu: expected %d got %d\n",
                             i, expected[i] ? expected[i]->id : -1, hit ? hit->id : -1);
                std::abort();
            }
            if (!check) expected.push_back(hit);
            ++i;
        }
        return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    };
    bench(stock::findEntityInLine,false);
    double before=bench(stock::findEntityInLine,true);
    double after=bench(ppu::findEntityInLine,true);
    std::printf("PASS %zu matching visibility checks. Host reference %.3f ms, PS3 code %.3f ms\n",
                rays.size(),before,after);
}
"""


if __name__ == "__main__":
    root = Path(__file__).resolve().parents[3]
    src = (root / "src/collision.cpp").read_text()
    header = (root / "src/collision.hpp").read_text()
    entity = (root / "src/entity.cpp").read_text()
    grid_start = entity.index("list_t* TileEntityListHandler::getTileList(")
    grid_end = entity.index("/* returns list of entities within a radius around entity", grid_start)
    tiles = src.index("class CollisionTiles {")
    tiles_end = src.index("\n};", tiles) + 3
    flags = "\n".join(line for line in header.splitlines() if line.startswith("#define LINETRACE_"))
    begin = src.index("Entity* findEntityInLine(")
    end = src.index("\n/*---", begin)
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp)
        (out / "flags.inc").write_text(flags)
        (out / "grid.inc").write_text(entity[grid_start:grid_end])
        (out / "collision_tiles.inc").write_text(src[tiles:tiles_end])
        (out / "sight.inc").write_text(src[begin:end])
        (out / "test.cpp").write_text(FIXTURE)
        for mode in (["-O2", "-DNDEBUG"], ["-O1", "-fsanitize=address,undefined", "-no-pie"]):
            subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                            *mode, "test.cpp", "-o", "check"], cwd=out, check=True)
            subprocess.run(["./check"], cwd=out, check=True, timeout=40)
