#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace barony::render {
struct LightClock {
    std::uint32_t last = 0;
    bool valid = false;

    // Match the desktop recurrence after the same amount of simulated time.
    // Rendering twice or picking in one tick must not advance the fade again.
    float advance(std::uint32_t tick, unsigned hz, float speed, unsigned fps) {
        const std::uint32_t elapsed = valid && tick >= last ? tick - last : 1;
        valid = true;
        last = tick;
        if (!elapsed || !hz || speed <= 0) return 0;
        const float rate = std::max(1u, fps);
        const float fraction = std::min(1.f, speed / rate);
        return 1.f - std::pow(1.f - fraction, elapsed * rate / hz);
    }
};
}
