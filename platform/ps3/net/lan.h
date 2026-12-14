#pragma once
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Query these on the game thread before starting any optional mapping worker.
// Use a 16-byte buffer. An unavailable value returns -1 and an empty string.
int barony_lan_ipv4(char* out, size_t capacity);
int barony_lan_gateway(char* out, size_t capacity);
int barony_lan_netmask(char* out, size_t capacity);

// Listening and direct-connect destinations only. Clients use ephemeral
// source ports, which may also be rewritten by their router.
static inline int barony_lan_port(unsigned port) {
    return port >= 1024 && port <= 65535 && port != 57168 && port != 57169 &&
           port != 57170 && port != 57172;
}

#ifdef __cplusplus
}
#endif
