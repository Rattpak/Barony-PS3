#!/bin/bash
set -euo pipefail
mkdir -p /opt/barony/deps
cd /opt/barony/deps
checkout() {
    local repo="$1" rev="$2" dir="$3"
    if [ ! -d "$dir/.git" ]; then
        git init -q "$dir"
        git -C "$dir" remote add origin "https://github.com/$repo.git"
    fi
    if ! git -C "$dir" cat-file -e "$rev^{commit}" 2>/dev/null; then
        git -C "$dir" fetch -q --depth=1 origin "$rev"
    fi
    git -C "$dir" checkout -q --detach "$rev"
    test "$(git -C "$dir" rev-parse HEAD)" = "$rev"
    git -C "$dir" diff --exit-code --quiet HEAD ||
        { echo "Preserving modified dependency: $dir"; exit 1; }
}
checkout icculus/physfs eb3383b532c5f74bfeb42ec306ba2cf80eed988c physfs
checkout libsdl-org/SDL_net 669e75b84632e2c6cc5c65974ec9e28052cb7a4e SDL_net
checkout Tencent/rapidjson 24b5e7a8b27f42fa16b96fc70aade9106cf7102f rapidjson
