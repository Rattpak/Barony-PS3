"""Exercise the game's flat spell movement with deterministic collision probes."""
from pathlib import Path
import subprocess
import tempfile


FIXTURE = r"""
#include <cassert>
#include <cmath>
#include <cstdio>
using real_t = double;
struct Entity {
    double x = 0, y = 0, vel_x = 0, vel_y = 0;
    void (*behavior)() = nullptr;
};
void actPlayer() {}
void actDoorFrame() {}
enum { HORIZONTAL = 1, VERTICAL = 2 };
struct hit_t { Entity* entity; int side; } hit;
Entity target;
int probes, blockedAt;
bool slideX, slideY;
bool barony_clear(double x, double y, Entity* my) {
    if (++probes < blockedAt || (slideX && y == my->y) || (slideY && x == my->x))
        return true;
    hit.entity = &target;
    return false;
}
#include "collision.inc"
bool step(Entity* my, bool halfSpeedCheck) {
    bool hitFromSide = false;
    #include "step.inc"
    return hitFromSide;
}
int main() {
    int oldMisses = 0;
    constexpr int count = 65536;
    for (int i = 0; i < count; ++i) {
        const double yaw = (2.0 * acos(-1.0) * i) / count;
        const double x = 4.0 * cos(yaw), y = 4.0 * sin(yaw);
        // The 1.05 Release PPU emitted these two orders for the same expression.
        if (sqrt(std::fma(x, x, y*y)) != sqrt(std::fma(y, y, x*x))) ++oldMisses;
        for (int half = 0; half < 2; ++half) {
            Entity spell{80, 80, x, y};
            probes = 0;
            blockedAt = (half ? 8 : 4);
            for (int tick = 0; tick < 3; ++tick) {
                assert(!step(&spell, half));
                assert(hit.entity == nullptr);
            }
            assert(step(&spell, half));
            assert(hit.entity == &target);
            assert(probes == blockedAt + 2);
        }
    }
    assert(oldMisses > 0);
    // Preserve ordinary movement distances and wall slides. A spell still
    // registers a hit when only one axis was blocked.
    for (int i = 0; i < 4; ++i) {
        slideX = i == 1;
        slideY = i == 2;
        blockedAt = i == 0 ? 10 : 1;
        probes = 0;
        Entity walker;
        const double distances[] = {5, 3, 4, 0};
        assert(clipMove(&walker.x, &walker.y, -3, 4, &walker) == distances[i]);
        const int sides[] = {0, VERTICAL, HORIZONTAL, 0};
        assert(hit.side == sides[i]);
        probes = 0;
        Entity spell{0, 0, -3, 4};
        assert(step(&spell, false) == (i != 0));
        assert(spell.x == walker.x && spell.y == walker.y);
        assert(hit.side == sides[i]);
    }
    // A hit on the first half step must not continue into the next step.
    Entity gate{80, 80, 6, 0};
    probes = 0;
    assert(step(&gate, true));
    assert(probes == 3 && hit.entity == &target && gate.x == 80 && gate.y == 80);
    Entity stationary;
    assert(!step(&stationary, false));
    std::printf("PASS %d headings, %d old false hits, 0 new false hits, full and half steps, slides\n",
                count, oldMisses);
}
"""


if __name__ == "__main__":
    root = Path(__file__).resolve().parents[3]
    collision = (root / "src/collision.cpp").read_text()
    begin = collision.index("enum class ClipMoveResult")
    end = collision.index("\n/*---", begin)
    magic = (root / "src/magic/actmagic.cpp").read_text()
    flat = magic.index("static ConsoleVariable<bool> cvar_magic_clip2(")
    move = magic.index("const real_t vel_x = halfSpeedCheck", flat)
    done = magic.index("\n\t\t\t\t}", move)
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp)
        (path / "collision.inc").write_text(collision[begin:end])
        (path / "step.inc").write_text(magic[move:done])
        (path / "test.cpp").write_text(FIXTURE)
        subprocess.run(["g++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "test.cpp", "-o", "test"],
                       cwd=path, check=True)
        subprocess.run(["./test"], cwd=path, check=True, timeout=10)
