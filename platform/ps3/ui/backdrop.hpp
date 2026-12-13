#pragma once

#include <cstdio>
#include <png.h>

namespace barony::ui {
// All four stock loading backgrounds are opaque, noninterlaced RGB8.
// Stream straight into a new RSX allocation in 40 KiB strips. Never keep
// a decoded SDL surface, a converted upload and a GL shadow in XDR.
struct Backdrop {
    static constexpr int width = 1280, height = 720, rows = 8, stride = 4 * width;
    static_assert(height % rows == 0);

    template<class Write>
    static bool decode(std::FILE* file, Write write) {
        if (!file) return false;
        auto png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
        if (!png) return false;
        auto info = png_create_info_struct(png);
        if (!info) {
            png_destroy_read_struct(&png, nullptr, nullptr);
            return false;
        }
        // Limit the longjmp region to POD row storage. The caller owns the
        // file and texture and can discard a partial image on any failure.
        const bool ok = read(png, info, file, write);
        png_destroy_read_struct(&png, &info, nullptr);
        return ok;
    }

private:
    template<class Write>
    static bool read(png_structp png, png_infop info, std::FILE* file, Write& write) {
        if (setjmp(png_jmpbuf(png))) return false;
        png_init_io(png, file);
        png_read_info(png, info);
        if (png_get_image_width(png, info) != width || png_get_image_height(png, info) != height ||
            png_get_bit_depth(png, info) != 8 || png_get_color_type(png, info) != PNG_COLOR_TYPE_RGB ||
            png_get_interlace_type(png, info) != PNG_INTERLACE_NONE ||
            png_get_valid(png, info, PNG_INFO_tRNS)) return false;
        png_set_filler(png, 255, PNG_FILLER_AFTER);
        png_read_update_info(png, info);
        if (png_get_rowbytes(png, info) != stride) return false;
        alignas(16) png_byte pixels[rows * stride];
        for (int y = 0; y < height; y += rows) {
            for (int i = 0; i < rows; ++i)
                png_read_row(png, pixels + i * stride, nullptr);
            if (!write(y, pixels)) return false;
        }
        png_read_end(png, nullptr);
        return true;
    }
};
} // namespace barony::ui
