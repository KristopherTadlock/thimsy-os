# AL-22: Commands and settings for our own emulators

- **Stage:** 4, Over a game
- **Depends on:** [AL-16](16-game-actions.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 8.4
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
SeedlessDS, Joey64 and YabaSanshiro 2 take commands and settings from the launcher, so DS, N64 and Saturn have game functions without root (D-22).

## Design
### One small interface, version 1
A bound service in each emulator, `org.thimsy.emulator.CONTROL`:

| Call | Meaning |
|---|---|
| `describe` | interface version, app version, actions it has, settings it accepts |
| `status` | no game, running, paused, menu open; content name; switches such as fast forward |
| `run` | one action by its name from AL-16; answers done, refused or failed, with a reason |
| `pause`, `resume` | with an owner, so a pause made by the player stays |
| `readSettings`, `applySettings` | a list of keys and values; applied together or not at all |

- Save State answers after the file is written, so the launcher can say **State saved**.
- If the launcher goes away while it holds a pause, the emulator resumes.

### Who may call
- The emulator checks the caller's signing certificate against a fixed list: Thimsy's release and test certificates. A shared Android permission alone is not enough, since the apps are signed with different keys.
- The launcher checks the emulator's certificate in the same way.
- No call takes a file path, a command line or code.

### Settings
- Only settings on the emulator's own list. Each value is checked.
- The user's settings are kept by default (D-5). The launcher shows what would change and asks.
- `readSettings` is also the backup.

### In each project
| Project | Actions beyond save, load and fast forward |
|---|---|
| SeedlessDS | swap screens, layouts, microphone noise, rapid fire, show or hide buttons |
| Joey64 | pause, frame advance, reset, slots, volume, mute, shaders, GameShark button, screenshot, statistics, menu |
| YabaSanshiro 2 | those its build offers today; pause and reset are to be looked at |

Each project gets its own pull request in its own repository, with its owner's rules. This pull request holds the interface text, a shared test client and the launcher's side. The emulators' existing hotkeys do not change.

### Thimsy OS
The firmware and Linux keep key presses at first. Moving them to this interface is possible later and is not part of this work.

## Files
- `docs/android-launcher/emulator-control-v1.md`: the exact interface
- `android/control/**`: a small library with no dependencies, usable by the three projects
- `nano/platform/android/GameActions.cpp`

## Tests
- The test client runs the same list of calls against each emulator.
- A call from an app with another certificate is refused.
- Unknown action, no game, a call during loading or closing, two calls at once.
- Settings: one bad value changes nothing.

## Done when
- On a stock device without root, each action works from the Quick Menu in all three.
- An older copy without the interface still starts games.

## Open
- YabaSanshiro 2's signing key must be kept safely and stay the same from its first public release, or users cannot update. Joey64's repository is not changed without its own go-ahead.
