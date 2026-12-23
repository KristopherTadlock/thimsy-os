# AL-14: All themes in the app

- **Stage:** 3, First usable launcher
- **Depends on:** [AL-08](08-app-shell.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 8, 10
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
The launcher has every theme that Thimsy OS has: ES-DE, XMB and DSi, looking the same.

## Decision
All themes are in the first release, with their current icons, fonts and sounds (D-15).

## Design
### Packing
- Assets are generated at build time from the same folders as the OS image, with `nano_tree.py export-assets`. Nothing is copied by hand into the app.
- Each theme's files stay in their own folder, so one can be changed without a code change.
- Only files the launcher uses are packed. Boot animation files are left out, since the launcher has no boot screen.
- Assets are used directly from the APK where the code reads whole files. Fonts and themes that need a real path are unpacked once per version, checked, and then swapped in.
- User-installed ES-DE themes are read from the library folder and downloaded as today.

### Fitting any screen
- Layouts are tested at 4:3, 3:2, 16:9, 20:9, 1:1 and portrait.
- Cut-outs and rounded corners: content stays inside Android's safe area, backgrounds reach the edge.
- Text size follows Nano's own setting.

### Sound and video
- Menu sounds and music play through Android's audio, and stop for calls and for other apps as Android expects.
- Preview videos use Android's media decoder, one at a time.
- Nothing plays or decodes when the launcher is not in front, except music the user started.

### Differences
| Item | Launcher |
|---|---|
| Status icons | what an app may read |
| Boot screen, sleep screen | not present |
| Second screen of the DSi theme | later |

## Files
- `android/app/build.gradle.kts` (asset task), `nano/platform/android/{Assets,Audio}.cpp`
- the media back end for Android

## Tests
- Pictures of the main screens of each theme at each size, compared with stored ones.
- Every asset in the APK is on a list with its source, taken from `ASSETS.md`. An unknown file fails the build.
- Unpacking stopped halfway, then started again.
- Frame time for each theme on the slowest test device.

## Done when
- Each theme is fully usable by controller and touch on both stock test devices.
