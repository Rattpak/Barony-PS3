#include "entity_step.hpp"
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>

using barony::simulation::BehaviorMark;
using barony::simulation::EntityPose;

int main() {
    // Exercise wrap repeatedly. Keep the first slot alive but unvisited after
    // pass 1 so an old mark would become visible again if clearing failed.
    using Mark = BehaviorMark<std::uint8_t>;
    std::array<Mark, 257> marks{};
    std::array<bool, 257> flags{};
    std::mt19937 rng(7103);
    int sweeps = 0;
    marks[0] = flags[0] = true;
    for (int pass = 0; pass < 1024; ++pass) {
        for (unsigned scan = 0; scan < 5; ++scan) {
            for (unsigned i = 0; i < marks.size(); ++i) {
                if (bool(marks[i]) != flags[i]) return 1;
                if (i == 0) continue;
                switch (rng() % 6) {
                case 0: marks[i] = flags[i] = true; break;
                case 1: marks[i] = flags[i] = false; break;
                case 2: marks[i] = Mark{}; flags[i] = false; break;
                case 3: marks[i] = marks[i-1]; flags[i] = flags[i-1]; break;
                default: break;
                }
            }
        }
        if (Mark::finishPassNeedsClear()) {
            for (auto& mark : marks) mark = false;
            ++sweeps;
        }
        flags.fill(false);
    }
    if (sweeps != 4) return 2;

    // Compile with -D__PPU__ on the host to check the single-rounding
    // multiply/add used in the original PPU blend with a reference fma.
    std::uniform_real_distribution<double> position(-512., 512.);
    for (int i = 0; i < 100000; ++i) {
        EntityPose from, to, result;
        const auto alpha = (rng() % 51) / 50.;
        const auto prev = from.x.position = position(rng);
        const auto next = to.x.position = position(rng);
        result.blendTranslation(to, from, alpha);
        const double weighted = prev * (1. - alpha);
#ifdef __PPU__
        const double expected = std::fma(alpha, next, weighted);
#else
        const double expected = next * alpha + weighted;
#endif
        if (std::memcmp(&expected, &result.x.position, sizeof(double))) return 3;
    }
    std::puts("PASS 1024 behavior passes, four wraps and 100000 position blends");
}
