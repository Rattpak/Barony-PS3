#pragma once

// Arrays use the game's x * height + y layout. One view fits in one DMA
// each way. The output adds one byte per 4x4 chunk after the tile bytes.
// ceil(w/4)*ceil(h/4) <= (VIEW_CELLS + 6*VIEW_AXIS + 9)/16 < 1024.
enum { VIEW_AXIS = 192, VIEW_CELLS = 14400, VIEW_TIES = 32,
       VIEW_RAW = 16*1024, VIEW_TILE_LIMIT = 9552, VIEW_CHUNKS = 1024 };
static inline unsigned view_chunk_count(unsigned w, unsigned h)
{
    return ((w + 3) >> 2) * ((h + 3) >> 2);
}
typedef struct {
    float dx[VIEW_AXIS], dy[VIEW_AXIS];
    unsigned char blocked[VIEW_CELLS];
} ViewInput;
typedef struct {
    int w, h, x, y;
    float forwardX, forwardY, cutoff;
    int rawTiles, transparent;
} ViewParams;
typedef struct {
    unsigned ambiguous;
    unsigned ties[VIEW_TIES];
    unsigned char visible[VIEW_CELLS + VIEW_CHUNKS];
} ViewOutput;
