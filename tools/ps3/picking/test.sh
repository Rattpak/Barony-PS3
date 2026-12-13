#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
out=${1:-out/ps3/runs/picking}
mkdir -p "$out"
export PS3DEV="${PS3DEV:-/opt/ps3dev}"
export PATH="$PS3DEV/ppu/bin:$PS3DEV/bin:$PATH"
python3 -B tools/ps3/picking/test_cost.py
flags=(-std=c++17 -Wall -Wextra -Werror -ffp-contract=off -fno-exceptions -fno-rtti -g
       -Iplatform/ps3/picking -DBARONY_PICKING_TEST_MAIN
       platform/ps3/picking/selection.cpp tools/ps3/picking/fixtures.cpp)
g++ -O1 -fsanitize=address,undefined -fno-sanitize-recover=all "${flags[@]}" -o "$out/sanitized"
"$out/sanitized" | tee "$out/host-sanitized.log"
g++ -O2 -DNDEBUG "${flags[@]}" -o "$out/host"
"$out/host" | tee "$out/host.log"
ppu-g++ -O2 -DNDEBUG -mcpu=cell -mhard-float "${flags[@]}" -I"$PS3DEV/ppu/include" \
    -L"$PS3DEV/ppu/lib" -Wl,-Map,"$out/picking.map" -lrt -llv2 -lm -o "$out/picking.elf"
cp "$out/picking.elf" "$out/picking-linked.elf"
sprxlinker "$out/picking-linked.elf"
ppu-readelf -h "$out/picking-linked.elf" | tee "$out/header.txt"
sha256sum "$out/picking.elf" "$out/picking-linked.elf" | tee "$out/SHA256SUMS"
