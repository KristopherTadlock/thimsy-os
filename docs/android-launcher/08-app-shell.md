# AL-08: The app: home screen, controller and first game

- **Stage:** 1, Proof
- **Depends on:** [AL-02](02-android-build.md), [AL-03](03-feature-switches.md), [AL-04](04-folder-roots.md), [AL-05](05-window-surface.md), [AL-06](06-stay-open.md), [AL-07](07-input-source.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 4, 5, 6
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
An installable APK that can be the home app, shows the ES-DE theme, works with a controller, starts a RetroArch game and comes back. This is the proof stage, and it ends with a decision to go on or stop.

## Design
### Kotlin
| Class | Does |
|---|---|
| `LauncherApp` | sets up the native library and its folders once per process |
| `HomeActivity` | full-screen surface, home role, forwards input, life cycle |
| `NativeBridge` | the only class with native methods |
| `LaunchService` functions | starts an app or game from a launch request |

- `HomeActivity` handles the HOME and LAUNCHER categories, `singleTask`, landscape or portrait as the device is, and does not restart on rotation or keyboard changes.
- Nano runs on its own thread. The main thread never waits for it, except for the short, limited wait when the window goes away (AL-05).
- Pressing Home while already home closes menus and returns to the first screen, as launchers do.

### Bridge
- Kotlin to native: start, surface, size, input records, pause, resume, low memory, launch result.
- Native to Kotlin: launch request, open an Android settings screen, finish.
- Plain strings, numbers and file descriptors. Launch requests are JSON with a version.

### Platform classes in this pull request
Display, Input, Launcher, Settings, Folders, Clock and Volumes with real answers. The rest say "not available" at run time, or are switched off by the feature table (AL-03).

### Launching
- One path only: a RetroArch game with core and content path, starting the installed RetroArch with an explicit component.
- No separate config (D-4). `CONFIGFILE` is left out unless check C1 shows it is needed.
- Failure is reported: app missing, activity refused.

### Never locked out
Settings has **Android Settings** and **Change Home App**, working by touch and controller, from the first build. If Nano fails to start twice in a row, a plain Kotlin screen shows those two entries and an app list.

## Files
- `android/app/**`, `nano/platform/android/**`

## Tests
- Robolectric or JVM tests for the bridge messages and input conversion.
- Android emulator: install, become home, draw a frame, start a stub app that records its intent, return.
- Native crash twice, then the plain screen appears.

## Done when
On the RG Cube in Boot Android and one stock device:
- the theme is shown and usable by controller and touch
- a RetroArch game starts and Home returns to the launcher 50 times without a leak or a restart
- the time from Home to a drawn frame, frame time, memory and battery use while a game runs are written down

## Stop or go on
If the drawing or input work proves much larger than planned, the owner decides here, before anything is merged into `linux-next`.
