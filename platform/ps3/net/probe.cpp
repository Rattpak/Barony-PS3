// Offline link test. Taking volatile addresses keeps the transport symbols in
// the ELF even with section GC. This probe never opens a socket.
#include <SDL_net.h>
#include "lan.h"
#include <cstdio>
#include <cstring>

template<auto Function> static bool linked() {
    auto volatile address = Function;
    return address != nullptr;
}

int main(int, char**) {
    static_assert(SDL_NET_COMPILEDVERSION == SDL_VERSIONNUM(2, 2, 0));
    static_assert(SDL_BYTEORDER == SDL_BIG_ENDIAN && SDL_DATA_ALIGNED == 1);
    if (!(linked<barony_lan_ipv4>() && linked<barony_lan_gateway>() && linked<barony_lan_netmask>() &&
          linked<SDLNet_UDP_Open>() && linked<SDLNet_UDP_Close>() &&
          linked<SDLNet_UDP_Send>() && linked<SDLNet_UDP_Recv>() &&
          linked<SDLNet_TCP_Open>() && linked<SDLNet_TCP_Close>() &&
          linked<SDLNet_TCP_Send>() && linked<SDLNet_TCP_Recv>() &&
          linked<SDLNet_AddSocket>() && linked<SDLNet_DelSocket>() &&
          linked<SDLNet_CheckSockets>() && linked<SDLNet_GetError>())) {
        return 1;
    }
    if (SDLNet_Init() < 0) { return 2; }
    UDPpacket* packet = SDLNet_AllocPacket(8);
    auto sockets = SDLNet_AllocSocketSet(1);
    if (!packet || !sockets) {
        if (packet) { SDLNet_FreePacket(packet); }
        if (sockets) { SDLNet_FreeSocketSet(sockets); }
        SDLNet_Quit();
        return 3;
    }
    const Uint8 expected[] = {0, 0x12, 0x34, 0x56, 0x78, 0xab, 0xcd, 0};
    std::memset(packet->data, 0, sizeof(expected));
    SDLNet_Write32(0x12345678, packet->data + 1);
    SDLNet_Write16(0xabcd, packet->data + 5);
    IPaddress peer{};
    bool valid = std::memcmp(expected, packet->data, sizeof(expected)) == 0 &&
        SDLNet_Read32(packet->data + 1) == 0x12345678 &&
        SDLNet_Read16(packet->data + 5) == 0xabcd &&
        SDLNet_TCP_AddSocket(sockets, nullptr) == 0 &&
        SDLNet_TCP_DelSocket(sockets, nullptr) == 0 &&
        !SDLNet_SocketReady(nullptr) &&
        SDLNet_ResolveHost(&peer, "10.1.1.1", 57165) == 0 &&
        peer.host == 0x0a010101 && peer.port == 57165 &&
        SDLNet_ResolveHost(&peer, "192.168.20.4", 57165) == 0 &&
        peer.host == 0xc0a81404 && peer.port == 57165 &&
        std::strcmp(SDLNet_ResolveIP(&peer), "192.168.20.4") == 0 &&
        SDLNet_ResolveHost(&peer, nullptr, 57165) == 0 && peer.host == 0 &&
        SDLNet_ResolveHost(&peer, "10.1.1.1", 57168) < 0 &&
        SDLNet_ResolveHost(&peer, "255.255.255.255", 57165) < 0;
    SDLNet_FreeSocketSet(sockets);
    SDLNet_FreePacket(packet);
    SDLNet_Quit();
    std::printf("SDL2_net offline packet test %s\n", valid ? "PASS" : "FAIL");
    return valid ? 0 : 4;
}
