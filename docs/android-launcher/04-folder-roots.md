# AL-04: Folder locations come from the platform

- **Stage:** 1, Proof
- **Depends on:** [AL-02](02-android-build.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 11 (R5)
- **Status:** design for review. No code yet; code follows in this pull request after the review.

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
