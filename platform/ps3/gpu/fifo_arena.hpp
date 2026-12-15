#pragma once
#include <cstdint>

namespace barony::gpu::detail::arena {

// GCM's IO base stays 1 MiB aligned. The first 256 KiB belongs to the
// default context, the last 512 KiB to captures. Keep both 64 KiB guards.
constexpr unsigned alignment = 0x100000;
#if defined(BARONY_SMALL_FIFO) || defined(BARONY_GPU_CHECK)
constexpr unsigned mapping = 2 * alignment;
#else
// A dense Labyrinth frame can exceed 28K words. A larger command buffer
// amortizes GET waits without changing the render targets or asset pool.
constexpr unsigned mapping = 4 * alignment;
#endif
constexpr unsigned defaults = 0x40000, scratch = mapping - 0x80000;
constexpr unsigned offset = defaults + 0x10000;
#if defined(BARONY_SMALL_FIFO) || defined(BARONY_GPU_CHECK)
// The isolated GPU test intentionally forces rollovers in short sequences.
constexpr unsigned bytes = 0x20000, vertices = 0;
#else
// Share the GCM mapping with two vertex lanes with a guard at each end.
constexpr unsigned vertices = 0x180000;
constexpr unsigned bytes = vertices - 0x10000 - offset;
#endif
constexpr unsigned words = bytes / 4, capacity = words - 4;
constexpr unsigned end = offset + 4 * capacity, frame = 24576;
static_assert(offset >= defaults + 65536 && offset + bytes + 65536 <= scratch);
static_assert(capacity > frame && frame > 4096 && end < offset + bytes);
inline bool active = false;

// ATTRIBUTE_PRXPTR fields can be sign-extended by the PPU compiler when
// converted straight to uintptr_t. GCM effective addresses are 32 bits.
constexpr uintptr_t effective(uintptr_t address) { return uint32_t(address); }

constexpr bool validMemory(uintptr_t allocation, uintptr_t base, unsigned size,
                           uintptr_t local, unsigned localBytes)
{
    constexpr uint64_t top = uint64_t(1) << 32;
    if (!base || base!=allocation || base%alignment || size!=mapping || base>top-size ||
        !local || !localBytes || local>top-localBytes) return false;
    return uint64_t(base)+size <= local || uint64_t(local)+localBytes <= base;
}

constexpr bool separate(uintptr_t base, uintptr_t start, unsigned length)
{
    return start && length && (uint64_t(start)+length <= base+offset || start >= base+offset+bytes);
}

// All parameters here are byte offsets. The original cursor must have
// room to record one word before handing control to the new segment.
constexpr bool validOriginal(uintptr_t begin, uintptr_t first, uintptr_t cursor, uintptr_t limit)
{
    return !((begin|first|cursor|limit)&3u) && begin<=first && first<=cursor &&
           cursor<limit && limit<defaults;
}

constexpr bool validArena(uintptr_t begin, uintptr_t cursor, uintptr_t limit)
{
    return begin==offset && cursor>=begin && !(cursor&3u) && cursor<limit && limit==end;
}

// When GET has reached the last quarter of a linear lap, the first
// half is entirely free. Keep a quarter of the arena between both.
constexpr unsigned prefixWords=words/2;
constexpr bool canWrap(unsigned get,unsigned tail,unsigned group) {
    return group<prefixWords && !(get&3u) &&
        get>=offset+3*bytes/4 && get<=tail && tail<end;
}
constexpr bool consumedJump(unsigned get,unsigned cursor) {
    return !(get&3u) && get>=offset && get<=cursor &&
        cursor<offset+4*prefixWords;
}

template<class Check>
bool checkOffsets(Check check)
{
    for (unsigned i=offset; i<offset+bytes; i+=4096)
        if (!check(i) || !check(i+4092)) return false;
    if (vertices) for (unsigned i=vertices; i<scratch; i+=4096)
        if (!check(i) || !check(i+4092)) return false;
    return check(end) && check(scratch) && check(mapping-4);
}
} // namespace barony::gpu::detail::arena
