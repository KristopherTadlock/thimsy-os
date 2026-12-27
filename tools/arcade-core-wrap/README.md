# MAME names wrapper core

**Not shipped.** The owner chose overlay names only (2026-12-02, `arcade_controls_plan.md` §13 and
§15.3): the image ships the unmodified libretro MAME core, RetroArch's Quick Menu > Controls shows
what that core reports ("A", "B" ...), and the build has no step for this wrapper. The source, its
tests and its Docker build stay here as a documented option; nothing below happens in a Thimsy build.
The wrapper reads only `mame.tsv`'s own names: FinalBurn Neo's names that the overlay shows for some
Capcom sets under MAME (`names=fbneo:SET`, plan §15.6) would need it to read `fbneo.tsv` too.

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
names its buttons (anything but its generic list: an upstream fix wins by itself). RetroArch's
run-ahead second instance copies the wrapper to `cores/retroarch_temp/` (`runahead.c`,
`copy_core_to_temp_file`, at v1.22.2), where no `thimsy-real/` is beside it: that copy loads no game
and RetroArch goes on with one instance (to check on the Cube). Nothing else is refused: RetroArch
closes and reopens the wrapper around every core load, and a core still loaded then is reused, as
the bare core would be. The names are in English in RetroArch; the overlay translates them.

| File | What it is |
|---|---|
| `wrap.cpp` | the wrapper (Apache-2.0; only libretro.h's types are declared, no RetroArch or MAME code) |
| `exports.map` | only `retro_*` leaves the library |
| `build.sh` | `test`: host build and `test/wrap_test` against `test/fake_core.c`; `android`: the NDK build |
| `docker-build.sh` | from the host: checks for an AOSP build, then runs `build.sh android` in Docker |
| `test/` | the fake core and the fake frontend (RetroArch's way of keeping the list: its pointers, replaced whole) |

## Building

    tools/arcade-core-wrap/docker-build.sh      # from the host; build.sh android in the hakuX image

writes `out/arcade-wrap/mamearcade-names-thimsy<N>.so` (built twice and compared),
`-source.tar.xz` (this folder, the two Nano files from the Thimsy patch series (`patches/thimsy/series`),
`mame.tsv` for the host test, the licence; its own `build.sh` builds from it in both modes, taking
the Nano files it carries when there is no patch) and `-build-manifest.json` (the hashes, the NDK).
Nothing is uploaded or pinned while the wrapper is not shipped. Bump `THIMSY_BUILD` when `wrap.cpp` or
the Nano files change.

Never while an AOSP build runs: every WSL distro and Docker Desktop share one VM. `aosp_guard.sh`
(used by both scripts) looks for `soong_ui` or `ninja` with `pgrep` in its own distro and, through
`wsl.exe`, in every running WSL distro. A container sees none of them, so there `build.sh` refuses
unless `THIMSY_AOSP_IDLE=checked`: `docker-build.sh` checks from the host and passes that on, and a
plain `docker compose run --rm arcadewrap` refuses. Set it by hand only after checking yourself (the
same holds for `tests/run.sh slow` in Docker, which otherwise skips the host test).

`tests/run.sh slow -k arcade_core_wrap` runs `build.sh test` (g++).

## Installing (not done by the build)

To use it, a build step would move the locked core to `cores/thimsy-real/` (mode 600, byte for
byte the lock's), put the wrapper under its name and add `cores/mamearcade_libretro_android.lck`,
RetroArch's own core lock, so **Update Installed Cores** skips it (`task_core_updater.c` at
v1.22.2) and cannot put the bare core back over the wrapper. Such a step was in
`mods/10-update-emulators.sh` from commit 97c8f10 until the owner's answer; it was removed, with
its pin (`ARCADE_WRAP_SHA256`) and the warning about it. `scripts/check_arcade_tables.py` and Nano's
`installedArcadeCore` still look behind a wrapper when one is there.

## Licence

The wrapper runs inside the libretro MAME process (GPL-2.0-or-later). Its own code is Apache-2.0,
which combines with GPLv3-or-later code; the source tarball ships beside the binary in the mirror
release.

## Linux

The same `wrap.cpp` builds for Thimsy Base with `aarch64-linux-gnu-g++` (the core is then
`mamearcade_libretro.so`, and the table folder is set with `-DTHIMSY_ARCADE_TABLE_DIR=`) once the
Linux build ships libretro MAME (TODO.md). As it stands it would name nothing there: `#soSize` is the
size of Android's core, which a Linux build never has. Nano's Button Map compares the build commit
instead (CU-BMAP-3 in `docs/linux/DECISIONS.md`); the wrapper would need the same.
