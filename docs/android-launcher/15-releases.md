# AL-15: Signing, releases and updates

- **Stage:** 3, First usable launcher
- **Depends on:** [AL-09](09-ci-and-merge.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 13
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
The owner can publish a signed launcher, and users can update it safely.

## Design
### Identity
- Package `org.thimsy.launcher`, name **Thimsy Launcher**. Test builds use `org.thimsy.launcher.test`, so both can be installed.
- One release key, made once, kept outside git with a second copy in another place. Without it no installed launcher can be updated.
- The owner registers the package and key with Google's developer verification before the first public release (D-21). The exact steps must be read on Google's own pages; what we have so far is from press reports.

### Building a release
`scripts/release-launcher.py`, run by the owner's machine or container, never by a pull request job:
1. Check that the commit is on `linux-next` (later `main`) and its checks passed.
2. Build with the scraper credentials, sign, and verify the signature.
3. Check the APK: package, version, no debug flag, allowed permissions, asset list, licences.
4. Write a SHA-256 file and an update description.
5. Create a **draft** GitHub release with the APK and the exact source. The owner publishes it.

### Version
- The same version as the OS release from the same commit (D-14). Android's version code grows with each build.
- An urgent fix for the launcher alone adds a patch number and no features.
- The release notes list new features by platform from the feature table.

### Updating on the device
- **Launcher Update** in Settings, using the Updater seam and today's update screens.
- It checks when the user asks, and once a day if the user turned that on.
- Download, compare the hash and signing certificate with the installed app, then hand it to Android. A prompt from Android is normal.
- Never during a scrape, a file move or a game.
- Two channels: Stable and Preview. Preview is chosen by the user.
- Before the first start of a new version the settings file is copied. Android does not install an older version over a newer one, so a fix is always a newer version.

## Files
- `scripts/release-launcher.py`, `android/app/build.gradle.kts`
- `nano/platform/android/Updater.cpp`, `android/app/.../UpdateInstaller.kt`

## Tests
- Wrong hash, wrong certificate, cut-off download and full storage are all refused, with the installed app unharmed.
- Upgrade from the last release keeps settings, library, home role and access.
- The release script stops when the key, the clean checkout or a check is missing.

## Done when
- A test release is updated to a newer one on both stock devices.
