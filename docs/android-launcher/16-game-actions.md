# AL-16: One list of game actions

- **Stage:** 4, Over a game
- **Depends on:** [AL-03](03-feature-switches.md), [AL-12](12-access-and-system.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 7, 11 (R3)
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
One shared answer to: what can be done in this game, right now, and how? The Quick Menu, hotkeys and Button Map all use it, on every platform.

## Today
- `mods/hotkeys/*.json` has 16 profiles with exactly six actions: save state, load state, fast forward, rewind, quit and next disc. Drivers are `key`, `key_toggle`, `key_hold`, `key_sequence`, `exit` and `none`.
- Linux adds `menu` with `menu_row` in `mods/hotkeys/linux/`, and the `GameMenu` seam runs that one action.
- `PhoneWindowManager` runs hotkeys on the firmware, `thimsy-padd` on Linux.

## Design
### Actions
- Names are a fixed list in shared code (`NanoGameActions.h`): `save_state`, `load_state`, `slot_next`, `slot_previous`, `pause`, `reset`, `fast_forward`, `slow_motion`, `rewind`, `frame_advance`, `disc_next`, `disc_previous`, `swap_screens`, `screen_layout`, `cheats`, `screenshot`, `mute`, `menu`, `quit` and the less common ones from section 7.3 of the main design.
- Each has a translated label, a kind (once, switch, held) and whether it can lose progress.

### Profiles
Profile format 2. Format 1 is still read, since users can have their own.

```json
"actions": {
  "swap_screens": {
    "drivers": [ { "type": "command", "name": "..." }, { "type": "key", "key": "F9" } ],
    "from_version": "2127"
  }
}
```
- A list of drivers, best first. The platform takes the first it can use.
- `from_version` hides an action on older emulators. An unknown version is treated as supported and marked untested in the report.

### The question
```cpp
struct ActionState { bool available; Need need; std::string reason; int driver; };
std::vector<ActionState> gameActions(const GameId& game);
bool runGameAction(const GameId& game, Action action);
```
- `Need` is none, a step in the emulator, access, or not possible.
- The answer is worked out when the game or the access changes, not when drawing.
- `platform/seams/GameActions.h` replaces `GameMenu`: which driver types exist here, and run one.

| Platform | Drivers |
|---|---|
| Firmware | key press, exit |
| Linux | key press through `thimsy-padd`, exit, menu |
| Launcher, Standard | RetroArch command (AL-19), our own command receiver (AL-22) |
| Launcher, Root | also key press and force close (AL-29) |

### Keys
The firmware's virtual keyboard reports F1 to F12, and several are in use. Added functions use combinations with Ctrl or Alt where the emulator can bind them, or further keys on the virtual keyboard. A key the user has already bound is never replaced; that action then shows as needing a step.

## Files
- `nano/NanoGameActions.*`, `nano/platform/seams/GameActions.h` and implementations
- `mods/hotkeys/**`, its checks and `HOTKEYS.md`
- `linux/src/thimsy-padd` profile reader, firmware hotkey profile reader

## Tests
- Format 1 and 2 give the same result for today's six actions, on all readers.
- For each emulator: available actions with nothing, with commands, with root.
- An action is never offered twice and never offered without a driver.

## Done when
- Today's hotkeys work unchanged on both OS builds from the new list. The firmware part is checked after an AOSP build, when the owner asks for one.
