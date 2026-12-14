#!/bin/bash
# Run under BaronyPS3-Noble from the checkout root. No sockets are opened.
set -euo pipefail
export PS3DEV=/opt/ps3dev PSL1GHT=/opt/ps3dev
export PATH="$PS3DEV/ppu/bin:$PS3DEV/bin:$PATH"
build=/opt/barony/build-net
test "$(git -C /opt/barony/deps/SDL_net rev-parse HEAD)" = 669e75b84632e2c6cc5c65974ec9e28052cb7a4e
git -C /opt/barony/deps/SDL_net diff --quiet HEAD
cmake -S platform/ps3/net -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$PWD/tools/ps3/game/ppu.cmake"
cmake --build "$build" --target net_probe
cd "$build"
ppu-readelf -h net_probe > header.txt
grep -E 'ELF64|big endian|PowerPC64' header.txt
grep -q 'big endian' header.txt
grep -q 'PowerPC64' header.txt
ppu-nm net_probe > symbols.txt
test -z "$(ppu-nm -u net_probe)"
ppu-nm -u CMakeFiles/barony_net.dir/sdl2_net/SDLnetUDP.c.obj > udp-imports.txt
grep -q ' U barony_game_receive_udp$' udp-imports.txt
grep -q ' U barony_game_sendto$' udp-imports.txt
if grep -Eq ' U (select|recvfrom|sendto|barony_receive_udp|barony_sendto)$' udp-imports.txt; then
    echo "Game UDP must use the nonblocking game wrappers"
    exit 1
fi
if grep -aFq 'BNY_UDP' libbarony_net.a; then
    echo "Debug UDP trace in Release"
    exit 1
fi
for name in Init Quit AllocPacket FreePacket AllocSocketSet FreeSocketSet CheckSockets \
            AddSocket DelSocket GetError ResolveHost UDP_{Open,Close,Recv,Send} TCP_{Open,Close,Recv,Send}; do
    grep -q " T SDLNet_${name}$" symbols.txt || { echo "Missing SDLNet_$name"; exit 1; }
done
grep -q 'libnet.a(socket.o)' net_probe.map
grep -q 'libnetctl.a(' net_probe.map
grep -q 'libSDL2.a(SDL_error.o)' net_probe.map
if grep -Eq 'libSDL_net\.a|librt\.a\(socket\.o\)|/usr/lib/x86_64' net_probe.map; then
    echo "Unexpected legacy or host library"
    exit 1
fi
ppu-size net_probe
sha256sum net_probe libbarony_net.a
echo "PASS PPU compile and link only"
