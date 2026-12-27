# Adversarial review: `nano/platform/linux/tests/volumes_test.cpp`

Reviewed at queue base `373eaef6` (1,074 lines, 36 tests). Current linux-next
`5567085d`: the test and subjects (`Volumes.cpp`, `StorePathsCard.h`,
`seams/StorePaths.h`, linux `StorePaths.cpp`) are byte-identical; `Volumes.h`
changes only two option defaults to `BootMarks.h` constants
(`bootMarksDir`, `deferredDoneKey`). PR #164 (`af0ddc04`) doesn't touch the
test or its subjects. Review only — no fixes.

Deduped against prior reports: `writableFolders` ignoring `read_only` and the
present/absent/rawRoot predicate divergence were raised in the NanoPlatform.h
review (finding 9) — below is only the test-coverage side of the first; the
platform.mk runner's missing count/skip floor and unscrubbed `GTEST_FILTER`
were raised in the emulators_test review and are cited, not re-raised.
Evidence: static review of the test and all subjects; no local build/run —
the compat memory guard (`COMPAT_MEM_FLOOR_KB` 6,000,000 vs ~0.7 GB available)
refused it and was not bypassed, so mutation escapes are by reading, not
execution. Wiring verified statically: `platform.mk:53,62` plus
`mk.d/esde-store.mk:11-12` link `Volumes.cpp`, `ControlKeys.cpp`,
`StorePaths.cpp` and `NanoPlatform.cpp` into `volumes_test`, run sanitized
via `tests/run.sh`'s nano-platform-linux suite.

**Verdict:** a strong scenario suite where it looks — serial-gated re-reads,
ownership state machine, card probes across every terminal state, deferred
first-scan sequencing, boot-games-drive tiebreaks, card.json precedence over
the alias scan, settings-only rescan. False confidence concentrates in the
production-only seams the scratch fixture replaces: the seam file's real
`/storage` alias path, the store-folder rule, option defaults, and
identity cases (duplicate ids, card swaps) the fixture never stages.

## Medium-high

1. **The seam's production alias path is never exercised; the test name
   overclaims.** `TheSeamsLinuxFile` (`:1043-1074`) hits only early returns
   (no volumes, own-card, no-card, card-not-mounted); its own comment
   (`:1037-1041`) admits aliases are tested "above through StorePathsCard.h
   with a scratch root". That leaves three production-only pieces with zero
   coverage: `StorePaths.cpp:48-54` `storeDir()` — the
   `persist.gammaos.nano.esde.dir` key string (never set anywhere in the
   file) and its trailing-slash trim; the static `aliasCache()`
   (`StorePaths.cpp:43-46`); and any *successful* `canonicalStorePath` /
   `cardAliases` through `/storage` (`StorePaths.cpp:65-81`). Mutating the
   persist key, deleting the slash trim, or breaking the cache singleton
   all escape. This is the exact path Nano runs; scratch-root tests cannot
   catch a wrong key.

2. **`esdeDirFor`'s true branch is indistinguishable from deleting it.**
   `StorePathsCard.h:277-282` returns the store folder when it is on the
   card, else `<cardRoot>/ES-DE`. Every `canonicalOn`/`cardAliasesOn` call
   passes `storeDir == card + "/ES-DE"` (`:927,943-945,968`) — identical to
   the fallback, so replacing the function with `return cardRoot + "/ES-DE"`
   passes everything. The case it exists for — a store in a non-`ES-DE`
   folder on the card, or off-card/internal — is never staged, so scanning
   the wrong folder for aliases (silently losing G2 resolution for anyone
   who moved their store) escapes.

3. **Read-only drives are never asked for writable folders.** The only
   read-only scratch drive (`:296`) is checked for `cardRoot`/`present`
   only; every `writableFolders` call (`:340-343,467,473,489`) uses writable
   drives. The production divergence itself was raised in the NanoPlatform.h
   review; the test-side point is that the fake-mount fixture (scratch
   folders are always writable, so `access(W_OK)` in `writableDir` never
   masks anything here) is exactly where the flag check would be pinned —
   and isn't. Adding the missing check, or removing `readOnlyForNano`'s,
   is equally invisible for the `read_only` half.

4. **`cardRoot` ordering: two of three sort keys are unpinned.**
   `Volumes.cpp:125-130` sorts sd > bootDisk > path. `:278-290` stages one
   sd-boot, one sd, one usb. Escapes: inverting the path tiebreak (no two
   same-kind same-boot drives compete — contrast `bootGamesDriveIn`, whose
   tiebreak is pinned at `:736-745`); swapping key precedence (a bootDisk
   USB vs a non-boot sd never occurs, though the boot card's games drive
   need not be the slot); deleting `access(v.path, W_OK)`
   (`Volumes.cpp:123`, and the same check in `bootGamesDrive()`,
   `Volumes.cpp:214`) — every scratch drive root is writable, no `chmod`
   anywhere in the file.

5. **Production option defaults are unasserted.** `make()` (`:95-103`)
   overrides `file`, `storageDir`, `bootMarksDir`, `isMount` and `uptime`
   every time; `TheDefaultMountCheckComparesDevices` (`:358-373`) still
   overrides file/storage. Mutating the `Volumes.h` defaults
   (`/run/thimsy/volumes.json`, `/storage`, the boot-marks dir/key — the
   last two became `BootMarks.h` constants at tip, equally unpinned)
   escapes entirely. Only the serial and deferred-done key strings are
   pinned indirectly, because `publish()` and `:683` use the literals.
   The `serialKey`/`deferredDoneKey`/`sessionDeferredDone` injection
   points are never used with non-default values.

6. **AliasCache identity: `cardId` is not in the key, stamps are
   mtime+size.** `StorePathsCard.h:222` keys on `cardRoot + "\n" + esdeDir`;
   own-id filtering happens only at read time (`:183`), so a second card
   under the same root can inherit the first card's aliases — including,
   in the limit, itself as its own alias. The realistic staging is a card
   swap under one mount point: same serial (clone) or reused `st_dev`, no
   `card.json` (stamp 0), `es_settings.xml` with the same size and mtime
   (FAT's 2-second granularity makes this easy) → stale aliases
   indefinitely. Tests never swap card contents under one root/cache
   (`:986-1020` mutates one card, always changing file sizes, which also
   masks the same-size/same-mtime rewrite), never call `clear()`
   (`StorePathsCard.h:258-261`), and never drive the concurrent re-read
   branch (`:237-247`) despite the "Any thread" claim.

7. **Duplicate ids: first-match vs any-match semantics are inconsistent
   and untested.** The session has a real `"duplicate"` state, yet no
   scratch test publishes two entries with one id. `isSlot`/`rawRoot`/
   `rawMounted` return on first match (`Volumes.cpp:136-138,173-175,
   181-183`); `present`/`absent` match any (`:143-145,155-157`);
   `cardRoot`/`writableFolders` would emit both. The order of a
   mounted+duplicate pair therefore changes answers per function.
   Relatedly, `no_id`/`check_failed`/`mount_failed`/`unsupported` entries
   are only fed to the `slotVolumePresent`/`drivesSettled` state loops
   (`:526-529,642-645`), never to `present`/`absent`/`cardRoot`/
   `writableFolders` — e.g. adding `check_failed` to `absent`'s
   not-absent set (`Volumes.cpp:156`) escapes.

## Medium

- **Parse type checks are deletable one by one.** Only `id` (number),
  `read_only` (string) and `ownership` (number) wrong-type cases exist
  (`:175-177,420`); deleting the type check for `state`, `path`,
  `media_rw`, `fs`, `label`, `kind` or `boot_disk` (`Volumes.cpp:335-342`)
  escapes individually. Also untested: entry-level unknown members (only
  top-level, `:166`), duplicate keys, `version: 1.0`, trailing garbage,
  error-message content (only non-empty, `:182`). `entry()` (`:60-68`)
  hardcodes `fs: "vfat"` even for ownership entries, so the fixture data
  contradicts production (ownership is ext-only) and would mask an
  fs-based check being added or removed. The fixture's field set/order
  does match `VolumeManager::toJson` (`VolumePolicy.cpp:623-649`).
- **Session-file tests are partially self-oracular and count-free.**
  `TheSessionsOwnFiles` (`:190-220`) re-derives the allowed states/kinds
  in the test and asserts only `entries > 0` overall: emptying or deleting
  one `data/` file still passes there, and the Answered tests pin only a
  few answers per file (00-boot never checks `9602-C755`; 01 never checks
  `cardRoot`/`absent`). `cardRoot`/`bootGamesDrive` never run over the
  real session files, so the real `boot_disk: true` never drives G1. The
  `isMount` fake (`:227`) claims both paths are mounts in all six files,
  including ejected/pulled — production mount disappearance is faked away;
  only state saves the assertions. Nothing ties `data/` to the current
  writer except the README's recapture instruction: if `toJson` changes,
  these files silently become history (the entry() fixture would drift
  with them unnoticed, since both are hand-maintained).
- **The `firstScanDone` latch is not actually pinned.** After scanning,
  `:689-693` unlinks `deferred-done` but leaves
  `sys.thimsy.boot.deferred_done == "1"`, so recomputing from scratch also
  returns true — deleting the `scanned_` latch (`Volumes.cpp:224-238`)
  escapes; same for the give-up latch. `readDeferredMarks` parsing is
  tested only with valid stamps and a missing file: garbage/empty/
  negative/`"12abc"` `deferred-start`, done-without-start, marks path
  being a file, and session-done values other than `"1"`/`"0"` (the code
  requires exact `"1"`, `Volumes.cpp:108`; `"10"`/`"true"` untested) all
  escape. The give-up boundary itself is well pinned (`:713-716,731-734`).
- **Unknown `ownership` fails open, unpinned.** `readOnlyForNano`
  (`Volumes.cpp:357-360`) treats any unrecognised ownership string as
  writable; `:389-421` covers the five known values plus `""` but no
  unknown value, and no non-mounted state beyond `ejected` (e.g.
  `checking` + `needs_decision`). If the session adds a new held state,
  Nano treats the drive as writable and this suite stays green.
- **Scan coverage holes in `StorePathsCard.h`.** `WhatTheScanReads`
  (`:891-915`) pins depth/`app/`/binary/uppercase-`.CFG`, but the
  emulator_config extensions `.xml/.txt/.conf/.opt/.json`
  (`StorePathsCard.h:112`) are individually deletable; collections/nano
  extension checks are case-*sensitive* (`:159-161`) vs emulator_config's
  case-insensitive — a `.CFG` collection or `.JSON` nano file divergence
  is untested; `app/` at emulator_config top level (only nested
  `flycast/app` is staged); symlinked files/dirs not followed (`lstat`,
  `:140` — a symlink escaping the card is a stated concern) untested;
  `kScanFileCap`/`kScanFileLimit`/the card.json 1 MiB cap (`:118-119,180`)
  and oversized-card.json → scan fallback untested; `readCardAliases`'
  `fromCardJson` out-param never asserted directly. Scan order is sorted
  away in the test (`:910`) — production order is readdir-dependent, so
  scan alias order is nondeterministic; only card.json order is pinned.
- **`androidIndexIdsIn`'s delimiter set is half-pinned.** `:825-840` pins
  `/`, `"`, space, newline and 13-digit rejection; deleting `'`, `<`,
  `\t`, `\r` from `StorePaths.h:145-146` escapes. End-of-text id,
  rejected followers (`.`, `,`, `)`, `]`, `:`), case-variant duplicate
  dedupe (`...00A` vs `...00a`), and a prefix not at a word boundary
  (`foo/storage/<id>` matches) are untested either way.
- **Identity/case/traversal edges.** `present("")` → `access(storage +
  "/")` → true, `absent("")` → false (`Volumes.cpp:141-158`;
  `rawMounted("")` is guarded, these aren't) — and the session really
  emits `id: ""` for `no_id`. Non-volume ids containing `/` (`"../etc"`)
  go straight into a filesystem path in `present`/`absent`. `isSlot`
  accepts any prefix (`/anything/AAAA-0001`) and rejects a trailing slash
  (`lastComponent` → `""`), neither pinned. Id matching in Volumes is
  case-sensitive while StorePaths is case-insensitive — a lowercase FAT
  serial from a caller silently misses; untested. `volumeIdOf` with a
  trailing-slash storageRoot, media_rw-form `foundIn`/`cardRoot` success
  paths (`StorePathsCard.h:287-310`), and `ontoCard` alias
  case-insensitivity are untested.
- **`defaultStoreFolder` filesystem edges.** Only file-in-place
  (`:786-789`) and the happy path: mode `0775`/umask, the `EEXIST` race
  branch, unwritable drive root → `""`, and `ES-DE` as a symlink to a
  directory elsewhere (`stat` follows it, `Volumes.cpp:429`, potentially
  putting the default store on the data partition despite the stated
  rule) are untested. Same symlink question for `cardRoot`/
  `writableFolders` folders.
- **Misc deletable branches.** `requestKeepReadOnly`'s default sender
  (only take-ownership's sequence is pinned, `:449-455`; a verb swap in
  the default path escapes); `drivesSettledIn` with a null `inUse` crashes
  on a mounted entry (`Volumes.cpp:410`) while `bootGamesDriveIn` guards
  null (`:402`, pinned at `:752`) — asymmetry untested;
  `bootGamesDriveIn` accepts a bootDisk USB/virtio drive (no kind check)
  and empty-id/path entries, untested whether intended;
  `looksLikeVolumeId`/`volumeIdShape` are two duplicate implementations
  (`Volumes.cpp:295-309`, `StorePaths.h:81-95`), the second barely tested
  (`:820-821`), UUID/9-char dash positions unpinned in both;
  `aliasesFromCardJson` non-string `id` and case-variant dupes;
  `TheDefaultMountCheckComparesDevices` silently skips its positive
  assertion if `/proc` shares `st_dev` (`:370-372`) and never tests
  non-dir/missing-storageDir/symlink cases of `stDevDiffers`.

## Medium-low / low

- `writeText` (`:44-49`) ignores `fwrite`/`fclose` failure; `copyTree`
  (`:570-585`) ignores `mkdir` failure and follows symlinks via `stat`;
  `compat_test::readFile` returns `""` for missing files, so a missing
  `data/` file in `load()` (`:230-233`) makes some assertions pass
  vacuously (05-pulled). `cardFixtures()` (`:567`) hardcodes five `../`
  from the data dir — brittle to layout moves, with a confusing failure
  mode. `VolumesTest::SetUp` (`:86-92`) doesn't assert the scratch dir
  path is non-empty; on `mkdtemp` failure the paths become `/storage`,
  `/volumes.json` — the `mkdir` assert saves it, barely.
- Plain `TEST(...)` cases run without property-store init; repeat safety
  relies on `TheSeamsLinuxFile` resetting `platform.volumes`
  (`:1024-1028`, good), but the static alias cache and installed platform
  persist across repeats — currently unpoisonable only because finding 1
  means the cache is never populated.
- `writableFolders` order is asserted exactly (`:340`) though the
  interface says "in no set order", then sorted in another test
  (`:474-476`) — inconsistent pinning. (The session's list order is its
  map order; the fixture publishes in arbitrary order.)
- No concurrency tests despite thread-safety claims (`StorePaths.h:32`,
  `StorePathsCard.h:214`, the snapshot mutex).
- `OtherVolumes` (`:598-609`) is only a `dynamic_cast` foil; "another
  platform" behaviour is tested only for the three free functions, not
  e.g. `canonicalOn` over a non-Linux Volumes, which the host's
  StorePaths does use.

## Checked / cleared

Serial-gated re-read and retry-after-broken-write (`:312-329`); observer
lifetime (`:375-385`); ownership state machine including declined/fs_error
exclusion from `cardRoot`/`writableFolders` (`:389-421,457-492`); card
probes across all terminal states (`:498-556`); `drivesSettled`
state/kind matrix and broken-list handling (`:616-665`); deferred-scan
sequencing including breadcrumb-alone-insufficient and the give-up
boundary (`:667-734`); `bootGamesDriveIn` tiebreak/readOnly/ownership/
mount/null (`:736-757`); default store not on slot2/USB/pulled/blocked
(`:759-796`); `volumeIdOf` legacy media_rw gating (`:798-823`);
`androidIndexIdsIn` two-pass ordering (`:825-840`); card.json precedence
over scan, version fallback, re-read on change (`:856-888,961-984`);
settings-only rescan adding without dropping, card.json suppressing the
settings scan (`:986-1020`); mounted alias id means itself, card out
means nothing moves (`:919-959`). Fixture `entry()` matches
`VolumeManager::toJson`'s field set and order.

## Refactors, leverage order

1. Exercise the seam file for real: a fake `/storage` seam (storage root
   as a parameter through `StorePaths.cpp`, or a test-only override) so
   `storeDir()`'s key/trim, the cache singleton and a successful
   canonicalisation are pinned; stage a non-`ES-DE` store folder so
   `esdeDirFor`'s true branch is distinguishable.
2. Identity staging: duplicate-id entries in both orders across all
   predicates; card swap under one root/cache (same serial, same-size
   settings); `clear()` and concurrent `get()`.
3. Pin the defaults (construct with production options against a scratch
   property store) and `cardRoot`'s full ordering (path tiebreak,
   boot-USB vs slot-sd, unwritable root).
4. Table-drive the parse type checks and ownership values (including an
   unknown ownership string — decide fail-open vs fail-closed explicitly);
   assert per-file answers and counts for the session `data/` files, and
   tie them to the writer (regenerate-and-diff in the session e2e, or a
   shared golden).
5. Scan/delimiter tables: every extension, case variants, symlinks, caps;
   every `androidIndexIdsIn` delimiter and rejected follower.

## Gaps

Static review only: no build/run (compat memory guard, not bypassed), no
mutations executed, no device/session run; dedupe by prior report text.
Tip delta and PR #164 from local refs (`5567085d`, `af0ddc04`).

## Addendum (wiring / writer-fidelity evidence)

- platform.mk via `tests/run.sh cxx` is the **sole** CI execution of this
  test: the CMake host build (`nano/CMakeLists.txt`, `unit-closure.txt`)
  and Android.bp host tests build only `nano/test/unit/*` (plus archive/
  e2e/buttonmap) — no `platform/linux/tests` target in either, though both
  compile the subjects. Sanitizers and `-Werror` do apply on the make path
  (`compat.mk:54-55,105-106`).
- Fixture `entry()` divergences from `VolumeManager::toJson` beyond the
  hardcoded fields noted above: it never emits the `error` member the
  writer appends after `ownership` (`VolumePolicy.cpp:644`), so the
  full-entry `ownership+error` shape (real `fs_error` entries) is untested;
  it cannot express the writer's empty-id shape (`path:"", media_rw:""`,
  `:632-633`) except via the hand-written minimal object; and it
  concatenates raw strings where the writer JSON-escapes, so
  writer-escaped labels (quotes/backslashes/controls/non-UTF8) are
  untestable through the fixture. `publish()` also writes non-atomically
  with a per-fixture serial counter, where the real publish is
  atomic-rename, bump-on-success, monotonic across respawns
  (`Session.cpp:1111,1316-1321`) — torn/failed-write serial behaviour is
  not modelled.
- Card fixtures are schema-guarded elsewhere
  (`linux/tests/test_card_contract.py`), but the `multi-device` fixture is
  unused by this test.
