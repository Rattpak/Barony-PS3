#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include "direct_lan.hpp"
#include <new>

namespace {
// Only the offline reference uses this direct UDP transport. SDLNet_Init
// owns Winsock startup. No listener exists before the game opens a lobby.
struct Endpoint {
    SOCKET fd;
    int send(const IPaddress& address, const Uint8* data, int size) const {
        sockaddr_in target{};
        target.sin_family = AF_INET;
        target.sin_addr.s_addr = address.host;
        target.sin_port = address.port;
        return sendto(fd, reinterpret_cast<const char*>(data), size, 0,
            reinterpret_cast<const sockaddr*>(&target), sizeof(target));
    }
    int receive(IPaddress& address, Uint8* data, int size) const {
        sockaddr_in from{};
        int len = sizeof(from);
        const int n = recvfrom(fd, reinterpret_cast<char*>(data), size, 0,
            reinterpret_cast<sockaddr*>(&from), &len);
        if (n < 0 || len != sizeof(from) || from.sin_family != AF_INET) return -1;
        address.host = from.sin_addr.s_addr;
        address.port = from.sin_port;
        return n;
    }
};
}

extern "C" int SDLCALL BaronyResolveHost(IPaddress* address, const char* name, Uint16 port) {
    if (barony::direct::resolve(address, name, port) == 0) return 0;
    SDLNet_SetError("Direct LAN requires 10.1.1.2");
    return -1;
}

extern "C" UDPsocket SDLCALL BaronyOpenUDP(Uint16 port) {
    const auto fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd == INVALID_SOCKET) {
        SDLNet_SetError("Cannot open direct UDP socket (%d)", WSAGetLastError());
        return nullptr;
    }
    u_long nonblocking = 1;
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(barony::direct::workstation);
    local.sin_port = htons(port);
    if (bind(fd, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) == SOCKET_ERROR ||
            ioctlsocket(fd, FIONBIO, &nonblocking) == SOCKET_ERROR) {
        SDLNet_SetError("Cannot bind direct UDP to 10.1.1.1:%u (%d)", unsigned(port), WSAGetLastError());
        closesocket(fd);
        return nullptr;
    }
    auto* endpoint = new (std::nothrow) Endpoint{fd};
    if (!endpoint) {
        closesocket(fd);
        SDLNet_SetError("Out of memory opening direct UDP");
    }
    return reinterpret_cast<UDPsocket>(endpoint);
}

extern "C" int SDLCALL BaronySendUDP(UDPsocket socket, int channel, UDPpacket* packet) {
    return socket && packet ?
        barony::direct::send(*reinterpret_cast<Endpoint*>(socket), channel, *packet) : 0;
}

extern "C" int SDLCALL BaronyReceiveUDP(UDPsocket socket, UDPpacket* packet) {
    return socket && packet ?
        barony::direct::receive(*reinterpret_cast<Endpoint*>(socket), *packet) : 0;
}

extern "C" void SDLCALL BaronyCloseUDP(UDPsocket socket) {
    if (auto* endpoint = reinterpret_cast<Endpoint*>(socket)) {
        closesocket(endpoint->fd);
        delete endpoint;
    }
}
