# Adversarial review: `nano/test/unit/NanoMaliSx2Upgrade_test.cpp` (583 lines)

Queue base `373eaef6`; the file is byte-identical at linux-next tip
`14b93135`, so all findings stand at tip. Review only — no fixes, no
merges. Subject `nano/NanoMaliSx2Upgrade.cpp` (301 lines) is still in
the queue and was read only to map what the suite presents; subject
findings below are filed as unpresented shapes, not as the subject
review.

Evidence: suite built from a base extract (the harness's own source
list: NanoAppFiles/NanoBiosUtil/NanoBiosCatalog/NanoMaliSx2Upgrade/
NanoJson) under ASan/UBSan: **21/21 passed**. Nineteen named subject
mutations probed; nine stayed green (named per finding). Harness read
at base: `tests/unit/test_nano_units.py::test_malisx2_upgrade`
name-pins all 21 tests — no count floor, but no current test is
unpinned either; it skips wholesale without g++/OpenSSL/zlib headers
(CI installs them today, nothing pins that it ran — the same shape
filed for the other `build_and_run_multi` suites, not re-filed).

## Verdict

One of the stronger suites in the queue. It drives the whole run on a
scratch device root — Dolphin, ARMSX2 (both earlier releases, the
user's own, a Turnip folder, cache kept, prefs byte-identical),
hakuX list + driver in use, GPU Drivers — with exact meta/library
bytes, exact marker text, modes, running-app and game-starting
deferral per app, cut-off runs finished, leftover temps removed,
second run writing nothing (inode-checked), and the three real
releases' meta.json texts tied to the table by CRC-32. The weaknesses
are identity fixtures that never isolate the check they name, and
production shapes the Device fixture never takes: `env.run`
(restorecon) unset in every test, packages.list always complete with
the test's own uid, zip contents that don't match their directory
CRCs, and one spelling per marker/meta/zip.

## Medium-high

1. **Neither CRC-32 check in `zipIs` is ever the sole discriminator,
   so each is deletable green.** The "user's own build" zips
   (`HakuxOnAnotherDriverKeepsIt`, `HakuxInUseMovesOnlyWith…`) are
   built with the synthetic `metaOf(...)` text, whose CRC already
   differs from the table's, *and* a different library — so deleting
   the lib-CRC comparison stays green, and deleting the meta-CRC
   comparison stays green (both probe-verified). The case the
   identity rule exists for — a rebuild carrying the release's real
   meta.json byte-for-byte (the suite has that text, in
   `RealReleasesMetaText`) with a different library, or the real
   library under a tweaked meta — is never presented. A regression
   to name-only or one-CRC identity would replace a user's own
   same-named zip in hakuX's list and GPU Drivers, green.

2. **The 0.4.0 library CRC is a self-oracle.** `EarlierReleasesAre
   ThimsysShippedOnes` pins 0.6.1's meta/lib CRCs as literals and
   both armsx2Ids; `RealReleasesMetaText` pins both earlier meta
   CRCs against the real texts. But 0.4.0's `libCrc` (`0x80638fba`)
   is asserted nowhere: `oldZipAt(..., "0.4.0+63e307e63a")` fakes the
   zip directory from `releaseByVersion(...)->libCrc` itself, so
   changing the table value changes the fixture with it (probe:
   green). A typo'd 0.4.0 lib CRC — the one release whose zip only
   survives in GPU Drivers and ARMSX2 folders from before 2026-11-23
   — would make every real 0.4.0 zip "not Thimsy's" and silently
   never move, with the suite green. (Zip names and version strings
   are pinned behaviourally; this one field is not.)

3. **`env.run` is never set, so restorecon is unpresented.**
   Production (`NanoMenuMaliSx2.cpp`) always passes `runArgv`, and
   the subject calls it after each copied zip (list, GPU Drivers,
   ensure-in-list) and inside `appFileWrite` for every unpacked
   file. The Device fixture leaves `env.run` unset in all 21 tests;
   deleting the `zips()` restorecon call is green (probe-verified),
   and no test can see the argv, the timeout, or that it runs before
   the old zip is removed. On device, a missing restorecon leaves
   the new zip with the wrong SELinux label in an app's folder —
   exactly the class of failure a host suite can pin by recording
   the calls, and doesn't.

## Medium

4. **`findPackage`'s earlier-version guard is deletable green.**
   Deleting `|| releaseByVersion(p.version)` (probe: green): no test
   presents a zip under a *new* name whose meta names an earlier
   release (`malisx2-0.9.0.zip` holding 0.6.1's meta), nor a
   non-earlier name holding a version string that is empty-but-valid
   JSON, a non-string `packageVersion`, or a duplicate-key meta.
   The image is trusted, but the guard is what stops a misnamed or
   stale zip in `/system/etc` becoming the "release to move to" and
   downgrading every app in place. Also unpresented: etcDir missing
   (`opendir` failure), a directory or symlink named
   `malisx2-*.zip` (`isFile` lstat shape), member order reversed,
   stored (not deflated) members, duplicate member names, and a lib
   member that is empty — `findPackage` accepts it, `zips()` then
   copies it into hakuX's list/GPU Drivers and removes the old zip,
   while unpacked replacement fails on the empty library: the two
   halves disagree, unpresented.

5. **Zip identity is directory-only, and the fixtures codify it.**
   `oldZipAt` writes tiny fake members under the real releases'
   directory CRCs; nothing ever inflates an old zip. That matches
   the subject (`zipIs` reads the directory), but no test presents
   the disagreement shapes: directory CRCs correct with corrupt/
   truncated member data in the *new* zip (meta reads, lib inflate
   fails only when an unpacked folder needs it; `zips()` copies the
   corrupt zip beside the old and removes the old first), or a
   member whose data CRC contradicts its directory. The new zip's
   library is never verified against anything — no ELF/size check
   in `findPackage`, and the fixture library is 19 bytes of text in
   every test, so a size/ELF guard could be deleted or never added
   without a red test either way.

6. **hakuX marker/meta composition holes.** The marker is presented
   in exactly one spelling (bare name, no newline — as hakuX writes
   it today); a trailing newline/CRLF/space makes `releaseByZip`
   miss and the driver in use silently never moves, unpresented.
   Worse compositions are unpresented too: marker names the earlier
   zip and the list zip *is* Thimsy's (so `zips()` replaces it) but
   the unpacked meta is the user's/custom or missing — the list
   moves, the driver stays, and `.hakux_package` is left naming a
   zip that no longer exists in the list, the exact state
   `ensureInList` exists to prevent in the other direction. And the
   mirror cut-off (marker already new, meta still earlier) is
   unrecoverable by construction (`releaseByZip(new)` is null) and
   unpresented.

7. **Outcome/changed/notes are barely asserted.** `changed` is
   checked for emptiness and once for size (5); its paths never.
   `notes` is never asserted at all. Wrong-string mutations of
   `changed.push_back(dir)` stay green (probe). Failed+waiting
   precedence is unpresented (swapping `kFailed`/`kWaiting` order
   is green, probe) — and precedence is load-bearing in production:
   `NanoMenuMaliSx2` settles on kDone/kNothing, retries kWaiting
   indefinitely, and caps kFailed at 3 per process, so a run that
   both failed and waited being reported as waiting retries forever
   instead of counting toward the cap. Stop-latch semantics are
   likewise indistinguishable: the game-starting fixture's `stop`
   returns true forever after, so re-asking vs latching (probe:
   latch removal green) — a game that starts and exits mid-run
   would let the mutant resume writing, unpresented.

8. **Device fixture is one production shape.** packages.list always
   lists all three apps with the test process's own uid, so
   `copyNew` ownership is never presented with a different uid, a
   missing app, a missing/malformed packages.list, or a multi-user
   line; the one mode asserted on a copied zip (0660) is also the
   fixture's own creation mode, and the Dolphin library mode
   assertion (0660, "the old file's mode") presents only the mode
   `put` defaults to — preserving 0600/0644/0755, and meta/marker/
   GPU-Drivers-zip modes, are unpresented. App data present but app
   not in packages.list (uninstalled, data kept) still moves —
   intended or not, unpresented. `env.etc` and a trailing-slash
   `env.root` are never varied; `env.running` is always set.

9. **Leftover-temp removal only where a replacement happens.**
   Temps are presented in folders being replaced (Dolphin, ARMSX2,
   hakuX marker cut-off). A temp left in a folder whose meta already
   moved (Dolphin/ARMSX2 cut off after meta.json, temp from the
   *next* file's write) is never removed — `unpacked` returns
   before `removeLeftovers` — and temps in hakuX's list/GPU Drivers
   (copyNew's own temp shape) are unpresented. `removeLeftovers`'
   regular-file guard (symlink/dir named like a temp) and removal
   failure are unpresented; `isLeftoverTemp` itself is well covered
   (one dialect: no leading-zero/huge pid, no second dash — the
   second-dash case is refused by the digits check, unasserted).

10. **Meta parsing one dialect.** `metaVersion` presented: exact
    vendor/library, wrong vendor, wrong library, truncated, empty,
    and the three real texts. Unpresented: duplicate keys (either
    order), `packageVersion` missing/non-string/empty, vendor case,
    escaped spellings of vendor/libraryName, non-object JSON, and
    the 65536 size cap (deleting it is green, probe). Most fixtures
    use `metaOf`'s synthetic text (different `name` shape, no
    description), so the whole-run tests would not notice the
    subject depending on a field the real meta doesn't have, or
    vice versa — only `RealReleasesMetaText` ties the real text,
    and only through `metaVersion`/`findPackage`, never through a
    full upgrade run.

## Medium-low

- ARMSX2 folder/meta mismatch unpresented: old-id folder holding
  the other earlier release's meta (moves, by meta), user-id folder
  holding an earlier meta (doesn't move, by folder name) — the
  two-key identity (folder name *and* meta) is presented only in
  agreement. Per-game `customDriverId` copies are mentioned in the
  header; only the global prefs file's byte-identity is asserted
  (the subject writes no settings, so this is fixture theatre
  either way — same for GFX.ini, which the subject never reads).
- Dolphin meta earlier but library missing: `unpacked` checks meta
  only, so a deleted library is recreated by the move; unpresented.
  Symlinked meta/library/folder shapes rest on `appFileRead`/
  `appFileWrite` semantics (deduped against the NanoBiosUtil
  review) and are unpresented here.
- `ASecondRunChangesNothing` inode-checks one file; the rest could
  rewrite every run if `changed` lied — bounded by the outcome/
  changed assertions, which finding 7 covers.
- Azahar also receives MaliSX2 from setup (`45-azahar-malisx2.sh`)
  but only ever shipped 0.7.1 (2026-12-18, after this upgrade), so
  its absence from the suite is correct today; nothing pins that
  reasoning if a future release bumps the zip again — the next
  bump needs Azahar (and this suite) extended, and no test or
  comment here says so.

## Gaps

Built/run from a base extract with direct g++, not through
`tests/run.sh`/CI or Soong's `gammaos_nano_unit_tests`; no device,
real zip, SELinux, or app run — restorecon/ownership/labels assessed
from the caller and subject code. Nineteen named mutations, not
exhaustive. Subject not yet reviewed in the queue; hakuX/Dolphin/
ARMSX2 on-disk shapes taken from the header/comments and setup mods,
not the apps' source. Extract cleaned up.
