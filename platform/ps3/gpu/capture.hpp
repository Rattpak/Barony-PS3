#pragma once

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

namespace barony::gpu::detail {

inline bool validGrab(int w, int h, const uint32_t *scratch, size_t bytes)
{
    return scratch && w > 0 && w <= 4096 && h > 0 && h <= 4096 && bytes >= size_t(w)*4;
}

template<class Body>
bool ppmFile(const char *path, int width, int height, Body body)
{
    if (!path || !*path) return false;
    FILE *out = fopen(path, "wb");
    if (!out) return false;
    const bool ok = fprintf(out, "P6\n%d %d\n255\n", width, height) > 0 && body(out);
    return fclose(out) == 0 && ok;
}

// Each transfer writes tightly packed numeric ARGB words. Compact forward
// in place for an immediate write or directly into a private RGB buffer.
template<class Read>
bool readRgb(int width, int height, uint32_t *scratch, size_t bytes, Read read,
             FILE *out, unsigned char *storage, size_t capacity)
{
    if (!validGrab(width, height, scratch, bytes) ||
        (storage ? (out || capacity < size_t(width)*height*3) : !out)) return false;
    const size_t rows = bytes / (width * 4);
    const int limit = rows > 2047 ? 2047 : int(rows);
    for (int y = 0; y < height; y += limit) {
        const int count = height - y < limit ? height - y : limit;
        if (!read(y, count)) return false;
        const int pixels = width * count;
        auto *rgb = storage ? storage : reinterpret_cast<unsigned char *>(scratch);
        for (int i = 0; i < pixels; ++i) {
            const uint32_t value = scratch[i];
            rgb[3*i] = uint8_t(value >> 16);
            rgb[3*i+1] = uint8_t(value >> 8);
            rgb[3*i+2] = uint8_t(value);
        }
        if (storage) storage += 3*pixels;
        else if (fwrite(rgb, 1, 3*pixels, out) != size_t(3*pixels)) return false;
    }
    return true;
}

template<class Read>
bool writePpm(const char *path, int width, int height, uint32_t *scratch,
              size_t bytes, Read read)
{
    if (!validGrab(width, height, scratch, bytes)) return false;
    return ppmFile(path, width, height, [&](FILE *out) {
        return readRgb(width, height, scratch, bytes, read, out, nullptr, 0);
    });
}

// One Debug LAN screenshot can survive target reuse. Never replace a frame
// awaiting a successful write, even if another capture is requested.
class DeferredFrame {
    unsigned char *data = nullptr;
    int width = 0, height = 0;
public:
    DeferredFrame() = default;
    DeferredFrame(const DeferredFrame&) = delete;
    DeferredFrame& operator=(const DeferredFrame&) = delete;
    bool pending() const { return data != nullptr; }
    void discard() {
        free(data);
        data = nullptr;
    }

    template<class Read>
    bool grab(int w, int h, uint32_t *scratch, size_t bytes, Read read) {
        if (pending() || !validGrab(w, h, scratch, bytes) || w > 1920 || h > 1080) return false;
        const size_t capacity = size_t(w)*h*3;
        data = static_cast<unsigned char *>(malloc(capacity));
        if (!data) return false;
        if (!readRgb(w, h, scratch, bytes, read, nullptr, data, capacity)) {
            discard();
            return false;
        }
        width = w;
        height = h;
        return true;
    }

    bool save(const char *path) {
        if (!pending()) return false;
        const bool ok = ppmFile(path, width, height, [&](FILE *out) {
            const size_t size = size_t(width)*height*3;
            constexpr size_t batch = 256*1024;
            for (size_t i = 0; i < size; i += batch) {
                const size_t n = size-i < batch ? size-i : batch;
                if (fwrite(data+i, 1, n, out) != n) return false;
            }
            return true;
        });
        if (ok) discard();
        return ok;
    }
};

} // namespace barony::gpu::detail
