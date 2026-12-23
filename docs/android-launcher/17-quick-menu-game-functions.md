# AL-17: Game functions in the Quick Menu, on every platform

- **Stage:** 4, Over a game
- **Depends on:** [AL-16](16-game-actions.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 7.3
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
Save State, Load State and every other function an emulator supports are in the Quick Menu on the firmware, Linux and the launcher, even without a hotkey (D-18).

## Today
`buildQuickMenuItems()` in `NanoMenuPS3Menu.cpp` makes the rows: Close Game first, Kiosk Mode when on, Power, Button Map, the emulator's menu on Linux, then the rest. The cursor starts on the row after Close Game.

## Design
### Rows over a game
1. Close Game (as today, with its question)
2. **Save State**
3. **Load State**
4. **Game**, a page with the other functions
5. Button Map, then today's rows in today's order

The launcher has Resume first, since it can also be reached by leaving the game.

The cursor starts on Save State. This changes where it lands today (Power, or Kiosk Mode), and is the one existing habit this pull request alters.

### The Game page
- First: Pause, Fast Forward, Rewind, Reset, State Slot, Next Disc, Previous Disc, Swap Screens, Screen Layout, Cheats, Slow Motion, Frame Advance, Screenshot, Mute, the emulator's menu.
- Under **More**: the rest.
- Only functions that work now are shown. With none, there is no Game row. The emulator's menu row moves here from the top level on Linux.

### What each press does
| Kind | Behaviour |
|---|---|
| Once | close the Quick Menu, let the game run, then do it |
| Switch | the same; the state is shown only when the emulator reports it |
| Held (rewind) | runs for a fixed short time; which length works is check C15 |
| Load State, Reset | ask first, with No selected (D-23) |

- The order matters: the game must be running again before it gets a key. Linux already does this for its menu action (`emuMenuOpenFromQuickMenu`), and that path becomes the general one.
- The load state **hotkey** still acts at once.
- After Save State a short message confirms that it was **asked for**. It does not claim the state was saved, because most emulators do not report it.

### Emulator settings
Each new function needs a key bound in the emulator. The `provision` rules of the profiles gain them, with the rule already in place: only where the action has no key and the key is free.

## Files
- `nano/NanoMenuPS3Menu.cpp`, `nano/NanoMenuGame.cpp` (new), the ES-DE and DSi forms of the Quick Menu
- `mods/hotkeys/**`, translations for 21 languages
- `HOTKEYS.md`, `docs/linux/PARITY.md`; OA-69 Q1 marked as replaced

## Tests
- Host scenarios for each emulator profile: which rows, in which order, in each theme.
- The key is sent after the game runs, never while it is frozen.
- No selected by default for Load State and Reset; Back cancels.
- Each function on a device: a table in the pull request with emulator version, device and result. Nothing is listed as supported without a row.

## Done when
- The functions work on the firmware and Linux for each emulator that has them, and the launcher shows the ones it can do.

## Notes
- The function list was read from the emulators' newest source, not the versions we ship. Each must be checked against the shipped version first. The lists for ARMSX2 and WatermelonDS are not finished.
