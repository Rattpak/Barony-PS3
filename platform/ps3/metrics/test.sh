#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
out="${1:-out/ps3/runs/metrics}"
mkdir -p "$out/test"
src=platform/ps3/metrics
export PS3DEV=/opt/ps3dev PSL1GHT=/opt/ps3dev
export PATH="/opt/ps3dev/ppu/bin:/opt/ps3dev/bin:$PATH"
flags=(-std=gnu++17 -Wall -Wextra -Werror)
g++ "${flags[@]}" -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$src/fixture.cpp" -o "$out/check"
"$out/check" > "$out/test/tty.log"
"$out/check" capped > "$out/capped.log"
python3 -B "$src/test.py" "$out"
python3 -B "$src/test_route.py"
python3 -B "$src/summary.py" "$out/test" > "$out/summary.json"
for config in Debug Release; do
    dir="$out/$config"
    mode=(-Og)
    if [[ "$config" == Release ]]; then mode=(-O2 -DNDEBUG); fi
    cmake -S platform/ps3/gpu/tests -B "$dir" -G Ninja -DCMAKE_BUILD_TYPE="$config" \
        -DCMAKE_TOOLCHAIN_FILE="$PWD/tools/ps3/game/ppu.cmake"
    cmake --build "$dir" --target barony_gpu
    ppu-g++ "${flags[@]}" "${mode[@]}" -mcpu=cell -mhard-float -I/opt/ps3dev/ppu/include \
        "$src/fixture.cpp" "$dir/gpu/libbarony_gpu.a" -Wl,--gc-sections,-Map,"$dir/check.map" \
        -L/opt/ps3dev/ppu/lib -lrsx -lgcm_sys -lsysutil -lrt -llv2 -lm -o "$dir/check.elf"
    sprxlinker "$dir/check.elf"
    ppu-size "$dir/check.elf"
done
if grep -a -q 'BNY_METRICS' "$out/Release/check.elf"; then
    echo "Release contains telemetry" >&2
    exit 1
fi
grep -a -q 'BNY_METRICS' "$out/Debug/check.elf"
