#pragma once
#include <cstdint>

namespace barony::render::torch {
// A radius-six ray steps towards the source before testing the next
// obstacle. Its longer axis shrinks every step (both axes on a tie).
// All possible blockers therefore fit in the inner 11x11 square.
constexpr int Radius = 6;
constexpr int Inner = Radius - 1;
constexpr int Pitch = Inner * 2 + 1;
constexpr int Half = Pitch * Pitch / 2;
constexpr int Side = Radius * 2 + 1;
static_assert(Half + 1 <= 64);

struct Mask {
    std::uint64_t left = 0, right = 0;

    constexpr void mark(int x, int y) {
        const int n = x * Pitch + y;
        if (n < 0) left |= std::uint64_t{1} << (n + Half);
        else right |= std::uint64_t{1} << n;
    }
    bool intersects(Mask ray) const {
        return (left & ray.left) | (right & ray.right);
    }
};

struct Paths {
    Mask rays[Side][Side]{};

    constexpr Paths() {
        for (int dx = -Radius; dx <= Radius; ++dx) {
            for (int dy = -Radius; dy <= Radius; ++dy) {
                int x = dx, y = dy;
                const int ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
                const bool horizontal = ax >= ay;
                const int major = horizontal ? ax : ay, minor = horizontal ? ay : ax;
                int error = major / 2;
                for (int i = 0; i < major; ++i) {
                    error += minor;
                    if (horizontal || error >= major) x += dx < 0 ? 1 : -1;
                    if (!horizontal || error >= major) y += dy < 0 ? 1 : -1;
                    if (error >= major) error -= major;
                    rays[dx + Radius][dy + Radius].mark(x, y);
                }
            }
        }
    }
};
inline constexpr Paths paths{};

// Read live tiles on every stamp. Only the ray paths are immutable.
// The two words split the center column just before the source tile.
template<int Layers, int Transparent, class Tile>
inline Mask obstacles(const Tile* center, int height) {
    auto column = [&](int offset) {
        const auto* p = center + (offset * height - Inner) * Layers;
        std::uint64_t bits = 0;
        for (int row = 0; row < Pitch; ++row) {
            const int t = p[row * Layers];
            bits |= std::uint64_t(t != 0 && t != Transparent) << row;
        }
        return bits;
    };
    const auto middle = column(0);
    Mask mask{(middle & ((1u << Inner) - 1)) << (Inner * Pitch), middle >> Inner};
    for (int col = 0; col < Inner; ++col) {
        mask.left |= column(col - Inner) << (col * Pitch);
        mask.right |= column(col + 1) << (col * Pitch + Inner + 1);
    }
    return mask;
}
}
