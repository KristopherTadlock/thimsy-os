# Adversarial review: `nano/platform/linux/EmulatorPaths.cpp`

Date: 2026-12-24. Queue base: `373eaef6` (445 lines). Current
`origin/linux-next` tip when checked: `e3bf46149`; the file is 305 lines
there (the DraStic rows/props/descriptions deleted, `plainFileIo` moved to
shared `NanoDsLayoutIo`, `retroarchDefaultDirFor` moved to `Emulators.cpp`,
the romseed writer gate derived from the settings file, a `yaba2Ini` layout
field added). Findings below say where the tip already removes the base
shape; the BIOS-layout identity, ScummVM-listing, extension-cache and
seedless-confinement findings stand at tip. Review only; no fixes.

Evidence: read the file, `platform/seams/EmulatorPaths.h`, the firmware and
host siblings, `platform/linux/Emulators.h`, `NanoEmuDefs.h`/`.cpp`
(definition validation, `byPackage`, `expand`, `extensionsFor`),
`NanoBiosWorker.h`/`.cpp` (how `slotDirs`/`allowedRoots`/`scummvmIni` are
consumed), `NanoBiosUtil.cpp` (`appFileRead`/`appFileWrite` confinement),
`NanoDsLayout.h` (the `Io`/`Places` contracts), `DsLayoutPlaces.cpp`, the
ScummVM-list caller in `NanoMenuXmb.cpp`, and `emulators_test.cpp`'s
coverage of these functions. Probe-verified the BIOS ini/extra split, the
seedless home-check dialect, `mkdirs` empty/relative shapes and the
create-mode forcing by compiling the shapes under
`~/workspace/projects/review-emulatorpaths-extract/` (cleaned up after).

Dedupe: the main review already filed Joey64 ROM seeding dead on Linux
(the base writer list excludes Joey64 despite its implemented writer; the
tip derives the gate and fixes it), the NanoEmuDefs review filed
first-match package claiming and user-definition steering in general, the
firmware EmulatorPaths review filed its own `readFile` cap-before-read and
DraStic property shapes, and the NanoBiosWorker review filed Android-path
fallbacks for slots with no layout folder. Those are cited, not re-raised.
New material is this file's own identity, cache and contract shapes.

## Verdict

The centre is right: Linux answers come from the definitions, the romseed
settings file is confined lexically to `/storage`, the definition's own
config home and the writer's file name with no `.`/`..`/empty part,
SeedlessDS's home must sit under `/storage`, the BIOS layout resets a
reused `Layout` field by field, the plain Io refuses a final-component
link and keeps an existing file's mode, and the prefs-version parse is
strict. The weaknesses are identity and failure honesty at the joins: the
BIOS layout's slot ownership is definition order with a ScummVM exception
that runs the other way, ScummVM listing never asks whether ScummVM can
run, the extension cache remembers a miss forever, and the plain Io does
not keep the owner/mode contract its header states. No critical; several
medium-high.

## Medium-high

### 1. BIOS slot ownership is definition order, and ScummVM's runs backwards

`biosLayoutFor` (68-99) takes each slot from the first definition that
names it — installed or not, shown on this device or not, image or user —
and never revisits it. A hidden or uninstalled image definition claiming
`flycast` therefore blocks a later installed definition's target, and a
user definition can claim any slot the image leaves unclaimed. The
`installed` lambda is a separate answer; nothing ties a slot's folder to
the definition that can actually run.

ScummVM is the exception, and it inverts the rule: its target is never put
in `slotDirs`, so the `count` guard never fires for it and
`scummvmExtraDefault` is **last**-wins, while `scummvmIni` is first-wins.
Probe: two ScummVM definitions yield ini from the first and extra folder
from the second. In production order (image first, user second) that means
a user definition with a `scummvm` bios target silently overrides the
image's extra folder — the folder the worker then writes into the image
ScummVM's own ini as `extrapath` — while every other slot is protected by
first-wins. The worker's canonicalisation against `allowedRoots`
(`/storage`) blunts where the folder can point, but not whose it is.
`scummvmIni` itself is taken unconfined from the first `scummvm_ini`
definition's `configMain`; only the image-first order and `appFileWrite`'s
link-refusing walk keep a user definition from naming the file the worker
rewrites, and with no image ScummVM definition a user one names it
anywhere Nano can write. The tip adds `yaba2Ini` taken from the slot's own
definition — the pairing ScummVM's ini/extra do not get.

`fill` compounds the silence: a bios template naming any placeholder but
`{card}`/`{home}` (both other known placeholders pass definition
validation), or `{home}` on a definition with no config home, expands to
`""` and the slot is dropped with no log — even when a `no_card_dir`
fallback exists but a card happens to be in use. The worker then falls
back to its Android path for that slot (filed there); nothing here says
the definition's target was unusable.

### 2. ScummVM games list from a definition that cannot run

`scummvmListsGames` and `scummvmIniPath` (331-339) answer from
`byPackage` alone — no installed or visibility check, unlike
`scummvmGone` beside them. The caller reads the ini first and only asks
`scummvmGone` when the ini cannot be read, so an uninstalled or
device-hidden ScummVM whose ini survives (the normal case: config under
`/storage/.config` outlives the program) keeps its game list synced and
shown indefinitely; `gone` is only ever reached when the settings file is
also missing. First-match package claiming (filed in the NanoEmuDefs
review) decides whose ini that is when two definitions claim the package.

### 3. The extension cache remembers a miss forever, keyed by core name alone

`contentExtensions` (377-394) caches per core name for the life of the
process, including the empty answer. A core whose info file is not there
at first look — core installed later, info file landed by an update, the
frontend definition's `coreInfoDir` corrected — returns no extensions
until Nano restarts, and the caller treats `""` as "leave the choice to
the system and catalog lists", so multi-disc grouping silently uses the
wrong list. The key is the bare core name: nothing ties the cached answer
to the definition or info file it came from. The cache is also unbounded
in distinct core names, and a non-empty `coreSo` that names no core
returns `""` without ever consulting the `package` argument the seam
offers as the alternative identity. Two threads missing together both
read the info file and race to store; benign today because the value is
the same, but the mutex protects the map, not the answer's freshness.

### 4. `plainFileIo` does not keep the `Io` contract (base; moved at tip)

The header promises write keeps owner and mode, create writes "with its
folder's owner", mkdirs makes folders "with their parent's owner"
(`NanoDsLayout.h:342-356`). `replacePlain` (219-251) keeps only the mode
bits — including setuid/setgid/sticky (`& 07777`) carried onto the new
inode — and never chowns, so a rewrite changes the file's owner to
Nano's; a create forces `0644` through `fchmod` whatever the umask or
folder mode says (probe: `0644` under umask `077`), so a newly created
prefs file is world-readable where the folder was not. The temp is a
fixed name (`<file>.thimsy-tmp`) unlinked first: two concurrent writers
of one file unlink each other's temp, and one rename then fails or lands
the other's text — the exact shape `appFileWrite`'s per-thread temp name
was changed to avoid. There is no directory fsync after the rename, so
the synced file can still vanish in a crash; `close(fd)`'s result is
ignored on both paths; and `EINTR` on read or write is reported as
failure rather than retried. `mustExist` is an `lstat` before the
rename: a file deleted in between is recreated by a write that promised
to need it. At the tip this code lives in shared `NanoDsLayoutIo`; the
base shapes are recorded here, the moved copy was not re-read in full.

### 5. `readPlain`'s cap is checked before the read, and `write` builds on a failed read

`readPlain` (199-217) rejects `st_size > 16 MiB`, then appends until EOF
with no bound — a file growing during the read (SeedlessDS rewriting its
prefs while the layout step reads) is taken whole into memory however
large it becomes; on a read error it returns false with `out` partially
filled. The firmware sibling's identical shape is already filed; this is
the Linux copy. `io.write` then treats any read failure — too large,
transient error — as "not already equal" and replaces the file anyway,
so a prefs file that grew past the cap is truncated to the layout step's
text rather than left alone.

### 6. SeedlessDS confinement is lexical; the Io follows intermediate links

`seedlessDataDirFor` (149-160) checks the config home's spelling:
under `/storage/`, no `/../`, no trailing `/..`. Probe: `/storage/.`,
`/storage//etc`, `/storage/./.config/x` all pass (definition validation
rejects the `.` and empty parts today, so those are constructed-defs
shapes). What validation cannot reject is a symlinked component:
`/storage/.config/seedlessds` as a link to elsewhere passes every check,
and `plainFileIo` follows intermediate links everywhere — `stat` in
`isDir`/`mkdirs`, path concatenation in read/write/create; only the
final component is `O_NOFOLLOW`. The layout step then reads and rewrites
SeedlessDS's prefs wherever the link points, as Nano's user. The romseed
settings file has the same lexical shape but its writer walks components
with `O_NOFOLLOW`, so the exposure is this file's Io, not the path
check alone. A user definition claiming SeedlessDS's package is blunted
by image-first first-match (filed), but the link needs no definition at
all — only write access to `/storage/.config`, which games share.

### 7. DraStic folders: any absolute property, unexpanded definition folders (base; deleted at tip)

`drasticDataDir`/`drasticCheatsDir` (356-371) accept any absolute
property value — `/`, `/storage/../etc`, a trailing slash that doubles
into `//cheats` — as the folder a launch reads and writes saves in, with
no check that the DraStic rows are even shown or a definition runnable.
The definition fallback returns `folders["data"]`/`["cheats"]` verbatim,
but definition validation allows those values to carry `{card}`/`{home}`
placeholders, which nothing here expands: a definition naming
`{home}/drastic` yields that literal string as a folder. No shipped
definition names `folders` today, and the whole DraStic arm is deleted
at the tip with the wrapper; recorded for the base, alongside the
firmware sibling's filed property shape.

## Medium

- `dsLayoutPlacesFor` (176-197) fills only some `Places` fields and
  returns early leaving `*p` untouched for a non-Seedless package or no
  runnable definition. That is "no Io, nothing written" only for a fresh
  `Places`; a reused one keeps the previous call's `io`, `seedlessData`
  and Android-default `melonData`/`azaharData`/`azaharUser`, and the seam
  header does not say fresh-only. The caller passes a fresh struct today.
  Dual is demoted to Docked with `second` cleared, but `panel`/`main`
  geometry is taken as measured with no consistency check.
- `mkdirs` (281-296) returns success for an empty path (nothing made),
  and a relative path is concatenated onto `root` with no separator —
  probe: `mkdirs(root, "rel")` created the sibling `rootrel`. An `EEXIST`
  from the mkdir race is accepted without re-checking the winner is a
  directory, so a regular file created between the `stat` and the
  `mkdir` at the final component reports success. Existing components
  are `stat`-followed, so a symlinked component is created through.
- `retroarchDefaultDirFor` (307-315) has none of the confinement its
  neighbours apply: any config home answers (`/etc` → `/etc/saves`), `/`
  answers `/saves` (a test codifies it), a relative home answers a
  relative folder. The frontend definition is image-only, which blunts
  it; moved to `Emulators.cpp` at the tip.
- `romSeedReady` (431-435) is false forever if the platform has no
  volumes object, with no log: seeding waits a second at a time for a
  condition that cannot change. It also says nothing about
  `/storage/.config` being writable; the writers discover that separately.
- `biosLayout` snapshots `cardRoot` and the definitions at layout
  creation; a card swapped during the install leaves slot folders naming
  the old card. The layout is built per worker run, so the window is one
  install, but nothing rechecks the card at write time here.
- `seedlessPrefsVersion` accepts 18-digit and leading-zero forms
  (`000111` is 111); harmless against the equality gate in `run()`, but
  the version identity is numeric, not the file's text.

## Cleared

- `romSeedSettingsFileFor`: exact package gate, under `/storage` and the
  definition's own config home, the writer's exact file name, and every
  part checked for empty/`.`/`..` — a definition cannot point the seeding
  at another program's file by spelling. (The base writer-list omission
  of Joey64 is the main review's filed HIGH; the tip derives the gate.)
- `biosLayoutFor` resets every `Layout` field it owns, so a reused layout
  carries nothing from a previous platform answer; the manifest folder is
  a constant, not definition-steered.
- `readPlain`/`replacePlain` refuse a final-component link, FIFO or
  directory (`O_NOFOLLOW | O_NONBLOCK` + `S_ISREG`, `lstat` before
  rename), the temp is `O_EXCL`, and an existing file's mode is kept.
- `dsLayoutPlacesFor` demotes Dual (one output per game on Linux) and
  clears `second`, rather than handing the shared step a shape it would
  write for two screens.
- `seedlessPrefsVersion` is strict where it matters: blanks around one
  decimal number, everything else -1, no `atoll` prefix parsing.
- `contentExtensions`' cache map itself is mutex-guarded and the
  definitions are loaded once; the seam's any-thread promise holds for
  the map.

## Gaps

- Static review plus shape probes; no device run, so card-swap timing,
  ScummVM ini survival across uninstall, core-info arrival after first
  look, and symlinked `.config` components are assessed from call sites
  and contracts, not observed.
- The tip's moved `NanoDsLayoutIo` and `retroarchDefaultDirFor` were
  located by grep/diff, not re-read in full; whether the plain-Io
  contract shapes moved with them is unestablished.
- Whether a user definition claiming a `scummvm` bios target, or a
  second ScummVM definition at all, occurs on shipped devices is
  unestablished; the ini/extra split is by construction.
