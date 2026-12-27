# Adversarial review: `nano/test/unit/NanoArcadeRemap_test.cpp`

Queue base `373eaef6` (616 lines, 21 tests). Byte-identical at linux-next
tip `14b93135`, as are the subject `nano/NanoArcadeRemap.cpp` (603 lines,
still in the queue below this file) and its header; all findings stand at
tip. Review only; no fixes.

Evidence: full read of the test, subject and header, the production caller
(`NanoHotkeys.cpp` `arcadeRemapWith`), and the CI harness entry in
`tests/unit/test_nano_units.py`; standalone ASan+UBSan build from a base
extract against the repo gtest stand-in, **21/21 passed**; eight subject
mutations, **all eight stayed green**. Deduped against the
NanoButtonMapArcade test review (stale fixture excerpts vs the shipped
`mods/buttonmap-arcade/*.tsv` tables — the same 43/34/22-line fixtures are
used here and that finding is not re-raised), the NanoButtonMapArcade
subject review, and the NanoOwnedFiles/NanoRaConfig reviews.

## Verdict

One of the better runner suites in the queue: exact wanted texts/keys/values
per core and setting, the permutation completion in `buttonRemap` pinned by
the two-button case, the player's files respected at all three remap levels,
RetroArch's save-on-exit modelled and shown kept/deleted/reset correctly,
the record following the remap folder to the card plus the legacy full-path
key, the player's device type winning from all four settings layers, the
>1 MB config, and the unrecorded write taken back. The gaps are the harness
pin list, the production caller's own inputs (never presented in the shapes
production passes them), and a set of decision branches that are deletable
green.

## Medium-high

### 1. The CI harness name-pins 16 of the 21 tests — the five unpinned are the newest safety tests

`test_arcade_remap` in `tests/unit/test_nano_units.py` asserts
`[       OK ] ArcadeRemap.<name>` for 16 names; the suite has 21 tests. The
five not pinned are `MortalKombatUnderMame2003PlusIsLeftAsItIs`,
`RetroArchSaveValues`, `StillThimsysAfterRetroArchSavesItAgain`,
`RetroArchSaveWithTheSettingsInForce`, and `UnrecordedWriteIsTakenBack` —
i.e. the save-on-exit ownership behaviour and the unrecorded-write rollback,
the parts where a regression deletes or keeps the player's file wrongly.
The harness's only count check is the regex `\n\d+ tests, 0 failed\n`, so
deleting any or all five (or a future test added without updating the list)
stays green in CI. There is no count floor in the test file either.

## Medium

### 2. The production caller's inputs are never presented in production shape

`arcadeRemapWith` (`NanoHotkeys.cpp`) builds the `Launch` with
`l.neo = neoLayoutFrom(property)`, `l.raw = ra.raw` (the `~/`-style path
mapping), and `l.raConfig`/`l.defaultCfg`/`l.defaultCfgDir` from the
platform's file discovery. The suite presents none of those shapes:
`neoLayoutFrom` is never called (mutation: always return `kMini` — green,
so a broken `"classic"` parse would silently give every Classic user the
mini layout); `Launch.raw` is always unset, so every runner test runs the
identity path mapping and the Linux raw-path seam is unexercised here;
`raConfig` is always set and always exists, so the `defaultCfg` fallback,
`rgui_config_directory`/`input_remapping_directory` being `"default"` or
absent, and a missing `retroarch.cfg` (defaults: remaps on) are all
unpresented. The `Folder` fixture always writes a complete, well-formed
config naming both directories.

### 3. Four decision branches are deletable green

Mutation-verified, each leaving 21/21 green:

- The 6-button-fighter fallback `(g.buttons == 6 && g.punchKick)` in
  `wantedRemap` — only the `sf6` profile route to device 769 is presented;
  `GameFacts.buttons` and `punchKick` are never asserted in `Facts` either,
  so the label-scanning that feeds the fallback is unpinned end to end.
- Fight pad under libretro MAME being Auto — the menu cycle is pinned
  (`nextChoice`/`shownChoice`), but `wantedRemap` itself is never called
  with `kFightPad` for `mamearcade`; giving it a device write stays green.
- The content-folder `.opt` arm of `mameProfilesOn` — only `MAME.opt` and
  the per-game `.opt` are presented; the `game_specific_options=false` and
  `global_core_options`/`retroarch-core-options.cfg` arms are likewise
  unpresented.
- `auto_overrides_enable` — forcing overrides always-on stays green, so a
  player who turned overrides off would still have an override's device
  type (or analog/turbo values, via `inForce`) treated as in force,
  unpinned.

### 4. The choice store is presented in one dialect

`ArcadeLayoutChoice` covers set/get/remove/cycle on a store the suite itself
wrote. Unpresented: a corrupt or non-object JSON store, a non-string value,
an unknown choice id (mutation: `choiceFrom` mapping unknown ids to Fight
pad — green), duplicate keys, other games' entries surviving a write (only
the removed key's absence is checked), the empty-set refusal, the
20,000-entry cap, and the header's mode-0600/atomic-replace claims
(mutation: write mode 0644 — green). `choiceId`/`choiceLabel` are pinned
for Fight pad only.

### 5. RetroArch's save-on-exit is one hand-written dialect

`raResave` models RA 1.22.2's save as the author understood it: always
exactly 5 ports, sorted keys, every turbo key, button keys only where the
test injects them. `setsOnly`/`raSaveValue` are therefore verified against
the model, not against RetroArch: other `input_max_users` values (1, 16),
a save that also writes identity button keys or analog-axis keys, and
duplicate keys in the file (`parseCfg` is last-wins; a file with the
player's value first and Thimsy's second reads as Thimsy's) are all
unpresented, as are the other `parseCfg` dialects (unquoted values, CRLF,
comments, whitespace) across every file the runner parses. The `inForce`
layering for a re-save is presented from `retroarch.cfg` plus a core
override only; folder/game override values feeding `setsOnly` are not
(the four-layer presentation in `PlayersDeviceTypeWins` covers the device
key, not the re-save values).

## Medium-low

### 6. Failure and identity shapes are sampled once each

`Ran::kFailed` is presented only via the sidecar being a folder. Write,
mkdir and delete failures (read-only remap folder, the library folder being
a file, the game path being a directory) are unpresented, as are the
identity shapes the runner's `lstat` logic distinguishes: a symlinked game
file, a FIFO, a folder/core remap that is a directory. Ownership identity
is one shape: `ownsRemap`'s hash branch does not check the record's owner
(the values branch does), and no test presents another owner's record with
a matching hash, an empty-values record, or `removeOwned` meeting a record
whose file is already gone (ENOENT) or has become the player's (ECANCELED)
— the two arms that forget the record — or another owner's records
surviving a reset.

### 7. `buttonRemap`/`retroPadId`/`Facts` edges

`retroPadId` is pinned for b/x/r3 and one unknown; swapping the `l2`/`r2`
names in `kPadNames` stays green (mutation-verified), and
select/start/d-pad/l3 ids are never named. `buttonRemap` never sees
duplicate core ids, a `"-"` placeholder id, an unknown target name, or an
out-of-range target key — the guards for all four are deletable. `Facts`
asserts `cls` only for neogeo and never `set`, `buttons` or `punchKick`;
ROM-path shapes (`.7z`, uppercase extension, no extension, clone sets) are
unpresented here. `Plan` covers the main arms but not
folder/core-plus-owned-game combinations beyond the runner tests.

## Cleared

Exact device/button wanted texts with keys/values/text consistency; the
permutation completion (deleting it would fail the two-button sent-count
check); player's game/folder/core remaps never overwritten and Thimsy's
game file deleted when theirs appears, record forgotten; hash-mismatch file
left alone by launch and reset; mini/Classic setting change rewriting and
removing; profiles-off per-game `.opt` removing the file; nothing while
RetroArch runs, then written once closed, with the `why` strings; remaps-off
including past 1 MB; reset taking only owned files; record key following
the folder move and the legacy full-path record being read and re-keyed;
player's device type winning from cfg/core/folder/game layers, device `1`
not counting, button keys unaffected; Mortal Kombat left as-is including
no file written.

## Gaps

No device or real RetroArch run; the save-on-exit dialect is assessed from
the test's own model and header comments, not from RetroArch source.
Mutations were eight named subject edits, not exhaustive. Fixture-table
staleness is the already-filed NanoButtonMapArcade-test finding. The
subject file itself (`nano/NanoArcadeRemap.cpp`, 603 lines) is still in
the queue and not reviewed here.
