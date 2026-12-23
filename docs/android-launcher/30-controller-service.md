# AL-30: Controller changes in every game (root)

- **Stage:** 6, Root
- **Depends on:** [AL-07](07-input-source.md), [AL-29](29-root-helper.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 7, 10
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
With root, ABXY Swap, button remaps, stick options and merged controllers work in all games, as in Thimsy OS.

## Today
On Linux, `thimsy-padd` (about 12,900 lines) takes the real controllers, applies the rules and offers virtual ones. It uses only kernel interfaces, so it does not depend on Thimsy's Linux image for that part. On the firmware `gammapad` does the same work.

## Design
### Port
- The core of `thimsy-padd` (rules, chords, player slots, triggers) becomes a library, used by Linux and by the launcher's helper. Linux's behaviour does not change.
- The helper (AL-29) hosts it as a separate process that is started only when one of these features is on.
- Hotkeys then come from here and not from the Accessibility filter (AL-20). The rules are the same. One of the two is active, never both.

### Taking a controller
1. Make the virtual controller and wait until Android has listed it.
2. Take the real one.
3. If step 2 fails, remove the virtual one.

- Volume and power keys, touch screens and keyboards are never taken.
- The virtual controller has a name and numbers of its own. Some games know pads by these numbers; the choice follows Linux's decision I13 and is checked with real games.
- Vibration is passed on to the real controller.

### If it fails
The kernel gives a controller back when the process that took it ends, in any way. A watchdog ends the process if it stops answering. So the user always has a working controller within about two seconds.

### Rules
- Player slots and merging follow the design in `padmerge56`: the built-in controller is always player 1.
- ABXY Swap is for player 1, by position.
- Settings are the shared ones, so they look and work the same as in Thimsy OS.

### Not on every device
Some devices do not allow virtual controllers even with root, or have a maker's program that also takes the pad. The feature tests itself first and stays unavailable with a reason.

## Files
- `linux/src/thimsy-padd/**`: split into library and program
- `android/helper/padd/**`, `nano/platform/android/{InputPolicy,ExternalPads}.cpp`

## Tests
- padd's existing tests run unchanged against the library.
- Process killed, frozen and starved while a button is held: no stuck button, controller back.
- Controllers added and removed, two of the same kind, Bluetooth, sleep and wake.
- Input delay with and without, on each device.

## Done when
- ABXY Swap and a remap work in RetroArch, Dolphin and an Android game on a rooted test device, and turning them off leaves no trace.

## Depends on
- Player slots, open in pull requests 145 and 162, are merged first.
