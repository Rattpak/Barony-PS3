#pragma once

#include <stddef.h>
#include <stdint.h>

namespace barony::picking {

struct Rgba { uint8_t r, g, b, a; };

// Barony stores the low byte in red. Alpha is identity, never opacity.
constexpr Rgba encode(uint32_t uid)
{
    return {uint8_t(uid), uint8_t(uid >> 8), uint8_t(uid >> 16), uint8_t(uid >> 24)};
}

constexpr uint32_t decode(Rgba c)
{
    return c.r | uint32_t(c.g) << 8 | uint32_t(c.b) << 16 | uint32_t(c.a) << 24;
}

constexpr uint32_t argb(uint32_t uid)
{
    const Rgba c = encode(uid);
    return uint32_t(c.a) << 24 | uint32_t(c.r) << 16 | uint32_t(c.g) << 8 | c.b;
}

struct Pixel { int x, y; };
struct Rect { int x, y, width, height; };
struct View {
    int displayWidth, displayHeight;
    Rect camera; // logical window, top left origin
    int targetWidth, targetHeight;
    Rect render; // internal viewport, top left origin
};

enum class Source {
    Pointer,      // top-left logical input
    BaronyCall,   // x, yres - mouseY, as passed by collision.cpp
    GlReadPixel   // literal OpenGL pixel address, bottom left origin
};

bool locate(const View &view, Pixel input, Source origin, Pixel &out);

// The caller must fence RSX prior to CPU reads. Packed A8R8G8B8, linear pitch.
bool readUid(const volatile uint8_t *base, size_t length, size_t pitch,
             const View &view, Pixel pixel, uint32_t &out);

struct Vertex {
    // Same homogeneous clip position as the game draw, before division by w.
    float x, y, z, w;
    float u = 0, v = 0;
};

struct AlphaMask {
    const uint8_t *first; // points to the first alpha byte, not necessarily red
    size_t length;        // available bytes starting at first
    size_t pitch, stride; // bytes per row, bytes per pixel
    unsigned width, height;
    bool packed = false; // one nonzero-alpha bit per pixel, low bit first
};

enum class Role { Skip, Occluder, Entity };
struct Draw {
    Role role;
    uint32_t uid = 0;
    const AlphaMask *coverage = nullptr;
    unsigned dither = 10;   // Entity::Dither::MAX in v5.0.2
    float farDepth = 1.f;   // glDepthRange(0, farDepth)
    bool depthWrite = true;
    bool cullBack = true;   // front faces are CCW before Y inversion
};

enum class Error { None, OutsideViewport, InvalidVertex, InvalidDraw, InvalidMask };

// One instance per query. A malformed draw invalidates the result, even when a
// preceding draw was selectable. No global state or cross-camera cache.
class Sample {
public:
    Sample(const View &view, Pixel input, Source origin);
    // Conservative bounds in homogeneous clip space, before division by w.
    bool mayCover(const Vertex &low, const Vertex &high) const;
    void submit(const Draw &draw, const Vertex &a, const Vertex &b, const Vertex &c);
    Error error() const { return status; }
    Pixel location() const { return pixel; }
    uint32_t uid() const { return status == Error::None ? selected : 0; }

private:
    Pixel pixel{-1, -1};
    int bottomY = 0;
    double width = 0, height = 0, centerX = 0, centerY = 0;
    uint32_t depth = 0xffffffu, selected = 0;
    Error status = Error::None;
};

} // namespace barony::picking
