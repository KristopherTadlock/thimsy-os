# AL-27: Installing emulators from the launcher

- **Stage:** 5, Emulator setup
- **Depends on:** [AL-10](10-emulator-launch.md), [AL-25](25-settings-undo.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 8.2
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
The user ticks the emulators they want, and the launcher downloads and installs them safely.

## Design
### The list
- `mods/emulators/*.json` gains `install`: source, package, expected signing certificate, licence, and the file name rule for the right processor.
- Sources are the project's own releases, or our releases for SeedlessDS, Joey64 and YabaSanshiro 2. No other mirrors.
- An emulator that is not allowed to be fetched this way, or is sold only in a store, opens its official page instead.
- Emulators are not part of the APK.

### Steps
1. Show what will be installed, from where, how large, and under which licence.
2. Download to the app's cache, with progress and continue after a break.
3. Check the package name, the signing certificate and, for our own releases, the hash.
4. Hand it to Android's installer. Android asks for each one. With root the question can be avoided, if the user has allowed that.
5. Mark it **New** and offer its setup (AL-25).

### Already installed
| Found | Action |
|---|---|
| same certificate, older | offer the update |
| same certificate, newer or equal | nothing |
| another certificate | use it as it is; never remove it or its data |

### Updates
- Only for emulators the launcher installed, and only when the user asks or has turned on the check.
- A new version whose settings have not been tested still installs and starts, and setting changes wait (AL-25).
- Every version offered was tested, or is marked as untested.

### Certificates
A certificate is entered in the list after comparing at least two official releases of that project. A changed certificate stops the install with an explanation.

## Files
- `mods/emulators/*.json` and its schema
- `nano/NanoEmuInstall.*`, `android/app/.../PackageInstall.kt`
- `NOTICE` and the licence texts for what we host

## Tests
- Wrong package, wrong certificate, wrong processor, cut-off file, full storage, user says no.
- The app is closed by Android during a download or an install.
- A weekly job, by hand or scheduled, that checks that each source still has a matching file. It changes nothing by itself.

## Done when
- On a new stock device, setup installs RetroArch and two other emulators and starts a game in each.

## Open
- The licence of each project must be read before we offer it, and again before we host a copy.
