# AL-28: Setup over USB from the Thimsy installer

- **Stage:** 5, Emulator setup
- **Depends on:** [AL-15](15-releases.md), [AL-27](27-emulator-install.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 13.5
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
The Thimsy installer on a computer adds the launcher to an ordinary Android device and sets as much as the device allows (D-25).

## Today
- The installer has an app (`installer/app`, Flutter), an engine (`installer/engine`) and a catalog of devices (`installer/catalog/devices`).
- Its journeys unlock, back up and flash devices.
- `android_launcher_plan.md` has a first sketch of this path.

## Design
### A separate path
**Keep my Android and add Thimsy Launcher** is on the first screen beside the paths that install Thimsy OS.
- It has its own step list in the engine, which contains no unlock, boot loader or flash step. A test checks that no such step can be reached from it.
- It works for devices that are not in the catalog, since it needs only USB debugging and Android 11.

### Steps
1. Show how to turn on USB debugging; wait for the device; the user accepts the computer on the device.
2. Read the Android version, processor, maker and model, and installed emulators.
3. Show what will be done. Everything can be unticked.
4. Get the launcher from the release, check hash and certificate, install.
5. Set what was agreed: home app, file access, Accessibility, notifications, brightness.
6. Install chosen emulators by the rules of AL-27.
7. Read every setting back and show a list: done, not possible here, to be done on the device.
8. Remind the user that USB debugging can be turned off.

### Granting access
- Commands are run through adb as fixed argument lists with checked values, never as text joined together.
- Accessibility: the list of enabled services is read first and the launcher's is added. Others are never removed.
- What each maker allows differs. Some block this over USB. The step then moves to the setup on the device (check C16).
- **Undo** in the installer takes back the home app and access, and can remove the launcher. It never touches emulators or saves.

### Hand-over
The installer leaves a small file for the launcher that says which setup pages are done. The launcher checks each itself and does not trust the file for access.

## Files
- `installer/engine/**`, `installer/app/lib/screens/**`, translations
- `installer/docs`, the launcher's setup (AL-11)

## Tests
- The engine against a fake adb: refused, unplugged at each step, two devices connected, old Android, launcher already there with another certificate.
- The test that this path cannot reach a flash step.
- Real devices: both stock devices and the RG Cube in Boot Android.

## Done when
- A new stock device goes from the cable to a working home in one run, with a true list of what is left to do.

## Depends on
- The Installer workflow, which has failed on `linux-next` since 2026-12-22, passes again.
