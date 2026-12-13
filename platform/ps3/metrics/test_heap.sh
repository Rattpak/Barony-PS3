#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
out="${1:-out/ps3/runs/compat-01/heap}"
mkdir -p "$out"
src=platform/ps3/metrics
export PS3DEV=/opt/ps3dev PSL1GHT=/opt/ps3dev
export PATH="/opt/ps3dev/ppu/bin:/opt/ps3dev/bin:$PATH"
flags=(-std=gnu++17 -Wall -Wextra -Werror -O2)
g++ "${flags[@]}" -pthread -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$src/heap_fixture.cpp" -o "$out/check"
"$out/check"
python3 -B "$src/test_heap.py"

for config in Debug Release; do
    mode=()
    if [[ "$config" == Release ]]; then mode=(-DNDEBUG); fi
    ppu-g++ "${flags[@]}" "${mode[@]}" -mcpu=cell -mhard-float -I/opt/ps3dev/ppu/include \
        -c "$src/heap_fixture.cpp" -o "$out/$config.o"
    ppu-nm -u "$out/$config.o" > "$out/$config.imports"
    ppu-g++ "$out/$config.o" -L/opt/ps3dev/ppu/lib -lrt -llv2 -lm -o "$out/$config.elf"
    sprxlinker "$out/$config.elf"
done
grep -q ' mallinfo$' "$out/Debug.imports"
grep -a -q 'BNY_HEAP' "$out/Debug.elf"
if grep -Eq 'malloc|_Zn[aw]|calloc|realloc|printf' "$out/Debug.imports" ||
    grep -q 'mallinfo' "$out/Release.imports" || grep -a -q 'BNY_HEAP' "$out/Release.elf"; then
    echo "Unexpected heap fixture dependencies" >&2
    exit 1
fi
echo "PASS Debug heap diagnostics, no direct allocation or printf, absent in Release"
