#pragma once

#ifndef NDEBUG
#include "tone.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace barony::gpu::detail {

// Draw submission is synchronous on the rendering thread. Only an explicitly
// identified held voxel may share scene exposure in the overdraw range.
class HeldDraw {
    inline static bool current = false;
    const bool previous;
public:
    explicit HeldDraw(bool enabled) : previous(current) { current = enabled; }
    ~HeldDraw() { current = previous; }
    HeldDraw(const HeldDraw&) = delete;
    HeldDraw& operator=(const HeldDraw&) = delete;
    static bool active() { return current; }
};

// A narrower normalized sampler reads a prefix of the same immutable LUT.
inline unsigned eyeWidth(unsigned requested, float nearDepth, float farDepth)
{
    return nearDepth == 0.f && (farDepth == 1.f || (farDepth == .1f && HeldDraw::active())) &&
        requested >= toneEntries / 2 && requested <= toneEntries ? requested : toneEntries;
}
void setEyeWidth(unsigned width);

inline const float* eyeTile(const float* pixels, std::size_t count, unsigned w, unsigned h,
                            double x, double y)
{
    if (!pixels || !w || h > count / 4 / w || !(x >= 0 && x < w && y >= 0 && y < h)) return nullptr;
    return pixels + (std::size_t(unsigned(y)) * w + unsigned(x)) * 4;
}

struct Eye {
    std::uint32_t seed = 0, start = 0, last = 0;
    int level = 0;
    float luminance = .25f;
    bool valid = false, secret = false, report = false;

    unsigned sample(std::uint32_t mapSeed, int floor, bool hidden, std::uint32_t tick,
                    unsigned hz, bool paused, const float* rgb)
    {
        report = false;
        if (!hz || !rgb) return toneEntries;
        const float light = .2126f*rgb[0] + .7152f*rgb[1] + .0722f*rgb[2];
        if (!(light >= 0.f) || !std::isfinite(light)) return toneEntries;
        if (!valid || seed != mapSeed || level != floor || secret != hidden || tick < last) {
            valid = true;
            seed = mapSeed;
            level = floor;
            secret = hidden;
            start = last = tick;
            luminance = .25f;
            report = true;
        }
        const auto crossed = [&](unsigned n) { return last-start < n && tick-start >= n; };
        report = report || crossed(hz / 2) || crossed((hz * 5 + 3) / 4);
        // The camera tile estimates scene luminance. Preserve the desktop
        // adjustment speed in simulation time and cap exceptional tick gaps.
        const float target = std::min(.25f, .15f * light);
        const float step = paused ? 0.f : std::min(tick-last, 5u) * (.1f / hz);
        last = tick;
        luminance += std::clamp(target-luminance, -step, step);
        return unsigned((toneEntries * .125f) / std::max(.125f, luminance) + .5f);
    }
};
} // namespace barony::gpu::detail
#endif
