# Adversarial review: `nano/NanoSystemsHeal.cpp`

Reviewed at queue base `373eaef6` (630 lines) with
`nano/NanoSystemsHeal.h` (324 lines). Current linux-next tip
`14b93135` changes only the image-default area (+63/−17:
catalog-name fallback in `findImageDefault`, `imageDefaultPlayer`,
`autoAddPlayer`, `applyImageDefault`, `imageDefaultsOf`); every
finding below stands at tip. Review only — no fixes. Deduped
against the `NanoSystemsHeal_test.cpp` review, which already filed
the directory-named-ROM in `folderHasRom`, blank/both-set image
defaults, `foldersNotScanned`/`inFolder` case handling, icon-id
path traversal, hex-looking non-volume folders, `FileLock` test
gaps, duplicate identities, and the caller keying `builtinCores`
by `romDir` while `staleCoreRepairs` matches `s.id` — cited, not
re-raised.

Probe evidence: base closure (`NanoSystemsHeal.cpp`, `NanoJson.cpp`,
`NanoEsdeSystemName.cpp`) compiled standalone with ASan/UBSan and
exercised directly; behaviours marked probe-verified below.

## Verdict

The pure-decision shape is right: alias groups, split-off
discovery, drive-served, core/player repair, merged-view
disambiguation and label-import are all host-testable functions
with no menu dependencies, and the alias table itself is clean
(134 groups, 258 tokens, no token in two groups, split-off groups
disjoint from their parents). The weaknesses are identity:
`sameSystem` merges systems that merely nest or share a folder
basename, several lookups key on a single string (id, mount-point
name, icon filename) without the corroborating field beside it,
and Android storage assumptions sit in `[core]` where the Linux
build links them and they silently no-op.

## Medium-high

1. **`sameSystem` over-merges: nesting and basename are identity.**
   Two systems are "the same" when either chosen folder is inside
   the other's (`sameOrInside`, case-insensitive over the whole
   path), or when a chosen folder's basename falls in the other's
   alias group (`folderKeys` adds `baseName(f)` for every chosen
   folder). Probe-verified: an `arcade` system scanning
   `/ROMs/arcade` and a `cps1` system scanning `/ROMs/arcade/cps1`
   are the same system; a custom system scanning `/ROMs` is the
   same as one scanning `/ROMs/snes`; a custom system scanning
   `/sdcard/ROMs/windows` is the same as the `windows` system
   whatever its id. Consequences run through every consumer:
   `splitFolderAdds` suppresses a split-off add when any system
   scans a parent of the split folder (the scan-source
   subfolders/recursion flag is not in `SysCore`, so a
   non-recursive parent scan still counts as covering it), and
   `missingBundledSystems` treats a bundled system as present
   because an unrelated system nests inside its folder or vice
   versa. The header documents nesting as intended ("chosen
   folders one inside the other"), but nothing distinguishes
   "same games, two names" from "a collection and one board
   inside it" — exactly the distinction the alias table's
   arcade-board separation exists to keep. Case-insensitive
   whole-path comparison also merges `/ROMs/PSX` with `/ROMs/psx`
   on case-sensitive storage (Linux), where they are two folders.

2. **`folderHasRom`'s bound counts only non-dot entries, and its
   search order is `readdir` order.** The 4,000/400 caps increment
   after `if (de->d_name[0] == '.') continue;`, so a folder of
   dot-entries is scanned without limit, and every counted entry
   costs a `stat` with no deadline — the header's "bounded, so a
   large or networked folder cannot stall" is a count of some
   entries, not a bound on work or time (the split heal does run
   it on a worker, which limits the blast radius to that heal
   never finishing). Subdirectories are the first 12 `readdir`
   returns: probe-verified, a ROM in the 13th subfolder is not
   found, so whether a split-off system is added depends on
   filesystem enumeration order. The same dot-skip makes a hidden
   ROM (`.game.sfc`) invisible (probe-verified), and extension
   parsing is exact-shape: space-padded (`" .sfc"`), dotless
   (`"sfc"`) and multi-dot (`".tar.gz"`) accept entries can never
   match `fileMatches`' last-dot comparison (all probe-verified),
   silently — a catalog entry written in any of those shapes
   makes its split folder permanently game-less. Conversely
   `.zip`/`.7z`/`.chd` count for every platform, including when
   `extsFor` returned nothing, so an archive alone adds a system
   whose player may not open archives.

## Medium

- **Android storage lives in `[core]`.** The file is
  `namespace android::nanosys`, `kBundledSystems` is
  `/system/etc/gammaos/nano_systems.json`, and `driveNotServed`
  encodes vold's `/mnt/media_rw` + `/storage/<vol>` contract; it
  is listed in `[core]` (`nano/build/sources.txt:150`), so the
  Linux build links all of it. There the assumptions fail open
  silently: `opendir("/mnt/media_rw")` fails and `drivesServed`
  returns true, and the bundled-systems path does not exist so
  the core repair/restore heal has nothing to repair from. No
  seam separates the shared decisions (aliases, repairs, view
  ids) from the Android storage facts (vold names, bundled path);
  a Linux caller cannot tell "no drive waiting" from "this
  platform has no vold".

- **`staleCoreRepairs` keys on id alone.** A system is repaired
  when its id matches a `builtinCores` entry and a bundled
  system's id, with no check that `romDir`/`shortname` agree.
  Probe-verified: a built-in system with id `nes`, romDir `snes`,
  still on `nestopia_libretro.so` is "repaired" to the bundled
  NES core. Ids are user-editable config, so a renamed or
  repurposed system inherits another system's core swap; the
  corroborating fields are already in `SysCore` and unused here.
  Core identity is likewise the bare filename: any installed
  file with that name counts as the core being present.

- **`driveNotServed` trusts mount-point names, not mounts.** A
  drive counts as served when any line of `/proc/self/mounts` has
  mount point `/storage/<name>` — source and filesystem type are
  parsed past and discarded, so a stale bind, tmpfs or leftover
  mount at that path reports the drive served while the real
  volume is not mounted for apps, and the heals that wait on
  `drivesServed` proceed against an empty or wrong folder. The
  media-rw side is name-based too: a symlink in `mediaRw` pointing
  at a directory counts as a drive folder (`stat` follows), and a
  trailing slash on `mediaRw` breaks the mounted check for
  non-volume names (probe-verified; today's caller passes
  `/mnt/media_rw` without one, so this arm is latent).

- **`FileLock` can hang forever, and failing open is the only
  other outcome.** `flock(LOCK_EX)` blocks with no deadline: a
  wedged holder (the other Nano process stopped mid-save, a
  debugger-attached process) hangs every load-change-save of the
  picks file indefinitely, in the caller, with no log line —
  `held()` is only false when open/lock *fails*, never when it
  waits. When it does fail (lock file pre-created by another uid
  in a shared directory, symlinked path), callers proceed
  unlocked by design, so whoever can plant the lock file can
  silently downgrade the mutual exclusion the file exists for.
  There is no try-lock-with-timeout middle state to log and
  continue from.

- **Duplicate scan folders survive by spelling.**
  `findSplitOffFolders`' `seen` and `splitFolderAdds`' folder
  dedupe are exact-string: probe-verified, `/ROMs/bsx` and
  `/ROMs/bsx/` in one found list become two scan sources for the
  added system, and case-variant roots (the caller probes both
  `<volume>` and `<volume>/ROMs`, with case-insensitive ROMs
  lookup) can present the same folder twice. The added system
  then scans one folder under two names — double-listed games
  or a scan that never settles, depending on the scanner's own
  dedupe.

## Medium-low

- **Case-variant identities collide where storage is
  case-insensitive.** `iconFileFor` checks refs exactly:
  probe-verified, id `GBA` beside a ref `file:/icons/gba.png`
  returns `/icons/GBA.png` — the same file on FAT/exFAT/emulated
  storage, overwriting the other system's imported icon, which
  is the overwrite OA-56's suffix scheme exists to prevent.
  `deviceOnlyViewIds` likewise treats `GBA`/`gba` as distinct
  view ids and `distinctName` folds ASCII case only, so
  non-ASCII case variants (`Ärger`/`ärger`) both show.
- **Null contracts are inconsistent.** `keepCardLaunchFields`
  guards null/non-object inputs; `playerChoices` dereferences
  `noneReady` and `takeImageDefaults` dereferences `systems`
  unconditionally. Today's callers pass real pointers, so this
  is API-shape, not a live crash.
- **Tip-only note:** the new `findImageDefault` catalog fallback
  returns the first match in `std::map` (lexicographic) order
  when two stored keys name the same catalog platform, so which
  default a system gets can depend on key spelling rather than
  on romDir-vs-id priority.

## Cleared

Alias table integrity (no token collisions, split-off groups
disjoint, add-on platforms kept apart); `platformForFolder`
exact-name before alias; drives52 vendor mount point; split-off
discovery shape; player ordering/repair picks; merged-view
id/name suffix schemes for exact-case collisions; label-import
retry narrowing; `FileLock` creation mode, `O_NOFOLLOW`,
`O_CLOEXEC`, EINTR retry.

## Refactors, leverage order

1. Narrow `sameSystem`: identity from id/alias/ES-DE name, and
   treat folder overlap as coverage only when the covering scan
   is recursive (carry the subfolders flag in `SysCore`) and the
   folders are equal or the nested one is the same platform's —
   not any nesting.
2. Split the file at the platform seam: shared decisions stay in
   `[core]`; vold drive-served and the bundled-systems path move
   behind the firmware seam with a Linux answer that is explicit,
   not fail-open.
3. Bound `folderHasRom` by work actually done (count dot entries,
   or cap total `readdir`/`stat` calls), make subdir selection
   deterministic (sort, or scan all within the entry budget),
   and normalise accept-extensions (trim, optional dot) at parse.
4. Corroborate single-string identities: `romDir` agreement in
   `staleCoreRepairs`, mount source/type in `driveNotServed`,
   case-folded icon-ref comparison in `iconFileFor`, canonical
   folder keys in split-off dedupe.
5. Give `FileLock` a bounded wait (try-lock loop with deadline)
   so a wedged holder degrades to the logged unlocked path
   instead of hanging the caller.

## Gaps

Static review + standalone sanitized probes at base; no device,
Soong, or caller run; Linux-build behaviour of the `[core]`
placement read from `sources.txt` and callers, not observed on
Linux; tip delta read as diff, tip-only helpers not probed;
dedupe by prior report text.
