# AL-01: Device checks app

- **Stage:** 0, Device checks
- **Depends on:** none
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 3, 6, 7, 8, 16
- **Status:** design for review. No code yet; code follows in this pull request after the review.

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
- C3 records button codes only, never text. The service is off unless the check runs.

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
