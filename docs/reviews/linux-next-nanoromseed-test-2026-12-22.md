# Adversarial review: `nano/test/unit/NanoRomSeed_test.cpp`

Queue base `373eaef6` (1,942 lines, 72 tests). Current `linux-next`
`6a4f8450` changes the file +27/−26 (still 72 tests): `volumeOf`
internal-storage spellings, and Joey64's Linux plain paths merged into
the same `rom_folders` key instead of a separate `rom_folders_linux`
key (`mergeJoey64Linux` deleted); the Linux writer gate is now derived
from the settings file, so the already-filed dead-Joey64-seeding HIGH
(below) appears fixed at tip. PR #164 (`af0ddc04`) is byte-identical
to base for this file and its subjects. Review only; no fixes.

Dedupe: the main adversarial review already filed "HIGH — Joey64
ROM-folder seeding dead on Linux" (writer list excludes Joey64 despite
the implemented+tested writer); not re-raised except where this suite
proves unreachable code. EsdeStore/Xmb/SdMove mentions of romSeed are
filed against those files.

Run evidence: built at base with ASan+UBSan against the production TU
(stand-in gtest), 72/72 passed. Wiring: registered in
`sources.txt`/`unit-closure.txt` with no outside headers, so it runs
in check-unit-0, check-unit, and CMake/CTest in CI with sanitizers —
but no gate asserts this program's case count: gutting 72 cases to 1,
or adding `GTEST_SKIP()`s, passes every gate (only exit code /
suite-wide `failed == 0` are checked). The ratchet protects the
program's existence, not its coverage.

## Architecture verdict

The merge/plan engine is pinned hard: exact byte equality for most
writers, idempotency and user-removal as multi-step sequences,
data-clear/regrant flows, owner real-file fixtures. False confidence
concentrates at the seams: the test links only `NanoRomSeed.cpp` +
`StorageNames.cpp`, so the caller glue (triggers, done-key,
offered/made records, backup, real filesystem/grant/running checks)
is never executed — `tests/unit/test_romseed.py` only source-pins
strings in it. Several live functional bugs sit exactly in that gap.

## High

### 1. `Writer::shared` untested, fake ignores it; writer-table completeness unpinned

`RomSeedWriters.TheTable` (`:562-592`) pins needsGrant/uri/mergeAt/
single/library/create/versionNote/versionCode per package — never
`shared`, never the exact package set/count, never merge identity.
The `Disk` fake discards the flag (`e.read`/`e.write`/`e.absent`
unnamed `bool`, `:635-650`). Flipping `shared` on
Dolphin/RetroArch/Flycast/PPSSPP passes everything and routes the
device read/write wrong (app-prefs vs shared-storage, owner/mode).
A spurious extra writer row also passes the formula assertions.
Extension of the deduped dead-Joey64 HIGH: `org.ppsspp.ppssppgold`
passes the platform gate and has a settings file but no writer row
and no `seedersFor` entry, so it is silently dropped everywhere —
no test enumerates gate↔writer agreement.

### 2. Glue never executed: done-key staleness classes have zero coverage

`romSeedFollow` returns early on `req.key == sDoneKey`
(`NanoMenuRomSeed.cpp:512-525`); the key omits: player installed
later (`kNotInstalled` is settled), a no-grant writer's data cleared
(Yaba prefs deleted), a system folder appearing on disk, Flycast
home / PPSSPP memstick moving, a `kSkipped` bad file fixed by an app
update. All wait for a Nano restart or an unrelated key change.
Sync tests call `sync()` directly each time, so none of this can
regress visibly.

### 3. Existing empty Joey64 DataStore can never be seeded; no sync test seeds an existing empty file

`mergeJoey64` merges into `""` (pinned at merge level, `:545`), but
`seedFile` passes `original = made ? "" : text`, so an existing
0-byte file is indistinguishable from create-only; the glue write
refuses, outcome `kLater` "write failed" forever, grants re-asked
every run, offered never recorded. `Disk::write` models exactly this
semantics (`:642-648`) — the case is simply never exercised.

### 4. Alternate-spelling listed folders never get their grant, yet are recorded offered

Merge recognition is spelling-insensitive (`sameFolderKey`), but the
grant decision is `listedIn`, an exact-substring search for the
canonical URI/path (`NanoRomSeed.cpp:1282-1304`). A Dolphin.ini
listing `/sdcard/Roms/gc`, or ARMSX2 listing the unencoded tree URI,
merges `kUnchanged`, gets no grant, and is recorded offered —
permanently empty library, never revisited. Conversely `listedIn`
false-positives on the value in an unrelated key/comment or as a
prefix (`.../ps2 games` counts as `.../ps2`). Tests use only
canonical generated spellings plus ARMSX2's escaped-slash form
(`:731-774`).

### 5. Failure injection stops at "file unchanged"; partial side effects, read-back failure, and races unpinned

`NothingIsWrittenWhenAStepFails` (`:898-917`) asserts only outcome +
file bytes; it never checks grant-before-backup-failure or
backup-before-write-failure, and never retries to success after the
write failure (re-grant? re-backup over the original? offered
recorded?). Grant refusal is per-package all-or-nothing (`:656-659`)
— second-of-two-folders refusal cannot be injected. Read-back
verification failure cannot be injected (`e.read` stateless), so
"written, not verified" — which still records offered and settles
(`NanoRomSeed.cpp:1380-1383`) — has zero coverage. Running state is
static per sync: an emulator starting during the ~10 s grant step
(the reason for the post-grant recheck, itself only for grant
writers, never immediately before write) cannot be expressed;
deleting the recheck escapes. RetroArch's two-config sync never
fails the second config's write (`failWriteAt` used only for Yaba's
version note).

### 6. Symlink traversal and durability inversion outside the fake's model

`folderOf` is purely lexical; existence `stat()` follows links, so a
ROM candidate or make-dir parent symlinking outside the tree is
seeded/granted/made-in under its lexical name. `keepBackup` mkdirs
under user-writable `Nano Backup/` ignoring errors, final `O_EXCL`
only — a planted symlink component redirects root's copy. Shared
writes follow intermediate symlinks (final-component `O_NOFOLLOW`
only). Durability: settings renames/backup/mkdir never fsync the
parent directory, but offered/made records do — a power cut can
persist "offered" while losing the settings rename, and user-removal
logic then never re-offers. Same for version note vs Yaba settings
(note lost, settings kept → first start resets them). `Disk` has no
filesystem, symlink, or crash model at all.

## Medium-high

### 7. `merged()` discards text: corrupt-on-`kUnchanged`/`kSkip` escapes

The helper (`:30-36`) checks only `Result`; 36 call sites discard the
returned text, mostly `kUnchanged` assertions. A merge corrupting
text while returning `kUnchanged` passes — and read-back verification
relies on exactly that contract. Several `kSkip` tests also omit
byte-identity (Azahar `:359-361`, Sets `:387-391`, version note
`:1709-1712`, Dolphin `:255-256`), unlike ARMSX2/Joey64/Yaba/PPSSPP.

### 8. Self-oracle fixtures: protobuf, ABX, settings paths, key functions

`pbField`/`pbEntry` (`:501-528`) is a hand-rolled encoder sharing the
decoder's assumptions; expected bytes are built with the same
encoder. A shared wrong field number passes while real Joey64
ignores the set. Same for `Abx` (`:1350-1387`) vs `persistedGrants`
— no captured `urigrants.xml`; the text-form fixture's
`sourcePkg="x"` grant is never queried for that package, so dropping
the source filter escapes. `androidSettingsFile` (`:596-611`)
hardcodes firmware paths and sync asserts edits at the same paths —
tautological against `EmulatorPaths` drift. Expected grant/offered
keys are built with production `folderUri`/`sameFolderKey`, so an
encoding bug cancels (mitigated only at `:71-74`, `:487-493`).
One `raCfg` slot serves RetroArch/Flycast/PPSSPP; `moreFilesOf`
ignores its package argument; `backup` keep-first is the fake's
semantics, masking a double-backup overwriting the pristine
original on device; `write` CAS is assumed, and no test mutates an
existing file between read and write.

### 9. Records and backup: truncation, suppression, collision — all unmodelled

Offered/made records truncate at 256 KiB (`readCapped`) and
read-modify-write the truncated prefix, permanently dropping tail
records (removed folders re-offered, deleted made-folders remade);
record write failure is ignored. Any pre-existing `base.bak*` counts
as "kept" unverified — a planted empty backup suppresses the real
one forever; the per-path subdir encoding collides
(`/a/b_c` vs `/a_b/c`); Yaba's version-note file is edited with no
backup, contrary to the header; backups are 0644 in shared storage.
Non-shared reads prefer `<file>.bak` (`sdReadPrefs`) and writes
delete it — for Joey64's DataStore a stale `.bak` becomes the merge
base and is deleted. Fixture: `pkg → first text` only.

## Medium

- **`folderOf` looser than the grant parser** → permanent `kLater`:
  any hex/dash volume id accepted vs grant's `XXXX-XXXX`/UUID forms;
  protected-folder refusal ASCII-exact vs grant's Unicode-ignorable /
  trailing-dot / 8.3 folding (`DCIM.`, `DOCUME~1` pass, then refused
  at grant, blocking that emulator's seeding every trigger). `"` in
  a folder name is written unescaped into RetroArch's quoted cfg.
  `RefusedPlaces` (`:58-69`) covers none of these, nor
  Pictures/Movies/Recordings/Documents, nor control characters;
  `folderUri` encoding pinned only for space/slash/colon (`# ? + &`
  non-ASCII unpinned).
- **Duplicate/overflow parser cases**: XML merges edit the first
  matching element; SharedPreferences is last-wins, so a duplicated
  `romsDirs`/`game_path`/`folders` means Nano edits the copy the app
  ignores and verification passes. Dolphin seed present only as
  `ISOPath4` with `ISOPaths = 1` counts as present though Dolphin
  reads `0..count-1`. `ISOPath`/`Path` with ≥19 digits: `strtol`
  saturates, `maxIndex + 1` signed-overflow UB. Tests cover duplicate
  sections and Joey64 entries only; exactly-at-`kMaxFileSize` merging
  untested; Joey64 unknown field types / empty set / >16 KiB entry
  structurally untestable in the fixture (`:503`).
- **Identity mismatches**: `sameFolderKey` lowercases everything, so
  on Linux's case-sensitive fs `ROMs/n64` and `roms/n64` are one
  folder — the second never seeded; ASCII-only `lower()` misses
  non-ASCII FAT case variants (removal re-added); plan dedup compares
  volume case-sensitively (one card, two spellings, seeded twice);
  document-form tree URIs don't key-equal tree form.
- **Alias spot-checks**: `seedersFor` never queries
  wii/3ds/dreamcast/dc/naomi2/atomiswave/pspminis/ngc — deleting any
  alias passes. Custom system id/romDir gets only its player.
- **Grant breadth/ordering**: grants are persisted read+write+prefix
  though seeding needs read; issued before backup/write, so failure
  leaves a grant for an unlisted folder. `persistedGrants` accepts
  read-bit-only, no prefix/source check; an unparseable future ABX
  token falls back to "offered = granted", silently disabling
  regrant after reinstall.
- **Made folders root-owned**: direct `mkdir(0775)` as root, no
  chown/relabel despite the comment; one parent level only; `EEXIST`
  accepted then followed; card unmounting mid-make creates the folder
  on the mountpoint and records it made. Plan `make` is a bool lambda.
- **Weak substrings**: 23 `EXPECT_NE(npos, find(...))`; loosest
  ARMSX2 `NoListYet` would pass with duplicated/malformed JSON around
  the substring. Unknown-package and empty-folders seeds (silently no
  report) and duplicate seeds for one package are unpinned contract.
- **Joey64 protobuf strictness**: unknown field / value-before-key /
  omitted empty set → `kSkip` forever, settled, so an androidx format
  addition permanently disables seeding. Optional-callback contract
  undocumented: `sync` dereferences most `Env` callbacks
  unconditionally.

## Refactors, in leverage order

1. Execute the glue: link `NanoMenuRomSeed.cpp` (or extract its
   Env construction / done-key / records) into a host test with a
   real temp filesystem — symlink, `.bak`, durability-order, and
   done-key staleness cases become testable; derive writer↔platform
   gate agreement from one table (kills dead-Joey64/PPSSPP-Gold class).
2. Make `Disk` faithful: record `shared`, per-folder grant refusal,
   read-back failure injection, running flips during grant,
   backup call log (not keep-first map), existing-file mutation
   between read and write; assert side effects + retry-to-success.
3. Pin the writers table exactly (package set, `shared`, merge
   identity) and assert this program's case count in CI.
4. Golden fixtures captured from real files (Joey64 DataStore,
   `urigrants.xml` ABX + text) instead of hand-rolled encoders;
   `merged()` asserts text identity on `kUnchanged`/`kSkip` by
   default.
5. Spelling-insensitive `listedIn` (parse, don't substring), duplicate
   element = `kSkip`, index bounds, grant-parser-aligned `folderOf`.

## Checked and cleared

Idempotency/user-removal multi-step sequences; data-clear/regrant
with call-counting wrappers; owner real-file fixtures (PPSSPP BOM
ini, WatermelonDS/SeedlessDS libraries) byte-preserved; exact merge
equality for Dolphin/Flycast/RetroArch/Yaba/Joey64 neighbours;
plan/makeDir ordering and card-out/alias done-key rules; M64Plus
grants-before-library ordering; Yaba note-first write order;
SeedlessDS create-race refusal; RetroArch per-config records; most
malformed-file skips assert reason + byte-identity. No
`GTEST_SKIP`/`DISABLED_` in file; cannot be header/asset-skipped.

## Gaps

No device run; glue/seam behaviour read from source, not executed;
mutation escapes by reading except the 72/72 base run; dedupe by
report text. Current-tip delta noted above; findings otherwise
carry over (PPSSPP Gold, done-key, empty-DataStore, `listedIn`,
records/backup unchecked at tip).
