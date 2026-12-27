# Adversarial review: `nano/test/unit/NanoLaunch_test.cpp`

Queue base `373eaef6` (952 lines, 42 tests). At current `linux-next`
`b9d9665c` the file grows +12/−2 (NDS template copy updated, one
`resumableCore` test added) and the subject gains that helper; none of the
findings below is fixed. PR #164 (`af0ddc04`, DraStic-wrapper removal) does
not touch the file. Review only; no fixes.

Evidence: full read of the test, `NanoLaunch.h/.cpp`, the Python harness
(`tests/unit/test_nano_units.py` `test_launch`), CI workflow, and sibling
suites. Standalone ASan+UBSan build of the base closure (test +
`NanoLaunch.cpp` + `NanoJson.cpp` + firmware `StorageNames.cpp`, repo gtest
shim, `NANO_DAIJISHOU_DIR` at the base catalogue): **42/42 passed**. Ten
subject mutations rebuilt and run; six stayed green (below). Host probes
verified the empty-value, unknown-placeholder, CRLF-header, extra-field,
package-name and SAF-fallback behaviours. Deduped against the
`launch_test.cpp` review (session launch state machine — different subject,
nothing re-raised), `NanoLaunchDisk_test` (diskSpelling/volumePrefixLength)
and `NanoAppLaunch_test` (plainApp*/migrateYaba2Intent), which cover the
exports this file never calls.

Verdict: a genuinely strong security suite where it looks — frozen
old-builder equivalence over 710 catalogue templates, shell argv round-trips
through a real `/bin/sh`, hostile-name injection cases, quoted-token
(MAME4droid) span rules, recents escaping. Its false confidence is
structural: the whole suite is skipped in CI, the catalogue it claims to
cover is silently filtered, and several safety checks are deletable green.

## Medium-high

1. **The suite never runs in CI, and the harness would barely notice if it
   shrank.** `test_launch` skips unless an AOSP tree with
   `ps3xmb/daijishou` exists at `util.AOSP`; no CI job provides one
   (`host-tests.yml` runs `tests/run.sh quick/nano/linux/cxx/scenarios` on a
   plain checkout), so all 42 tests — the only coverage of intent building,
   shell quoting, SAF URIs, recents and launch IDs — are absent from every
   CI run. Even where it does run, the harness name-pins only 3 of 42 tests
   (`SafSubfoldersAndVolumes`, `BundledTemplatesFound`,
   `ScummvmTemplatePassesTheId`) and asserts no count, unlike sibling
   harnesses that pin `\d+ tests, 0 failed`; deleting or filtering the
   other 39 stays green. The in-file floor is likewise weak:
   `BundledTemplatesFound` requires only >400 templates against 714 today,
   and `HomeSystemListPath` asserts `n > 0`.

2. **"Every bundled template" is a silently filtered subset, and the
   built-ins are hand copies.** `bundledTemplates()` (`:212-248`) drops,
   without counting or failing: unparseable JSON files, files without a
   `playerList` array, non-object players, empty `amStartArguments`, and
   every template using `{file.content}` or containing `"`. At base that is
   42 of 752 catalogue players excluded — all MAME4droid quoted templates
   and all ScummVM ID templates — covered only by one hand-written MAME
   template (`:808-813`) and one ScummVM lookup, not by their real
   catalogue variants (different `-d` systems, rompath tails, debug
   builds). A catalogue edit that breaks JSON parsing or empties a
   template also just shrinks the set. The four `kXmbSystemDefs` templates
   (`:214-219`) are literal copies with no tie to `NanoMenuXmb.cpp`; the
   tip commit had to hand-update the NDS copy, proving drift is possible
   and undetectable — production can change a built-in and equivalence
   keeps passing against the stale copy. The equivalence loops themselves
   use two ordinary ROM paths (`Game.chd`, one card path); no template is
   ever run against a hostile or even space-bearing name except the
   hand-written MAME/RA cases, so a template whose placeholder sits where
   a space breaks it (e.g. inside an unquoted extra) is invisible.

3. **Safety checks deletable green (mutation-verified, 42/42 each).**
   Removing NUL from `tokenSafe` (no test presents a NUL in a launch value
   or `joinAmArgs` value — the only NUL case is `launchFileId`'s charset);
   removing `O_NOFOLLOW` from `readLaunchFileId` (symlink-to-valid-ID never
   presented, though FIFO/directory/missing are); removing the 255-byte
   class cap in `isValidComponent` (package cap is tested at 256, class
   never); removing `urlEncode` of the SAF volume id (all volume ids in
   tests are plain `1234-ABCD`/`primary`); and making unknown placeholders
   an error in `buildLaunchIntent` (probe: `{file.foo}` currently passes
   through literally into the token, untested either way — a typo'd
   catalogue placeholder ships as a literal argument). `joinAmArgs` flags
   are likewise never validated or presented hostile: probe-verified
   `{"-es;id", {"k","v"}}` joins to `-es;id 'k' 'v'` in shell form, the
   flag emitted bare; callers pass literals today, but the API's contract
   ("fixed option flags") is unpinned.

4. **Empty and malformed values that are not `{file.content}` are
   unpresented.** Probe: empty `fileUri`/`filePath` build successfully
   into empty tokens (`-d '' -e P ''`), the exact "-d swallows the next
   option" failure the empty-content check exists to prevent, one
   placeholder over. Custom `fileMime` is never set (only the default is
   asserted, via a self-oracle in `oldHomeIntent`), so a tabbed mime or a
   mime with spaces is untested. Recents parsing of its own v2 format is
   round-trip only: extra fields beyond seven are silently truncated
   (probe), short lines, unknown escapes (`\x` → `x`), trailing backslash,
   empty-`romPath` skipping, `max=0`, and a CRLF header are all
   unpresented — probe: `#nano-recent v2\r\n` is not recognised as v2 and
   parses as a legacy record whose romPath is the header line itself.
   Legacy CRLF field retention is likewise unpinned.

## Medium

- **Validators pin a sample, not the grammar.** `isValidPackageName`
  accepts `..`, `.a`, `a.` (probe) and digit-led names; whether that is
  intended (header says only the charset/length) is unrecorded, and
  `isValidComponent` never presents a second slash in the class beyond
  `a.b/C/D`, an over-long package part, or `$`-led class. `isValidRepoName`
  never presents `-`, `-x` or `a..b`. Boundary lengths are tested for
  package (256) and repo (64/65) but not component class or launch ID
  with surrounding whitespace at the cap.
- **Path respelling boundaries are one-sided.** `internalRawPath` gets
  good boundary cases (`/sdcard2`, `emulated/01`); `appVisiblePath`,
  `storagePath` and `safTree` do not (`/data/media/0` with no trailing
  slash or file, `/mnt/media_rw` bare, `/storage/` bare, trailing-slash
  ROM path giving an empty filename, empty path — probe:
  `safContentUri("","")` returns a tree URI with an empty document name).
  `fallbackRomDir` is only ever `""`, `"psx"` or `"n64"`; probe:
  `"../evil"` is encoded into the tree root as `ROMs%2F..%2Fevil`,
  untested. `safTree` itself (vs `safContentUri`) is never called.
- **Quoted-token coverage is MAME-shaped only.** `{file.uri}`,
  `{file.mime}` and `{file.content}` inside a span, multiple spans with
  placeholders, a span value that is exactly `-`, and `storagedir` of a
  root-level file (`parentDir` → `/`) are unpresented; the dash/empty/
  quote refusals are pinned only for `file.path`/`storagepath`. The
  `mame4droidSplit` oracle is a hand copy of upstream's splitter with no
  tie to the shipped app version.
- **Oracles that can drift.** The frozen old builders (`oldSafUri`,
  `oldHomeIntent`, …) are hand copies whose fidelity to the pre-refactor
  code is asserted nowhere; `normalizeWs` duplicates the catalog's.
  `HomeRecentsPath`/`OverlayPath` print same/fixed counts without
  asserting them — `fixed` could fall to zero unnoticed. `shellArgv`
  ignores `pclose` status, so a shell syntax error and an empty argv are
  distinguished only by the comparison failing.
- **`readLaunchFileId` edges:** permission-denied, ID straddling the 4 KB
  read cap, first line over 64 chars inside a small file, and a file that
  shrinks between `fstat` and `read` are unpresented; the big-file case
  pins only that trailing junk after a valid first line is ignored.

## Cleared

- Equivalence is exact (tab-joined and shell-argv forms) for the 710
  templates it does load, across home/recents/overlay paths, including the
  reserved-character URI change being pinned byte-for-byte.
- Injection cases are real: space/`-n` in names stay one token, dash-led
  Mupen values are quoted in shell form and exact in tab form, tab/newline
  refusal is scoped to placeholders actually used, placeholder text inside
  a file name is not re-expanded.
- Quoted-token malformed-template matrix (unclosed, trailing text, span
  placement, double/leading/trailing spaces, tab separator, empty) is
  thorough, with stale-token clearing asserted.
- Recents round-trip covers newline/tab/backslash/CR/header-lookalike
  fields and the legacy blank-line bug; launch-ID charset, BOM, FIFO and
  directory refusals are pinned.
- Exports not called here (`diskSpelling`, `volumePrefixLength`,
  `plainApp*`, `migrateYaba2Intent`) are covered by sibling suites that
  do run without an AOSP tree.

## Refactors, in leverage order

1. Run the suite in CI: point `NANO_DAIJISHOU_DIR` at the in-repo
   catalogue (it is in the tree at base) and fail, not skip, when it is
   missing; name-pin or count-pin all 42 tests in the harness.
2. Make `bundledTemplates()` account for every catalogue player: count
   loaded vs dropped by reason and assert the drop set, so quoted/content
   templates are either equivalence-tested or explicitly listed; read the
   `kXmbSystemDefs` templates from production instead of copying them.
3. Present the deletable checks: NUL in launch/join values, symlinked
   launch-ID file, over-long component class, non-plain volume id,
   unknown-placeholder policy (decide and pin), hostile `joinAmArgs` flag.
4. Decide and pin empty `fileUri`/`filePath` and v2-recents malformed-line
   policy (extra/short fields, CRLF header, unknown escapes).

## Gaps

No Android/device run; SAF/provider behaviour, `am` parsing and
MAME4droid's real splitter are taken from comments and the copied oracle.
CI skip conclusion is from the workflow and harness text, not a live CI
log. Tip delta is from diff stat/content, not a re-run at tip.
