# Adversarial review: `tests/unit/test_romseed.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (499 lines, 22 tests). At
linux-next tip `3f3bc53d` the file is 506 lines (+15/−8): the
home-start pin's indentation, and the Flycast/PPSSPP settings-file
resolution moving behind the EmulatorPaths seam (the pins follow it
into `platform/firmware/EmulatorPaths.cpp`). Every finding below
stands at tip unless noted.

Deduped against PR #160: the `NanoRomSeed.cpp` review (hand tables
that must agree, offered-record identity), the
`NanoMenuRomSeed.cpp` review (done-key coverage, records, worker
waits — the glue defects themselves, not re-raised), and the
`NanoRomSeed_test.cpp` review (`Writer::shared` untested, glue never
executed, no case-count floor in the C++ suite). This file is the
string-pin layer those reviews pointed at; what follows is where
the pins themselves do not pin.

Evidence: full read of the subject at base and its tip diff, plus
the helpers it leans on (`tests/util.py` `thimsy_patch`,
`test_nano_units.sources_or_skip`, `test_screen_arrangement.
shipped_text`), the writer table in `NanoRomSeed.cpp`, the
`NanoUriGrant.java` APPS list in the patch, and `nano/Android.bp`,
all as plain text through the relay. Static review only: the local
checkout tripped an execution-risk notice, so nothing was built or
run and the mutation shapes below are by construction from the
cited lines, not observed. Relay resources were green with an
image build running; tiny jobs only.

## Verdict

The centre is honest about what it is: the header says the engine
and writers are host-tested elsewhere and "these are the pins that
the triggers, the grant list, the file paths, the backup rule and
the docs stay as designed." Several pins are exact — the
bulk-import follower's position by regex, the call counts in the
seven named files, the grant-needing set compared both ways
against `NanoUriGrant.APPS`, the firmware readiness expression
verbatim, and `sources_or_skip` failing (not skipping) on this
branch when `nano/` lacks a named file, so in CI the pins really
run against the shipped text.

The weaknesses are the usual ones for this layer, with two
concrete instances: one ban list that never fires because of a
malformed tuple entry, and a grant-list parser that cannot see
two of the eleven writer rows. Around those, presence is counted
where reachability is claimed, the caller census is a hand list,
and every negative pin is one spelling in one file.

## Medium-high

### 1. The Android-only ban in the readiness test never fires: `"/mnt/media_rw\", readSelfMounts"` is one string

`test_readiness_is_the_platforms` (`:118-120`) iterates

```python
for android_only in ("isPrimaryStorageReady", "nanoNetBridgeUp", "/mnt/media_rw\", readSelfMounts",
                     "sys.boot_completed", "ext_storage_ready"):
    self.assertNotIn(android_only, glue)
```

The third entry is a single string, `/mnt/media_rw",
readSelfMounts`, which occurs nowhere, so neither `/mnt/media_rw`
nor `readSelfMounts` is ever banned from the shared glue. And the
glue contains both: at base three `"/mnt/media_rw/"` comparisons
(Flycast home, PPSSPP stick, Dolphin Config link) and
`readSelfMounts()` in the request key; at tip the first two moved
behind the seam but the Dolphin comparison and `readSelfMounts()`
remain. The test's own docstring claims "the shared glue names
none of Android's storage or bridge keys" — for these two it has
never checked, and the Linux half of the same test bans
`media_rw` correctly as its own entry, so the asymmetry is a
typo, not a decision. Whether the remaining two uses are right
on Linux is the glue review's question; this test cannot see
them either way. Fix: split the entry, then decide the two
surviving uses explicitly (seam or named exemption).

### 2. The grant-list parser sees 9 of 11 writer rows: constant-package writers are invisible

`test_every_writer_that_needs_a_grant_is_in_the_grant_list`
(`:202-205`) extracts writer rows with a regex that accepts a
quoted package or `kRetroarchPkg` only. The table at base has
eleven rows; `{kFlycastPkg, false, …}` and `{kPpssppPkg, false,
…}` do not match, which is exactly why the count assertion says
9. Both are `needsGrant=false` today, so the compared set is
correct today — but flipping either to `true`, or adding any new
writer whose package is a named constant (the pattern the two
newest writers follow), changes neither `rows` nor `needs`, and
the test passes with the app missing from `NanoUriGrant.APPS`:
seeded folders it cannot read. The Java side is parsed as a set
of quoted lowercase strings inside the first `APPS = {…};`, so a
duplicate entry collapses, a commented-out package still counts
as granted, and an entry added by `APPS.add(…)` or a constant is
invisible (the equality then fails loudly for the wrong reason,
or passes if the invisible entry is the duplicate). The regex
also discards the `shared`/`uri` booleans it matches — already
filed against the C++ suite, cited not re-raised. Fix: resolve
`k*Pkg` constants from the header (the Flycast/PPSSPP/M64/Yaba
tests already pin their spellings), assert the row count against
the whole table, and parse APPS as a list so duplicates show.

### 3. The trigger census is a hand list of seven files, and "never per frame" is not what is counted

`test_only_those_places_and_never_per_frame` (`:51-66`) counts
`romSeedFollow(` in seven named files. A new caller in any other
translation unit — a settings screen, `platform/linux`, a session
module — is not counted and not seen; the declaration in
`NanoMenu.h` is not in the list either, so the census is "these
files", not "those places". Within the listed files the count
does not prove the title: one of `NanoMenu.cpp`'s two calls could
move into a per-frame tick or paint function and the count, and
the suite, stay green. The companion test pins the home-start
and overlay-return calls as substrings of the whole of
`NanoMenu.cpp` (`:46-49`), not inside the functions that are
supposed to make them, so either call could sit in dead code or
a different handler while the real entry point loses it. The
ES-DE tick pin (before the first `return;` after the scan flag)
and the bulk-import regex are the strong shapes here; the menu
pins are not scoped the same way. Fix: count callers tree-wide
under `nano/` (excluding the definition and declaration), and
scope the menu pins with `function_body` like the others.

### 4. Presence and first-occurrence order stand in for reachability

Almost every pin is `assertIn` on a whole file or a
`function_body`, and the order pins are `assertLess` on first
occurrences (`body.index(...)`). A pinned line inside
`if (false)`, a comment, a string literal, or an early return's
dead tail satisfies them; an order pin is satisfied by the first
mention, which may be a comment above the real code (several
pinned lines have explanatory comments quoting the same names).
`function_body` (`:25-29`) itself is a text parser with the
usual failure shapes: it takes the first occurrence of the
signature (a forward declaration, an overload, or a comment
quoting it wins) and ends at the first `\n}\n` at column 0, so a
function whose closing brace is indented or shares a line makes
the "body" swallow following functions — pins then pass on a
neighbour's text — while a column-0 `}` inside a preprocessor
block ends it early. Nothing checks that the extracted body is
the function named. This is the layer's known trade, but the
docstrings claim behaviour ("only an emulator that is not
running", "the edit goes in only while the file is still as
read", "no work while a game or app is in front") that presence
of the guard's spelling does not establish: inverting the
running check's condition, or moving the still-as-read comparison
after the write, keeps every substring. Fix where it matters:
pin the condition with the call (as the readiness firmware
expression already does verbatim), and make `function_body`
fail when the signature occurs more than once.

### 5. Negative pins are one spelling in one file; the helper next door is unexamined

The "never" claims are substring absences: no `O_CREAT` in
`romSeedFollow`'s body (three tests), no `O_TRUNC` in the glue,
no `curl` after the follower's definition, no `shared_prefs` in
the engine, no `Sega Dreamcast` in engine or glue, no
`ROM_COUNTRY_CODE` in the M64 start, no `onlyIfThere`, no
`st_ino`, no `nano_romseed_granted`. Each is evaded by the
ordinary refactorings this tree does: moving the work into a
helper in another TU (the write path already goes through
`sdCreateAppFile`/`sdWriteAppFile`/`appFileCreate`, whose
creation behaviour these tests pin only by two substrings in
`NanoBiosUtil.cpp`), spelling the flag through a constant or
`creat`/`openat`, downloading through any client not named curl
or from a function defined before the follower (the `curl` check
splits the file at the follower and examines only the tail), or
naming the folder through the alias table the test elsewhere
relies on. `test_the_engine_stays_pure` is the same shape:
`#include <(android|cutils|utils|log)/`, `ALOG`, `fopen(`,
`open(` — `<filesystem>`, `<fstream>`, `getenv`, `system`,
`socket`, and `::open64` all pass, and the M64 library's purity
check covers its header only, not `NanoM64Library.cpp`. These
pins catch a regression that reintroduces the exact old spelling
in the exact old place, which is worth something; they do not
establish the docstrings' "never created", "never downloaded",
"stays pure". Fix: ban at the seam (the Env callbacks the glue
hands the engine are already enumerated in pins — assert the
set), and include the helper TUs the write actually goes
through.

## Medium

- **Named files are tied by string presence, not by return.**
  `test_files_named_are_the_ones_nano_knows` extracts the ARMSX2
  and Azahar preference paths from `NanoAppFiles.h` (first regex
  match; a missing constant is an `AttributeError`, not a test
  failure naming the file) and asserts the quoted strings occur
  in `EmulatorPaths.cpp`, plus Dolphin's path verbatim. A path
  sitting in a comment or an unused table row satisfies it while
  `romSeedSettingsFile` returns something else; the other
  writers' files (SeedlessDS, Yaba, M64, Joey64, RetroArch,
  Flycast, PPSSPP) are pinned as substrings scattered across
  their own tests, never as one table checked against the
  writer list — the agreement the `NanoRomSeed.cpp` review
  flagged as hand-maintained. The positional-boolean row pins
  (`mergeSeedless, nullptr, false, false, true},` and kin) have
  the mirror problem: inserting a field into `Writer` shifts
  what the booleans mean while the substring still matches.
- **`test_android_bp_lists_the_sources_and_the_test_runs` does
  not check that any test runs.** It counts occurrences of three
  source names in `Android.bp` (2/1/2 — comments, a disabled
  module, or both copies in one module all satisfy it) and the
  presence of the `"test/unit/*_test.cpp"` glob, which does not
  show `NanoRomSeed_test.cpp` is in the closure, unexcluded, or
  registered anywhere; nothing ties this file's own suite, or
  `test_nano_units.test_romseed`, into a gate. It also skips
  when `shipped_text` returns None for `Android.bp`, although
  on this branch `nano/Android.bp` is in the tree and the
  `sources_or_skip` path used by every other test would fail
  instead — the one build-shape test has the weakest absence
  behaviour.
- **Docs pins are substring presence.** `romseed-1`…`romseed-7`
  and `romlib52-1`…`5` anywhere in `OWNER_DECISIONS_45.md`
  (a superseded or negated section satisfies them), TODO words
  searched in everything after the first `romseed49`, README
  phrases without their surrounding claim. The Seedless/Yaba
  docs test is better (scoped to the `romseed53-7` section) but
  takes the first such heading and still only presence. These
  catch a deleted decision record, not a reversed one.
- **The Yaba version-code check reads one dialect in one
  directory.** `test_the_build_keeps_the_version_code` lists
  `tools/yabasanshiro2/patches`, asserts `0011-…sh` is among
  the names, and asserts no entry's text contains
  `versionCode`. A subdirectory or binary entry makes `slurp`
  raise instead of failing as a test; a patch setting the code
  through `version_code`, a Gradle property, a manifest edit,
  or a numeric replacement passes; build inputs outside
  `patches/` are unexamined; and `0011`'s own content is never
  checked, so an emptied script passes. The 372 pins in the
  header and BIOS worker are substrings, not tied to the APK
  the build produces.
- **Skip shape and no floor.** Seventeen of the 22 tests go
  through `shipped()` and the Android.bp test skips on absence,
  so in a checkout with neither `nano/` nor an AOSP tree (the
  PAC/Docker shape `sources_or_skip` describes) 18 of 22 skip
  and only the docs and patch-listing tests run — green, with
  no skip floor and no test-count floor anywhere in the file,
  so deleting tests is also green. On linux-next in CI `nano/`
  exists and absence fails, which is the right shape; the file
  never says which shape it requires.

## Cleared

- The bulk-import and ES-DE-tick trigger pins are scoped and
  ordered, not mere presence; the call counts in the seven
  named files are exact, including the three zeroes.
- The grant-needing set is compared exactly in both directions
  against APPS (modulo the parser blind spot in finding 2), and
  Yaba's no-grant row is pinned explicitly.
- The firmware readiness expression is pinned verbatim, and the
  Linux readiness body is checked for the Android names
  correctly (finding 1 is the glue list only).
- `sources_or_skip` on this branch fails on a missing named
  file rather than skipping, so the pins cannot silently stop
  running in CI; the tip diff moves the Flycast/PPSSPP pins
  with the code behind the seam instead of dropping them.

## Gaps

Static review only, plain text through the relay: the suite was
not run at base or tip (local checkout execution-risk notice;
relay tiny jobs only while an image build ran), so pass/skip
counts in each checkout shape are by construction from
`sources_or_skip` and the test list, not observed. Mutation
shapes (dead-branch pins, constant-package writer, new caller
file) are by construction from the cited lines. Whether the two
Android spellings left in the shared glue (finding 1) misbehave
on Linux is the glue review's ground, not re-derived here. Tip
assessed by diff.
