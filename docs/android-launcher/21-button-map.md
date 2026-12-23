# AL-21: Button Map in the launcher

- **Stage:** 4, Over a game
- **Depends on:** [AL-16](16-game-actions.md), [AL-18](18-overlay.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 7, 10
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
The Button Map shows what each button does in the current game, over the game, as in Thimsy OS, and says when it is not certain.

## Today
- The map reads each emulator's own settings to show live bindings. `ButtonMapPaths` tells the readers where the files are.
- Arcade tables and printed labels per device come from Thimsy's own data.

## Design
### Where bindings come from
| Source | Shown as |
|---|---|
| the emulator's settings, when they can be read | current |
| the emulator's defaults from Thimsy's data | **Default controls**, with a note that changes made in the emulator are not known |
| nothing known | the device's buttons with no function |

At Standard level most emulators keep their settings private, so most maps show defaults. With root they are live.

### Reading
- Readers ask for a file through the emulator files interface (AL-24). Until that exists, only shared storage is read.
- A missing or changed file format falls back to defaults. It never shows a half-read map.
- Hotkeys on the map come from the action list, and only those that work now are shown.

### Opening
From the Quick Menu, from its hotkey, and from a game's options at home.

### Drawing
The shared overlay drawing. The device picture and labels come from `device-keys.json` by maker and model; an unknown device uses the standard picture.

## Files
- `nano/platform/android/ButtonMapPaths.cpp`
- `nano/NanoButtonMapReaders.cpp`, `nano/NanoMenuButtonMap.cpp`: the source of each binding
- translations for the two new texts

## Tests
- For each emulator: settings readable, unreadable, damaged and from a newer version.
- The firmware and Linux maps are unchanged.
- Labels for each known device and for an unknown one.

## Done when
- The map opens over RetroArch and each supported emulator, and never shows a default as if it were the current setting.
