#!/bin/bash
# Offline only. Exercise SDL_net's byte-at-a-time branch under sanitizers,
# then cross-link with the original PSL1GHT and SDL2 headers.
set -euo pipefail
out="$1"
mkdir -p "$out"
export PS3DEV=/opt/ps3dev PSL1GHT=/opt/ps3dev
export PATH="$PS3DEV/ppu/bin:$PS3DEV/bin:$PATH"
# Use PSL1GHT's actual netctl definitions and mock the socket/firmware calls.
stub=$(mktemp -d)
trap 'rm -rf "$stub"' EXIT
mkdir "$stub/net" "$stub/sysmodule"
touch "$stub/net/net.h" "$stub/ppu-types.h"
ln -s "$PS3DEV/ppu/include/net/netctl.h" "$stub/net/"
ln -s "$PS3DEV/ppu/include/sysmodule/sysmodule.h" "$stub/sysmodule/"
gcc -I. -I"$stub" -Wall -Wextra -Werror -std=gnu11 -O1 -g -fsanitize=address,undefined \
    tools/ps3/validation/check_lan_sockets.c -o "$out/check-lan-sockets"
"$out/check-lan-sockets"
opts=(-I. -I/opt/barony/deps/SDL_net -I"$PS3DEV/portlibs/ppu/include/SDL2"
    -Wall -Wextra -Werror -std=gnu++17 -DSDL_MAIN_HANDLED)
for test in igd gateway_io lease; do
    src="tools/ps3/validation/check_$test.cpp"
    g++ "${opts[@]}" -O1 -g -fsanitize=address,undefined "$src" -o "$out/check-$test"
    "$out/check-$test"
done
src=tools/ps3/validation/check_session.cpp
g++ "${opts[@]}" -DWITHOUT_SDL -O1 -g -fsanitize=address,undefined "$src" -o "$out/check-session"
"$out/check-session"
ppu-g++ "${opts[@]}" -I"$PS3DEV/ppu/include" -DBARONY_PS3 -O2 -mcpu=cell -mhard-float \
    "$src" -o "$out/check-session.elf"
src=tools/ps3/validation/check_lan.cpp
g++ "${opts[@]}" -DWITHOUT_SDL -O1 -g -fsanitize=address,undefined "$src" -o "$out/check-lan-linux"
"$out/check-lan-linux"
ppu-g++ "${opts[@]}" -I"$PS3DEV/ppu/include" -DBARONY_PS3 -O2 -mcpu=cell -mhard-float \
    "$src" -o "$out/check-lan.elf"
ppu-objdump -d "$out/check-lan.elf" >"$out/check-lan.dis"
grep -A2 '<.barony_wire_order>:' "$out/check-lan.dis" | tee "$out/check-lan.order"
grep -Eq 'li[[:space:]]+r3,1$' "$out/check-lan.order"
grep -Eq '[[:space:]]blr$' "$out/check-lan.order"
echo 'PASS PPU compile-time network byte order'
