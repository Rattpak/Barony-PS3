#pragma once
#include <stdint.h>

#ifdef __SPU__
#include <spu_intrinsics.h>

// Collapse 16 word comparisons to 16 bytes, still in map storage order.
// Every byte of a comparison word is either 0xff (clear) or 0 (opaque).
static inline vec_uchar16 barony_clear_words(const vec_int4* t, vec_int4 transparent)
{
    const vec_int4 zero = spu_splats(0);
    const vec_uchar16 half = {0,1,4,5,8,9,12,13,16,17,20,21,24,25,28,29};
    const vec_uchar16 byte = {0,2,4,6,8,10,12,14,16,18,20,22,24,26,28,30};
    const vec_uint4 a = spu_or(spu_cmpeq(t[0], zero), spu_cmpeq(t[0], transparent));
    const vec_uint4 b = spu_or(spu_cmpeq(t[1], zero), spu_cmpeq(t[1], transparent));
    const vec_uint4 c = spu_or(spu_cmpeq(t[2], zero), spu_cmpeq(t[2], transparent));
    const vec_uint4 d = spu_or(spu_cmpeq(t[3], zero), spu_cmpeq(t[3], transparent));
    return (vec_uchar16)spu_shuffle(spu_shuffle(a,b,half), spu_shuffle(c,d,half), byte);
}
#endif

// SPU addresses must be 16-byte aligned. n counts cells, each three words.
static inline void barony_opacity(const int32_t* tiles, unsigned char* blocked,
                                  unsigned n, int32_t transparent)
{
#ifdef __SPU__
    const vec_int4 clear = spu_splats((int)transparent);
    const vec_uchar16 one = spu_splats((unsigned char)1);
    // Select bytes 3*i + layer across the 48-byte stream. The first shuffle
    // handles offsets 0..31. The second fills the tail from the third vector.
    const vec_uchar16 head0 = {0,3,6,9,12,15,18,21,24,27,30,0,0,0,0,0};
    const vec_uchar16 head1 = {1,4,7,10,13,16,19,22,25,28,31,0,0,0,0,0};
    const vec_uchar16 head2 = {2,5,8,11,14,17,20,23,26,29,0,0,0,0,0,0};
    const vec_uchar16 tail0 = {0,1,2,3,4,5,6,7,8,9,10,17,20,23,26,29};
    const vec_uchar16 tail1 = {0,1,2,3,4,5,6,7,8,9,10,18,21,24,27,30};
    const vec_uchar16 tail2 = {0,1,2,3,4,5,6,7,8,9,16,19,22,25,28,31};
    for (; n >= 16; n -= 16, tiles += 48, blocked += 16) {
        const vec_int4* t = (const vec_int4*)tiles;
        const vec_uchar16 a = barony_clear_words(t, clear);
        const vec_uchar16 b = barony_clear_words(t + 4, clear);
        const vec_uchar16 c = barony_clear_words(t + 8, clear);
        const vec_uchar16 x = spu_shuffle(spu_shuffle(a,b,head0),c,tail0);
        const vec_uchar16 y = spu_shuffle(spu_shuffle(a,b,head1),c,tail1);
        const vec_uchar16 z = spu_shuffle(spu_shuffle(a,b,head2),c,tail2);
        *(vec_uchar16*)blocked = spu_andc(one, spu_or(spu_or(x,y),z));
    }
#endif
    for (; n; --n, tiles += 3, ++blocked) {
        *blocked = tiles[0] && tiles[1] && tiles[2] && tiles[0] != transparent &&
                   tiles[1] != transparent && tiles[2] != transparent;
    }
}

// The lightmap walks linear indices, including across column boundaries.
// blocked and dst are distinct, 16-byte aligned arrays of exactly cells bytes.
static inline void barony_neighbors(const unsigned char* blocked, unsigned char* dst,
                                    unsigned cells, unsigned h)
{
    unsigned i = 0;
#ifdef __SPU__
    // Copy once in local store. Guard vectors filled with ones let the inner
    // loop read either side of the map without branches or external padding.
    enum { maxCells = 9552, maxHeight = 192, halo = maxHeight/16 + 1 };
    if (cells >= 16 && cells <= maxCells && h <= maxHeight) {
        static vec_uchar16 scratch[maxCells/16 + 2*halo];
        vec_uchar16* v = scratch + halo;
        const vec_uchar16 one = spu_splats((unsigned char)1);
        const vec_uchar16 zero = spu_splats((unsigned char)0);
        const int blocks = cells / 16, offset = h / 16;
        for (int j = 0; j <= offset; ++j) {
            v[-1-j] = one;
            v[blocks+j] = one;
        }
        for (int j = 0; j < blocks; ++j) {
            const vec_uchar16 bytes = ((const vec_uchar16*)blocked)[j];
            v[j] = spu_andc(one, spu_cmpeq(bytes, zero));
        }
        for (unsigned j = cells & ~15u; j < cells; ++j)
            ((unsigned char*)v)[j] = !!blocked[j];

        const vec_uchar16 lanes = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15};
        const vec_uchar16 plus = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
        const vec_uchar16 minus = {15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30};
        // All byte sums are <= 31, so word addition cannot carry across lanes.
        const unsigned r = h & 15;
        const vec_uchar16 right = (vec_uchar16)spu_add((vec_uint4)lanes, spu_splats(r*0x01010101u));
        const vec_uchar16 left = (vec_uchar16)spu_add((vec_uint4)lanes, spu_splats((16u-r)*0x01010101u));
        for (int j = 0; j < blocks; ++j) {
            const vec_uchar16 a = spu_shuffle(v[j], v[j+1], plus);
            const vec_uchar16 b = spu_shuffle(v[j+offset], v[j+offset+1], right);
            const vec_uchar16 c = spu_shuffle(v[j-1], v[j], minus);
            const vec_uchar16 d = spu_shuffle(v[j-offset-1], v[j-offset], left);
            // The normalized 0/1 bytes stay independent under word shifts.
            const vec_uint4 ab = spu_or(spu_sl((vec_uint4)a, 1u), spu_sl((vec_uint4)b, 2u));
            const vec_uint4 cd = spu_or(spu_sl((vec_uint4)c, 3u), spu_sl((vec_uint4)d, 4u));
            ((vec_uchar16*)dst)[j] = spu_or(v[j], (vec_uchar16)spu_or(ab, cd));
        }
        i = cells & ~15u;
    }
#endif
    for (; i < cells; ++i) {
        dst[i] = (blocked[i] ? 1 : 0) | (i+1 >= cells || blocked[i+1] ? 2 : 0) |
                 (h >= cells-i || blocked[i+h] ? 4 : 0) | (!i || blocked[i-1] ? 8 : 0) |
                 (i < h || blocked[i-h] ? 16 : 0);
    }
}
