# RG Cube T820 unlock validation — test plan

This plan covers the first locked-unit validation run of the native
T820 unlock tool (`docs/native-unlock-tool.md`): a fresh, stock RG
Cube on a Windows host, using a packaged installer build. The catalog
marks every T820 device `validated: false` and claims Windows hosts
only until a run like this passes.

## Safety bar

**Erasing data is fine. Bricking or an unrecoverable state is
unacceptable.**

- A successful unlock factory-resets the device. That wipe is inherent
  and accepted; "non-destructive" in this plan never means data
  preservation.
- Every step before the irreversible point (exec stub sent) must be
  abortable back to a working stock device by simply stopping.
- Every failure mode after the irreversible point must have a
  **demonstrated** recovery path (stock-image reflash, download-mode
  re-entry, factory reset) — demonstrated meaning the recovery tooling
  and firmware are in hand and, where possible, rehearsed — or that
  step is gated **no-go** until one exists.
- **Recovery firmware must match the lock state.** A still-locked
  T820 rejects unsigned/foreign firmware (`unlock-integration.md`
  §2), so the GammaOS Next 1.2 PAC is **not** a recovery image for a
  locked unit: **never flash GammaOS (or Thimsy) to a locked unit.**
  Locked-unit recovery is a signed stock image for the exact model
  only (§1.3) — the candidate's signing and locked-unit acceptance
  are unconfirmed and must be settled before the run. The GammaOS
  PAC is post-unlock recovery only; it is not factory firmware, and the catalog PAC is RG
  Cube-only — it recovers no other T820 model.
- **Exactly one device, and Cube only.** This plan validates one RG
  Cube with exactly one download-mode device attached. It does not
  cover the other five T820 models: each needs its own signed
  stock image (locked recovery, signing/acceptance settled) and
  its own GammaOS PAC
  (post-unlock) before an equivalent run.
- Nothing in this plan alters firmware or runs the unlocker until
  section 2's gate is passed in full, with the operator's explicit
  confirmation at each marked point.

Known limits carried into the plan (design doc
`installer/docs/native-unlock-tool.md` §1–2):

- Download mode `1782:4d00` and BootROM `VER` reply `"SPRD3"` are
  generic across Unisoc chips; no pre-stub hardware check can prove
  T820. Chip ID appears only after FDL1 — after the stub.
- Exec-stub wire shape (load at `0x65012f48`, `EXEC_DATA`, proceed in
  same BootROM session) is inferred, not device-proven. The first run
  is where this is proven or falsified, at a named stage.
- Tool exit codes stage failures: 2 usage, 3 capture, 4 handshake,
  5 stub, 6 fdl1, 7 payload, 8 exec, 9 file, 10 identity. Exit 0 only
  after final exec reply; engine result stays `unlocked_unverified`
  until the operator confirms lock flag + wipe on screen.

## 1. Pre-flight verification (no unlock, no firmware alteration)

All of section 1 is abortable to a working stock device. Any failure
here is a stop-and-fix, never a push-through.

### 1.1 ADB identity and lock-state baseline (device booted stock)

Enable USB debugging, connect, record verbatim output to the evidence
folder (§6):

- `adb devices` — exactly one device; record serial.
- Identity: `adb shell getprop ro.product.model` (expect `RG Cube`,
  catalog `adb_model`), `ro.product.device`, `ro.build.fingerprint`,
  `ro.build.version.release` / `sdk` (catalog expects API 34),
  `ro.build.version.security_patch`, `ro.bootloader` (bootloader
  version), `ro.hardware`, `ro.soc.model` if present.
- Lock indicators (record whatever exists; absence is itself
  evidence): `ro.boot.verifiedbootstate`, `ro.boot.flash.locked`,
  `ro.boot.vbmeta.device_state`, `ro.boot.veritymode`,
  `sys.oem_unlock_allowed` / `ro.oem_unlock_supported` if present,
  `adb shell getprop | grep -i -E 'lock|verity|vbmeta|verified'`.
- Battery/storage: `adb shell dumpsys battery` (require ≥80% for the
  run, catalog guide floor is 50%), `adb shell df /data`.
- Stock firmware version (Settings → About / build display):
  record it explicitly — §1.3 compares it against the stock 1.10
  recovery image for rollback risk.
- Photograph Settings → About screen (model, build, serial) as
  human-readable identity evidence.

Gate: model/build must match a stock RG Cube. A mismatch (wrong
device, already-custom firmware) stops the plan — this run validates
fresh-stock → unlocked, nothing else.

### 1.2 Fastboot read-only check (only if stock fastboot is reachable)

If `adb reboot bootloader` reaches a fastboot screen on stock:
`fastboot getvar all` (read-only) — record `unlocked`, `secure`,
`product`, `version-bootloader`, `serialno`. Do **not** run any
`fastboot flashing`/`oem` command. Exit with `fastboot reboot`.
If fastboot is not reachable on stock, record that and skip; do not
force alternative entry combos hunting for it.

### 1.3 Backup and recovery assets in hand (before anything else)

- Userdata: fresh device, wipe accepted — still copy anything the operator
  wants kept off internal storage (microSD untouched by unlock).
  Note plainly: no-root ADB cannot image userdata/partitions; there
  is no full-device backup. Recovery relies on reflash, not restore.
- **Locked-unit recovery: a signed stock RG Cube image, on disk
  before the run.** A signed stock image is what a locked unit can
  accept, so it is the recovery image for every failure before the
  unlock completes (§4), and for any later state whose lock status
  is unknown (treat unknown as locked). The candidate is the stock
  1.10 image hosted by GammaOS's developer,
  `ums9620_2h10_rg_cube_1.10.zip` (linked from the GammaOS Next
  wiki Stock Firmware section and
  TheGammaSqueeze/Bootloader_Unlock_Anbernic_T820; flashed with the
  SPD factory tool). **Unconfirmed, and to be settled before the
  run: that its partitions carry Anbernic's signatures, and that a
  locked unit actually accepts it.** No published checksum exists,
  so record the SHA-256 of the copy used, its source and path.
  Copy verified read-only 2026-12-28: 3,688,502,338 bytes, SHA-256
  `250ead15df8a7538c84f844ab01dbf123f3e141e6443edc23ca6f245cd7d2e0b`;
  PAC header product `ums9620_2h10`, version `1.10`, name
  `ums9620_2h10_rg_cube`; `vbmeta_a` AVB signature verifies against
  its embedded RSA-4096 key (algorithm SHA256_RSA4096, rollback
  index 0, flags 0), fingerprint
  `UNISOC/ums9620_2h10_native/ums9620_2h10:13/TP1A.220624.014/dell05302211:user/release-keys`,
  security patch 2023-08-05. That proves internal signing
  consistency, not that the embedded key is Anbernic's, and not
  locked-unit acceptance.
  Record the unit's current firmware version first (§1.1): a Cube
  on newer firmware (Anbernic ships up to 1.16) may refuse or fail
  to boot the older 1.10 image (inferred rollback risk). If the
  signatures/acceptance/version checks cannot be settled, that is
  a **no-go** unless Michael explicitly accepts the risk in
  writing in this plan (open question, §7) — the GammaOS PAC does
  not substitute.
- **Post-unlock recovery only: GammaOS Next 1.2 RG Cube PAC**
  (catalog pins: container sha256 `ca23e632…`, parts pinned per
  file), hash-verified on disk. GammaOS Next 1.2 is custom firmware,
  not factory firmware; it is usable only once the unit is unlocked,
  and only on an RG Cube. **Never flash it to a locked unit.**
- Recovery tooling proven present: installer's own `spd_dump`
  flashing path (bundled), the SPD factory tool (for the stock
  1.10 image), plus Gamma's `UnlockBootloader` package /
  UnisocTools kept aside as the known-good manual fallback (the
  published route), and the catalog guided steps.
- Recovery rehearsal: **do not test-flash the 1.10 image onto the
  console intended to be kept** — an unverified older image on a
  locked unit running newer firmware could be refused or fail to
  boot and brick the very console it is meant to protect. Settle
  it read-only instead (unit firmware version vs 1.10; partition
  signatures in the image). An actual recovery-flash rehearsal
  belongs on a spare unit whose loss is acceptable, or on an
  already-unlocked unit with the GammaOS PAC — never GammaOS on
  the locked test unit as a "rehearsal".
- Record: stock 1.10 image path + SHA-256 + signature/version
  check outcome, GammaOS PAC path + hash,
  fallback package path, installer artifact version/hash being
  tested.

Gate: no stock 1.10 image on disk with SHA-256 recorded and its
Anbernic signatures, locked-unit acceptance and rollback risk
settled (and no recorded explicit risk decision) = **no-go**.
This is the "demonstrated recovery path" requirement made
concrete; a GammaOS PAC alone does not satisfy it.

### 1.4 Host and installer dry verification (no device in download mode)

- Installer artifact unpacked; component folder contains
  `thimsy-unlock-t820.exe` + six payloads; payload SHA-256s match
  catalog pins / `SHA256SUMS` (engine verifies, but eyeball the log
  line proving it).
- Tool dry-run: `thimsy-unlock-t820 --dry-run --device anbernic-rg-cube
  --confirm-device anbernic-rg-cube --wait 300 exec_addr 0x65012f48
  fdl … exec` (exact catalog args) → `stage: dry-run ok`, plan lines
  match catalog addresses.
- Refusal drills (no device I/O): `--device anbernic-rg405m` refused;
  `--confirm-device` mismatch refused; wrong exec address refused.
- Engine/CLI dry-run walkthrough of the full unlock flow
  (`unlock --dry-run`): consent, identity, lock-state, driver,
  component resolution all resolve and print the exact command that
  would run.
- Driver state: enumerate `1782:4d00` bindings/packages
  (sprdvcom vs WinUSB vs both vs neither, stale included). Run
  driver-fix **dry-run** (`drivers --install --fix-winusb` dry-run
  plan) and read exactly which `oem*.inf` packages it would remove;
  confirm each is Unisoc-only hardware IDs, none shared. If a shared
  package appears, driver fix must refuse — verify it does, and
  resolve manually before test day, not during.
- Cable/port: known-good data cable (the one the Cube shipped with
  preferred), direct motherboard USB port, no hub. Note which port;
  use the same one for rehearsal and run.

### 1.5 Download-mode capture rehearsal (handshake only, no stub)

**`--probe` mode exists** in the tool and engine: capture exactly
one download-mode device, sync byte, read `VER` (must be exactly
`"SPRD3"`, else identity abort exit 10), log connection
description/descriptors, VER and timing, exit before any
`START_DATA` — nothing beyond the sync byte is ever sent, and a
probe carrying the unlock sequence is refused as usage. It shares
the run's capture + identity code path, so rehearsal exercises the
same gates. Run it as `thimsy-installer unlock --device
anbernic-rg-cube --identity "Anbernic RG Cube" --probe` (no erase
consent or lock state needed; identity still required), or the tool
directly. The engine probe bypasses catalog host membership only,
so capture rehearsal also runs on Linux/macOS (libusb; udev rule on
Linux, accessory-allow prompt on macOS, no driver fix/pnputil there)
while the full unlock remains Windows-claimed — that is how a host
earns its claim. Mock tests assert zero data frames; hardware
rehearsal below is still the go/no-go gate.

Capture reliability behavior (2026-12-31, after a probe captured
COM17 but the BootROM never answered — stale handle opened
mid-enumeration): the first capture is *fresh* — a device already in
download mode when capture arms is ignored (`stage:
capture-present-at-arm …`) until it is unplugged (`stage:
capture-absent`) and plugged in again, because a stale BootROM
window may not answer. Every open waits for the same device
instance + port + driver service to be stable across scans spanning
400 ms (`stage: capture-first-seen` → `stage: capture-open …
settled-ms=…`). If sync bytes go unanswered (or a read/write error
kills the handle), the tool closes, re-enumerates, settles and
reopens — at most 4 opens × 3 syncs within 60 s of first capture,
only ever resending the sync byte (`stage: handshake-sync
open=N sync=M …`, `stage: handshake-reopen …`). The same reopen
applies at the FDL1 re-handshake (`stage: fdl1-handshake-…`), where
the device legitimately re-enumerates and no replug is asked for;
the stub/FDL payloads are never replayed.

Rehearse 2–3 times:

1. Pre-arm probe (`--wait 300`), device off/unplugged, hold Back,
   plug in. Record: time-to-enumerate, COM port + driver name in
   Device Manager, tool log (`connected through Unisoc's driver
   (COMx)`, `VER` payload exactly `"SPRD3"`, identity-warning line,
   and the capture lines above: arm mode, first-seen instance/port/
   service, settled-ms, sync attempts with t+ms timestamps).
2. Exit safely: probe exits on its own; device should time out of
   download mode or power off with long Power press. Boot stock
   Android, confirm normal operation + ADB identity unchanged.
3. Timing feel: how long the BootROM window actually stays open if
   plug-in is late; confirm 300 s pre-arm removes the race.
4. Present-at-arm drill: plug the device into download mode
   *before* starting the probe. The tool must log
   `capture-present-at-arm`, send no sync to that window, and only
   capture after an unplug (`capture-absent`) and a fresh plug-in.
   Record the log; a capture of the already-present window is a
   defect, stop and file it.

Also rehearse the abort paths that need no stub: capture timeout
(never plug in → exit 3), wrong-device drill in the app (select a
non-T820 catalog device → no unlock route offered; select RG556 →
named-model checkbox names RG556, cancel), exactly-one check (if a
second Unisoc device is available, plug both → refusal; if not,
record as untested-on-hardware).

Gate: probe must show `"SPRD3"` and clean stock reboot after, at
least twice, before the real run is scheduled.

### 1.6 Already-unlocked / lock-state gate check

Engine lock-state gate: feed it the §1.1/1.2 evidence. Fresh Cube
must read as locked (or unknown → refuse, per design: unknown
refuses). If the gate reads "already unlocked" on a fresh unit, stop
— either the unit isn't fresh or detection is wrong; both invalidate
the run. Record the gate's inputs and verdict.

## 2. Go/no-go gate (all must be yes; the operator confirms each)

1. ☐ Identity: ADB model/build/serial recorded, stock RG Cube,
   lock indicators recorded, battery ≥80%.
2. ☐ Recovery matched to lock state: the stock 1.10 image hosted
   by GammaOS's developer (`ums9620_2h10_rg_cube_1.10.zip`) on
   disk for a locked/unknown unit, SHA-256 recorded, its Anbernic
   signatures checked, and the unit's firmware version compared
   against 1.10 for rollback risk (§1.3); the GammaOS 1.2 PAC on
   disk, hash-verified, only for use after the unlock is
   confirmed; Gamma manual unlock package aside; installer
   `spd_dump` flashing and the SPD factory tool present. Unsettled
   signing/acceptance/version checks = no-go unless Michael's
   explicit risk decision is recorded in §7.
3. ☐ Artifact: installer build identified (version/hash), payload
   pins verified in log, tool `--dry-run` ok, refusal drills pass.
4. ☐ Drivers: binding state known; driver-fix dry-run reviewed,
   only Unisoc-scoped packages targeted (or no fix needed).
5. ☐ Probe rehearsal: ≥2 clean captures, `"SPRD3"` logged, stock
   reboot verified after each. (`--probe` landed; rehearsal is the
   gate, §1.5.)
6. ☐ Exactly-one download-mode device possible in the test setup;
   no other Unisoc hardware plugged in; correct cable/port. Cube
   only: the recovery images in box 2 are RG Cube images and recover
   no other model.
7. ☐ Operator confirmation point A: "This is my RG Cube (serial …),
   wipe accepted, stock recovery image checks settled and
   post-unlock PAC verified, proceed to unlock run."
8. ☐ Logging ready (§3): screen recording or second camera, evidence
   folder open, timestamps synced.

Any unchecked box = no-go. There is no partial-credit run.

## 3. Unlock run procedure

1. Start logging first: installer runlog, tool stdout captured to
   file, screen recording of installer + phone video of Cube screen
   if available. Note wall-clock start.
2. In the installer: select RG Cube → unlock step. Read the
   unvalidated notice and named-model checkbox aloud; tick erase
   consent + named-model confirmation. **Operator confirmation
   point B** before pressing Run.
3. Driver fix if prompted (admin prompt): only the packages reviewed
   in §1.4. If it proposes anything else, abort — that is a finding,
   not an inconvenience.
4. Pre-arm prompt: device off/unplugged, then hold Back and plug in
   (same cable/port as rehearsal). Release Back when tool log shows
   connection.
5. Expected stage markers, in order, with rough timing:
   `connected through Unisoc's driver (COMx)` → identity-warning
   (`"SPRD3"` accepted) → `stage: stub` →
   `fdl loaded: custom_exec_no_verify_65012f48.bin` → `stage: fdl1` →
   `fdl loaded: fdl1-boot.bin` → re-handshake (`stage: fdl1-ver …`) →
   `stage: payload` → `fdl loaded:` ×4 (`fdl2-cboot.bin`,
   `trustos_a.bin`, `teecfg_a.bin`, `sml_a.bin`) — six `fdl loaded:`
   lines in all, the stub's first → `stage: exec` → `stage: done` →
   exit 0. Whole sequence should take seconds
   to low minutes; any stage hanging >2 minutes is a contingency
   (§4), not a wait-longer.
6. Device side success: reboot, possible charging screen (turn on),
   second reboot to wipe confirmation (volume navigate, power
   confirm), then `INFO: LOCK FLAG IS: UNLOCK!!!` / permanent-unlock
   warning at boot. Photograph each screen.
7. Engine shows `unlocked_unverified`; the operator confirms lock flag +
   wipe in the app only after seeing them. **Operator confirmation
   point C.**
8. Do not chain into firmware install in the same session unless
   the operator explicitly chooses (§5).

## 4. Contingencies by failure stage

General rules: **never yank the cable mid-write to "reset"** unless a
contingency below says so; never re-run the unlocker blindly after a
post-stub failure; capture logs/photos before touching anything;
every retry starts from a known device state (stock boot, download
mode, or wipe screen — identified, not assumed).

**Which recovery image, by lock state (hard rule):** until the
unlock has completed (lock flag seen), the unit is treated as
locked (lock state is indeterminate after a stub failure), and the
only reflash recovery is the stock 1.10 image (§1.3) — **never
GammaOS/Thimsy on a
locked unit**; a locked T820 rejects foreign firmware. The GammaOS
Next 1.2 PAC (custom, not factory, RG Cube-only) is recovery only
for rows where the unit is known unlocked. For every
pre-completion row the expected recovery is simpler: everything the
sequence sent before the final exec lives in RAM (BootROM/FDL state
is volatile, no persistent storage is written by the stub/FDL loads
themselves), so power-cycle and verify stock boot. If stock does
not boot, stop: the fallback is the stock 1.10 image via download
mode / SPD factory tool — that path rests on the image's
unconfirmed Anbernic signatures and locked-unit acceptance (§1.3),
**not device-proven**; label it as such
in the evidence and do not improvise a GammaOS flash instead.

| Stage / exit | Device state | Recoverable? | Recovery |
|---|---|---|---|
| Capture timeout (3) | Stock, untouched (never entered download mode, or window missed) | Yes, trivially | Check cable/port/driver binding; redo §1.5 probe; retry run. Nothing sent. |
| Handshake failure (4) | In download mode, only sync byte sent | Yes | Long-press Power to exit, boot stock, verify ADB. Investigate driver binding (WinUSB flapping) before retry. |
| Identity abort (10), VER ≠ `"SPRD3"` | Download mode, nothing beyond sync sent | Yes | Exit, boot stock. If VER was `"SPRD4:AutoD"`, device was in uboot autodloader, not BootROM — entry timing/button wrong; rehearse entry. Any other VER: stop, record bytes, reassess — do not retry hoping. |
| Stub failure (5) — **first irreversible-adjacent stage** | Stub load/exec attempted; signature-check patch may or may not be resident in BootROM RAM. No persistent storage written by the stub itself. | Expected yes: BootROM state is volatile | Power-cycle fully (long Power, wait, boot stock). Verify stock boot + ADB identity + lock indicators unchanged. If stock boots: state is clean; the inferred stub wire shape is the prime suspect — **stop, do not retry variants ad hoc**; analyze log vs design §2 assumption first. If stock does not boot: stop; stock 1.10 image via download mode / SPD factory tool (§1.3, inferred, not device-proven). No GammaOS — unit is still locked. |
| Stub ACK-or-silence ambiguity (within 5/6) | Unknown whether stub executed; FDL1 load is the test | Yes, same as stub failure | Treat any FDL1 rejection as stub-not-resident. Power-cycle, verify stock. Record exact reply bytes/timeouts — this is the evidence that proves/falsifies the wire-shape assumption. No blind retry. If stock does not boot: stop; stock 1.10 image via download mode / SPD factory tool (§1.3, inferred, not device-proven), no GammaOS. |
| FDL1 failure (6) | Unsigned FDL1 rejected or FDL1 hung; RAM-only state | Yes | Power-cycle, verify stock boot. Same stop-and-analyze rule as stub failure. If stock does not boot: stop; stock 1.10 image via download mode / SPD factory tool (§1.3, inferred, not device-proven), no GammaOS. |
| Payload load failure (7) (fdl2/trustos/teecfg/sml) | FDL1 running, loading to RAM addresses; no flash writes yet in this sequence | Yes | Power-cycle, verify stock. Check payload hashes again; a corrupt payload must be ruled out before any retry. If stock does not boot: stop; stock 1.10 image via download mode / SPD factory tool (§1.3, inferred, not device-proven), no GammaOS. |
| Final exec failure (8) | Trust chain loaded in RAM, exec reply missing/not ACK/0x96; lock state unknown until observed | Probably; device may reboot into wipe flow anyway or hang | Wait 2 min watching screen. If wipe/unlock screen appears, treat as success path (§3.6) and verify — only then is the unit unlocked and GammaOS PAC recovery in scope. If hung: power-cycle; check lock flag on boot; verify stock or unlocked state explicitly before any next step. If it neither boots stock nor shows unlocked: stop; stock 1.10 image via download mode / SPD factory tool (§1.3, inferred, not device-proven), no GammaOS until unlocked is proven. Do not re-run unlocker until state is known. |
| Mid-sequence USB drop (any stage) | Depends on stage: pre-stub = untouched; stub/FDL/payload = RAM state; final exec = unknown | Yes pre-exec; verify after exec | Note exact stage from log. Pre-completion: power-cycle, verify stock boot, fix cable/port; if stock does not boot, stop — stock 1.10 image via download mode / SPD factory tool (§1.3, inferred, not device-proven), no GammaOS. Post-exec: as exec failure. Cable/port replaced before any retry; two drops = stop, hardware problem. |
| Stuck in download mode (screen dark, `1782:4d00` persists) | BootROM/FDL waiting; unlock not completed, treat as locked | Yes | Long Power (10–20 s) to force off; unplug; boot stock. If it re-enters download mode spontaneously, check Back button not stuck/held. If stock still won't boot: stop; stock 1.10 image via download mode / SPD factory tool (§1.3, inferred, not device-proven) — not a GammaOS PAC reflash, the unit is still locked. |
| Bootloop after unlock | Unlocked (lock flag seen) — or lock state uncertain / only partial | Yes, via reflash | Enter download mode (Back+plug). **If the unlock was confirmed** (`INFO: LOCK FLAG IS: UNLOCK!!!` seen): reflash the GammaOS PAC via installer `spd_dump` path — post-unlock only, RG Cube PAC for this Cube only. **If lock state is uncertain or the unlock may be partial:** treat the unit as locked and reflash the stock 1.10 image (§1.3) instead — the GammaOS PAC bricks a locked unit. This is why §1.3 keeps both images. If download mode unreachable: stop, escalate — that is the brick-adjacent case the safety bar exists to prevent; record everything. |
| Unlock succeeded, wipe prompt unexpected / no wipe prompt | Unlocked; data state unknown | Yes | Follow on-screen prompt if present (volume/power). If no prompt and it boots to setup: wipe already happened. If it boots to old data: record — lock flag is the success criterion, then factory-reset from Settings/recovery before firmware install. |
| Driver fix removed wrong/shared package | Host-side only; device untouched | Yes (host) | Shared packages must be refused by design — if one was removed, that's a defect: stop, reinstall affected driver from Windows Update/vendor, file the finding, no unlock attempt that day. Unisoc package removed but sprdvcom install failed: reinstall bundled driver manually, re-verify binding, redo §1.5 probe. |
| Installer/app crash mid-run | Tool child process may or may not still run | Depends on stage | Check Task Manager for `thimsy-unlock-t820.exe`; do not kill it mid-sequence unless hung >5 min — let it finish/fail and read its log. Then classify by stage table above (pre-completion = locked-unit rules, no GammaOS). Engine runlog + tool log are the record. |
| Already-unlocked surprise (lock flag already UNLOCK) | Unit wasn't fresh/locked | N/A | Stop; run is invalid as validation. Record evidence; decide whether unit history explains it. |

**Stop-and-reassess triggers (any one ends the session):** stock
boot fails after a pre-completion failure; download mode unreachable
after unlock; second USB drop; driver fix touches a shared package;
any reply bytes not in the design's expected set. Recovery from
there is a reflash whose image depends on lock state — the stock
1.10 image (§1.3) for a locked or unknown-lock unit, the GammaOS
PAC only for a confirmed-unlocked one — or analysis; never a
hopeful re-run. If lock state is unknown, treat the unit as
locked, and never flash GammaOS on a unit not proven unlocked.

## 5. Post-unlock verification (separate gated step)

1. Boot: permanent-unlock warning present; photograph.
2. ADB re-check: same serial/model; lock indicators flipped
   (`verifiedbootstate` orange / `flash.locked` 0 /
   `vbmeta.device_state` unlocked — whatever §1.1 recorded, diff it).
3. Fastboot `getvar unlocked` if reachable.
4. Basic function: touch, buttons, Wi-Fi, storage size sane.
5. Firmware install (Thimsy/GammaOS) is a **separate** decision and
   session unless the operator explicitly chains it — unlock validation
   evidence must be captured clean first. **Operator confirmation
   point D** before any firmware write.

## 6. Evidence for `validated: true` (RG Cube / Windows only)

Evidence folder per run, retained with the PR:

- §1.1/1.2 ADB+fastboot baseline dumps, About photo, serial.
- Stock 1.10 image SHA-256 + signature/version check outcome and
  GammaOS PAC hash verification output (locked vs post-unlock
  recovery, §1.3), with sources.
- Driver binding before/after; driver-fix dry-run + actual log.
- Probe rehearsal logs (≥2) with `VER` payload and descriptors.
- Full run: installer runlog, tool stdout with stage lines + exit
  code, timestamps, screen photos (wipe prompt, lock flag, boot
  warning), §5 post-unlock dumps.
- Any contingency invoked, with stage and recovery outcome.

Flip criteria: locked stock Cube → unlock → lock flag + wipe
confirmed → post-unlock ADB diff → stock/custom boot. That flips
`validated: true` for **RG Cube on Windows only**. Still unvalidated
after a pass: other five devices, Linux/macOS hosts, already-unlocked
no-op on hardware, mid-sequence unplug staging (design §8), driver
fix on a genuinely WinUSB-bound machine if this host was already
sprdvcom-clean.

## 7. Pre-test slices and open questions

Needed before the run:

1. ~~**`--probe` handshake-only mode**~~ — landed: tool `--probe`
   (capture → sync → `VER` check → log descriptors/timing → exit
   0/10, never `START_DATA`, sequence tokens refused), mock tests
   asserting zero data frames, engine `unlock --probe` exposure
   (host-membership bypassed for per-host rehearsal, §1.5).
   Hardware rehearsal (§1.5) remains the go/no-go gate.
2. Confirm engine exposes driver-fix dry-run and unlock dry-run in
   the shipped artifact (not just dev CLI), or document exact
   commands for §1.4.
3. Log completeness check: tool log must record VER bytes on identity
   abort and reply bytes on stub/FDL failure — the wire-shape
   evidence. Add if missing.

Open questions for the operator:

- Fresh Cube: is it sealed-stock, and is its serial recorded
  anywhere before we start?
- Does the test Windows host currently have WinUSB bindings from
  UnisocTools (exercising driver fix for real), or is it
  sprdvcom-clean (driver fix validated only by dry-run)?
- Chain firmware install same session after unlock evidence, or
  separate session (plan recommends separate)?
- Second locked unit availability for Linux/macOS + sibling-device
  validation later, or connect-only evidence for those? (Probe
  rehearsal itself is not host-gated, §1.5; a locked-unit run per
  host/device is the open part, and each sibling model needs its
  own signed stock image + GammaOS PAC, §1.3.)
- **Stock RG Cube recovery image: candidate settled?** The
  candidate is the GammaOS-developer-hosted stock 1.10 image
  (`ums9620_2h10_rg_cube_1.10.zip`, §1.3), but its Anbernic
  signatures, locked-unit acceptance and rollback risk against
  the unit's current firmware (up to 1.16) are unconfirmed, and
  no published checksum exists. Before the run: download it,
  record its SHA-256, check partition signatures read-only, and
  compare the unit's firmware version against 1.10 — do **not**
  test-flash it onto the console intended to be kept. If those
  checks cannot be settled, the run is no-go (§1.3/§2 box 2)
  unless Michael explicitly records here that he accepts
  proceeding without proven locked-unit reflash recovery, knowing
  the GammaOS PAC cannot recover a still-locked unit and an
  unverified 1.10 flash could itself brick it. Decision: _open_.

## Driver disable/re-enable rehearsal (Michael, 2026-12-30)

Preference: detect conflicts, **disable** conflicting drivers (not
permanently uninstall), unlock + install, then **re-enable**.
Windows has no disable-a-driver-package switch and disabling the
device instance disables the device itself, so the installer
exports each conflicting WinUSB package (`pnputil /export-driver`)
to `%ProgramData%\Thimsy Installer\disabled-drivers\` with a state
file, deletes it from the store, installs/verifies sprdvcom alone,
and re-adds the exported package (`/add-driver … /install`) after
the install finishes — or after a failed unlock, or on the next
run if state is found stale (crash/abandoned install).

Rehearsal protocol — must pass in the **Unisoc-tools-installed
state** (the state Michael actually has: Unisoc drivers installed,
WinUSB package(s) for `1782:4d00` present alongside sprdvcom),
repeated, not once:

1. Baseline: record `pnputil /enum-drivers` (WinUSB + sprdvcom
   packages for 4D00), device instance bindings, COM port.
2. Run driver fix with consent (dry-run first): expect export
   folder + `state.txt`, WinUSB package gone from store, sprdvcom
   alone, probe (`--probe`) captures on sprdvcom COM port.
3. Simulate install end / failed unlock: expect re-enable —
   exported package back in store with same INF content, state
   folder removed, bindings as baseline.
4. Repeat steps 2–3 at least **three times** in a row; each cycle
   must end byte-identical to baseline driver store for 4D00.
5. Crash drill: kill the installer while drivers are disabled;
   next run must detect stale state and offer/perform re-enable
   before doing anything else destructive.
6. Shared-package case (WinUSB INF also naming non-Unisoc IDs):
   still refused, nothing exported/deleted.
7. Only then: real unlock+install in this state, verifying
   re-enable after install and sprdvcom capture throughout
   (fresh enumeration + settle after FDL1 re-enumeration; adb
   server quiesced before download stage).

Pass bar: 3/3 cycles + crash drill, no manual Device Manager
intervention, no package permanently lost.
