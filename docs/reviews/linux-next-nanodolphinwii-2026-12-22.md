# Adversarial review: `nano/NanoDolphinWii.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (816 lines). Current linux-next
`b7f38abd` grows the file +326/−23 (padmerge56 player-slot profiles
P2–P4, `completeProfiles`, slots56 device rename); `sameBinds`,
`fillWiimote1`, and `restoreWiimote1` are unchanged but for the pad-name
variable, so the findings below stand at tip. PR #164 (`af0ddc04`) does
not touch the file.

Deduped against: the `NanoDolphinWii_test.cpp` review (lint category
blindness, unpinned game→profile mapping and stick directions,
deletable behaviours, `loadData`/`parseGames` validation gaps including
duplicate names/id3s and the missing-default-profile silent no-fill,
symlink/oversize arms, partial-"fresh", switch-off-first-run, stale
fixture/hand-copied tables — cited, not re-raised), the
`NanoTriggerPins.cpp` review (its Dolphin rewrites are the caller's
other step), and the `NanoHotkeys.cpp` review (stale running snapshot,
flock, Android literals in the caller).

Evidence: full read of the file and header, the `NanoHotkeys.cpp`
caller, and the helper contracts it relies on (`NanoRaConfig.cpp`
`raReplaceFile`/`raRemoveFileIf`/`raMakeDirLike`, `NanoOwnedFiles.cpp`
sidecar). Standalone ASan+UBSan probe of the base closure
(`NanoDolphinWii` + `NanoJson` + `NanoOwnedFiles` + `NanoRaConfig`)
driving `run()` over a synthetic root; the sequences quoted below are
its output.

## Verdict

The ownership discipline is the strongest part: hash/record-gated
replace and delete, user deletions respected, the leak repair bounded
to one watched profile once, Dolphin-running gating for the files
Dolphin writes. The weaknesses are in the Wii Remote 1 state machine's
classification (what the fill keeps is not what the classifier
excludes), table lifecycle (nothing ever cleans up after the table
changes), and failure ordering in the sidecar records. Several
"only what is Thimsy's" guarantees rest on value identity and on a
compare-and-swap the helper does not actually provide.

## Medium-high

### 1. The fill's kept lines are deleted by the next run (probe-verified)

`fillWiimote1` keeps the user's `Rumble/Motor` and every non-bind key
already in `[Wiimote1]` (`:367-404`; the header promises "its pad name
and rumble lines are kept"). `sameBinds` excludes only `Device`,
`Source`, and the IMU lines (`:318-321`) — rumble and kept keys are
counted. So on the next run the section is not the body (extra/different
rumble), but it is exactly `recorded(rec)` (the fill recorded the whole
section, `:717`), so it classifies as "Thimsy's earlier layout" and
`restoreWiimote1` rewrites it from the body, dropping the kept lines
(`:412-436` keeps only Device/Source/IMU).

Probe: WiimoteNew with `Rumble/Motor = \`UserMotor\`` and
`Options/Battery = 50`, unbound. Run 1 fills and keeps both. Run 2
writes the file again, note "Wii Remote 1 had Thimsy's earlier layout;
the current Thimsy Nunchuk written", and both lines are gone —
rumble back to the profile's `` `Motor 0` ``. Any Dolphin-saved
default key the body does not set (battery, speaker, …) triggers the
same one-run-later deletion, and a user rumble expression is lost
without ever being classified as the user's. The keep set and the
exclusion set are two hand-maintained lists that already disagree;
`Extension` has the same shape if a future default profile omits it.

### 2. Table changes orphan Thimsy's files; the switch cannot clean them

Cleanup is driven entirely by the current table. A game whose profile
becomes `"default"` is skipped in `run()` (`:803`) and in `copies()`
(`:636`); a game removed from `games.json`, or a profile removed or
renamed, is never visited at all. Its recorded `GameSettings/<ID3>.ini`
stays forever, still naming the old profile, and turning Wii Layouts
off does not remove it — the one switch whose job is "Thimsy's files
go" (`:587`) never sees it. Probe: write `RMC.ini` for a Classic game,
reclassify the game `default`, run with `gameLayouts=false` —
`RMC.ini` still exists, nothing removed. The sidecar already holds
every record this owner wrote; nothing sweeps records whose game or
profile is no longer in the table, so each table edit that retires a
layout leaves a permanent per-game override (and an orphaned profile
file) behind.

### 3. A recreated unbound Wii Remote 1 is classified as the user's, forever

Once the fill migration is recorded, `wiimote1` requires the record
state `"written"` and `kind == 1` (`:722`). If `WiimoteNew.ini` is
deleted (Dolphin data reset that leaves `Profiles/Wiimote` in place,
so `fresh` is false) the run returns silently; when Dolphin recreates
the file unbound — exactly the state the fill exists for — the empty
section matches neither body, leak, nor recorded lines, so it is
remembered as `"user"` (`:739-744`) and never filled again. Probe
confirms: delete, recreate with only Device/Extension, next run notes
"changed by the user; left to them from now on" and the remote stays
unbound. The same applies to a `[Wiimote1]` section removed from an
existing file. Absence is not distinguished from a user edit anywhere
in the state machine.

### 4. Sidecar record failures are silent where they are load-bearing, and migration is recorded before its record

- `remember()` failure is only a note (`:675`), and `wiimote1` then
  records the migration anyway (`:718`, return value ignored). If the
  state record failed but the migration record succeeded, every later
  run takes the `migrationDone` path, finds no `"written"` record, and
  returns (`:722`): leak repair, layout upgrade, and the launch watch
  are permanently off for that root, with one transient note as the
  only trace.
- The deletion records are written with the return value discarded:
  profile deleted-now (`:531`), game deleted-now (`:593`), and the
  `drop()` state record (`:585`). If that write fails (sidecar
  unwritable, full, at `kMaxFiles`), the file's absence next run has
  no record and is not "mine", so a profile/game file the user deleted
  is written again — the exact resurrection the record exists to
  prevent. In `drop()` the failure is worse in the other direction:
  the old `"written"` record survives a switch-off removal, so when
  the switch goes back on the absent file reads as user-deleted and is
  never rewritten.
- `recordMigration`'s own failure is ignored (`:718`); combined with
  a user clearing the binds before it succeeds, the fill repeats over
  a deliberate clear.

The profile-write path does note "written, not recorded" (`:557`) and
recovers by hash adoption; the state-transition records have no such
recovery and mostly no note.

### 5. The replace/remove callbacks are not compare-and-swap

Every write here passes a guard — "nothing changed it since it was
read" (`:549-551`, `:604-606`, `:645-647`, `:706-708`, `:747-749`) —
but `raReplaceFile` checks `may()` on its own read and then calls
`editAt`, which re-reads and renames over whatever is there then,
without re-checking (`NanoRaConfig.cpp:350-372`, `:155-190`; the
fresh-create `EEXIST` check only fires if `editAt`'s own read saw
ENOENT). A change landing between the guard check and the rename —
Dolphin saving a profile while it runs (profiles and game files are
written in exactly that state, `:771-774`), a file manager edit, the
user saving per-game settings — is silently overwritten by text
derived from the stale read. `raRemoveFileIf` has the same shape:
guard, then unconditional `unlinkat` (`NanoRaConfig.cpp:374-384`), so
a game file replaced between check and unlink is deleted unread.
The callbacks in this file also accept the empty-file race on their
own terms: `!exists ? kind == 0 : now == cur` with `cur` empty
overwrites a file created empty after the `kindOf` check. The window
is small; the comment's guarantee is simply not the helper's.

### 6. INI reading is first-section-only; duplicate sections and BOM defeat the bound check

`findSection` returns the first matching section and stops at the next
header (`:119-129`); `sectionLines`, `wiimoteBound`, `fillWiimote1`,
`restoreWiimote1`, and `dropCopiedLines` all see only that span.
Dolphin's INI reader merges repeated sections (per the test review).
Probe: `[Wiimote1]` with only a Device line, then a second
`[Wiimote1]` with `Buttons/A` bound — `wiimoteBound` returns false,
so the fill proceeds over a remote the user has bound, and
`remember` records only the first section's lines. A UTF-8 BOM before
a first-line `[Wiimote1]` likewise makes the section invisible
(`trim` does not strip it; probe: `wiimoteBound` false with binds
present), so the fill appends a second section at the end of the
file. In `dropCopiedLines`, a copy in a second `[Controls]` section
survives the switch-off removal (probe: first copy dropped, second
`WiimoteProfile1`/`PadType0` remain). Duplicate keys within a section
are map last-wins in `sameBinds`/`remember` while `fillWiimote1`
keeps every duplicate line — three duplicate policies in one file,
none pinned to Dolphin's.

## Medium

- **`dropCopiedLines` identity is by value, and the gate is the
  profile line alone.** A `WiimoteProfile1 = Thimsy <name>` the user
  chose themselves in per-game settings is indistinguishable from
  Dolphin's copy and is removed when the switch goes off or the
  profile is deleted, `PadType0`/`SIDevice0` of the same value with
  it. Conversely, if the profile line is gone but the copied
  `PadType0 = 0` remains, `dropCopiedLines` returns false (`:455`)
  and the GameCube pad stays unplugged for that game indefinitely
  (probe). The comment says the value is "compared as Dolphin reads
  it" (`:441`); the code is exact string equality after trim
  (`:448`), so a case- or quote-variant Dolphin wrote or the user
  typed is not recognised as a copy.
- **`copies()` scans unbounded and case-sensitively.** Every
  `<ID6>.ini`/`<ID6>r<rev>.ini` name in GameSettings is collected and
  sorted (`:619-633`) with no cap, on a launch-adjacent path; a
  lowercase `<id6>.ini` is ignored entirely (`gameFor` exact match,
  `:635`), so a copy Dolphin or the user wrote lowercase is never
  cleaned. Relevant files are read only when they will be edited,
  which is the right shape; the listing itself is the unbounded part.
- **`readText`'s cap is checked before the read, not during**
  (`:51-65`): a file that grows after `fstat` is appended without
  limit, unlike `readAt` in `NanoRaConfig.cpp` which caps while
  reading. `EINTR` also returns "not readable" rather than retrying.
  The `O_NOFOLLOW | O_NONBLOCK` open and regular-file check are
  right; the growth window is the gap, in a folder Dolphin and other
  apps write.
- **`normalized` preserves the device index, so an index change
  orphans ownership.** `Android/2/<name>` normalises to
  `Android/2/@PAD@` (`:274-277`), which does not hash as the shipped
  `Android/1/@PAD@`; a Thimsy profile written when the pad enumerated
  differently becomes "the user's own" and is never updated again.
  In the other direction, any Device name at index 1 hashes as
  shipped, so a hand edit of only the device name is overwritten as
  a pad rename. `sameValue`'s numeric arm (`:170-171`) is
  locale-dependent `strtod` and equates `inf` with `1e999`;
  `defaultSetting` (`:174-177`) recognises `0` but not `0.0`/`00`,
  so a profile default Dolphin saved as `0.0` and then omitted
  reads as a user change.
- **Data validation stops at the shapes the test review listed, plus
  a few it did not:** `sidevice0` is any non-negative int (`:205`,
  written verbatim by `gameText`, `:263` — `999` included); a
  profile name containing a newline, `]`, or `=` is accepted
  (`:241` rejects only `/`) and is interpolated into the game file's
  `WiimoteProfile1 =` line and the profile filename; `id3` may be
  lowercase (`:207-209`), producing a game file Dolphin's uppercase
  lookup may never match, and two id3s differing only in case collide
  on a FAT card; history `sha256` is length-checked only (`:219`),
  never hex. The shipped table is well-formed; `loadData` is the
  only device-side check and it does not check these.
- **`makeDirLike` chmods by path after the fact** (`:78-88`): the
  setgid fix-up `chmod`s whatever the path names then, following a
  symlink swapped in after `raMakeDirLike`, and also chmods a folder
  another process created between `kindOf` and the make (it was not
  `had`, so it is treated as ours). An existing folder with the wrong
  mode is never repaired (cited in the test review).
- **Silent returns where sibling paths note.** `game()` folder/
  unreadable/oversize (`:571-573`) and `wiimote1()` folder/unreadable
  (`:697`) return with no note, while `profile()` notes the same
  shapes; a GameSettings folder that is a symlink is skipped for
  switch-off cleanup with no note (`:795-801`, `kindOf` lstat). On
  device these are indistinguishable from "nothing to do" in the log
  the caller prints.
- **Sidecar write amplification on the launch path.** Each `record()`
  is a whole-sidecar load/serialize/write/fsync in
  `NanoOwnedFiles.cpp`; a first run records 12 profiles and ~29 game
  files per root, two roots, before the launch it precedes. Steady
  state records nothing, which is the right shape; the first-run and
  table-update runs pay ~80 fsyncs of a growing file. The caller
  already times this step and logs over 50 ms.
- **`fillWiimote1` dereferences `written` unconditionally**
  (`:372`); the header does not state it must be non-null. Blank
  lines in `[Wiimote1]` are dropped by `restoreWiimote1` (`:421-423`)
  and duplicate Device/Source lines are all kept (`:426-429`), so a
  restore can leave two Device lines for Dolphin to resolve.

## Cleared

- Ownership gating itself: replace/delete only on record-hash or
  shipped-history hash, user-saved profile/game files kept
  byte-for-byte, hand-pushed exact files adopted, pad-rename hash
  normalisation, deleted files not rewritten while the record
  survives, deleted profile takes its Thimsy game files and not the
  user's, switch off/on round-trips only Thimsy's files.
- The leak repair's bounds: only the launched game's profile, only
  once (watch cleared by the next non-launch run), a user-chosen
  Thimsy layout otherwise kept, never-filled remotes never repaired.
- Running-Dolphin gating: `WiimoteNew.ini` and `<ID6>.ini` edits wait
  for a run with no Dolphin process; profiles/game files proceed.
- Filesystem hygiene in the small: `O_NOFOLLOW` reads, folder/link in
  a file's place left alone, replace preserves owner/mode via the
  helper, `Profiles/Wiimote` made like its parent including setgid,
  a root whose Config is absent is skipped without creating anything,
  duplicate roots by exact spelling deduped, sidecar read once a run
  and updated in memory.
- Fill conservatism where it looks: only an unbound remote is filled,
  empty binds and Dolphin's own IMU defaults dropped, user-changed
  IMU lines kept, extension forced only on an unbound remote,
  sideways/upright orientation reset is a stated design decision, as
  are adopting a hand-made exact layout and repairing a deliberately
  chosen watched profile once.

## Refactors, in leverage order

1. One definition of "the user's lines in `[Wiimote1]`" shared by
   `fillWiimote1` (keep), `sameBinds` (exclude), `restoreWiimote1`
   (keep), and `remember` (record only what Thimsy wrote). This
   closes finding 1 and the duplicate-line class with it.
2. An orphan sweep keyed on the sidecar: records of this owner whose
   game/profile is no longer in the table get the switch-off
   treatment. The records already exist; only the visit is missing
   (finding 2).
3. Make the Wii Remote 1 state machine explicit about absence and
   record failure: absent/recreated-unbound is a fill candidate, not
   a user edit; `remember` must succeed before the migration is
   recorded; deletion-state records are checked and noted like
   write records (findings 3–4).
4. A real compare-and-swap in `raReplaceFile`/`raRemoveFileIf`
   (re-check inside `editAt` against the guard's read, refuse on
   change), so every caller's "nothing changed it" comment becomes
   true (finding 5).
5. One shared INI reader for Nano (this file, `NanoRaConfig`,
   `NanoProvisionFile`, `NanoTriggerPins` each parse differently):
   merged duplicate sections, BOM, one duplicate-key policy, pinned
   against Dolphin's/RetroArch's reading where they differ
   (finding 6).
6. Validate the table as data: `sidevice0` range, profile-name
   charset, id3 case/uniqueness under FAT folding, history hex —
   in `loadData`, not only in the host lint.
7. A platform seam for the Android literals (`android::` namespace,
   `Android/<n>/` device format, package/property/`/system` path
   constants in the header) so the INI/ownership core is shared with
   a Linux Dolphin, whose device naming differs; the caller already
   supplies roots, which is the right half of the seam.

## Gaps

No Dolphin or device run; Dolphin's INI section-merging and
duplicate-key behaviour are from the prior reviews' comments, not a
Dolphin source read, and finding 6 is framed on that basis. The probe
used synthetic one-profile data, not the shipped table. Tip delta
assessed by diff, not built; its new `completeProfiles` write into a
user's `<ID6>.ini` while layouts are on is tip behaviour outside this
base review. Race windows in finding 5 are code-read, not reproduced.
