// Exercise the production PS3 admission rules with the game's packet writers.
#include "platform/ps3/net/session.hpp"
#include "src/engine/lan_packets.hpp"
#include <cassert>
#include <cstdio>
#include <initializer_list>

using namespace barony;

static void addresses() {
    char host[16];
    Uint16 port = 0;
    constexpr Uint16 standard = 57165;
    assert(session::split("10.1.1.1", host, port, standard));
    assert(!std::strcmp(host, "10.1.1.1") && port == standard);
    assert(session::split("192.168.100.115:1024", host, port, standard));
    assert(!std::strcmp(host, "192.168.100.115") && port == 1024);
    assert(session::split("203.0.113.45:65535", host, port, standard));
    assert(!std::strcmp(host, "203.0.113.45") && port == 65535);
    assert(!session::split(nullptr, host, port, standard));
    assert(!session::split("10.1.1.1", host, port, 0));
    // Dotted decimal validation is delegated to the resolver in check_lan_sockets.c.
    for (const char* text : {"", ":57165", "1234567890123456", "10.1.1.1:",
             "10.1.1.1:0", "10.1.1.1:1023", "10.1.1.1:65536", "10.1.1.1:157165",
             "10.1.1.1:5.7", "10.1.1.1:57165 ", "10.1.1.1:-1024", "10.1.1.1:1:2",
             "10.1.1.1:57168", "10.1.1.1:57169", "10.1.1.1:57170", "10.1.1.1:57172"})
        assert(!session::split(text, host, port, standard));
}

int main() {
    addresses();
    constexpr unsigned slots = 4, classes = 26, races = 18;
    const IPaddress server{0x0a010101u, 57165};
    // Two players behind one router, including a remapped source port.
    IPaddress peers[slots - 1]{{0xcb00712du, 58127}, {0xcb00712du, 57168}, {}};
    bool offline[slots]{false, false, true, true};
    Uint8 bytes[513]{}, payload[512]{};
    UDPpacket p{};
    p.maxlen = 512;
    p.data = bytes + 1;
    p.address = peers[1];
    auto client = [&](bool lobby) {
        return session::fromClient(p, peers, offline, slots, lobby, classes, races);
    };
    // MainMenu::sendJoinRequest sends a plain JOIN. Slot 0 accepts any seat.
    auto join = [&](Uint8 slot) {
        p.len = lan::join(p.data, "Mira", classes - 1, 1, 0, races - 1, "v5.0.2",
                          slot, slot ? 123 : 0, slot ? 456 : 0, slot ? 789 : 0);
    };
    join(0);
    assert(p.len == 69 && client(true) && !client(false));
    join(2);
    assert(client(true));
    p.len = 68;
    assert(!client(true));
    p.len = 70;
    assert(!client(true));
    join(slots);
    assert(!client(true));
    join(0);
    SDLNet_Write32(classes, p.data + 36);
    assert(!client(true));
    join(0);
    SDLNet_Write32(2, p.data + 40);
    assert(!client(true));
    join(0);
    p.data[47] = races;
    assert(!client(true));
    join(0);
    std::memset(p.data + 4, 'x', 32);
    assert(!client(true));
    join(0);
    std::memset(p.data + 48, 'x', 8);
    assert(!client(true));
    join(0);
    offline[2] = false;
    assert(!client(true)); // duplicate JOIN cannot occupy another slot
    std::memcpy(payload, p.data, p.len);
    p.len = lan::reliable(p.data, p.maxlen, 2, 123, payload, p.len);
    assert(!client(true) && !client(false));

    std::memcpy(payload, "KPAL", 4);
    payload[4] = 2;
    p.len = lan::reliable(p.data, p.maxlen, 2, 123, payload, 5);
    assert(client(true) && client(false));
    p.address = peers[0];
    assert(!client(true));
    p.address = peers[1];
    p.data[4] = 0;
    assert(!client(false));
    p.data[4] = slots;
    assert(!client(false));
    p.data[4] = 2;
    p.len = 12;
    assert(!client(false));
    lan::acknowledge(p.data);
    p.len = 9;
    assert(p.data[4] == 0 && SDLNet_Read32(p.data + 5) == 123 && client(false));
    p.data[4] = 2;
    assert(!client(false));
    p.data[4] = 0;
    p.address.port++;
    assert(!client(true));
    p.address = server;
    assert(session::fromServer(p, server));
    for (int n : {3, 8, 10, 513}) {
        p.len = n;
        assert(!session::fromServer(p, server));
    }

    // lobbyPlayerJoinRequest announces new seats to existing peers via SAFE JOIN.
    std::memcpy(payload, "JOIN", 4);
    payload[4] = 2;
    lan::text(payload + 9, 32, "Mira");
    p.len = lan::reliable(p.data, p.maxlen, 0, 124, payload, 41);
    assert(session::fromServer(p, server));
    p.data[4] = 1;
    assert(!session::fromServer(p, server));
    // MainMenu reads six flags and a name for each slot, plus ten equipment
    // records per player when resuming. The error reply contains only the code.
    for (bool saved : {false, true}) {
        const int chunk = 6 + 32 + (saved ? 10 * 6 : 0);
        const int length = 8 + slots * chunk;
        std::memset(payload, 0, sizeof(payload));
        lan::hello(payload, 2);
        for (unsigned slot = 0; slot < slots; ++slot)
            lan::text(payload + 8 + slot * chunk + 6, 32, slot ? "Guest" : "Host");
        std::memcpy(p.data, payload, length);
        p.len = length;
        assert(session::hello(p, server, slots, saved));
        p.len = lan::reliable(p.data, p.maxlen, 0, 125, payload, length);
        assert(p.len == (saved ? 409 : 169) && session::hello(p, server, slots, saved));
        assert(!session::hello(p, server, slots, !saved));
        ++p.address.port;
        assert(!session::hello(p, server, slots, saved));
        p.address = server;
        ++p.address.host;
        assert(!session::hello(p, server, slots, saved));
        p.address = server;
        --p.len;
        assert(!session::hello(p, server, slots, saved));
        for (unsigned code : {0u, slots, slots + 6, slots + 7}) {
            lan::hello(payload, code);
            p.len = lan::reliable(p.data, p.maxlen, 0, 126, payload, 8);
            assert(session::hello(p, server, slots, saved) == (code >= slots && code <= slots + 6));
        }
    }
    std::puts("PASS PS3 direct addresses, lobby admission, saved games and sender/port matching");
}
