# Adversarial review #430: `tests/fixtures/nano_hotkeys/m64_provision_test.cpp` (406 lines)

Reviewed at queue base `373eaef6` (blob `b77e9145`, sha256
`daf94419…`; review branch head `9c64e9cb7`, clean). At linux-next
tip `128b5ee5c` the file is **byte-identical** (same blob), while its
subject moved: `nano/NanoHotkeys.{h,cpp}`, `nano/NanoProvisionFile.*`
(via the wrapper), `mods/hotkeys/mupen64plus-fz.json` (+93 lines:
padmerge56 player rules) and `tests/unit/test_m64_hotkeys.py` all
changed base→tip. The fixture still builds and passes against the
tip subject (below), and every finding stands at tip; two findings
(2, 6) are *created* by the tip-side changes around the unchanged
fixture. Review only, no fixes.

Evidence: full read of the fixture, its driver
`tests/unit/test_m64_hotkeys.py` (`Engine.test_provisioning`), the
subject path `nanohotkeys::provisionFile` (`NanoHotkeys.cpp:844`,
void wrapper over `nanoprovision::provisionFile`), the shipped
`mupen64plus-fz.json` provision rules at base and tip, and the
sibling fixtures (`provision_test.cpp`, 22 tests;
`first_game_test.cpp`, 24 tests) for compensating coverage.
Standalone build exactly as the Python driver does (g++ 13,
`-std=c++17 -Wall -Werror`, stubs + libthimsy gtest shim):
**15/15 passed at base and 15/15 at tip** with a normal work dir.
CI-wired: `host-tests.yml` → `tests/run.sh quick` discovers
`tests/unit/test_m64_hotkeys.py`; the driver pins all 15 test names,
a `\d+ tests, 0 failed` tail and no `FAILED`, so a deleted/renamed
case goes red. It skips (green) only if g++ is missing or a Nano
source is in neither tree nor patch — neither holds in CI
(build-essential + composed tree), so the suite really runs there.
Subject mutations/probes are cited per finding.

Dedupe: the `NanoHotkeys.cpp` review (running-set/locking/profile
loader) and the `NanoProvisionFile.cpp` review (duplicate
keys/sections never effective, line-at-a-time XML prefs,
inode+size+mtime rename race, success-when-unusable, app-folder
string guard) already filed the subject behaviours; this review is
only the fixture's own false confidence and does not refile those.
The `test_hotkey_profiles.py` / `NanoM64Library` reviews do not
cover this fixture. Probes below that re-derive a subject behaviour
(duplicate `[Thimsy]`, duplicate `controllerProfile1`) are noted as
already-filed, not new.

**Verdict:** a strong, unusually honest fixture for what it pins —
exact section bytes, user profiles byte-for-byte with mode kept,
choice only when unset *and* the profile exists, folder/file mode
and ownership copied from the parent, label refusal removing a new
folder but not blocking a file. The false confidence is in the
label fake (it cannot tell *which* folder's label was copied, and
part of it is dead code), in first-match rule selection that the
tip's new same-file rules have made load-bearing, and in
environment/idempotence oracles that are weaker than their comments.

## Medium

1. **The SELinux fake cannot distinguish the right label source
   from the wrong one.** `getxattr` (lines 42–50) returns
   `gLabel` for *any* `/proc/self/fd/<n>` path whenever a label
   test is active, regardless of which folder the fd names.
   Mutation: `copyFolderLabel` in `NanoProvisionFile.cpp` changed
   to read the label from the *target* fd (`/proc/self/fd/<fd>`,
   the new file/folder — on the Cube that is Nano's own label
   without the app's category pair, exactly the review54 failure
   `EditedFileTakesTheFoldersLabel` exists to prevent) instead of
   the parent folder fd: **15/15 still green**, including both
   label tests. Reading from `/`, from `files/` instead of
   `files/Profiles/`, or from a stale fd all pass the same way.
   The fake needs per-fd labels (only the intended parent folder
   answers, everything else `ENODATA`/a distinct label) for these
   two tests to prove what their comments claim. Related masking:
   `gLabelled` is keyed by path, so labelling the same path twice
   (wrong value, then right, or vice versa) overwrites silently;
   the `EXPECT_EQ(2u, gLabelled.size())` count catches extra
   *paths*, not extra labelling of one path. And
   `FolderThatCantBeLabelledIsRemoved` /
   `FileThatCantBeLabelledIsStillMade` pass vacuously if the
   subject ever labels via path-based `setxattr` (not interposed;
   the real call fails on the host, the folder is removed / the
   file is made — the asserted outcomes) — only the two positive
   label tests would notice, via an empty `gLabelled`.

2. **`rule()` picks the first rule for a file and asserts nothing
   about uniqueness or mode — load-bearing since the tip.**
   Lines 145–164 return the first `provision` entry whose `file`
   matches. At base each file had exactly one rule; at tip
   `mupen64plus-fz.json` has **four** rules for the preferences
   file (`ifUnset` controllerProfile1, then `onceIfDefault`,
   `once`, `onceIfDefault` player rules), and the fixture's
   `provisionPrefs` still gets the intended one only because
   `ifUnset` happens to be first. The Python driver was fixed for
   exactly this at tip (`m64_rule(file, mode)`); the C++ fixture
   was not. Probe: swapping the first two prefs rules in a copy
   of the tip profile makes `ProfileChosenOnlyWhenUnsetAndThere`
   and `PrefsMadeWhenMissing` fail (loud, good) — but
   `UsersProfileChoiceStays` and `NoProfileNoPrefsMade` still pass
   while exercising the wrong (`onceIfDefault`) rule, and a future
   rule inserted above `ifUnset` that also leaves an existing
   choice alone would silently re-point the whole prefs half of
   this suite. `rule()` should select by mode (or assert exactly
   one match for the mode it wants), as the Python side now does.

3. **The `lgetxattr` fake and `gFileLabels` are dead code that
   makes one test claim more than it checks.**
   `EditedFileTakesTheFoldersLabel` (lines 357–373) plants a
   category-less label in `gFileLabels` "as an earlier build's
   rewrite left it", and lines 54–71 implement `lgetxattr` over
   `/proc/self/fd/<folder>/<name>` to serve it. Nothing in the
   linked subject calls `lgetxattr` — not at base, not at tip
   (`grep` over `NanoHotkeys.cpp`, `NanoProvisionFile.cpp`,
   `NanoHotkeysRun.cpp`, `NanoJson.cpp`: only `getxattr`/
   `fsetxattr` in `copyFolderLabel`; the tree's `lgetxattr`
   callers are in `NanoSdMove.cpp`, not linked here). The test
   passes because `copyFolderLabel` unconditionally copies the
   *folder's* label onto the edit; the planted file label is
   never read, so the test does not prove the subject notices or
   repairs a wrongly-labelled existing file — if the subject
   later grew a "label already present, leave it" shortcut keyed
   on `lgetxattr`, this fixture would need the fake to be real,
   and today a reader reasonably believes it already is.
   (`LabelScope` also clears `gFileLabels` only in its destructor,
   not its constructor — harmless while the fake is dead, a
   cross-test leak the day it isn't.)

## Low

4. **"Again: nothing changes" checks content, not rewriting.**
   `ProfileMadeWithItsFolder` (lines 196–199) and
   `ProfileChosenOnlyWhenUnsetAndThere` re-provision and compare
   bytes (and absence of the `.nanohotkeys` temp), but never
   inode or mtime. A subject regression that rewrites
   `controller.cfg`/prefs on every launch with identical content
   — churning mtime under a running M64Plus FZ, re-labelling,
   racing the app's own save — stays green. One `stat` pair
   (inode + mtime) around the second call would pin it. The
   fixture also ignores every outcome signal: the wrapper it
   calls is `void`, so "returned failure but left the expected
   bytes" is indistinguishable from success throughout.

5. **The stand-in folder's ownership/mode leak into two tests.**
   `appFolder` (lines 127–140) `mkdtemp`s under `THIMSY_WORK`
   and normalizes only `files/`/`shared_prefs/` (0771); the app
   folder itself keeps mkdtemp's 0700 and whatever group the work
   dir imposes. `FilesFolderMadeToo` then asserts the made
   folders match the *app folder's* mode (0700 in the test, 0771
   on the Cube — the copy-parent rule is pinned, the device
   value is not), and both it and `PrefsMadeWhenMissing` depend
   on the subject's `fchown(fd, parent uid/gid)` succeeding in
   the test environment. Demonstrated: with `THIMSY_WORK` under
   this VM's setgid `~/workspace` (group `nogroup`), both tests
   fail at base *and* tip (`fchown … = -1 EPERM`, folder removed,
   "could not set up the folder …/files"); under a plain `/tmp`
   work dir both pass 15/15. CI's tmp dir is plain, so this is
   fragility, not a red build — but a developer running the
   fixture from a setgid/shared checkout gets two failures that
   look like subject bugs. Normalizing the app folder
   (chmod 0771, and saying so) would also make
   `FilesFolderMadeToo` assert the device-realistic mode.

6. **At tip, the new same-file player rules have no coverage
   here, and the fixture's manual ordering hides the production
   one.** The fixture calls `provisionCfg` then `provisionPrefs`
   itself, with a default `ProvisionState` (empty sidecar) and a
   hand-rewritten `requires.file` (lines 153–160). It therefore
   never exercises `provisionProfileRules`' ordering,
   `always`/hotkeys-off gating, `onlyUnder`, moved-folder
   relocation, or the production `expandPath` of `requires` for
   the M64 rules (sibling fixtures cover some of that machinery
   for other profiles; the Python driver pins rule order in the
   JSON). At tip the three padmerge56 prefs rules
   (`onceIfDefault`/`once`, sidecar-recorded) are applied by
   production on the same file this fixture provisions, but no
   test here runs them — `player_provision_test.cpp` (new at tip,
   not in this queue file) is presumably their home; if it does
   not also run the `ifUnset` rule in sequence with them, the
   interaction (player rules writing prefs before/after the
   profile choice, sidecar state across the two) is untested
   anywhere. Flagged as a gap to confirm, not asserted as a
   defect of this file.

7. **Unpresented shapes (probed; subject behaviour is mostly
   benign, none is pinned here).** A driver probe against the
   base subject showed: existing cfg without trailing newline →
   `[Thimsy]` appended cleanly on its own line; partial
   `[Thimsy]` (map only) → missing keys filled, map kept; empty
   cfg → full section; commented `# [Thimsy]` → `requires` not
   met, choice left unset (all good, all untested here).
   Duplicate `[Thimsy]` sections → second, incomplete section
   left as-is, and duplicate `controllerProfile1` entries → left
   alone; both are the already-filed `NanoProvisionFile`
   duplicate-key finding, noted only because this fixture is
   where a reader would look for their M64 instances. Prefs
   without `</map>` → choice silently never set (no test).
   Also unpresented: `shared_prefs/` itself missing (the prefs
   rule's `mkdir: true` — `appFolder` always creates it, so
   `PrefsMadeWhenMissing` does not test it), prefs file/folder
   labelling (only cfg labelling is tested), cfg/prefs as
   symlinks, and CRLF cfg/prefs.

8. **Small oracle/hygiene items.** `spit()` never checks the
   stream (a failed fixture write surfaces as a confusing
   subject failure, not a false pass); several `chmod` calls are
   unchecked; mkdtemp app folders are never cleaned up (17+
   folders per run left in `THIMSY_WORK` — the Python driver's
   tmp cleanup eventually takes them, a direct run does not);
   `WithoutMkdirNoFolderNoFile` asserts only the folder's
   absence; `FilesFolderMadeToo` does not check the made cfg's
   mode/owner (checked in `ProfileMadeWithItsFolder` for the
   one-folder case); `fsetxattr`'s fake assumes a NUL-terminated
   value (`size - 1`) — a subject passing an exact non-NUL size
   would record a truncated label and fail loudly, so this is
   safe but implicit. Interposition itself is the load-bearing
   assumption: the fakes work only while the subject is linked
   into the same executable without `-Bsymbolic`/LTO/static
   libc; if that changed, the positive label tests fail loudly
   (empty `gLabelled`) but finding 1's two refusal tests would
   keep passing vacuously.

## Cleared

- Exact-output oracles are real: `thimsySection()` is built from
  the fixture's own copy of the Android Gamepad map while the
  rule under test is read from the shipped
  `mods/hotkeys/mupen64plus-fz.json`, so a map/values drift in
  the JSON fails here (and the Python driver separately pins the
  JSON values and the Button Map copy). Controls that went red:
  `makeLastFolder` fchmod 0755 instead of parent mode (2 tests),
  `requirementMet` bypassed (3 tests), prefs rules reordered at
  tip (2 tests).
- User-data preservation is pinned byte-for-byte with mode kept
  (`UsersProfilesStayByteForByte`, `UsersThimsyMapStays`,
  `UsersProfileChoiceStays` incl. `""`/built-in/own profile,
  `ProfileDeletedIsAddedBack`), and the mkdir boundary is pinned
  both ways (`NoAppFolderNothingMade`, `WithoutMkdirNoFolderNoFile`,
  `FilesFolderMadeToo`).
- The driver wiring is not a skip-shell: all 15 names pinned, a
  count tail required, `FAILED` forbidden, and CI really runs it
  (above). The fixture reads the shipped profile JSON rather
  than a copy, so rule changes are tested as shipped — finding 2
  is about *which* rule, not stale data.
- Architecture lens: the fixture tests the shared provisioning
  engine through the same `nanohotkeys::provisionFile` entry the
  firmware and Linux builds share, with platform difference
  (SELinux labels) faked at the libc seam rather than by forking
  subject code — the right shape; findings 1/3 are about the
  fake's fidelity, not its placement.

## Refactors, in leverage order

1. Per-fd label fake: only the intended parent folder answers
   `getxattr` (distinct label per folder, `ENODATA` elsewhere),
   and record every `fsetxattr` call in order instead of a
   path-keyed map. Kills finding 1 and makes the refusal tests
   non-vacuous.
2. `rule(device, app, mode)`: select by mode and assert exactly
   one match, mirroring the Python driver's tip fix. Kills
   finding 2 before the next same-file rule lands.
3. Delete the `lgetxattr`/`gFileLabels` fake (or make the
   subject behaviour it implies real and test that); clear
   `gFileLabels` in `LabelScope`'s constructor if it stays.
4. Inode+mtime around the idempotence re-runs; normalize
   `appFolder`'s top folder to 0771; clean up mkdtemp folders
   (RAII) and check `spit`/`chmod` results.
5. Pin the probed shapes from finding 7 that are cheap:
   no-trailing-newline cfg, partial `[Thimsy]`, missing
   `shared_prefs/`, prefs labelling.

## Gaps

- Not run on the laptop/CI image; built and run on this VM
  (g++ 13.3) at base and tip, plus the mutations/probes cited.
  The setgid-workdir failure (finding 5) is this VM's workspace
  group, demonstrated by strace (`fchown` EPERM to `nogroup`);
  not reproduced in a plain tmp dir.
- `player_provision_test.cpp` / `r5_`/`r6_provision_test.cpp`
  (tip-only siblings) were not reviewed; finding 6's interaction
  question is explicitly left to confirm against them.
- Whether M64Plus FZ 3.0.335's real `controller.cfg`/prefs shapes
  match the fixture's copies (map, XML head, 0771/0660 modes)
  was taken from the fixture/Python comments, not re-verified
  against the app.
- No device run: label behaviour on the Cube (real SELinux
  categories, `getxattr` size/NUL conventions) is exactly what
  the fake abstracts away, per finding 1.
