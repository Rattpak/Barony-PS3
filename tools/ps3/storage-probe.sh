#!/bin/bash
# Build only the disposable savedata probe, independently of game flags.
# Keep the public libsysutil callback wrappers and their original imports.
set -euo pipefail
export PS3DEV=/opt/ps3dev PSL1GHT=/opt/ps3dev
export PATH="$PS3DEV/ppu/bin:$PS3DEV/bin:$PATH"
out=$1
work="$out/storage-probe"
mkdir -p "$work"
for unit in profile savedata probe; do
    ppu-g++ -std=gnu++17 -mcpu=cell -mhard-float -O2 -g -Wall -Wextra -Werror \
        -ffunction-sections -fdata-sections -fstack-usage -I"$PSL1GHT/ppu/include" \
        -DBARONY_PS3 -DBARONY_PS3_STORAGE_PROBE -D_GLIBCXX11_USE_C99_STDIO \
        -c "platform/ps3/storage/$unit.cpp" -o "$work/$unit.o"
done
ppu-ld -r "$work"/{profile,savedata,probe}.o -o "$out/storage-probe.o"
ppu-strings "$out/storage-probe.o" > "$work/strings.txt"
grep -F 'BNYD30001-TEST' "$work/strings.txt"
if grep -E 'BNYPS3001|/app_home/profile' "$work/strings.txt"; then
    echo "Production or host profile leaked into disposable storage test" >&2
    exit 1
fi
