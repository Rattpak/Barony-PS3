"""Compare both A* implementations on crowded, blocked and open rooms."""
from pathlib import Path
import subprocess
import tempfile


FIXTURE = r"""
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <queue>
#include <random>
#include <unordered_map>
#include <vector>
using Sint32 = int32_t;
using Uint32 = uint32_t;
struct Entity;
struct list_t;
#include "src/paths.hpp"
#include "platform/ps3/path_search.hpp"
#define STRAIGHTCOST 10
#define DIAGONALCOST 14
struct node_t {
    void* element;
    void (*deconstructor)(void*);
    size_t size;
    node_t* next;
};
struct list_t { node_t *first, *last; };
void defaultDeconstructor(void* p) { free(p); }
node_t* list_AddNodeFirst(list_t* list) {
    auto* node = new node_t{};
    node->next = list->first;
    return list->first = node;
}
struct { int width, height; } map;
bool loading = false, playerCheckPathToExit = false;
int lastGeneratePathTries;
int pathCheckObstacle(int, int, Entity*, Entity*) { std::abort(); }
uint64_t fingerprint;
#include "common.inc"
namespace stock {
#include "search.inc"
}
#define BARONY_PS3
namespace ppu {
#include "search.inc"
}
using Search = decltype(&stock::search);
struct Room {
    int width, height, limit, startX, startY, goalX, goalY;
    std::vector<int> tiles;
};
uint64_t run(const Room& room, Search search) {
    map = {room.width, room.height};
    fingerprint = 0;
    list_t* path = search(room.startX, room.startY, room.goalX, room.goalY,
                          room.limit, room.tiles.data());
    uint64_t result = (fingerprint * 31 + lastGeneratePathTries) * 2 + (path != nullptr);
    if (path) {
        while (auto* node = path->first) {
            auto& t = *static_cast<pathnode_t*>(node->element);
            result = result*131 + t.x*991 + t.y*43 + t.g*7 + t.h;
            path->first = node->next;
            node->deconstructor(node->element);
            delete node;
        }
        free(path);
    }
    return result;
}
int main() {
    std::mt19937 rng(371970);
    std::vector<Room> rooms;
    const int limits[] = {40, 200, 200, 200, 1000, 2000};
    for (int i = 0; i < 512; ++i) {
        int w = 24 + rng()%41, h = 24 + rng()%41;
        auto x = [&]{return int(2 + rng()%(w-4));};
        auto y = [&]{return int(2 + rng()%(h-4));};
        Room room{w, h, limits[i%6], x(), y(), x(), y(), std::vector<int>(w*h)};
        for (int u=1; u<w-1; ++u) for (int v=1; v<h-1; ++v)
            room.tiles[u*h+v] = rng()%100 >= 8u*unsigned(i%5);
        for (int actor=0; actor<16; ++actor) room.tiles[x()*h+y()] = 0;
        room.tiles[room.startX*h + room.startY] = 1;
        room.tiles[room.goalX*h + room.goalY] = i%4 != 0;
        rooms.push_back(std::move(room));
    }
    // Exercise long chains, tie-breaking and a search larger than a normal
    // combat path. Also exercise the original clamped map edge behavior.
    for (int size : {12, 120}) {
        Room room{size, size, size==12 ? 200 : 10000, 2, 2, size-2, size-2,
                  std::vector<int>(size*size,1)};
        room.tiles[room.goalX*size + room.goalY] = 0;
        rooms.push_back(std::move(room));
    }
    std::vector<uint64_t> expected;
    for (auto& room : rooms) expected.push_back(run(room,stock::search));
    auto bench = [&](Search search) {
        auto start = std::chrono::steady_clock::now();
        for (size_t i=0; i<rooms.size(); ++i)
            if (run(rooms[i],search) != expected[i]) {
                std::fprintf(stderr, "path mismatch at case %zu\n", i);
                std::abort();
            }
        return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    };
    double before=bench(stock::search), after=bench(ppu::search);
    std::printf("PASS %zu matching A* searches, expansion order, costs, paths and caps. "
                "Host reference %.3f ms, PS3 code %.3f ms\n", rooms.size(), before, after);
}
"""


if __name__ == "__main__":
    root = Path(__file__).resolve().parents[3]
    src = (root / "src/paths.cpp").read_text()
    common = src[src.index("Uint32 heuristic("):src.index("\n/*---", src.index("Uint32 heuristic("))]
    common += src[src.index("typedef std::pair<int, int> pairtype;"):src.index("static std::chrono", src.index("struct pair_hash"))]
    # Extract the production queue, expansion, scoring and retrace loops.
    # Supply the obstacle map and cap instead of constructing game actors.
    start = src.index("// here begins actual A* code:")
    loop = src.index("while (!queue.empty())", start)
    code = "list_t* search(int x1,int y1,int x2,int y2,int maxtries,const int* pathMap) {\n"
    code += src[start:src.index("int tries = 0;", start)] + "int tries=0;\n"
    code += src[loop:src.index("free(pathMap);", loop)]
    code += "lastGeneratePathTries=tries; return path;\n}\n"
    code += src[src.index("// expand search", loop):src.index("if (enableDebugKeys", loop)]
    code += src[src.index("const auto newNode =", loop):src.index("// path failed", loop)]
    code += "lastGeneratePathTries=tries; return nullptr;\n}\n"
    code = code.replace("if (pathnode.x == x2", "fingerprint=fingerprint*997+pathnode.x*47+pathnode.y*131+pathnode.g;"
                        "if (pathnode.x == x2")
    code = code.replace("my, target)", "nullptr, nullptr)")
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp)
        (out / "common.inc").write_text(common)
        (out / "search.inc").write_text(code)
        (out / "test.cpp").write_text(FIXTURE)
        for flags in (["-O2", "-DNDEBUG"], ["-O1", "-fsanitize=address,undefined", "-no-pie"]):
            subprocess.run(["g++", "-std=c++17", "-I", str(root), "-Wall", "-Wextra", "-Werror",
                            "-Wno-deprecated-copy", *flags, "test.cpp", "-o", "check"], cwd=out, check=True)
            subprocess.run(["./check"], cwd=out, check=True, timeout=40)
