# Adversarial review: `tests/unit/test_hakux.py`

Review #436. Reviewed at queue base `373eaef6` (403 lines, 25 tests, all
passing in a local extract). The file and its main subjects under
`tools/hakux/` are byte-identical at linux-next tip `128b5ee5c`; the tip
delta in `README.md`/`mods/added-apps.txt` leaves the hakuX lines and the
README's "`thimsy2`, not built or mirrored yet" statement unchanged, so
every finding stands at tip. (`tests/run.sh` and `host-tests.yml` also
changed at tip; the wiring below is the base wiring.) Subjects read:
`tools/hakux/build.sh` (230 lines), `manifest.py`, `keyprops.py`, the
`Dockerfile`, `patches/series`, the hakuX line of `mods/added-apps.txt`,
`mods/hotkeys/hakux.json`. Wiring: `tests/run.sh quick` (unittest discover
over `tests/`) run in CI by `host-tests.yml`; no test-count floor anywhere.
Review only — no fixes. Deduped: the `NanoHakuxSetup_test.cpp` review is
the on-device setup path, not this file; generic `added-apps.txt`
duplicate/sha-format weaknesses are already filed in the data-lint review
and the 47-hakux-folder hook behaviour in the offline-mods review, so
neither is refiled here. Evidence is the baseline run plus line-level
inspection of the parsers and assertions; mutation runs were not done
(see Gaps), so "would pass" below is by construction from the assertion
text, not from an executed mutation.

## Architecture verdict

The fixture half is genuinely strong: the source-tarball step is extracted
from `build.sh` and actually run against a git fixture with an exact
file listing, `manifest.py` and `keyprops.py` are run end to end, and the
density patch's `configChanges` sets are compared exactly. The pin half is
the opposite: `build.sh`, the `Dockerfile`, `.gitignore` and the patch
bodies are checked with first-match regexes and substrings, and those
parsers diverge from bash, Docker and git in exactly the places where a
second, later, or commented-out statement wins. The security-flavoured
claims (key refusal, trap deletion, keys out of git, tarball contents)
rest on those substrings.

## Medium

1. **Pin parsing is first-match; bash is last-assignment-wins.**
   `build_pins()` (`:41-42`), `thimsy_build()` (`:52`) and the `bt=` search
   (`:119`) all use `re.search`, i.e. the first `HAKUX_COMMIT=`,
   `THIMSY_BUILD=`, `DEPS=(...)` or `bt=` in `build.sh`. A second
   assignment inserted after the originals and before their use — the
   natural shape of a careless edit or a merge resolution — changes what
   the build actually fetches and names while every test keeps reading the
   first values and stays green. Nothing asserts each assignment occurs
   exactly once. The same shape recurs in `added_entry()` (`:61`): a
   duplicated field on the hakuX line silently keeps the last value in the
   dict, with no assertion that fields are unique. Fix seam: count
   occurrences of each pinned assignment and require exactly one; reject
   duplicate fields in the added-apps line.

2. **`test_native_deps` cannot see duplicate or escaping dep paths.**
   `build_pins()` builds a dict keyed by path (`:43-46`), so a duplicated
   `DEPS` path silently overwrites the earlier entry before any assertion
   runs, and the fourth field (the revision name the manifest records) is
   discarded as `_name`. The assertions (`:110-114`) check only that the
   repository is an https `.git` URL, the revision is 40 hex, and URLs are
   unique. A path such as `../../something` passes all of them, and
   `build.sh`'s `checkout()` does `rm -rf "$NC_DEPS/$path"` before
   fetching — so the one field that is joined into a recursive delete is
   the one field with no shape check (no `..`, no absolute path, no
   uniqueness, no non-empty name). Fix seam: return the dep list, not a
   dict; assert unique, relative, `..`-free paths and a non-empty name.

3. **The key-handling guards in `HakuxScripts` are substring-only.**
   `test_build_script` (`:343-353`) asserts `set -euo pipefail` and the
   `trap 'rm -f "$SRC/android/key.properties"' EXIT` line exist as text;
   a later `set +e` or a second `trap ... EXIT` / `trap - EXIT` anywhere
   after them defeats both while the assertions stay true.
   `test_refuses_a_key_in_tools_hakux` (`:401-403`) asserts only the
   `echo` prefix of the refusal case: changing the `exit 1` after it to a
   no-op keeps the test green and accepts a key inside the folder the
   source tarball packs. `test_keys_stay_out_of_git` (`:355-358`) checks
   the three `.gitignore` lines exist; a later negation
   (`!key.properties`) overrides them in git and is not looked for. The
   mode of the copied `key.properties` (which holds both passwords) is
   never asserted in `HakuxKeyProperties` either. Fix seam: assert the
   trap/`set` lines are the last of their kind, assert the refusal case
   still exits non-zero (or run that case), scan `.gitignore` for
   negations, and assert the copy's mode.

4. **The tarball fixture only covers untracked secrets in one folder.**
   `test_packs_only_what_git_tracks` (`:371-399`) puts `key.properties`,
   a `.jks` and bytecode untracked in `tools/hakux` and checks the exact
   listing — good as far as it goes. But the step packs whatever git
   tracks in `tools/hakux`, so a force-added `key.properties` or keystore
   (`.gitignore` does not stop `git add -f`, and finding 3 is the only
   guard) would be published, and it packs the whole `hakuX/` and `deps/`
   trees except `.git`/`__pycache__`/`*.pyc`, so a stale
   `hakuX/android/key.properties` left in the checkout would be packed
   too; neither case is in the fixture, and the class docstring's claim
   ("a key, key.properties, .git and bytecode don't [go in]") is broader
   than what is exercised. The determinism flags (`--sort=name`,
   `--mtime=@0`, owner/group/mode) are likewise unasserted: dropping
   `--mtime=@0` keeps the listing identical and the test green. Fix seam:
   add a tracked key file and a stale `android/key.properties` to the
   fixture (and exclude them in the step), and assert the tar flags or
   compare two runs' bytes.

5. **Patch bodies are verified by header and keywords, not content.**
   `test_each_patch_is_the_upstream_commit_it_names` (`:137-146`) checks
   the `From <hash>` line appears in the series source string; the diff
   below it can be edited, extended to other files, or swapped between
   two patches (keeping each `From` line) without any test noticing — so
   "each is one upstream commit, unchanged" (the series header's claim)
   is not what is checked. The thimsy density patch is checked only for
   the two `configChanges` sets and the `super.onConfigurationChanged`
   call prefix (`:176-197`): other added/removed lines, other files, a
   removed SDL-handling line, or code after the `super` call are
   unchecked. `test_no_patch_of_hakux_takes_input` (`:218-225`) is a
   three-token denylist (`dispatchKeyEvent`, `KEYCODE_F[0-9]`,
   `saveStates.(save|load)`) over added lines; `onKeyDown`, `KeyEvent`
   handling or a differently-named state API passes. The GpuDriver check
   (`:249-256`) only rejects a `diff --git` header naming
   `GpuDriverHelper.kt`, so a rename/copy or a patch to its caller is
   invisible, and updating the commit in the mod's comment satisfies the
   "checked against the pinned commit" test without any layout being
   rechecked. `patch_lines()` itself (`:155-164`) ignores `+++ /dev/null`,
   so a deleted file's removed lines are attributed to the previous file,
   and renames, mode changes and binary patches are invisible to it.
   Fix seam: hash each upstream patch body against a recorded value (or
   assert the set of files each patch touches), and make `patch_lines`
   handle deletions/renames or fail on them.

## Low-medium

6. **The manifest test is one happy path, and its output filter is off.**
   `HakuxManifest.test_manifest` (`:303-339`) never sets `HAKUX_NAME`, so
   `manifest.py`'s output filter (`name.startswith("")`) matches every
   `.apk`/`.tar.xz` in the folder: removing the filter from
   `manifest.py`, or including another build's APK in the manifest, keeps
   the test green, and the real invocation's filtering is untested. The
   `native_deps` repository/commit/revision fields, `toolchain`'s
   `ndk_used`/`cmake`/`java`/`build_image`, the `SOURCE_DIR` FEX branch
   (`submodules: None`, commit from the environment) and non-empty
   submodule parsing (the fixture has none, asserting `{}`) are all
   unasserted or unexercised. Fix seam: set `HAKUX_NAME` and include a
   foreign APK in the fixture; assert the full `native_deps` and
   `toolchain` dicts; add a `SOURCE_DIR` run.

7. **The not-built escape has no expiry and no tie to the patch set.**
   `test_added_apps_entry_is_this_build` (`:83-102`) accepts the previous
   build number for as long as the README contains the exact
   "(`thimsy<N>`, not built or mirrored yet)" phrase. Nothing ties
   `THIMSY_BUILD` to the patch series or dep pins, so adding an upstream
   patch or changing a dep revision without bumping `THIMSY_BUILD` (the
   manual rule in `build.sh`'s comment) stays green while the next build
   reuses the `thimsy2` name for different contents — and the README
   phrase can simply never be removed. The file-name version is any
   dotted digits, not tied to the pinned hakuX `versionName`, and the
   release tag in the URL is any path segment. The e2e cross-check is a
   substring of `test_offline_mods.py`, satisfied by a comment. Fix seam:
   record a hash of the patch set + pins beside `THIMSY_BUILD` and require
   a bump when it changes; anchor the e2e check to a non-comment line.

8. **Toolchain agreement is one substring in the Dockerfile.**
   `test_toolchain` (`:116-121`) checks `"build-tools;<version>"` appears
   somewhere in the `Dockerfile` — a comment satisfies it after the
   install line is removed or changed. The NDK version
   (`ARG NDK_VERSION=29.0.14206865`), the `platforms;android-36` package
   and the JDK are not tied to anything: changing the Dockerfile's NDK
   away from what the pinned hakuX `build.gradle.kts` names (which
   `manifest.py` records as `ndk`) passes every test here. Fix seam:
   anchor to the `sdkmanager --install` line and assert the NDK/platform
   values against recorded expectations.

9. **`keyprops.rewrite` is tested only in the format it already handles.**
   The cases (`:261-298`) cover `key=value`, spaces around `=`, absolute
   and empty values, and comments. Java properties syntax that Gradle
   also accepts — `storeFile: path`, whitespace separators, escaped
   spaces or `\uXXXX` in the path, a quoted value — is either missed
   (relative path left relative, so Gradle looks in the wrong place) or
   rewritten into a path Gradle reads differently; duplicate `storeFile`
   lines are all rewritten with no check of which one Gradle honours,
   and a Windows-style `keys\release.jks` or `C:\...` value is treated as
   a relative POSIX path. `main()`'s behaviour when the destination
   folder is missing or source and destination are the same file is
   untested. Impact is a failed or mis-signed build rather than a leak,
   hence low-medium. Fix seam: add separator/escape/duplicate cases, or
   reject non-`=` forms loudly in `keyprops.py`.

10. **Skip gates shrink the suite silently; there is no count floor.**
    `HakuxManifest` skips without git (`:301`) and `HakuxSourceTarball`
    skips without git/xz/tar (`:361`) — including
    `test_refuses_a_key_in_tools_hakux`, a pure substring check that needs
    none of them. Neither `tests/run.sh` nor `host-tests.yml` floors the
    test count, so a runner image losing `xz` turns two tests (one of
    them the key-refusal guard) into a green `OK (skipped=2)`. CI has the
    tools today; the point is nothing would notice losing them. Fix seam:
    move the substring test out of the skipped class and floor the count
    (or fail on skips) in CI.

## Low

11. **Hotkey/docs checks are exact for the known keys and open elsewhere.**
    `HakuxHotkeys` (`:200-234`) asserts the six known actions exactly,
    which is the right shape, but extra actions in `hakux.json`, and its
    `id`/`packages`/`note`, are unchecked, so a new action offering
    save/load under a new name would pass. The docs check takes the first
    `| hakuX` row of `HOTKEYS.md` and one forbidden phrase in the README.
    Similarly `test_driver_zips_are_the_shipped_ones` (`:238-247`) checks
    zip names appear in `added-apps.txt` with `dest=GPU Drivers`, but not
    that the entries' hashes/URLs are the ones the mods expect (the
    offline-mods review covers the hook side of this).

12. **`load()` and the series parser have sharp edges that fail loud.**
    `load()` (`:22-31`) toggles the process-global
    `sys.dont_write_bytecode` and never registers the module in
    `sys.modules`; fine for `keyprops`, brittle if a second helper with
    dataclasses or relative imports is loaded the same way. `series()`
    (`:66-73`) and `build_pins()` raise bare `ValueError`/`AttributeError`
    on a malformed line rather than naming the file — a failure, but an
    opaque one. Neither is a correctness hole today.

## Gaps

No mutation runs were executed for this review: findings are from the
baseline run (25/25 at base) and inspection of the assertions and
subjects, so each "would pass" is argued from the assertion text rather
than demonstrated. No Docker build, no device run, and no check of the
mirrored release contents (the sha256/url values themselves are only
format-checked here; see the data-lint review). The tip delta in
`tests/run.sh`/`host-tests.yml` was not re-read line by line; the wiring
claims are the base wiring, and the file/subject identity at tip is what
carries the findings forward. The local extract is removed after landing.
