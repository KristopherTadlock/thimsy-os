# AL-29: Root helper

- **Stage:** 6, Root
- **Depends on:** [AL-16](16-game-actions.md), [AL-18](18-overlay.md), [AL-24](24-emulator-files.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 3.1
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
On a device that already has root, the launcher can press keys in other apps, close and freeze games, and reach private emulator files, without running the launcher itself as root.

## Design
### Asking
- Nothing asks for root until the user presses **Check for Root Access** or turns on a feature that needs it.
- The launcher never roots a device and never explains how to.

### The helper
- A small native program, started through the device's root manager. It ends when the launcher disconnects.
- It talks over a socket pair handed over at start, so no other app can connect.
- It checks at start that it was started by the launcher's own user id and certificate.

### What it can do
| Request | Checks |
|---|---|
| press a key or combination | keys on a fixed list; only while the expected app is in front |
| freeze, thaw | one package the launcher started, or an emulator in the definitions; never a system app |
| force close | the same |
| read, write, list, rename in an emulator's area | the areas of the definitions; no link may lead out; owner and rights are kept |
| allow an install the user confirmed in the launcher | the file's certificate, again |
| restart, power off, recovery | asked in the launcher first |

- There is no request that runs a command. Unknown requests and sizes over the limit are refused and end the connection.
- Requests and results are written to a log the user can read in Access & Features, without file contents.

### Losing it
- If the launcher dies, the helper thaws what it froze and ends.
- If the helper dies, the launcher goes back to Standard and says so once.
- Frozen games have a limit, after which the helper thaws them if the launcher does not answer.

### Shared with Thimsy OS
`nonroot_nano_plan.md` plans a helper, `thimsy-nanod`, for the firmware. The request format and its checks are one library for both.

## Files
- `android/helper/**`, `libthimsy/helper-protocol/**`
- `nano/platform/android/{RootClient,GamePause,GameActions,EmulatorFiles}.cpp`

## Tests
- Every request with wrong values, links, long input and random data. The decoder is fuzzed.
- Helper and launcher each killed while a game is frozen: the game continues.
- Root refused, taken away, given again.
- A security review by someone who did not write it, before it is merged.

## Done when
- With root, today's hotkey profiles work in every emulator that has them, and all games pause under the Quick Menu.
- Without root, nothing differs from before this pull request.
