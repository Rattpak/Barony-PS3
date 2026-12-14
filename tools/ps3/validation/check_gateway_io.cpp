// Deterministic substitutes for the raw PS3 network and clock calls. Never
// open a real socket, even when run on a PC connected to the console.
#include "platform/ps3/net/igd.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); std::abort(); } } while (0)
using std::string;
using socklen_t = unsigned;
struct sockaddr {};
struct sockaddr_in {
    unsigned sin_len, sin_family, sin_port;
    struct { unsigned s_addr; } sin_addr;
};
struct pollfd { int fd, events, revents; };
enum { AF_INET = 2, SOCK_STREAM, SOCK_DGRAM, SOL_SOCKET, SO_NBIO, SO_ERROR, MSG_DONTWAIT,
       NET_EWOULDBLOCK, NET_EINTR, NET_EINPROGRESS, NET_EALREADY, NET_EISCONN };
enum { POLLOUT = 1, POLLERR = 2, POLLHUP = 4, POLLNVAL = 8 };
constexpr unsigned INADDR_NONE = ~0u, localIp = 0xc0a8002eu, routerIp = 0xc0a80001u;
static const string console = "192.168.0.46", router = "192.168.0.1";
static const string get = "GET /root.xml HTTP/1.0\r\nHost: 192.168.0.1:49152\r\nConnection: close\r\n\r\n";
static int net_errno;
static struct Fake {
    int64_t now = 0;
    int opens = 0, closes = 0, polls = 0, sends = 0, reads = 0, error = 0;
    bool nonblocking = false, bound = false, failBind = false, stuck = false, keepOpen = false;
    size_t batch = 7, position = 0;
    string response, sent;
} stub;

static int64_t sysGetSystemTime() { return stub.now; }
static void sysUsleep(int64_t usec) {
    CHECK(usec > 0 && usec <= 2000);
    stub.now += usec;
}
static unsigned barony_game_ip(const char* ip) {
    return ip == console ? localIp : ip == router ? routerIp : INADDR_NONE;
}
static int fail(int code) { net_errno = code; return -1; }
static int netSocket(int family, int type, int protocol) {
    CHECK(family == AF_INET && (type == SOCK_STREAM || type == SOCK_DGRAM) && protocol == 0);
    CHECK(++stub.opens == 1);
    return 0; // Zero is a valid descriptor.
}
static int netClose(int fd) {
    CHECK(fd == 0 && ++stub.closes == 1);
    return 0;
}
static int netSetSockOpt(int fd, int level, int option, const void* data, socklen_t length) {
    CHECK(fd == 0 && level == SOL_SOCKET && option == SO_NBIO);
    CHECK(length == sizeof(int) && *static_cast<const int*>(data) == 1);
    stub.nonblocking = true;
    return 0;
}
static void checkAddress(const sockaddr* addr, socklen_t length, unsigned ip, unsigned port) {
    const auto& a = *reinterpret_cast<const sockaddr_in*>(addr);
    CHECK(length == sizeof(a) && a.sin_len == length && a.sin_family == AF_INET);
    CHECK(a.sin_addr.s_addr == ip && a.sin_port == port);
}
static int netBind(int fd, const sockaddr* addr, socklen_t length) {
    CHECK(fd == 0 && stub.nonblocking);
    checkAddress(addr, length, localIp, 0);
    stub.bound = !stub.failBind;
    return stub.bound ? 0 : -1;
}
static int netSendTo(int fd, const void* data, size_t n, int flags, const sockaddr* addr, socklen_t length) {
    CHECK(fd == 0 && stub.bound && flags == MSG_DONTWAIT);
    checkAddress(addr, length, routerIp, 1900);
    if (++stub.sends == 1) return fail(NET_EWOULDBLOCK);
    CHECK(stub.sends == 2);
    stub.sent.append(static_cast<const char*>(data), n);
    return int(n);
}
static int netRecvFrom(int fd, void* data, size_t n, int flags, sockaddr* addr, socklen_t* length) {
    CHECK(fd == 0 && stub.bound && n == 8193 && flags == MSG_DONTWAIT && *length == sizeof(sockaddr_in));
    if (stub.stuck || ++stub.reads == 1) return fail(NET_EWOULDBLOCK);
    auto& source = *reinterpret_cast<sockaddr_in*>(addr);
    source.sin_family = AF_INET;
    source.sin_port = 49123;
    source.sin_addr.s_addr = stub.reads == 2 ? localIp : routerIp;
    if (stub.reads == 3) return int(n); // Oversize datagram.
    CHECK(stub.response.size() <= n);
    std::memcpy(data, stub.response.data(), stub.response.size());
    return int(stub.response.size());
}
static int netConnect(int fd, const sockaddr* addr, socklen_t length) {
    CHECK(fd == 0 && stub.bound);
    checkAddress(addr, length, routerIp, 49152);
    return fail(NET_EINPROGRESS);
}
static int netPoll(pollfd* event, unsigned count, int timeout) {
    CHECK(event->fd == 0 && event->events == POLLOUT && count == 1 && timeout == 0);
    if (stub.stuck || ++stub.polls == 1) return 0;
    event->revents = POLLOUT;
    return 1;
}
static int netGetSockOpt(int fd, int level, int option, void* data, socklen_t* length) {
    CHECK(fd == 0 && level == SOL_SOCKET && option == SO_ERROR && *length == sizeof(int));
    *static_cast<int*>(data) = stub.error;
    return 0;
}
static int netSend(int fd, const void* data, size_t n, int flags) {
    CHECK(fd == 0 && stub.bound && flags == MSG_DONTWAIT);
    if (++stub.sends == 1) return fail(NET_EINTR);
    n = std::min<size_t>(3, n);
    stub.sent.append(static_cast<const char*>(data), n);
    return int(n);
}
static int netRecv(int fd, void* data, size_t n, int flags) {
    CHECK(fd == 0 && stub.bound && flags == MSG_DONTWAIT);
    if (++stub.reads == 1) return fail(NET_EWOULDBLOCK);
    n = std::min({stub.batch, n, stub.response.size() - stub.position});
    if (!n && stub.keepOpen) return fail(NET_EWOULDBLOCK);
    std::memcpy(data, stub.response.data() + stub.position, n);
    stub.position += n;
    return int(n);
}

#define BARONY_GATEWAY_IO_TEST
#include "platform/ps3/net/gateway_io.cpp"

using barony::gateway::query;
using barony::gateway::http;

static string receive(const string& wire, size_t batch = 7, bool keepOpen = false) {
    stub = {};
    stub.batch = batch;
    stub.response = wire;
    stub.keepOpen = keepOpen;
    const auto result = http(console, router, 49152, get, 31);
    CHECK(stub.sent == get && stub.closes == 1 && stub.now <= 31000);
    return result;
}

int main() {
    const auto search = barony::igd::search(router);
    CHECK(query(console, router, search, 0).empty());
    CHECK(query(console, console, search, 30).empty());
    CHECK(query(console, "router", search, 30).empty());
    CHECK(query(console, router + string("\0abc", 4), search, 30).empty());
    CHECK(http(console, router, 0, get, 30).empty());
    CHECK(http(console, router, 65536, get, 30).empty());
    CHECK(http("", router, 49152, get, 30).empty());
    CHECK(stub.opens == 0);

    stub.response = string(8192, 'x');
    CHECK(query(console, router, search, 30) == stub.response);
    CHECK(stub.sent == search && stub.reads == 4 && stub.closes == 1);
    stub = {};
    stub.stuck = true;
    CHECK(query(console, router, search, 9).empty() && stub.now == 9000 && stub.closes == 1);
    stub = {};
    stub.stuck = true;
    CHECK(http(console, router, 49152, get, 99999).empty() && stub.now == 1500000 && stub.closes == 1);
    stub = {};
    stub.error = 61;
    CHECK(http(console, router, 49152, get, 31).empty() && !stub.sends && stub.closes == 1);
    stub = {};
    stub.failBind = true;
    CHECK(http(console, router, 49152, get, 31).empty() && !stub.sends && stub.closes == 1);

    const string ok = "HTTP/1.0 200 OK\r\n";
    CHECK(receive(ok + "\r\n<x/>") == "<x/>");
    CHECK(receive(ok + "\r\n<x/>", 1, true).empty() && stub.now == 31000);
    CHECK(receive(ok + "CoNtEnT-lEnGtH:\t4 \r\n\r\n<x/>", 1, true) == "<x/>" && stub.now < 31000);
    CHECK(receive("HTTP/1.1 500 Error\r\nContent-Length: 8\r\n\r\n<fault/>") == "<fault/>");
    CHECK(receive("HTTP/1.1 301 Redirect\r\nLocation: /other\r\n\r\n<x/>").empty());
    CHECK(receive("HTTP/1.1 2000 Broken\r\n\r\n<x/>").empty());
    CHECK(receive(ok + "Content-Length: 4\r\n\r\n<x>").empty());
    CHECK(receive(ok + "Content-Length: 3\r\n\r\n<x/>", 512).empty());
    CHECK(receive(ok + "Content-Length: 4\r\nContent-Length: 4\r\n\r\n<x/>").empty());
    CHECK(receive(ok + "Content-Length: -1\r\n\r\n<x/>").empty());
    CHECK(receive(ok + "X: " + string(8192, 'x') + "\r\n\r\n<x/>").empty());
    const string large(128 * 1024, 'b');
    CHECK(receive(ok + "Content-Length: 131072\r\n\r\n" + large, 2048) == large);
    CHECK(receive(ok + "\r\n" + large + 'x', 2048).empty());
    const string chunk = "HTTP/1.1 200 OK\r\nTransfer-Encoding: cHuNkEd\r\n";
    const string parts = "3;ext=t\r\n<x>\r\na\r\n0123456789\r\n4\r\n</x>\r\n0\r\n\r\n";
    for (size_t n : {1, 3, 8, 1000}) {
        CHECK(receive(chunk + "\r\n" + parts, n, true) == "<x>0123456789</x>" && stub.now < 31000);
    }
    CHECK(receive(chunk + "Content-Length: 17\r\n\r\n" + parts).empty());
    CHECK(receive(chunk + "\r\n4\r\n<x/>\r\n").empty());
    CHECK(receive(chunk + "\r\n4\r\n<x/>oops0\r\n\r\n").empty());
    CHECK(receive(chunk + "\r\nffffffffffffffffffff\r\n").empty());
    std::puts("Gateway IO fixtures passed");
}
