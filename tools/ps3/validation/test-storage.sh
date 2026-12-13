#!/bin/bash
set -euo pipefail
out="$1"
shift
mkdir -p "$out"
export PS3DEV=/opt/ps3dev
export PSL1GHT="$PS3DEV"
export PATH="$PS3DEV/ppu/bin:$PS3DEV/bin:$PATH"
src=platform/ps3/storage
testdir=tools/ps3/validation
flags="-std=gnu++17 -Wall -Wextra -Werror -g -I$src"
sources="$src/profile.cpp $src/savedata.cpp $testdir/check_storage.cpp"
g++ $flags -O1 -DBARONY_SAVEDATA_TEST -idirafter "$PS3DEV/ppu/include" \
    -fsanitize=address,undefined $sources "$testdir/check_savedata.cpp" \
    -o "$out/check-savedata"
"$out/check-savedata" "$@"
g++ $flags -O1 -DBARONY_SAVEDATA_TEST -DBARONY_PS3_STORAGE_PROBE \
    -idirafter "$PS3DEV/ppu/include" -fsanitize=address,undefined \
    $sources "$src/probe.cpp" "$testdir/check_savedata.cpp" -o "$out/check-probe"
"$out/check-probe"
g++ $flags -O1 -DBARONY_SAVEDATA_TEST -DBARONY_PS3_DEBUG_PROFILE \
    '-DBARONY_NATIVE_GAME="0123456789abcdef"' -idirafter "$PS3DEV/ppu/include" \
    -fsanitize=address,undefined $sources "$testdir/check_savedata.cpp" -o "$out/check-native-game"
"$out/check-native-game"
g++ $flags -O1 -DBARONY_PS3_DEBUG_PROFILE -DBARONY_DEBUG_STORAGE_FIXTURE \
    -fsanitize=address,undefined "$src/profile.cpp" "$src/savedata.cpp" \
    "$testdir/check_debug_storage.cpp" -o "$out/check-debug-storage"
fixture="$(realpath "$out/check-debug-storage")"
scratch="$(mktemp -d "$out/debug-storage.XXXXXXXX")"
mkdir "$scratch/profile"
for phase in create resume recover death; do
    (cd "$scratch" && "$fixture" "$phase")
done
for target in release debug native; do
    defs="-DBARONY_PS3 -D_GLIBCXX11_USE_C99_STDIO"
    if [[ "$target" != release ]]; then
        defs+=" -DBARONY_PS3_DEBUG_PROFILE"
    fi
    identity=()
    if [[ "$target" == native ]]; then
        mkdir -p "$out/native-identity"
        echo '#define BARONY_NATIVE_GAME "0123456789abcdef"' > "$out/native-identity/ps3_identity.h"
        identity=(-I"$out/native-identity")
    fi
    ppu-g++ $flags -mcpu=cell -mhard-float -O2 -ffunction-sections -fdata-sections \
        -fstack-usage -I"$PS3DEV/ppu/include" "${identity[@]}" $defs $sources \
        -L"$PS3DEV/ppu/lib" -Wl,--gc-sections,-Map,"$out/storage-$target.map" \
        -lsysutil -lsysmodule -lrt -llv2 -lm -o "$out/storage-$target.elf"
    ppu-size "$out/storage-$target.elf"
done
ppu-objdump -d "$out/storage-release.elf" | grep -E '(bl.*sysSaveAuto|<\.sysSaveAuto.*>:)' \
    > "$out/storage-release.branches"
for func in sysSaveAutoLoad2 sysSaveAutoSave2; do
    grep -F "<.$func>:" "$out/storage-release.branches"
    grep -E "bl.*<__${func}Ex>" "$out/storage-release.branches"
done
bash tools/ps3/storage-probe.sh "$out"
ppu-g++ $flags -mcpu=cell -mhard-float -O2 -DBARONY_PS3 -DBARONY_PS3_STORAGE_PROBE \
    "$testdir/check_storage.cpp" "$out/storage-probe.o" \
    -L"$PS3DEV/ppu/lib" -lsysutil -lsysmodule -lrt -llv2 -lm -o "$out/check-probe.elf"
ppu-size "$out/check-probe.elf"
ppu-strings "$out/check-probe.elf" > "$out/storage-probe/linked.txt"
if grep -E 'BNYPS3001|/app_home/profile' "$out/storage-probe/linked.txt"; then exit 1; fi
if grep -aF 'BNYD30001-TEST' "$out/storage-release.elf"; then exit 1; fi
for target in release debug; do
    if grep -aF 'BNYDBG1' "$out/storage-$target.elf"; then exit 1; fi
done
ppu-strings "$out/storage-native.elf" > "$out/storage-native.txt"
grep -Fx 'BNYDBG1' "$out/storage-native.txt"
if grep -E 'BNYD30001-TEST|BNYPS3001-PROFILE' "$out/storage-native.txt"; then exit 1; fi
