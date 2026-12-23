# AL-23: Test: pressing an emulator's own menu

- **Stage:** 4, Over a game
- **Depends on:** [AL-16](16-game-actions.md), [AL-18](18-overlay.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 7.5
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
Find out whether the launcher can save a state in Dolphin without root by pressing Dolphin's own menu through Accessibility. The result decides whether the feature exists at all (D-19).

## What is known
- Dolphin's in-game menu has Quick Save, Quick Load, slots, Reset, Change Disc, Screenshot and Exit, from its Android source.
- An Accessibility service with permission to read window content can find such items and press them.
- It is visible, takes time, and depends on Dolphin's layout and language.

## The test
1. Open Dolphin's menu with the Back action.
2. Find the item by its resource id or position in the menu, never by its text, so the language does not matter. If Dolphin gives neither, note it and stop.
3. Press it, then check that the menu has closed.
4. At any surprise, stop and press nothing more.

A saved state is confirmed by a person looking at Dolphin's list of states.

### Limits
- Only the windows of the one package being tested. The permission to read window content is asked for only here, with an explanation, and is not part of the ordinary service.
- Nothing read from the screen is stored or logged.
- A list of what may be pressed: Quick Save and Quick Load. Never Exit, Reset or a settings item.

## Measure
On two devices, with two Dolphin versions and two languages, 50 tries each:

| Measure | Ship only if |
|---|---|
| state saved | 50 of 50 |
| wrong item pressed | never |
| time from choice to done | under 2 seconds |
| game usable afterwards | every time |

## If it passes
- It becomes a driver type, `menu`, last in the list, marked **Experimental** and off until the user turns it on.
- It is tied to the tested versions of the emulator. A new version switches it off until it has been tested.
- Other emulators are tested one by one.

## If it fails
The code is not merged. The result is written down here, and Dolphin's save states need root or Dolphin's own controls.

## Files
- `android/probe/**` for the test; nothing in the launcher until it passes

## Done when
- The table is filled in and the owner has decided.
