# Adversarial review: `nano/test/unit/NanoRaConfig_test.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (835 lines, 34 tests). The test file is
byte-identical at linux-next tip `b7f38abd` and on PR #164 (`af0ddc04`),
so the findings stand at tip and survive #164 — but the subject grew
under it: `NanoRaConfig.cpp` is +459 lines at tip (multitap table,
`raLockWithin`), none of it presented here. Deduped against the
`NanoHotkeys.cpp` review (running-set identity, launch mark, profile
loader — cited where this suite has the sibling gap, not re-raised) and
the main review's same-uid property surface.

Evidence: full read of the test, `NanoRaConfig.cpp`/`.h` (725/193
lines), the four retroarch fixtures, `nano/build/unit-closure.txt`, the
host Makefile's unit rules and `tests/run.sh`. Built the closure
standalone with ASan+UBSan (repo gtest stand-in, compat shims):
**34/34 passed** — as root in this VM, so the root-only repair test
ran; in CI it skips (finding 6). Ten subject mutations: eight stayed
green, two controls went red (prefix boundary, force-keys duplicate
append). Probe programs for the unpresented shapes in findings 3–4.

## Verdict

This is one of the stronger suites in the tree where it looks: hostile
links at file and folder level, a FIFO that must not block, a sparse
64 MiB file left alone, NUL bytes and long lines kept whole, mode and
group kept under umask 077, idempotent second rewrite by inode, exact
stale-key vector, playlist content paths moved while labels stay. The
false confidence is at the edges of that gaze: the exact key set is
never asserted, whole subject functions and tree rules are deletable
green, every input is the one canonical dialect RetroArch writes, and
the two integration tests at the end assert substrings against a
hand-copied rule that has already drifted from the shipped profile.

## Medium-high

### 1. The exact key set is never asserted; folder keys are deletable green

`parse()` (test `:44-57`) builds a last-wins map of `key = "value"`
lines, and the tests assert subsets of it. `MoveToCardPointsTheFoldersAtTheCard`
never asserts `overlay_directory` or `config_save_on_exit` from its own
fixture; the duplicate count catches a key written twice, not a key
dropped. `ShippedConfigMovesEveryInternalFolder` iterates the
*before* keys and skips empty/`default` values, so a key whose shipped
value is `""` is asserted nowhere; `MissingConfigIsReportedOrMade`
asserts 2 of the 25 keys a created config gets. Mutations, both green:
deleting `recording_config_directory` from `raDirKeys`
(`NanoRaConfig.cpp:51-67`) — empty in the shipped fixture, absent from
the other, unasserted in the created file — and deleting
`overlay_directory`. The read-back checks are self-oracles on top:
`raStaleKeys(...).empty()` after a rewrite uses the same map and keys
the rewrite used, so a key missing from both is invisible. One exact
expected map (or exact created-file text) closes the class.

### 2. Whole subject surface unpresented; tree rules deletable green

`raRemoveFileIf` (`NanoRaConfig.cpp:374`) has no test anywhere in the
tree — making its `unlinkat` a no-op stayed green, though
`NanoArcadeRemap.cpp` calls it three times to retire owned files.
`raReplaceFile` and `raMakeDirLike` are not presented here either
(replace is covered in `NanoDolphinWii_test.cpp`; make-dir only by a
stub and a Python test), and `raPart`/`raCfgDir`/`raDirKeys`/
`raConfigDirFor` are reached only indirectly. Inside what is
presented, mutations stayed green: dropping `overlays`/`filters`/
`autoconfig` from `kRaAppParts` (`:41`, only `shaders` is ever moved
back), dropping `.glslp`/`.cgp` from the tree extension list (`:321`),
tree depth 16→1 (`:101`; the tree tests are one level deep), not
skipping hidden entries (`:310`), and dropping the `/mnt/sdcard`
spelling (`:195`). `PrefixMapIsLongestFirst` asserts the back map is
sorted by length and nothing about its contents. The tree root itself
— missing, a file, a link — is never presented; `raRewriteTree`
returns void and fails silently for all three.

### 3. One input dialect: canonical lines only, and the assertion parser shares it

Every config presented is `key = "value"` with exact spacing, LF ends,
no duplicates, no comments naming keys. Probe-verified shapes the
suite never presents: an indented `  savefile_directory = ""` is left
empty (key parsed with its spaces, force-key never matches) while a
second, canonical line is rewritten — and `raStaleKeys` reports the
key missing; a comment line `# savefile_directory = "..."` is rewritten
inside the comment and stale-keys names a key literally called
`# log_dir`; an unquoted value is not moved and the force key is
appended as a duplicate; CRLF is silently normalised to LF; a
duplicate key in the input is never presented at all (which one
RetroArch honours is exactly the `NanoHotkeys` combo finding's shape).
`OtherSpellingsOfTheFolderMove` covers case in the folder name
(`retroarch`) but not in the spelling: probe shows
`/SDCARD/RetroArch/system` is *not* moved, against the header's "in
any letter case", while `/Storage/Emulated/0/...` is. A `..` component
is carried lexically into the card path (`.../retroarch/../ROMs`).
Because `parse()` only recognises the same canonical shape, even a
regression that produced indented or re-spaced lines would be
invisible to the assertions. RetroArch writes canonical lines, so
this is hand-edited and merged-card territory — which is where the
move code earns its keep.

### 4. Launch-config identity is `access()`: a directory or link counts as the config

`LaunchConfigNowLooksForTheFile` presents a regular file, a missing
file, and a card that is not mounted on the test host. Probe:
`raLaunchConfigNow` (`NanoRaConfig.cpp:545`) returns
`<dir>/retroarch.cfg` with `verifiedDir` set when that path is a
*directory*, and likewise through a symlink to elsewhere — `access(R_OK)`
is the whole check, in a file whose other entry points refuse links
and non-files by name. The suite also leans on the host: the
not-mounted case assumes `/storage/0000-NONE` is unmounted wherever it
runs, and the temp-dir case only exercises the no-volume-root path, so
mounted-but-missing is never presented against a real mount table.
Around it: `LaunchConfigSharedCases` floors at 10 of its 15 cases
(deleting five stays green) and synthesises mounts in one shape (no
`\040`-escaped mount points, which the subject's comment assumes
away); `VolumeRoot`/`RawPath` edges are unpresented — probe:
`raRawPath("/storage/emulated/0x")` is `/mnt/media_rw/emulated/0x`,
`raRawPath("/storage/self")` is `/mnt/media_rw/self`,
`raVolumeRoot("/storage/self")` is `/storage/emulated`.

### 5. The hotkey rule is hand-copied and has already drifted; integration asserts substrings

`raHotkeyRule()` (test `:405-414`) copies the shipped profile's rule by
hand: four values. `mods/hotkeys/retroarch.json` at base has six —
`input_disk_eject_toggle` and `input_disk_next` are missing from the
copy — so the suite would stay green if provisioning dropped exactly
the disc keys, and nothing ties the copy to the profile. The two
Linux-host tests (`:793-826`) assert existence and substrings: the
arcade remap contains `input_libretro_device_p1 = "517"` somewhere,
the sidecar contains `kof98.rmp` somewhere; exact remap text, the
choices file, a second run's idempotence, a user's own remap being
kept, and an unknown game/core are all unpresented.
`ProvisionTurnsMameProfilesOnThroughTheHostsPaths` runs the whole
`provisionWith` orchestrator and asserts one file; everything else it
wrote (or clobbered) in the scratch HOME is unasserted, and the D1
once-record — profiles turned off again by the user stay off — is not
asserted here (the migration itself is `NanoMameProfiles_test.cpp`'s).
The fake host's running set only ever names `com.retroarch.aarch64`,
the `NanoHotkeys` review's three-answers gap in fixture form.

## Medium

- **Root-only repair never runs in CI.**
  `RepairGivesRootsFileToTheFoldersOwner` `GTEST_SKIP`s when not root,
  and `RepairLeavesFilesNotOwnedByRootAlone`'s main assertion is
  conditional on the same; CI runners are not root, so the owner-repair
  happy path is exercised only where a developer runs it as root (as
  here). The group-keep half of `RewriteKeepsTheFilesModeAndOwner` is
  likewise conditional on a second group existing. Hardlink
  (`st_nlink > 1`), root-owned folder, and mode-repair (`| 0600`)
  shapes of `raRepairOwner` are unpresented anywhere.
- **Errno shapes asserted as booleans.** Link, FIFO and huge-file
  rewrites assert only `false`, not the documented `ELOOP`/`EINVAL`/
  `EFBIG`; create-over-dangling-link, create race (`EEXIST`), parent
  is a file, read-only folder, relative path with no slash, and
  trailing-slash paths are unpresented. `raEditFile`'s edit-returns-
  false (no change, inode kept) and edit-to-empty are unpresented.
- **Heal asserted by subset.** `fixed` is checked non-empty and
  containing `savefile_directory`, never exact; heal toward the
  defaults (`dir == ""`), a config with the user's own non-internal
  folders, and heal of a link/huge file are unpresented.
- **Boundaries sampled once.** Huge is 64 MiB against a 16 MiB cap
  (exact-boundary and grew-while-read unpresented); the long line is
  6,000 bytes, under the 16 KiB read chunk it is meant to stress.
- **Helpers ignore I/O failure.** `writeFile`/`readFile`/`copyFile`
  (test `:36-40`) report nothing: a missing `notes.txt` fixture makes
  the tree test compare two empty strings and pass; `TempDir` failure
  yields paths like `/retroarch.cfg`; `LinuxHost`'s `mkdir`s are
  unchecked. `kv["key"]` default-inserts `""`, so a missing key and an
  empty value are the same assertion.
- **Where it runs.** The program needs OpenSSL/zlib headers only
  through its closure (`NanoHotkeys` and friends), so it is absent
  from `check-unit-0` and the reduced local set; in `check-unit` a
  missing header prints SKIP and still exits 0. It does run in CI's
  nano mode (headers installed) and in the Android presubmit module.
  No per-program test-count floor exists in the runner; totals only.
- **Fixture drift.** `retroarch_shipped.cfg` is a hand-cut 55-line
  extract of the payload config, not generated from it; a payload
  change that adds a folder key is invisible until someone re-cuts it
  (and finding 1 shows the cut already hides two keys).

## Cleared

- Hostile filesystem shapes: link in the config's place, linked
  folder, link inside the tree, FIFO (fork + alarm, so a hang fails
  rather than stalls), sparse huge file, NUL bytes, mode/group kept
  under umask 077, unchanged file left by inode, second rewrite a
  no-op by inode.
- Move semantics: default/empty folder settings filled, box art and
  app folder stay, look-alike user folders stay (`RetroArchCheats`),
  other spellings move, card-to-card tree rewrite including core
  options and playlist content paths with labels untouched, exact
  stale-key vector, created config mode 0660.
- Controls: removing the prefix boundary check fails 2 tests;
  removing the force-keys seen-check fails 6. The suite does bite
  where it looks.

## Refactors, in leverage order

1. Assert exact key sets: one exact expected map for the move, exact
   created-config contents, exact `fixed` for heal — kills the
   deletable-key class and the stale self-oracle.
2. Present the unpresented surface: `raRemoveFileIf`, `raMakeDirLike`,
   tree depth/hidden/extensions/root shapes, app-parts beyond shaders,
   `/mnt/sdcard`; assert the back prefix map's contents.
3. A second input dialect: indented, commented, unquoted, duplicate,
   CRLF, uppercase-spelling and `..` lines, with the intended outcome
   named per shape; make `parse()` fail on lines it cannot read
   instead of skipping them.
4. Launch-config identity: directory/link/unreadable config presented,
   shared-cases floor raised to the case count, escaped mount points
   in the TSV.
5. Load the hotkey rule from `mods/hotkeys/retroarch.json` (or assert
   the copy equals it); exact remap/sidecar text and a second-run
   assertion for the Linux-host tests.
6. Run the repair test where it can run (root in CI container or a
   fake-owner seam), and assert errnos, not booleans.

## Gaps

No device run; RetroArch's own duplicate-key/comment semantics taken
from the config format's shape, not RetroArch source. The Java mirror
check (`NanoRetroArchConfigCheck.java`) was read, not run. Tip's +459
subject lines (multitap, `raLockWithin`) were noted by diff, not
reviewed; whether tip tests elsewhere present them was not checked.
Mutation set is eight green / two red, chosen, not exhaustive.
