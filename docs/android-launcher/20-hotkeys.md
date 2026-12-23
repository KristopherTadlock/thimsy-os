# AL-20: Hotkeys on ordinary Android

- **Stage:** 4, Over a game
- **Depends on:** [AL-16](16-game-actions.md), [AL-18](18-overlay.md), [AL-19](19-retroarch-commands.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 7.4
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
The universal hotkeys work in the launcher wherever a function can be reached, with the same buttons and rules as in Thimsy OS.

## Design
### Reading buttons
- The Accessibility service filters keys. It must decide at once for each key, on the main thread, so the rules run on a small table and do no file or network work.
- Holding the function button starts a combination. The second button is taken, and the game never sees it, neither its press nor its release.
- A function button pressed and let go alone opens the Quick Menu.
- A plain button without the function button is always passed on unchanged.

### Triggers
L2 and R2 are often analog values, which the key filter does not see. In this order:
1. the pad also sends a key for the trigger
2. Android 14 and newer: ask the service for motion events while the function button is held
3. otherwise an invisible window takes focus while the function button is held

Ways 2 and 3 take the sticks from the game during that time. Setup tries them and says what this device can do. If none works, Fast Forward and Rewind move to other buttons.

### Rules
- The rules come from shared code: `hkcombo`, the defaults, the swap when two hotkeys use one button, and positions instead of printed names. `thimsy-padd`'s `Chords.cpp` and the launcher must pass the same test list.
- Actions come from AL-16. A hotkey with no way to act shows a short message with the reason, once per game.
- Load State acts at once, without a question.
- Holding Back for three seconds returns to the launcher, when Accessibility is on.

### What cannot work
Pressing a key in another app needs root. Without it, emulators other than RetroArch and our own keep the hotkeys the user sets inside them. The Hotkeys page says so by emulator.

## Files
- `android/app/.../overlay/KeyFilter.kt` (passes keys only), `nano/NanoChord*.{h,cpp}` shared rules
- `nano/NanoMenuPS3Menu.cpp`: the Hotkeys page

## Tests
- The shared list of button sequences and results, run against padd's rules and the launcher's.
- No key is lost or doubled in 10,000 random presses with the filter on.
- Delay added to an ordinary button, measured on each device.
- Game closed, screen off or service stopped in the middle of a combination.

## Done when
- Every hotkey works in RetroArch on both stock devices, or the page says which cannot and why.
