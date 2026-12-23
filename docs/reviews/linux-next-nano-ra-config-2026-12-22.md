# Adversarial review: `nano/NanoRaConfig.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (725 lines). Current `linux-next` tip
`b7f38abd` grows the file to 1,176 lines: the multitap table writer,
`raLockWithin`/a bounded-wait `RaConfigLock` constructor, and an optional
non-durable mode for `raReplaceFile`. The base rewrite, edit, launch-config,
MAME-migration and core-options paths are otherwise unchanged, and the
default `RaConfigLock` still behaves as at base, so the findings below stand
at tip. The tip-only multitap writer was noted by diff, not reviewed here.

Deduped against the `NanoRaConfig_test.cpp` review (canonical-dialect-only
parsing, indented/commented/unquoted/duplicate lines, alias letter-case,
launch-config directory/link identity, `raRawPath`/`raVolumeRoot` edges —
cited where relevant, not re-raised), the `NanoDolphinWii.cpp` review
(`raReplaceFile`/`raRemoveFileIf` guard-then-rename/unlink race), the
`NanoHotkeys.cpp` review (running-set snapshots, provisioning lock waits),
the `NanoProvisionFile.cpp` review (its separate fail-closed lock and
no-link target opener), and the main review's same-uid property surface.

Evidence: full read of the subject and header at the exact base blob,
base/tip diff, and the base callers that give it reach (`NanoHotkeys.cpp`
MAME/core-options steps, `NanoProvisionFile.cpp`, `NanoOwnedFiles.cpp`,
the folder-move/heal/launch callers in `NanoMenuPS3Folder.cpp`, arcade
remap, ROM seed, disc index, SD move). No build, probe or device run: a
local execution-risk check barred compiling or testing checkout content,
so this is static review of connector-read text.

## Verdict

Medium-high. The filesystem core is unusually careful for this tree:
dirfd-anchored opens, `O_NOFOLLOW` on the file and its immediate folder,
`O_NONBLOCK` so a FIFO cannot stall root, a 16 MiB cap enforced while
reading as well as before, owner/group/mode carried onto the replacement,
prefix-boundary path mapping, and playlist labels left alone. The problems
are around that core: paths taken from RetroArch's own config are trusted
as write roots for a more privileged process, the lock that is supposed to
serialise all of this fails open and is split inconsistently across the
API, the tree rewrite reports nothing and bounds nothing, and "verified"
launch config means verified for root, not for RetroArch.

## Medium-high

### 1. Config-named folders are unvalidated write roots

`raConfigDirFor` (`:633-639`) returns whatever `rgui_config_directory`
names — relative, `..`-laden, or any absolute path — with only trailing
slashes trimmed. `mameOptFor` appends `MAME/MAME.opt` to it;
`coreOptFor`'s non-global branch appends `<library>/<library>.opt`, and
its global branch returns `core_options_path` verbatim once it is absolute
(`:649-657`). `safeFileName` validates only the library component. The
`raw` seam translates spellings (`raRawPath`, Linux `~/` expansion); it is
not a confinement check, and no caller adds one: `coreOptionsIfUnset`
makes the parent and core folders with `raMakeDirLike` and calls
`provisionFile` on the result, and `migrateMameProfiles` edits the MAME
path through `raEditFile`.

So a `retroarch.cfg` that names `rgui_config_directory =
"/data/system/gammaos/hotkeys"` (or a Linux equivalent under Nano's own
state, or `../../` from wherever Nano's cwd is) directs Nano — root on the
firmware, outside the game jail on Linux — to create folders and write
core-option files there, with new files chowned to the destination
folder's owner (`editAt`, `:160-182`). `core_options_path` is worse: it
names the file itself, so provisioning adds its ifUnset keys to, or
creates, an arbitrary absolute file. RetroArch's config lives on shared
storage or the card in exactly the configurations this file exists for,
writable by the same-uid processes the main review already flagged; the
config is data, but here it selects where a privileged writer writes.
RetroArch itself would only write there as its own uid. The fix is a
root policy in `raConfigDirFor`/`coreOptFor`: absolute after `raw`, no
`.`/`..` components, and under the platform's RetroArch/storage roots —
or an explicit caller-supplied allowlist, since only the caller knows
which roots are legitimate on its platform.

### 2. The config lock fails open, and the API splits it three ways

`RaConfigLock` (`:329-335`) has no status: if the lock file cannot be
opened (missing `/data/system`, a planted link, permissions) or `flock`
fails (including `EINTR`), construction succeeds unlocked and every caller
proceeds. The header admits this for host tests, but production takes the
same path — on Linux the Android literal `/data/system/gammaos-hotkeys.lock`
may not exist at all, making every "locked" rewrite on that platform
unlocked. The provisioning caller implements the opposite policy by hand
(open/flock failure returns without writing), so the two halves of the
same critical section disagree about what lock failure means. Tip's
bounded-wait constructor reports busy to callers that ask; the default
constructor every base caller uses is unchanged.

Around that, the locking contract is per-function folklore:
`raRewriteFileEx`/`raRewriteTree` take the lock themselves;
`raReplaceFile`/`raRemoveFileIf`/`migrateMameProfiles` require the caller
to hold it; `raEditFile`/`raMakeDirLike`/`raRepairOwner` say nothing, and
the SD-move caller uses `raEditFile` with no lock in sight. A caller that
holds the lock across a composite operation and then calls
`raRewriteFileEx` deadlocks on its own flock (separate open file
description, same process). `raHealConfig` shows the seam from the other
side: stale-check unlocked, then rewrite under a fresh lock, so the
`fixed` list describes a snapshot the rewrite may not have seen, and a
config that becomes stale between the two is left for the next heal.
One lock type with a checked result, taken by every entry point or by
none (with the composite operations restructured to match), closes the
class.

### 3. `editAt`'s fixed temp name and missing compare-and-swap

Every edit writes `<name>.nanotmp` in the target folder, starting with an
unconditional `unlinkat` of that name (`:171-173`). A user's or another
tool's file that happens to carry that name is deleted; two unlocked
writers of the same file (finding 2 makes that reachable) delete and
recreate each other's temp, and one can rename the other's text into
place or fail `EEXIST` after doing the work. The fresh-create guard is a
check-then-rename (`:186-187`): a file created between the `fstatat` and
the `renameat` is overwritten despite the "made meanwhile" comment —
`renameat2(RENAME_NOREPLACE)` is the atomic form. For existing files
there is no identity or content re-check between read and rename at all,
so a RetroArch exit-save or user edit landing during the rewrite is
silently replaced by text derived from the stale read. The
`NanoDolphinWii` review filed this for the `may()` guards in
`raReplaceFile`/`raRemoveFileIf`; it is the same root in `editAt`, so it
also covers `raRewriteFileEx`, `raEditFile` and the MAME migration, whose
callers' running-checks are snapshots (Hotkeys review). A unique temp
name (`O_TMPFILE` where available, else pid/random suffix with `O_EXCL`
retry) plus a dev/inode/mtime-or-hash re-check before rename is the fix.

Durability and metadata are the quieter half: the temp file is fsynced
before `fchown`/`fchmod` and never after, and the folder is never fsynced
after rename, create or unlink, so a crash can resurrect the old config,
lose the new one, or keep the rename with root ownership — the exact
failure `raRepairOwner` exists to clean up. Rename also drops everything
except owner/group/mode bits: xattrs, ACLs, SELinux label (the new file
takes the folder's default), hard-link identity and timestamps. For
app-folder configs the label is usually the folder's anyway; for the
arbitrary paths of finding 1 it is another way the write is not the
in-place edit the header describes.

### 4. `raRewriteTree` reports nothing, bounds nothing, crosses boundaries

The tree rewrite returns `void` and discards every `editAt` result
(`:303-325`, `:432-436`). The folder-move caller checks the two main
configs for stale keys, then rewrites `config/` and `playlists/` trees
and reports success regardless: a preset, core-options file or playlist
that is a link, over 16 MiB, unreadable, or on a full card keeps naming
the old folder, the move finishes, the property switches, and nothing
anywhere records which files were left behind. There is no count, byte or
time budget either — every `.cfg`/`.opt`/preset/playlist under the tree
is read whole and fsynced if changed, all under the config lock, so a
card folder with very many or very large matching files stalls every
other provisioning and launch path behind it (the Hotkeys review's
unbounded-wait finding, with this as a holder). Traversal identity is
name-based: entries are `fstatat`-checked, then opened by name, so a
directory swapped between listing and `openat` is rewritten in the
original's place; mount points and bind mounts inside the tree are
followed (only symlinks are refused), so the rewrite can cross into
another filesystem the move never named. Hidden entries are skipped
unconditionally, so a dotfile config or a `.hidden` core folder keeps old
paths by design but also by silence. Returning a result (rewritten /
failed / skipped counts with first errors), a work budget, and refusing
to cross device boundaries would make the move's success claim mean
something.

### 5. "Verified" launch config is verified for root, not RetroArch

`raLaunchConfigNow` (`:545-563`) decides the card config is usable with
`access(..., R_OK)` as root. Root reads mode-0000 and root-owned-0600
files fine; RetroArch cannot. A card `retroarch.cfg` left root-owned by
an earlier rewrite, a copy, or a restore therefore passes verification,
is published through `sys.gammaos.retroarch.cfg_dir` for
system_server's launches, and RetroArch starts on defaults and fails to
save — the failure mode the heal/repair machinery exists for, except
`raRepairOwner` is only ever applied to the default config, never the
card one. The test review already filed directory/symlink counting as
the config; owner/mode readability for the app uid is the same check
missing its subject. Mount identity is likewise path-only
(`raMountListed`, `:515-531`): any mount at `/storage/<vol>` — bind,
overlay, a stale FUSE — counts as the card, and the answer races the
unmount it is trying to observe. Checking regular-file identity plus
owner/mode against the RetroArch uid (or repairing the card config's
owner the way the default's is repaired) is the fix.

### 6. One-time MAME migration records partial completion as done

`migrateMameProfiles` (`:685-722`) skips a config it cannot read
(missing, link, over cap, permission) without recording why, collects
`MAME.opt` paths only from configs it could read, and records the
migration done once at least one options file existed and none failed.
So: default config readable with a `MAME.opt`, launch config on a card
that is out or unreadable — done is recorded, and the card's `MAME.opt`
is never migrated when it appears. The mirror case is the same: one
folder has `MAME.opt`, the other does not yet (MAME never ran under that
config), and the later-created file keeps `disabled` forever, because
the sidecar says the one-time change already happened. This is the
TriggerPins review's record-on-partial shape in this file's own
migration; the header's "recorded once at least one file was there"
states it as intended, but the consequence is that which folder the user
happens to have used first decides whether the other ever gets profiles.
Recording per-config-folder completion, or not recording while a named
config was unreadable/absent, keeps the once-only promise to the user
without spending it on a folder that was never seen. `coreOptFiles` has
the softer sibling: any config read error is treated as "RetroArch's
defaults" (`:676`), so an unreadable config silently redirects core
options to the default folder; that one at least retries every run.

## Medium

- **`raMakeDirLike` success does not mean the folder is usable.**
  Existing directory: returned as-is, owner/mode never repaired, so a
  root-owned 0700 folder from an earlier partial run locks RetroArch out
  forever while every caller logs success. `mkdirat` racing another
  creator returns 0 on `EEXIST` without checking the winner is a
  directory at all (`:396-397`) — a file or link planted in the window
  is success. After creating, the folder is reopened by name, so a swap
  in between gets the swapped directory chowned/chmodded to the parent's
  owner/mode; and if `fstat` on the new folder fails, the error is
  dropped and 0 returned (`:405-410`). Setgid on the parent is not
  carried over.
- **`raRepairOwner` reports success it did not achieve.** The mode repair
  is `(void)fchmod` (`:499`): owner changed, mode still 0000, returns
  true, and the one-shot caller never retries. It also trusts the
  parent folder's owner as the rightful owner without checking that
  owner is RetroArch's uid, and does not fsync the change.
- **Parser cost and span.** `raStaleKeys` dedupes by linear search over
  the stale vector (`:455`), so a 16 MiB config with many distinct stale
  keys is quadratic in the root UI/heal path; `mapValue` re-derives
  `storageSpelling(map[i].first)` and allocates per line per map entry.
  `cfgLine` takes the first quote to the last quote on the line
  (`:231-239`), so a line with a second quoted string — a trailing
  comment, a shader parameter — has the whole span treated as the path
  value and rewritten as one. Playlist rewriting recognises only
  `path`/`scan_content_dir`/`scan_dat_file_path`: a `core_path` under
  the moved folder stays stale, and JSON-escaped slashes
  (`\/storage\/...`) never match, despite the header's playlist claim.
- **One RetroArch package is baked into shared code.** Every path
  constant names `com.retroarch.aarch64`, while the Hotkeys caller
  treats `com.retroarch` and `ra32` as first-class running packages.
  With either of those installed, folder moves, heal, launch config and
  repair all operate on the aarch64 package's folders. The Android
  literals (`/data/user/0/...`, `/storage/emulated/0`, the lock path,
  the heal props) live in this shared file with the platform seam
  covering only the `raw` translation — the architecture pattern the
  XMB review already noted, with this file as one of its sources.
- **`raPrefixMap` ordering and spelling.** The sort is by prefix length
  only and unstable, so equal-length overlapping prefixes (case or
  spelling variants of one folder) resolve in unspecified order; a
  location with a trailing slash produces double-slash keys that
  canonical config values never match. The alias/case gaps themselves
  are the test review's finding 3, cited not re-raised.

## Cleared

- Final-component and immediate-folder symlink refusal, FIFO
  non-blocking, regular-file check, and the 16 MiB cap enforced during
  the read (grown-while-reading included) — the hostile-filesystem core
  is right, and the test suite pins it.
- Owner/group/mode preservation on rewrite, 0660 creation with the
  folder's owner, unchanged files left by inode, prefix-boundary
  matching (`RetroArchCheats` does not move), box-art identity entry
  stopping the map, force-keys filling empty/`default` while keeping the
  user's own folders.
- Playlist content paths move while labels stay; stale-key reporting
  matches the rewrite for canonical configs; mount listing is exact
  path equality, not substring.
- `safeFileName` refuses separators, control characters, `.`/`..` and
  over-long library names; `mameProfilesOn` preserves line order, line
  ends and every other line; exact-duplicate options files are deduped
  in both migrations.
- `raRemoveFileIf` refuses non-regular files and reports `ENOENT`
  distinctly; `raReplaceFile` refuses to write over a link, FIFO or
  over-cap file (the guard race itself is the Dolphin review's).

## Refactors, in leverage order

1. A write-root policy for config-derived paths (finding 1): validated
   absolute, no dot components, under caller-named roots, applied in
   `raConfigDirFor`/`coreOptFor`/`mameOptFor` so every caller inherits it.
2. One checked lock (finding 2): construction reports held/busy/failed,
   failure is fail-closed in production, and the API either always takes
   it or never does — composite operations restructured accordingly.
3. `editAt` hardening (finding 3): unique temp name, `RENAME_NOREPLACE`
   for creation, identity/content re-check before rename, folder fsync,
   metadata fsync after chown/chmod.
4. `raRewriteTree` returns a result with counts and first errors, takes
   a work budget, and stays on one device (finding 4); the move caller
   surfaces partial rewrites instead of switching the property over them.
5. Launch-config verification against RetroArch's uid/mode, or owner
   repair for the card config as for the default (finding 5).
6. Per-folder migration records (finding 6), and `raMakeDirLike` /
   `raRepairOwner` reporting only success they verified.

## Gaps

Static review only: no build, probe or device run (execution-risk check
on the checkout), so race windows and filesystem behaviours (FAT/exFAT
chmod/fsync semantics, FUSE mount shapes, SELinux relabelling on rename)
are reasoned from the code, not observed. RetroArch's own duplicate-key
and comment semantics are taken from the config format's shape, as in
the test review. The tip multitap writer (+451 net lines) was diffed,
not reviewed; whether its table paths inherit finding 1's root policy
question was not checked. Caller line references are base blobs; the
folder-move/heal callers were read at base through the connector, other
callers in the local checkout where the relevant code is unchanged in
shape.
