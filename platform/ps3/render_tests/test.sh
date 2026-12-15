#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
out="${1:-out/ps3/runs/render}"
mkdir -p "$out"
sdk="${PS3DEV:-/opt/ps3dev}"
src=platform/ps3
flags=(-std=c++17 -ffp-contract=off -Wall -Wextra -Werror -I. -I"$sdk/portlibs/ppu/include/SDL2")
files=("$src/render_tests/check.cpp" "$src/programs.cpp" "$src/resources.cpp"
       "$src/draw_backend.cpp" "$src/picking/selection.cpp")
python3 -B - "$out/world_chunk.inc" <<'PY'
from pathlib import Path
import sys
s = Path('src/opengl.cpp').read_text(encoding='utf-8')
start = s.index('static float chunkTexCoords[3]')
end = s.index('void Chunk::buildBuffers(', start)
Path(sys.argv[1]).write_text(s[start:end], encoding='utf-8')
PY
builds=(sanitized optimized)
if [[ -n "${BENCHMARK_CORNERS:-}" ]]; then builds+=(corners); fi
for build in "${builds[@]}"; do
    if [[ "$build" == sanitized ]]; then
        mode=(-O1 -g -DBARONY_PS3_DEBUG_PROFILE -DBARONY_TEST_WORLD_CHUNKS -DBARONY_TEST_WORLD_MASK -I"$out"
              -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
    elif [[ "$build" == corners ]]; then
        mode=(-O2 -DBARONY_PS3_DEBUG_PROFILE -DBARONY_TEST_WORLD_CHUNKS -I"$out")
    else
        mode=(-O2 -DNDEBUG)
    fi
    g++ "${flags[@]}" "${mode[@]}" -DBARONY_PS3 "${files[@]}" -o "$out/$build"
    "$out/$build" | tee "$out/$build.log"
    g++ "${flags[@]}" "${mode[@]}" "$src/render_tests/world_cover.cpp" -o "$out/cover-$build"
    "$out/cover-$build"
    for check in world_frustum roof_grid roof_cover roof_worker roof_models voxel_cache spu_timing voxel_worker voxel_batch; do
        g++ "${flags[@]}" "${mode[@]}" "$src/render_tests/$check.cpp" -o "$out/$check-$build"
        "$out/$check-$build"
    done
    g++ "${flags[@]}" "${mode[@]}" -frounding-math "$src/render_tests/spu_visibility.cpp" -o "$out/view-$build"
    "$out/view-$build"
done
cmp "$out/sanitized.log" "$out/optimized.log"
python3 -B "$src/render_tests/light.py"
if [[ "${CHECK_PPU:-0}" == 1 ]]; then
    for build in Debug Release; do
        mode=(-O2 -DBARONY_PS3_DEBUG_PROFILE)
        if [[ "$build" == Release ]]; then mode=(-O3 -DNDEBUG); fi
        obj="$out/backend-$build"
        "$sdk/ppu/bin/ppu-g++" -std=gnu++17 -DBARONY_PS3 -mcpu=cell -mhard-float \
            -D_GLIBCXX11_USE_C99_STDIO -D_GLIBCXX11_USE_C99_STDLIB -Wall -Wextra -Werror \
            -I. -I"$sdk/portlibs/ppu/include/SDL2" -I"$sdk/ppu/include" -fstack-usage \
            "${mode[@]}" -c "$src/draw_backend.cpp" -o "$obj.o"
        awk -F '\t' -v build="$build" '/barony::render::submit\(/ {
            print build, "PPU submit stack", $2, $3
            ok = ($2 > 0 && $2 <= 32768 && $3 == "static")
        } END { exit !ok }' "$obj.su"
    done
    grep -aFq '/app_home/world-corners.txt' "$out/backend-Debug.o"
    if grep -aEq 'world-corners\.txt|BNY_WORLD' "$out/backend-Release.o"; then
        echo 'Debug world experiment in Release' >&2
        exit 1
    fi
fi
if [[ "${REQUIRE_PARITY:-0}" == 1 ]] && grep -q '^DIFFERENCE ' "$out/optimized.log"; then
    exit 2
fi
