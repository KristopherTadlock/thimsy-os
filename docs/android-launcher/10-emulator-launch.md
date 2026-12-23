# AL-10: Launching emulators from an ordinary app

- **Stage:** 3, First usable launcher
- **Depends on:** [AL-08](08-app-shell.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 8, 11 (R9)
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
Each emulator's Android launch is data in one place, used by the launcher and by Thimsy OS. Every supported emulator starts a game from the launcher, or says what is missing.

## Today
- `mods/emulators/*.json` has 18 definitions with Linux launches only. The schema reserves `android` for the plan in `user_emulators_plan.md`.
- Dolphin, Azahar, ARMSX2, WatermelonDS, M64Plus FZ, Vita3K and hakuX have hotkey profiles but no definition.
- Thimsy OS builds `am start` commands from templates (`NanoLaunch.h`) and runs them as root.

## Design
### Definitions
```json
"launch": { "android": [ {
  "id": "game",
  "package": "org.ppsspp.ppsspp",
  "activity": ".PpssppActivity",
  "action": "android.intent.action.VIEW",
  "data": "{file.uri}",
  "mime": "application/octet-stream",
  "extras": [],
  "grant": ["read"],
  "tested": [ { "version": "...", "android": 14, "result": "ok" } ]
} ] }
```
The values above only show the form. Each real entry is taken from today's templates and then tested.

- The placeholders are those of `NanoLaunch.h` (`{file.path}`, `{file.uri}`, `{file.content}`, `{file.storagepath}` and the rest).
- Missing definitions are added for the emulators above.
- Thimsy OS reads the same entries. A test compares the command built from the data with today's command for every system, and any difference must be intended.

### Starting
- The app builds an `Intent` from the entry. No shell.
- **Files:** a path when the emulator has file access of its own; otherwise a content address with read permission granted to that package. Which one is part of the entry.
- **Folders:** some emulators need the game's folder granted inside the emulator. The entry says so, and the launcher shows that step before the first launch.
- **Missing core:** RetroArch cores cannot be listed from outside. The launcher asks once and remembers, or finds out from RetroArch's answer (AL-19).

### Finding installed emulators
- The manifest lists the packages in the definitions, so no permission to see all apps is needed for this part. Applications (AL-12) needs a wider query.
- A user's choice of emulator per system and per game uses today's files, so a card keeps working in both.

### When it fails
One message each for: not installed, disabled, activity refused, file not reachable, folder not granted, core missing. Each has one action where there is one, such as **Install** or **Open Settings**.

## Files
- `mods/emulators/*.json`, `linux/schema/emulator-def.schema.json`
- `nano/NanoEmuDefs.*`, `nano/platform/android/Launcher.cpp`, `android/app/.../Launch.kt`
- `docs/android-launcher/launch-table.md`, generated from `tested`

## Tests
- Schema and generated table.
- Each entry turned into an intent and compared with a stored result, with spaces, quotes and non-Latin names in the path.
- Unsafe values in a definition are refused.
- A stub emulator app on an Android emulator records what it received.

## Done when
- Each supported emulator has a tested result on two devices, including the ones that cannot work.
