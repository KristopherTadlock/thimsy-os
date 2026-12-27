# Adversarial review: `tests/e2e/test_cache_mods.py` (371 lines, 10 tests)

Date: 2026-12-22 · Review #475 · Review only, no fixes
Reviewed at queue base `373eaef6`. The file is byte-identical at current
linux-next tip `0d1b6b608` (empty diff; tip moved from `37b9da6ac` since
#474), so every finding stands at tip. No existing report or commit for
this file on the review branch (absence-checked).

Dedupe: `test_offline_mods.py` (#160) already filed the shared classes —
no count/skip floor, mods never run in build composition, self-oracle
fixtures, substring pins, manifest blind to ownership/xattrs, shim logs
accumulating across subtests. Those are cited as instances below, not
re-derived. `scripts/bundled_roms.py` and `test_data_lint.py` reports
cover the ROM downloader and the added-apps data lint; this file's
assertions about their outputs are the new surface.

Run evidence (exact base extract under `~/workspace/projects/`, since
removed): `THIMSY_TEST_MODE=slow python3 -m unittest
tests.e2e.test_cache_mods` → **10 tests, OK, skipped=10** in 0.08 s
(no `THIMSY_TEST_CACHE` here). With `THIMSY_TEST_CACHE` pointed at an
empty directory, `test_48_panvk_skips_the_12_base` **passes** — it needs
no cache at all (finding 1). The other nine were not run: no real build
cache, AOSP tree, or Android toolchain on this VM. That gap is itself
finding 1's point, but it means assertion-strength claims below are by
reading, except where stated.

Paths: `T=` this file, `M=` `tests/e2e/modrun.py`, `U=` `tests/util.py`,
`S=` `tests/fixtures/systree.py`.

## Verdict

Where it runs, this is the only end-to-end evidence that the download
mods (10, 15, 30, 40, 45/46 with real payloads, 48, 50, 57) work
against real cached artifacts: real APKs hash-pinned, the real MaliSX2
zip accepted by both 45 mods, PanVK's driver `.so` hash and zip
alignment checked, second runs manifest-compared for 45/46/48. The
problem is reach and oracle: the suite is opt-in three times over
(slow mode, a real cache, per-folder seeds, plus AOSP/tool gates), so
in CI and in `build.sh`'s quick run it verifies nothing, and when it
does run its inputs are whatever an unpinned cache and AOSP tree happen
to contain. Several tests then assert far less than their mod does —
`test_50_nano` most of all.

## High

1. **The whole file is green while running nothing, including the one
   test that needs no cache.** The class is `@util.slow` (`T:22`), so
   quick mode skips it; `scripts/build.sh` runs only
   `tests/run.sh quick`, and no CI workflow runs `slow`/`all` or sets
   `THIMSY_TEST_CACHE` (grep of `.github/`, `scripts/`, `tests/`).
   In slow mode, `setUp` skips every test unless `THIMSY_TEST_CACHE`
   is a directory (`T:26-27`), and `seed()` skips again per missing
   folder (`T:46-47`) — so a partial cache silently drops whole tests
   (e.g. no `scummvm` folder skips the 40+45+46 test entirely, 40
   included). `test_50_nano` and `test_48_panvk` add tool and
   `ANDROID_JAR`/AOSP-tree skips on top (`T:214-218`, `T:251-255`).
   There is no count floor, skip budget, or fail-if-cache-set-but-
   incomplete anywhere: deleting the file's registration is green.
   The sharpest instance is proven above:
   `test_48_panvk_skips_the_12_base` exists to show a 1.2 build needs
   none of PanVK's tools or downloads (`T:290-291`), passes against an
   empty cache directory, yet is gated by the class-level cache check
   and so never runs in CI either. The 57 skip path (non-Nano base /
   no audio folder, `mods/57-boot-sound.sh`) and the 50 skip path
   (non-Nano base) are likewise cache-free and untested anywhere
   (no other test runs mods 10/15/30/40/48/50/57 at all).

2. **The oracle is an unpinned cache (and, for 50, an unpinned AOSP
   tree) that must agree with hardcoded pins and with the fixture.**
   `seed()` copies whole folders from the developer's real
   `work/cache` (`T:42-48`); nothing records which cache, from which
   build, at which pins. Assertions mix three sources that drift
   independently: hardcoded versions/hashes (Aurora 4.8.4, Brave
   1.99.55 + sha256, Fulguris 2.1.2 at `T:75-81`; ScummVM 2026.3.0;
   PanVK `.so` sha256 `T:266-267`; boot-sound sha256 `T:179-180`;
   RetroArch versionCode `T:336-338`), repo-derived expectations
   (`added-apps.txt` loop `T:93-98`, lock-derived core list
   `T:328-331`), and the hand-built systree fixture whose APK names
   `setUp` must match exactly or `os.remove` raises (`T:36-37`:
   `ARMSX2-2.9.2.apk`, `dolphin-master-2609-197.apk`, plus the
   Aurora/Firefox lines it fabricates). Updating a mod pin therefore
   requires the cache, the test, and possibly the fixture to move in
   lockstep, and a failure cannot distinguish "mod broke" from
   "cache is from last month's build" — the likely response is to
   re-run a real build and move on, which is how a real regression
   gets waved through. Worse in the other direction: a stale cache
   file that is merely *present* suppresses the download in every mod
   (`[[ -f "$cached" ]] || curl …`), so where the test asserts only
   presence or an apps.list line (finding 4), yesterday's artifact
   passes as today's. The mods' own sha256 checks catch this for
   10/15/40/46/48 downloads; they do not cover 30's ROM/media cache
   contents beyond `bundled_roms.py`'s per-file checks, 50's theme/
   fonts/keystore, or anything already installed into the tree.

## Medium-high

3. **Composition is hand-staged, never the build's sequence** (instance
   of the offline-mods composition finding, sharper here because these
   mods share `apps.list`). `scripts/build.sh` runs `mods/*.sh` in
   glob order on one tree and one cache: 10 → 15 → 30 → 40 → 45 →
   46 → 48 → 50 → 57 among others. Here each test starts from a
   fabricated tree (`setUp` rewrites `apps.list` to "the base as
   40-added-apps.sh finds it", `T:29-41` — a hand-maintained claim
   about what 05/10/15/27/37 left behind) and runs at most a chosen
   chain (15→16, 40→45→46). Untested interactions: 15's Brave/Fulguris
   replacement followed by 40's additions and 50's android-games
   exclusion list built from the resulting `apps.list`; 10 replacing
   PPSSPP/Flycast lines that 40/50 later read; 30 and 46 both writing
   ScummVM state (30's ROM pack `.scummvm` file vs 46's ini) in build
   order; cache folders shared across mods in one build. A mod that
   corrupts an anchor or duplicates a line another mod relies on
   passes here. `assertIn` line checks (finding 4) would not catch
   the duplication anyway.

4. **Several tests assert much less than their mod installs.**
   - `test_50_nano` (`T:213-247`) vs 175-line `50-nano.sh`: asserts
     two build.prop lines, theme folder name, `nano_systems.json`
     *exists*, tiles line. Unasserted: `AndroidGames.apk` installed
     at all, the `android-games-exclude.txt` content (the fabricated
     `apps.list` in `T:224-231` exists precisely to feed it — its
     output is never read), Barlow font replacement and
     `Barlow-OFL.txt`, theme contents/modes/labels, the
     `nano_systems.json` content and its setup step, and most of the
     appended property block. A 50 that installed an empty theme, no
     APK, and an empty exclude list passes.
   - `test_15_update_apps`: only Brave's file is hash-checked;
     Aurora 4.8.4 and Fulguris 2.1.2 are asserted as `apps.list`
     lines only — their APK files' existence is never checked
     (`T:75-78`). No second run (15 on its own output), no
     mode/label checks.
   - `test_40_45_46_added_apps`: the `added-apps.txt` loop checks
     apk-kind lines and file existence only (`T:93-98`) — no hash
     (the mod verifies one; the test could pin it), no name field
     (`|package|file||` matches any name, including a duplicate or
     empty one), no duplicate-line check, and the two `file`-kind
     entries are covered only by the MaliSX2 setup-step regex; the
     Mesa-PanVK zip's installation and its `/sdcard/GPU Drivers`
     step are unasserted.
   - `test_30_bundled_roms`: presence only for `add`/`local` entries
     (loop at `T:200-202`); `upstream`,
     `folder`, and `tree` entries (2/1/2 of them in
     `bundled-roms.txt`) are never asserted retained, no content/hash/
     mode for any ROM, scrape index checked only as non-empty
     (`index["items"]` truthy), setup hook by substring.
   - `test_57_boot_sound` is one hash (`T:176-180`): no mode, label,
     second run, or skip-base case (finding 1).
   - `test_10_emulators_from_the_lock`: core list is derived from the
     same lock the mod consumes (self-oracle: a lock row dropped by
     mistake drops from both sides; the `[:-4]` suffix surgery at
     `T:329` also silently assumes every `.so.zip` row maps to a
     `.so`), PPSSPP asserted as a substring of `apps.list` only,
     Flycast's fate unasserted, no second run.

5. **Failure paths are nearly absent for the download machinery
   itself.** The one failure test is `test_10_core_not_as_locked`
   (missing core → curl attempt → refuse; `ALLOW_BUNDLED_CORES=1`
   keeps bundled). Untested everywhere: corrupt cache file (sha256
   mismatch → mod deletes it from the cache and refuses — the
   destructive-to-cache path, exercised on the copy), truncated/
   `.partial` leftovers, `TO-FILL-AFTER-BUILD` refusal in 40,
   `PENDING` sha refusal in 10, wrong-version cache file present
   under the expected name. `37-esde.sh` is the sixth curl-using mod
   and has no cache test at all; its download success path remains
   unexercised (offline suite covers only the no-`ESDE_APK` skip and
   a failing curl). Given finding 2, the corrupt/stale-cache cases
   are the ones a developer will actually hit.

## Medium

6. **`seed()` copies more than the test needs, including key
   material, and its safety claim rests on copy semantics.**
   Whole-folder `cp -r --reflink=auto` (`T:48`) copies the entire
   `nano` folder for `test_50_nano`, including
   `android-games.keystore` (the signing key 50 passes to
   `build_android_games.sh`) into the test tmp dir, though no
   assertion reads a signature. It also copies every stale file in
   each folder (finding 2) and is unbounded in size/time — the
   300 s `run_mod` timeout (`M:run_mod`) does not cover seeding.
   The "never writes to the real one" header claim holds for
   reflink copies (copy-on-write), and symlinks in the cache are
   copied as symlinks (verified in the extract), so a cache entry
   that is a symlink to outside the cache is read through by the
   mod; the mods' delete-on-mismatch removes the link, not the
   target, but `install_system_file` would install the target's
   contents under the pinned name where no sha check intervenes
   (30/50 paths). Low likelihood, but the header states the
   guarantee absolutely.

7. **Dead and misleading gates.** `test_46_scummvm_12` checks
   `util.have_userns()` and skips the sandbox half at `T:150-151`,
   but `ModCase.setUp` already skips the whole test without user
   namespaces — the check can never fire, and a reader is misled
   about which half is optional. Similarly `test_10_*` skip if
   `retroarch-cores.lock` is absent (`T:308-309`, `T:350-351`):
   the lock is a repo file, so its absence is a breakage that
   should fail, not skip. Environment hygiene: `run_mod` passes the
   developer's full environment minus `CLEAN_ENV` (`M:CLEAN_ENV`),
   which does not include `ANDROID_JAR`, `AOSP`, or
   `THIMSY_TEST_CACHE`; 48/50 set `ANDROID_JAR` explicitly, but
   every other mod inherits whatever the shell had.

8. **Architecture: six copies of fetch-and-verify, six cache layouts,
   and the test enshrines each.** 10, 15, 37, 40, 46, 48 each inline
   the `[[ -f ]] || curl -o .partial && mv` + `sha256sum -c` +
   delete-on-mismatch pattern with divergent cache keying
   (`apps/<sha256>`, `updated-apps/<file>`, `emulators/buildbot/…`,
   per-mod folders), while 57 already shows the shared-seam shape
   (`scripts/boot_sound.sh`, used by the Linux build too). There is
   no shared fetch helper in `scripts/modlib.sh` for the others, so
   a fix to partial-download or mismatch handling must be made six
   times, and this file's `seed()` folder names hardcode each mod's
   private layout — the test would need editing for a layout change
   that is not a behaviour change, and cannot express "the cache is
   complete for this build" as one check (finding 1's partial-cache
   skips are the symptom).

## Medium-low / low

- `shim_calls("curl") == []` is asserted in most tests but the log
  accumulates across runs within a test (offline-mods finding);
  `test_10_core_not_as_locked` asserts curl was called after the
  refusal and never re-checks after the `ALLOW_BUNDLED_CORES=1`
  run, so a second-run download attempt would pass unnoticed
  (it would fail via the shim, but as an opaque mod failure).
- Second-run coverage is uneven: 45/46/48 manifest-compared, 40
  refuses, 50 refuses; 10, 15, 30, 57 have no second run, though a
  resumed build re-runs every mod.
- `test_46_scummvm_12`'s sandbox half is genuinely good (fresh vs
  rerun, ini preserved) but, per finding 7, its optionality is
  illusory; and it runs only when the `scummvm` cache folder exists.
- Hardcoded fixture names in `setUp` (Aurora 4.6.2, fenix-148.0b9)
  duplicate `systree` knowledge; a fixture bump breaks every test
  in `setUp` rather than the one assertion that cares.

## Checked and cleared

Real-artifact pins where present (Brave, PanVK `.so` + zip alignment
+ modes + SELinux label calls, boot sound); 45-armsx2 → 45-dolphin →
45-replace ordering and hook renaming against the real MaliSX2 zip;
46 on both bases including the 1.2 sandbox fresh/rerun matrix; 40's
refusal on second run and 50's refuse-before-change manifest check;
10's missing-core refusal and `ALLOW_BUNDLED_CORES` warning path;
DraStic removal set in 15 (files, directory, props, apps line);
curl-shim absence assertions in 15/40/46/48/10/30.

## Refactors, in leverage order

1. Split the cache-free cases (48-on-1.2, 57/50 skip paths) out of
   the `@slow`/cache gate so they run in quick/CI; add a
   fail-if-`THIMSY_TEST_CACHE`-set-but-incomplete mode and a
   test-count floor, so "slow with cache" is a checkable state
   rather than a hope.
2. Pin the cache: a manifest (folder → file → sha256) recorded with
   the build, verified by `seed()`, so cache/repo drift fails as
   "cache stale" distinctly from "mod broke"; seed only the files
   each mod uses (no keystore).
3. One composition test: run 10→15→30→40→45→46→48→50→57 in glob
   order on one tree and seeded cache, assert the cumulative
   `apps.list` exactly (no duplicates), then run the sequence again.
4. Assert what 50 installs (APK, exclude list, fonts, theme,
   systems json content) and close the presence-only gaps in
   15/40/30; derive 10's expected cores independently of the lock
   or pin the count.
5. Extract the fetch/verify pattern into `modlib.sh` (57's
   `boot_sound.sh` as the model) with one cache layout, and add
   corrupt-cache and `.partial`-leftover cases against it once,
   instead of per mod.

## Gaps

Static review plus the two runs quoted in the header (all-skip, and
48-on-1.2 against an empty cache). No real build cache, AOSP tree,
Android toolchain, GammaOS base, or device was available, so the
nine cache tests were not executed and assertion-strength claims are
by reading. Whether any developer habitually runs `slow` with a
current cache was not verifiable from the repo; the claim is only
that nothing in CI or `build.sh` does. Dedupe by prior report text.
