# Adversarial review: `nano/platform/firmware/EmulatorPaths.cpp`

Date: 2026-12-24. Queue base: `373eaef6` (453 lines). Current
`origin/linux-next` tip when checked: `e3bf46149`; the file changed there
(readFile/deviceIo moved to shared `NanoDsLayoutIo.h`, the DraStic folder
rows/props/descriptions deleted, Flycast/PPSSPP romseed settings files
added with realpath confinement). Findings below say where the tip already
removes the base shape; the versionCode, screens, mkdirs, package-identity
and Azahar-driver findings stand at tip. Review only; no fixes.

Evidence: read the file, `platform/seams/EmulatorPaths.h`, the Linux and
host siblings, `NanoDsLayoutApply.cpp`'s caller (config lock, fresh
`Places`), `NanoDisplayTargetSf.h` (`sfDisplays`/`sfChoose`),
`NanoRaConfig.cpp` (`raEditFile`/`raReplaceFile`/`raMakeDirLike`), and the
romseed/scummvm callers. Probe-verified the `mkdirsLike` relative-path
loop, the package-prefix collision and `atoll` cache parsing by compiling
the shapes against a small driver under
`~/workspace/projects/emulatorpaths-review-extract/`.

Dedupe: the NanoDsLayout review already filed places-gathering writes
(Azahar driver zip, version cache) happening before `run()`'s Own/running
gates, created shader dirs absent from `Result::written`, and intermediate
symlink components followed on reads; the NanoRaConfig review filed its
own final-component rules. Those are cited, not re-raised. New material is
this file's own identity, cache, snapshot and contract shapes.

## Verdict

The centre is right: Android constants behind the seam, exact-match
settings table, a version cache keyed by APK identity so a launch costs a
stat, a fresh-temp `O_EXCL` 0600 cache write fsynced before rename, the
Azahar driver name charset-validated before it becomes a path, relabel by
argv with no shell and every shader folder named. The weaknesses are
identity and failure honesty at the joins: the APK found is the first
prefix match in readdir order, the cache trusts `atoll` and a
second-resolution mtime, the screens snapshot is several non-atomic looks
whose panel/main geometry rules differ, `mkdirsLike` loops forever on a
relative path, package identity is a path concatenation, and the seam
header's any-thread/never-blocks-long contract is not what `popen`,
`restorecon` (60 s) and the `/proc` scan implement. No critical; several
medium-high.

## Medium-high

### 1. `versionCode` identity is first-prefix-match plus a trusting cache

`versionCode` (155-221) finds the APK by scanning `/data/app/*/*` for the
first entry starting `pkg + "-"` in readdir order. That is a prefix, not
an identity: a package named `com.seedlessds.app-beta` has a folder
`com.seedlessds.app-beta-<hash>` that starts with `com.seedlessds.app-`
(probe-verified), and during an update, or with a stale second install
folder, whichever the filesystem lists first wins — its path/size/mtime
become the cache key for the other app's version. `stat` follows a
symlinked `base.apk` without checking it is a regular file.

The cache then trusts its own text: a matching line's code is
`atoll(tab + 1)` unchecked, so a truncated or corrupted line
(`<key>\t`, `<key>\tgarbage`) reads as version **0**, not "not known"
(-1) — the layout step notes a wrong version instead of re-asking, and
the bad line is kept forever because the key still matches. Duplicate
key lines are first-wins. The key itself is path|size|mtime at
one-second resolution: an APK replaced with the same size and mtime
(preserved timestamp, or a same-second reinstall of a same-size build)
keeps the old code indefinitely, which is exactly the version-pinned
gate (WatermelonDS 41, SeedlessDS 111) this cache exists to serve.

The re-ask path is a shell: `popen("cmd package list packages
--show-versioncode " + pkg …)`. Today `pkg` is one of two constants, so
this is not reachable injection — but nothing in the function says so,
`pclose` status is ignored (partial output from a failed `cmd` is
accepted and cached), multiple matching lines are last-wins, and a
parsed `0` is cached as a real answer (`code >= 0`). There is no
timeout: a wedged package manager hangs the launch step inside the
config lock. The cache rewrite also drops other apps' lines whenever
the cache read fails transiently (`others` stays empty and the file is
rewritten with one line), and drops any line merely containing
`/<pkg>-` anywhere, not just this app's.

### 2. `screensNow` is several snapshots, with panel/main geometry rules that differ

`screensNow` (101-151) reads the display ids, then `sfDisplays` (which
re-reads the monitor connector, two properties, static info and display
state per id), then `sfChoose` (which re-reads
`persist.gammaos.display.mode` and the primary-display port), then
tokens and state again per index, then the mode property a second time
for its own `dualMode`. A hotplug, a mode change or a role swap between
those looks composes a `Screens` that never existed: `choose` can have
decided with `dual` while this function's re-read says `docked` (or the
reverse), and the branch taken is then neither snapshot's answer. Index
identity between `ids` and `displays` is at least sound (`sfDisplays`
pushes one per id), but state is re-fetched by index from a list that
may already be stale.

Geometry is inconsistent between fields: `panel` is swapped to
landscape for a portrait-native panel (125), but `main` and `second`
come from `stateSize` unswapped — so in Handheld, where main *is* the
panel, `main` can be portrait while `panel` is landscape, and which one
the layout uses decides the geometry. The panel search also breaks on
the first internal non-ghost display even if its size reads 0, never
looking at a second panel that has one; and the Dual fallbacks differ
by branch — monitor+blank panel falls back to `panel` size, while
two-built-in and panel-main demote the whole mode to Handheld/Docked
when `second` reads 0, discarding a Dual the choice had established.

### 3. `mkdirsLike` never terminates on a relative path, and succeeds doing nothing on empty

`mkdirsLike` (223-234) climbs by `p.substr(0, p.find_last_of('/'))`.
For a path with no slash, `find_last_of` is `npos` and the substring is
the whole string, so a missing relative path (`relative`, or the `a`
left from `a/b/c`) is pushed onto `todo` forever — probe-verified,
unbounded memory growth inside the launch step. Today's callers pass
absolute app-data paths, so this is a contract hole in the `Io.mkdirs`
the seam hands out, not a live hang; nothing in `NanoDsLayout.h`'s `Io`
says absolute-only. The same function returns 0 for `""` (nothing made,
success reported), and stops climbing at the first ancestor that
`lstat`s — including a symlink or a regular file — leaving
`raMakeDirLike` to fail (or create through the link) one level down
with the error attributed to the child.

### 4. The seam contract (any thread, never blocks long) is not what this file implements

`EmulatorPaths.h` promises every function may be called from any thread
and none blocks for long. This file's `dsLayoutPlaces` scans all of
`/proc`, makes several SurfaceFlinger IPC round trips, can `popen` the
package manager with no timeout, writes the version cache through a
**fixed** temp name (`nano_ds_versions.txt.tmp`) that it `unlink`s
first — two concurrent calls unlink each other's temp and one rename
fails or lands the other's text — and hands back a `relabel` that runs
`restorecon` with a 60-second timeout over an unbounded argv (a large
shader pack can exceed `ARG_MAX`, failing the whole relabel with only a
log line). Production calls it once per launch under the config lock,
so the races are latent; the header is the contract other callers will
trust. `dsLayoutPlaces` also does not reset `Places`: `azaharUser` is
only ever set, never cleared, so a reused `Places` carries the previous
launch's Azahar folder into a launch whose prefs no longer name one
(the caller happens to pass a fresh struct; the seam does not say to).
`biosLayout` likewise leaves a reused `Layout` untouched rather than
filling defaults, despite "Fills *layout".

### 5. Package identity is path concatenation; "installed" is "a folder exists"

`romSeedInstalled` and `scummvmGone` build `"/data/data/" + package`
with no validation: an empty package stats `/data/data/` itself and
reports installed/not-gone; a package containing `/` or `..` stats
wherever it points (`../../etc` is a directory, so that "emulator" is
installed and never gone). Launch packages come from system definitions
and user-editable system rows, so the string is not fully trusted input
to a root process. Even for honest packages the test is folder
existence, not installation: data retained after uninstall (or restored
from backup) counts as installed and keeps a ScummVM game list alive,
while an installed app whose data folder does not exist yet (never
launched, credential-encrypted storage locked) counts as gone.
`scummvmGone` also treats every non-ENOENT error (permission, I/O) as
"not gone", keeping the list — fail-safe, but silently.

### 6. The Azahar driver listing is name-only identity, never repaired

`azaharDriverListed` (291-320) lists the driver zip only when no file
of that name exists in `gpu_drivers`: a truncated, corrupt or wrong zip
left by an earlier failure (or the user) is never replaced, so the
entry-−1 close-crash the function exists to prevent persists with the
file present. The zip's identity is its name alone — `/system/etc/<name>`
is copied without checking it is the driver the note names beyond the
charset-validated name. The "card not mounted yet" guard is an `lstat`
for a directory, which a mountpoint directory on internal storage
passes: the zip is then written into the shadow folder and hidden when
the card mounts. And the create-only promise rests on
`raReplaceFile`'s `may(!exists)` check, which is read-then-edit: a file
created between that read and `editAt`'s own read is replaced anyway,
so a running Azahar (this runs before `run()`'s running gate) or the
user can have their same-named zip overwritten despite the comment.

## Medium

### 7. `readFile` cap is checked before the read, not during it

`readFile` (62-75) rejects `st_size > 16 MiB`, then appends until EOF
with no bound — a file growing during the read (the Azahar prefs, a
shader-pack file through `io.read`) is read whole into memory however
large it becomes; `NanoRaConfig`'s `readAt` already re-checks while
reading, this copy does not. On a read error it returns false with
`out` left partially filled, so a caller that ignores the bool (none
today) reads a truncated file as whole. Tip moves this to shared
`NanoDsLayoutIo.h`; whether the bound moved with it was not checked.

### 8. `runningPackages` identity is a name any process can wear, checked once

The running set is `cmdline` up to the first `:` — a process name, not
a package identity: any app or game that execs a helper with argv[0]
set to the emulator's package (or a `:remote`-style suffix) makes the
layout step stand down as "running", and a genuinely running emulator
whose process name differs (a native helper, a renamed process) is
missed. The check is also a single look before `run()` writes: the app
starting during the writes (auto-restart, a second launch path) is not
rechecked, which is the swap the comment at `NanoDsLayout.cpp:1748`
relies on not happening. Kernel threads and unreadable cmdlines are
skipped silently, so a `/proc` that cannot be read reads as "nothing
running" — the unsafe direction for this gate.

### 9. Smaller dialects and duplications

- `romSeedSettingsFile`'s table (base) hand-duplicates the writer
  packages/files `NanoRomSeed` already names; tip starts using its
  constants for Flycast/PPSSPP but the eight literal rows remain, free
  to drift from the writers they serve.
- Property dialects: `melonShader` is `property_get_bool(..., true)`,
  so any garbage value (`2`, `enabled`) reads as on, while the Azahar
  and Seedless props read garbage as off — "on unless set to 0" is
  really "on unless set to a recognised false".
- Base `drasticDataDir`/`drasticCheatsDir` accepted any absolute
  property value (`/`, `/data/system`, `..` components, trailing slash
  doubling) as a folder root writes saves into; deleted at tip with
  the DraStic wrapper, noted for the base record.
- `relabelWritten` failure is a log line only, and paths are
  prefix-matched (`/data/data/`, `/data/user/`, `/data/user_de/`)
  without normalisation, so a written path spelled through another
  prefix (raw storage spelling) is silently not relabelled.

## Cleared

- Azahar driver name validation: charset, length, leading dot and
  `.zip` suffix all checked before the name becomes a path; the note
  file itself is read `O_NOFOLLOW`.
- Cache temp write: `O_EXCL|O_NOFOLLOW`, 0600, fsync before rename,
  temp unlinked on failure — a planted link in `/data/system` is not
  followed.
- `readFile` refuses symlinks, FIFOs and non-regular files up front
  (`O_NOFOLLOW|O_NONBLOCK` + `S_ISREG`), so a planted FIFO cannot stall
  the launch.
- Relabel runs by argv, no shell, deduplicated, and names every shader
  folder from `retroarch-shaders` down to the file's folder.
- `romSeedSettingsFile`/`romSeedVersionNoteFile` exact-match the
  package; unknown packages get `""`, not a guessed path.
- `screensNow` index identity between display ids and gathered displays
  is sound; ghost displays are excluded from the panel search.

## Gaps

- Static review plus shape probes; no Android device run, so
  SurfaceFlinger state shapes, `/data/app` layout during an update, and
  `cmd package` output dialects are assessed from the code and Android
  contracts, not observed.
- Whether a same-size/same-mtime APK replacement or a
  `pkg-suffix` package occurs on shipped devices is unestablished; the
  cache-key and prefix shapes are by construction.
- Tip assessed by diff (`e3bf46149`), not by re-reading the moved
  `NanoDsLayoutIo.h` readFile/deviceIo or the new Flycast/PPSSPP
  romseed arms in full.
