// Offline transport tests. Addresses and ports are in PPU byte order throughout.
#include <assert.h>
#include <netinet/in.h>
#include <stdint.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;
#include <net/netctl.h>
#include <sysmodule/sysmodule.h>

#define SOCKET_FD_MASK 0x40000000
#define SO_NBIO 0x1100
#define sin_len sin_zero[0]
int netInitialize(void) { return 0; }
int netDeinitialize(void) { return 0; }
int closesocket(int fd) { (void)fd; assert(0); }

static const char *local_ip = "192.168.22.17", *mask = "255.255.255.0";
static int load_result, init_result, unloads, terms;
s32 sysModuleLoad(sysModuleId id) { assert(id == SYSMODULE_NETCTL); return load_result; }
s32 sysModuleUnload(sysModuleId id) { assert(id == SYSMODULE_NETCTL); ++unloads; return 0; }
s32 netCtlInit(void) { return init_result; }
void netCtlTerm(void) { ++terms; }
s32 netCtlGetInfo(s32 code, union net_ctl_info *info) {
    switch (code) {
        case NET_CTL_INFO_IP_ADDRESS: strcpy(info->ip_address, local_ip); break;
        case NET_CTL_INFO_DEFAULT_ROUTE: strcpy(info->default_route, "192.168.22.1"); break;
        case NET_CTL_INFO_NETMASK: strcpy(info->netmask, mask); break;
        default: return -1;
    }
    return 0;
}

static struct sockaddr_in endpoint = {.sin_family = AF_INET, .sin_port = 57168};
static ssize_t fake_send(int fd, const void *data, size_t len, int flags,
                         const struct sockaddr *to, socklen_t size) {
    assert(fd == 3 && data && !flags && size == sizeof(endpoint));
    assert(!memcmp(to, &endpoint, size));
    return len;
}
static ssize_t fake_receive(int fd, void *data, size_t len, int flags,
                            struct sockaddr *source, socklen_t *size) {
    assert(fd == 3 && data && flags == MSG_DONTWAIT && *size == sizeof(endpoint));
    memcpy(source, &endpoint, *size);
    return len;
}
#define sendto fake_send
#define recvfrom fake_receive
#include "platform/ps3/net/barony_sockets.c"

static void check_peer(in_addr_t address, int game, int monitor) {
    endpoint.sin_addr.s_addr = address;
    const struct sockaddr *to = (const struct sockaddr *)&endpoint;
    struct sockaddr_in from;
    char data = 'x';
    assert(barony_game_receive_udp(3, &data, 1, &from) == game);
    assert(barony_game_sendto(3, &data, 1, 0, to, sizeof(endpoint)) == game);
    assert(barony_receive_udp(3, &data, 1, &from) == monitor);
    assert(barony_sendto(3, &data, 1, 0, to, sizeof(endpoint)) == monitor);
}

int main(void) {
    const char *invalid[] = {NULL, "", "1.2.3", "1.2.3.4.", "1.2.3.4:5", "1..2.3",
        "1.2.3.256", "10.01.1.1", "localhost", "0.0.0.0", "127.0.0.1", "224.0.0.1",
        "255.255.255.255"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i)
        assert(barony_game_ip(invalid[i]) == INADDR_NONE);
    assert(barony_game_ip("10.1.1.1") == BARONY_PEER_IP);
    assert(barony_game_ip("203.0.113.45") == 0xcb00712du);
    assert(!strcmp(barony_game_ip_text(0xcb00712du), "203.0.113.45"));
    assert(!barony_lan_port(1023) && barony_lan_port(1024));
    assert(barony_lan_port(65535) && !barony_lan_port(65536));
    assert(!barony_lan_port(57168) && !barony_lan_port(57169));
    assert(!barony_lan_port(57170) && !barony_lan_port(57172));
    // A router can use any nonzero source port, including our reserved ports.
    check_peer(BARONY_PEER_IP, 1, 1);
    check_peer(barony_game_ip(local_ip), 1, -1);
    check_peer(0xcb00712du, 1, -1);
    check_peer(0xe0000001u, -1, -1);
    endpoint.sin_port = 0;
    check_peer(BARONY_PEER_IP, -1, -1);

    char buf[16];
    init_result = -1;
    assert(barony_lan_ipv4(buf, sizeof(buf)) < 0 && !*buf && unloads == 1);
    init_result = 0;
    assert(!barony_lan_ipv4(buf, sizeof(buf)) && !strcmp(buf, local_ip));
    assert(!barony_lan_gateway(buf, sizeof(buf)) && !strcmp(buf, "192.168.22.1"));
    assert(!barony_lan_netmask(buf, sizeof(buf)) && !strcmp(buf, mask));
    mask = "255.0.255.0";
    assert(barony_lan_netmask(buf, sizeof(buf)) < 0 && !*buf);
    local_ip = "0.0.0.0";
    assert(barony_lan_ipv4(buf, sizeof(buf)) < 0 && !*buf);
    local_ip = "10.1.1.2";
    assert(barony_lan_ipv4(buf, 4) < 0 && !*buf);
    assert(!barony_lan_ipv4(buf, sizeof(buf)) && !strcmp(buf, local_ip));
    barony_net_quit();
    assert(terms == 1 && unloads == 2);
    load_result = SYSMODULE_ERR_DUPLICATE;
    init_result = NET_CTL_ERROR_NOT_TERMINATED;
    assert(!barony_lan_ipv4(buf, sizeof(buf)));
    barony_net_quit();
    assert(terms == 1 && unloads == 2);
    puts("PASS PS3 address, port, monitor isolation and network control checks");
    return 0;
}
