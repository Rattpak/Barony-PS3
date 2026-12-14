#include "barony_sockets.h"
#include <net/netctl.h>
#include <sysmodule/sysmodule.h>

// The optional monitor initializes networking before its worker starts and
// joins it before SDLNet_Quit. Other builds still initialize on first socket.
static int initialized;
static int ctl_ready, ctl_owned, module_owned;

void barony_net_quit(void) {
    if (ctl_owned) netCtlTerm();
    if (module_owned) sysModuleUnload(SYSMODULE_NETCTL);
    ctl_ready = ctl_owned = module_owned = 0;
    if (initialized) {
        netDeinitialize();
        initialized = 0;
    }
}

// PSL1GHT tags descriptors for file/socket dispatch. Its BSD wrappers strip
// that tag, but the newlib FD_SET macros index the raw value. SDL_net stores
// the untagged index and always closes through the socket-specific wrapper.
static int checked_index(int fd) {
    if (fd < 0) {
        return -1;
    }
    const int index = fd & ~SOCKET_FD_MASK;
    if (index >= FD_SETSIZE) {
        closesocket(fd);
        errno = EMFILE;
        return -1;
    }
    return index;
}

int barony_net_start(void) {
    if (!initialized) {
        if (netInitialize() != 0) {
            errno = ENETDOWN;
            return -1;
        }
        initialized = 1;
    }
    return 0;
}

// The PPU and SDL_net both store IPv4 in big-endian order. Accept only
// dotted decimal so a direct join never starts a blocking DNS lookup.
static int parse_ipv4(const char* text, in_addr_t* value) {
    if (!text) return -1;
    in_addr_t result = 0;
    for (unsigned i = 0; i < 4; ++i) {
        unsigned digits = 0, octet = 0;
        while (*text >= '0' && *text <= '9') {
            if (++digits > 3 || (digits > 1 && !octet)) return -1;
            octet = octet * 10 + (unsigned)(*text++ - '0');
        }
        if (!digits || octet > 255 || *text != (i == 3 ? '\0' : '.')) return -1;
        result = (result << 8) | octet;
        if (i != 3) ++text;
    }
    *value = result;
    return 0;
}

static int unicast(in_addr_t address) {
    const unsigned first = address >> 24;
    return first != 0 && first != 127 && first < 224;
}

in_addr_t barony_game_ip(const char* host) {
    in_addr_t addr;
    return parse_ipv4(host, &addr) == 0 && unicast(addr) ? addr : INADDR_NONE;
}

const char* barony_game_ip_text(in_addr_t host) {
    static char text[16]; // Matches SDLNet_ResolveIP's static result contract.
    if (!unicast(host)) return NULL;
    snprintf(text, sizeof(text), "%u.%u.%u.%u", (unsigned)(host >> 24),
             (unsigned)(host >> 16) & 255, (unsigned)(host >> 8) & 255, (unsigned)host & 255);
    return text;
}

// Keep network control optional. The wildcard UDP listener works even if
// the firmware cannot report an address yet. Do not cache DHCP values.
static int start_ctl(void) {
    if (ctl_ready) return 0;
    if (barony_net_start() < 0) return -1;
    int rc = sysModuleLoad(SYSMODULE_NETCTL);
    if (rc != 0 && (unsigned)rc != SYSMODULE_ERR_DUPLICATE) return -1;
    module_owned = rc == 0;
    rc = netCtlInit();
    if (rc != 0 && (unsigned)rc != NET_CTL_ERROR_NOT_TERMINATED) {
        if (module_owned) sysModuleUnload(SYSMODULE_NETCTL);
        module_owned = 0;
        return -1;
    }
    ctl_owned = rc == 0;
    ctl_ready = 1;
    return 0;
}

static int interface_info(int field, char* out, size_t capacity) {
    if (!out || !capacity) return -1;
    out[0] = '\0';
    union net_ctl_info info = {0};
    if (start_ctl() < 0 || netCtlGetInfo(field, &info) != 0) return -1;
    const char* value = field == NET_CTL_INFO_DEFAULT_ROUTE ? info.default_route :
                        field == NET_CTL_INFO_NETMASK ? info.netmask : info.ip_address;
    if (!memchr(value, 0, NET_CTL_IPV4_ADDR_STR_LEN)) return -1;
    in_addr_t addr;
    if (parse_ipv4(value, &addr) < 0 || !addr || strlen(value) >= capacity) return -1;
    if (field == NET_CTL_INFO_NETMASK) {
        if (~addr & (~addr + 1u)) return -1;
    } else if (!unicast(addr)) return -1;
    memcpy(out, value, strlen(value) + 1);
    return 0;
}

int barony_lan_ipv4(char* out, size_t capacity) {
    return interface_info(NET_CTL_INFO_IP_ADDRESS, out, capacity);
}

int barony_lan_gateway(char* out, size_t capacity) {
    return interface_info(NET_CTL_INFO_DEFAULT_ROUTE, out, capacity);
}

int barony_lan_netmask(char* out, size_t capacity) {
    return interface_info(NET_CTL_INFO_NETMASK, out, capacity);
}

int barony_socket(int type) {
    if (barony_net_start() < 0) return -1;
    return checked_index(socket(AF_INET, type, 0));
}

int barony_nonblocking(int fd, int enabled) {
    return setsockopt(fd, SOL_SOCKET, SO_NBIO, &enabled, sizeof(enabled));
}

int barony_bind_client(int fd) {
    struct sockaddr_in address = {0};
    address.sin_len = sizeof(address);
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = BARONY_LOCAL_IP;
    return bind(fd, (const struct sockaddr*)&address, sizeof(address));
}

int barony_accept(int fd, struct sockaddr* from, socklen_t* length) {
    int peer = checked_index(accept(fd, from, length));
    if (peer >= 0 && (*length < sizeof(struct sockaddr_in) ||
        ((struct sockaddr_in*)from)->sin_addr.s_addr != BARONY_PEER_IP)) {
        closesocket(peer);
        errno = EACCES;
        return -1;
    }
    return peer;
}

#ifndef NDEBUG
// Each event has its own small allowance. Polling an idle lobby must never
// use up the trace for the first actual datagram or a transport error.
static void trace_udp(const char* event, unsigned* remaining, int fd, int status, unsigned port) {
    // The monitoring worker and the game can use different UDP sockets in
    // parallel. A contended diagnostic can be skipped without waiting.
    unsigned left = __atomic_load_n(remaining, __ATOMIC_RELAXED);
    if (!left || !__atomic_compare_exchange_n(remaining, &left, left - 1, 0,
                                              __ATOMIC_RELAXED, __ATOMIC_RELAXED)) return;
    const int saved = errno;
    printf("BNY_UDP event=%s fd=%d status=%d errno=%d port=%u\n",
           event, fd, status, status < 0 ? saved : 0, port);
    fflush(stdout);
    errno = saved;
}
#define TRACE_UDP(event, limit, fd, status, port) do { \
    static unsigned left = (limit); \
    trace_udp((event), &left, (fd), (int)(status), (port)); \
} while (0)

void barony_udp_bound(int fd, unsigned port) {
    TRACE_UDP("bound", 4, fd, 0, port);
}
#else
#define TRACE_UDP(event, limit, fd, status, port) ((void)0)
#endif

static int peer_ok(const struct sockaddr_in* peer, socklen_t length, int game) {
    if (!peer || length != sizeof(*peer) || peer->sin_family != AF_INET || !peer->sin_port) return 0;
    return game ? unicast(peer->sin_addr.s_addr) : peer->sin_addr.s_addr == BARONY_PEER_IP;
}

static ssize_t checked_sendto(int fd, const void* data, size_t count, int flags,
                              const struct sockaddr* destination, socklen_t length, int game) {
    const struct sockaddr_in* to = (const struct sockaddr_in*)destination;
    if (!peer_ok(to, length, game)) {
        errno = EACCES;
        TRACE_UDP("send_rejected", 4, fd, -1, 0);
        return -1;
    }
    const ssize_t status = sendto(fd, data, count, flags, destination, length);
    if (status < 0) TRACE_UDP("send_error", 4, fd, status, to->sin_port);
    else TRACE_UDP("sent", 8, fd, status, to->sin_port);
    return status;
}

static ssize_t checked_receive(int fd, void* data, size_t count, struct sockaddr_in* source, int game) {
    // The installed PSL1GHT fd_set has 32-bit words. The newlib FD_SET
    // macro indexes and shifts by 64. Poll this single socket directly.
    socklen_t length = sizeof(*source);
    memset(source, 0, sizeof(*source));
    const ssize_t status = recvfrom(fd, data, count, MSG_DONTWAIT,
                                    (struct sockaddr*)source, &length);
    if (status < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) TRACE_UDP("empty", 2, fd, status, 0);
        else TRACE_UDP("receive_error", 4, fd, status, 0);
        return -1;
    }
    if (!peer_ok(source, length, game)) {
        errno = EACCES;
        TRACE_UDP("receive_rejected", 4, fd, -1, source->sin_port);
        return -1;
    }
    TRACE_UDP("received", 8, fd, status, source->sin_port);
    return status;
}

ssize_t barony_game_sendto(int fd, const void* data, size_t count, int flags,
                           const struct sockaddr* destination, socklen_t length) {
    return checked_sendto(fd, data, count, flags, destination, length, 1);
}

ssize_t barony_game_receive_udp(int fd, void* data, size_t count, struct sockaddr_in* source) {
    return checked_receive(fd, data, count, source, 1);
}

ssize_t barony_sendto(int fd, const void* data, size_t count, int flags,
                      const struct sockaddr* destination, socklen_t length) {
    return checked_sendto(fd, data, count, flags, destination, length, 0);
}

ssize_t barony_receive_udp(int fd, void* data, size_t count, struct sockaddr_in* source) {
    return checked_receive(fd, data, count, source, 0);
}
