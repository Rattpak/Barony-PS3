"""Compare all integrated states and all six stored positions in both snapshots."""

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
#include "platform/ps3/simulation/entity_step.hpp"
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
#ifdef REFERENCE
    T::EntityStates lerpCurrentState, lerpPreviousState, lerpRenderState;
#else
    T::EntityStates lerpCurrentState;
    barony::simulation::EntityPose lerpPreviousState, lerpRenderState;
#endif
    double x, y, lerp_ox, lerp_oy;
    bool bUseRenderInterpolation;
};
struct node_t { void* element; node_t* next; };
struct List { node_t* first; } list;
struct { List* entities; } map{&list};
"""

TRIAL = r"""
template<typename U> void dump(const U& value) { fwrite(&value, sizeof value, 1, stdout); }
template<typename U> void dumpPose(const U& pose) {
    dump(pose.x.position); dump(pose.y.position); dump(pose.z.position);
    dump(pose.yaw.position); dump(pose.pitch.position); dump(pose.roll.position);
}
int main() {
    static_assert(sizeof(T::EntityStates) == 18 * sizeof(double));
    static_assert(sizeof(barony::simulation::EntityPose) == 6 * sizeof(double));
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
        T::EntityStates previous;
        populate(previous);
#ifdef REFERENCE
        e.lerpPreviousState = previous;
#else
        e.lerpPreviousState.capture(previous);
#endif
        links[i] = {&e, list.first};
        list.first = &links[i];
    }
    auto compareFrame = [&] {
        frame();
        dump(T::timepoint.time_since_epoch().count());
        dump(T::accumulator.count());
        dump(T::cameraCurrentState); dump(T::cameraPreviousState); dump(T::cameraRenderState);
        for (auto& e : entities) {
            dump(e.lerpCurrentState); dumpPose(e.lerpPreviousState); dumpPose(e.lerpRenderState);
            dump(e.x); dump(e.y); dump(e.lerp_ox); dump(e.lerp_oy);
            if (e.bUseRenderInterpolation) { e.x = e.lerp_ox; e.y = e.lerp_oy; }
        }
    };
    // Zero, one and several integration steps, varying remainders, clamped frames.
    for (int iteration = 0; iteration < 8; ++iteration) {
        for (int elapsed : {0, 1, 8, 17, 16, 25, 26, 34, 55, 60, 100, 125}) {
            nowMs += elapsed;
            for (auto& e : entities) { e.bUseRenderInterpolation = random() % 4 != 0; }
            compareFrame();
        }
    }
    // Cover every fractional step of the clock, including alpha=0. Test
    // equal angles, adjacent doubles, wrap boundaries and both signs of zero.
    const double angles[] = {
        0., -0., std::nextafter(0., 1.), std::nextafter(0., -1.),
        PI / 2., std::nextafter(PI, 0.), PI, std::nextafter(PI, 4.),
        std::nextafter(2 * PI, 0.), 2 * PI, std::nextafter(2 * PI, 7.),
        -PI, -2 * PI, 4 * PI, -PI / 2., 1.25
    };
    const auto steps = std::chrono::duration_cast<T::duration>(T::dt).count();
    if (steps != 50) { std::abort(); }
    for (int remainder = 0; remainder < steps; ++remainder) {
        T::accumulator = T::duration{remainder};
        for (int i = 0; i < 73; ++i) {
            auto& e = entities[i];
            e.bUseRenderInterpolation = true;
            auto& current = e.lerpCurrentState;
            auto& previous = e.lerpPreviousState;
            const double angle = angles[i % (sizeof angles / sizeof *angles)];
            current.yaw = {0., 0., angle};
            previous.yaw.position = angle;
            current.pitch = {0., -0., angle};
            previous.pitch.position = std::nextafter(angle, i & 16 ? -20. : 20.);
            current.roll = {0., i & 4 ? -0. : 0., i & 2 ? -0. : 0.};
            previous.roll.position = i & 1 ? -0. : 0.;
        }
        compareFrame(); // No integration, preserves all four zero pairings.
        for (auto& e : entities) {
            if (std::signbit(e.lerpRenderState.roll.position)) { std::abort(); }
        }
        nowMs += 17;
        compareFrame(); // Integrate stationary axes and recheck both snapshots.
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
                            "-I", str(SRC.parent),
                            "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                            "-no-pie", *flags, "probe.cpp", "-o", "probe"], cwd=tmp, check=True)
            return subprocess.check_output(["./probe"], cwd=tmp)
        expected = run("-DREFERENCE")
        if not expected or expected != run():
            raise AssertionError("Interpolation or draw positions differ")
        print("Matched 96 mixed frames and 100 stationary frames, 73 entities and 4 cameras bit for bit")


if __name__ == "__main__":
    main()
