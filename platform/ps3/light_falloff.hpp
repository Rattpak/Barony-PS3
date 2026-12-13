#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace barony::render {
// A light stamp uses one radius and exponent. Symmetric cells share the
// exact rounded factor. Only compute a distance once a visible cell needs it.
class LightFalloff {
    // Cover all distances for radius 9 and the interior of larger lights.
    static constexpr unsigned Count = 2 * 9 * 9 + 1;
    float values[Count];
    std::uint32_t valid[(Count + 31) / 32]{};
    const float radius;
    const float exponent;

    float calculate(int squared) const {
        return std::min<float>(powf(float(squared), exponent) / radius, 1.f);
    }
public:
    LightFalloff(int r, float e) : radius(float(r)), exponent(e) {}
    float operator()(int squared) {
        if (exponent == 1.f) return std::min<float>(float(squared) / radius, 1.f);
        if (unsigned(squared) >= Count) return calculate(squared);
        auto& flags = valid[squared >> 5];
        const auto bit = std::uint32_t{1} << (squared & 31);
        if (!(flags & bit)) {
            flags |= bit;
            values[squared] = calculate(squared);
        }
        return values[squared];
    }
};
static_assert(sizeof(LightFalloff) <= 704, "Keep per-light stack usage bounded");
} // namespace barony::render
