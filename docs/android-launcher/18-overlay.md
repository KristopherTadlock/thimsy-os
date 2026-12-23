# AL-18: Quick Menu over a running game

- **Stage:** 4, Over a game
- **Depends on:** [AL-08](08-app-shell.md), [AL-12](12-access-and-system.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 3, 4.5, 6, 7.1
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
The Quick Menu opens over a game on ordinary Android, takes the controller, and gives it back.

## Design
### Service
- `OverlayService`, an Accessibility service in its own process (`:overlay`), running the overlay form of Nano, as Thimsy OS does with `--overlay`.
- It reads window changes (which app is in front) and controller keys. It does not read text or screen content. The menu tapping test (AL-23) would need more, and asks separately.
- Its description in Android's settings says exactly this in plain words.

### Window
- An Accessibility overlay window, full screen, transparent until the first frame is drawn, then shown. This matches the "show after the first frame" rule of the `OverlayLayer` seam.
- While shown it takes focus, so keys, sticks and touch go to the menu. When it closes it gives up focus first, then hides.
- With Display over other apps and no Accessibility, the same window opens from a floating button. That button is off by default, can be moved, and hides in the launcher itself.

### Opening
| Way | Needs |
|---|---|
| Home, then the launcher shows the Quick Menu with Resume | nothing |
| Function button, or a chosen combination | Accessibility |
| Floating button | Display over other apps |

Setup shows which of these work on this device, from check C3. The last working way cannot be switched off.

### Pausing
- RetroArch: pause and resume by command, and only if it was not already paused (AL-19).
- Our own emulators: by command (AL-22). With root: freeze (AL-29).
- Otherwise the menu says **Game Keeps Running**.
- The overlay notes that it paused a game. If it crashes, its restart resumes that game.

### Two processes
- Settings are shared through the file store with its lock and change notices.
- The overlay starts with the service, loads its textures when first shown and drops them after a while hidden.

## Files
- `android/app/.../overlay/**`, `nano/platform/android/{OverlayLayer,OverlayLaunch,GamePause,LaunchWatch}.cpp`

## Tests
- Android emulator with a stub game that logs its input: nothing reaches it while the menu is open, no button stays held after it closes.
- Overlay killed while open: the game is usable at once.
- Service switched off by the user, by an update and by battery saving.
- Memory with both processes on the smallest test device (check C9).

## Done when
- On two stock devices the menu opens over RetroArch and three other emulators and returns input every time in 50 tries.

## Risks
- Some emulators pause or lose sound when they lose focus. That is recorded per emulator in the launch table.
- Android or a maker may restrict Accessibility further. Home always works.
