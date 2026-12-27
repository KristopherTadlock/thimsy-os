# Adversarial review: `tests/unit/test_dolphin.py`

Queue base `373eaef6` (565 lines, 27 tests). At current
`linux-next` tip `3f3bc53d` the file differs only by the
padmerge56 phase-8 comment plus a no-`0004-` assertion in
`test_series_lists_every_patch_once`; every finding below stands
at tip. Review only; no fixes.

Evidence: full read of the file at base, its subjects
(`tools/dolphin/build.sh`, `manifest.py`, `Dockerfile`,
`thimsy.init.gradle`, the three patches and `series`,
`mods/added-apps.txt`, `mods/40-added-apps.sh`, `compose.yaml`'s
dolphin service, `tests/util.py`, `tests/run.sh` quick
discovery). Suite run from a base extract: **27 tests, 26
passed, 1 skipped** (the patch-apply test, below). A combined
mutation run (build.sh always `assembleDebug`, the Sys copy and
its count check deleted, Dockerfile NDK/platform/Java versions
and the cmdline-tools SHA-1 changed) also passed 26/1-skip;
individual shapes below were probe-verified where stated.

Deduped against PR #160: the NanoDolphinWii subject/test
reviews (Wii config sync, a different surface) and the
padmerge56 no-Dolphin-patch decision, which the tip's new
assertion already covers. What follows is this suite's own
presentation gaps.

Verdict: a strong pinning centre — commit/version/build tuple
exact, added-apps line tied field-by-field to build.sh's names,
placeholder guard executed, patch touched-file lists and key
added lines exact, 0003's present-skip logic compiled from the
patch and run, fetch step and source-tarball step executed on
fixtures with exact git-call and tar-listing assertions, CI-wired
through `tests/run.sh` quick discovery. The weaknesses are that
the one test that proves the patches apply never runs where it
gates, build.sh's main flow is substring-pinned, and several
parsers are presented a single hand-written dialect.

## Medium-high

1. **The patch-apply test skips everywhere it gates.** 
   `DolphinPatchesApply` needs `THIMSY_DOLPHIN_SRC`; nothing in
   the tree sets it (only README/TODO document running it by
   hand), so in CI and in `tests/run.sh quick` the series is
   never applied to the pinned commit. A patch whose context
   drifted, whose hunks no longer apply in order, or that
   applies only with fuzz stays green; the text checks
   (touched files, added lines) cannot see it. There is no
   skip floor, so this is indistinguishable from a pass in the
   summary. Either fetch the pinned tree in CI (blobless, as
   build.sh does) or record the apply result as a checked-in
   artifact the suite verifies against the patch hashes.

2. **build.sh's main flow is substring presence, and load-bearing
   steps are deletable green.** Mutation-verified together:
   `task="assemble${VARIANT^}"` → `assembleDebug` (a release
   build would package the debug APK under release names, and
   the versionName check would then fail only at build time on
   the owner's machine), deleting the `cp -r "$SRC/Data/Sys"`
   copy together with its `have_sys` count check (the exact
   missing-fonts failure the comments describe shipping once),
   and Dockerfile changes to `NDK_VERSION`, the
   `platforms/android-37.0` install, the JDK major, and
   `CMDLINE_TOOLS_SHA1` (all shape-only or unasserted:
   `test_image_has_what_build_sh_needs` regexes ARG values as
   `\d+(\.\d+)+` and never ties NDK to Dolphin's
   `ndkVersion`, platform to `compileSdk`, or the SHA-1 to
   anything). Never presented at all: VARIANT validation,
   KEY_PROPERTIES with debug, the submodule skip loop, NDK and
   version mismatch refusals, zipalign/apksigner/testkey flow,
   the Sys check itself. `compose.yaml`'s dolphin service
   (build context, work volume, command) is asserted nowhere —
   only the README command string. Present build.sh's refusals
   by running its head with stubbed git/gradle, and tie the
   Dockerfile numbers to the fixture gradle values the manifest
   test already carries.

3. **The manifest fixture presents the empty cases.** 
   `DolphinManifest` builds a source tree with no submodules
   and a `# none` series, so `submodules` is asserted `{}` and
   `patches` `[]`: manifest.py's submodule-status parsing
   (the `-` uninitialised skip, `+`/`U` prefixes, paths with
   spaces) and patch hashing/source recording are never
   presented, although the manifest's stated purpose is "every
   source revision, patch, tool". `submodules_skipped` is the
   hand-passed argv, untied to build.sh's `SKIP_SUBMODULES`;
   `describe`, `ndk_used`, `cmake_used`, `build_tools_used`
   and `java` are unasserted; `outputs` is presented only with
   the exact prefix (a `dolphin-ab…` output beside
   `DOLPHIN_NAME=dolphin-a` would be hashed in, unpresented).
   Give the fixture one real submodule and one real series
   entry.

## Medium

4. **Two FetchContent parsers, one dialect, and they already
   disagree.** build.sh extracts the name with awk `getline`
   (name must be alone on the next line); manifest.py regexes
   `\(\s*(\w+)`. Probe-verified: a same-line
   `dolphin_fetchcontent_declare(cubeb` is read as `cubeb` by
   the manifest and as the whole `GIT_REPOSITORY…` line by
   build.sh, which then refuses — a formatting change upstream
   breaks the build while the manifest test's fixture shape
   still passes. A second declaration in one CMakeLists is
   silently ignored by both (first match only), so a new
   fetched library would be neither fetched into the source
   tarball nor recorded. The fetch-step git stub always
   succeeds: fetch/checkout/apply failure, a name with
   uppercase (build refuses `^[a-z0-9_]+$`, manifest accepts
   `\w+`), trailing comments after `GIT_TAG`, and a quoted
   repository are unpresented. The CUBEB/MGBA fixtures are
   hand-copied declarations with fake commits, untied to the
   pinned tree's actual files.

5. **Patch text checks see only `+++ b/` lines and added-line
   presence.** `touched()` cannot see deletions
   (`+++ /dev/null`), renames, mode changes or binary files,
   so a patch deleting a Dolphin file passes every touched
   list. Within 0002/0003, guard placement is unasserted:
   `IsRunning` count is 2 and the `State::Save` lines exist,
   but a check placed *after* the save, or in the wrong
   function, stays green; 0003's Present integration is
   substring-only. The Emulation Menu ban regex
   `emulation[ _]?menu` misses the hyphenated spelling and
   any name split across lines, and scans only changed lines.
   Own-patch anonymity checks only the header before `\n---\n`:
   a name/email in the patch body — which the source tarball
   publishes — is unpresented. At base, adding a listed
   `0004-anything.patch` passes everything except the
   source/own checks (the tip's new assertion closes exactly
   this; the general shape — a new patch with no behaviour
   test — remains).

6. **Identity parsing is first-match/last-wins in ways the
   subjects are not.** `var()`/`commit()` take the first
   `NAME=` in build.sh; bash takes the last assignment, so a
   duplicated later `DOLPHIN_VERSION=` is invisible.
   `added_entry()`'s dict is last-wins on duplicate fields
   (matching the bash assoc array, but neither is presented),
   finds the line by `package=… ` substring (a second Dolphin
   line spelled differently is missed), and the sha256/source
   are shape/derivation only — nothing ties them to the
   mirrored APK or tarball. `series()` skips only
   column-0 comments while build.sh's `read` trims leading
   space, so an indented comment parses differently in the
   two readers. THIMSY_BUILD bump discipline is unpinned:
   changing patch content without bumping the build number
   (same file name, different APK) is green wherever the
   edited lines are not substring-pinned.

7. **Parser dialects are single-shape.** Probe-verified
   against manifest.py: an uppercase signer digest yields
   `sha256: None` (regex is `[0-9a-f]+`), a signer with no
   digest line likewise, multiple signers and V3/V4 prefixes
   unpresented; a label containing an apostrophe truncates at
   it; a second `native-code:` line is ignored (first wins).
   The placeholder-guard test extracts the guard by substring
   and presents only `sha256=TO-FILL-AFTER-BUILD`; a
   placeholder left only in `url`/`source` is the same code
   path but unpresented, and the extraction breaks (error,
   not failure) if the guard is reworded. `badging` with
   `sdkVersion` instead of `minSdkVersion` is handled in code
   and unpresented.

8. **The tarball test presents untracked secrets, not tracked
   ones.** It proves an untracked `key.properties`/`.jks`/
   `__pycache__` stay out, but a *tracked* `key.properties`
   or a tracked symlink in `tools/dolphin` pointing at the
   key would be packed by `git ls-files` exactly as designed
   and is unpresented — the guard against that is
   `test_keys_stay_out_of_git`'s `.gitignore` substring list,
   which a `git add -f` bypasses. Determinism flags
   (`--sort=name --mtime=@0 --owner=0`, modes) are unasserted;
   `.FetchContent` inclusion (the reason cubeb/mGBA are
   fetched) is absent from the fixture; exec bits on
   `build.sh` in the tarball are unchecked.

## Medium-low

9. **UnthrottledPresent constants are partly self-oracles and
   the compile has no sanitizers.** `Interval(0) == MIN_INTERVAL`
   and `Interval(tps) == MAX_INTERVAL` assert the constants
   against themselves; MAX 50→40 ms stays green (the 50 ms
   shown case still passes), and MIN is bounded only by the
   17 ms skip case. Backwards host clock, duplicate
   timestamps, interval changing between frames (PAL→NTSC),
   and u64 tick wrap are unpresented; the host compile uses
   `-Wall -Wextra -Werror` but no ASan/UBSan, unlike the
   nano suites. The test also skips silently without a C++
   compiler, as do the manifest (no git) and tarball
   (no git/tar/xz) classes — no skip floor anywhere.

10. **Signing-key refusal is a substring.** 
    `test_refuses_a_key_in_tools_dolphin` asserts the error
    text exists in build.sh; the `realpath` case itself —
    KEY_PROPERTIES as a symlink into `tools/dolphin`, a
    relative path, `storeFile` inside `tools/dolphin` while
    the properties file sits outside (not refused by the
    code, and the tarball packs only tracked files, so the
    exposure is narrower than the comment suggests) — is
    never run. `test_signed_with_the_project_key_by_the_owner`
    strips full-line comments only, so `keys/` in a trailing
    comment or a string would false-positive, and a key path
    spelled without `keys/` is invisible either way.
