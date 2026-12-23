# AL-24: Reaching emulator files safely

- **Stage:** 5, Emulator setup
- **Depends on:** [AL-04](04-folder-roots.md), [AL-10](10-emulator-launch.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 9, 11 (R7)
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
Shared code reads and changes an emulator's files through one interface, whatever the way in. Nothing is lost when something goes wrong.

## Today
Shared code opens emulator files by path, as root, mostly under `/data/data` and `/sdcard/Android/data`.

## Design
### Interface
`platform/seams/EmulatorFiles.h`

```cpp
struct Place { std::string emulator; std::string area; std::string path; };  // area: settings, saves, states, bios
Access access(const std::string& emulator, const std::string& area);          // none, read, write, and what would give it
Result<std::string> read(const Place&, size_t limit);
Result<std::vector<Entry>> list(const Place&);
Result<void> replace(const Place&, const std::string& data, const Version& expected);
Result<void> copyIn(...), copyOut(...), rename(...), remove(...);
```
- `path` is relative and may not contain `..`, a leading slash or a link that leaves the area.
- `expected` is the size, time and hash read before. If the file has changed since, the write is refused.

### Ways in
| Way | Used for |
|---|---|
| Path | shared storage, and everything on the firmware and Linux |
| Picked folder | an app that offers its folder to others, such as Dolphin, or a folder the user picks |
| Root helper (AL-29) | private folders and `Android/data` |

The definitions (AL-10) say where each area is on each platform. Code does not hold emulator paths.

### Writing
1. Write a new file beside the old one.
2. Read it back and compare.
3. Swap by rename where the way in allows it.
4. Where it does not (some picked folders): keep a full backup, write, read back, and restore the backup if it differs.

### Is the emulator running?
- With root: known.
- Without: Android does not tell reliably. The launcher counts an emulator as possibly running since it last started it, until the user confirms it is closed, or its command interface (AL-22) says there is no game. Writes wait for that.

## Files
- `nano/platform/seams/EmulatorFiles.h` and implementations
- `mods/emulators/*.json`: `files`
- the readers and writers in `NanoHotkeys`, `NanoButtonMapReaders`, `NanoProvisionFile`

## Tests
- The same test list for every way in, against a fake that fails at each step: full storage, access lost, cut-off write, changed meanwhile.
- After each failure the original or its backup is intact.
- Paths that try to leave the area are refused.
- The firmware and Linux touch the same files with the same content as before.

## Done when
- No shared code opens another app's file directly.
- Check C6 passes: a Dolphin setting is changed through its folder and Dolphin keeps it.
