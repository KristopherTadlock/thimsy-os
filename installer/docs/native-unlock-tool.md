# Native T820 unlock tool (C, Linux/macOS/Windows)

Status: design + first implementation, pending device validation on every
host. Owner direction 2026-12-26: "We are going to build a native unlock
tool in c for Linux Mac and windows", clarified same evening: just the
unlock tool is ported (no installer/engine/app rework beyond minimal
component-contract wiring), and just for the single T820 chipset, supporting all six T820 Anbernic
devices in the catalog (owner direction same evening).

This supersedes shipping Gamma's `spd_dump.exe` as the Windows unlock
component and building the Unix tool in CI from TomKing062's fork; the
package's `spd_dump.exe`/`Channel9.dll` have been removed from
`installer/tools/unlock-t820/` (payloads only there now; git history
retains the removed files, and the flashing copies are separate). It
does not supersede: payload binaries committed to public git (the six
payload files in `installer/tools/unlock-t820/`, pinned in the catalog
and `SHA256SUMS`), the consented WinUSB-removal/sprdvcom
driver fix, the prompted walkthrough, or the engine's identity/consent/
lock-state gates. No host is claimed in the catalog until that host has a
locked-Cube validation run; today that is no host, so `hosts: [windows]`
stays as the bundled slice left it and flips per platform only with
evidence (section 8).

## 1. Scope: one chipset, six devices, one sequence

Supported devices (all Unisoc T820 / ums9620_2h10): RG Cube, RG Slide,
RG406H, RG406V, RG476H, RG556. Evidence the sequence is shared, not
per-device: GammaOS Next's installation guide has one unlock section
and one `UnlockBootloader` package for all six (Back button on each;
on the RG Slide it is the button on the right side of the screen);
lojaya's macOS T820 flasher states all six are the same SoC, the flow
is identical, and only the firmware PAC differs per device. So one
payload set, one exec address, one load-address table for all six;
per-device differences are the download-mode button wording (catalog
guides, already per device) and the firmware installed afterwards
(not this tool). Payload provenance is therefore single-source (the
published package) for all six, extracted and pinned (catalog +
`SHA256SUMS`).

Identity and mistaken selection (owner requirement 2026-12-26: the
tool is used only when one of the six is selected, and an incompatible
device selected/plugged in by mistake must not be unlock-attempted).
What the hardware can and cannot prove before the exec stub, from
public BSL documentation and public device logs:

- USB: every Unisoc chip family checked enumerates in download mode
  as `1782:4d00`; no model/chip-distinguishing descriptor is known
  (the tool logs manufacturer/product/bcdDevice on libusb hosts as
  evidence, not as a gate).
- BootROM handshake: the `VER` reply payload is the generic string
  `"SPRD3"` — logged identically for ums9620 (T820), ums9230
  (T606/T615), ums9117 and sc9863a-family devices. It proves a Unisoc
  BootROM answered; it does **not** identify the chip. `"SPRD4:AutoD"`
  is the uboot autodloader, not the BootROM. A chip ID only appears
  once custom FDL1 code runs, which is after the stub — too late to
  gate it. **There is no known pre-stub hardware check that
  distinguishes a T820 from an incompatible Unisoc device.** Anyone
  claiming otherwise needs a device-proven identifier first.

So the defense is layered, strongest first:

1. Selection: `spd-t820` exists only on the six catalog devices;
   catalog validation refuses it on any other device, refuses a
   component other than `thimsy-unlock-t820`, and requires the args
   to pass `--device {device} --confirm-device {device}` (the
   selected model, never hardcoded). The engine re-checks the
   six-device allowlist before launching, whatever the catalog says,
   and the consent identity must name the selected device (name/id,
   or the connected unit's serial).
2. App: besides erase consent, a separate checkbox naming the
   selected model — "the device I will plug in is my {device}
   (Unisoc T820); download mode can't tell Unisoc models apart" —
   gates the run button (English in all locales, translation
   pending, as with the unvalidated label). The engine's pre-arm
   prompt repeats the warning naming the model.
3. Tool CLI: `--device` outside the six refuses; `--confirm-device`
   must repeat the selected id exactly or it refuses before device
   I/O; a warning naming the model prints before capture.
4. Capture: exactly one `1782:4d00` device (libusb and Windows
   serial both refuse on more than one).
5. Pre-stub identity gate: the BootROM `VER` payload must be exactly
   `"SPRD3"`; anything else (autodloader, empty, other) aborts with
   the staged `identity` error (exit 10) before any stub/payload
   bytes are sent. On a match the tool logs `identity-warning`
   stating the limit plainly — it proceeds only on the explicitly
   confirmed selection, never silently on unverifiable identity.

Residual risk, stated plainly: a user who selects a T820 model,
ticks both consents, and plugs in a different Unisoc device (e.g. a
T618 RG405M) will still reach the stub, because the hardware gives
no pre-stub way to tell. The gates above make that a deliberate,
named-model confirmation rather than a silent mistake; they do not
eliminate it. Device-proven identity (a descriptor/VER variant that
actually distinguishes ums9620, if one exists) remains owed from the
locked-Cube validation run.

Validated labeling: catalog `unlock.validated` (default false) is
true only after a locked-unit end-to-end run for that device. All six
ship `validated: false` today; the engine surfaces it and the app
labels the automated route unvalidated for that device. Support in
code/catalog is not a validation claim.

The tool does exactly one thing: run the T820 unlock sequence the
published UnlockBootloader package runs, on hardware the user owns, when
the installer (which owns consent, identity and lock-state checks) tells
it to. It is deliberately not a generic Unisoc flasher:

- T820 parameters are compiled in and validated, not configurable:
  download-mode USB ID `1782:4d00`, exec stub address `0x65012f48`,
  payload set and load addresses from the catalog sequence
  (`fdl1-boot.bin` @ `0x65000800`, `fdl2-cboot.bin` @ `0xb4fffe00`,
  `trustos_a.bin` @ `0xbd05fe00`, `teecfg_a.bin` @ `0xbd03fe00`,
  `sml_a.bin` @ `0xbcfffe00`).
- Arguments that don't match the T820 sequence are refused before any
  device I/O (wrong exec address, wrong load address, unknown payload,
  missing `exec`). Sibling T820 devices share the chipset sequence; no
  other chipset is supported and none is abstracted for.
- No partition read/write/erase verbs, no reset verb, no interactive
  prompt. The engine's pre-launch gates plus the tool's own
  selection/identity gates (section 1) are the safety story; the tool
  still asks nothing once connected, exactly like the component it
  replaces.

## 2. Protocol sequence

The wire protocol is Unisoc's public download-mode (BSL) protocol:
HDLC-style frames `7e <packet> <crc16> 7e`, packet =
`[cmd u16be][len u16be][data]`, `0x7d`/`0x7e` escaped as `0x7d, b^0x20`
(including inside the CRC). Two checksums: CRC-16/XMODEM while talking
to the BootROM, the additive folded checksum once FDL1 is running.
Commands used: `CHECK_BAUD` (single `0x7e` sync byte), `CONNECT 0x00`,
`START_DATA 0x01`, `MIDST_DATA 0x02`, `END_DATA 0x03`, `EXEC_DATA 0x04`.
Replies: `ACK 0x80`, `VER 0x81`, anything else is a staged failure
(`INCOMPATIBLE_PARTITION 0x96` after the final exec is the known
tolerated reply, as in flashing).

Sequence (the catalog args, unchanged):

1. **Capture.** Wait up to `--wait N` seconds for the download-mode
   device to appear (pre-armed before plug-in; the BootROM window is
   brief). Capture is *fresh*: a device already present when capture
   arms is ignored until unplugged and replugged (stale BootROM
   windows may not answer), and every open waits for the same device
   identity (instance/port/service on Windows, bus/address/port path
   on libusb) to be stable across scans spanning 400 ms, so the port
   is never opened mid-enumeration. Exactly the transport seam
   differs per host (section 3); the absent→present + settle gate is
   shared core.
2. **Handshake + identity gate.** Sync byte, expect `VER` with
   payload exactly `"SPRD3"` (BootROM stage, CRC16); anything else
   aborts staged `identity` before the stub (section 1). Unanswered
   syncs or a transport error close and reopen with fresh
   enumeration + settle (≤4 opens × 3 syncs, 60 s from first capture;
   only the sync byte is ever resent) instead of retrying a possibly
   stale handle.
3. **Exec stub.** Load `custom_exec_no_verify_65012f48.bin` at
   `0x65012f48` (`START_DATA`/`MIDST_DATA`/`END_DATA`) and `EXEC_DATA`.
   This is the CVE-2022-38694 step: the stub overwrites the BootROM's
   signature-verification path so the unsigned FDL1 below is accepted.
   The stub is a payload file, pinned by the catalog like the others;
   the tool contains no stub bytes.
4. **FDL1.** Load `fdl1-boot.bin` @ `0x65000800`, `EXEC_DATA`, switch to
   the additive checksum, re-handshake (sync, expect `VER` — FDL1
   takes a moment to come up and re-enumerates USB as it starts, so
   the existing handle is tried first and reopened with fresh
   enumeration + settle if it doesn't answer; only the sync byte is
   resent, never the stub/FDL1; the first message is one byte, as
   flashing already learned on this chipset).
5. **FDL2 + trust chain.** Load `fdl2-cboot.bin`, `trustos_a.bin`,
   `teecfg_a.bin`, `sml_a.bin` at their addresses via FDL1.
6. **Exec.** Final `EXEC_DATA`; `ACK` or `0x96` ends the run. The
   device reboots into the unlock/wipe flow on its own screen. The
   tool prints no lock-flag signal; clean exit stays
   `unlocked_unverified` in the engine, user-confirmed as today.

**Unverified assumption, stated plainly:** step 3's exact wire shape
(load stub as data at the exec address, then `EXEC_DATA`, then proceed
to FDL1 in the same BootROM session) is inferred from public protocol
documentation and the published sequence's shape, not from a device run
or from the fork's source. If the real BootROM expects the stub
delivered differently (e.g. no `END_DATA`, or a re-handshake after the
stub), the mock tests encode the wrong sequence and the first device
run will show it at a named stage. That run — locked Cube, owner
present — is the gate for claiming any host.

## 3. Transports (the only platform seam)

Shared C core: framing, checksums, state machine, file loading, logging.
One transport vtable (`wait_open` with a fresh/reopen capture mode,
`write`, `read`, `close`, `last_error`)
with three implementations:

- **Windows: serial over sprdvcom.** Enumerate COM ports whose device
  instance matches `VID_1782&PID_4D00` on the sprdvcom driver (SetupAPI),
  open `\\.\COMx` with plain Win32 serial I/O — our own code replaces
  `Channel9.dll`, so the component no longer needs it. Same driver as
  flashing, no WinUSB swap; the bundled slice's driver-fix step runs
  before launch as today. If the only match is a WinUSB binding, refuse
  with the staged driver message instead of opening it.
- **Linux: libusb bulk** to the vendor-specific interface of
  `1782:4d00` (no kernel serial driver binds it). Permission failure
  (`LIBUSB_ERROR_ACCESS`) is a named stage; udev handling stays with
  the installer's existing rules flow.
- **macOS: libusb bulk**, same code as Linux. No elevation (sudo breaks
  Apple Silicon accessory authorization); the "Allow accessory to
  connect?" prompt is app UX, the tool just waits the full `--wait`
  window and tolerates the device appearing late.

Mock transport (tests only): scripted replies, records every frame;
the state machine runs identically against it.

## 4. CLI contract (drop-in for the engine)

Same invocation the catalog already produces, so engine wiring is
minimal:

```
thimsy-unlock-t820 --device anbernic-rg-cube \
  --confirm-device anbernic-rg-cube --wait 300 exec_addr 0x65012f48 \
  fdl fdl1-boot.bin 0x65000800 fdl fdl2-cboot.bin 0xb4fffe00 \
  fdl trustos_a.bin 0xbd05fe00 fdl teecfg_a.bin 0xbd03fe00 \
  fdl sml_a.bin 0xbcfffe00 exec
```

Plus `--dry-run` (validate args + payload files present, print the plan,
no device I/O) for engine/CLI parity checks, and `--probe`
(`thimsy-unlock-t820 --probe --device <id> --confirm-device <id>
--wait N`, no sequence tokens — a probe carrying them is usage):
capture exactly one download-mode device, send only the sync byte,
require `VER` exactly `"SPRD3"` (else identity abort, exit 10), log
connection description/VER/timing, exit 0. It shares the run's
capture + identity code path verbatim, so rehearsal exercises the
same gates; the engine exposes it as `unlock --probe --identity
<device>` (no erase consent or lock state needed, identity still
required). The engine probe bypasses catalog host membership only —
it is the per-host validation step, so it runs on Linux/macOS while
`hosts` still claims Windows only — keeping route/method, the
six-device allowlist, identity, exactly-one and the per-host driver
check (Windows driver fix is Windows-gated; on Unix no `pnputil`
ever runs, libusb + udev/accessory guidance applies). It needs only
the tool beside it, no payloads (Unix artifacts ship the tool
without them). The full unlock stays guided-refused off-Windows
until a host is claimed; Android has no tool build and no probe. Capture rehearsal per `docs/unlock-test-plan.md` §1.5. Payload paths resolve
relative to the working directory (the engine runs the component in its
folder, as today). Output is line-buffered staged markers the engine
already parses, plus explicit stage lines:

- `connected through Unisoc's driver (COMx)` (Windows) /
  `connected through libusb` (Linux/macOS) — connection evidence. The
  engine treats the libusb line as a driver conflict only on Windows;
  on Unix it is the expected transport.
- `fdl loaded: <file>` after each payload — payload evidence.
- `stage: <name>` / `error: <stage>: <detail>` — failure staging so the
  engine can tell nothing-erased from may-be-erased.
- Exit 0 only after the final exec reply; distinct non-zero codes per
  stage (usage, capture timeout, handshake, identity, stub, fdl1,
  payload, exec).

## 5. Source basis, licensing, provenance

Written from protocol knowledge: public BSL protocol documentation
(HDLC framing, command/reply codes, both checksums), the published
UnlockBootloader sequence (file names, addresses — facts, inspected
2026-12-26), CVE-2022-38694 public write-ups (what the stub does), and
this repo's own flashing experience in `installer/tools/spd_dump.patch`
(one-byte first message to FDL1, tolerated `0x96`, capture timing).
**No code copied from TomKing062's fork or Gamma's package** (no license
found for either); the ilyakurdyukov base is Unlicense but this tool
does not vendor it either — it is a clean, small implementation in our
tree under the repo's license. Payload binaries remain the separate,
owner-decided committed-files story; libusb is LGPL-2.1+ and linked as
the flashing tool already links it (bundled dylib on macOS).

If any step turns out to be implementable only by copying unlicensed
code, that step stops and is reported instead of copied.

## 6. Build and CI

CMake, C11, no dependencies beyond libusb (Unix) / Win32 (Windows).
CI builds the tool on linux/macos/windows runners and runs the mock
tests on each; packaging copies it into `engine/tools/unlock-t820/`
beside the payloads in every platform artifact (payloads ship per the
bundled slice once extracted). Source-built in CI, so no tool binary is
committed to git; payload pins stay catalog-verified per file, the tool
is pinned by source commit, and the artifact manifest records its hash.
macOS universal (arm64+x86_64) matching the flashing tool; ad-hoc
signing as today.

## 7. Engine/catalog wiring (minimal)

- Catalog component `file: thimsy-unlock-t820`; `requires` drops
  `Channel9.dll` (our serial code replaces it; neither file is
  committed in `tools/unlock-t820/` any more); payload requires and
  pins unchanged.
- Engine: libusb connection line is a conflict only on Windows;
  connected is not "started" for failure wording until the stub stage,
  so an identity abort reports nothing erased. Six-device allowlist
  re-checked in the unlock path and in catalog validation.
- Nothing else: consent, identity, lock-state, driver fix, prompts,
  unverified completion all stay as the bundled slice built them.

## 8. Validation and claiming hosts

Per host, before `hosts` gains it: mock tests green in CI for that
host's build; connect-only capture on a real Cube (the engine
`--probe` above, which is deliberately not host-gated so this step
is reachable on an unclaimed host); locked-Cube
end-to-end with the owner (erases); already-unlocked no-op via the
engine gate; mid-sequence unplug staging. Locked-unit sequencing is
the owner's call (Windows validation unlocks his Cube; later hosts may
need a second locked unit or connect-only evidence). Until then the
tool is built and tested but no host is newly claimed. The first
locked-unit run follows `docs/unlock-test-plan.md` (pre-flight ADB
verification, go/no-go gates, per-stage contingencies; erasing data
is accepted, bricking or an unrecoverable state is not).
