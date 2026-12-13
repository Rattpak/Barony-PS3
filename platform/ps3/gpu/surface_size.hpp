#pragma once

#include <stddef.h>
#include <stdint.h>

namespace barony::gpu::detail {

inline bool validRows(int w, int h, size_t pitch)
{
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096) return false;
    const size_t row = size_t(w) * 4;
    return pitch >= row && size_t(h - 1) <= (SIZE_MAX - row) / pitch;
}

struct Storage {
    uint32_t pitch, depthStart, bytes;
};

// Call only after validRows. The allocation begins on a 256-byte boundary.
constexpr Storage storage(int w, int h, bool target)
{
    const uint32_t pitch = (uint32_t(w) * 4 + 63) & ~63u;
    const uint32_t color = pitch * h;
    const uint32_t depth = target ? (color + 255) & ~255u : 0;
    return {pitch, depth, depth + color};
}

} // namespace barony::gpu::detail
