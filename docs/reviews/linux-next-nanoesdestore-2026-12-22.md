# Adversarial review: `nano/NanoEsdeStore.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (2,206 lines). The file is
byte-identical at current linux-next `54a8247f` and on PR #164
(`remove/drastic-runner`).

Deduped against PR #160: predictable-temp symlink truncation
(NanoSdMove M1, NanoMenuScraper medium-high 1 — this file's
`esdeWriteAtomic` is another instance, noted below), uncapped
`gamelist.xml` DOM parse (NanoThemeEngine M1 — extended below to
the writer/flags/import/custom-systems paths), cloneable card
identity (NanoSdMove), scrape-index art-path unlink outside store
mode (NanoMenu.h M8), and the 91-char property cap are cited, not
re-raised. What follows is new or a material extension.

## Architecture verdict

The ES-DE folder as Nano's store, in one `[core]` TU of
`NanoMenu::` methods: store discovery/card-follow, gamelist
read-modify-write on a dedicated writer thread, favourites/hidden/
titles/recents load, collections, `es_settings.xml` get/set,
played journal with cross-process claim files, change sweep,
places save/restore across reloads, one-time emulator-label
import, custom-systems write, and settings-to-properties sync.
The writer-thread design is genuinely good (batches, claims,
MTP hold, drain semantics) and the label import is careful
(catalog-only emulators). But the trust boundary is not drawn:
everything on the card — gamelist paths, collection lines,
settings, folder names — is treated as well-formed ES-DE output
rather than untrusted input to a root UI, and containment checks
that exist for `ROMDirectory` (`esdeStoragePath`, `:823`) are
absent for game paths. Platform leakage is structural despite
the seams: `<cutils/properties.h>`/`<log/log.h>`/
`<utils/SystemClock.h>` included directly, `persist.gammaos.*`
properties, hardcoded `/storage/emulated/0/ES-DE`,
`/mnt/media_rw/`, `/data/media/0/`, `/sdcard/`,
`/data/system/nano_*`; card-follow only works under `/storage/`
(`:191`), so a Linux store elsewhere silently loses it and
Linux must fake the Android layout for the rest. Identity is
path strings, mtime+size stamps, and `st_dev` throughout.
No compiled test links this TU (source-text pins only, as with
its neighbours).

## High

### 1. Gamelist/collection paths traverse out of the system root; arbitrary files become games

`esdeFindGame` (`:263-286`) skips only empty and `.` components;
`..` is preserved through the case-resolution walk and
`access()` follows it, as do symlinked components. A gamelist
`<path>../../../../data/…/file</path>` with `<favorite>true`
(`:740-772`), a collection `%ROMPATH%/../../../../…` line, or
an `emulators.json` `"game":"snes/../../…"` (`:1990`) resolves
outside the ROM root and enters Favourites/Hidden/Collections/
Recents as a managed, launchable ROM identity handed to an
emulator/core as root; delete/rename downstream inherits the
arbitrary path. Absolute collection lines (`:960-973`) get no
`esdeStoragePath()` check at all in this file, and Android's
`canonicalStorePath` reads paths as-is, so `/etc/passwd` or
`/data/…` split into parent/basename and are accepted.
`rel="."`/`".."` resolve to directories themselves as "games".
The `..` guard exists in this same file for `ROMDirectory`
(`:824`) — it was just never applied here.

### 2. Unbounded XML DOM parse on the render thread (extension of NanoThemeEngine M1)

`tinyxml2::LoadFile` with no size/entry/depth cap at `:410`
(writer), `:733` (flags load, render thread), `:1940` (label
import), `:2072` (custom systems) — all bypassing
`esdeReadFile`'s 64 MiB cap (`:123`). A multi-hundred-MB or
deeply nested gamelist OOMs/stack-overflows the privileged UI
on card insert and on every sweep-detected change; entry count
is unbounded and names/played paths are duplicated once per
root (`:773-780`), each import entry triggering `findGame`
syscalls (`:1957`) and each `emulators.json` item (up to
64 MiB of JSON) a linear catalog scan. A FIFO planted at
`gamelist.xml`/`custom-*.cfg`/`es_settings.xml` also blocks
the render thread in `open` forever: `esdeReadFile` (`:119`)
has no `O_NONBLOCK`/`O_NOFOLLOW`/`S_ISREG` check, returns a
truncated prefix as success for a growing file, and a negative
`st_size` passes the cap check into a throwing `resize`.

## Medium-high

### 3. Store writes follow symlinked directories and the shared `.nanotmp`

`esdeWriteAtomic` (`:95-116`) opens predictable
`path + ".nanotmp"` `O_CREAT|O_TRUNC` without
`O_NOFOLLOW|O_EXCL` (the NanoSdMove M1 shape, here covering
every gamelist/collection/settings/custom-systems write), and
`esdeMkdirs` plus the lexical `under` prefix check never
resolve symlinks: a symlinked `gamelists/<system>/`,
`settings/`, `collections/` or `custom_systems/` on a
symlink-capable games drive redirects root writes outside the
ES-DE folder, and a planted `.nanotmp` symlink truncates its
target before the rename. Callers without `under`
(collections/settings/custom-systems) also recreate a deleted
ES-DE folder tree, resurrecting a store the user removed —
the gamelist path explicitly guards against this, the others
don't. FAT/exFAT cards cap the symlink half; ext/F2FS don't.

### 4. Card identity is path + `st_dev`; a missed swap syncs the old card's state onto the new one

`esdeStoreIdentity` (`:218-222`) is dir + device number, which
a different card in the same slot (or FUSE mount) commonly
reuses. If the swap happens while the sweep is gated (app
launched, MTP, gamelist busy), old collection/flag/name
snapshots stay authoritative and `esdeStoreSaveCollections`
writes, renames and unlinks (`:1036-1037`) on whatever now
occupies the path. In-flight writer batches are likewise
bound only by `access(esdeDir, F_OK)` (`:405`), so a same-path
replacement card receives the previous card's play counts and
favourite edits. Change detection is mtime+size only
(`:226-232`, `:722-725`): FAT's 2-second granularity and
timestamp-preserving copies make same-size external edits
invisible indefinitely. Card-follow (`:189-214`) is the mirror
problem: any writable volume containing the same relative
folder permanently becomes the store via the persist property,
no identity/content check or confirmation, reinserting the
original does not switch back, and both `property_set` calls
ignore failure — a >91-char path fails to set while pending
edits are dropped and the log claims the new folder is in use.

### 5. Gamelist read-modify-write has no lock; last writer wins the whole file

The writer thread is per-process (`:492-561`); home and
overlay Nano, the ES-DE app, and a computer can each load the
same gamelist, edit different games, and rename over each
other, sharing the identical `.nanotmp` path so interleaved
truncating writes can rename mixed/corrupt XML into place.
Nothing re-checks the file between `LoadFile` (`:410`) and
rename (`:112`). The import lock has the same shape:
`gameEmusImportLabels` proceeds "imported without it" when
the file lock isn't held (`:1862-1880`).

### 6. Failed/dropped edits are never retried, but state says "saved"

`esdeStoreSaveFlag` advances `synced = now` (`:792`) and
`esdeStoreSaveNames` replaces `mEsdeStoreNames` (`:1393`)
immediately after queueing; if the flush drops pending edits
(card out, `:612-614`) or the writer fails (banner only,
`:658`), the change is lost with no requeue and the UI shows
it until the next reload silently reverts it. Play claims get
a wait-file retry; favourite/hidden/name edits don't.
`esdeGamelistDrain` (`:665-680`) returns `true` ("written")
both when a flush dropped everything and when a batch failed.
Collections set `mEsdeCollectionFiles = now` (`:1051`) even
when individual writes/clashes failed. A pending
`\x01remove` slot is also never cleared by a later real edit
(`:367-385`, writer checks remove first `:439-442`): remove a
game, re-favourite it within the flush window (800 ms, up to
a minute under MTP hold), and the entry is deleted anyway.

## Medium

- **Corrupt/partial gamelist silently empties the library
  view** (`:698-779`): parse failure caches `parsed=true` with
  empty favourites/hidden/titles/recents and the bad file's
  stamp, no log or banner; hidden games reappear until the
  file changes again. Partial-copy reads are trusted the same
  way (`:1512-1523,1666-1692`): sweep suppression covers MTP
  but not network/ES-DE copies, and a truncated-but-parseable
  file mid-copy loads as empty/partial, after which a user
  edit diff-syncs deletions back and `esdeStoreApplySettings`
  can write `ROMDirectory` into a half-copied
  `es_settings.xml`. The writers correctly refuse unparseable
  gamelists/custom-systems; settings/collections don't.
- **Sweep quadratic and unbounded in card-controlled entries**
  (`:1564-1656`): every `collections/custom-*.cfg` is added
  with linear-scan dedup (O(N²) build) and stat'd every
  2 seconds forever; 100k planted files permanently saturate
  the UI tick. `CollectionSystemsCustom` with millions of
  names dedups/sorts quadratically (`:896-930`, comparator
  calls linear `rank()`), and a just-under-64 MiB
  `es_settings.xml` is re-read whole per get — settings apply
  re-reads it ~12× plus ROM-directory lookups (`:813-818,
  1101-1115,2157-2170`), ~800 MiB of card I/O per refresh.
- **Reload baseline race** (`:1499-1532`): reload clears the
  sweep and loads, baseline built on a later tick, so an
  external change during the reload is captured as baseline
  and never re-read. `esdeStoreRefresh` builds before
  refreshing (`:1655`); reload does the opposite.
- **One-time label import completes irreversibly on partial
  data** (`:1867,1938-1968`): `done` depends only on
  unreadable gamelists — a momentarily 0-byte/missing gamelist
  mid-copy is "no labels", a malformed `emulators.json`
  returns with `items` null, and the import still completes,
  losing those picks forever. The retry pass is keyed by
  folder name with no store identity, so a card swap between
  passes skips card B's "already imported" folders while
  card A's picks persist.
- **Played journal unbounded and silently discarded**
  (`:1169-1175,1277-1327`): appends with no cap/rotation/
  fsync; once a claimed journal exceeds the 64 MiB read cap,
  `:1299` ignores the failure, treats it as empty, and
  `esdePlayedFinish` unlinks the claim — all those plays
  deleted. Timestamps are string-compared only, so
  `99999999T999999` never expires and pins `<lastplayed>`/
  Recently Played via the if-later rule; recents rebuild
  sorts and resolves unbounded fake entries every refresh
  (`:1997-2015`). Orphan adoption renames every orphan to the
  same `<pid>a` path (`:1227-1274`), so a failed first read
  lets the second rename overwrite it; same-exe PID reuse
  strands claims.
- **`es_settings.xml` substring parser differential**
  (`:1088-1138`): `esdeSettingLine` finds the first textual
  `name="key"` even inside a comment/CDATA/another value —
  get returns a commented-out value, set rewrites the comment
  (deriving a bogus tag) and reports success while ES-DE
  reads the real setting; duplicate keys read first here,
  possibly last in ES-DE; single-quoted attributes and
  numeric entities unrecognised.
- **Card settings persist on the device** (`:2155-2180`):
  scraper engine/region/overwrite/media toggles from
  `es_settings.xml` are written to `persist.*` — inserting a
  card permanently reconfigures the device, last card wins,
  no restore on removal (values are allowlisted, which is
  the saving grace). `ROMDirectory` may name all of
  `/storage/emulated/0`; `romSeedFollow()` then seeds
  emulator ROM folders there. Default-store auto-adoption
  (`:1405-1419`) adopts any platform-named directory with no
  ES-DE marker/containment check, notice suppressed, retries
  every 2 s forever on failure, and re-adopts within 2 s if
  the user deliberately unsets the store.
- **Places restore breaks selection invariants**
  (`:1743-1819`): `mEsdeSysSel` is never remapped while
  `mEsdeGameSel` is set from the found system — wrong system,
  wrong game after reorder/removal; generic level `sel` only
  updates when its key is found, so a vanished game plus a
  shrunken list can leave `sel` out of range; empty-list
  clamp yields `sel=0` on an empty list (`:1776,2033`);
  `p.roms` keyed by `sys.id` collides on duplicate
  card-defined ids. Roots cache has the same id collision
  (`:296-324`), attributing one system's roots — and gamelist
  writes — to another.

## Medium-low / low

- Case-correction listing unreachable on case-sensitive
  filesystems (`:263-267`): exact-spelling `access()` gate
  runs before the per-folder case listing, so a PC-written
  gamelist with different case drops the game on ext4 —
  precisely where the listing is needed.
- Duplicate `<game>` entries/fields only first-edited
  (`:432,457`); non-canonical existing paths don't match the
  edit key, creating duplicates and orphaning metadata;
  `<playcount>` via `atol` (overflow UB); whole-file tinyxml2
  reprint drops comments/DTD/formatting despite the "keeping
  everything Nano does not know" claim (`:32-33,482`).
- Titles keyed under every root (`:775`) — same relpath in
  `megadrive/` and `genesis/` shares one title; played
  entries try roots in order, recents can show the wrong game.
- Sentinel collisions (`:367-385,1026-1027,1171,1365-1379`):
  scrape/user titles beginning `\x01+`/`\x02`/`\x03` are
  control codes; newline in a ROM filename injects collection
  lines and fake journal entries (ext4 only).
- Collection identity lossy (`:888-1051`): sanitized names
  change identity on reload, `Foo`/`foo` load the same FAT
  file twice, ASCII-only lowering misses Unicode collisions,
  case-only rename can overwrite a distinct destination,
  externally deleted collection resurrects from cache, kept
  lines point at the old card location.
- Stale-cache facades (`:720-768,932-979`): resolution keyed
  to a commutative hash signature / ROM counts, not
  identities or existence; same-count replacements and
  hidden-file add/remove stay stale; flags cache never pruned
  across card swaps (`:722`).
- Writer queue unbounded while stuck on a slow card;
  `sched_setscheduler`/`setpriority` failures ignored
  (`:546-549`), so the writer can retain `SCHED_FIFO`/nice
  −20 while parsing; busy writer indefinitely freezes store
  refresh with no timeout (`:1424-1483`).
- Durability overstated (`:95-117,1169-1203`): tmp fsync'd,
  parent directory never; journal appends not fsync'd, torn
  final line merges with next append; single `write()` not
  looped. Play claims are deleted on the strength of a write
  whose rename may not survive power loss.
- Rating/date parsing (`:1338-1362`): `strtod("nan")` slips
  the clamp and formats as a rating; date extracts all digits
  unvalidated (`12/31/1999` → invalid ES-DE date).
- `esdeVolume` prefix without boundary (`/storage/emulated/
  0evil`, `:806-818`); collection-line first-`/roms/` rewrite
  (`:872-883`); `~foo` expands to a sibling, `%ESPATH%`
  unexpanded, `content://` accepted then unusable
  (`:823-846`); custom-systems root ending `/..` emits
  `<name>..</name>` (`:2049-2120`), control-char names write
  invalid XML that then silently kills the feature, 0-byte
  `es_systems.xml` never populated.
- `esdeGamesSig` name-set only (`:1542-1557`): in-place ROM
  replacement and nested additions missed, `DT_UNKNOWN`
  subfolder games uncounted, signed-overflow UB in the sum.
- Log injection via card-controlled names (`%s`, format-safe);
  `mEsdeFlagsReloadDeferred` never cleared in this file
  (`:1442`) — verify `overlayReloadFlags` clears it.

## Refactors, in leverage order

1. One containment primitive for card paths: reject `..`/
   absolute game paths, dirfd/`O_NOFOLLOW` writes with unique
   tmp names, applied to gamelist/collection/emulators.json
   resolution and every store write — the `esdeStoragePath`
   guard generalised.
2. Capped, off-render-thread parsing: size/entry/depth limits
   before tinyxml2 (read via `esdeReadFile`, parse from
   memory), entry budgets, settings read once per refresh.
3. Store identity + transactional sync: volume UUID/content
   marker bound to snapshots, batches, import passes and
   saves; synced state advances only on writer success, with
   requeue on failure/drop.
4. Cross-process gamelist lock (or stamp re-check before
   rename) shared with the other Nano process.
5. Extract the pure parts (settings codec, collection lines,
   journal, places remap) behind the platform seam with unit
   tests; properties/paths behind `nanoseam::` like the rest.

## Checked and cleared

- Scraper setting values strictly allowlisted before
  `property_set` (`:2148-2153`); no arbitrary property
  injection from `es_settings.xml`.
- `emulators.json` picks must exactly match a catalog
  `amArgs` and be installed/core-present (`:1982-1987`);
  gamelist labels go through catalog resolution. No arbitrary
  intent/core from the card.
- XML values escaped via tinyxml2 `SetText`/`SetAttribute`
  and `esdeXmlEscape`; collection names from
  `CollectionSystemsCustom` must equal their sanitized form
  (`:919-922`), so no traversal via collection name.
- Writer thread touches only copied batches; destructor
  detach safe via `shared_ptr<State>`; unreadable gamelist
  never overwritten by the writer (`:414-419`); sweep defers
  during MTP/app-launched/gamelist-busy (`:1620`).
- Prefix translations require trailing slash — no
  `/storage/emulated/0evil` confusion in `esdeAppPath`/
  `esdeRawPath` themselves.

## Gaps

No device/host run, no code executed, no crafted-card PoC;
dedupe by report text. `esdeRootFolder`/`hiddenKey`/
`canonicalStorePath` not in this file — if `esdeRootFolder`
can return a multi-component or `..` folder, finding 1/3
extend to `gamelists/<folder>/gamelist.xml` read/write paths.
