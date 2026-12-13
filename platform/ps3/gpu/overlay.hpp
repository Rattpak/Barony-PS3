#pragma once
#include "gpu.hpp"

namespace barony::gpu::detail {

// Original 5 x 7 diagnostic alphabet. Five low bits per row, left pixel first.
inline const uint8_t *glyph(unsigned char c)
{
    static constexpr uint8_t symbols[][7] = {
        {14,17,19,21,25,17,14}, {4,12,4,4,4,4,14}, {14,17,1,2,4,8,31},
        {30,1,1,14,1,1,30}, {2,6,10,18,31,2,2}, {31,16,16,30,1,1,30},
        {14,16,16,30,17,17,14}, {31,1,2,4,8,8,8}, {14,17,17,14,17,17,14},
        {14,17,17,15,1,1,14},
        {14,17,17,31,17,17,17}, {30,17,17,30,17,17,30}, {15,16,16,16,16,16,15},
        {30,17,17,17,17,17,30}, {31,16,16,30,16,16,31}, {31,16,16,30,16,16,16},
        {15,16,16,23,17,17,15}, {17,17,17,31,17,17,17}, {14,4,4,4,4,4,14},
        {7,2,2,2,2,18,12}, {17,18,20,24,20,18,17}, {16,16,16,16,16,16,31},
        {17,27,21,21,17,17,17}, {17,25,25,21,19,19,17}, {14,17,17,17,17,17,14},
        {30,17,17,30,16,16,16}, {14,17,17,17,21,18,13}, {30,17,17,30,20,18,17},
        {15,16,16,14,1,1,30}, {31,4,4,4,4,4,4}, {17,17,17,17,17,17,14},
        {17,17,17,17,17,10,4}, {17,17,17,21,21,21,10}, {17,17,10,4,10,17,17},
        {17,17,10,4,4,4,4}, {31,1,2,4,8,16,31},
        {14,17,1,2,4,0,4}, {4,4,4,4,4,0,4}, {0,4,4,0,4,4,0},
        {0,0,0,0,0,0,4}, {0,0,0,0,0,4,8}, {0,0,0,31,0,0,0},
        {0,0,0,0,0,0,31}, {1,1,2,4,8,16,16}, {16,16,8,4,2,1,1},
        {0,4,4,31,4,4,0}, {0,0,31,0,31,0,0}, {9,17,2,4,8,17,18},
        {10,10,31,10,31,10,10}, {6,8,8,8,8,8,6}, {12,2,2,2,2,2,12},
        {14,8,8,8,8,8,14}, {14,2,2,2,2,2,14}
    };
    if (c >= '0' && c <= '9') return symbols[c-'0'];
    if (c >= 'a' && c <= 'z') c -= 'a'-'A';
    if (c >= 'A' && c <= 'Z') return symbols[10+c-'A'];
    static constexpr char punctuation[] = "?!:.,-_/\\+=%#()[]";
    static_assert(sizeof(symbols)/sizeof(symbols[0]) == 36 + sizeof(punctuation) - 1);
    for (unsigned i = 0; punctuation[i]; ++i)
        if (c == punctuation[i]) return symbols[36+i];
    return symbols[36];
}

template<class Paint>
bool textRuns(int w, int h, int x, int y, int scale, const char *text, Paint paint)
{
    if (!text || scale < 1 || scale > 4096 || w < 1 || h < 1) return false;
    int64_t left = x, top = y;
    for (; *text && top < h; ++text) {
        if (*text == '\r') continue;
        if (*text == '\n') { left = x; top += 8*scale; continue; }
        if (*text == '\t') { left += 24*scale; continue; }
        const auto *rows = glyph(*text);
        if (*text != ' ' && left < w && left + 5*scale > 0 && top + 7*scale > 0) {
            for (int row = 0; row < 7; ++row) {
                const int64_t sy = top + row*scale;
                if (sy >= h || sy + scale <= 0) continue;
                for (int col = 0; col < 5;) {
                    if (!(rows[row] & (16 >> col))) { ++col; continue; }
                    const int start = col;
                    while (col < 5 && (rows[row] & (16 >> col))) ++col;
                    const int64_t sx = left + start*scale, ex = left + col*scale;
                    if (sx >= w || ex <= 0) continue;
                    const int x0 = sx < 0 ? 0 : int(sx), y0 = sy < 0 ? 0 : int(sy);
                    const int x1 = ex > w ? w : int(ex), y1 = sy + scale > h ? h : int(sy + scale);
                    if (!paint(Rect{x0,y0,x1-x0,y1-y0})) return false;
                }
            }
        }
        left += 6*scale;
    }
    return true;
}

} // namespace barony::gpu::detail
