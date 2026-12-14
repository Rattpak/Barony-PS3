#pragma once

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <net/net.h>
#include "lan.h"

// Only the private monitor and legacy TCP support use these fixed addresses.
#define BARONY_LOCAL_IP  0x0a010102u
#define BARONY_PEER_IP   0x0a010101u
#define BARONY_PEER_TEXT "10.1.1.1"

typedef int SOCKET;
#define INVALID_SOCKET (-1)
#define SOCKET_ERROR (-1)

int SDLNet_GetLastError(void);
void SDLNet_SetLastError(int error);
int closesocket(int descriptor);
int barony_net_start(void);
int barony_socket(int type);
int barony_bind_client(int descriptor);
int barony_accept(int descriptor, struct sockaddr* from, socklen_t* length);
int barony_nonblocking(int descriptor, int enabled);
in_addr_t barony_game_ip(const char* host);
const char* barony_game_ip_text(in_addr_t host);
ssize_t barony_game_sendto(int descriptor, const void* data, size_t count, int flags,
                           const struct sockaddr* destination, socklen_t length);
ssize_t barony_game_receive_udp(int descriptor, void* data, size_t count, struct sockaddr_in* source);
// Monitor only. These functions continue to enforce the dedicated PC peer.
ssize_t barony_sendto(int descriptor, const void* data, size_t count, int flags,
                      const struct sockaddr* destination, socklen_t length);
ssize_t barony_receive_udp(int descriptor, void* data, size_t count, struct sockaddr_in* source);
#ifndef NDEBUG
void barony_udp_bound(int descriptor, unsigned port);
#endif
void barony_net_quit(void);
