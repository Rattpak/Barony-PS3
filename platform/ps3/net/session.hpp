#pragma once
#include "lan.h"
#include <SDL_net.h>
#include <cstring>

namespace barony::session {
inline unsigned portNumber(const char* text) {
    if (!text) return 0;
    unsigned result = 0;
    for (unsigned i = 0; text[i]; ++i) {
        if (i >= 5 || text[i] < '0' || text[i] > '9') return 0;
        result = result * 10 + unsigned(text[i] - '0');
    }
    return barony_lan_port(result) ? result : 0;
}

// The transport validates the four octets. A bare IPv4 address uses the
// standard port. Reject a malformed explicit port before narrowing to Uint16.
inline bool split(const char* text, char (&host)[16], Uint16& port, Uint16 fallback) {
    if (!text || !*text) return false;
    const char* colon = std::strchr(text, ':');
    const size_t n = colon ? size_t(colon - text) : std::strlen(text);
    if (!n || n >= sizeof(host)) return false;
    port = colon ? Uint16(portNumber(colon + 1)) : fallback;
    if (!barony_lan_port(port)) return false;
    std::memcpy(host, text, n);
    host[n] = 0;
    return true;
}

inline bool same(const IPaddress& a, const IPaddress& b) {
    return a.host == b.host && a.port == b.port;
}

inline bool valid(const UDPpacket& p) {
    return p.data && p.len >= 4 && p.len <= p.maxlen && p.address.port;
}

inline bool envelope(const UDPpacket& p, unsigned sender) {
    if (!std::memcmp(p.data, "GOTP", 4)) return p.len == 9 && p.data[4] == 0;
    if (std::memcmp(p.data, "SAFE", 4)) return true;
    return p.len >= 13 && p.data[4] == sender && std::memcmp(p.data + 9, "JOIN", 4) != 0;
}

inline bool fromServer(const UDPpacket& p, const IPaddress& server) {
    if (!valid(p) || !same(p.address, server)) return false;
    // JOIN from the server announces a new player to existing clients.
    if (!std::memcmp(p.data, "SAFE", 4)) return p.len >= 13 && p.data[4] == 0;
    return envelope(p, 0);
}

inline bool hello(const UDPpacket& p, const IPaddress& server, unsigned players, bool saved) {
    if (!fromServer(p, server)) return false;
    const int offset = !std::memcmp(p.data, "SAFE", 4) ? 9 : 0;
    if (p.len < offset + 8 || std::memcmp(p.data + offset, "HELO", 4)) return false;
    const auto slot = SDLNet_Read32(p.data + offset + 4);
    const int expected = offset + 8 + (slot >= players ? 0 : int(players) * (saved ? 98 : 38));
    return slot && slot <= players + 6 && p.len == expected;
}

// Only the lobby may accept a new endpoint. After JOIN the exact observed
// IPv4 and source port identify each player, including behind a NAT.
inline bool fromClient(const UDPpacket& p, const IPaddress* peers, const bool* disconnected,
                       unsigned players, bool lobby, unsigned classes, unsigned races) {
    if (!valid(p) || !peers) return false;
    const bool join = !std::memcmp(p.data, "JOIN", 4);
    for (unsigned i = 1; i < players; ++i) {
        if (!disconnected[i] && same(p.address, peers[i - 1])) return !join && envelope(p, i);
    }
    return lobby && join && p.len == 69 && p.data[56] < players &&
        std::memchr(p.data + 4, 0, 32) && std::memchr(p.data + 48, 0, 8) &&
        SDLNet_Read32(p.data + 36) < classes && SDLNet_Read32(p.data + 40) <= 1 &&
        p.data[47] < races;
}
} // namespace barony::session
