# Adversarial review: `nano/test/unit/NanoSystemsHeal_test.cpp`

Reviewed at queue base `373eaef6` (1,047 lines, 61 tests) against
`nano/NanoSystemsHeal.{h,cpp}` (324 + 630 lines). Current linux-next
`b9d9665c` grows the test by 211 lines and the subject by +63/−17
(image-default helpers `applyImageDefault`/`imageDefaultsOf`/
`imageDefaultPlayer`/`autoAddPlayer`, catalog-name fallback in
`findImageDefault`); findings below are stated at base. PR #164
(`af0ddc04`) touches neither the test nor its subjects. Review only —
no fixes. Deduped against the `NanoMenuPS3EmuCatalog.cpp` and
`NanoRomSeed.cpp` reviews and the main adversarial review (caller
races, catalog loading and same-uid props cited, not re-raised).

Run evidence: standalone ASan+UBSan build of the base closure
(`NanoJson.cpp`, `NanoSystemsHeal.cpp`, `NanoEsdeSystemName.cpp`,
repo gtest stand-in), **61/61 passed**. Seven subject mutations
rebuilt and run; five stayed green (below), two were caught. Host
probes of the shipped subject verified the blank-default,
directory-named-ROM, case-sensitivity and icon-path behaviours.

## Verdict

A strong scenario suite where it looks: the test-27 seed repair,
catalog-made systems matching bundled ones, split-off folders,
drives-served (including the drives52 vendor mount point), the
OA-56 merged view, label import, a real two-process `FileLock`
race, and image defaults are all pinned with exact expected values.
False confidence concentrates in three places: the harness only
name-pins 2 of the 61 tests, every production table the subject
consumes is hand-copied into the fixtures with nothing tying the
copies to the real ones, and several whole subject arms are
deletable green because the fixtures never isolate them.

## Medium-high

1. **The host harness name-pins 2 of 61 tests; the other 59 can
   vanish green.** `tests/unit/test_nano_units.py`
   `test_drives_served` builds and runs the whole program but
   asserts only `NanoSystemsSplitHeal.DrivesServed` and
   `BareVendorMountPointIsNoDrive` by name; the only count check is
   the shared regex `\d+ tests, 0 failed`. Deleting any other test
   — or 59 of them — passes. The gtest stand-in also honours an
   inherited `GTEST_FILTER`, and the harness passes the environment
   through, so filtering the run down to the two pinned tests is
   likewise green. (The Soong `gammaos_nano_unit_tests` target
   globs `test/unit/*_test.cpp`; its presubmit status was covered
   in the `Android.bp` review, cited not re-raised.)

2. **Every production table is hand-copied, and the caller glue is
   not linked.** `kNanoCores` (`:44-50`) claims to be
   `kXmbSystemDefs`, `thimsyBundled()` (`:65-75`) part of
   `mods/nano-systems.txt`, `thimsyCores()` (`:78-94`) part of
   `mods/retroarch-cores.lock`, `wonderSwanPlayers()` (`:321-332`)
   the daijishou catalog entry, `kSplitIds`/`extsOf` (`:512-522`)
   the catalog platform order and extensions. Nothing reads the
   real files, so a core renamed in the lock, a system added to
   Nano's table, or a catalog platform reordered drifts green —
   the suite then proves the repair logic against a world that no
   longer exists. The fixtures also flatten distinctions the
   caller makes: `core()` sets `id == romDir` throughout, while
   production `systemsHealTick` keys `builtinCores` by `romDir`
   and `staleCoreRepairs` matches it against `s.id`
   (`NanoSystemsHeal.cpp` `staleCoreRepairs`), so an id/romDir
   divergence in the real table is inexpressible here. And the
   glue itself — `systemCore()` field mapping, missing-bundled
   restoration gated on `!repairs.empty()`, `noEmuHere` skips,
   recents rewriting, save/rescan — lives in `NanoMenuXmb.cpp`,
   which this program does not link; a regression there (e.g.
   restoring missing systems only when a core repair also fired,
   or not at all) passes 61/61.

3. **Whole subject arms are deletable green (mutation-verified,
   each 61/61).**
   - The ES-DE arm of `sameSystem` (`esdePlatformSystemName`
     comparison): the coleco/3ds/tgcd cases (`:245-274`) all
     already match through alias groups, so the shortname path is
     never isolated.
   - The label ordering in `playerChoices`: with only two players
     (one core, one app) the libretro-first partition alone
     produces `{1, 0}`; sorting cores/apps among themselves by
     label (probe: zeta/alpha cores order alpha first) is
     unasserted, so the picker's within-kind order — and
     `firstPlayerThatRuns`' pick among several runnable cores —
     is unpinned.
   - The exact-name first pass of `platformForFolder`: no case
     puts an alias of the folder earlier in `platformIds` than
     the folder's own platform (probe: folder `mame`, ids
     `{arcade, mame}` correctly returns `mame`; deleting the
     first pass returns `arcade` and still passes).
   - Alias groups wholesale: deleting the
     `saturn,segasaturn,saturnjp` group passes. The table has 134
     groups / 258 tokens; the suite pins a sample (split-off
     separation is well covered) but most groups — and any future
     token collision between groups, which would silently merge
     two systems' folders — are unasserted. `romFolderAliases`
     itself gets one case (`:307-312`, front element + membership).
   - The `folderHasRom` bounds (4,000 entries / 12 subdirs / 400
     per subdir): deleting the entry bound passes; no fixture
     approaches any bound, so the documented "cannot stall"
     property is untested in both directions (bound removed, or
     bound tightened until real folders miss).

4. **`folderHasRom` counts a directory named like a ROM one level
   down.** The top level checks `S_ISREG`, the subdir scan
   (`NanoSystemsHeal.cpp`, second loop) matches names only.
   Probe-verified: `root/sub/Game.bs/` (a directory) makes
   `folderHasRom(root, ".bs")` true, so the split-off heal can
   add a system for a folder holding no games. The suite's
   fixtures (`:545-564`) use only regular files below the top
   level; symlinks (to file, to dir, dangling), FIFOs, unreadable
   subdirs, `.7z`/`.chd` archives (only `.zip` is exercised),
   empty/space-padded/dotless `acceptExts`, and a top-level
   directory named `Game.bs` are likewise unpresented.

## Medium

- **Image-default edge values are unpinned.** A stored default
  with both `coreSo` and `package` empty turns a seeded system
  into a non-libretro launch with package, intent and args all
  cleared (probe-verified) — a blank store entry silently
  un-players the system; both-fields-set resolves core-first
  (probe). Neither is asserted. `takeImageDefaults` core case
  does not assert `packageName`/`launchPkg`/`launchIntent`
  clearing, the no-default case does not assert `coreSo`, and
  `findImageDefault` case sensitivity (`GBA` vs `gba`) and
  empty-key matching are untested (`:978-1047`).
- **Case handling diverges between neighbours, unasserted.**
  `sameSystem` folder overlap is case-insensitive, but
  `foldersNotScanned` and `inFolder` compare as written
  (probe: `/SDCARD/ROMs/psx` is "not scanned" beside
  `/sdcard/ROMs/psx`, and a game under the case variant is not
  in the folder). The merged-view tests (`:766-789`, `:858-866`)
  use exact-case paths only, so a card spelling its volume
  differently double-scans or misattributes recents green.
- **`iconFileFor` trusts the id as a path component**
  (probe: id `../evil` yields `<dir>/../evil.png`). Callers pass
  system ids; whether every id source is sanitised is exactly
  what a test here could pin and doesn't. Trailing-slash `dir`
  (double slash, then `iconFileUsed` never matches the refs) is
  likewise unpresented (`:842-856`).
- **Drives-served identity edges.** `isVolumeName` accepts any
  ≥4-char hex-and-dash folder (probe: a bare `deadbeef` folder
  is waited for forever — the drives52 failure shape with a
  hex-looking vendor name); the suite's volume list (`:683-688`)
  asserts each name is waited for, never that a hex-looking
  non-volume is not. `driveNotServed` returns the first waiting
  drive in `readdir` order — with two waiting, which is named is
  unspecified and unasserted. Volume-name vs `/storage` mount
  case mismatch, `public:` with empty suffix, escaped tab/
  newline in mount points, and a volume-named regular file are
  unpresented.
- **`FileLock` test gaps.** The two-process race (`:958-976`)
  checks `held()` only in the child; the parent proceeds
  unlocked silently if its lock fails, and `addOne` failures are
  swallowed (the final count is the only net). Symlinked lock
  path (`O_NOFOLLOW` → not held), pre-existing lock file with
  loose mode (0600 is asserted only on creation), lock path
  being a directory, and same-process second lock (documented
  not-reentrant, would hang — no timeout guard in the test) are
  untested. Deleting `flock` itself is caught (2 failures) —
  cleared.
- **Duplicate identities are never presented.** Duplicate
  bundled entries (first wins in `staleCoreRepairs`, both
  reported by `missingBundledSystems`), duplicate systems both
  repaired, duplicate players, duplicate keys in
  `keepCardLaunchFields` mine/card objects, and non-string
  launch-field values copied verbatim. `playerRepair` with an
  empty core/package (the not-a-catalog-player arm) and
  `splitFolderAdds` with `platform >= platformIds.size()` (only
  `-1` is exercised, `:596-617`) are untested; duplicate found
  paths differing only in case are both added, unasserted.
- **Corrupt-state shapes.** `LabelImport{retryOnly=true,
  retry={}}` reads nothing and completes on the next pass —
  unasserted (`:870-901` covers well-formed states only).
  `deviceOnlyViewIds`/`distinctName` with empty id/name, and
  `shownByCard` with `same` longer than `cardIds`, are
  unpresented. `keepCardLaunchFields` field positions are
  asserted for two of five fields; appended-field order is not.

## Cleared

Exact repair sets and asked-only-about-candidates (`:122-188`);
user-choice/custom/installed-core preservation; related-systems
separation incl. arcade boards and add-on platforms (`:288-309`,
`:422-528`); split-off folder discovery with case variants, empty
and game-less folders, duplicate found folders (`:531-641`);
drives52 vendor mount point and spaced mount points (`:643-693`);
card launch-field keeping incl. field removal (`:695-728`);
merged-view id/name/icon disambiguation (`:738-866`); label-import
retry narrowing (`:870-901`); `FileLock` exclusion, release,
creation mode, and flock-removal mutation caught (`:928-976`);
image-default romDir-then-id lookup (`:978-1047`). Mutations
caught: removing `flock` (2 failures), accepting any ≥4-char
folder as a volume name (1 failure).

## Refactors, leverage order

1. Pin the suite in the harness: exact test count (or name-pin
   all 61) and scrub `GTEST_FILTER`, so shrinkage/filtering
   fails instead of passing at 2/61.
2. Tie fixtures to production tables: generate or cross-check
   `kNanoCores`/`thimsyBundled`/`thimsyCores`/catalog players
   against `kXmbSystemDefs`, `mods/nano-systems.txt`,
   `retroarch-cores.lock` and the daijishou catalog, and give
   fixtures an id ≠ romDir case; link or extract the
   `systemsHealTick` glue decisions (missing-only-with-repairs
   gate, `noEmuHere`) into a testable unit.
3. Isolate the deletable arms: an ES-DE-only `sameSystem` match,
   multi-core/multi-app `playerChoices` ordering, exact-vs-alias
   `platformForFolder`, an alias-table invariant test (no token
   in two groups; every split-off folder's group disjoint from
   its parent's — partially present), and `folderHasRom` bound
   cases on both sides.
4. Present the hostile shapes: directory/symlink/FIFO named like
   a ROM at both levels, blank and both-set image defaults,
   case-variant scan folders, slash-bearing icon id,
   hex-looking non-volume folder, duplicate identities.

## Gaps

Static review + standalone sanitized run + seven mutations + host
probes at base; no device, Soong, or caller (`NanoMenuXmb.cpp`)
run; tip delta from diff stat/header only; dedupe by prior report
text.
