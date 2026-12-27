# Adversarial review: `linux/tests/test_theme.py`

Date: 2026-12-27 · Review #496 · Review only, no fixes
Reviewed at queue base `373eaef6` (359 lines, blob `ff34f85a…`).
Unchanged at linux-next tip `0d1b6b608` (same blob, re-verified
2026-12-27), so every finding stands at tip. Subjects
`scripts/colorful_theme.sh`, `mods/nano-theme.props`,
`mods/50-nano.sh`, `assets.list`, `thimsy-data.mk` and `S01props`
are also unchanged base..tip; `linux/build.sh` and
`linux/tools/assets_allowlist.py` changed (card `--dev`,
`BUILD_EPOCH`, gammapad/multitap archives; `NOT_ASSETS` tuple)
without touching any string or behaviour this file pins.
Queue pick: entries above it are patches, docs and data (the
later phase), so this was the next code/build entry.

Evidence: full read of the file; subjects `colorful_theme.sh`
(190 lines), `assets_allowlist.py` header/`decide` contract,
`mods/nano-theme.props`, the theme/props parts of `mods/50-nano.sh`
and `linux/build.sh`, `thimsy-data.mk`, `S01props`,
`mods/console-pictures/` (images/metadata/LICENSE/
`theme-colours.json`), `linux/tests/run.sh`, and prop consumers
(`NanoMenuEsdeMenu.cpp`, `libthimsy` 91-byte cap). Probe-verified
in the VM on an exact-base `git archive` extract (the file plus
its subjects): all 11 tests pass unmutated (14 s), and each
mutation quoted below was run against the full file.
Deduped: the assets-allowlist review already filed
`install`'s missing-source success, exact-case denial, and
`keep-sha256` needing its paired deny line; the test-packages
review filed the unexercised exact-hash branch (this file now
exercises it, `:338-349`); the ES-DE theme-download test review
(#487) is the in-Nano downloader, not this build-time script.
None is re-filed. The ledger's pre-existing `E36` row for this
file is a scan tag, not a prior review.

## Verdict

The right test in shape: one shared script and one settings list
for Android and Linux (OA-1), exercised end-to-end on a fixture
cache with the repository's real console pictures, then through
the committed `assets.list`, plus cross-checks that both builds
consume the same lines. The keep-sha256 Quake pin is exact.
The weaknesses are that almost every assertion is a subset or a
substring: the suite proves the wanted files are present and the
named strings occur in the right order, but not that nothing
else ships, that the pinned downloads are ever verified, or
that the lines it finds are the lines that execute. Four
independent mutations below each pass all 11 tests.

## Medium

1. **No exact manifest: extra files ship green.** `test_build…`
   (`:161-200`) asserts named fonts absent/present, pictures
   byte-equal, colours applied, README prefix — never the exact
   output tree; `test_the_prepared_theme_passes_assets_list`
   then asserts `dest == tree(out)`, i.e. whatever the script
   emitted is by construction what should install, and
   `assets.list` keeps `**/*`. Probe: patching the script to
   also copy `BarlowSemiCondensed-SemiBold.ttf` (in the cache
   for `50-nano.sh`, deliberately not in the theme; only
   `-Medium` is asserted absent, `:174`) and to write
   `_inc/fonts/ExtraCommercial.ttf`, and deleting the Urbanist
   copyright line from the README heredoc, passes all 11 tests
   (installed count 82 → 84, left out 0). This is the
   licence-relevant direction — the script exists to keep
   commercial/redistribution-barred material out — and a theme
   pin bump adding a file, or a script edit copying one more
   cache file, is exactly what an exact expected-tree (names,
   and hashes for the non-picture files) would catch. The
   hand-maintained fixture (`theme_files`, `:96-112`) compounds
   it: a new file in the real pinned archive never enters the
   fixture, so even the subset assertions never see it.

2. **Build-order pins are first-occurrence substring indices.**
   `test_linux_build_prepares_the_theme_before_the_filter`
   (`:312-327`) compares `build.index(…)` positions; likewise
   `test_android_writes_the_same_lines` (`:295-310`) and the
   S01/mk checks are `assertIn`/regex over source text. Probe:
   commenting out both the `rm -f "$themes/slate-es-de.zip"`
   line and the `bash "$theme_sh" prepare …` line in
   `linux/build.sh` passes all 11 tests — the strings are
   still present, in order, and nothing prepares the theme or
   removes Slate. The same holds for a prepare moved into a
   dead branch or a function that is never called, and
   conversely a harmless refactor (a variable for the theme
   path, a helper function) breaks the test while changing
   nothing. These pins are the only guard for "prepare before
   filter" and "Slate removed before filter" (see Low 3), so
   they need to observe execution (a stubbed dry-run of the
   relevant `build.sh` section, marker files) or at least
   exclude comments and require the lines at top level.

3. **`fetch` — the download/checksum gate — is never exercised.**
   `write_cache` (`:115-128`) fabricates exactly what fetch
   would leave, with stand-in contents; the only fetch
   assertions are arity (`run_script("fetch")` → 2, `:259`) and
   that `50-nano.sh` mentions `colorful_theme_fetch` (`:298`).
   `colorful_theme_download`'s contract — existing cache file
   only checked, `.partial` then rename, checksum mismatch
   deletes the cached file and exits 1, every pin in
   `BARLOW_FILES`/URLs actually consulted — has no test, and
   neither does `prepare` (fetch+build, the mode `build.sh`
   actually runs). A typo'd pin, a dropped `sha256sum -c`, or a
   cache filename drift between fetch and build
   (`Urbanist-fonts-1.330.zip` is hardcoded in both script and
   fixture, `:71`/`:123`, so the fixture follows the script's
   assumption, not the real archive's layout) ships unverified
   theme/font bytes under a green suite. A fake `curl` on PATH
   (or a `file://` seam) makes this testable offline.

4. **Duplicate and shadowed settings pass.** `test_theme_settings`
   (`:280-287`) collapses the props file through `dict(…)`, so
   duplicate keys are invisible. Probe: appending
   `persist.gammaos.nano.nav_sounds=1` then `…=0` to
   `nano-theme.props` passes all 11 tests, while Android's
   `grep '^persist\.'` writes both lines into `build.prop` and
   Linux seeds from the same file — which value wins is then
   reader-dependent and differs by platform, the opposite of
   OA-1's one-list guarantee. The Android-side guard has the
   mirror hole: `assertNotRegex(mod, r"(?m)^%s=" % key)`
   (`:301-302`) only forbids a key at column 0. Probe: adding
   an indented ` persist.gammaos.nano.nav_sounds=1` line after
   the grep in `50-nano.sh` (inside the heredoc that writes
   `build.prop`) passes all 11 tests. Assert the props lines
   as an exact ordered list with no duplicates, and search the
   mod for the key anywhere, not anchored.

## Low-medium

5. **The script tests skip green, on a hardcoded bash hunt.**
   `CAN_RUN` (`:48-71`) requires Git-for-Windows bash at one of
   two `C:\Program Files\Git\…` paths (a per-user/scoop/portable
   Git install is invisible) plus `unzip`, probed by a
   subprocess at import time with a 60 s timeout. Where that
   fails, the four `ColorfulThemeScript` tests — the entire
   build/refusal/assets coverage — skip and the suite is green:
   probe with `PATH=/nonexistent` gives `OK (skipped=4)` in
   0.2 s, indistinguishable in exit code from the real 14 s
   run. `linux/tests/run.sh` does not assert a skip budget, so
   a CI/host change that loses bash or unzip silently drops
   this file's core. Either fail when the repo is present but
   the tools are not (the docstring already treats them as
   required), or record/assert the expected skip count.

## Low

1. **Refusal residue is masked by the test's own cleanup.**
   A failed build leaves a partial OUT (probe: bad `theme.xml`
   → rc 1 with 17 files left in OUT; a retry then refuses
   "already exists"), so recovery is manual deletion.
   `test_refusals` (`:232-254`) `rmtree`s cache/OUT between
   cases and never asserts what a refusal leaves behind, so
   neither the residue nor the blocked retry is pinned — for
   `build.sh`/`50-nano.sh` a transient failure poisons the
   next run until a human cleans the export folder. The
   unpack sibling (`$src.unpack`) is likewise only asserted
   gone on success (`:200`).

2. **`HAVE_REPO` does not cover what the tests read.** It checks
   script, pictures and mod (`:45`), but `SharedWithAndroid`
   also reads `nano-theme.props`, `linux/build.sh`,
   `thimsy-data.mk`, `S01props` and `assets.list`, and
   `assets_allowlist` is imported unconditionally at `:38`
   before any skip. Probe: deleting the props file and
   `assets.list` from the extract gives 1 failure + 3 errors,
   not skips — a partial export (the situation the skip exists
   for) fails noisily and misleadingly, and a missing
   `linux/tools/` breaks collection of the whole file.

3. **The Slate half of the assets test proves the opposite of
   its comment.** After adding `slate-es-de.zip` and the three
   denied originals (`:217-230`), it asserts the report lines
   for the originals and that Slate is *not* "left out" — and
   never asserts the dest tree. In the unmutated run dest2
   installs 82 files, same as dest: Slate **is** installed by
   `install`, as designed, because only `build.sh`'s `rm`
   (Medium 2's substring) keeps it out of a real export.
   Gilroy/Akrobat absence in dest2 is also unasserted (only
   their report lines; Quake's absence is asserted). Assert
   the exact dest2 tree so the intended set is explicit.

4. **Fixture-oracle and thin spots.** The colours loop
   (`:188-194`) iterates `theme-colours.json` itself, so
   emptying/renaming a system makes it vacuous (no explicit
   quake/moonlight assertion; only nes-unchanged is pinned);
   no XML is ever parsed, so a substitution producing invalid
   XML passes substring checks; README assertions stop at the
   prefix and licence filename (`:196-198`), not the font
   attribution lines (Medium 1's probe); `tree()` (`:131-132`)
   is blind to empty directories and follows symlinks, so a
   dropped empty dir or a symlinked picture passes;
   `test_glob_with_any_folders` (`:351-355`) tests
   `assets_allowlist.glob_regex` from the theme file with five
   cases (no `*`-crossing, dot-escaping, or leading `**/`) and
   invites confusion with the different `glob_regex` in
   `tools/nano-tree`; usage coverage (`:256-260`) omits
   `prepare` arity and extra args to `fetch`/`build`/`name`;
   `run_script` (`:148-151`) inherits the whole environment,
   decodes with the locale encoding (`universal_newlines`, no
   `encoding=` — a non-ASCII path in stderr on Windows can
   raise instead of failing cleanly), and its 300 s timeout
   kills bash but not unzip/python grandchildren, whose
   leftovers the `ignore_errors` cleanup then hides;
   `script_var` (`:74-77`) and the guard extraction
   (`re.search(…).group(1)`, `:304`, no assert) turn a
   reformatted subject into `AssertionError`/`AttributeError`
   noise rather than a named failure.

## Refactor sketch

Keep the shape; change the oracles. (a) Assert the exact
prepared-tree manifest (names for all, hashes for fonts/
licences/README) and the exact dest/dest2 trees. (b) Test
`fetch`/`prepare` offline with a fake `curl`: pin consulted,
mismatch deletes cache, `.partial` never renamed on failure,
second fetch re-checks without downloading. (c) Replace
substring order pins with an executed trace (stubbed
`build.sh` section / marker files) and the props `dict` with
an exact ordered, duplicate-free line list; search the mod
unanchored. (d) Make missing bash/unzip a failure when the
repo is present (or assert the skip count in `run.sh`), widen
`HAVE_REPO` to every file read, and move the glob test beside
the other `assets_allowlist` tests. None of this needs the
network or the real theme archive.
