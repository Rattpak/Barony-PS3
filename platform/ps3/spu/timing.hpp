#pragma once
#include <stdint.h>

namespace barony::spu {
struct Window {
    unsigned viewUs, roofUs, voxelUs, waitUs, peakUs, jobs, missed;
    bool valid;
};

// The dispatcher owns one ticket at a time. Consume its duration exactly once
// even when the renderer stopped waiting before the result arrived.
struct Timing {
    uint64_t view = 0, roof = 0, voxel = 0, wait = 0;
    unsigned peak = 0, jobs = 0, missed = 0;
    bool outstanding = false, invalid = false;

    void complete(bool isRoof, unsigned ticks, bool isVoxel=false) {
        if (!outstanding) return;
        outstanding = false;
        if (!ticks) invalid = true;
        (isVoxel ? voxel : isRoof ? roof : view) += ticks;
        if (ticks > peak) peak = ticks;
        ++jobs;
    }

    Window take(uint64_t frequency) {
        auto us = [frequency](uint64_t ticks) {
            return unsigned((ticks * 1000000 + frequency / 2) / frequency);
        };
        Window w{};
        if (frequency && !invalid) {
            w = {us(view), us(roof), us(voxel), unsigned(wait), us(peak), jobs, missed, true};
        }
        view = roof = voxel = wait = 0;
        peak = jobs = missed = 0;
        invalid = false;
        return w;
    }
};

// Game thread only. Does not wait for a pending job.
Window takeWindow();
}
