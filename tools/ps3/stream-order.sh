#!/bin/bash
# PS3DEV GCC 13.2 runs .ctors in descending section order. The libstdc++
# stream initializer (priority 90) uses __cxa_atexit, which requires the
# newlib recursive lock created at priority 105. Place only this initializer
# at 106, ahead of ordinary game constructors. Never edit the toolchain.
set -euo pipefail
out="$1"
cxx="$(ppu-g++ -print-file-name=libstdc++.a)"
libc="$(ppu-g++ -print-file-name=libc.a)"
mkdir -p "$out"
ppu-ar p "$cxx" globals_io.o > "$out/streams-original.o"
ppu-ar p "$libc" lib_a-lock_internal.o > "$out/lock-order.o"
ppu-objdump -h "$out/streams-original.o" > "$out/streams-sections.txt"
ppu-objdump -h "$out/lock-order.o" > "$out/lock-sections.txt"
grep -Fq '.ctors.65445 ' "$out/streams-sections.txt"
grep -Fq '.ctors.65430 ' "$out/lock-sections.txt"
ppu-objcopy --rename-section .ctors.65445=.ctors.65429 "$out/streams-original.o" "$out/streams.o"
