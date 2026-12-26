# Adversarial review: `nano/NanoArcadeRemap.cpp`

Queue base `373eaef6` (603 lines). Byte-identical at linux-next tip
`14b93135`, as is its header; all findings stand at tip. Review only; no
fixes.

Evidence: full read of the subject and header, the production caller
(`NanoHotkeys.cpp` `arcadeRemapWith`), the ownership sidecar and RA-config
helper contracts, and the shipped `mods/buttonmap-arcade/fbneo.tsv`;
standalone ASan+UBSan probe from a base extract driving `beforeLaunch`
against the shipped fbneo table, plus `setChoice`/`setsOnly`/
`wantedRemap`/`buttonRemap` probes. Deduped against the
NanoArcadeRemap_test review (harness pin list, unpresented caller shapes
and decision branches, choice-store and save-on-exit dialects as test
gaps, the hash branch's missing owner check, duplicate-key parsing — not
re-raised), the NanoButtonMapArcade subject/test reviews, and the
NanoRaConfig/NanoOwnedFiles reviews.

## Verdict

The shape is right and the ownership discipline is unusually careful:
pure decisions (`gameFacts`, `wantedRemap`, `planRemap`, `setsOnly`)
shared in `[core]`, a thin POSIX runner, the player's game/folder/core
remap and device type winning, writes recorded in the sidecar with hash
plus values so RetroArch's save-on-exit does not hand the file over, an
unrecorded write taken back, bounded no-follow reads. The weaknesses are
identity aliasing between the three remap levels, and every "cannot read
it" path collapsing into "it is not there / defaults apply" — including
for the one store this file owns outright.

## Medium-high

### 1. A ROM in a folder named after itself makes the writer alternate write/delete, so the remap is absent on every second launch

`beforeLaunch` builds the game file as `remaps/<lib>/<stem>.rmp` and the
content-folder file as `remaps/<lib>/<contentDir>.rmp`, then tests
`ex.folder` by `lstat` on the latter with no check that it is a
different file from the game file. When the ROM sits in a per-game
folder named after the set — `roms/kof94/kof94.zip`, a common layout —
the two paths are the same file: Thimsy's own game remap is read back as
"the player's folder remap", `planRemap` returns `kDelete`, and the
next launch writes it again. Probe-verified against the shipped fbneo
table over four launches: wrote, deleted ("the player's folder or core
remap wins"), wrote, deleted — the game launches with the mini layout
only on alternate launches, and the log blames a player file that does
not exist. The same aliasing applies when `stem` equals the library
name (game file = core file). The folder/core existence tests need to
exclude the game path itself (and a folder/core file that is Thimsy's
own record should not count as the player's either).

## Medium

### 2. A symlinked (or unreadable, or >16 MiB) retroarch.cfg / override / .opt is read as absent, so defaults apply and the write goes to the default folder

Every settings read goes through `readSmall`, which is `O_NOFOLLOW` and
returns false alike for missing, link, not-regular, too large and
unreadable; `beforeLaunch` then proceeds on an empty config:
`auto_remaps_enable` defaults on, `rgui_config_directory` and
`input_remapping_directory` default to the platform folders, the
player's device type in an override is not seen, and
`mameProfilesOn` falls through to the next `.opt` layer when the
per-game file is a link. Probe-verified: a symlinked `retroarch.cfg`
containing `auto_remaps_enable = "false"` and its own remap directory
was ignored entirely and the remap was written into the default folder
anyway. On Linux — this file is `[core]`, shared — a symlinked
RetroArch config is an ordinary dotfiles arrangement, and RetroArch
follows the link. The asymmetry is the tell: a symlinked game remap
stands the writer down (safe), but a symlinked config makes it act on
invented settings. "There but unreadable" needs to stand down, as the
ownership sidecar already does, not default.

### 3. A corrupt choices store is silently destroyed by the next `setChoice`

`loadChoices` maps every failure — truncated/corrupt JSON, non-object,
>1 MiB, a symlink — to an empty object, and `setChoice` then rewrites
the whole file with only the new entry. Probe-verified: a truncated
store holding two games' choices read back as Auto for both, and one
`setChoice` for a third game replaced the file with that entry alone;
the other choices are gone with no log line (the menu caller also
ignores `setChoice`'s return and shows the new label regardless). This
is the one file this module owns outright, and it gets the opposite
treatment from the sidecar next door, which is never replaced when it
cannot be read precisely so a bad read cannot lose what it holds. A
symlinked choices file is likewise replaced by a regular 0600 file via
the rename, abandoning the link target.

### 4. Button-key remaps ignore the player's device type; only device writes stand down

The "player's device type wins" guard applies only when the wanted
write is itself `input_libretro_device_p1`. A wanted button remap is
written regardless of a device type the player set in retroarch.cfg or
an override, even though the button keys were computed from `coreIds`
for one assumed device (MAME 2003-Plus device 1, FinalBurn Neo
Classic). A MAME 2003-Plus Neo Geo game with the player's Fightstick
(257) or 6-Button (769) device in an override gets mini-layout button
keys layered over a device whose button numbering they were not derived
from. The header states the rule for Auto device types only, so this
may be a deliberate scoping — but the composition is nowhere reasoned
about, and the log says only "wrote … (Neo Geo: the NEOGEO mini
layout)".

### 5. `parseCfg` misreads hand-edited dialects, in both directions

A value with a trailing comment — `auto_remaps_enable = "false" #
mine` — parses to `"false" # mine`, which is not `"false"`, so remaps
are treated as on; the same shape in a remap file makes `setsOnly`
false (probe-verified), so a file that is otherwise exactly Thimsy's
plus a comment becomes the player's and the writer stands down for
good. A comment indented before the `#` becomes a key, single-quoted
values keep their quotes, and booleans are recognised only as the exact
strings `"true"`/`"false"`. RetroArch writes the canonical form, so
this only bites hand-edited files — which are exactly the files whose
owner's intent the writer is trying to respect.

## Medium-low

### 6. Fight pad on the Neo Geo PCB sets writes a device that changes nothing, and a missing layout writes nothing silently

For `ms5pcb`/`svcpcb`/`kf2k3pcb`, `modernIsClassic` is true — Modern
(517) reads the buttons where Classic does — yet `wantedRemap` with
`kFightPad` still writes device 517 (probe-verified), so the menu's
"Fight pad" choice is a no-op for exactly the sets the Auto path
special-cases, with a log line claiming the Modern device was applied.
Conversely, when the table's layout name has no header entry (table
drift) or `coreIds` is shorter than the target, `buttonRemap` returns
empty, `buttons()` leaves `w.write` false, and the launch proceeds with
no remap and no `why` — indistinguishable from "nothing needed".

### 7. `removeOwned` forgets the record when it cannot verify the file, and `forgetFile` failures are ignored throughout

On `ECANCELED` — the file no longer verifies as Thimsy's, which with
the default empty `inForce` includes every RetroArch-resaved file whose
turbo/device values were non-default in force — `removeOwned` drops
the sidecar record, so a later reset that could verify it has nothing
left to guard; the file becomes the player's permanently as a side
effect of a reset that deleted nothing. In `beforeLaunch`, both
`forgetFile` calls (delete path and legacy-key cleanup after a write)
ignore their return, so a stale full-path record can survive beside
the new keyed one and be acted on by a later `removeOwned` pass.
`removeOwned` has no caller yet, which caps the severity.

### 8. The choices store has no lock and a fixed temp name

`setChoice` is a read-modify-write over `path + ".nanotmp"` with an
initial `unlink`, taken under no lock — the RA config lock the caller
holds covers `beforeLaunch`, not the menu's `setChoice` before it.
Two Nano processes (home and overlay) toggling different games can
lose each other's entry, and can unlink each other's temp file
mid-write so one rename fails or installs the other's text. The
rename is also not followed by a directory fsync, so the "replaced
atomically" claim does not survive power loss on the card/internal
storage this targets.

### 9. `buttonRemap` with duplicate core ids silently drops a target

When two game buttons read the same RetroPad id, the second target is
skipped (`ids.count(id)`), and the permutation completion then pairs
the freed slot arbitrarily: probe `coreIds = {y, y}`, targets
`1->b, 2->x` yields `b->y, y->b` with `x` untouched, so game button 2
is not on `x` and nothing reports the shortfall. Shipped tables may
never duplicate an id, but the guard's failure mode is a quietly wrong
layout rather than no remap.

## Cleared

Player's game/folder/core remap never overwritten, Thimsy's deleted
when theirs appears; ownership by hash or by values-plus-RA-save, with
the record key following the remap folder across the card move and the
legacy full-path record read; unrecorded write rolled back; Auto
device type standing down to the player's from all four settings
layers; nothing while RetroArch runs; remaps-off honoured including
past 1 MiB; Mortal Kombat left as-is; the permutation completion
keeping every button reachable in the non-duplicate case; bounded
reads, no link followed on the write/delete paths (`raReplaceFile`/
`raRemoveFileIf` predicates re-checked at the file); the set name in
the written comment is restricted to `[a-z0-9_]` by `arcadeKey`, so no
comment injection into the `.rmp`.

## Gaps

No device or real RetroArch run; whether RetroArch's own parser
accepts trailing comments after quoted values (finding 5) is assessed
from the canonical form it writes, not from RetroArch source. Symlink
prevalence on the Android storage paths is not measured; the Linux
shared-core case is the stated concern. Probes were named shapes
against the shipped fbneo table, not the full test suite re-run.
