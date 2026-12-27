# Adversarial review: `nano/NanoRomSeed.cpp`

Queue base `373eaef6` (1,607 lines). Current `linux-next` `6a4f8450`
changes this file +22/−25: `volumeOf`/`ppssppPlace` use the
`StorageNames` seam instead of hardcoded Android spellings, and
Joey64's Linux plain paths merge into the same `rom_folders` key
instead of `rom_folders_linux` (`mergeJoey64Linux` deleted); the
Linux writer gate at tip is derived from the settings file, so the
already-filed dead-Joey64-seeding HIGH appears fixed there. PR #164
(`af0ddc04`, remove/drastic-runner) is byte-identical to base for
`NanoRomSeed.{cpp,h}`. Findings below persist at tip unless noted.
Review only; no fixes.

Dedupe: the `NanoRomSeed_test.cpp` review already filed many
production bugs in this file — empty Joey64 DataStore never seeded,
`listedIn` alternate-spelling/false-positive grants, done-key
staleness, glue never executed, `Writer::shared`/writer-table test
gaps, PPSSPP Gold gate/writer mismatch, partial side effects and
read-back-failure-still-offered, running recheck only for grant
writers, symlink traversal + fsync durability inversion, records
truncation, backup collision/suppression, `.bak` preference,
`folderOf` vs grant-parser mismatch, duplicate XML element
first-vs-last, Dolphin `ISOPath` beyond count, index `strtol`
overflow, case-folding identity on Linux, grant breadth/ordering,
`persistedGrants` leniency, root-owned made folders, Joey64
protobuf strictness. Not re-raised; extensions are marked.

Run evidence: candidate triggers verified by compiling the base TU
(+ firmware `StorageNames.cpp`) under ASan/UBSan with throwaway
harnesses; no sanitizer errors. No device run.

## Architecture verdict

The engine is careful where designed to be: lexical `folderOf`
validation, copy-on-merge (no `*text` mutation on
`kSkip`/`kUnchanged`), CAS write contract, backup gate, running
check, offered-record, per-config records for RetroArch. Weak seams:
(1) the offered record is keyed by package, so settings-file
identity is treated as continuous across clear/recreate/move;
(2) substring "XML" parsing of other apps' prefs, verified by the
same substring search; (3) unbounded algorithmic cost inside the
16 MiB size cap; (4) hand-maintained tables (`kCanPlay`, `writers()`,
firmware `kFiles`, grant list) that must agree, failing silently
when they don't. The merge/plan core is genuinely shared; platform
difference is mostly behind `writerFor`'s plain form and the glue,
but that plain form conflates four axes (finding 11).

## Medium-high

### 1. Offered record keyed by package, not settings file — moved/recreated file never seeded

`NanoRomSeed.cpp:1317-1329,1418` (extension of deduped
done-key/recreate items). `sync` passes `rec = seed.pkg` for every
writer's main file; only RetroArch `moreFilesOf` gets a per-file
record (`:1426`). `seedFile` clears `before` only when Nano itself
makes the file (`made`, `:1270-1274,1308`). If the settings file's
identity changes or the app recreates it first, every previously
offered folder is filtered out and the run settles
`kUnchanged "offered before"` forever — a restart does not help.

- SeedlessDS/Yaba data cleared, user opens the app before Nano's
  next trigger: app recreates empty prefs, Nano reads it
  (`made=false`), offered record blocks re-seeding (harness:
  seed → replace with empty prefs → `kUnchanged`, file stays
  empty). `Writer::create` exists precisely to re-offer after a
  data clear; the app winning the race defeats it. Same shape
  during seeding itself: file absent → grants (seconds) → app
  first-starts and creates its file → create-only write refuses
  (`kLater`, correct) → next run `before` applies, folders neither
  listed nor re-offered (regrant requires `listed(v)`), settled.
- Flycast `home_directory` moved or PPSSPP memstick changed: fresh
  `emu.cfg`/`ppsspp.ini` at the new location, same package record,
  never seeded.
- Joey64/Azahar/Watermelon data clear + app-first recreation:
  same, and regrant doesn't fire because the folder is no longer
  `listed` (`:1320`).

Fix direction: record per canonical settings-file identity for all
writers (as `moreFilesOf` already does), with migration from the
package-only record; and/or treat a create-writer file lacking the
target key/set as fresh while an explicit empty value still means
user removal; on create-refusal drop `before` for that package once.

### 2. Quadratic CPU and ~32× memory amplification inside the 16 MiB cap

`:106-132`, `:391-397`, `:302-324`, `:1275`. `seedFile` rejects
>16 MiB, but the merges amplify what's left:

- `xmlDecode` (`:109`) does `find(';', i)` for every `&` and only
  then checks `semi - i > 10`. A value of `&`×n with no `;` is
  O(n²). Host-measured at base: 100k `&` = 69 ms, 200k = 269 ms,
  400k = 1,045 ms → a ~16 MiB `pref_game_directory`/`romsDirs`/set
  entry is ~25 min of worker CPU. Reachable via Yaba/ARMSX2/
  Watermelon/Seedless/Azahar prefs restored from card backup.
- `sameFolderKey` (`:394`) strips leading slashes with
  `rel.erase(0,1)` in a loop: O(n²) memmove. A tree URI
  `.../tree/primary%3A////…ROMs` in any existing list
  (Dolphin/PPSSPP/ARMSX2/Joey/set/Yaba/`urigrants`): 40k slashes =
  17 ms host-measured, 1M ≈ 10 s, 8M ≈ 10 min.
- `splitLines` materialises one `std::string` (32 B) per line: a
  16 MiB Dolphin.ini/ppsspp.ini/retroarch.cfg/emu.cfg of newlines
  (shared-storage/card files) is ~16M strings, >512 MB before any
  merge logic — OOM-kill territory for the root UI process, and
  the file persists so every trigger retries. `parseJsonStrings`
  has the same shape (`"","","…` in `romsDirs` → millions of
  strings).

Fix direction: bound the `;` search to `i+11`; strip slashes by
index, not erase; cap lines/entries/value length per format (real
configs are KBs — a 1 MiB / 100k-line cap loses nothing) or process
INI streaming; check size in `Env::read` before allocating (glue
currently reads up to 64 MiB, cap checked after).

### 3. Substring XML: comment/trailing-content elements edited, verified, recorded offered

`:150-162`, `:171-213`, `:1381-1382` (extension of deduped
duplicate-element item). `prefsReady` only requires `<map` and
`</map>` substrings somewhere; `findElement` finds the first
`<string name="…">` anywhere, including inside a comment or after
the real `</map>`; `putString` inserts before the *last*
`</map>`. Host-verified at base:

- Azahar prefs with `<!-- <string name="game_path">old</string> -->`
  and no real element → `kUnchanged` ("the user's folder"), never
  seeded.
- `<map></map><!-- </map> -->` → `game_path` inserted inside the
  comment; read-back merge returns `kUnchanged`, so `seedFile`
  reports seeded/verified and records offered. The app sees no
  `game_path` (or a malformed file) forever.
- Same shape for `mergeSet`, `mergeYaba2`, `mergeArmsx2`, and
  `mergeVersionNote` (`:835-869`).
- Serializer-shape exactness (`:173-207,729-741`): a valid prefs
  file from anything other than Android's serializer (single
  quotes, `name = "…"`, attribute order) is read as absent —
  Azahar's existing user `game_path` is missed and a second
  element inserted, which SharedPreferences last-wins makes
  effective, replacing the user's folder against the "single
  setting only while empty" rule (verified).

Trigger is a restored/hand-edited prefs file, not a hostile app —
but the consequence is silent permanent failure with false
verification, worse than `kSkip`. Fix: parse properly, or at
minimum reject comments/CDATA/multiple `<map>`/duplicate target
elements and require the target to be a direct child before the
sole closing `</map>` at EOF (modulo whitespace); verification
should compare against the app's parse, not the same substring
search.

## Medium

### 4. `seedersFor` hand table diverges from the ES-DE table: saturnjp, n64dd, triforce never reach standalone emulators

`:1057-1070`: YabaSanshiro 2 is `{saturn}` only, Joey64/M64Plus
`{n64}` only, Dolphin `{gc,gamecube,ngc,wii}` only. The caller
passes `{s.id, s.romDir, esdeCanon}` (`NanoMenuRomSeed.cpp:120`),
and `esdeCanonSystemName` returns `saturnjp`/`n64dd`/`triforce`
unchanged, so none matches. An ES-DE-imported `saturnjp` system
seeds RetroArch only; installed YabaSanshiro 2 — which
`NanoEsdeEmulators.inc:583` itself lists as a saturnjp standalone —
never gets the folder. Same: `n64dd` never seeds Joey64 (its Linux
definition declares `systems: [n64, n64dd]`), `triforce` never
seeds standalone Dolphin (`NanoEsdeEmulators.inc:693`). Alias
groups elsewhere already know these equivalences
(`NanoSystemsHeal.cpp:47,63`); `kCanPlay` is a second, poorer copy.
Fix direction: derive the can-play set from
`esdeSystemCommands(esde)` `pkg:` entries intersected with
`writers()` in the glue (keeping the deliberate Flycast
arcade/mame/consolearcade exclusion as an explicit deny-list); or
minimally add `saturnjp/segasaturn`, `n64dd/64dd`, `triforce` and
pin `seedersFor` against the ES-DE table minus documented
exclusions.

### 5. Single-worker per process, but Nano runs as two processes; offered/made records race

`sync()` (`:1388`) and the header state no concurrency contract.
Glue `sBusy/sPending/sDoneKey` coalesce within one process, and
settings writes are safe cross-process (CAS under `RaConfigLock`
flock). But Nano is two instances on dual-screen/Rotate topologies
(and home + overlay), each calling `romSeedFollow()` at init with
no instance gate, and a worker can live ~10 minutes (120 s
readiness wait + 20×30 s settings retries), so overlap is ordinary.
`noteOffered`/`noteMade` are unlocked read-modify-write over
`writePathFile`, which uses one fixed `<path>.tmp` for every writer
— two workers unlink each other's temp and rename stale content
over fresh. Lost offered lines mean a folder the user removed in
the emulator is re-offered and re-added next boot, breaking the
offer-once rule. Grants/backups are idempotent/O_EXCL and survive.
Fix direction: one cross-process flock around the whole run (or
every record RMW, with per-process temp names), or gate
`romSeedFollow` to one instance; state the contract in the header.

### 6. Backup is not bound to the file actually edited

`:1378-1379` (extension of planted-backup item). Backup stores the
text read at `:1265`; if the app edits the file between read and
backup, the CAS write fails, retry reads the newer file,
`backup()` returns true on the existing (stale) copy, and the newer
pre-edit version is edited with no backup of it. Restore then
loses the intervening app changes. Fix: backup must verify the
existing copy equals the current `original`, else keep another
copy; or take the backup inside the CAS.

### 7. Indexed INI lists: duplicate indices, gaps, empty slots counted as present

`:481-497,490-504,696-711` (extension of duplicate-XML and
ISOPath-beyond-count items). Dolphin collects keys from every
`ISOPath<n>` line including a duplicated index; PPSSPP likewise
for `Path<n>`. With `ISOPath0 = <seed>` followed by
`ISOPath0 = /other` (count 1), merge returns `kUnchanged` though
Dolphin's key map keeps the last value — the seed folder is not in
its list, and `seedFile` records it offered. Same for PPSSPP
`Path0` duplicated. `mergeVersionNote` reads the first
`last_version_code`; a duplicate pair `372` then `0`
(SharedPreferences last-wins → app sees 0) returns `kUnchanged`,
so Yaba's first-start reset the note exists to prevent can still
fire. All verified in harness. Separately `mergePpssppAt` appends
after `maxIndex+1`, preserving gaps: `Path0 =` (empty) +
`Path2 = …` → seeded folder lands at `Path3`; PPSSPP rewrites
pinned paths in order on save, i.e. its loader is sequential — an
empty/missing slot stops it, so the seeded path is unreachable
while verification (same key scan) passes. Fix: duplicate
index/element → `kSkip` (as duplicate sections already do), or
last-wins parsing matching the apps; fill the lowest empty/gap
index for PPSSPP.

### 8. Read-back verification vacuous for single-value writers; unlistable folders silently settled

`:552-557,804-832,1380-1383` (extension of deduped read-back item).
Verification is `merge(again, values) == kUnchanged`, but
`mergeRetroarch`/`mergeAzahar`/`mergeFlycast` return `kUnchanged`
for *any* non-empty current value, not equality with the intended
one. Harness: write callback stores
`rgui_browser_directory = "/somewhere/else"` → report is
`kSeeded "1 folder(s)"`, not "written, not verified". Relatedly, a
Yaba folder containing `;` is dropped by the merge yet recorded
offered on the `kUnchanged` path (`:1365`), and a Flycast `;`/`"`
folder settles `kUnchanged` unrecorded — either way no report ever
says the folder could not be listed. Fix: verify by parsing the
written value and comparing identity (`sameFolderKey`); surface
dropped-unlistable folders in the report note.

### 9. Recoverable malformed values drop user data or wedge seeding

`:437`, `:210-213`, `:762-779`. `mergeArmsx2` checks `romsDirs`
for `kBad` but reads legacy `roms` via `readString`, which returns
`""` for a `kBad` element (e.g. an extra attribute). Verified:
legacy folder present with `x="1"` attribute → `romsDirs` created
without it, and ARMSX2 reads legacy only while `romsDirs` is
missing, so the user's folder drops out of its library
permanently. Conversely `mergeSet` `kSkip`s forever on a
`<string />` empty child (how an empty-string set member may be
serialised) — settled, never seeded, no retry distinction. Fix:
`kBad` legacy = `kSkip`; accept `<string/>`/`<string></string>`
as empty members.

### 10. `plan` RetroArch start folder: root itself and top-level folders mishandled

`:1164-1184,1191-1192`. The root is chosen only if a system folder
is strictly below it (`root.rel + "/"` prefix, `:1166`); a
candidate equal to `romsRoot` doesn't count, and the shared-parent
fallback then seeds RetroArch's start folder to the root's parent
— broader than any folder the user configured — or fails entirely
when there is no parent. System folders directly under a volume
root (`/storage/emulated/0/ps2`, `/storage/<card>/gc`, reachable
via custom scan sources) have no parent `Folder` (volume root
isn't representable: `folderOf` rejects empty `rel`), so RetroArch
gets nothing, while the same folder one level deeper gets its
parent. Harness: `plan(ROMs, {ROMs})` → 0 seeds (or parent);
`plan(ROMs, {ROMs, ROMs/ps2})` → `ROMs`;
`plan(ROMs, {/storage/emulated/0/ps2})` → 0 seeds. Non-RetroArch
ordering treats root-equality as in-root (`:1193`); the `+ "/"`
test in `inRoot` also deprioritises a folder equal to the root for
single-setting writers, so an internal default can win over the
card root folder itself. Fix: equality counts as holding/in-root;
for top-level folders fall back to the folder itself (or represent
the volume root explicitly); never seed a parent above `romsRoot`.

## Medium-low / low

### 11. Table agreement and dead surface

- Four hand-maintained lists must agree with `writers()`
  (`:996-1023`, seven positional bools, no designated
  initializers): firmware `kFiles`, Linux gate/settings-file
  functions, `NanoUriGrant.APPS` (cross-checked, cleared). The
  firmware file list is not cross-checked; a writer with no
  `kFiles` entry gets `fileOf == ""`, reported as
  `kLater`/`kNoSettingsYet` (`:1264`) — indistinguishable from
  "app never opened", excluded from the log, and if it's the
  player retried 20×30 s on every trigger forever. The deduped
  Joey64/PPSSPP-Gold bugs were this class on Linux; tip partially
  fixes it by deriving the gate. Fix: designated initializers; a
  test enumerating `writers()` against firmware `kFiles` + the
  three found-file packages and against `seedersFor`'s table; a
  distinct outcome/log for "writer has no file on this platform".
- `retroarchSeedFile` (`:1027-1033`) is production-dead and its
  semantics (launch-config-else-default, one file) have diverged
  from the glue's romseed53-5 both-files rule
  (`NanoMenuRomSeed.cpp:290-311`). Only the unit test calls it,
  pinning obsolete behavior, while `docs/linux/DECISIONS.md`
  CU-W40-C2-1 still claims the menu reads the config "through the
  shared `nanoromseed::retroarchSeedFile`". Re-wiring per the docs
  regresses romseed53-5. Delete function + test, or route the glue
  through a shared both-files helper; correct the decision doc.
- `writerFor` plain form (`:1035-1049`) flips
  `needsGrant`/`uri`/`shared`/`merge`/`create` together and
  inherits `single`/`library`/`versionNote`/`versionCode` from the
  Android row; `shared=true` is forced to mean "edit in place,
  keep owner/mode", and the caller's `absent` only answers for
  `!shared`, so a plain-form writer can never create its file. A
  future Linux writer that is single-value, needs a version note,
  or lives app-private cannot be expressed. Today only Joey64
  uses it and all inherited flags are false — latent. Fix:
  explicit per-platform rows or named-field construction, split
  `shared` into location vs write strategy.
- Dead/facade header surface: `allSettled(reports)` one-arg
  (`:1433`, test-only); `mergePpsspp` (`:728`) shadowed by
  `mergeAt` in `seedFile` (`:1276-1277`), never called in
  production; `SystemFolders::system` set by glue, never read by
  `plan()`; `hasWriter`/`writerFor`/all `merge*` public but
  internal/test-only.

### 12. Smaller real issues

- PPSSPP merge never sets `CurrentDirectory` when `[General]` is
  absent (`:657,690-716`), but folders are still recorded
  offered; when PPSSPP later writes `[General]` with its default,
  Nano won't revisit (finding 1's filter). Dolphin/Flycast create
  their missing section; PPSSPP is the inconsistent one. Verified:
  empty ini → only `[PinnedPaths]` written. Fix: add `[General]` +
  `CurrentDirectory` when the section is missing.
- Dolphin/Flycast INI section detection doesn't strip a BOM,
  unlike PPSSPP (`:456-462,561-565` vs `:607-610`). A BOM'd
  `Dolphin.ini`/`emu.cfg` (Notepad) has its first section
  unrecognized, so merge appends a second `[General]`/`[config]`
  instead of editing in place (verified); Nano's own
  duplicate-section `kSkip` then refuses every later seed of the
  file it just wrote. Fix: share PPSSPP's `iniText` BOM handling.
- `plan` ordering contract implicit (`:1127-1155`): `make` runs
  when the entry carrying `makeDir` is processed; other
  emulators' entries must already contain the made path and be
  processed after it, or they silently miss the folder. The sole
  caller does player-first, but the header doesn't state it, and
  `plan` performs the `make` side effect based only on
  `hasWriter` — installed/platform gating is the caller's burden.
  Caller-side: `makeDirFor`'s `done` set is
  `offeredOf(player) + made`, so switching a system's player after
  a folder was offered to the previous emulator (card out) can
  make an internal folder in its place. Fix: two passes (make
  first, then collect), document/enforce; union `done` over all
  seeders for the system.
- Plain-path values written raw into XML/protobuf (`:58-80`
  allows bytes ≥0x80 unchecked, `:135-146`, `:822-830`,
  `:924-990`). URI writers are safe (`pctEncode`), but Yaba's XML
  string and Joey64's protobuf field receive `folderPath` bytes
  verbatim. A folder name that isn't valid UTF-8 (crafted ext4
  card) or contains U+FFFE/U+FFFF makes the whole prefs/DataStore
  file unparseable by the app — all its settings, not just the
  folder list. Android shared storage normally enforces UTF-8,
  hence low. Fix: validate UTF-8/XML-1.0 chars in `allowedRel`
  for plain-path writers, or skip that folder.
- `textGrants` misses `<uri-grant\n…>` (`:1565-1591`): search is
  for `"<uri-grant "` with a literal space; a newline/tab after
  the tag name yields zero keys but returns true (no fallback), so
  `grantedOf` reports nothing granted and every trigger re-grants,
  rewriting `urigrants.xml` each home start. Fix: fail closed to
  the offered fallback when `<uri-grant` appears but none parse.

## Refactors, in leverage order

1. Bind the offered record to settings-file identity (per-file
   records for all writers, as RetroArch `moreFilesOf` already
   does), with package-record migration; create-writer freshness
   rule for app-recreated empty files.
2. One cross-process flock (or instance gate) for the seeding run;
   per-process temp names for record writes; state the concurrency
   contract in `NanoRomSeed.h`.
3. Real XML parsing for prefs (or strict shape validation:
   no comments/CDATA/duplicates, sole `</map>` at EOF), and
   verification against the app's parse with value-identity
   comparison for single-value writers.
4. Bounded merge cost: `;`-search bound, index-based slash strip,
   per-format line/entry/value caps, size check before allocation.
5. Derive `kCanPlay` from the ES-DE command table intersected with
   `writers()`; enumerate `writers()` against firmware `kFiles`
   and the grant list in tests; designated initializers / explicit
   per-platform writer rows; delete `retroarchSeedFile` and the
   dead header surface.

## Checked and cleared

- Shipped-app completeness (Android): every shipped standalone
  with its own game list has a writer; hakuX/ScummVM/Vita3K
  exclusions deliberate. Alternate packages (PPSSPP Gold aside,
  already filed) not shipped, consistently unseeded. Linux gate
  seeding only RetroArch/Flycast/PPSSPP/Joey64 is coherent
  (Yaba/SeedlessDS launch-only, Mupen inert by decision).
- Grant list: `NanoUriGrant.APPS` exactly matches the seven
  `needsGrant` writers plus hakuX/ScummVM, pinned by
  `test_romseed.py`. Firmware `kFiles` today covers exactly the
  eight fixed-file writers; RetroArch/Flycast/PPSSPP files found
  by glue with realpath containment.
- `plan` seed-pointer handling (no reallocation while a `Seed*`
  is live), sort comparator strict weak ordering, mounted+exists
  gating, make-dir volume/alias/done rules; `sync` libraries
  last, grants before library write, per-file RetroArch records;
  `seedLibrary` retry after failure still works.
- Merges don't mutate `*text` on `kSkip`/`kUnchanged` (including
  `prefsReady` normalization); Joey64 protobuf length/varint
  bounds, non-target entries byte-for-byte, duplicate target key
  `kSkip`; ABX parser bounds-checked; `persistedGrants` clears
  keys on failure so caller falls back.
- `folderOf` prefix boundaries, `..`/`.`/`//`/control/`:`/`|`/`\`/
  edge-space rejection, protected first component, `romDir`
  traversal rejected; delimiter injection into list formats
  filtered/pct-encoded, no INI line injection (RetroArch `"`
  deduped).
- Duplicate `[General]`/`[config]`/`[PinnedPaths]` sections
  `kSkip`; last-wins for single INI keys; Dolphin count
  validation; PPSSPP BOM/CRLF preservation.
- Threading in-process: event-driven triggers (six call sites, none
  per-frame), no mutable globals, worker coalesces latest-wins,
  running-check repeated after grants. Offered keys unify URI and
  plain-path forms via `sameFolderKey`.

## Gaps

No device run; app-side parser behaviours (Dolphin/PPSSPP
duplicate-section/key resolution and sequential pinned-path
loading, Flycast section merging, SharedPreferences last-wins and
empty-string serialisation) inferred from repo docs/platform
behaviour, not executed against the apps. Glue
(`NanoMenuRomSeed.cpp`, platform seams) read for contracts only.
Dual-process overlap inferred from two-instance topology comments
and init call sites, not observed. Dedupe by prior report text.
