#!/usr/bin/env bash
# Build the native PPU executable. Does not contact a console or package data.
set -euo pipefail
cd "$(dirname "$0")/../.."
export PS3DEV=/opt/ps3dev PSL1GHT=/opt/ps3dev
export PATH="$PS3DEV/ppu/bin:$PS3DEV/bin:$PATH"
cfg="${1:-Release}"
case "$cfg" in Debug|Release) ;; *) echo "Usage: bash tools/ps3/game-build.sh [Release|Debug]" >&2; exit 2;; esac
dest="$PWD/out/ps3/build/$cfg"
mkdir -p "$dest/generated"
exec 9>"$dest/build.lock"
flock -n 9 || { echo 'Another game build is running'; exit 1; }
printf '#pragma once\n' > "$dest/generated/ps3_identity.h"
test -f /opt/barony/deps/rapidjson/include/rapidjson/document.h || bash tools/ps3/deps.sh
rev=dd4e8c9be744e3273d665c393fa6d97a87402e2e
psl="$PWD/out/ps3/psl1ght"
if [[ ! -d "$psl" ]]; then
    git clone --no-checkout https://github.com/ps3dev/PSL1GHT.git "$psl"
    git -C "$psl" checkout -q --detach "$rev"
fi
[[ "$(git -C "$psl" rev-parse HEAD)" == "$rev" ]] || { echo "Expected PSL1GHT $rev in $psl" >&2; exit 1; }
cmake -S tools/ps3/game -B "$dest" -G Ninja -DCMAKE_BUILD_TYPE="$cfg" \
    -DCMAKE_TOOLCHAIN_FILE="$PWD/tools/ps3/game/ppu.cmake" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
    -DBARONY_PS3_DEVTOOL="${BARONY_PS3_DEVTOOL:-OFF}"
ninja -C "$dest" -j "${JOBS:-4}" barony_ppu
if grep -Eq '^[ ]+\.ctors\.65445 .*globals_io\.o' "$dest/barony.map"; then
    echo 'Unexpected priority-90 standard stream initializer' >&2
    exit 1
fi
grep -Eq '^[ ]+\.ctors\.65429 .*streams\.o' "$dest/barony.map"
ppu-nm -u "$dest/ps3_gpu/libbarony_gpu.a" > "$dest/gpu-imports.txt"
if grep -Eq ' U rsxSetTransferData$' "$dest/gpu-imports.txt"; then exit 1; fi
cp "$dest/barony_ppu" "$dest/linked.elf"
sprxlinker "$dest/linked.elf"
ppu-strip --strip-all -o "$dest/barony.elf" "$dest/linked.elf"
ppu-readelf -h "$dest/barony.elf"
ppu-size "$dest/barony.elf"
