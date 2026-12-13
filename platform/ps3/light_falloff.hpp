#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace barony::render {
// Wall torches rebuild their light each flicker. Share only the distance
// factors. Wall visibility and color can both change between stamps.
class LightFalloff {
    static constexpr unsigned Limit = 9, Count = 2 * Limit * Limit + 1;
    static constexpr float powers[] = {0.5f, 0.6f, 0.65f, 0.7f, 0.8f, 1.f};
    struct Tables {
        // Concatenate radii 1..9. Each needs squared distances 0..2*r*r.
        static constexpr unsigned Size = Limit + Limit * (Limit + 1) * (2 * Limit + 1) / 3;
        float values[sizeof(powers)/sizeof(*powers)][Size];
        unsigned start[Limit + 1]{};
        Tables() {
            unsigned row = 0;
            for (float e : powers) {
                float distance[Count];
                for (unsigned d = 0; d < Count; ++d)
                    distance[d] = e == 1.f ? float(d) : powf(float(d), e);
                unsigned next = 0;
                for (unsigned r = 1; r <= Limit; ++r) {
                    start[r] = next;
                    for (unsigned d = 0; d <= 2 * r * r; ++d) {
                        values[row][next++] = std::min<float>(distance[d] / r, 1.f);
                    }
                }
                ++row;
            }
        }
    };
    static_assert(sizeof(Tables) <= 14 * 1024, "Keep shared light storage bounded");
    static const Tables tables;
    const float* shared = nullptr;
    unsigned sharedSize = 0;
    float values[Count];
    std::uint32_t valid[(Count + 31) / 32]{};
    const float radius;
    const float exponent;

    float calculate(int squared) const {
        return std::min<float>(powf(float(squared), exponent) / radius, 1.f);
    }
public:
    LightFalloff(int r, float e) : radius(float(r)), exponent(e) {
        if (r > 0 && unsigned(r) <= Limit) {
            unsigned row = 0;
            for (float candidate : powers) {
                if (e == candidate) {
                    shared = tables.values[row] + tables.start[r];
                    sharedSize = 2 * r * r + 1;
                    break;
                }
                ++row;
            }
        }
    }
    float operator()(int squared) {
        if (unsigned(squared) < sharedSize) return shared[squared];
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
inline const LightFalloff::Tables LightFalloff::tables{};
static_assert(sizeof(LightFalloff) <= 704, "Keep per-light stack usage bounded");
} // namespace barony::render
