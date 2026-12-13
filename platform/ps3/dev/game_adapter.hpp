#pragma once

namespace barony::dev {
// A single value snapshot. No pointers to mutable game or allocator state.
struct PoolStats {
    unsigned images, text, names, voxels, entities, stats, map, spells, audio, saves;
    unsigned rimages, rtext;
    bool valid;
};
#ifdef BARONY_PS3_DEBUG_PROFILE
void reportPoolTimes();
#endif
// Main thread only. Copy the whole snapshot before publishing it.
// Memory is in bytes. GPU counters and wait time are cumulative, including
// FIFO waits. UINT_MAX for spu_jobs means no SPU telemetry is available.
struct GameStats {
    char state[20], map[80];
    int level;
    unsigned seed, xdr_free, xdr_total, spu_jobs;
    char region[32];
    unsigned ticks, draws, triangles, uploads, waits, textures, rsx_used, rsx_total;
    unsigned secret, cheats;
    bool cheats_control;
    int hp, max_hp, mp, max_mp;
    unsigned long long wait_us;
    PoolStats pools;
};

void sample(GameStats& out);
// A single null-terminated ASCII command, at most 96 bytes before the NUL.
bool execute(const char* command, char* response, unsigned capacity);
}
