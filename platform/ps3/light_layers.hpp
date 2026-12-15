#pragma once

#include <cstdint>
#if defined(__PPU__) && defined(__ALTIVEC__)
#include <altivec.h>
#undef vector
#undef bool
#undef pixel
#endif

namespace barony::render::light {

// Validate the whole stamp once. Every cell is 16 bytes. VMX would round
// a misaligned address down, and non-Java mode flushes subnormals.
template<unsigned Layers, class Maps, class Cell>
inline bool packed(Maps& maps, const Cell* cells) {
    static_assert(sizeof(Cell) == 16);
    std::uintptr_t bits = reinterpret_cast<std::uintptr_t>(cells);
    for (unsigned i = 0; i < Layers; ++i)
        bits |= reinterpret_cast<std::uintptr_t>(maps[i].data());
    if (bits & 15) return false;
#if defined(__PPU__) && defined(__ALTIVEC__)
    const auto vscr = vec_mfvscr();
    unsigned words[4];
    __builtin_memcpy(words, &vscr, sizeof(words));
    if (words[3] & 0x10000u) return false;
#elif defined(__PPU__)
    return false;
#endif
    return true;
}

// Keep every addition, including +0 on a -0 destination. No reassociation
// across different light sources and no vector-valued ABI at the boundary.
template<unsigned Layers, bool Subtract, class Maps, class Cell>
inline void apply(Maps& maps, unsigned offset, const Cell& cell) {
    using Color = float __attribute__((vector_size(16)));
    Color value;
    __builtin_memcpy(&value, __builtin_assume_aligned(&cell, 16), sizeof(value));
    for (unsigned i = 0; i < Layers; ++i) {
        void* destination = __builtin_assume_aligned(&maps[i][offset], 16);
        Color base;
        __builtin_memcpy(&base, destination, sizeof(base));
        base = Subtract ? base - value : base + value;
        __builtin_memcpy(destination, &base, sizeof(base));
    }
}

}
