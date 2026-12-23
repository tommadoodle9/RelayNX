![Relay NX — homebrew and games, from your catalogues, onto the card](resources/img/banner.png)

# Relay NX

A homebrew installer and library for the Nintendo Switch, drawn the way the
console draws itself: a rail of tabs, a page beside it, and nothing that needs
a second device.

Built with devkitA64 + libnx against [Aurore](https://github.com/JigSawFr/aurore),
a maintained fork of borealis.

## What it does

- **Installs** packages from the sources you give it: `.nsp`, `.nsz` and `.xci`,
  including compressed contents (`.ncz`), decompressed straight into the
  console's own storage — the package itself never lands on the card.
- **Downloads** over several connections at once, resuming where a connection
  dropped, and skipping anything whose contents are already installed.
- **Keeps the console honest**: a Console tab that reports firmware, storage,
  filesystem and network, finds tiles with nothing behind them, and names any
  installed title whose contents have gone missing.
- **Finds updates** for what you have, and installs them in one pass.
- **Browses and removes** installed titles, with their sizes.
- **Saves**: browse what the console holds and what the card has backed up.

## Building

Needs devkitPro with the Switch toolchain, and CMake.

```
./scripts/bootstrap.sh                  # fetches Aurore, pinned to the revision this builds against
cmake -B build -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake \
      -DAURORE_PLATFORM=SWITCH -DAURORE_GRAPHICS=DEKO3D
cmake --build build -j --target relaynx.nro
```

On Windows (MSYS2 from devkitPro):

```
export DEVKITPRO=/c/devkitPro
cmake -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=/c/devkitPro/cmake/Switch.cmake \
      -DAURORE_PLATFORM=SWITCH -DAURORE_GRAPHICS=DEKO3D
cmake --build build-win -j8 --target relaynx.nro
```

The `.nro` goes in `switch/` on the card. Install the **Switch** group in the
devkitPro installer, plus `switch-curl switch-libwebp switch-libzstd
switch-freetype switch-libpng`.

## Sources

Relay NX ships with no shop and no catalogue of its own: sources are added on
the Sources tab, either as a catalogue URL or a GitHub releases feed. It hosts
no content and needs none.

## Licence

GPL-3.0-or-later. See `LICENSE`.
