"""Check the PS3 entity fade state against the original per-camera map."""
from pathlib import Path
import subprocess
import tempfile

FIXTURE = r"""
#include <cassert>
#include <cstdlib>
#include <new>
#include "platform/ps3/view_dither.hpp"

unsigned allocations;
void* operator new(std::size_t n) {
    ++allocations;
    if (auto* p = std::malloc(n)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

struct view_t {};
using Uint32 = unsigned;
struct Entity {
    @fields@
};

int main() {
    view_t cameras[128];
    const unsigned before = allocations;
    Entity entity;
    auto& views = entity.dithering;
    auto& main = views[&cameras[0]];
    assert(!main.value && !main.lastUpdateTick);
    for (unsigned i = 0; i < 5000; ++i) {
        auto& d = views[&cameras[0]];
        assert(&d == &main);
        d.lastUpdateTick = i;
    }
    assert(allocations == before);

    // Split-screen, temporary UI views and map rehash must leave both
    // the first and subsequent references valid and independent.
    auto& second = views[&cameras[1]];
    std::unordered_map<view_t*, Entity::Dither> stock;
    stock[&cameras[0]] = main;
    for (unsigned i = 0; i < 4096; ++i) {
        auto* camera = &cameras[(i * 37) % 128];
        auto& expected = stock[camera];
        auto& actual = views[camera];
        assert(actual.value == expected.value && actual.lastUpdateTick == expected.lastUpdateTick);
        actual.value = expected.value = i % (Entity::Dither::MAX + 1);
        actual.lastUpdateTick = expected.lastUpdateTick = i;
    }
    assert(&main == &views[&cameras[0]] && &second == &views[&cameras[1]]);
    Entity other;
    other.dithering[nullptr].value = 3;
    assert(other.dithering[&cameras[0]].value == 0 && other.dithering[nullptr].value == 3);
}
"""

if __name__ == "__main__":
    root = Path(__file__).resolve().parents[3]
    source = (root / "src/entity.hpp").read_text()
    fields = source[source.index("struct Dither {"):source.index("vec4_t lightBonus;")]
    with tempfile.TemporaryDirectory() as tmp:
        Path(tmp, "test.cpp").write_text(FIXTURE.replace("@fields@", fields))
        for flags in (["-O2"], ["-O1", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"]):
            subprocess.run(["g++", "-I", str(root), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                            "-DBARONY_PS3", *flags, "test.cpp", "-o", "test"], cwd=tmp, check=True)
            subprocess.run(["./test"], cwd=tmp, check=True)
    print("PASS single-camera allocations, fade history, preview views and stable references")
