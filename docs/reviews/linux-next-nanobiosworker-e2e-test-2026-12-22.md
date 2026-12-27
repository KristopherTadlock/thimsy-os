# Adversarial review: `nano/test/e2e/NanoBiosWorker_e2e_test.cpp` (1,192 lines, 44 tests)

Reviewed at queue base `373eaef6`. Current linux-next `5567085d` adds 19 lines
(two Saturn-Linux settings-file tests plus the `yaba2Ini` fixture line, with the
matching `Layout::yaba2Ini` worker change); none of the findings below is
touched by it. PR #164 (`af0ddc04`, DraStic removal) deletes 22 lines here
(the built-in DS player's part of `PlatformLayoutUsesItsOwnFoldersAndEmulators`);
the rest carries over verbatim. Review only; no fixes.

Run evidence: the Python harness case (`test_bios_installer`, which builds and
runs this whole binary plus the catalogue/util suites) passes at base, and a
direct ASan+UBSan build of the 44 tests passes clean. Several escapes below
are mutation-verified against the base worker (noted as such). Note the
harness build itself carries no sanitizer flags; the Soong target
(`gammaos_nano_bios_e2e_tests`) does, but is in no presubmit list (cited from
the Android.bp review, not re-raised).

## Verdict

One of the better e2e suites in the tree: a real fixture `/data` + card, the
real worker/catalogue/util/JSON/i18n linked in, exact byte equality at most
destinations, and the hard cases that came from device testing (moved-GC
links in both spellings, dashboard xbe-last under cancel, Saturn choice
keeping) pinned end to end. False confidence concentrates where the fixture
is one filesystem, one happy `run()`, and one unset-settings shape — and in
how little of the report/progress contract is asserted exactly.

## Medium-high

1. **The settings-kept arms for ARMSX2 and M64Plus FZ are never exercised;
   deleting them passes 44/44 (mutation-verified).** The fixture only ever
   presents ARMSX2 with `bios` unset (`:140-141`), so the worker's
   keep-when-set / replace-when-gone / keep-`content://` logic
   (`NanoBiosWorker.cpp:1082`) and its region scoring (`:1087-1097`) have no
   e2e case: flattening the ARMSX2 score to a constant, and separately
   removing the kept-guard so the setting is always rewritten, both pass.
   Saturn's analogous matrix is well covered (`:1003-1021`), but the scoring
   and keeping code is duplicated per emulator, so that coverage does not
   transfer. Likewise M64Plus FZ's 64DD setting (`:1194-1206`): the 64DD IPL
   does install to its slot in both Joey64 tests (`:1140-1192`, catalogue
   `64dd` row), yet `japanIdlPath64dd` is never read back — disabling the
   whole Mupen settings block passes 44/44 (mutation-verified). A regression
   that stomps a user's chosen PS2 BIOS, picks the wrong region's, or never
   points M64Plus at its IPL is green here.
2. **One filesystem stands in for internal storage and the card, so per-drive
   space behaviour is untestable as fixtured.** `card` is a subdirectory of
   the same temp tree (`:126-127`), so `driveOf` sees one `st_dev` for every
   destination: admission while one drive is full and the other is not, the
   "microSD card" vs "Internal storage" naming (`:289`), and a card-side
   destination being skipped while internal ones proceed can never occur.
   The `freeSpace` fakes (`:290-298`, `:322-328`) also ignore the path
   argument entirely, so even the seam that could express two drives is
   collapsed to one number. `NoRoomInstallsNothing` therefore pins only the
   all-drives-full case. (Mid-copy ENOSPC was already raised in the
   NanoBiosWorker review; this is the admission/naming half.)
3. **Hostile dashboard members are never presented.** The dashboard zip
   fixture (`:731-735`) is five well-formed deflated members. The worker's
   member-path guard (`:905-909`: `safePath("/" + rel)`, no `//`) can be
   deleted outright and the suite passes (mutation-verified) — no
   `../`-traversal, absolute, backslash, duplicate-name, or case-duplicate
   (`xboxdash.xbe` + `XBOXDASH.XBE`) member, and no member over `kMaxFile`.
   The folder form likewise never contains a symlink part (the worker skips
   links at `:925`), a part that is a FIFO, or a dashboard nested past the
   depth cap. The catalogue review covered the zip *reader*; the worker's
   policy over what the reader returns is what is unpinned here, and it
   writes into an app's C: drive as root on device.
4. **The report/progress contract is asserted loosely enough that corrupting
   it passes.** Doubling the installed count and, separately, the already
   count both pass 44/44 (mutation-verified): the only count assertions are
   `EXPECT_GE(p.installed, 5)` (`:233`), `EXPECT_GE(p.already, 1)` (`:278`),
   and zeroes in the nothing/no-room cases. Report lines are checked by
   substring (`hasLine`, `:191-193`), never as an exact sequence, so extra
   spurious lines — or extra files installed to unasserted destinations —
   are invisible; several negative `hasLine` checks (e.g. `:477`) would also
   pass if the wording merely changed. `env.wake` is never set by the
   fixture, so deleting the worker's wake call passes (mutation-verified);
   `scanned`/`total`/`current` are read only as cancel triggers, never
   asserted as a contract. The dialog consumes exactly this surface.

## Medium

- **Scan-walk edges untested:** a symlink inside the chosen folder pointing
  *inside* it (followed by design, `:390-394`) vs the covered link-out; a
  symlink loop between folders (the `seen` inode set); depth past 24; a
  FIFO or unreadable file/dir in the tree; a file over `kMaxFile` silently
  skipped; the same recognised file present twice under two names (the
  `claimed` dedupe itself is pinned — removing it fails one test). Cancel
  is only ever delivered during the copy phase (`:337-349`, `:834-838`),
  never during the scan (partial match list) or the settings phase.
- **PS2 companions beyond `.nvm`:** only `my-ps2.nvm` is fixtured (`:157`);
  reducing the companion extension list to `{".nvm"}` passes 44/44
  (mutation-verified), so `.mec`/`.rom1`/`.rom2`/`.erom`, a companion with
  no PS2 BIOS beside it, a symlinked companion, and a companion conflict at
  the target are all unpinned.
- **Manifest completeness:** `ManifestRecordsWhatWentWhereAndReinstallPutsItBack`
  (`:351-386`) checks two entries' fields but never the entry count, so
  duplicate entries accumulating across installs, stale targets after a
  card swap, or a `source` that is not updated would pass. The
  marker-stays-pending arm (reinstall where a folder is missing, e.g. card
  out) is untested — only marker removal is (`:383`, `:1162`); so is
  source-gone-but-target-present, and a manifest entry whose row/sha no
  longer matches the catalogue. (Corrupt-manifest `.bad` handling and
  manifest-write failure were raised in the NanoBiosWorker review.)
- **Hybrid catalogue fixture, with silent no-match paths.** The suite
  mutates a copy of the real `files()` (`:168-180`) while `rows()`/`zipSets()`
  stay production (see the NanoBiosCatalog review), so tests silently depend
  on real catalogue names/sizes. Worse, `SaturnE2e::fake` (`:594-602`),
  `SaturnLinuxE2e::fake` (`:1064-1072`) and `fake64dd` (`:1128-1136`) never
  assert they matched a catalogue row — unlike the Xbox test's
  `ASSERT_EQ(1, rows)` (`:491`) and SetUp's `ASSERT_EQ(3u, sha.size())`
  (`:179`). A catalogue rename turns those into confusing downstream
  failures instead of a fixture error. The `sha.reserve(8)` (`:170`) that
  keeps catalogue `const char*`s valid is a hand-counted budget nothing
  enforces.
- **`Recorder` cannot express failure or order.** `env.run` always returns 0
  and ignores output/timeout (`:184-188`); `forceStopped()` collapses calls
  to a set (`:104-112`), so force-stop-before-settings-write ordering (the
  worker force-stops, then re-reads prefs — the race that ordering exists
  for), duplicate force-stops, and a failing `am`/`restorecon` are all
  inexpressible. `restorecon` is asserted as a bool (`:256-260`) except in
  the dashboard test. (Settings-write failure generally was raised in the
  NanoBiosWorker review; this is the recorder's shape.)
- **Modes/ownership/labels unasserted.** By design the suite "runs as any
  user: chown and SELinux label failures are only logged" (`:3`), but it
  also never asserts installed file/dir modes, the manifest's 0660, or that
  a rewritten settings file keeps its mode — the properties that decide
  whether the emulator can read what Nano (root on device) wrote.
- **Pre-created fixture dirs mask creation paths.** SetUp creates every
  installed app's data folder, `Android/data/com.armsx2`, `Android/obb`
  (`:138-145`) and the manifest parent is created by `put` of
  `packages.list`'s tree; an emulator installed but never launched (no app
  folder, no prefs, no `retroarch.cfg`) is fixtured only for Saturn.
  ARMSX2/ScummVM/Mupen prefs and the RA config always pre-exist.
  (Manifest-parent leaf-`mkdir` was raised in the NanoBiosWorker review.)
- **Second-install idempotence is sampled, not general:** Xbox, GC,
  dashboard and Saturn-choice re-runs are covered, but a plain second
  `install()` asserting no force-stops, no manifest growth and all-already
  counts for the base fixture is not; `install()` (`:187-193`) also resets
  `cancel`/`busy` each call and discards `nextRaConfig`, so shared-state
  carry-over between runs is normalised away by the helper. (Queued
  reinstall/`closing` untested was raised in the NanoBiosWorker review.)
- **Helper blind spots:** `get()` returns the sentinel `"<none>"` for any
  unreadable path (`:48-56`) and opens `O_NOFOLLOW`, so a destination that
  became a symlink reads as absent rather than wrong; `exists()` is
  `lstat`-based (`:58`), so a dangling link counts as present. Together
  they can mask exactly the link-substitution regressions two tests exist
  to catch, at destinations those tests don't check.

## Medium-low / low

- Report lines are asserted in English only; a locale where `trDyn` returns
  translations is never fixtured, so a missing/renamed translation key that
  falls back oddly is invisible here (the i18n check covers key parity, not
  this wiring).
- `ps2Image` (`:87-102`) builds the one ROMDIR shape the matcher accepts;
  the crafted-image weakness itself is the catalogue review's finding, but
  note this suite would not catch it either — no near-miss PS2/Vita image
  is ever offered to the worker.
- Unknown-file naming cap (`kUnknownNames`), the "another dashboard was
  ignored" line, and duplicate-PUP handling have no case; counts for
  `unknown` are exact in two tests (`:317`, `:815`) and absent elsewhere.
- `pattern()` contents are deterministic but every catalogue-size fixture
  file's hash is whatever it is; a future catalogue entry colliding with a
  fixture size+hash would change behaviour under the tests without any
  fixture change (the hybrid-catalogue point above, in miniature).

## Deduped / cited, not re-raised

From the NanoBiosWorker review: Vita3K path zero e2e coverage, blueMSX
folder-set and zip-set recognition, Flycast/PPSSPP-font/Azahar bases,
corrupt-manifest `.bad`, manifest-write failure, mid-copy ENOSPC,
settings-write failures, RA config variants, queued-reinstall/`closing`,
Python name-pin subset with no count floor (24 of 44 pinned in
`test_nano_units.py`; the unpinned include all four Saturn-Linux tests, both
Joey64 tests, the platform-layout test, and the cancel/no-room/conflict/link
cases — deleting any of those passes the harness), manual Android.bp/Python
helper-set mirroring. From NanoBiosCatalog: `setCatalogForTest` hybrid
catalogue, PS2/Vita matcher weakness, zip-reader validation. From
NanoBiosUi: dialog-side state. From Android.bp: presubmit absence.

## Checked / cleared

Exact-content destination checks for RA/ARMSX2/DraStic/ScummVM/SeedlessDS/
MAME4droid/hakuX/Dolphin/Saturn/Joey64; conflict-kept vs already-there;
link-out-of-folder ignored; target link-swap writes nothing outside;
settings-file link never written; quotes/spaces/ampersands in the RA system
path; nothing-recognised changes nothing and force-stops nobody; no-room
installs nothing; cancel leaves no temp files and no partial PS2 file;
dashboard zip/folder/loose forms, case-merged names, xbe-last under cancel
then completion, already-has-one left alone, reinstall from zip; moved-GC
links in both spellings and card-out refusal; known-name-unknown-contents
reporting incl. font files; MPAL→NTSC folders; platform-layout isolation
(Android places untouched, unnamed emulators skipped); Saturn Android and
Linux choice-keeping matrices; Joey64 silent-on-firmware and layout-folder
behaviour incl. marker removal. Harness asserts the binary's exit and
"0 failed" summary, so a failing unpinned test still fails CI — the pin gap
is about deletion, not failure. ASan+UBSan run clean at base.

## Refactors, leverage order

1. Settings-arm matrix for ARMSX2/Mupen mirroring Saturn's (set/gone/
   `content://`/region-preference; 64DD setting read back), since the code
   is duplicated per emulator and only Saturn's copy is pinned.
2. Two-device fixture (or path-aware `freeSpace` fake keyed by destination
   prefix) so per-drive admission, naming and partial-full installs are
   expressible.
3. Hostile-member dashboard cases (traversal/absolute/backslash/duplicate/
   case-duplicate/oversize, symlink parts) pinning the worker's member
   policy, not just the reader.
4. Exact report/count assertions for the base fixture (full line sequence,
   exact installed/already/conflicts/unknown) and a set `env.wake` counted
   by the fixture; pin the remaining test names or add a count floor in
   the harness (cited gap, same fix).
5. Assert-match in the `fake()` helpers; make `Recorder` record order and
   allow per-program failure; mode assertions on installed files/manifest.

## Gaps

Static review plus local harness/ASan runs and the mutations noted; no
Soong/device run, no root/ownership/SELinux behaviour, dedupe by prior
report text. Tip delta from the local remote ref (`5567085d`).
