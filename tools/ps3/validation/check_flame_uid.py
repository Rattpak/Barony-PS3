"""Compare UID registration in the real desktop and PS3 flame spawn paths."""

from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]


def section(text, start, end):
    begin = text.index(start)
    return text[begin:text.index(end, begin)]


def implementation():
    shared, entity, flame = [
        (ROOT / "src" / name).read_text(encoding="utf-8")
        for name in ("entity_shared.cpp", "entity.cpp", "actflame.cpp")
    ]
    spawn = flame[flame.index("Entity* spawnFlame(Entity*"):]
    return (r"""
struct Entity {
    Uint32 uid;
    Node* mynode;
    void setUID(Uint32 new_uid);
} instance;
""" + section(entity, "void Entity::setUID(", "\n/*---") + r"""
Entity* newEntity(int, Uint32 pos, int* entlist, void*) {
    if (!pos) std::abort(); // Must still append.
    auto& uid = instance.uid;
    auto* mynode = instance.mynode = &particle;
""" + section(shared, "if ( entlist != nullptr && entlist == map.entities )", "behavior = nullptr;")
            + r"""
    return &instance;
}
void spawn(bool torch) {
    int sprite = 0;
""" + section(spawn, "#ifdef BARONY_PS3", "entity->parent =")
            + section(spawn, "if ( multiplayer != CLIENT )", "return entity;") + r"""
    if (torch) entity->setUID(-3);
    if (entity->uid != Uint32(-3)) std::abort();
}
""")


STUBS = r"""
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>
#include "platform/ps3/simulation/flame.hpp"
using Uint32 = uint32_t;
int list;
struct Node { int* list; } particle{&list}, old{&list};
struct { int* entities = &list; std::unordered_map<int32_t, Node*> entities_map; } map;
Uint32 entity_uids;
constexpr int CLIENT = 2;
int multiplayer;
bool loading, intro;
"""

TEST = r"""
int main() {
    int count = 0;
    for (int mode = 0; mode <= CLIENT; ++mode) {
        multiplayer = mode;
        for (int options = 0; options < 8; ++options) {
            loading = options & 1;
            intro = options & 2;
            for (Uint32 uid : {0u, 1u, 1234u, 0x80000000u, Uint32(-3), Uint32(-2), Uint32(-1)}) {
                for (int bindings = 0; bindings < 16; ++bindings) {
                    const auto run = [&](auto spawn) {
                        map.entities_map.clear();
                        entity_uids = uid;
                        if (bindings & 1) map.entities_map[uid] = &old;
                        if (bindings & 2) map.entities_map[-3] = &old;
                        if (bindings & 4) map.entities_map[-2] = &old;
                        if (bindings & 8) map.entities_map[0] = &old;
                        spawn(options & 4);
                        return std::make_pair(entity_uids, map.entities_map);
                    };
                    auto before = run(desktop::spawn);
                    if (before != run(ps3::spawn)) return 1;
                    ++count;
                }
            }
        }
    }
    std::printf("PASS %d flame UID cases including duplicate IDs and wrap\n", count);
}
"""


if __name__ == "__main__":
    code = implementation()
    with tempfile.TemporaryDirectory() as temp:
        source = Path(temp) / "flame.cpp"
        source.write_text(STUBS + "namespace desktop {\n" + code
                          + "}\n#define BARONY_PS3\nnamespace ps3 {\n" + code + "}\n" + TEST)
        binary = Path(temp) / "flame"
        subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-O2", "-I", ROOT,
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie",
                        source, "-o", binary], check=True)
        subprocess.run([binary], check=True)
