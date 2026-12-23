# AL-04: Folder locations come from the platform

- **Stage:** 1, Proof
- **Depends on:** [AL-02](02-android-build.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 11 (R5)
- **Status:** built. What differs from the design is under [As built](#as-built).

## Goal
Shared code asks the platform where its folders are, so the app can keep state in its own private folder.

## Today
- Shared code names absolute paths directly: `/data/system` 207 times, `/storage/emulated` 97, `/data/media` 69, `/data/data` 69, `/system/etc` 49 and `/mnt/media_rw` 43.
- Linux makes those paths work with links in its image. An app cannot do that.
- `tools/nano-tree/path-roots.json` already lists every root and what happens to it on Linux, and a test fails on a new one.

## Design
A seam, `platform/seams/Folders.h`:

| Function | Firmware and Linux | Launcher |
|---|---|---|
| `stateDir()` | `/data/system` | the app's `files` folder |
| `cacheDir()` | today's cache folders | the app's `cache` folder |
| `assetDirs()` | `/data/system/...`, then `/system/etc/...` | the app's override folder, then unpacked assets |
| `internalStorage()` | `/data/media/0` | `/storage/emulated/0` |
| `volumeRoot(id)` | `/mnt/media_rw/<id>` | `/storage/<id>` |

- Each is read once at start and returns a reference. No cost per frame.
- `NanoLaunch.h` already has the helpers between raw paths and the paths apps see (`appVisiblePath`, `internalRawPath`). On the launcher both are the same.
- `/data/data` is not in this seam. Files of other apps go through AL-24.
- Paths are replaced by group: state, assets, caches, storage. One commit each.

## Files
- `nano/platform/seams/Folders.h` and its implementations
- the shared files that name the paths
- `tools/nano-tree/path-roots.json`: an `android` column, and ceilings that can only go down

## Tests
- Firmware and Linux return exactly today's strings.
- A host run with all roots in a temporary folder touches nothing outside it.
- The ceiling test for literal paths.

## Done when
- The home screen's own state, cache and assets use no literal path.

## Risks
- Some paths are stored in users' files. Those are data, not locations, and must not be rewritten. Each replaced string is checked for whether it is also written to disk.

## As built
### The names
`platform/seams/Folders.h` is a header alone, with macros instead of functions:

| Name | Firmware and Linux | Launcher |
|---|---|---|
| `NANO_STATE("nano_x.json")` | `/data/system/nano_x.json` | `<files>/nano_x.json` |
| `NANO_CACHE("nano_cache")` | `/data/system/nano_cache` | `<cache>/nano_cache` |
| `NANO_SCRATCH("x.ppm")` | `/data/local/tmp/x.ppm` | `<cache>/x.ppm` |
| `NANO_ASSET("nano_xmb/x")` | `/system/etc/nano_xmb/x` | `<files>/assets/nano_xmb/x` |
| `NANO_INTERNAL_RAW` | `/data/media/0` | `/storage/emulated/0` |
| `NANO_VOLUMES_RAW` | `/mnt/media_rw` | `/storage` |

- **Why macros.** On the firmware and Linux a name is the same string literal as before, put together by the compiler. Nothing is made at start and nothing is looked up. Many names are constants made while the library loads, which a function's value could not safely replace.
- **The app's folders** are known only when it runs. The app must set `NANO_FILES_DIR` and `NANO_CACHE_DIR` with `Os.setenv` before `System.loadLibrary`. Without them Nano ends at once and says why. A name is made once, the first time its line runs. The pull request that first loads the library in the app sets them.
- **Assets** are looked for where they were: the development copy (`NANO_STATE`) first in the places that had one, then the shipped one. There is no `assetDirs()`.
- **Cards.** On the app the raw folder of cards is `/storage` itself, so the two places that list both folders list it once (`NANO_VOLUMES_APART`).
- **`StorageNames.h`** has a second list, for the app, without raw folders.

### What still has a literal path
`tools/nano-tree/path-roots.json` has the counts, in shared files that run on a device:

| Root | Before | After |
|---|---|---|
| `/data/system` | 206 | 27 |
| `/data/local` | 32 | 28 |
| `/data/media` | 67 | 30 |
| `/mnt/media_rw` | 42 | 19 |
| `/system/etc` | 49 | 2 |

- Android's own files: `packages.list` and `urigrants.xml`.
- The built-in DraStic and libretro players, `main.cpp` and the rescue program, which the app does not have.
- Two files of the overlay in `/data/local/tmp`: the marker of a frozen game, and the picture that `screencap` takes, whose path is also in its command. The pull request that brings the overlay decides about them.
- Code that recognises a path from a file, whichever name it has, and keys that are stored in users' files. Those are data.
- `/storage/emulated/0`, `/storage` and `/sdcard` are the names apps use on every platform. They stay.
- `/data/data` is for AL-24.

A root whose files `Folders.h` names has a ceiling. More literals fail the test; fewer fail it too, until the number is lowered.

### Tests
- `nano/test/unit/NanoFolders_test.cpp` reads the header as the firmware, Linux and the app do, and compares every name with today's string.
- The scenarios played with the app's features (`Android core`) give Nano the app's folders in a jail, and fail if it makes, changes or deletes a file or folder anywhere else in storage, `/data`, `/mnt` or `/tmp`.
- `test_path_roots.py` has the ceilings, `linux-ratchets.json` the lower totals.
