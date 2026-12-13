"""Exercise the PS3 stats serializer and PC decoder together without a socket."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
DEV = ROOT / "platform/ps3/dev"
sys.path.insert(0, str(ROOT / "tools/ps3/devtool"))
from bridge import Bridge, MIB, POOLS, PS3


def main():
    bridge = (DEV / "bridge.cpp").read_text()
    source = r"""
#include "protocol.hpp"
#include "game_adapter.hpp"
#include <climits>
#include <cstdio>
#include <cassert>
#include <sys/socket.h>
#include <netinet/in.h>
namespace barony::dev {
std::atomic<unsigned> drops{UINT_MAX - 1};
constexpr unsigned BARONY_PEER_IP = 0, hostPort = 0;
sockaddr_in address(unsigned,unsigned) { return {}; }
int barony_sendto(int, const char* buf, int size, int, const sockaddr*, unsigned) {
    assert(size < 1300 && size == int(std::strlen(buf)));
    std::puts(buf);
    return size;
}
""" + bridge[bridge.index("struct Sample {"):bridge.index("struct Line {")] + \
        bridge[bridge.index("struct Peer {"):bridge.index("    // Network-order integers")] + r"""
};
}
int main() {
    using namespace barony::dev;
    Peer peer;
    std::strcpy(peer.session, "1234567890abcdef");
    peer.seq = UINT_MAX - 5;
    Sample data{};
    GameStats& g = data.game;
    std::strcpy(g.state, "loading");
    g.level = -1;
    peer.stats(data);
    g.level = INT_MAX;
    g.hp = g.mp = g.max_hp = g.max_mp = INT_MIN;
    g.cheats = g.secret = g.cheats_control = true;
    g.draws = g.waits = g.triangles = g.uploads = g.seed = g.ticks = UINT_MAX;
    g.spu_jobs = UINT_MAX - 1;
    g.wait_us = ULLONG_MAX;
    g.xdr_total = g.rsx_total = 256u << 20;
    g.textures = g.rsx_used = g.xdr_free = 100u << 20;
    data.worstUs = data.meanUs = data.frame = data.rate10 = UINT_MAX;
    std::memset(g.map, '"', sizeof g.map - 1);
    std::memset(g.region, '\\', sizeof g.region - 1);
    std::strcpy(g.state, "playing");
    constexpr unsigned limit = 256u << 20;
    g.pools = {limit,limit,limit,limit,limit,limit,limit,limit,limit,limit,limit,limit,true};
    peer.stats(data);
    g.pools = {16u<<20,2,3,4,5,6,7,8,9,10,11,12,true};
    peer.stats(data);
    peer.stats(data);
    peer.stats(data);
    assert(drops == UINT_MAX - 1);
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        for mode in ([], ["-DBARONY_PS3_DEBUG_PROFILE"]):
            exe = Path(tmp) / "wire"
            subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-O2", *mode,
                            "-I", str(DEV), "-x", "c++", "-", "-o", str(exe)],
                           input=source, text=True, check=True)
            packets = subprocess.check_output([exe]).splitlines()
            assert len(packets) == 5 and max(map(len, packets)) < 1300
            assert "pools" not in json.loads(packets[0])
            assert len(json.loads(packets[1])["pools"]) == 12
            receiver = Bridge()
            for i, packet in enumerate(packets):
                receiver.receive(packet, PS3, i / 2)
            values = {row["id"]: row for row in receiver.pools}
            assert values.keys() == POOLS.keys()
            assert values["images"]["bytes"] == 16 * MIB and values["images"]["alert"]
            assert values["rother"]["bytes"] == 100 * MIB - 23
            assert values["other"]["bytes"] == 140 * MIB - sum(range(2, 11))
            assert receiver.export().count(b"WARN  Pool ") >= 1
            print("PASS", receiver.stats["build"], "longest packet", max(map(len, packets)),
                  "bytes, 14 rows and sustained warning exported")


if __name__ == "__main__":
    main()
