# Adversarial review: `nano/test/unit/NanoProvisionFile_test.cpp`

Date: 2026-12-27 · Review #497 · Review only, no fixes
Reviewed at queue base `373eaef6` (358 lines, blob `e35ffb9a…`,
15 tests). Linux-next tip re-verified 2026-12-27 at `e52c8c716`
(moved from `0d1b6b608`): the file grows by 213 lines to 571
(blob `d19ca413…`), all additions — eight `onceIfDefault`/player
tests and three XML-prefs tests (multi-line string, empty
`<map />`, `.bak` wait). No base test or helper changed, so every
finding below stands at tip; the three new XML tests are exactly
the regression tests the `NanoProvisionFile.cpp` review asked
for, which is the pattern the rest of this file lacks.

Evidence: full read of the file, `NanoProvisionFile.h` (the
contract: six formats, five modes, `RuleState`, the locked API),
`nano_test_fs.h`/`nano_test_util.h` (`TempDir`/`makeTempDir`),
`NanoOwnedFiles.h` (`fileRecord`), `nano/build/sources.txt`
(`[test-unit]` registration), and the shipped-rule fixture
`tests/fixtures/nano_hotkeys/provision_test.cpp`. Probe-verified
on the VM: the exact-base test compiled with the exact-base
`NanoProvisionFile.cpp`/`NanoJson.cpp`/`NanoOwnedFiles.cpp`,
the libthimsy gtest stand-in and a stub `utils/Log.h`,
ASan+UBSan — 15/15 pass. Two mutants were then run against the
unmodified suite (findings 1–2).

Deduped against PR #160: the `NanoProvisionFile.cpp` review
already filed the production bugs (duplicate keys/sections,
line-based XML, changed-meanwhile identity, success-when-unusable,
app-folder string guard, fall-through rule validation, `requires`
true-forever, NUL truncation, Flycast gaps, unbounded lock,
predictable temp name). None is re-raised here as production;
where this file's job was to catch one and does not — or pins it
as expected — that is the finding. The m64-provision test review
covered that fixture's own helpers, not these.

## Verdict

A readable, well-named suite whose best tests (once-then-user's-
pick-stays, no-record-no-write, failed-write-restores, link left
alone, inode-stable no-op) pin real contracts in the caller's
language. But two of its headline guarantees are not tested at
all — deleting the flock, and deleting the settled-rule shortcut,
each leave all 15 tests green — one test enshrines a filed bug as
the expected output, and the helpers systematically turn "could
not tell" into "empty", so several negative assertions can pass
for the wrong reason. Around that: whole formats/modes and the
entire safety surface of the header (hard links, modes/owners,
changed-meanwhile, app-folder guard) have no direct test here,
mitigated only partly by the shipped-rule fixture.

## Medium

1. **`LockedRunsEachRuleUnderTheLock` proves no lock is held
   (mutant-verified).** It runs two rules, then checks the lock
   can be taken afterwards (`:113-128`). Replacing
   `flock(lock, LOCK_EX)` with `if (false)` in
   `provisionFileLocked` — lock file created, never locked —
   passes all 15 tests. Nothing here contends: no second holder,
   no check that the lock spans both rules rather than being
   taken and dropped per rule, no empty-rules case. The one
   property the API exists for (never write while another run
   writes) is the one property unobserved. Fix: hold the flock
   in the test, run `provisionFileLocked` on a thread, assert
   bounded-not-done and file unchanged, release, join, assert
   applied. (The unbounded block that makes this awkward is
   already filed against the production file.)

2. **`SettledRuleIsDoneWithoutItsRequirement` cannot distinguish
   settled from not-yet (mutant-verified).** After the key is
   recorded, the test deletes the `requires` file and expects
   true with the user's value kept (`:210-235`). But
   requires-not-met returns exactly true-and-nothing-done, so
   deleting the settled shortcut (`onceSettled` early return)
   also passes all 15. The expensive half of the contract —
   "does not even read its requires file", at every launch, on
   shared storage — is unproven, and a regression that re-reads
   (or re-forces when the requirement later reappears) ships
   green. Fix: make the two paths diverge observably, e.g.
   after settling, restore the requirement and replace the
   target with a symlink: only the shortcut returns true
   without touching it.

3. **The unknown-format test pins the filed bug as expected
   output.** `LockedSaysWhenARuleWasNotApplied` expects
   `"[a]\n[b]\nk = 2\n"` (`:100-106`): the `toml` rule, refused
   for its format, has already created the file and written its
   `[a]` template header before the format check. The
   production review filed "unknown format is only refused
   after mkdir/template side effects"; this expectation is what
   will make the fix look like a test failure, and it teaches
   the next reader that a refused rule writing half its template
   is the contract. It still stands at tip (`validRule` guards
   profile rules with a `file` key, not this entry point). The
   test should expect only `[b]` once validation moves first,
   and say so in a comment now.

4. **Helpers collapse "unknown" into "empty", so negative
   assertions pass for wrong reasons.**
   - `onceKeys` (`:147-151`) returns `{}` for no record, a
     record under a different owner, an unreadable/corrupt
     sidecar, and a record with no keys alike. Every
     `EXPECT_TRUE(onceKeys(...).empty())` (settled-not-yet,
     failed-write-restores, and at tip the player tests) is
     satisfied by a sidecar the code just corrupted.
   - `slurp` (`:27-32`) returns `""` for missing, unreadable
     and empty alike; `spit` (`:34-37`) never checks the stream,
     so a failed fixture write surfaces as a subject failure —
     or, where the subject creates the file, as a pass.
   - `rule()` (`:134-138`) `EXPECT_TRUE`s the parse and returns
     the value regardless, so a typo'd rule JSON cascades into
     misleading provision failures instead of stopping.
   - `TempDir` is never checked: `makeTempDir` returns `""` on
     `mkdtemp` failure and `dir / "x.ini"` is then `"/x.ini"` —
     every test in the file would write at the filesystem root
     (as root on device) rather than fail. One
     `ASSERT_FALSE(dir.path().empty())` in a fixture, or in
     `TempDir` itself, closes it for all `[test-unit]` files.
   - `blockWrites` (`:154`) hard-codes the production temp
     name `.nanohotkeys`. That one fails loudly if the name
     changes (the write succeeds, `EXPECT_FALSE` fires), but it
     means the failure-injection seam is an implementation
     detail with no comment tying the two together.

5. **Restore is only tested from empty.** `FailedWriteRestores
   TheRecord` starts with no record and asserts none after
   (`:276-301`) — a restore that wiped *pre-existing* keys
   (another setting recorded earlier for the same file) passes.
   The production review filed `onceRestore` ignoring its own
   failure; the regression test that matters is seed-one-key,
   fail-the-second, assert the first survives and the second
   retries. Same shape in `NoRecordNoWrite`: no prior record
   to preserve.

## Low

6. **Coverage is set/once-shaped; the header's other promises
   are untested here.** Direct counts in the file: `flycast`,
   `melonds`, `append`, `ifUnset`, `stickClicks`, `freeKey`,
   `unique`, `isAppDataRoot`, `openTarget`, `readTarget`,
   `writeLines`, `toLines`, `trim`, `valueText` — all zero.
   Formats exercised: ini, retroarch_cfg (once only), json_keys,
   xml_prefs; modes: set and once (add only as json_keys'
   refused default). Mitigation is real but partial: the
   shipped-rule fixture drives Flycast/melonDS/stick binds
   through `NanoHotkeys` with the real profiles, so those paths
   are covered end-to-end for the shipped shapes — but mode
   semantics (append joining/dedup, ifUnset vs empty, add vs
   present), `unique`/`freeKey` conflicts, `expandPath`, and
   `mkdir` levels/refusals have no test at either level, and a
   direct-API caller (Linux `Launcher.cpp` rotation) relies on
   exactly the set/ini corner that is covered. A table of
   format×mode one-liners belongs here, where the API is.

7. **The safety surface is asserted by absence, not presence.**
   `LeavesALinkAlone` checks the target's content and the false
   return, but not that `link.ini` is still a symlink — an
   implementation that replaced the link with a regular file
   holding `k = 1` passes (`:80-86`; same in the locked
   variant). No hard-link (`st_nlink != 1`), FIFO, directory-
   as-file, symlinked-folder, mode-preservation (0666 mask,
   0660 fresh), owner, or changed-meanwhile test at all, though
   the header leads with exactly those guarantees; the
   production review's identity/label findings have no
   regression net to land in. `SettingsFilesUpToSixteen
   Megabytes` checks the over-cap file's *size* only (a
   same-size rewrite passes), never the exactly-16 MiB
   boundary, and pins the constant a second time
   (`EXPECT_EQ((off_t)16 << 20, …)`) on top of the
   `static_assert` the header already describes.

8. **Small contract leaks in otherwise good tests.**
   `SetRuleAddsAMissingSectionAndMakesAMissingFile` ignores the
   first `provisionFile` return (`:65`) in a suite whose bool
   contract is the point. `XmlPrefsOnce…` is commented
   "recorded by the escaped name" but uses `pref_filter`
   (nothing to escape) and never asserts `onceKeys` — the
   recording is proven only functionally by the second run.
   `JsonKeysOnceOnly` asserts neither the recorded keys nor
   that the refused/invalid files (`b.json`, `c.json`) gained
   no record. `kYabaRule` (`:158-161`) is a hand copy of the
   shipped Linux rule: if the profile's path/value changes,
   this test keeps passing against the stale copy — fine for
   mechanics, but the comment presents it as the shipped rule.

## What holds up

- Names and comments state the contract in user terms ("the
  user's pick stays", "a user's delete stays", "no record, no
  write") and each test is one scenario with its own `TempDir`
  — no order dependence, no shared state, parallel-safe.
- The no-op test asserts inode stability, not just content;
  the once tests run the rule repeatedly against a changed
  user value; `onceFile` covers made/recorded/deleted/pre-
  existing; the size test covers both sides of the old 1 MB
  behaviour with content equality on the kept 2 MB.
- Failure injection is honest where it exists: a directory
  where the sidecar/temp file belongs, a missing folder, a
  missing lock folder — no mocks of the subject itself.
- Exact-base suite is green under ASan+UBSan on the VM, and
  tip's additions (player formats, XML regressions) extend the
  same style rather than diluting it.

## Suggested order

1. Findings 1–2: contention test for the lock; a settled test
   whose two paths observably diverge. Both are mutant-proven
   holes in headline guarantees.
2. Finding 3: mark the `[a]` expectation as the filed bug so
   the validation fix updates the test, not vice versa.
3. Finding 4: `onceKeys`/`slurp`/`spit`/`rule` fail loudly;
   assert `TempDir` non-empty once, in the helper.
4. Finding 5: seed-then-fail restore test.
5. Findings 6–8 as the net for the production review's fixes:
   format×mode table, link/hard-link/mode/changed-meanwhile
   assertions, exact-cap boundary, dropped return values.
