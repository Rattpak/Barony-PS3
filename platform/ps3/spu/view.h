#pragma once

// Arrays use the game's x * height + y layout. One view fits in one DMA
// each way. Only the prefix through width * height cells is transferred.
enum { VIEW_AXIS = 192, VIEW_CELLS = 14400, VIEW_TIES = 32,
       VIEW_RAW = 16*1024, VIEW_TILE_LIMIT = 9552 };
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
    unsigned char visible[VIEW_CELLS];
} ViewOutput;
