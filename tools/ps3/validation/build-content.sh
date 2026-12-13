#!/bin/bash
set -euo pipefail
out="$1"
mkdir -p "$out"
export PS3DEV=/opt/ps3dev
export PSL1GHT="$PS3DEV"
export PATH="$PS3DEV/ppu/bin:$PS3DEV/bin:$PATH"
portlibs="$PS3DEV/portlibs/ppu"
ppu-g++ -mcpu=cell -mhard-float -std=gnu++17 -Wall -Wextra -Werror -O2 -g \
    -ffunction-sections -fdata-sections -fstack-usage -I"$PS3DEV/ppu/include" \
    -I"$portlibs/include" -Iplatform/ps3/content platform/ps3/content/content.cpp \
    tools/ps3/validation/check_content.cpp -L"$portlibs/lib" -L"$PS3DEV/ppu/lib" \
    -Wl,--gc-sections,-Map,"$out/content.map" -lmbedcrypto -lrt -llv2 -lm \
    -o "$out/content.elf"
ppu-readelf -h "$out/content.elf"
ppu-size "$out/content.elf"
ppu-g++ -mcpu=cell -mhard-float -std=gnu++17 -Wall -Wextra -Werror -O2 -g \
    -ffunction-sections -fdata-sections -fstack-usage -I"$PS3DEV/ppu/include" \
    -Isrc/engine tools/ps3/validation/check_assets.cpp -L"$PS3DEV/ppu/lib" \
    -Wl,--gc-sections,-Map,"$out/assets.map" -lrt -llv2 -lm -o "$out/assets.elf"
ppu-readelf -h "$out/assets.elf"
ppu-size "$out/assets.elf"
ppu-g++ -mcpu=cell -mhard-float -std=gnu++17 -Wall -Wextra -Werror -O2 -g \
    -ffunction-sections -fdata-sections -fstack-usage -I"$PS3DEV/ppu/include" \
    -Isrc/engine tools/ps3/validation/check_voxels.cpp -L"$PS3DEV/ppu/lib" \
    -Wl,--gc-sections,-Map,"$out/voxels.map" -lrt -llv2 -lm -o "$out/voxels.elf"
ppu-readelf -h "$out/voxels.elf"
ppu-size "$out/voxels.elf"
ppu-g++ -mcpu=cell -mhard-float -std=gnu++17 -Wall -Wextra -Werror -O2 -g \
    -ffunction-sections -fdata-sections -fstack-usage -I"$PS3DEV/ppu/include" \
    -Iplatform/ps3 tools/ps3/validation/check_ui_cache.cpp -L"$PS3DEV/ppu/lib" \
    -Wl,--gc-sections,-Map,"$out/ui-cache.map" -lrt -llv2 -lm -o "$out/ui-cache.elf"
ppu-readelf -h "$out/ui-cache.elf"
ppu-size "$out/ui-cache.elf"
