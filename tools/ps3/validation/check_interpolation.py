"""Compile the real frame interpolator on Linux and compare each state bit for bit."""

from pathlib import Path
import subprocess
import tempfile


SRC = Path(__file__).resolve().parents[3] / "src"


def section(source, start, end):
    begin = source.index(start)
    return source[begin:source.index(end, begin)]


STUBS = r"""
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>
using Uint32 = uint32_t;
using Uint64 = uint64_t;
using real_t = double;
constexpr int MAXPLAYERS = 4, TICKS_PER_SECOND = 50;
constexpr double PI = 3.14159265358979323846;
int fpsLimit = 60;
double fps = 10;
Uint32 ticks = 1, nowMs = 0;
Uint32 SDL_GetTicks() { return nowMs; }
void preciseSleep(double) { std::abort(); }
template<class T> struct ConsoleVariable {
    T value;
    ConsoleVariable(const char*, T v) : value(v) {}
    T& operator*() { return value; }
};
struct Entity;
struct view_t;
#define BARONY_PS3
"""

MAP = r"""
using T = TimerExperiments;
struct Entity {
    T::EntityStates lerpCurrentState, lerpPreviousState, lerpRenderState;
    double x, y, lerp_ox, lerp_oy;
    bool bUseRenderInterpolation;
};
struct node_t { void* element; node_t* next; };
struct List { node_t* first; } list;
struct { List* entities; } map{&list};
"""

TRIAL = r"""
template<typename U> void dump(const U& value) { fwrite(&value, sizeof value, 1, stdout); }
int main() {
    static_assert(sizeof(T::EntityStates) == 18 * sizeof(double));
    std::mt19937 random(709);
    auto populate = [&](T::EntityStates& state) {
        for (auto* axis : {&state.x, &state.y, &state.z, &state.yaw, &state.pitch, &state.roll}) {
            axis->acceleration = random() * 0.001;
            axis->velocity = (int(random() % 5000) - 2500) / 7.;
            axis->position = (int(random() % 19) - 9) * PI;
        }
    };
    for (auto& camera : T::cameraCurrentState) { populate(camera); }
    Entity entities[73]{};
    node_t links[73]{};
    for (int i = 0; i < 73; ++i) {
        auto& e = entities[i];
        e.x = i; e.y = -i;
        populate(e.lerpCurrentState);
        populate(e.lerpPreviousState);
        links[i] = {&e, list.first};
        list.first = &links[i];
    }
    // Zero, one and several integration steps, varying remainders, clamped frames.
    for (int iteration = 0; iteration < 8; ++iteration) {
        for (int elapsed : {0, 1, 8, 17, 16, 25, 26, 34, 55, 60, 100, 125}) {
            nowMs += elapsed;
            for (auto& e : entities) { e.bUseRenderInterpolation = random() % 4 != 0; }
            frame();
            dump(T::timepoint.time_since_epoch().count());
            dump(T::accumulator.count());
            dump(T::cameraCurrentState); dump(T::cameraPreviousState); dump(T::cameraRenderState);
            for (auto& e : entities) {
                dump(e.lerpCurrentState); dump(e.lerpPreviousState); dump(e.lerpRenderState);
                dump(e.x); dump(e.y); dump(e.lerp_ox); dump(e.lerp_oy);
                if (e.bUseRenderInterpolation) { e.x = e.lerp_ox; e.y = e.lerp_oy; }
            }
        }
    }
}
"""


def main():
    header = (SRC / "game.hpp").read_text()
    game = (SRC / "game.cpp").read_text()
    # Both paths use the PS3 angle math. Select the original multi-pass loop
    # only for the reference updateClocks and its adjacent draw-position swap.
    probe = (
        STUBS + section(header, "class TimerExperiments\n", "\n};") + "\n};\n"
        + MAP + section(game, "TimerExperiments::time_point TimerExperiments::timepoint",
                        "void TimerExperiments::updateEntityInterpolationPosition")
        + section(game, "void TimerExperiments::State::resetMovement()", "void TimerExperiments::updateClocks()")
        + section(game, "real_t TimerExperiments::lerpAngle(", "std::string TimerExperiments::render(")
        + "\n#ifdef REFERENCE\n#undef BARONY_PS3\n#endif\n"
        + section(game, "void TimerExperiments::updateClocks()", "real_t TimerExperiments::lerpAngle(")
        + "void frame() { [[maybe_unused]] Entity* entity = nullptr;\n"
        + section(game, "TimerExperiments::updateClocks();", "#endif") + "#endif\n}\n"
        + TRIAL
    )
    with tempfile.TemporaryDirectory() as tmp:
        Path(tmp, "probe.cpp").write_text(probe)
        def run(*flags):
            subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-O2", "-ffp-contract=off",
                            "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                            "-no-pie", *flags, "probe.cpp", "-o", "probe"], cwd=tmp, check=True)
            return subprocess.check_output(["./probe"], cwd=tmp)
        expected = run("-DREFERENCE")
        if not expected or expected != run():
            raise AssertionError("Interpolation or draw positions differ")
        print("Matched all 96 frames, 73 entities and 4 cameras bit for bit")


if __name__ == "__main__":
    main()
