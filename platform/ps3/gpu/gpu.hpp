#pragma once

#include <stddef.h>
#include <stdint.h>

namespace barony::gpu {

struct Rect { int x, y, w, h; }; // top-left device pixels, half-open

struct Vertex {
    float x, y, z, w; // GL homogeneous coordinates before perspective division
    float u, v;       // v = 0 is the first uploaded row or the top of a target
    float r, g, b, a; // straight RGBA, normalized
};

// Optional interpolated signed offsets, added after texture * vertex color.
// The separate stream leaves unlit geometry and UI vertex formats unchanged.
struct Bias { float r, g, b, a; };

// RGB always uses SRC_ALPHA, ONE_MINUS_SRC_ALPHA when blending is enabled.
enum class AlphaBlend : uint8_t {
    SourceAlpha, // SRC_ALPHA, ONE_MINUS_SRC_ALPHA
    SourceOver,  // ONE, ONE_MINUS_SRC_ALPHA
    Additive     // SRC_ALPHA, ONE
};

struct State {
    Rect viewport{}; // all zeroes use the whole current target
    Rect scissor{};
    bool scissorEnabled = false;
    bool blend = false;      // straight source alpha
    bool depthTest = false;  // strict less
    bool depthWrite = true;
    bool cullBack = false;
    bool frontCW = false;    // winding in GL NDC before viewport Y inversion
    bool alphaTest = false;  // discard output alpha zero
    bool linear = false;
    bool repeat = false;
    float nearDepth = 0.f, farDepth = 1.f;
    uint32_t texture = 0;    // zero selects solid per-vertex color
    AlphaBlend alphaBlend = AlphaBlend::SourceAlpha;
};

struct Stats {
    uint32_t draws, triangles, uploads, waits;
    uint32_t textureBytes, peakTextureBytes, localBytes, localCapacity;
    uint32_t failures;
    uint64_t waitUs;
};

// All calls on the same thread. One initialization per process.
bool init();
int width();
int height();
void shutdown();
bool present();
// No clears or draws since the last flip, and no offscreen target bound.
bool betweenFrames();
// Start a UI-only frame from the last display buffer, entirely in RSX memory.
bool repeatFrame();
Stats stats();

// Texture bytes are copied before return. Null source creates a zeroed image.
// Return zero on error. Release keeps queued draws alive until the next fence.
uint32_t upload(int w, int h, const uint8_t *rgba, size_t pitch);
bool update(uint32_t texture, Rect area, const uint8_t *rgba, size_t pitch);
void release(uint32_t texture);

// RGBA8 plus private Z24S8. The returned texture is sampleable while unbound.
// Zero selects the display back buffer. Bind it before presenting. Releasing a
// bound target automatically restores the back buffer.
uint32_t createTarget(int w, int h);
bool bindTarget(uint32_t handle);
int targetWidth();
int targetHeight();

bool draw(const State &, const Vertex *, size_t count); // triangle list
bool draw(const State &, const Vertex *, size_t count, const Bias *);
// Scene-only tone mapping after texture modulation and signed bias.
bool drawScene(const State &, const Vertex *, size_t count, const Bias *);
// Four complete vertices per quad. Emits ABC, ACD with the current clip shader.
bool drawQuads(const State &, const Vertex *, size_t count, bool scene);
bool primeDepth(const State &, const Vertex *, size_t count);
bool clear(const State &, uint32_t argb, bool color, bool depth);
// Synchronous, top row first, RGBA8. Explicit reads preserve the binding.
bool readTargetPixels(uint32_t handle, Rect rect, uint8_t *rgba, size_t pitch);
bool readPixels(Rect rect, uint8_t *rgba, size_t pitch); // current target
#ifdef BARONY_PS3_DEVTOOL
// Call immediately before present(). Writes exactly w*h*3 RGB8 bytes, top
// row first. No pointer is retained. On failure w=h=0 and data is unusable.
bool captureRgb(unsigned char *data, size_t capacity, unsigned &w, unsigned &h);
#endif

// One cell is 6 x 8 pixels times scale. The text writes the exact supplied
// ARGB with clipped clears, without requiring textures or a working shader.
bool overlay(int x, int y, int scale, const char *text, uint32_t argb = 0xffffffffu);
#ifndef NDEBUG
bool counter(int x, int y, int scale, unsigned frame, uint32_t argb = 0xffffffffu);
bool capture(const char *path); // current target to a private P6 file before present()
bool captureDeferred(); // one pending RGB image, up to 1920 x 1080
bool saveDeferred(const char *path); // frees it on success, may retry until shutdown()
#endif

} // namespace barony::gpu
