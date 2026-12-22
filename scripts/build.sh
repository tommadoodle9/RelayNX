#!/usr/bin/env bash
# Builds Relay NX into build/relaynx.nro.
#
# Needs devkitPro (devkitA64, libnx, switch-cmake, switch-curl, switch-pkg-config)
# and CMake 3.20 or later. dkp-pacman -S switch-dev switch-curl switch-cmake
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$here"

: "${DEVKITPRO:=/opt/devkitpro}"
export DEVKITPRO
export DEVKITA64="${DEVKITA64:-$DEVKITPRO/devkitA64}"
export PATH="$DEVKITPRO/tools/bin:$DEVKITA64/bin:$PATH"

if [ ! -d "$DEVKITPRO/libnx" ]; then
    echo "devkitPro is not at $DEVKITPRO: set DEVKITPRO, or install it" >&2
    exit 1
fi

if [ ! -d extern/aurore/library ]; then
    ./scripts/bootstrap.sh
fi

cmake -B build -DCMAKE_BUILD_TYPE=Release -DAURORE_PLATFORM=SWITCH -DAURORE_GRAPHICS=DEKO3D
cmake --build build -j"$(nproc)" --target relaynx.nro

echo
echo "built: $(pwd)/build/relaynx.nro"
echo "copy it to /switch/relaynx.nro on the card and start it from hbmenu"
