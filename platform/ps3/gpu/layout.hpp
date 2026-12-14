#pragma once
#include "gpu.hpp"
#include "surface_size.hpp"
#include <cstring>

namespace barony::gpu::detail {

inline Rect intersect(Rect a, Rect b)
{
    if (a.w <= 0 || b.w <= 0 || a.h <= 0 || b.h <= 0) return {};
    const int x = a.x > b.x ? a.x : b.x;
    const int y = a.y > b.y ? a.y : b.y;
    const int64_t ar = int64_t(a.x) + a.w, ab = int64_t(a.y) + a.h;
    const int64_t br = int64_t(b.x) + b.w, bb = int64_t(b.y) + b.h;
    const int64_t w = (ar < br ? ar : br) - x;
    const int64_t h = (ab < bb ? ab : bb) - y;
    return w > 0 && h > 0 ? Rect{x, y, int(w), int(h)} : Rect{};
}

struct Layout {
    Rect bounds, clip;
    float scale[4], offset[4];
};

inline Layout layout(const State &s, Rect screen, bool clear)
{
    Rect view = s.viewport;
    if (clear || (!view.w && !view.h && !view.x && !view.y)) view = screen;
    const Rect bounds = intersect(view, screen);
    const Rect clip = s.scissorEnabled ? intersect(bounds, s.scissor) : bounds;
    // Preserve projection for a partially clipped viewport.
    return {bounds, clip, {view.w*.5f, view.h*-.5f, (s.farDepth-s.nearDepth)*.5f, 0},
            {view.x+view.w*.5f, view.y+view.h*.5f, (s.farDepth+s.nearDepth)*.5f, 0}};
}

inline uint32_t pack(const uint8_t *rgba)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    // RGBA is already in register order on PPU. Copying one word also
    // permits unaligned rows without aliasing the byte storage.
    uint32_t word;
    std::memcpy(&word,rgba,sizeof(word));
    return (word>>8)|(word<<24);
#else
    return uint32_t(rgba[3]) << 24 | uint32_t(rgba[0]) << 16 |
           uint32_t(rgba[1]) << 8 | rgba[2];
#endif
}

inline void unpack(uint32_t argb, uint8_t *rgba)
{
    rgba[0] = uint8_t(argb >> 16);
    rgba[1] = uint8_t(argb >> 8);
    rgba[2] = uint8_t(argb);
    rgba[3] = uint8_t(argb >> 24);
}

} // namespace barony::gpu::detail
