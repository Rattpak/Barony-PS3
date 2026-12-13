#pragma once

#include <SDL.h>
#include <algorithm>
#include <cstring>

namespace barony::ui {
// Stock damage and health strips are 16 pixels wide with a single color
// per row. Width changes during the damage animation, height never does.
// Check the entire source before touching the new bar. Custom art, alpha
// blending, modulation or clipping can all use the original SDL scaler.
inline bool fillBarRows(SDL_Surface* src, SDL_Surface* dst, const SDL_Rect& pos) {
    if (!src || !dst || src->w != 16 || src->h != pos.h || pos.w <= 0 ||
        src->format->format != SDL_PIXELFORMAT_ABGR8888 ||
        dst->format->format != SDL_PIXELFORMAT_ABGR8888 ||
        SDL_MUSTLOCK(src) || SDL_MUSTLOCK(dst) || SDL_HasColorKey(src) ||
        pos.x < dst->clip_rect.x || pos.y < dst->clip_rect.y ||
        pos.x + pos.w > dst->clip_rect.x + dst->clip_rect.w ||
        pos.y + pos.h > dst->clip_rect.y + dst->clip_rect.h) return false;
    SDL_BlendMode blend;
    Uint8 r, g, b, a;
    if (SDL_GetSurfaceBlendMode(src, &blend) || blend != SDL_BLENDMODE_BLEND ||
        SDL_GetSurfaceColorMod(src, &r, &g, &b) || SDL_GetSurfaceAlphaMod(src, &a) ||
        (r & g & b & a) != 255) return false;

    auto row = [src](int y) {
        return reinterpret_cast<const Uint32*>(static_cast<const Uint8*>(src->pixels) + y * src->pitch);
    };
    for (int y = 0; y < pos.h; ++y) {
        const auto* s = row(y);
        const auto alpha = s[0] >> 24;
        if ((alpha && alpha != 255) || std::memcmp(s, s + 1, 15 * sizeof(Uint32))) return false;
    }
    for (int y = 0; y < pos.h; ++y) {
        const auto color = row(y)[0];
        if (!(color >> 24)) continue;
        auto* d = static_cast<Uint8*>(dst->pixels) + (pos.y + y) * dst->pitch;
        std::fill_n(reinterpret_cast<Uint32*>(d) + pos.x, pos.w, color);
    }
    return true;
}
} // namespace barony::ui
