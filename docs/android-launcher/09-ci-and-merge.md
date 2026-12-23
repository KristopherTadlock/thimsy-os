# AL-09: Checks on every change, and the merge into linux-next

- **Stage:** 2, Into linux-next
- **Depends on:** [AL-08](08-app-shell.md)
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 11 (R11), 12
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
Every Nano change also builds and tests the launcher. After this, the work moves from `android-launcher` into `linux-next`.

## Design
### Workflow
`.github/workflows/android-launcher.yml`, beside the existing Host tests, which take about an hour:

| Job | Runs | Contents |
|---|---|---|
| Build | each pull request that touches `nano/`, `libthimsy/`, `mods/`, `android/` or `installer/catalog/` | native library, APK, unit tests, lint |
| Features | same | the feature table is complete and generated files are current |
| Android emulator | nightly and by hand | home role, launch, return, upgrade from the last release |

- A build cache keeps the usual time low. Target under 15 minutes, to be measured.
- Actions are pinned by commit. The token is read-only. No signing key and no scraper credentials in any of these jobs.

### Contract tests
One set of tests, run against the host, Linux and launcher platforms:
- a surface can be lost and restored
- a launch starts, fails and returns
- a setting is kept after a restart
- input held when focus is lost is released
- a run-time capability that is unavailable gives a reason

### Merge
1. Merge the current `linux-next` into `android-launcher` and pass all checks.
2. One pull request from `android-launcher` to `linux-next`, reviewed by part.
3. Later pull requests in this series are retargeted to `linux-next`.
4. `docs/linux/PARITY.md` gains a Launcher column.

## Files
- `.github/workflows/android-launcher.yml`
- `tests/contract/**`
- `docs/linux/PARITY.md`, `README.md`

## Tests
- Each check is proved by a deliberate failure on a scratch branch: a feature without an entry, a missing implementation, a new shell command in shared code.

## Done when
- A change to a shared menu shows its launcher build result on the pull request.
- Host tests pass on `linux-next` after the merge.
- The firmware's patch is unchanged except for the shared refactors, which wait for an AOSP build and smoke test when the owner asks for one.

## Risks
- The Installer workflow is failing on `linux-next` since 2026-12-22. It should be fixed before this merge, so a new failure can be seen.
