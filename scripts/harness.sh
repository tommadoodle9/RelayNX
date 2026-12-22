#!/usr/bin/env bash
# Builds relaynx-harness and runs the fault-injection matrix.
#
# Needs the desktop toolchain scripts/preview.sh needs (a C++23 compiler,
# CMake, SDL3, FreeType, libcurl, zstd) — no console, no card, no keys.
#
#   scripts/harness.sh                 every case
#   scripts/harness.sh I1 R1           chosen cases, by name or prefix
#   scripts/harness.sh --build-only    just the binary
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$here"

# This machine keeps CMake inside devkitPro's own tree rather than on PATH
export PATH="/home/tomkia/dkp/venv/bin:${DEVKITPRO:-/opt/devkitpro}/tools/bin:$PATH"

if [ ! -d extern/aurore/library ]; then
    ./scripts/bootstrap.sh
fi

cmake -B build-desktop -DCMAKE_BUILD_TYPE=Release -DAURORE_PLATFORM=DESKTOP -DAURORE_BUILD_TESTS=ON
cmake --build build-desktop -j"$(nproc)" --target relaynx-harness

if [ "${1:-}" = "--build-only" ]; then
    echo "built: $here/build-desktop/relaynx-harness"
    exit 0
fi

RELAY_PROJECT="$here" python3 "$here/tools/harness/matrix.py" "$@"
