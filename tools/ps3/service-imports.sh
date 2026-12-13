#!/bin/bash
# Use the pinned public PSL1GHT import generator and NIDs for the
# game-content library. Do not alter the SDK archives.
set -euo pipefail
out=$(realpath -m "$1")
lib=$2
common=$(realpath "$3/ppu/sprx/common")
mkdir -p "$out"
cd "$out"
for name in exports.S libexport.c; do
    sed 's/\r$//' "$common/$name" > "$name"
done
sha256sum --check - <<'EOF'
729f17e131d5287a22d35e28dbed9ce9233032dcc47d3f7d0d4ed942002fbbbb  exports.S
e0cdc7e41c0474130ab4a3f0b638e913492a9c701bc45dd58e1c7c2e9822a9d5  libexport.c
EOF
case "$lib" in
    cellGame)
        cat >exports.h <<'EOF'
EXPORT(__wrap_sysGameBootCheck, 0xf52639ea);
EXPORT(__wrap_sysGameContentPermit, 0x70acec67);
EXPORT(__wrap_sysGameDataCheck, 0xdb9819f3);
EXPORT(__wrap_sysGameCreateGameData, 0x42a2e133);
EOF
        ;;
    *) exit 2;;
esac
cat >config.h <<EOF
#define LIBRARY_NAME "$lib"
#define LIBRARY_SYMBOL $lib
#define LIBRARY_HEADER_1 0x2c000001
#define LIBRARY_HEADER_2 0x0009
EOF
ppu-gcc -I. -I"$PSL1GHT/ppu/include" -mcpu=cell -mregnames -Wa,-mcell -c exports.S -o exports.o
ppu-gcc -S -m32 -I. libexport.c -o libexport.S
ppu-gcc -c libexport.S -o libexport.o
ppu-ld -r exports.o libexport.o -o "$lib.o"
