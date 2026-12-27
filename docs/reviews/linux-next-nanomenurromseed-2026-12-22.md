# Adversarial review: `nano/NanoMenuRomSeed.cpp`

Reviewed at queue base `373eaef6` (790 lines), the menu-side glue around the
already-reviewed `NanoRomSeed.cpp` engine: request keying/coalescing, the worker
thread, offered/made records, grant reading, settings-file discovery, backup,
and the `Env` callbacks the engine runs through. Tip `b7f38abd` is +4/−46: the
Flycast/PPSSPP home resolution moves behind the EmulatorPaths seam and the
DraStic session property check goes; everything below stands at tip. PR #164
removes only that same property line. Deduped against the NanoRomSeed,
NanoHotkeys, and NanoEmuDefs reviews (cited, not re-raised). Static review plus
helper/caller reads (`romSeedCandidates`/`buildScanCandidates`, `raEditFile`,
`writePathFile`, `allSettled`); no build or device run — the TU has no host
test.

Verdict: the engine's care is real (re-read-and-compare writes, lock held,
absent-vs-unreadable distinguished), but the glue decides *whether* to run from
a key that does not cover what the run reads, keeps its records in files it
truncates and whose write failures it ignores, and lets one worker block every
later request indefinitely.

## Medium-high

### 1. The done-key does not cover what the run reads: new folders never seed

`romSeedFollow` (`:453-575`) builds `req.key` from system id/player/romDir/
scanSources/disabled folders, the seeder list, the M64 game/title hash and
folder mtimes, `romsRoot`, the RetroArch dir property, mounts, and the
urigrants mtime. The worker then reads more than that:

- Candidate folders come from `romSeedCandidates` → `buildScanCandidates`,
  which also reads `deviceSources`, the per-system custom-path property
  (`persist.gammaos.nano.xmb.<id>.path`), the external-volume directory
  listing, and — via `plan`'s `dirThere` filter — which candidate folders
  actually exist. None of that is in the key. Copy a new system folder onto
  the card (or create `ROMs/<system>` on internal storage) and trigger a run
  by closing a game or returning home: systems, mounts, and properties are
  unchanged, `req.key == sDoneKey`, and the early return at `:541-550` means
  the emulator is never seeded with the new folder until Nano restarts or a
  system is edited. The M64 branch got folder mtimes in the key for exactly
  this shape of change; the folder-seeding half did not.
- `configuredRoot` (ES-DE's `ROMDirectory`, `:556-565`), which decides where
  a missing folder is *made*, is not in the key either; neither are
  `shortname`/`launchPkg` except as they happen to change the seeder list.
- M64 cover candidates (`:568-586`) are built from media stems and scrape
  state, but the key hashes only rom path + title: a cover added to the
  media folder (not a ROM folder, so no mtime in the key either) does not
  re-run the library sync.
- The documented recovery for the offered record — "Delete the file to offer
  them again" (`:156-158`) — does not work in-process: deleting
  `nano_romseed_offered.txt` or `nano_romseed_made.txt` changes nothing in
  the key, so the same-key early return keeps the run from ever re-offering
  until restart or an unrelated change.

The key is also delimiter-joined without escaping (`systemKey` `:96-103`,
pkgs comma-joined at `:498`): a scan-source value containing `|`/`;`/newline
can make two different configurations hash to the same key string. Folder
names with newlines are legal on the internal filesystem.

### 2. Offered/made records: silent truncation, ignored write failure

`readCapped` (`:171-182`) stops at 256 KiB and returns the prefix with no
signal. `noteOffered`/`noteMade` (`:184-214`) then read that prefix, append,
and write the whole thing back — so once a record file passes the cap, the
tail records are permanently discarded on the next note, and the folders they
named are offered again (a folder the user removed in the emulator comes
back) or a made folder the user deleted is made again. The truncation can
also split the last line, which is then parsed as a record with a truncated
key. Nothing compacts or dedupes the files, so the cap is a matter of
folders × emulators × volumes, not of misuse.

Both note functions return `void` and `writePathFile` reports nothing, so a
failed record write (full `/data`, rename refused) is indistinguishable from
success: the engine believes the folder was recorded as offered, the run
settles, `sDoneKey` is set, and the next boot re-offers everything the user
removed. `noteMade` has the same shape inside `plan`'s make-dir callback
(`:636-648`): the folder exists, the record may not, and the return value
still says made. (The two-process race on these same files is the NanoRomSeed
review's finding 5; this is the single-process half.)

### 3. One worker, unbounded waits, every later request coalesced behind it

The worker is a detached thread capturing `this` (`:594`), and `sBusy` is
held for its whole life. Three of its waits have no bound that lets newer
work through:

- `libStopped` (`:759-768`): while anything is in front, the thread sleeps
  and polls a property every 2 s forever. A permanently-foreground app (a
  browser left open, a stale `fg_pkg` the `fgGone` check does not clear)
  holds `sBusy` indefinitely; every later `romSeedFollow` only overwrites
  `sNext`, so no seeding for any emulator runs until the front clears —
  including the non-library seeding that has nothing to do with M64.
- `readyForSeeding` (`:127-138`) waits 120 s and then *drops* the request:
  not done, not pending. Recovery depends on a future trigger happening to
  occur; the log line says as much. During those 120 s newer requests
  coalesce behind a run that will do nothing.
- The wait-settings loop (`:746-758`) re-runs the *whole* sync — plan, grants,
  every emulator — up to 20 times at 30 s intervals to re-check one player's
  settings file, and the libStopped path likewise re-runs everything rather
  than only the library.

The detached capture of `this` is used for `romSeedCandidates` on the worker;
nothing joins or cancels the thread, so its lifetime rests on the menu object
outliving every run, including the unbounded ones above. An exception on the
worker (allocation failure building the request copies) terminates the
process; there is no guard.

### 4. Shared-storage write: the one followed link is authorised by substring

`env.write` for shared files (`:685-709`) normally refuses a linked parent
via `raEditFile`'s `O_NOFOLLOW` parent open, but first special-cases it: if
the parent is a symlink, it resolves it and edits through the target when the
resolved path starts with `/mnt/media_rw/` and *contains* `/emulator_config/`
anywhere. That substring is not the card's emulator_config folder — any
`emulator_config` directory anywhere on any card qualifies, including one
inside a ROM folder a game or app created. A planted `Config` link therefore
redirects root's edit of `Dolphin.ini` (or any shared settings file whose
parent is linked) into an attacker-chosen folder on the card. The resolution
also happens before `RaConfigLock` is taken and the target is then reopened
by path, so the checked path and the opened path are connected only by the
string; intermediate components of the resolved path are followed on open.

The same check-then-open-by-path shape is in `seedFileOf`'s Flycast/PPSSPP
resolution at base (`:246-290`: `realpath`, prefix check, return a path
string the engine later opens) — the home/stick folder can be swapped for a
link between resolution and edit. Tip moves that resolution behind the seam;
whether the seam keeps the shape needs checking there. The final component is
safe: `raEditFile`/`readAt` open it `O_NOFOLLOW`.

## Medium

- **`grantedOf` failure modes settle the run.** (`:225-244`) An unreadable or
  unparseable `urigrants.xml` falls back to "offered = granted" and the run
  can settle with `sDoneKey` set; the key holds only the file's mtime, so
  when readability returns with the same mtime nothing re-runs. Conversely
  `ENOENT` means "no grants at all", so a transient absence (file not yet
  written at boot, mid-rewrite) makes every offered-and-listed folder a
  re-grant candidate. The `strerror(errno)` in the log line is read after
  other calls may have overwritten `errno` when `fd < 0`.
- **`keepBackup` identity is a filename prefix.** (`:322-355`) Any entry in
  the backup folder whose name starts with `<base>.bak` counts as "kept
  before" — including an empty or truncated file planted or left by a failed
  earlier copy — and no backup is ever taken again. The per-folder
  subdirectory encoding (`/` → `_`) collides: `/a/b_c` and `/a_b/c` share a
  backup folder, so one file's backup can suppress another's. Directory
  creation ignores every `mkdir` error and follows links in the backup path
  on shared storage. (Backup-not-bound-to-edited-file is NanoRomSeed #6.)
- **Make-dir callback follows links and records only its own mkdir.**
  (`:636-648`) The parent is created one level deep with plain `mkdir`
  despite the comment claiming the storage daemon; an existing parent that
  is a symlink is followed (`dirThere` stats through it), so the folder can
  be made wherever the link points, and `noteMade` records the nominal path.
  If the folder appears by race (`EEXIST`), it is not recorded as made, so
  deleting it later gets it recreated — the exact outcome the made record
  exists to prevent. Mode `0775` is subject to umask and ownership is the
  worker's, on a raw card mount where apps may then be unable to write.
- **Awaited-settings check is existence, not identity.** (`:311-319`)
  `access(F_OK)` on the awaited path: a directory or a dangling-target link
  with that name counts as "arrived" and triggers the re-run; for the
  `""`-file form the path is recomputed through `seedFileOf`, so if the
  emulator's home moved, the awaited file is a different file than the one
  whose absence was recorded, and if it now resolves to `""` the await can
  never fire. One arrival re-runs for all awaited packages (intended), but
  `sAwait` is only consulted when the key is unchanged, so an arrival during
  a changed-key run is folded in silently — fine — while an arrival with no
  later trigger does nothing, by design.
- **`players` includes packages that are not seeders.** (`:499`) A system
  whose player has no writer on this platform still inserts the player into
  `req.players`; `allSettled`/`awaitingSettings` then treat that package as
  a player for reports that can only come from other seeders. Mostly inert,
  but the wait-settings decision (`:737-740`) keys off the same set.
- **Render-thread cost is paid before the busy check.** `romSeedFollow`
  hashes every N64 rom+title, stats folders, reads mounts, and — when the key
  differs — builds the full request including per-game art candidate lists,
  even when a run is already busy and the request will only overwrite
  `sNext`. Repeated triggers during a long library sync rebuild the whole
  request each time on the render thread.
- **`configuredRoot` derivation.** (`:556-565`) `~user` is expanded as
  `esdeDataDir() + "user"`; if `esdeDataDir()` contains no `/`,
  `find_last_of` returns `npos` and the fallback becomes the whole string
  plus `/ROMs`. Both are then trusted as the make-dir root after one
  `esdeStoragePath` check on a trailing-slash form.
- **Architecture: firmware facts in a [core] file.** `sources.txt` puts this
  TU in `[core]` (compiled on every platform), and the seam carries
  installed/ready/settings-file/plain-folders — but `/data/system` record
  paths, `urigrants.xml`, `sys.gammaos.*` properties, `/data/media/0` and
  `/mnt/media_rw` prefixes, and the backup root are literals here. On Linux
  the grant file simply never exists, so `grantedOf` always answers "none"
  and the engine's re-grant branch is exercised against a grant mechanism
  that is not there; the record files work only because Linux also provides
  `/data/system`. The seam is one layer too narrow: records, grants, and
  foreground state are platform facts still living in shared code.
- **`m64Library` priority restore.** (`:436-450`) `getpriority`/`setpriority`
  and ioprio are restored after `syncLibrary`, but a `was` value below 10 is
  raised to 10 for the whole library read regardless, and nothing restores
  priority if the read never returns. `readNanoFile` (`:374-378`) treats a
  cache/record over 32 MiB as empty: record loss makes the library forget
  which sections it wrote, with the same re-offer shape as finding 2.
- **Logging asymmetry.** (`:723-733`) A player's missing settings file
  (`kLater`/`kNoSettingsYet`) is the one outcome never logged, so the
  20-try wait and its eventual give-up leave no trace of which emulator was
  waited for.

## Refactors, in leverage order

1. Key the request on what the run reads: candidate folders (or their
   existence), `deviceSources`, the custom-path property, `configuredRoot`,
   and the record files' identity — or drop the done-key for folder seeding
   and let the engine's offered record make re-runs cheap, keeping the key
   only for the M64 library half that needs it.
2. Make the records fail loudly: return success from note functions, treat
   cap overflow as an error instead of truncating, compact/dedupe on write,
   and do not settle a run whose records could not be written.
3. Bound the worker: a deadline and a newer-request preemption for the
   libStopped wait, re-check only the awaited file instead of re-running the
   whole sync, and join or lifetime-guard the thread instead of detaching
   with a raw `this`.
4. Authorise the followed Config link by exact expected target (the card's
   own emulator_config for that volume), resolve and open under the lock,
   and pass an fd-based target to the edit rather than a path string.
5. Move records/grants/foreground behind the EmulatorPaths seam so [core]
   holds no firmware paths or properties.

## Checked and cleared

- Re-read-and-compare before every settings write, with `RaConfigLock` held
  for both shared and prefs files; create-only-while-absent for made prefs
  files (`prefsAbsent` distinguishes ENOENT from other errors, including the
  `.bak` sibling).
- Final-component links are not followed by the edit path (`O_NOFOLLOW` in
  `readAt`/`editAt`), and the temp file is `O_EXCL|O_NOFOLLOW` with owner/mode
  carried from the original.
- Request coalescing itself: a newer request replaces `sNext`, the done-key
  is rechecked under the lock before starting, and `laterTries` resets per
  request.
- `seedersOf` installs/writer gating and the RetroArch-core eligibility check
  match the engine's table shape; `emulatorRunning` asks both the package
  list and the launcher's running list (identity limits of the former are
  NanoHotkeys' finding).
- `grantedOf`'s cap handling: an over-cap urigrants file falls back rather
  than parsing a prefix.

## Gaps

No build or device run; no host test links this TU. Tip and PR #164 assessed
by diff. The seam-side Flycast/PPSSPP resolution at tip, `sdWriteAppFile`/
`sdCreateAppFile`/`sdUriGrant` internals, and `syncLibrary`'s use of an empty
record were read only at their call sites here.
