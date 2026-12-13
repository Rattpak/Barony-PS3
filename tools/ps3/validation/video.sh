#!/usr/bin/env bash
# Run from repo root in the dedicated Noble distribution, with prepared private data.
set -euo pipefail
base=/opt/barony/tests/sign-video
mkdir -p "$base/deps"
(
    cd "$base/deps"
    if [[ ! -e usr/lib/x86_64-linux-gnu/libtheoradec.a ]]; then
        apt-get download libogg-dev=1.3.5-3build1 libtheora-dev=1.1.1+dfsg.1-16.1build3
        dpkg-deb -x libogg-dev_*.deb .
        dpkg-deb -x libtheora-dev_*.deb .
    fi
    # Noble's decoder was built with optional Cairo telemetry enabled.
    if [[ ! -e usr/lib/x86_64-linux-gnu/libcairo.so.2 ]]; then
        apt-get download libcairo2 libxrender1 libxcb1 libxcb-render0 libxcb-shm0 libpixman-1-0 \
            libfontconfig1 libfreetype6 libx11-6 libxext6 libxau6 libxdmcp6 libpng16-16t64 libbsd0
        for archive in *.deb; do dpkg-deb -x "$archive" .; done
    fi
)
export LD_LIBRARY_PATH="$base/deps/usr/lib/x86_64-linux-gnu"
g++ -O2 -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined -no-pie \
    -I. -I"$base/deps/usr/include" platform/ps3/video/decoder.cpp tools/ps3/validation/check_video.cpp \
    -L"$base/deps/usr/lib/x86_64-linux-gnu" -ltheoradec -logg -Wl,-rpath-link,$LD_LIBRARY_PATH -l:libcairo.so.2 -o "$base/check_video"
clips=(out/ps3/private/BaronyData/data/scripts/tutorial*/*.ogv)
[[ "${#clips[@]}" == 122 ]]
"$base/check_video" "${clips[@]}"
