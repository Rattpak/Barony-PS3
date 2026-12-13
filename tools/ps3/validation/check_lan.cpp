// Isolated, in-memory UDP delivery. No sockets, DNS, interfaces or devices.
#include "src/engine/lan_packets.hpp"
#include "tools/ps3/host/direct_lan.hpp"
#include <array>
#include <cstdio>

using namespace barony;
namespace {
struct Mailbox {
    IPaddress from{};
    std::array<Uint8, 512> data{};
    int length = -1;
};

struct Endpoint {
    IPaddress local;
    Mailbox& incoming;
    Mailbox& outgoing;
    int send(const IPaddress&, const Uint8* data, int length) {
        if (outgoing.length >= 0 || length > int(outgoing.data.size())) return -1;
        outgoing.from = local;
        outgoing.length = length;
        std::memcpy(outgoing.data.data(), data, length);
        return length;
    }
    int receive(IPaddress& source, Uint8* data, int capacity) {
        if (incoming.length < 0 || incoming.length > capacity) return -1;
        const int length = incoming.length;
        source = incoming.from;
        std::memcpy(data, incoming.data.data(), length);
        incoming.length = -1;
        return length;
    }
};

bool matches(const UDPpacket& packet, const char* hex) {
    const char* digits = "0123456789abcdef";
    if (std::strlen(hex) != std::size_t(packet.len * 2)) return false;
    for (int i = 0; i < packet.len; ++i) {
        const auto c = packet.data[i];
        if (digits[c >> 4] != hex[2*i] || digits[c & 15] != hex[2*i+1]) return false;
    }
    return true;
}
} // namespace

// The pinned PPU compiler folds this to a constant. Inspect the object even
// when the big-endian executable cannot run in a workstation test process.
extern "C" int barony_wire_order() {
    Uint8 buffer[8]{};
    SDLNet_Write32(0x89abcdefu, buffer + 1);
    SDLNet_Write16(0x3456u, buffer + 5);
    return buffer[1] == 0x89 && buffer[2] == 0xab && buffer[3] == 0xcd &&
        buffer[4] == 0xef && buffer[5] == 0x34 && buffer[6] == 0x56 &&
        SDLNet_Read32(buffer + 1) == 0x89abcdefu && SDLNet_Read16(buffer + 5) == 0x3456u;
}

#define CHECK(test) do { if (!(test)) { std::printf("FAIL LAN line=%d\n", __LINE__); return 1; } } while (0)
int main() {
#ifdef BARONY_PS3
    static_assert(SDL_BYTEORDER == SDL_BIG_ENDIAN && SDL_DATA_ALIGNED == 1);
#elif defined(_WIN32)
    static_assert(SDL_BYTEORDER == SDL_LIL_ENDIAN && SDL_DATA_ALIGNED == 0);
#endif
    CHECK(barony_wire_order());
    IPaddress pc{}, ps3{}, rejected{};
    CHECK(direct::resolve(&pc, nullptr, 57165) == 0 && SDLNet_Read32(&pc.host) == direct::workstation);
    CHECK(direct::resolve(&ps3, "10.1.1.2", 57165) == 0 && SDLNet_Read32(&ps3.host) == direct::console);
    CHECK(SDLNet_Read16(&pc.port) == 57165 && SDLNet_Read16(&ps3.port) == 57165);
    for (auto name : {"10.1.1.3", "127.0.0.1", "255.255.255.255", "localhost", "10.1.1.2.example"})
        CHECK(direct::resolve(&rejected, name, 57165) == -1);
    for (int role = 0; role < 2; ++role) {
        Mailbox toClient, toServer;
        Endpoint client{role ? pc : ps3, toClient, toServer};
        Endpoint server{role ? ps3 : pc, toServer, toClient};
        const Uint32 clientId = role ? direct::workstation : direct::console;
        const Uint32 serverId = role ? direct::console : direct::workstation;
        Uint8 a[513]{}, b[513]{}, inner[512]{};
        UDPpacket request{}, response{};
        request.data = a + 1;
        response.data = b + 1;
        request.maxlen = response.maxlen = 512;
        request.address = server.local;
        request.len = lan::join(request.data, "Mira", 7, 1, 0xde, 0xad, "v5.0.2", 2,
            0xaabbccddu, 0x1f2e3d4cu, 0x8090a0b0u);
        CHECK(matches(request, "4a4f494e4d69726100000000000000000000000000000000000000000000000000000000"
            "00000007000000010000dead76352e302e32000002aabbccdd1f2e3d4c8090a0b0"));
        CHECK(direct::send(client, -1, request, serverId) == 1);
        CHECK(direct::receive(server, response, clientId) == 1 && response.len == 69);
        CHECK(response.address.host == client.local.host && response.address.port == client.local.port);
        CHECK(!std::memcmp(request.data, response.data, 69));
        CHECK(SDLNet_Read32(response.data + 57) == 0xaabbccddu);
        CHECK(SDLNet_Read32(response.data + 61) == 0x1f2e3d4cu);
        CHECK(SDLNet_Read32(response.data + 65) == 0x8090a0b0u);

        // Fresh four-slot lobby, including the six flags and fixed-width
        // name fields consumed by the stock HELO parser.
        lan::hello(inner, 1);
        for (int i = 0; i < 4; ++i) {
            auto* chunk = inner + 8 + 38 * i;
            chunk[0] = i >= 2;
            chunk[2] = i == 1 ? 7 : 0;
            lan::text(chunk + 6, 32, i == 0 ? "Host" : (i == 1 ? "Mira" : ""));
        }
        response.len = lan::reliable(response.data, 512, 0, 0x12345678, inner, 160);
        CHECK(response.len == 169 && direct::send(server, -1, response, clientId) == 1);
        CHECK(direct::receive(client, request, serverId) == 1 && request.len == 169);
        CHECK(!std::memcmp(request.data, "SAFE\0\x12\x34\x56\x78HELO\0\0\0\1", 17));
        CHECK(!std::memcmp(request.data + 9, inner, 160));
        lan::acknowledge(request.data);
        request.len = 9;
        CHECK(matches(request, "474f54500012345678"));
        CHECK(direct::send(client, -1, request, serverId) == 1);
        CHECK(direct::receive(server, response, clientId) == 1 && response.len == 9);
        CHECK(SDLNet_Read32(response.data + 5) == 0x12345678u);

        const int length = lan::level(inner, true, 784521445, 0x10203040, 17);
        response.len = lan::reliable(response.data, 512, 0, 0xfedcba98, inner, length);
        CHECK(matches(response, "5341464500fedcba984c564c43012ec2d8e5102030401100"));
        CHECK(direct::send(server, -1, response, clientId) == 1);
        CHECK(direct::receive(client, request, serverId) == 1 && request.len == 24);
        CHECK(SDLNet_Read32(request.data + 14) == 784521445 && SDLNet_Read32(request.data + 18) == 0x10203040);
        CHECK(lan::reliable(response.data, 512, 0, 0, inner, 503) == 512);
        CHECK(lan::reliable(response.data, 512, 0, 0, inner, 504) == 0);
        CHECK(lan::reliable(response.data, 512, 0, 0, inner, -1) == 0);

        std::memcpy(request.data, "SCAN", 4);
        request.len = 4;
        CHECK(direct::send(client, -1, request, serverId) == 0);
        std::memcpy(request.data, "DISC", 4);
        request.address.host = 0xffffffffu;
        CHECK(direct::send(client, -1, request, serverId) == 0 && toServer.length == -1);
        toServer.from = request.address;
        toServer.length = 4;
        CHECK(direct::receive(server, response, clientId) == 0);
        request.address = server.local;
        request.data[4] = 1;
        request.len = 5;
        CHECK(direct::send(client, -1, request, serverId) == 1);
        CHECK(direct::receive(server, response, clientId) == 1 && matches(response, "4449534301"));
        CHECK(direct::receive(server, response, clientId) == 0);
    }
    std::puts("PASS LAN in-memory both directions JOIN HELO SAFE GOTP LVLC DISC and peer policy");
    return 0;
}
