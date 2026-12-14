#include "mapping.hpp"
#include "lan.h"
#include "lease.hpp"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <sys/systime.h>
#include <sys/thread.h>

namespace barony::mapping {
namespace {
enum State : unsigned { Off, Pending, Unavailable, Busy, Active, UpstreamNAT };
std::atomic<unsigned> status{Off}, publicIP{0};
std::atomic<bool> finish{false}, done{false};
sys_ppu_thread_t thread;
bool started = false;
char local[16], router[16];
unsigned gamePort;

// The interface queries supply validated dotted-decimal values, including
// the contiguous netmask. Only contact a private, directly attached router.
unsigned number(const char* text) {
    unsigned a, b, c, d;
    if (std::sscanf(text, "%u.%u.%u.%u", &a, &b, &c, &d) != 4) return 0;
    return a << 24 | b << 16 | c << 8 | d;
}

bool privateIP(unsigned ip) {
    return ip >> 24 == 10 || ip >> 20 == 0xac1 || ip >> 16 == 0xc0a8;
}

bool onLink(unsigned ip, unsigned gateway, unsigned mask) {
    const unsigned hosts = ~mask;
    return mask && hosts >= 3 && !(hosts & (hosts + 1)) && privateIP(ip) && privateIP(gateway)
        && ip != gateway && (ip & mask) == (gateway & mask)
        && (ip & hosts) && (ip & hosts) != hosts && (gateway & hosts) && (gateway & hosts) != hosts;
}

void maintain() {
    char label[32];
    std::snprintf(label, sizeof label, "Barony-%llx", (unsigned long long)sysGetSystemTime());
    Lease lease(local, router, gamePort, label, &finish);
    auto result = lease.acquire();
    if (!finish && result == Result::Active) {
        const auto wan = lease.external();
        const auto ip = igd::detail::address(wan) ? number(wan.c_str()) : 0;
        // Include shared address space (100.64.0.0/10) and link-local addresses.
        const bool upstream = privateIP(ip) || ip >> 22 == 0x191 || ip >> 16 == 0xa9fe;
        publicIP = upstream ? 0 : ip;
        status = upstream ? UpstreamNAT : Active;
        while (!finish) {
            const auto renewAt = sysGetSystemTime() + 500000ll * lease.seconds();
            while (!finish && sysGetSystemTime() < renewAt) sysUsleep(100000);
            if (finish) break;
            result = lease.renew();
            if (result != Result::Active) break;
        }
    }
    if (!finish) status = result == Result::Busy ? Busy : Unavailable;
    lease.release();
}

void worker(void*) {
    maintain(); // Release all C++ objects before exiting the PPU thread.
    done = true;
    sysThreadExit(0);
}
} // namespace

void stop() {
    finish = true;
    status = Off;
}

void shutdown() {
    stop();
    if (!started) return;
    uint64_t exitCode = 0;
    sysThreadJoin(thread, &exitCode);
    started = false;
}

void start(unsigned port) {
    stop();
    if (!enabled) return;
    if (started && done) shutdown();
    status = Unavailable;
    char mask[16];
    if (started || !barony_lan_port(port) || barony_lan_ipv4(local, sizeof local)
        || !std::strcmp(local, "10.1.1.2") || barony_lan_gateway(router, sizeof router)
        || barony_lan_netmask(mask, sizeof mask) || !onLink(number(local), number(router), number(mask))) return;

    gamePort = port;
    publicIP = 0;
    done = false;
    finish = false;
    status = Pending;
    char name[] = "Barony UPnP";
    started = sysThreadCreate(&thread, worker, nullptr, 1500, 128 * 1024, THREAD_JOINABLE, name) == 0;
    if (!started) status = Unavailable;
}

void caption(char* text, size_t capacity, bool hidden, unsigned port) {
    const auto state = finish && started ? Off : State(status.load());
    const auto ip = publicIP.load();
    if (!hidden && state == Active && ip) {
        std::snprintf(text, capacity, "WAN %u.%u.%u.%u:%u", ip >> 24, ip >> 16 & 255,
                      ip >> 8 & 255, ip & 255, port);
        return;
    }
    const char* label = "LAN address / UDP";
    if (state == Pending) label = "UPnP pending";
    if (state == Unavailable) label = "UPnP unavailable";
    if (state == Busy) label = "UPnP port in use";
    if (state == UpstreamNAT) label = "UPnP / upstream NAT";
    if (state == Active) label = "UPnP active";
    std::snprintf(text, capacity, "%s", label);
}
} // namespace barony::mapping
