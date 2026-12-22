#!/usr/bin/env bash
# Fetches Aurore, the UI toolkit Relay NX is drawn with, into extern/.
#
# Aurore is a maintained fork of natinusala's borealis, the toolkit that
# mimics the Switch system UI. It is a submodule-carrying repository, so this
# takes a while the first time.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$here"

if [ -d extern/aurore/library ]; then
    echo "extern/aurore is already here"
    exit 0
fi

mkdir -p extern
git clone --recurse-submodules --depth 1 https://github.com/JigSawFr/aurore extern/aurore
echo "Aurore is in extern/aurore"
