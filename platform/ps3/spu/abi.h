#pragma once

#include <stdint.h>

// Shared by two different compilers. Never put a native pointer in this block.
// The effective addresses are fixed at thread startup.
enum {
    BARONY_SPU_CHUNK = 16 * 1024,
    BARONY_SPU_PARAMS = 256,
    // Reply words 0 and 4 are the completion and early opacity tickets.
    BARONY_SPU_TICKS = 8
};

typedef struct {
    uint32_t count;
    uint32_t inputStride;
    uint32_t outputStride;
    uint32_t chunkCount;
    uint8_t params[BARONY_SPU_PARAMS];
} BaronySpuJob;

// The SPU C runtime consumes the fourth thread argument. Keep the reply
// and command in separate cache lines under one effective address.
typedef struct {
    volatile uint32_t reply[32];
    BaronySpuJob command;
} BaronySpuMailbox;

// Signal 1 delivers one ticket at a time. Reserve the endpoints for startup
// and shutdown so an old result can never satisfy the next submission.
#define BARONY_SPU_BOOT 0u
#define BARONY_SPU_STOP UINT32_MAX
