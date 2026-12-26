# Adversarial review: `installer/app/lib/engine/fake_engine.dart` (1,093 lines)

Reviewed at queue base `373eaef6`. Current linux-next `5567085d` adds
only a `storageFailed` list surfaced as the storage result's `failed`
field (+4 lines); PR #164 (`af0ddc04`) does not touch the file. Findings
stand at tip. Review only, no fixes.

Evidence: static review against `engine.dart`, `process_engine.dart`,
`events.dart`, the real catalog YAML, and
`installer/docs/protocol-samples/*.jsonl` at base, plus a host Dart
probe importing the shipped fake (cancel-before-listen, cancel
mid-build, dry-flash stage sequence, unknown device/profile, space
with imports, clean unknown path / filtered dry run, second listen).

Dedupe: the safety-test review already raised the invented `backup`
flash stage, language-invariant plans, and call recording dropping
job identity; the app_state review raised profile switching being
untestable (only `medium` available), empty-identity binding being
fake-masked, and `resolve` never throwing. Cited, not re-raised;
extensions marked.

## Verdict

An unusually thoughtful fake — identity binding for card/storage
(serial, image sha, root id, including the empty-string binding),
stateful clean/drivers, log-file presence matching the real engine
(including no log on dry card/storage), host refusal on flash. Its
false confidence is drift: the canned catalog, plan, space numbers
and stage scripts are hand-copied from a protocol that has since
moved, and nothing ties the fake to the protocol samples that pin
the real engine. Several scripts also succeed where the real engine
refuses, so app error paths are exercised only where a knob was
remembered.

## Medium-high

1. **Dry-run flash runs the whole write script.** `flash(dryRun:
   true)` (`:768-846`) differs from a real flash only in the recorded
   call string: same `driver`/`backup`/`prepare`/`wait_device`
   stages, the `enter_download_mode` prompt, `flash` progress,
   `reboot`, and a result carrying a `backup` path (probe-verified).
   The real dry run is `check` then result
   (`protocol-samples/flash-dry-run.jsonl`). Every dry-run test
   therefore drives the app through writing stages a dry run never
   emits, and cannot catch the app treating a dry result as a real
   install (or vice versa) at the stage level. Extensions of the
   same script: update mode also prompts for download mode and
   reports a `backup` path; `connectFirst: false` plans still get
   the prompt; no `commands` field in either result (real flash
   results carry it). The invented `backup` stage itself is the
   safety review's finding, cited.

2. **Catalog and plan data have drifted from the real catalog, in
   the permissive direction.** Profiles: fake makes `medium`
   available and `heavy`/`light` not (`:408-427`, `resolve` `:443`);
   the real catalog sample has `heavy` available, `medium`/`light`
   not. Devices: 14 of the real 32, cube first (real order starts
   ARC-D); support inflated for several — RG557 fake
   `testing`/build `verified`/install `automated` vs catalog
   `candidate`/`candidate`/`untested`, with its v1.26 block demoted
   to a note; RP4 Pro fake build/boot `none`, install `automated`
   vs `candidate`/`candidate`/`untested`; E6 MAX fake install
   `guided` vs `untested`, and its real automated unlock route is
   `guided` in fake plans (only RP4 is automated, `:444`). `resolve`
   answers for any device/profile pair: unknown device gets a plan
   (probe-verified), candidate devices get an available medium
   plan, Linux devices' `small` profile resolves unavailable even
   though preseed accepts it, and every plan carries the same
   emulators, partitions (`super`, `vendor_boot_*`, `logo`),
   journeys, guides and `wipes_data: true` — including for boot-card
   devices. The plan also omits real fields (`device_name`,
   `profile_name`, `host`, `host_message`, `install`), so app code
   reading them is tested only against parser defaults. Nothing
   checks the fake against `protocol-samples` or the catalog YAML:
   `protocol_samples_test.dart` pins the real engine's shapes, the
   fake is pinned only by the app tests that consume it, so drift
   is invisible until a user hits the real shape.

3. **`_FakeRun` cancellation violates the `EngineRun` contract.**
   `engine.dart:31-33` promises events always end with a
   `ResultEvent` (except detect); fake cancel (`:1073-1093`) just
   cancels the source subscription and closes — probe-verified:
   cancel mid-build delivers `LogFileEvent` and then done, no
   `cancelled` error, no failed result, where `_ProcessRun`
   synthesizes both. Cancel before listen delivers nothing at all
   (buffered events discarded with the subscription). The source
   also starts eagerly at construction and runs to completion into
   the controller buffer whether or not anyone listens, and
   `listen` has no `onError`: a throwing event script becomes an
   unhandled async error and the stream never closes. App
   stop/close handling is thus tested against a run that vanishes
   silently, not one that reports its cancellation. (The
   instant/infallible cancel in safety's `HeldRun` is that review's
   finding; this is the shipped fake's own contract break.)

4. **Space and clean arithmetic invert the real relationships.**
   Fake `space` (`:583-610`): `need == buildNeed == 19 GB`,
   `flashNeed` is the 7.7 GB image size, `downloads` 2.68 GB (one
   part). Real sample: `need == flash_need == 20.5 GB`,
   `build_need` 12.97 GB, `downloads` 4.63 GB — flash need exceeds
   build need, the case the fake never produces. Any import at all
   zeroes `downloads` (probe-verified; real counts `imported` /
   `cached` separately, fields the fake never sets), device/profile
   /workspace are ignored, and `spaceReason` returns need/free 0
   where the real FAT32 answer carries the full figures and a
   `hint`. `clean` (`:613-664`): dry run ignores kind/path filters
   and always lists all six items (probe-verified); an unknown
   `--path` succeeds with `freed: 0` where the real engine refuses
   ("isn't something clean can remove; nothing was removed",
   `job.rs:1079`); `cleanFailure` cannot fail a dry run; and
   `freeBytes` is only ever increased by clean — build/flash/card
   writes never consume it, so space-after-build flows are
   untestable. The cleanable fixture is also two devices' jobs
   regardless of workspace/device.

5. **Failure injection is asymmetric, so whole error surfaces need
   subclassing.** Knobs exist for flash (check-stage only),
   clean (non-dry), drivers (non-macOS), card/storage/preseed
   (one-shot). None for catalog, resolve, space (throwing),
   build, prepare, unlock, or detect — tests subclass
   (`_CrashingEngine`, `_HostRefusingEngine`, `_CrashingBuild`,
   safety's `ControlledEngine`) and each subclass re-invents the
   script shape. Within the knobs: flash space/error failures are
   consumed before the host check and on dry runs (a dry flash can
   fail `not_enough_space` after `check`, which the real dry run
   never reaches); card/storage/preseed failures are cleared at
   call time, so a run cancelled before its events still eats the
   one-shot; storage failure is emitted after both
   `storage_layout` and `storage_copy` stages, where a real
   `drive_changed` refusal happens before copying; drivers install
   on macOS silently ignores `driversFailure` and succeeds
   `not_required`.

## Medium

- **Detect is a constant.** Empty list, then the same
  `1782:4d00` Unisoc download-mode device with
  `device: detectDevice` (`:697-714`) — even for Linux/unknown
  devices, never unplug, multiple devices, another mode, an error,
  or stream end. Live-transition gaps are the safety review's;
  the fake-side point is none of them are even stageable without
  subclassing.
- **Drivers/sdcard/storage/preseed ignore their subjects.**
  `drivers` answers Unisoc `1782:4d00` detail for any device
  (probe-verified unknown device installs ok); `sdcardWrite`
  ignores drive/image/`confirmSize` except `games_bytes =
  confirmSize ~/ 2` — no too-small, protected, mounted, or
  non-Linux-device refusal, `bl31_swap_required` always true,
  `games_adopted` always false, dry result lacks `image_bytes`;
  `storage` returns the same folders/copied/kept/unplaced report
  for any root and any (or no) packins/roms/bios, including
  `folders_made`/`copied` on a dry run; `preseed` ignores `force`
  and existing-file state, so the keep-unless-force path is
  inexpressible. Identity binding in all three is genuinely
  modelled (cleared below) — it is everything around it that is
  constant.
- **Unknown-device fallback masks typos.** `_device` falls back to
  the RG Cube (`:432-434`), `_deviceFromJob` prefix-matches job
  names with no boundary and defaults to cube (`:848-855`): a test
  with a misspelled device or job silently tests the Cube,
  including its host rules. `unlock`/`build`/`prepare` succeed
  for any device/job.
- **Call recording is inconsistent** (extension of safety #9):
  sdcard/storage/preseed record full arguments; resolve drops
  overrides, space drops device/profile, build drops
  workspace/imports (only `lastImports`, assigned by reference so
  caller mutation rewrites history), flash/prepare drop the job.
  `calls`/`cleanable`/`flashErrors` are public mutable, and clean
  dry-run items spread shallowly — the nested backup `info` map
  is shared with fake state, so a caller mutating a result
  mutates the fixture.
- **Log paths and stderr.** `_logPath` (`:554-580`) misparses edge
  jobs (`jobs/x` → `/logs/…`, trailing slash → empty detail,
  Windows job paths rejoined with `/`), and `stderrLog` is never
  appended to, so "Copy details" in tests/demo always shows an
  empty engine log. One-shot failures throw with a log path but
  no preceding log-file event, unlike the real stream.
- **Demo mode is unlabelled and host-fixed.** `FAKE_ENGINE` is
  compiled into the shipped app (`main.dart:14,38`) with no UI
  indication anywhere, and `FakeEngine()` defaults `host:
  'linux'` on every OS — a Windows demo shows a Linux catalog,
  working sdcard writes and `ok` drivers. Combined with finding
  2's inflated support, a demo build presents devices as
  installable that the real catalog does not.

## Checked / cleared

- Identity binding: card serial + image sha + storage root id,
  including empty-string binding when the check reported none,
  refused before any write stage; failure precedence
  (injected > hash > serial > host) is explicit.
- Log-file events: present first for logged commands, absent for
  dry card/storage, matching the real engine; preseed throws with
  log path.
- Stateful clean (items removed, `freeBytes` credited) and drivers
  (missing → ok after install, per host); preseed profile checked
  against the device's Linux profiles; flash host refusal via
  catalog install matrix; per-event `step` timing with
  `Duration.zero` usable in tests.
- Catalog device maps are `const` and parsed through the real
  `Catalog.fromJson`/`Plan.fromJson`, so shape errors in fields
  the parser requires would surface.

## Refactors, leverage order

1. Conformance test for the fake against `protocol-samples`:
   stage sequences per command/mode/dry, result key sets, and
   catalog/profile availability for the devices the fake carries.
   This converts drift (findings 1, 2, 4) into a failing test
   when the protocol moves.
2. `_FakeRun` contract: synthesize `cancelled` error + failed
   result on cancel (except detect), forward source errors,
   don't start the script before listen (or document eager
   start). 
3. Failure knobs per method and per stage (build/prepare/unlock/
   detect/catalog/resolve included), consumed when the failure
   event is emitted, not at call time; retire the test subclasses.
4. Derive the fake catalog from the sample/catalog YAML subset
   (exact support/status/blocks for carried devices) and make
   `resolve` refuse unknown device/profile and honour Linux
   profiles; space numbers with flash-need > build-need and
   imported/cached fields.
5. Structured call recording (full arguments for every method),
   copy-on-write fixtures, demo banner + host from the real
   platform when `FAKE_ENGINE` is set.

## Gaps

Static review + host Dart probe of the fake in isolation; no
Flutter widget run, no real engine process, catalog comparison
against base YAML/samples (tip catalog not re-diffed). Dedupe by
prior report text.
