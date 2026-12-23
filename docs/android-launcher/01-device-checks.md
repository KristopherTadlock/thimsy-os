# AL-01: Device checks app

- **Stage:** 0, Device checks
- **Depends on:** none
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 3, 6, 7, 8, 16
- **Status:** code in this pull request; waiting for the runs on real devices.

## Goal
Answer the questions that could change the design, on real devices, before Nano code depends on them. A small Kotlin app with no Nano in it.

## Design
- Gradle project `android/probe`, package `org.thimsy.launcher.probe`, minimum Android 11 (API 30). Never published as a release.
- One screen with one row per check: **Not run**, **Pass**, **Fail**, **Skipped**, with a short note. Usable by touch and by controller.
- **Export Report** writes a text file with the device model, Android version, emulator versions and results. It holds no account names, serial numbers, file names of games or network names.

| Check | What the app does | Result recorded |
|---|---|---|
| C1 RetroArch | finds the installed package; launches a game the user picks, with and without a `CONFIGFILE`; sends `VERSION`, `GET_STATUS`, `PAUSE_TOGGLE`, `SAVE_STATE`, `SET_SHADER` over UDP to 127.0.0.1:55355 | which config was used (the user reads it in RetroArch), whether each command was answered or acted on |
| C2 Permissions | opens the Accessibility and Display over other apps screens | whether Android first asked for **Allow restricted settings**, by install method |
| C3 Buttons | Accessibility service with key filtering; logs key codes, scan codes and motion events for ten seconds | every button seen, the function button, L2 and R2 as keys or axes |
| C4 Launching | starts a game in each installed emulator with the intent Thimsy OS uses | started, refused, or opened without the game |
| C5 Overlay | an Accessibility window over a running game that takes the controller, then gives it back | input went to the window only, and returned to the game; whether the emulator paused itself |
| C6 Dolphin | asks for Dolphin's folder, writes and reads a test file of its own, deletes it | works, still works after a restart and after a Dolphin update |

### Rules for the checks
- C1 and C4 use a game the user chooses. No game is included.
- Save state checks warn first: a state in the current slot is overwritten.
- C6 touches only a new file with a name of its own. It never edits a Dolphin setting.
- C3 records button codes only, never text. The user switches the service on in Android's settings; outside C3 and C5 it records nothing, takes no key and passes every button on.
- `PAUSE_TOGGLE` is a switch, so it is sent a second time only after RetroArch reports the change.
- RetroArch's answers name the running game. The app keeps only playing, paused or no game.

### How to run it
1. Open the pull request's **Android launcher** run on GitHub and download **thimsy-device-checks**. Unzip it on the device and open the APK. For C2, also install it once with `adb install`, since Android treats the two ways differently.
2. Each build is signed with a test key of its own, so uninstall the old one before a newer one. Results are lost with it: export the report first.
3. Run **C2** first: C3 and C5 need its Accessibility switch.
4. For C1, turn on **Settings > Network > Network Commands** in RetroArch, and off again afterwards. While it is on, other devices on the same network can control RetroArch too.
5. **Export Report**, and keep the file as `docs/android-launcher/results/<device>.md`.
6. Uninstall the app, which also removes its permissions.

### Not covered
- ScummVM and Vita3K start a game by an id from their own list, not by a file, so C4 leaves them out. AL-10 handles them.
- On Android 11 to 13 an Accessibility service gets no stick or analog trigger values. C3 says so in the report, and C5 records what a window over the game gets.

## Files
- `android/settings.gradle.kts`, `android/gradle/`, `android/probe/**`
- `.github/workflows/android-launcher.yml`: builds a debug APK and keeps it as a workflow artifact. Actions pinned by commit, as `installer.yml` checks.
- `docs/android-launcher/results/<device>.md`: one result page per device

## Tests
- Unit tests for the command sender (against a local fake that answers as RetroArch does), the report text, and the rule that nothing personal is in it.
- The rest is the device run itself.

## Done when
- The report exists for the RG Cube in Boot Android and two stock devices from different makers.
- Each result is copied into section 16 of the main design, and each failed check has its fallback chosen.

## Open
- The two stock devices and their Android versions are still to be named.
