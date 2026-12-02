# MAME names wrapper core

RetroArch's **Quick Menu > Controls** shows, next to each button, the name the running core gives it
(`RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS`). Nothing else can name a button: remap files hold numbers
only, and no option, `retroarch.cfg` key or core info file carries the text. libretro MAME sends one
fixed list ("A", "B", "X" ... for every game), so its Controls menu says nothing about a game.
FinalBurn Neo and MAME 2003-Plus already send their own names and need nothing.

`wrap.cpp` is a small libretro core that Thimsy installs under MAME's file name
(`cores/mamearcade_libretro_android.so`). It loads the unmodified buildbot core from
`cores/thimsy-real/` (RetroArch's core list does not look into subfolders) and forwards every
libretro call to it unchanged. After the core has loaded a game, it sends RetroArch the game's
names: the ones the Button Map overlay shows, from the same table
(`/system/etc/nano_xmb/buttonmap/arcade/mame.tsv`) through the same code (Nano's
`NanoButtonMapArcade.cpp`, built in), for the core's **Profile Buttons Per Game** setting and MAME's
own input settings (`<save folder>/mame/cfg/<set>.cfg`) for player 1. A remap file moves the names
with the buttons, as RetroArch shows the core's name for the button a pad button is mapped to.

It leaves MAME's own list alone when the table is missing or bad, the game is not in it, the core is
not the build the table was made for (its size is not the table's `#soSize`), or the core already
names its buttons (anything but its generic list: an upstream fix wins by itself). It refuses to
load a game when another copy of it has the core loaded (RetroArch's run-ahead second instance), so
RetroArch falls back to one instance. The names are in English in RetroArch; the overlay translates
them.

| File | What it is |
|---|---|
| `wrap.cpp` | the wrapper (Apache-2.0; only libretro.h's types are declared, no RetroArch or MAME code) |
| `exports.map` | only `retro_*` leaves the library |
| `build.sh` | `test`: host build and `test/wrap_test` against `test/fake_core.c`; `android`: the NDK build |
| `test/` | the fake core and the fake frontend (RetroArch's way of keeping the list: its pointers, replaced whole) |

## Building

    docker compose run --rm arcadewrap          # tools/arcade-core-wrap/build.sh android, in the hakuX image

writes `out/arcade-wrap/mamearcade-names-thimsy<N>.so` (built twice and compared),
`-source.tar.xz` (this folder, the two Nano files from `patches/thimsy/0001-thimsy.patch`, the
licence) and `-build-manifest.json` (the hashes, the NDK). Upload the three to the `app-mirror-1`
release and put the `.so`'s SHA-256 in `ARCADE_WRAP_SHA256` in `mods/10-update-emulators.sh`. Bump
`THIMSY_BUILD` (and `ARCADE_WRAP_NAME`) when `wrap.cpp` or the Nano files change. Never while an
AOSP build runs (the script refuses).

`tests/run.sh slow -k arcade_core_wrap` runs `build.sh test` (g++).

## Installing

`mods/10-update-emulators.sh`, after the arcade tables' drift guard: moves the locked core to
`cores/thimsy-real/` (mode 600, byte for byte the lock's), puts the wrapper under its name and adds
`cores/mamearcade_libretro_android.lck`, RetroArch's own core lock, so **Update Installed Cores**
skips it (`task_core_updater.c` at v1.22.2) and cannot put the bare core back over the wrapper. Until
`ARCADE_WRAP_SHA256` is set the build ships the bare core with a warning; `REQUIRE_ARCADE_WRAP=1`
fails instead.

## Licence

The wrapper runs inside the libretro MAME process (GPL-2.0-or-later). Its own code is Apache-2.0,
which combines with GPLv3-or-later code; the source tarball ships beside the binary in the mirror
release.

## Linux

The same `wrap.cpp` builds for Thimsy Base with `aarch64-linux-gnu-g++` (the core is then
`mamearcade_libretro.so`, and the table folder is set with `-DTHIMSY_ARCADE_TABLE_DIR=`) once the
Linux build ships libretro MAME (TODO.md).
