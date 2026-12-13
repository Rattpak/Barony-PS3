#pragma once

#include <SDL.h>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <memory>

namespace ps3 {

// Texture producers store colors as numeric 0xAABBGGRR, including the
// minimap, fire and ring surfaces written directly with makeColor/putPixel.
// Those three surfaces have misleading SDL masks. Preserve the words as
// used by gameplay and expose their channels in GL_RGBA byte order here.
// Input is locked by the caller. Do not use this for raw RGBA sources.
class PackedGamePixels {
    std::unique_ptr<std::uint8_t[], decltype(&std::free)> storage{nullptr, &std::free};
    const void* pixels = nullptr;
public:
    explicit PackedGamePixels(const SDL_Surface& src) {
        if (!src.pixels || !src.format || src.format->BytesPerPixel != 4 ||
            src.w <= 0 || src.h <= 0 || src.w > INT_MAX / 4 || src.pitch < src.w * 4 ||
            std::size_t(src.h) > SIZE_MAX / std::size_t(src.pitch)) {
            return;
        }
        const int stride = src.w * 4;
        if (SDL_PIXELFORMAT_ABGR8888 == SDL_PIXELFORMAT_RGBA32 && src.pitch == stride) {
            pixels = src.pixels;
            return;
        }
        storage.reset(static_cast<std::uint8_t*>(std::malloc(std::size_t(stride) * src.h)));
        if (storage && SDL_ConvertPixels(src.w, src.h, SDL_PIXELFORMAT_ABGR8888,
                src.pixels, src.pitch, SDL_PIXELFORMAT_RGBA32, storage.get(), stride) == 0) {
            pixels = storage.get();
        }
    }

    const void* data() const noexcept { return pixels; }
};

#ifdef BARONY_PS3
inline bool uploadGamePixels(const SDL_Surface& src) {
    PackedGamePixels converted(src);
    if (!converted.data()) {
        printlog("[Textures] Cannot prepare %dx%d RGBA upload, pitch %d", src.w, src.h, src.pitch);
        return false;
    }
    GL_CHECK_ERR(glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, src.w, src.h,
        0, GL_RGBA, GL_UNSIGNED_BYTE, converted.data()));
    return true;
}
#endif

} // namespace ps3
