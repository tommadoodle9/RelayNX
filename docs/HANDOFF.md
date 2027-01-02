# Relay NX — handoff

Everything a new session needs: what this is, how it is built, what bit us, and
what is left. Read this before touching code.

## What it is

A Nintendo Switch homebrew installer and library, drawn the way the console
draws itself: a rail of tabs, a page beside it, nothing that needs a second
device. Installs packages from catalogues the user configures, streaming them
into the console's own storage.

- **Stack**: devkitA64 + libnx + Aurore (a maintained borealis fork), C++23
- **Repo**: https://github.com/tommadoodle9/RelayNX — CI builds every push,
  tags publish a release with `relaynx.nro` attached
- **Version now**: 1.1.0

## Build

Linux (devkitPro installed, the machine this was developed on):

```
./scripts/bootstrap.sh          # Aurore, pinned to 33af8435, plus the socket patch
cmake -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake \
      -DAURORE_PLATFORM=SWITCH -DAURORE_GRAPHICS=DEKO3D
cmake --build build -j8 --target relaynx.nro
```

Windows (MSYS2 shell from devkitPro, `DEVKITPRO=/c/devkitPro`):

```
cmake -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=/c/devkitPro/cmake/Switch.cmake \
      -DAURORE_PLATFORM=SWITCH -DAURORE_GRAPHICS=DEKO3D
cmake --build build-win -j8 --target relaynx.nro
```

Windows needs: **Ninja** (make chokes on drive letters), the **toolchain file
passed explicitly** (otherwise CMake builds GLFW and 3DS backends into a Switch
binary), and `switch-curl switch-libwebp switch-libzstd switch-freetype
switch-libpng switch-pkg-config` from pacman.

Aurore must be at **33af8435** — later revisions moved the console code under
`platforms/` and changed how the library target is built. `scripts/bootstrap.sh`
pins it, and `scripts/aurore-socket.py` applies the socket configuration
(1 MiB buffers, 8/12 BSD sessions) idempotently. CI does both.

The `.nro` goes in `switch/` on the card.

## How it works, file by file

- `source/core/http.cpp` — libcurl on the console is built against **libnx's
  ssl service**, not mbedtls (verified: no mbedtls symbols in the binary).
  `download()` is one stream with resume; `downloadInPieces()` is N parallel
  range requests writing a file; `downloadStream()` is the ordered pipeline
  (workers claim chunks, bounded ring, consumer called in order on the calling
  thread) that the installer uses.
- `source/core/ahead.cpp` — how a streaming install reads its package: one
  transfer per file inside it, on a core of its own, up to 48 MiB ahead of the
  unpacker and taken up again where it broke. `streamRange()` keeps the
  temporary link a package's address led to, so the site is asked once.
- `sources::missingParts()` — what the catalogue has for installed games that
  is not here, by title id and version. Console, "Find missing updates and DLC".
- `source/core/ncz.cpp` — `.ncz` (a compressed NCA). `plan()` reads the header,
  section table and block table from a `ByteSource`; `unpack()` decompresses
  forward-only into a `ByteSink`, hashing as it goes and re-encrypting CTR
  sections. Both shapes (one zstd stream, or independent blocks) verified
  byte-identical against fixtures.
- `source/core/install.cpp` — the installer. `Source` is the seam: an index
  plus `readAt`, so a local file and a network range look the same.
  `install()` takes a path or a prepared `Source`; `installFromUrl()` builds
  one over HTTP with a 32 MiB readahead and calls `install()`. Per content:
  placeholder → stream → digest → register; then ticket (read through the
  same `Source`, never `fopen`), `metaBlob` Set/Commit, application record.
- `source/core/package.cpp` — `depack()` (`.nsz` → `.nsp`, two passes, no temp
  NCAs), `readRemote()` (a package index over HTTP ranges).
- `source/core/sources.cpp` — catalogue adapters (ultranx-style JSON, shop
  index, GitHub releases), cached in `cache/catalogue.tsv`.
- `source/ui/cells.cpp` — rows, cover cells, `ProgressDialog` (a ring, the
  rate and the time left, and the last thirty seconds from `setTransfer()`),
  `toast()`, `pageHeader()`, and the download pipeline (`download()`). The
  rate is fed where bytes are counted — the file route; the streaming install
  reports per content, so its ring moves and its rate line stays empty.
- `source/ui/tab/*.cpp` — Install (packages on the card, each opening its own
  page), Library (a grid of the console's own icons with the version and the
  size under each, a list with Start/Inspect/Remove behind "Show as rows"),
  Files, Saves, Sources (catalogue grid),
  Console (firmware/storage/network, check, verify, find updates, self-update,
  crash reports).
- `source/core/job.cpp` — the job in hand (what, how far, how fast), written
  by the work from its own thread and read by the rail's card.
- `source/app.cpp` — services, log file, speed report, record repair. The
  window opens on the mark (`SplashActivity`) while the card is read for
  covers and the speed report is written, held for 700 ms so it does not
  flicker, then the rail is pushed over it.
- `source/ui/activity/main_activity.*` — the rail's XML, the tabs it builds,
  and the app's own mark (`romfs:/img/relaynx_icon.jpg`) put at the head of
  the main frame's header after Cadran has dressed it.

## What bit us (do not repeat)

- **A content that fails its digest check says what it was unpacked as**: its
  size against the meta's, the file's shape, each section, the header's own
  section table and the first bytes at each section. `"keep_failed": true` in
  `config.json` also writes the `.ncz` and the `.nca` it produced to
  `packages/`, so the file can be examined off the console. Off by default.
- **Content digests were never parsed** from a package's CNMT (row starts with
  the SHA-256, then the id). Without them nothing is verified.
- **Tickets were read with `fopen(path)`** — fine for a file, fatal for a
  stream: the title installs and refuses to start (2123-0011).
- **A game's record names everything installed of it**: one record under the
  game's id, holding the keys of the game, its newest update and its add-ons
  (`fileGame()`). We used to file only the game's key after an update, so the
  console did not know the update was there and could refuse to start the game
  with "update required". Only the update's key draws a cartridge badge, and a
  record under an update's or add-on's own id makes a ghost tile.
  `refileUpdates()` (Console, "Fix how games are registered") repairs old
  records, and clears any entry that places an installed game somewhere it is
  not (a game card, say), which draws a cartridge on it. Its refile.txt also
  writes what the console itself sees per game —
  nsListApplicationContentMetaStatus (type, version, storage) and
  nsGetApplicationView flags — and whether a game card is in the slot and
  which titles it holds, which is what a cartridge badge on an installed game
  is read from.
  A game whose view flags carry bit 25 (0x02000000) with no card in the slot —
  the console's own "cartridge software" mark, Stardew Valley was the only one
  on this card — is filed again from a deleted record, and the flags before and
  after are logged.
- **`requiredSystemVersion` is written as 0** in the entry (the CNMT claim is
  logged), which is what the console's own entries carry.
- **FAT32 stops at 4 GB per file** — the card holds 7 GB games because the
  console splits contents into `<hash>.nca/00`; the refusal must come *after*
  the streaming attempt, never before.
- **Never touch keys or the console's NAND.** SD only. Keys are read, never
  copied or committed.
- **The whole-catalogue read skipped the console's identity.** `fetch()` put
  the `Authorization: DeviceID …` header on a source, `catalogue()` called
  `readUltranx()` directly and sent nothing, so dbi.ultranx.ru answered 401
  to every catalogue and to "Find updates". Both now go through
  `withIdentity()`, which is the only place that header is decided.

- **The unpacker's AES and SHA-256 were plain C++**, a byte at a time over every
  compressed game. On the console they are libnx's now, checked against the
  plain ones on first use.
- **A file on the card is its content plus 0x4000 bytes**: the console's own
  wrapping. `library.txt` lists the sizes without it.

- **Small DLC come in shapes big games do not.** The archive in a content
  meta can start 16 KiB in (its offset is at 0x40 of the section header; 0x28 is
  the hash block size), and a `.ncz` section can start before or after the
  16 KiB that are never compressed. Both used to be refused.

## Testing

On Windows, build the `relaynx-harness` and `relaynx-preview` targets as for the
preview below, then run `tools/harness/matrix.py` with `RELAY_PROJECT`,
`RELAY_BUILD` and `RELAY_WORK` set to Windows paths.

`bash scripts/harness.sh` builds `relaynx-harness`, which compiles the **real**
`install.cpp` against a fake libnx and a fake NCM, and runs 19 fault-injection
cases (kills at 10/50/90 %, refused writes/register/commit, resume, preflight,
cancel, changed file). It must stay green.

`build-desktop/relaynx-preview` with `RELAY_PREVIEW_*` hooks (see
`tools/preview.cpp`) for packages, depack, catalogue and cover work on the desk.

## To be continued — the UI list

Status: **1-19 done, 20 open again** (it was built, never felt right to ship,
and was taken out). Work down in this order, and look at every screen in the
preview before it goes on the card.

1. ~~Title page instead of a dialog — cover, version, size, where it lives, DLC
   and update state, actions underneath~~ **done**
2. ~~Toasts for successes~~ **done**
3. ~~Progress ring with rate, time remaining, thirty-second sparkline~~
   **done**
4. ~~Library as a grid of covers with version/size badges, rows on request~~
   **done**
5. ~~The app's own mark in the rail header and on a boot screen~~ **done**
6. ~~Empty states that say what to do (packages folder, Sources tab)~~
   **done**
7. ~~One accent colour (the icon's teal) for selection, focus, progress,
   badges~~ **done** (`applyAccent()` in `app.cpp`)
8. ~~Search that remembers: recent searches, results with cover thumbnails~~
   **done** (`cache/searches.tsv`, and `Row::thumb` reads a kept cover)
9. ~~Grid density: compact and comfortable, remembered~~ **done**
   (`grid_density` in `config.json`; the Library's pill, or Y there)
10. ~~Footer hints per screen, chevrons on rows that open~~ **done**
   (X rows/covers and Y tighter/roomier on Library, Y look again on Install)
11. ~~A wide cover image for the app (repo banner, boot screen)~~ **done**
    (`resources/img/banner.png`, drawn by `tools/make_banner.py`)
12. ~~Per-tab headers~~ **done**
13. ~~Live job card in the rail footer (current install and rate, from any
    tab)~~ **done** — `source/core/job.cpp` holds the job; `ProgressDialog`
    has a Hide button, after which the work carries on and the card in the
    rail's foot says how it is going (press it to go to Install). The dialog
    is never written to once it is hidden: the work holds its own `alive` and
    its own cancel flag.
14. ~~Colour-coded states: green installed, amber update, red broken~~
    **done** — `Row::tone` and the theme's `relay/ok|warn|bad` inks. The
    library's amber comes from `cache/updates.tsv`, written by Console's
    "Find updates": it says what the last check found, not what is true now.
15. ~~Placeholder art for titles without a cover (lettered tile)~~ **done**
    (`LetterTile`, cells.cpp: the library's tiles and a package's page)
16. ~~Console-style focus: bright outline, slight scale on the selected cover~~
    **done** (both grids: `FOCUS` scale 1.05 and a ring in `draw()`)
17. ~~Transitions between tabs and pages~~ **done** (`::motion::reveal` in
    `Page::willAppear` and `pushScreen`)
18. ~~Y for options on a cover (install, inspect, backlog)~~ **done** — Y on
    a catalogue cover opens Cadran's action sheet; the backlog is
    `source/core/backlog.cpp` (`cache/backlog.tsv`) and shows on Install as
    "Kept for later".
19. ~~A recent strip of the last few installs on the Install tab~~ **done**
    (`source/core/recent.cpp`, `cache/recent.tsv`, written where an install
    finishes)
20. Snapping, accelerated scrolling in the grid
21. State glyphs in rows: update available, DLC count, ticket present
22. Boot splash with the mark and what it is loading
23. Blurred cover backdrop on the title page
24. Filter chips beside search: Installed, Update, DLC, Base
25. A settings screen of the app's own (download folder, sort, keep-awake, default tab)
26. Loading skeletons while covers decode
27. Focus memory per tab
28. A queue strip on the rail, pressable to jump to the job
29. Shortcuts: L/R tabs, + options, ZL/ZR page, hold B home
30. Inline log drawer on a failed install (tail of install.txt)
31. Squircle tiles and a soft shadow, matching the console's shape
32. Micro-interactions that report state (tick as a digest verifies, ring pulses on completion)

## The interface, since the rebuild

- `source/ui/rows.*` is the furniture: `PageHeader` (name, one line of status,
  actions on the right), `RowList` (section titles and cards of rows), `Pill`,
  `CoverArt`, `CoverTile`, `CoverGrid`. A new screen is made of these.
- **Do not use Aurore's `RecyclerFrame`** for our lists: in our pages it drew
  the first rows as a blank gap and would not scroll back up to them.
- `dressShell()` in `main_activity.cpp` gives Cadran our colours, the mark and
  the rail's icons through its hooks. The mark is drawn, not loaded.
- The splash is a cover over the main screen, not a screen under it: B used to
  be able to go back to it.
- The catalogue shows games. `CatalogView::gather()` puts a game's update and
  add-ons under it by title id; `titles::baseOf()` and `partOf()` are the only
  place ids are taken apart (an add-on's is its game's plus 0x1000).
- In a catalogue X ticks a game (`Game::picked`, kept across pages and
  searches, gone on Reload), + or the Install pill takes them all through
  `installSet()`, Y searches, and B clears the ticks before it goes back.
- `aurore::async` is one thread, shared by installs and every read. Covers go
  on the picture thread, so they load during an install; a catalogue or the
  library read opened during one waits for it.

### Looking at it on Windows

An MSYS2 with its UCRT64 packages (gcc, cmake, ninja, curl, zstd, libwebp,
freetype), in the UCRT64 shell:

```
cmake -S . -B <build> -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DAURORE_PLATFORM=DESKTOP -DAURORE_BUILD_TESTS=ON
ninja -C <build> relaynx-preview
RELAY_PREVIEW_TOUR=1 <build>/relaynx-preview.exe out
```

Run it from a folder with `resources/` (Aurore's, with ours over it) and
`relaynx-data/` beside it; `relaynx-data/cache/titles.tsv` stands in for the
installed games. The tour walks every screen with the pad, writes a picture of
each and prints where the focus is.

## Conventions

- GPL-3.0-or-later; SPDX header on every file
- `relay::` namespaces; comments explain why, never the obvious
- User-facing text in the app's voice: full sentences, no jargon
- Every long job writes a log under `logs/` (`install.txt`, `download.txt`,
  `set.txt`, `updates.txt`, `remove.txt`, `speed.txt`, `library.txt`)
- Nothing ships without a build and, where it touches the installer, the
  harness green
