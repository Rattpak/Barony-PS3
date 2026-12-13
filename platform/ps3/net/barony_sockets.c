#include "barony_sockets.h"

// The optional monitor initializes networking before its worker starts and
// joins it before SDLNet_Quit. Other builds still initialize on first socket.
static int initialized;

void barony_net_quit(void) {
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

ssize_t barony_sendto(int fd, const void* data, size_t count, int flags,
                      const struct sockaddr* destination, socklen_t length) {
    const struct sockaddr_in* to = (const struct sockaddr_in*)destination;
    if (!to || length != sizeof(*to) || to->sin_family != AF_INET ||
        to->sin_addr.s_addr != BARONY_PEER_IP) {
        errno = EACCES;
        TRACE_UDP("send_rejected", 4, fd, -1, 0);
        return -1;
    }
    const ssize_t status = sendto(fd, data, count, flags, destination, length);
    if (status < 0) TRACE_UDP("send_error", 4, fd, status, to->sin_port);
    else TRACE_UDP("sent", 8, fd, status, to->sin_port);
    return status;
}

ssize_t barony_receive_udp(int fd, void* data, size_t count, struct sockaddr_in* source) {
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
    if (length != sizeof(*source) || source->sin_family != AF_INET ||
        source->sin_addr.s_addr != BARONY_PEER_IP) {
        errno = EACCES;
        TRACE_UDP("receive_rejected", 4, fd, -1, source->sin_port);
        return -1;
    }
    TRACE_UDP("received", 8, fd, status, source->sin_port);
    return status;
}
