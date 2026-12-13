#pragma once
#ifndef NDEBUG
#include <cstdint>

namespace barony::gpu::detail::arena {

// Relative to the start of the application's existing 1 MiB IO mapping.
// Leave a 64 KiB gap on both sides of the experimental command buffer.
constexpr unsigned mapping = 0x100000, defaults = 0x40000, scratch = 0x80000;
constexpr unsigned offset = 0x50000, bytes = 0x20000;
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
    if (!base || base!=allocation || base%mapping || size!=mapping || base>top-size ||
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

template<class Check>
bool checkOffsets(Check check)
{
    for (unsigned i=offset; i<offset+bytes; i+=4096)
        if (!check(i) || !check(i+4092)) return false;
    return check(end) && check(scratch) && check(mapping-4);
}
} // namespace barony::gpu::detail::arena
#endif
