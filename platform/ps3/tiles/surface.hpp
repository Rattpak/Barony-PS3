#pragma once

#include "atlas.hpp"
#include <SDL.h>
#include <cstring>

namespace ps3::tiles {

// Tile surfaces belong to the tile list. Only a repeating sky needs its
// own texture object outside the atlas.
SDL_Surface* loadSurface(const char* filename);
bool bindSky(int id);

inline bool pack(std::uint8_t* atlas, int id, SDL_Surface* tile) {
    if (!atlas || id < 0 || id >= capacity || !tile || !tile->format ||
        tile->w != tile->h || (tile->w != side && tile->w != side / 2) ||
        tile->format->BytesPerPixel != 4 || SDL_LockSurface(tile) != 0) {
        return false;
    }

    auto* dest = atlas + (id / columns) * side * pitch + (id % columns) * side * 4;
    const bool small = tile->w == side / 2;
    std::uint8_t scratch[side / 2][side / 2][4];
    const bool ok = tile->pixels && tile->pitch >= tile->w * 4 &&
        SDL_ConvertPixels(tile->w, tile->h, tile->format->format, tile->pixels,
            tile->pitch, SDL_PIXELFORMAT_RGBA32, small ? &scratch[0][0][0] : dest,
            small ? side / 2 * 4 : pitch) == 0;
    SDL_UnlockSurface(tile);
    if (ok && small) {
        // Eight base images are 16x16. Replicate nearest samples so they
        // fill the same rectangle and keep alpha byte-for-byte.
        for (int y = 0; y < side; ++y) {
            for (int x = 0; x < side; ++x) {
                std::memcpy(dest + y * pitch + x * 4, scratch[y / 2][x / 2], 4);
            }
        }
    }
    return ok;
}

} // namespace ps3::tiles
