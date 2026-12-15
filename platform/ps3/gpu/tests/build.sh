#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../../../.."
out="${1:-out/ps3/runs/gpu}"
src=platform/ps3/gpu/tests
export PS3DEV=/opt/ps3dev PSL1GHT=/opt/ps3dev
export PATH="/opt/ps3dev/ppu/bin:/opt/ps3dev/bin:$PATH"
mkdir -p "$out/host"
for test in layout display eye deferred indexed world_quads; do
    g++ -std=c++17 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
        -fno-sanitize-recover=all "$src/$test.cpp" -o "$out/$test"
    "$out/$test" "$out/$test.ppm" "$out/host/gpu_target.ppm" "$out/host/gpu_display.ppm"
done | tee "$out/host.log"
g++ -std=c++17 -Wall -Wextra -Werror -O2 -DNDEBUG "$src/layout.cpp" -o "$out/layout-release"
"$out/layout-release" | tee -a "$out/host.log"
python3 "$src/verify.py" "$out/host" | tee -a "$out/host.log"
for config in Debug Release; do
    dir="$out/$config"
    cmake -S "$src" -B "$dir" -G Ninja -DCMAKE_BUILD_TYPE="$config" \
        -DCMAKE_TOOLCHAIN_FILE="$PWD/tools/ps3/game/ppu.cmake"
    cmake --build "$dir"
    cp "$dir/gpu_check" "$dir/gpu_check.elf"
    sprxlinker "$dir/gpu_check.elf"
    ppu-readelf -h "$dir/gpu_check.elf" > "$dir/header.txt"
    ppu-size "$dir/gpu_check.elf"
    sha256sum "$dir/gpu_check.elf" "$dir"/gpu/*.?po > "$dir/SHA256SUMS"
done
ppu-nm -C "$out/Release/gpu/libbarony_gpu.a" > "$out/Release/gpu_symbols.txt"
ppu-nm -u "$out/Debug/gpu/libbarony_gpu.a" > "$out/Debug/gpu_imports.txt"
if grep -E ' U rsxSetTransferData$' "$out/Debug/gpu_imports.txt"; then
    echo "Use separate fixed-size transfer commands with the pinned librsx" >&2
    exit 1
fi
if grep -E 'barony::gpu::(capture|captureDeferred|saveDeferred|counter|detail::setEyeWidth)\(' "$out/Release/gpu_symbols.txt"; then
    echo "Debug-only GPU feature in release" >&2
    exit 1
fi
ppu-nm -C "$out/Debug/gpu_check.elf" > "$out/Debug/linked_symbols.txt"
grep -Fq 'barony::gpu::captureDeferred()' "$out/Debug/linked_symbols.txt"
grep -Fq 'barony::gpu::saveDeferred(char const*)' "$out/Debug/linked_symbols.txt"
grep -aFq '/app_home/fifo-4096.txt' "$out/Debug/gpu/libbarony_gpu.a"
grep -aFq '/app_home/flip-stream.txt' "$out/Debug/gpu/libbarony_gpu.a"
grep -aFq '/app_home/indexed-models.txt' "$out/Debug/gpu/libbarony_gpu.a"
if grep -aEq 'indexed-models\.txt|BNY_INDEX' "$out/Release/gpu/libbarony_gpu.a"; then
    echo "Debug index controls in release" >&2
    exit 1
fi
if grep -aEq 'flip-(stream|overlap|triple)\.txt|BNY_(STREAM|FLIP|FIFO)|fifo-(4096|arena)\.txt' "$out/Release/gpu/libbarony_gpu.a"; then
    echo "Debug FIFO experiment in release" >&2
    exit 1
fi
for binary in clip.vpo mesh.vpo mesh_identity.vpo mesh_direct.vpo mesh_modulate.vpo solid.fpo modulate.fpo lit.vpo compose.fpo scene_{solid,modulate,compose}.fpo; do
    cmp "$out/Debug/gpu/$binary" "$out/Release/gpu/$binary"
done
