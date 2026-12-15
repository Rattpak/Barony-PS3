#pragma once
#include "view.h"
#include <string.h>

// Compare signed projections without an SPU reciprocal or square root.
// Report ties for rechecking on the PPU, which rounds differently.
static inline int view_front(float dx, float dy, const ViewParams* p, unsigned* ambiguous)
{
    const float len2 = dx*dx + dy*dy;
    if (len2 < 3.9999f) return 1;
    // Common at tile centers. Both multiplies and the sum are exact.
    if (len2 < 4.0001f && !((__builtin_fabsf(dx)==2 && dy==0) ||
                            (__builtin_fabsf(dy)==2 && dx==0))) *ambiguous = 1;
    const float dot = p->forwardX*dx + p->forwardY*dy;
    const float k = p->cutoff;
    const float delta = dot*__builtin_fabsf(dot) - k*__builtin_fabsf(k)*len2;
    if (__builtin_fabsf(delta) < 0.00002f*len2) *ambiguous = 1;
    return delta >= 0;
}

typedef struct { int x, y; } ViewSource;
static inline int view_line(const ViewInput* in, const ViewSource* sources, int count,
                            int x, int y, int index, int h)
{
    for (int n = 0; n < count; ++n) {
        const int dx = x - sources[n].x, dy = y - sources[n].y;
        int major = __builtin_abs(dx), minor = __builtin_abs(dy);
        int advance = dx > 0 ? -h : h, cross = dy > 0 ? -1 : 1;
        if (major < minor) {
            int t = major; major = minor; minor = t;
            t = advance; advance = cross; cross = t;
        }
        // Same target-to-source walk and half-step ties as occlusionCulling.
        int error = major >> 1, i = index, step = 1;
        for (; step < major; ++step) {
            i += advance;
            error += minor;
            if (error >= major) { error -= major; i += cross; }
            if (in->blocked[i]) break;
        }
        if (step >= major) return 1;
    }
    return 0;
}

static inline void view_push(unsigned* stack, unsigned* top, unsigned char* seen, unsigned item)
{
    const int i = item & 65535;
    if (!seen[i]) {
        seen[i] = 1;
        stack[(*top)++] = item;
    }
}

// Reduce the final mask, including its one-tile border, in createChunks order.
// A complete 4x4 chunk is four packed words. The last row/column can be short.
static inline void view_chunks(unsigned char* tiles, int w, int h)
{
    unsigned char* dst = tiles + w*h;
    for (int x = 0; x < w; x += 4) {
        int y = 0;
        if (x+4 <= w) {
            for (; y+4 <= h; y += 4) {
                const unsigned char* row = tiles + x*h + y;
                unsigned a, b, c, d;
                memcpy(&a, row, 4);
                memcpy(&b, row+h, 4);
                memcpy(&c, row+2*h, 4);
                memcpy(&d, row+3*h, 4);
                *dst++ = (a | b | c | d) != 0;
            }
        }
        for (; y < h; y += 4) {
            unsigned visible = 0;
            for (int i = x; i < x+4 && i < w; ++i)
                for (int j = y; j < y+4 && j < h; ++j)
                    visible |= tiles[i*h+j];
            *dst++ = visible != 0;
        }
    }
}

static inline void barony_kernel(const void* input, void* output, unsigned count,
                                 unsigned first, const void* params)
{
    const ViewInput* in = (const ViewInput*)input;
    ViewOutput* out = (ViewOutput*)output;
    const ViewParams* p = (const ViewParams*)params;
    const int w = p->w, h = p->h;
    out->ambiguous = 1;
    if (first || count != 1 || w <= 0 || h <= 0 || w > VIEW_AXIS || h > VIEW_AXIS ||
        w*h > VIEW_CELLS || p->x < 0 || p->x >= w || p->y < 0 || p->y >= h) return;

    // One entry per tile, held in local store. Pack x,y,index to avoid
    // integer division in the flood and mark each tile before enqueueing.
    static unsigned stack[VIEW_CELLS];
    static unsigned char seen[VIEW_CELLS];
    const unsigned sx = (1u << 24) + h, sy = (1u << 16) + 1;
    const int origin = p->x*h + p->y;
    // Rays start at integer tiles. Turning and moving within the camera tile
    // change the cone, but not the line walks. Keep only those answers in
    // local store and compare every opacity byte before reusing them.
    static unsigned char previous[VIEW_CELLS] __attribute__((aligned(16)));
    static unsigned char rays[VIEW_CELLS] __attribute__((aligned(16)));
    static int lastW, lastH, lastOrigin;
    if (w != lastW || h != lastH || origin != lastOrigin ||
        memcmp(previous, in->blocked, w*h) != 0) {
        memcpy(previous, in->blocked, w*h);
        memset(rays, 0, w*h);
        lastW = w;
        lastH = h;
        lastOrigin = origin;
    }
    unsigned top = 1, ambiguous = 0;
    memcpy(seen, in->blocked, w*h);
    memset(out->visible, 0, w*h);
    stack[0] = p->x*sx + p->y*sy;
    seen[origin] = 1;
    ViewSource sources[9];
    int n = 0;
    for (int x = p->x-1; x <= p->x+1; ++x) {
        for (int y = p->y-1; y <= p->y+1; ++y) {
            if (x >= 0 && x < w && y >= 0 && y < h && !in->blocked[x*h+y]) {
                sources[n].x = x; sources[n++].y = y;
            }
        }
    }
    while (top) {
        const unsigned item = stack[--top];
        const int x = item >> 24, y = (item >> 16) & 255, i = item & 65535;
        if (i != origin) {
            unsigned tie = 0;
            const int front = view_front(in->dx[x], in->dy[y], p, &tie);
            // Give the PPU the exact list of uncertain decisions. The mask
            // is usable if every one agrees with its original predicate.
            if (tie) {
                if (ambiguous < VIEW_TIES) out->ties[ambiguous] = (x<<16) | (y<<8) | front;
                ++ambiguous;
            }
            if (!front) continue;
            if (!rays[i]) rays[i] = 1 + view_line(in, sources, n, x, y, i, h);
            if (rays[i] == 1) continue;
        }
        for (int j = x ? i-h : i; j <= (x+1<w ? i+h : i); j += h) {
            if (y) out->visible[j-1] = 1;
            out->visible[j] = 1;
            if (y+1 < h) out->visible[j+1] = 1;
        }
        if (x+1 < w) view_push(stack, &top, seen, item + sx);
        if (y+1 < h) view_push(stack, &top, seen, item + sy);
        if (x) view_push(stack, &top, seen, item - sx);
        if (y) view_push(stack, &top, seen, item - sy);
    }
    view_chunks(out->visible, w, h);
    out->ambiguous = ambiguous;
}
