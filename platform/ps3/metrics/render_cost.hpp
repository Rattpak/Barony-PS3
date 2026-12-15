#pragma once

// Read the time base only on sampled frames. Durations are inclusive.
#if defined(BARONY_PS3_DEBUG_PROFILE) && defined(__PPU__) && !defined(NDEBUG)
#include <sys/systime.h>
#include <cstdint>
namespace barony::metrics::render_cost {
enum Phase { Entities, Voxel, Sprite, Matrix, Light, Submit, Cull, World, Upload,
             Faces, Blocks, MeshDraw, Count };
struct Sample {
    uint64_t ticks[Count]{};
    unsigned calls[Count]{};
    bool active = false;
    unsigned us(Phase phase) const {
        static const auto frequency = sysGetTimebaseFrequency();
        return unsigned(ticks[phase] * 1000000ull / frequency);
    }
};
inline Sample sample;
template<Phase phase> struct Timer {
    uint64_t start;
    Timer() : start(sample.active ? __builtin_ppc_get_timebase() : 0) {}
    void finish() {
        if (start) {
            sample.ticks[phase] += __builtin_ppc_get_timebase() - start;
            ++sample.calls[phase];
            start = 0;
        }
    }
    ~Timer() { finish(); }
};
}
#define BNY_RENDER_TIMER(phase) barony::metrics::render_cost::Timer<barony::metrics::render_cost::phase> timer##phase
#define BNY_RENDER_END(phase) timer##phase.finish()
#else
#define BNY_RENDER_TIMER(phase) ((void)0)
#define BNY_RENDER_END(phase) ((void)0)
#endif
