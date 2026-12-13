#pragma once
#include <SDL_net.h>
#include <cstddef>
#include <cstring>

namespace barony::lan {
// The game uses big-endian network order, including at unaligned offsets.
// Preserve upstream wire lengths and terminate fixed-size text fields.
inline void text(Uint8* out, std::size_t capacity, const char* source) {
    std::size_t n = 0;
    while (n + 1 < capacity && source[n]) ++n;
    std::memcpy(out, source, n);
    std::memset(out + n, 0, capacity - n);
}

inline int join(Uint8* out, const char* name, Uint32 playerClass, Uint32 sex,
                Uint8 appearance, Uint8 race, const char* version, Uint8 slot,
                Uint32 seed, Uint32 game, Uint32 lobby) {
    std::memcpy(out, "JOIN", 4);
    text(out + 4, 32, name);
    SDLNet_Write32(playerClass, out + 36);
    SDLNet_Write32(sex, out + 40);
    SDLNet_Write32((Uint32(appearance) << 8) | race, out + 44);
    text(out + 48, 8, version);
    out[56] = slot;
    SDLNet_Write32(seed, out + 57);
    SDLNet_Write32(game, out + 61);
    SDLNet_Write32(lobby, out + 65);
    return 69;
}

inline void hello(Uint8* out, Uint32 slot) {
    std::memcpy(out, "HELO", 4);
    SDLNet_Write32(slot, out + 4);
}

inline int reliable(Uint8* out, int capacity, Uint8 sender, Uint32 number,
                    const Uint8* payload, int length) {
    if (length < 0 || capacity < 9 || length > capacity - 9) return 0;
    std::memcpy(out, "SAFE", 4);
    out[4] = sender;
    SDLNet_Write32(number, out + 5);
    std::memcpy(out + 9, payload, length);
    return length + 9;
}

inline void acknowledge(Uint8* inPlace) {
    // Stock GOTP terminates its tag with zero. The original sequence number
    // stays at offset 5 and the caller restores the inner packet afterwards.
    std::memcpy(inPlace, "GOTP", 5);
}

inline int level(Uint8* out, bool secret, Uint32 seed, Uint32 lastUid, Uint8 floor) {
    std::memcpy(out, "LVLC", 4);
    out[4] = secret;
    SDLNet_Write32(seed, out + 5);
    SDLNet_Write32(lastUid, out + 9);
    out[13] = floor;
    out[14] = 0;
    return 15;
}
} // namespace barony::lan
