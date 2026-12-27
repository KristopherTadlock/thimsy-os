# Adversarial review: `nano/test/unit/NanoTriggerPins_test.cpp` (803 lines, 30 tests)

Reviewed at queue base `373eaef6`. Test and subject are byte-identical at
linux-next tip `b7f38abd` and on PR #164, so every finding stands at tip and
survives #164. Review only, no fixes.

Dedupe: the `NanoTriggerPins.cpp` review already raised the subject defects
below (incomplete enumeration recording, parse-miss recording, SeedlessDS
analog-off fail-open, comment/duplicate handling, Azahar orientation reset,
Dolphin comment rewrite, unvisited locations, Azahar scan cost). This review
asks only whether the suite would catch them or their regressions; they are
cited as unpinned, not re-raised as subject findings.

Evidence: full read of the test, subject, header, the Python harness
(`tests/unit/test_trigger_pins.py`, which names all 30 cases), and CI wiring.
Standalone ASan+UBSan build of the base closure (test + TriggerPins +
RaConfig + OwnedFiles + Json, repo gtest stand-in): **30/30 passed**.
Sixteen subject mutations run against that build: **thirteen stayed green**,
two went red, and the control (`+6`→`+8`) went red with 6 failures. Probes
verified the unpresented shapes marked probe-verified. No device run.

## Verdict

The transform half is strong: whole-file exact outputs from the owner's real
files, a user's own axis bind wins, line ends and the PPSSPP BOM survive, and
every transform is re-run to prove idempotence. The run half pins the
lifecycle (once, never while running, card config arriving later, a recorded
step reads nothing, the pad gate) for the shapes it presents. The false
confidence is in identity and enumeration: which packages count as "running",
which files are visited, and what the sidecar ids literally are can all
change without a test noticing — and none of the subject review's findings
has a case here.

## Medium-high

1. **"Never while the emulator runs" is presented for three of the nine
   package names.** `NotWhileTheEmulatorRuns` (`:642`) presents
   `com.retroarch.aarch64`, Dolphin, and Azahar. Mutations that stayed
   green: typo-ing `org.ppsspp.ppssppgold`, `com.seedlessds.app`, and
   `org.devmiyax.yabasanshioro2`, and dropping `com.retroarch.ra32`
   (`com.retroarch` is likewise unpresented). A typo in any of those writes
   under the running emulator — which rewrites its settings on close — and
   records the step, so the migration is lost permanently and silently.
   The package table is exactly the kind of literal a table-driven case
   per name would pin.

2. **Whole enumeration branches are deletable green.** Mutations that
   stayed green: dropping `WiimoteNew.ini` and `Profiles/Wiimote` from the
   Dolphin list, dropping the `raDefaultConfigDir` fallback for
   `rgui_config_directory = "default"`, and visiting only the first
   YabaSanshiro keymap or only the first SeedlessDS keymap. The run fixture
   explains why: Dolphin gets `GCPadNew.ini` plus one GCPad profile, Yaba
   gets only `keymap_v2.json` (player 2's file is never created), and the
   one override under the default config dir (`ra/config/mGBA/mGBA.cfg`,
   `:507`) carries the user's own axis, so "read and kept" and "never
   read" assert identically. By contrast PPSSPP per-game files and Azahar
   `custom/*.ini` are genuinely pinned (suffix mutations went red).

3. **Sidecar identity is a self-oracle.** Every `migrationDone` query goes
   through the subject's own constants and `retroarchStepId()`
   (`:537-543` and throughout). Changing the value of `kDolphinId`, or
   swapping `retroarchStepId`'s format, stayed green. Those strings are a
   persisted contract: they are what previous installs recorded, and
   renaming one re-runs a one-time step over binds the user deliberately
   put back. No case asserts a literal id or a sidecar written by an
   earlier version.

4. **None of the subject review's findings is pinned.** Probe-verified
   shapes with no case here: a config folder appearing after the step
   recorded (and symlinked profiles / the 4096 listing cap generally);
   dialect misses that record as no-ops (UTF-8 BOM before RetroArch's
   first key, PPSSPP combo parts with spaces `10-104 : 10-96`, Azahar ini
   `engine:gamepad, code:104`); SeedlessDS analog-off fail-open on an
   unreadable or rewrapped `seedless_config.xml` — the suite presents
   only canonical true/false, and `OnceForEachEmulatorThenNever` in fact
   pins clearing when the config is absent, without distinguishing
   absent from unreadable; `findEntry` rewriting a commented-out
   `k_8` while the real entry keeps 104; duplicate-key policies
   (RetroArch `l2_axis "+5"` then `"nul"` leaves neither key nor axis);
   Azahar guest-button-matches with orientation 1 / inverted true
   surviving while the key bind is removed; Dolphin rewriting a comment
   line quoting `` `Button L2` ``. The suite's dialect is the canonical
   emulator-written one throughout, which is the dialect least likely to
   regress unnoticed.

5. **The pad-name seam is untested at the run layer.** Hard-coding
   `"Xbox Wireless Controller"` in `run()` instead of using
   `Places::padName` stayed green: no run case sets a non-default pad
   name, so the gammapad `device_name` rename path — the transform-level
   other-device case (`:224`) notwithstanding — has no wiring evidence.

6. **`worse()` ranking is unpresented in combination.** Demoting
   `kRunning` below `kDone` stayed green. No case mixes per-config
   outcomes (one RetroArch config done, the other running or failed;
   Azahar prefs done, a per-game file failed), so the aggregated result
   the caller logs can understate a partial migration without a test
   noticing.

## Medium

- **Existence over exactness in the run result.** `changed` is asserted by
  count (10) in the main run case, contents and order unasserted; only the
  Azahar re-run asserts `changed[0]`. Notes are asserted by size, a prefix
  (`s_4`), or a substring (`_AnalogTriggers is off`), except the two exact
  Azahar-ini notes. `looked` is asserted only as `> 0` then `0`. A step
  reporting the wrong files, or notes naming the wrong binds, stays green.
- **Fixture helpers ignore I/O failure.** `put()` (`:33`) never checks
  `mkdir` or the stream; `slurp()` (`:25`) returns `""` for a missing
  file, which is also a plausible expected value. A fixture that failed
  to write can masquerade as a file the step correctly left alone.
- **Azahar fixtures are unpinned and partly self-oracular.** The two
  2127.1.1 ini fixtures have no hash, generator, or version check beyond
  their filenames; `azaharIni()` builds both input and expected output
  from the same fixture, and the resaved-file case derives `want` by
  string replacement on the fixture itself, so the untouched 99% of the
  file is asserted only against itself. `azaharIni()` returning `""` on
  a missing key is asserted in one case only.
- **Write-failure shapes are sampled once.** A symlinked Dolphin main
  file is the only failure presented. RetroArch/PPSSPP/SeedlessDS/Yaba/
  Azahar write failures, a read-only folder, a corrupt or unwritable
  sidecar, and `recordMigration` failure have no case, though each
  decides whether the step retries or records.
- **One dialect per transform, again.** No duplicate keys, no player 3/4
  or hotkey-with-own-axis RetroArch shapes; no Dolphin `Device` after the
  binds, missing, or duplicated; YabaSanshiro `IS_LTRIGGER_ANALOG: true`
  is unpresented (probe: the code moves and the flag stays true — policy
  undecided in the suite); `padAnalogOnly` presents 5 of 8 combinations
  (node-not-found with keys present is untested).

## Cleared

- Exact whole-file outputs for every transform, from the owner's files
  where they exist, including what must *not* change (user binds, mouse
  buttons, other devices, keyboard engine, other sections).
- Idempotence asserted per transform and at the run level; a pin the user
  puts back stays, Azahar re-moves after Auto-map at every run.
- The card-config-arrives-later lifecycle, duplicate config de-duplication,
  and a recorded step reading/listing nothing (`looked == 0` with fresh
  pins planted) are genuinely pinned.
- The pad gate: nothing moves, nothing records, no file written, then the
  steps run once the pad is analog-only.
- The suite runs in CI twice over: the Python harness names all 30 cases
  and asserts each ran (a real count floor), and check-unit's glob builds
  it. PPSSPP per-game and Azahar per-game enumeration are pinned (red
  under mutation).

## Refactors, in leverage order

1. Table-drive the running-package names: one case per package literal,
   asserting `kRunning` and no record.
2. One must-move pin per enumerated location (WiimoteNew, both profile
   folders, default-config-dir overrides, player-2 keymaps), so deleting
   a location goes red; make the default-dir override a pin that must
   move, not one that must stay.
3. Assert the sidecar ids literally, and run once against a sidecar
   written with the current ids to pin cross-version identity.
4. Add the subject review's probe shapes as cases (enumeration
   completeness, dialect misses, analog-off unreadable, comment/duplicate
   entries, Azahar orientation) — as policy is decided, pin it.
5. A non-default `padName` run case and mixed-outcome `worse()` cases.
6. Exact `changed`/`notes` vectors; helpers that fail loudly; fixture
   hashes for the Azahar inis.

## Gaps

No device run; emulator reader semantics (duplicate policy, resaved-file
dialects) are from in-tree code, fixtures, and comments, not the
emulators. Mutations were subject-side only; the Python harness's
source-text assertions about the provisioning caller were read, not
mutated. Tip and PR #164 assessed by diff (byte-identical).
