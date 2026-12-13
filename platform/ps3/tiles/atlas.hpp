#pragma once

#include <cstdint>

namespace ps3::tiles {

constexpr int side = 32;
constexpr int columns = 32;
constexpr int rows = 16;
constexpr int capacity = columns * rows;
constexpr int frames = 8;
constexpr int width = columns * side;
constexpr int height = rows * side;
constexpr int pitch = width * 4;
constexpr int bytes = pitch * height;

// A chunk retains its geometry until the map changes. Encode only animation
// roots as a negative U and a corner number, leaving ordinary UVs ready to use.
// The draw path resolves these before interpolation and clipping.
struct AnimationTable {
    std::uint16_t cells[capacity][frames]{};
    bool animated[capacity]{};
    int frame = 0;

    void clear() noexcept {
        frame = 0;
        for (auto& flag : animated) {
            flag = false;
        }
    }

    bool add(int id, const int (&indices)[frames], int count) noexcept {
        if (count <= 0 || count > capacity || id < 0 || id >= count || indices[0] != id) {
            return false;
        }
        for (int i : indices) {
            if (i < 0 || i >= count) {
                return false;
            }
        }
        for (int i = 0; i < frames; ++i) {
            cells[id][i] = static_cast<std::uint16_t>(indices[i]);
        }
        animated[id] = true;
        return true;
    }
};

inline AnimationTable animations;

inline void selectFrame(int index) noexcept {
    animations.frame = (index >= 0 && index < frames) ? index : 0;
}

inline void corner(int id, int xy, float& u, float& v) noexcept {
    // Sample the edge texel centers. Nearest filtering never sees the next
    // cell, including the transition between the last and first rows.
    const float x = (xy & 1) ? side - 0.5f : 0.5f;
    const float y = (xy & 2) ? side - 0.5f : 0.5f;
    u = ((id % columns) * side + x) / width;
    v = ((id / columns) * side + y) / height;
}

inline void encode(int id, float x, float y, float& u, float& v) noexcept {
    if (id < 0 || id >= capacity) {
        id = 0;
    }
    const int xy = (x > 0.f ? 1 : 0) | (y > 0.f ? 2 : 0);
    if (animations.animated[id]) {
        u = -static_cast<float>(id + 1);
        v = static_cast<float>(xy);
    } else {
        corner(id, xy, u, v);
    }
}

inline void resolve(float& u, float& v) noexcept {
    if (u <= -1.f && u >= -capacity && v >= 0.f && v <= 3.f) {
        const int id = static_cast<int>(-u) - 1;
        const int cell = animations.animated[id] ? animations.cells[id][animations.frame] : id;
        corner(cell, static_cast<int>(v), u, v);
    }
}

} // namespace ps3::tiles
