// Two local test processes exchange game datagrams in shared memory only.
// This translation unit replaces the complete Winsock adapter in the fixture.
#ifndef BARONY_MEMORY_LAN
#error Only the isolated Windows LAN fixture can build this file
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "direct_lan.hpp"
#include <cstdio>
#include <new>

namespace {
// One producer and one consumer per direction. Publishing an index is the
// release barrier for the preceding datagram and its payload.
struct Queue {
    static constexpr LONG count = 2048;
    struct Packet { int length; Uint8 data[512]; };
    volatile LONG head, tail;
    Packet messages[count];

    int push(const Uint8* payload, int size) {
        const auto i = InterlockedCompareExchange(&head, 0, 0);
        const auto next = (i + 1) % count;
        if (next == InterlockedCompareExchange(&tail, 0, 0) || size > 512) return -1;
        messages[i].length = size;
        std::memcpy(messages[i].data, payload, size);
        InterlockedExchange(&head, next);
        return size;
    }

    int pop(Uint8* data, int capacity) {
        const auto i = InterlockedCompareExchange(&tail, 0, 0);
        if (i == InterlockedCompareExchange(&head, 0, 0)) return -1;
        const auto size = messages[i].length;
        const bool valid = size >= 0 && size <= 512 && size <= capacity;
        if (valid) std::memcpy(data, messages[i].data, size);
        InterlockedExchange(&tail, (i + 1) % count);
        return valid ? size : -1;
    }
};

struct Channel { Queue toHost, toClient; };
struct Endpoint {
    bool host;
    HANDLE handle;
    Channel* channel;
    ~Endpoint() {
        if (channel) UnmapViewOfFile(channel);
        if (handle) CloseHandle(handle);
    }
    int send(const IPaddress& address, const Uint8* data, int size) {
        if (SDLNet_Read16(&address.port) != (host ? 57166 : 57165)) return -1;
        return (host ? channel->toClient : channel->toHost).push(data, size);
    }
    int receive(IPaddress& address, Uint8* data, int capacity) {
        // Each process runs the workstation build and sees its single peer
        // under the same logical label. No IP address is bound on the OS.
        SDLNet_Write32(barony::direct::console, &address.host);
        SDLNet_Write16(host ? 57166 : 57165, &address.port);
        return (host ? channel->toHost : channel->toClient).pop(data, capacity);
    }
};
}

extern "C" int SDLCALL BaronyResolveHost(IPaddress* address, const char* host, Uint16 port) {
    return barony::direct::resolve(address, host, port);
}

extern "C" UDPsocket SDLCALL BaronyOpenUDP(Uint16 port) {
    if (port != 57165 && port != 0) return nullptr;
    char nonce[33]{};
    if (GetEnvironmentVariableA("BARONY_MEMORY_LAN", nonce, sizeof(nonce)) != 32 ||
            std::strspn(nonce, "0123456789abcdef") != 32) return nullptr;
    char name[72];
    std::snprintf(name, sizeof(name), "Local\\BaronyTest-%s", nonce);
    auto* endpoint = new (std::nothrow) Endpoint{port != 0};
    if (!endpoint) return nullptr;
    if (endpoint->host) {
        endpoint->handle = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr,
            PAGE_READWRITE, 0, sizeof(Channel), name);
        if (GetLastError() == ERROR_ALREADY_EXISTS) { delete endpoint; return nullptr; }
    } else {
        endpoint->handle = OpenFileMappingA(FILE_MAP_WRITE, FALSE, name);
    }
    if (!endpoint->handle) { delete endpoint; return nullptr; }
    auto* data = MapViewOfFile(endpoint->handle, FILE_MAP_WRITE, 0, 0, sizeof(Channel));
    if (!data) { delete endpoint; return nullptr; }
    endpoint->channel = new (data) Channel;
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
    delete reinterpret_cast<Endpoint*>(socket);
}
