#!/usr/bin/env bash
# Draws Relay NX's screens to PNGs with Aurore's offscreen harness — no
# console, no display. The screenshots the README shows come from here.
#
# Needs a desktop toolchain: a C++23 compiler, CMake, SDL3 and FreeType.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$here"

if [ ! -d extern/aurore/library ]; then
    ./scripts/bootstrap.sh
fi

cmake -B build-desktop -DCMAKE_BUILD_TYPE=Release \
      -DAURORE_PLATFORM=DESKTOP -DAURORE_BUILD_TESTS=ON
cmake --build build-desktop -j"$(nproc)" --target relaynx-preview

mkdir -p docs/img
./build-desktop/relaynx-preview docs/img
