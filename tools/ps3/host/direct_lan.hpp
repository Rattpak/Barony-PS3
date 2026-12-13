#pragma once
#include <SDL_net.h>
#include <cstring>

namespace barony::direct {
// Values below are numeric IPv4 values. Store them in network order at the
// SDL_net boundary on both little-endian and big-endian implementations.
constexpr Uint32 workstation = 0x0a010101u;
constexpr Uint32 console = 0x0a010102u;

inline int resolve(IPaddress* address, const char* host, Uint16 port) {
    if (!address || (host && std::strcmp(host, "10.1.1.2"))) return -1;
    SDLNet_Write32(host ? console : workstation, &address->host);
    SDLNet_Write16(port, &address->port);
    return 0;
}

inline bool accepts(const IPaddress& address, const Uint8* data, int length, Uint32 peer) {
    return SDLNet_Read32(&address.host) == peer && address.port &&
        length >= 4 && data && std::memcmp(data, "SCAN", 4) != 0;
}

template<class Transport>
int send(Transport& socket, int channel, UDPpacket& packet, Uint32 peer = console) {
    packet.status = -1;
    if (channel != -1 || packet.len > packet.maxlen ||
            !accepts(packet.address, packet.data, packet.len, peer)) return 0;
    packet.status = socket.send(packet.address, packet.data, packet.len);
    return packet.status == packet.len ? 1 : 0;
}

template<class Transport>
int receive(Transport& socket, UDPpacket& packet, Uint32 peer = console) {
    if (!packet.data || packet.maxlen < 4) return 0;
    IPaddress from{};
    for (unsigned n = 0; n < 8; ++n) {
        const int size = socket.receive(from, packet.data, packet.maxlen);
        if (size < 0) break;
        if (!accepts(from, packet.data, size, peer)) continue;
        packet.channel = -1;
        packet.address = from;
        packet.len = packet.status = size;
        return 1;
    }
    return 0;
}
} // namespace barony::direct
