# Adversarial review: `nano/NanoSdMove.cpp` (2026-12-22)

Single-file review from the line-count queue, at queue base `373eaef6`
(4,404 lines; `NanoSdMove.h` 46). Current `linux-next` (`8fabee35`) leaves
both files byte-identical, so every line number applies verbatim. PR #164
(`remove/drastic-runner`, `af0ddc04`, unmerged) touches the file +7/−50 —
it removes the built-in DraStic-nano group and renumbers later groups;
none of the findings below is in the removed code. (One #164 note: group
ids are serialized into `sys.gammaos.nano.emu_sd_*` props, so a same-boot
Nano restart across that update would read old numbers under new numbering;
`sys.*` clears on reboot.) Review only; no fixes.

Deduped against PR #160: the ledger had exactly one finding for this file
(K7 platform coupling) plus the `Apps::forceStop` Linux no-op high citing
`:594`. Neither is re-reported; K7 is quantified in the verdict, and the
force-stop invariant's other in-file sites (`:296`, `:2962`) are noted
there. Everything below is new or materially extends a generic class.

## What the file is

Move-to-microSD orchestration for ES-DE and 13 emulator groups, plus the
standing card adoption/settings-sync state machine, hakuX link swap, SAF
URI grants, and a grab-bag of exported helpers (`sdReadFile`, `runArgv`,
`sdWriteAppFile`, …) used by eight other features. `esdeMoveStart`
(574–1121) and `emuMoveStart` (1828–2537) are single functions of ~550
and ~710 lines. Pure decisions were already extracted and host-tested
(`NanoAppFiles`, `NanoEmuSync`, `NanoSdAdopt`, `NanoMoveGate`,
`NanoFileJob`); this file is the remaining orchestration + Android glue,
and it has **no executed test** — coverage is Python source-text pins and
compile-only presence in headless core.

Triggers, all as root (Android `user root` with broad caps; Linux started
as root): menu rows with confirm dialog; setup wizard auto-move (toggles
default **on** when the card already carries `ES-DE`/`emulator_config`,
card copy wins, no questions); and, under the standing
`persist.gammaos.nano.emu_sd=1` opt-in, a 3 s home tick that adopts,
syncs every 10 s, and quietly moves after a game — no per-action consent.
Launch also runs a synchronous settings sync. Inputs are therefore
adversarial by design: a removable card (volume id, XML, trees, names,
mtimes, symlinks) and semi-trusted emulator app data.

## Architecture verdict

`[core]` in `nano/build/sources.txt:112`, but the classification is
include-census ("it compiles against stubs"), not platform neutrality:
67 property lines, 56 `/data/`+`/storage/` literals, hardcoded packages,
SAF grants via a system_server bridge, SELinux relabel, `/proc` cmdline
process detection. On Linux the menu rows are ungated (intended, E-17)
and the machinery genuinely runs against Android-shaped compat trees,
with divergence by environment accident: `forceStop`/appops no-op
success (already documented), `runArgv`'s `/system/bin/*` refused by
ShellGate, URI grants dead, and `sdPkgRunning` essentially never matching
(game processes aren't named by package — RomSeed already fixed this for
itself via `launcher->runningEmulators()`, SdMove didn't), so its
stop/skip-if-running decisions are silently inert there.

Two structural inversions: the firmware platform layer calls *back* into
this core TU for `runArgv` (`platform/firmware/Apps.cpp:48`,
`EmulatorPaths.cpp:278`), so the platform can't link/test without the
whole move file (its test stubs `runArgv`); and the file bypasses the
existing `EmulatorPaths` seam for per-emulator paths/packages/running
checks. The recurring defect shape underneath most findings: **path-trust
enforcement is inconsistent by string path** — app-side writes go through
pinned dirfds with ancestor link checks (`sdAppPathSafe`,
`appFileWrite`), while card/backup/shared-storage writes, deletes, and
source selection go by pathname with ad-hoc leaf `lstat`s, optional
`srcRoot`, and lexical prefix tests. State is spread across member flags,
properties, fixed staging paths, and detached threads, with
base+grants persisted non-transactionally at the end of sync.

## High

### H1. ES-DE media/art sources trusted by spelling — arbitrary folder moved/deleted
`926-958, 976-995, 1064-1107`

`MediaDirectory` from internal `es_settings.xml` (or the mediadir prop)
is accepted if absolute, not lexically on the card, and not
`sdTooBroad`. That still admits `/storage/emulated/0/Android/data/<other
app>/files`, `DCIM/Camera`, a subfolder of `Nano Backup`, or of the
internal ES-DE folder; `:1077-1078` then marks anything under
`/data/media/0` `move=true`, so another app's/user's folder is copied to
`<card>/ES-DE/downloaded_media` and deleted at the source. A
`/data/data/<other-app>/…` path is copied onto removable media. Setup/
auto move runs this unasked, so an imported/restored ES-DE settings file
is sufficient. Same class for scrape art: `box`/`fan` paths are accepted
on a lexical `mScrapeCacheDir + "/"` prefix, including
`cache/../../…`, and become `move=true` pairs — a crafted scrape
`index.json` in a user-chosen boxart folder makes root move/delete an
arbitrary readable file into the card cover/fanart path. The kind-3
pairs set no `srcRoot` confinement. Fix shape: canonicalize + confine
sources to ES-DE-owned roots (or require the folder to be ES-DE-shaped),
reject `..` after the prefix, set `srcRoot` on every pair.

### H2. Card-side sync follows symlinks out of `emulator_config`
`2607-2620, 2844-2857, 3038, 3045`; adoption walk `3273-3291`

`sdSyncList` claims "never through a link", but `opendir` follows a
symlinked top folder, and base-derived rels (`2855-2857`) can name paths
through a symlinked subfolder that listing never descended. There is no
card-side equivalent of `sdAppPathSafe`. On a symlink-capable card
(ext4/f2fs — explicitly contemplated at `:512`), a crafted
`emulator_config/<emu>/app/shared_prefs -> /data/…` makes root read
arbitrary files into an app, write app settings over arbitrary targets
(`ToCard`), or `unlink` arbitrary targets (`DeleteCard`) — automatically,
on the 10 s sync. The adoption card walk likewise rewrites settings
under a symlinked `emulator_config`. Mitigated on exFAT/FAT cards, which
have no symlinks; that is the only thing standing between this and
routine exploitation.

### H3. Fixed linked folders: symlinked parent defeats the fixed path
`2246-2274, 2278-2282, 2394-2397, 2498-2501`

`addLinked()` lstat-checks only the leaf (`Config`, `states`, …). If the
parent is a link — e.g. hakuX's private `files ->
/storage/emulated/0/Documents`, so `native/states` is really
`Documents/states`; Dolphin's `files` likewise — the pair's source is
the target's subfolder. Later validation doesn't save it: `sdSourceRoot`
deliberately allows anything under `/data/media/0` or a card volume, and
`sdTooBroad` rejects only named standard roots. Result: root
moves/deletes an unrelated shared-storage folder to the card and plants
the link there. `emuCardLinks` at `:3205` does check ancestors — the
correct pattern exists in the same file.

### H4. ES-DE staging: fixed paths, no inter-process lock on manual/setup paths
`574-600, 1083-1116`; lock only at `1218-1223`

`esdeMoveStart` unconditionally `sdRemoveTree`s the fixed
`/data/system/nano_esde_stage{,_merged}` and later `nano_esde_card_orig`.
Only the home tick takes `/data/system/nano_esde_sd.lock`; manual confirm
and setup paths don't, and store-mode/app-launched aren't re-checked
after the dialog. Two Nano processes run (the code anticipates both
looking, `:1210`): one can delete/replace the other's staged merged
gamelists/settings/index while its file job copies, after which the job
still deletes internal originals as "merged". Mixed staging from two
cards/moves is also possible.

## Medium-high

### M1. `.nanotmp` temp follows a planted symlink (both write helpers); `sdWriteFile` also non-durable
`261-270, 2662-2675`; callers `770, 818, 1029, 1090, 3027, 3038, 3291, 4095`

Predictable `<path>.nanotmp` opened `O_CREAT|O_TRUNC` without
`O_NOFOLLOW|O_EXCL`, parents created by path following links — unlike
`sdUriArgWrite:1311`, `sdReadFile:223`, and the file's own
`sdAppPathSafe` rule. A planted `.nanotmp` link in shared-storage
`Nano Backup` or an emulator-writable card folder makes root
truncate/write the target with settings/backup text, then `rename`
leaves the symlink at the destination. `sdWriteFile` additionally has
no fsync of file or directory: the backup copy, staged merged files,
`.internal` copy, and card-original snapshot can be empty after power
loss while later steps delete/overwrite originals. Mode/ownership/xattrs
aren't preserved either. `appFileWrite` already does this correctly
(unique `O_EXCL|O_NOFOLLOW` temp in a pinned dirfd) — use it.

### M2. Card pulled mid-sync poisons the base / writes into the mountpoint
`2662-2673, 3027, 3038, 3045, 3057-3068`; relocate `3798, 3810, 3921`

Only `DeleteApp` re-checks the card is still there. If it goes after the
snapshot, `sdWriteFileSync`'s `sdMkdirs` recreates `emulator_config/…`
under the empty `/storage/<id>` mountpoint, the write "succeeds", and
the base records the mountpoint file's stamp/hash; when the card
returns its real copy looks "changed on card" and beats the newer app
edit. `DeleteCard` treats `ENOENT` as success and erases the base
entry, so the surviving card copy returns as never-synced and overwrites
the app. Relocate has the same shape and can report success, letting the
engine delete originals, after pointing at a mountpoint folder.

## Medium

- **Card identity is only the cloneable volume id** (`3628-3642,
  3483-3485, 1182-1230`): same-id card ⇒ sync + quiet move, no dialog
  (foreign prompt only for a *different* id). A cloned/crafted card with
  the adopted FAT serial and newer-stamped `emulator_config` gets files
  synced into app folders including deletions, and internal originals
  moved/deleted by the after-game quiet move, as root, unprompted. No
  adoption token/fingerprint exists. Standing opt-in mitigates; it does
  not authenticate.
- **Launch proceeds under a running sync; deletes unrevalidated**
  (`2763-2770, 2959-2964, 3041-3045, 3485`): launching sync waits ~2 s
  for the lock then launches anyway while background sync continues (one
  file can block 10–60 s in relabel/grant). `stopped` is checked once per
  package, never rechecked. `DeleteApp`/`DeleteCard` unlink with no stamp
  recheck (unlike `ToApp:3018`), so a file recreated after the snapshot
  is deleted; `ToCard` rename overwrites a card edit made during
  read/write.
- **Prefs read failure = "no prefs", whole file overwritten**
  (`1798-1807, 3812-3847, 3925-3928`): `sdReadPrefs` result ignored in
  Azahar set-dir and Flycast/Drastic/Mupen/ARMSX2/Seedless relocate.
  Unreadable/oversized/`.bak`-only is indistinguishable from absent; a
  one-key map replaces the whole preferences file (and removes `.bak`).
  ScummVM at `:3860` shows the intended pattern.
- **URI grant/revoke answer not bound to the command** (`1328-1358`):
  process-local mutex, shared answer prop, accepts any later `ok|<pkg>`.
  Two Nano processes can satisfy each other's waits — a revoke can be
  lost (retained SAF access) or a grant reported that never happened.
- **"Damaged" card files set aside during planning; abort doesn't
  restore** (`623-627, 709-721, 1013-1029`): renamed aside before the
  job is known to start; on staging failure/refusal/death, `fail()`
  removes only staging trees. Card file stays renamed with no
  replacement despite "Nothing was moved" notices.
- **Unbounded synchronous staging on the render thread; uncapped XML**
  (`250-259, 574-1118, 699-823, 841-879, 971-1000`): gamelist
  parse/merge, quadratic collection dedup over up-to-64 MiB files,
  per-entry art probes, snapshot copying — all in `esdeMoveStart`.
  tinyxml2 `LoadFile` on card gamelists has no size/depth cap, follows
  symlinks, blocks on a FIFO; parsed automatically in setup/home
  adoption. A hostile/slow card freezes UI past the watchdog.
- **`sdReadFile` treats a growing file's prefix as whole** (`221-240`):
  size from `fstat`, exactly that many bytes read, no EOF/growth check;
  truncated prefix is merged/backed up as authoritative. Negative
  `st_size` (hostile/FUSE fs) passes the cap and casts to a huge resize.
- **hakuX swap trusts the existing `native` symlink target**
  (`1546-1613`): never checked to be the card's
  `emulator_config/hakux/native`. A planted `native ->
  /storage/emulated/0` makes root create linked-child folders under it
  and exchange a link farm into place; relabel is by path and its
  failure ignored. Leaf swapped to a real directory between check and
  `RENAME_EXCHANGE` strands it at `native.split`, deleted next swap.
- **Azahar/Vita3K copy-back: absent copy is success** (`1729-1762`):
  `sdCopyReady`/`sdPutCopyInPlace` return true when `.nano-new` is
  absent for any reason; caller points the emulator at an empty folder.
  Put-in-place rename is path-based — copy dir swapped for a symlink
  installs the link as the "internal" folder and relabels its target.
- **Sync persistence failures silent, lose later edits/grants**
  (`3090, 3103-3115`): grants/base write failures ignored,
  `mEmuSdAdoptSynced` set before persisting, adoption proceeds despite
  held/skipped files. Base-save failure after `ToApp` ⇒ next sync
  overwrites an intervening app edit; grants-save failure ⇒ grant never
  retried. Crash before end-of-sync base save: same card-wins loss.
- **"Overwrite on SD Card" (kind 5) outside move lock and source checks**
  (`3327-3330, 4046, 4353-4380`): never takes `kEmuMoveLock`; the other
  Nano's sync and overlay launches run concurrently. Pairs leave
  `srcRoot` empty, skipping the inside-root recheck for shared-storage
  backup paths (symlinked backup parent redirects root copy+delete).
  Stop list omits the built-in DS host kind 4 adds.
- **Backup-deletion threads race the next move; "card copy there" is
  size-only** (`4032-4035, 4242-4252, 4335-4341`): detached, unlocked,
  fixed reused backup root — a prompt next move can lose its same-path
  clash backup to the old thread. Success banner precedes deletion.
  `sdCardCopyThere` accepts any existing dst (`dstSize<0`) or same size:
  truncated/replaced/same-size-edited card copy still authorises
  deleting the internal copy.
- **Truncated/empty non-XML copies and stamp-only identity lose
  settings** (`2600-2603, 2975-2976`): only empty `.xml` refused
  `ToApp`; empty/truncated yml/json/ini installs over the app copy (and
  vice versa). Change detection is mtime+size (hash only after stamp
  already changed): same-size edit within FAT's 2 s granularity, or with
  restored mtime, is invisible until overwritten.
- **Foreign-card prompt bypassed by corrupt/owner-only base**
  (`3499-3517`): app files inspected only when base is *unreadable*. A
  base that parses to nothing, or owner-keys only, ⇒ `other=false` ⇒
  foreign card adopted card-wins unprompted, however much app settings
  exist.
- **File-vs-folder type mismatch permanently wedges an item**
  (`2837-2842, 3016-3018, 3038`): collapses to a `""` rel whose write
  always fails; every sync retries, `held` never clears, real files
  never sync, no user-visible reason or recovery.
- **Unbounded work on sync/UI threads** (`94-108, 190-219, 2454-2459,
  2607-2622, 3016-3018, 3097-3100`): `sdSyncList` caps depth (8) not
  breadth/count, runs every 10 s and at launch; per-file
  relabel/restorecon and per-grant waits (~10 s each, uncapped count)
  make sync/launch arbitrarily long. `sdListFiles`/`sdRemoveTree`/
  `sdPruneEmpty` recurse unbounded (vs depth caps in
  `sdHasFiles`/`sdTreeBytes`) over card-mirroring trees — deep nesting
  stack-overflows the root UI mid-move; `sdRemoveTree` is also
  path-based TOCTOU (callers use fixed `/data/system` roots, limiting
  exposure). Base/grants grow unpruned, re-parsed every sync.
- **Adoption repoint/link rewrites race running emulators**
  (`2801, 3203-3226, 3255-3262`): `emuRepointAbsent` reads, *then* stops
  the app, then writes stale text; card-side files/props rewritten with
  no stop. `emuCardLinksForm` runs every sync even while Dolphin/hakuX
  run: `unlinkat(.nanolink)` deletes whatever the app put there; leaf
  replaced by a regular file between `readlinkat` and `renameat` is
  replaced by the link.
- **Config-follow failure still reports relocate success**
  (`3719-3755, 3767-3771, 3815, 3848`): Flycast/ARMSX2 `raEditFile`
  errors only logged; `fileJobRelocate` returns true, originals deleted,
  configs still name old internal folders — split saves under a "moved"
  summary. Same for kind-5.

## Medium-low / low

- Planning side effects before validation (`1882-1906, 2136-2141,
  2189-2200`): Vita3K/Azahar repointing and RetroArch heal happen during
  `emuMoveStart` planning; a later refusal still says "nothing moved"
  while repoints stand (Azahar's is async, can land after refusal).
- ES-DE staging read/edit failures treated as absent/ignored
  (`862-875, 894-917`): unreadable internal collection/settings ⇒ staged
  file clashes into Nano Backup (or deleted in auto conflicts);
  `esdeSettingsSetIn` results ignored ⇒ move completes with ES-DE still
  pointing at old media/ROM locations.
- `sdTreeSame` names+sizes only, ignores special files (`1479-1508`):
  same-size corruption/change undetected before pointing the emulator at
  the internal copy; top-level source symlink compares "same" as a
  regular file.
- Signed-overflow UB in every sync stamp (`2600-2603`):
  `(tv_sec*1e9+nsec)*31` overflows `int64_t` at any current date.
  Equality mostly survives wrap; stamps are persisted, so fixing needs a
  base-format migration.
- Base/grants encodings don't escape names (`2791-2797, 2881-2882,
  3101, 3109`): tab/newline/`\x1f` in a rel or granted folder (via
  `%09`/`%0A` tree URI) corrupts the delimited files. Niche,
  card/app-controlled.
- One bad pair refuses the whole move (`2494-2512`): any
  empty-`srcRoot`/too-broad pair aborts all emulators, including fixed
  Dolphin/hakuX leftovers the user didn't choose. Safe, permanently
  blocking. Latent: `sdAppMkdirs` prefix check (`2628`) lacks `/`
  boundary; no current caller passes a sibling.
- Dead exported surface (`NanoSdMove.h:32-34,42`):
  `ppssppMemstick/flycastHome/drasticSystemDir/sdPkgRunning` have no
  external caller. No dead code (`-Wunused`); just coupling invitation.

## Refactors, in leverage order

1. **One confined-path primitive for card/backup/shared writes** —
   dirfd-pinned, ancestor link checks, unique `O_EXCL|O_NOFOLLOW` temp,
   fsync file+dir — i.e. promote `appFileWrite`/`sdAppPathSafe` to the
   only way this file writes or deletes outside app folders; make
   `srcRoot` mandatory on every `FileCopyPair` and canonicalize sources
   before the move/delete decision. Kills H1–H3, M1, kind-5, most of
   the symlink tail.
2. **Transactional sync state**: persist base+grants atomically with the
   operations they describe (or journal per file), check write results,
   re-verify card presence and stamps immediately before each
   write/delete; treat mountpoint recreation as failure.
3. **Move `runArgv` + app-file helpers into the Apps/FileOps seam**
   (breaks firmware→core inversion, deletes the test stub), route
   per-emulator paths/packages/running through `EmulatorPaths`/`Apps`,
   gate menu rows on a capability instead of environment accident.
4. **Extract tick/adoption state machine** behind the pure
   `NanoSdAdopt`/`NanoEmuSync` decisions with injected
   props/volumes/clock; add an adoption token check there; give the
   4,404 lines their first executed tests.
5. Lock ES-DE staging like the tick does (or stage under a
   per-process/per-move directory); move staging off the render thread
   with capped XML/collection parsing.

## Checked and cleared

Manual moves confirm and refuse over a running game; auto-adopt is
slot-only while manual allows USB; foreign-card dialog defaults to Not
Now; setup defaults-on only when card folders already exist. `runArgv`:
no shell, fixed `/system/bin/*` argv at every caller (AppRefresh's one
`sh -c` path is charset-checked), fd hygiene, output drain past cap,
timeout. `sdReadFile` rejects final-component links/FIFOs and caps size
(growth issue aside). Emulator planning takes `flock` before planning.
`sdChownAt`/`sdChownTree` and hakuX split construction are
descriptor-based `O_NOFOLLOW`. Collection names sanitized; card-place
checks canonicalize volume spelling. App-side sync: `ToApp` stamp
recheck, empty-XML guard, SharedPreferences `.bak` guards, `DeleteApp`
card-gone check, mass-deletion reset, whole-folder setting preservation,
grant allow-listing, `emuCardLinks` target confinement + atomic rename,
`sameJob` clash backups never deleted, Seedless saves-only + `srcRoot`
validation. No IPC/socket entry point; a game triggers this only by
exiting or being launched.

## Gaps

No device/host run, no code executed, no crafted card/settings PoC —
triggers are code-traced. Property ACLs/sepolicy not in this tree, so
who else can set `persist.gammaos.nano.emu_sd*` is unverified. Dedupe by
report text. Filesystem-dependent findings (H2, parts of M1) assume a
symlink-capable card or shared storage; exFAT/FAT cards mitigate them.
