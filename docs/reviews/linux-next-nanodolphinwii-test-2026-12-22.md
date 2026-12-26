# Adversarial review: `nano/test/unit/NanoDolphinWii_test.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (908 lines, 50 tests). Current
linux-next `b7f38abd` changes the test +249/−~0 and the subject
+326/−~30 (the padmerge56 merge: player-slot profiles and eight new
tests); none of the findings below is addressed by that delta's test
names, and the base findings stand at base. PR #164 (`af0ddc04`) does
not touch the test or the subject.

Deduped against: the main/laptop-pass review and the
`NanoButtonMapReaders_test.cpp` / `NanoLaunch_test.cpp` reviews (no
prior review covers this file or `NanoDolphinWii.cpp`; the readers'
Wii-profile reading is theirs, cited not re-raised). The Python
harness `tests/unit/test_dolphin_wii.py` is treated as part of this
suite's evidence, since it is what runs it.

Evidence: full read of the test, `NanoDolphinWii.h/.cpp` (816 lines),
the fixture tree, `tools/dolphin-wii/wii_layouts.py`'s contract, the
`NanoHotkeys.cpp` caller, and the harness. Standalone ASan+UBSan
build of the base closure: **49/50 passed, 1 skipped**
(`AFailedUpdateKeepsTheGameFiles` — this VM runs as root and its
filesystem refuses the immutable flag). Ten subject mutations, all
stayed green. Six fixture-data probes, all passed the tests they
should have failed. The harness name-pins all 50 tests
(`test_dolphin_wii.py` `TESTS` tuple, verified set-equal to the
file's `TEST`s) — one of the few suites where that is true.

## Verdict

A strong scenario suite where it looks — ownership, deletion,
switch, leak-repair, both-roots, and adoption cases are concrete and
mostly exact-text. The false confidence is in the two places the
suite claims to guard the shipped data: the profile lint checks key
spelling and input names but not value category, required binds, or
anything outside the first `[Profile]` section; and the per-game
table is checked for presence and counts, not for which layout each
game actually gets. Around that, whole validation and
hostile-filesystem arms of the subject are never presented.

## Medium-high

### 1. The lint accepts a profile Dolphin would read as unbound (probe-verified)

`lint()` (`:165-195`) skips any value that is `True`/`False`/a number
(`:180`) and skips `Device`/`Extension`/`Rumble/Motor` entirely
(`:179`), and reads only the first `[Profile]` section via
`profileLines`. Editing the fixture copy and running the lint test:

- `Buttons/A = True` in Gestures — passes. So does any bind set to a
  boolean or a number; key category vs value type is never checked,
  in either direction (`Options/Sideways Wiimote = \`Button A\`` also
  has only known inputs).
- `Extension = Nunchuck` (typo) — passes. The extension value is
  asserted for exactly one profile (Classic, in `ThePositionRule`)
  and indirectly for Nunchuk via the fill test; the other ten
  profiles' extensions are unpinned. A wrong extension makes every
  `Nunchuk/…`/`Classic/…` bind inert in Dolphin.
- `Buttons/A` deleted from Gestures — passes. No profile has a
  required-bind set; the lint is purely "nothing unknown", never
  "everything needed is there".
- A second `[Profile]` section appended, overriding `Buttons/A` —
  passes; `sectionLines` stops at the next header, while Dolphin's
  INI reader merges sections. Binds before `[Profile]` or after
  another header are likewise lint-invisible.

The history-hash test catches these only until
`wii_layouts.py --write` regenerates the history, which is the
normal workflow for a deliberate profile edit — the lint is the
guard that remains, and it does not guard these.

### 2. Which layout each game gets, and which way the sticks point, are unpinned (probe-verified)

`TheTableCoversEveryOwnerGame` (`:228-248`) checks each owner id3 is
present, 29 files for 33 games, and four named `default` games.
`GameFileText` pins two games' file text. Swapping two games'
profiles in the fixture `games.json` (Mario Galaxy ↔ Twilight
Princess) and regenerating the history hashes the way the tool does
leaves the whole `DolphinWiiData` suite green (7/7 probe). The
mapping for 31 of 33 games rests on nobody re-reading the table.

Same shape in the profiles: `ThePositionRule` (`:278-299`) pins
Nunchuk A/B/C/Z/Home exactly, Sideways 1/2 by "contains", and the
Classic face buttons/ZL/ZR/extension. No D-Pad, IR, stick, shake, or
swing direction in any profile is pinned. Inverting
`Nunchuk/Stick/Up`/`Down` in the fixture passes both
`DolphinWiiLint.Nunchuk` and `ThePositionRule` (probe). Direction
inversion is the classic layout bug this suite exists to catch, and
only the face buttons are covered.

### 3. Ten subject behaviours are deletable green (mutation-verified, 50/50 each)

- `sameBinds` extra-key loop (subject `:335-336`): a Wii Remote 1
  with Thimsy's binds *plus* one user bind is never presented — the
  "changed by the user" case uses a whole different layout, which
  the first loop already rejects.
- `fillWiimote1` dropping `Options/Upright Wiimote` (only Sideways
  is presented).
- `sameBinds` excluding `Source` (no fixture has a `Source` line;
  `restoreWiimote1` keeping it is likewise unpresented).
- `loadData`'s profile-name `/` and file `..` rejection.
- `parseGames`' id3 alphanumeric check — the only guard between a
  table entry like `a/b` and a write to `GameSettings/a/b.ini`.
- `readText`'s 256 KB cap.
- `kindOf` using `lstat` rather than `stat` — no symlink is ever
  presented anywhere in the suite (profile, game file,
  `WiimoteNew.ini`, `<ID6>.ini`, root), so the whole
  link-is-not-a-file policy is untested.
- `fillWiimote1` dropping empty binds.
- `run()`'s duplicate-root dedupe (`BothRootsAndTheCard` uses two
  distinct roots; the same root twice, or via two spellings, is
  never presented — and the second pass is the one that would clear
  a launch watch).
- Unreadable profile returning `Had::kThere` rather than
  `kUnknown` (folder-in-place is presented; unreadable/oversize is
  not, and the two states differ in whether game files are kept).

### 4. `loadData`/`parseGames` validation is essentially untested

The only negative case is a missing directory (`NoDataNothingDone`,
`:840`). Never presented: malformed JSON, `games` not an array,
non-object entries, a game naming a missing profile (the one
cross-check `loadData` does), a profile missing its marker or
`[Profile]`, duplicate profile names (accepted; `Data::profile`
first-wins, `run()` writes both to the same path), duplicate game
id3s in the data (the shipped table's uniqueness is asserted, the
parser's acceptance is not), malformed history entries (silently
dropped), `sidevice0` as a float/string/other negative, and —
most consequentially — a table whose profiles omit
`Thimsy Nunchuk`: `loadData` succeeds, profiles and game files are
written, and the Wii Remote 1 fill silently never happens
(`wiimote1` returns on the missing default profile, no note).
`parseGames` is public API with no direct test at all; entries it
silently drops (bad id3, empty profile) are indistinguishable from
a smaller table, which only the shipped-count assertions catch.
Production `loadData` is also weaker than the lint: marker as a
prefix and `[Profile]` anywhere, vs the lint's exact first two
lines — the device-side data is never linted.

### 5. Filesystem/state edges the run cases never present

- Symlink or oversize (>256 KB) at any of the four file kinds, and
  a symlinked root `Config` (skipped silently, no note — the caller
  resolves Move links, but `Config` itself being a link is
  unpresented). An oversize game file also survives switch-off and
  profile-deletion, since `game()` returns before the drop logic.
- Partial "fresh": `AFreshDolphinGetsEverythingAgain` deletes the
  whole tree. Deleting only `Profiles/Wiimote` also makes
  `fresh = kindOf(profiles) == 0` (subject `:785`) true, which
  ignores every "deleted by the user" record *and* re-runs the
  Wii Remote 1 fill migration — so a user who deleted the profiles
  folder and cleared Wii Remote 1 gets both back, contradicting
  `TheFillIsDoneOnce`/`AFileTheUserDeletedIsNotWrittenAgain` as
  stated. Whether that is intended is exactly what a test should
  pin; currently neither behaviour is.
- Sidecar corrupt, unwritable, or holding records with unknown
  states / other owners: `record()` failures become notes
  ("written, not recorded") with the file still written — never
  presented, including the next run's adoption.
- Switch off on the *first* run: profiles are still written and
  Wii Remote 1 still filled (the switch gates only game files).
  Unpinned either way.
- Switch off *while Dolphin runs* with existing game files (they
  are removed; the `<ID6>` copies wait) and a launch watch set
  across a running run (provisioning during the game must not clear
  it) — the running case (`:669`) presents neither.
- `launchId3` unknown/lowercase/a `default` game/a game whose
  profile is `Thimsy Nunchuk` itself, and the watched profile
  having been removed from the table by an update between launch
  and repair (leak then reads as the user's, forever).

### 6. Harness and fixture ties

- The suite runs against the fixture *copy* of `mods/dolphin-wii`;
  the tie to the shipped data is `wii_layouts.py --check` in the
  Python suite, outside this file. Within this suite, a stale
  fixture is indistinguishable from current data.
- `knownKeys()` (`:94`, "every key Dolphin 2609 reads") and
  `padNames()` (`:129`, gammapad's names) are hand copies with no
  tie to either source. If Dolphin renames a key or gammapad
  renames an input, the lint keeps passing the old spelling and the
  binds go inert on device — the exact failure the lint's comment
  says it prevents.
- The harness build has no sanitizers (`-Wall -Wextra -Werror`
  only); the sanitized run above is this review's, not CI's.
- `AFailedUpdateKeepsTheGameFiles` may skip, and the harness
  explicitly tolerates the skip wherever the filesystem cannot lock
  a folder — as here (root + overlayfs). On such a runner the
  failed-update case silently never runs; nothing distinguishes
  "cannot lock here" from "locking regressed".

## Medium

- `sameBinds`/`fillWiimote1`/`restoreWiimote1` are tested only
  through `run()`, one shape each: no empty-value bind, no
  `Hotkeys/` bind (counts as bound), no duplicate keys or duplicate
  `[Wiimote1]` sections (map last-wins vs Dolphin's reading), no
  comments/unknown keys kept by the fill — including the duplicate
  the fill itself creates when Wii Remote 1 already holds a
  non-bind key the body also sets (e.g. `Options/Battery`: kept,
  then added again, since only Device/Extension/Rumble are
  deduped). `None`/`0` default-setting absence in `sameBinds` is
  unpresented (only `False`, via the leaked-profile fixture).
- `normalized`/`textHash`: one profile, CRLF, one other pad name.
  Unpresented: `Android/0/…` or a two-digit index, a non-digit
  index (not normalised — the file becomes "the user's"), an
  `SDL/…` Device line (the Linux evdev future the header plans
  for), spacing variants Dolphin itself writes, no trailing
  newline, mixed line endings (the file's EOL is taken from its
  first line only, then the whole file is rewritten in it).
- `inputsOf` is a partial expression grammar: bare functions other
  than `toggle` and numeric thresholds (`\`Axis 17+\` > 0.5` →
  inputs `0`, `5`) fail the lint, so valid Dolphin expressions are
  unusable in profiles without anyone deciding that; conversely
  nothing checks operator structure (`@(Select+)`, unbalanced
  parens/backticks beyond the unterminated-quote path).
- `data()` (`:51`) `EXPECT`s inside a static initializer; on
  fixture failure several tests dereference `game(...)` /
  `data().profile(...)` without an assert (`GameFileText`,
  `ThePositionRule`, `AnyPadNameHashesAsShipped`) — a crash instead
  of a clean failure, still red but with the cause buried.
  `put()` ignores stream failure and `slurp()` cannot distinguish
  missing from empty, so a setup failure can read as a content
  mismatch.
- Result completeness is sampled: several cases assert existence
  but not `written`/`removed`/`notes`; mode is asserted for one
  profile file and the two folders, not game files or
  `WiimoteNew.ini` after replace; an existing `Profiles` folder
  with wrong mode/owner is never presented (`makeDirLike` does not
  repair it).
- Caller facts are substring-pinned in Python, not linked:
  `padName` empty (property set-but-empty defeats the caller's
  default), `launchId3` derivation, and the running-package set
  are never presented to `run()` in their degenerate forms.

## Cleared

- All 50 tests name-pinned by the harness; the count regex is not
  load-bearing here. `GTEST_FILTER` inheritance is caught by the
  pins.
- Ownership semantics are genuinely pinned: user-saved profile and
  game file kept byte-for-byte, earlier shipped version updated
  only with its hash in history, deleted files not rewritten,
  deleted profile takes its game files but not the user's,
  switch off/on removes and restores only Thimsy's, hand-pushed
  files adopted, pad rename updates profiles.
- The leak repair is pinned in both directions (repaired once,
  then the same binds are the user's; a never-filled remote is
  never repaired; a user-chosen Thimsy layout is kept, including
  after a later launch of that layout's game).
- Running-Dolphin gating, both roots with a missing card root,
  folder-in-place and folder-cannot-be-made not deleting game
  files, trigger-pin step leaving Thimsy files alone, second run
  writing nothing, `<ID6>` copy removal including revision files
  and the not-in-`[Controls]` case.
- Lint basics: unknown key, duplicate key, unknown input, banned
  inputs (trigger keys, Mode, F10, virtual hotkeys), IMU binds,
  marker/CR, Device line, rumble line.

## Refactors, in leverage order

1. Make the lint category-aware: a key→value-kind table (bind /
   bool / number / enum), required binds per profile (or per base),
   extension enum, and whole-file section accounting (exactly one
   `[Profile]`, nothing outside it but the marker). This closes
   finding 1, the only guard that survives history regeneration.
2. Pin the table and the directions: a golden id3→profile list
   (the owner table is already hand-copied twice — make it carry
   the profile), and direction pins for D-Pad/IR/sticks per base
   profile, or a full `profileLines` snapshot per profile that a
   deliberate edit must update in the same commit.
3. Negative `loadData`/`parseGames` cases, including missing
   default profile and duplicate names/id3s; decide whether
   silently-dropped entries should fail the load.
4. Present the hostile filesystem shapes once each: symlink and
   oversize at each file kind, partial-fresh, corrupt/unwritable
   sidecar, duplicate roots.
5. Sanitizers in the harness build for this program; fail-not-skip
   `AFailedUpdateKeepsTheGameFiles` where the lock mechanism is
   expected to work, so the skip means something.
6. Tie `knownKeys`/`padNames` to their sources (generated header or
   a check against the Dolphin/gammapad trees), or state in the
   comment that they are a snapshot and when to refresh it.

## Gaps

No Dolphin or device run; Dolphin's INI section-merging and
expression grammar are from the code's comments, not a Dolphin
source read. The tip padmerge56 delta (player slots, eight new
tests) was diffed by test name only, not reviewed. CI behaviour is
from the harness text, not a live run; the failed-update test
skipped in this VM (root, no immutable flag) and is reported as
such, not as passing.
