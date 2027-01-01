# Bootloader unlock integration (Unisoc T820 / RG Cube)

Status: implemented in the installer (engine, CLI and app) on top of this
design, pending device validation. Owner-approved direction (2026-12-23);
owner direction 2026-12-25: prompt the user through the unlock using the
same USB drivers as the firmware installer. Section 9 records what was
built and what remains open.

## 1. Scope

This document specifies how the Thimsy installer would **unlock a locked Unisoc
T820 device** (RG Cube and siblings) so it can then be flashed, and records the
engineering we validated for it.

It covers three things, all of which are the installer's own responsibility:

1. The **policy decision** to support unlocking at all.
2. The **USB driver design** for the device's download mode — the part that was
   the real blocker in practice.
3. The **integration shape**: where an unlock step fits in the installer's
   flow, how lock state is detected, and the consent/wipe UX.

### Explicitly out of scope

This document does **not** describe, specify, or reproduce the bootloader
**exploit** itself — the signature-bypass mechanism, its command/payload
sequence, or how to build it into a flashing tool. The unlock exploit is
treated here as an **external, pre-existing component** obtained from its
public upstreams (see §5). Implementers integrate that component; its internals
are out of scope for this repo's docs by design.

## 2. Background

- The installer already flashes **unlocked** Unisoc devices: it binds a driver
  to the download-mode port and drives `spd_dump` partition-by-partition
  (`flash.rs`, `drivers.rs`).
- A **locked** T820 will not accept unsigned/foreign firmware, so it must be
  **bootloader-unlocked once** before a Thimsy install. Today that is a
  separate, manual, third-party step (GammaSqueeze's unlock package) that the
  user runs outside the installer.
- Goal: fold that one-time unlock into the installer so a first-time user has a
  single guided flow, on hardware they own, to install Thimsy.

## 3. Policy decision

The installer's standing rule (`universal_installer.md`) is: *"Thimsy never
ships or automates signature bypasses, BootROM exploits or leaked keys … a
device whose only route needs one of those is guided or unsupported."*

Owner decision (2026-12-23): **override that rule for the T820 unlock.** The
T820's only unlock route is such an exploit, and supporting it is required for
the installer to be first-time-usable on the project's primary device. The
unlock remains:

- **Opt-in and gated** — only offered when the device is detected as locked and
  the user is doing a first-time install.
- **Consented** — a single explicit confirmation that it **erases the device**
  (see §6), never silent or automatic.
- **Sourced from public upstreams** — the exploit component is referenced, not
  authored in this repo (§5).

This decision should be reflected by amending the "Unlock" row in
`universal_installer.md` for the Unisoc T820 family from *guided* to
*automated (exploit component from upstream)*.

## 4. Driver design (the real blocker)

This is where every practical failure lived, and where the reusable work is.

### 4.1 The download-mode port

In download mode the device enumerates as **USB `1782:4d00`** ("Unisoc download
mode"). `spd_dump` reaches it through **one of two** drivers:

- **sprdvcom** — Unisoc's own serial driver ("SPRD U2S Diag"), a COM port. This
  is the driver the installer already uses for flashing, via the patched
  `spd_dump`'s serial/`Channel9.dll`/plain-serial transports
  (`tools/spd_dump.patch`). **No WinUSB required.**
- **WinUSB** — a libwdi/Zadig-installed WinUSB binding, used by libusb-based
  builds of `spd_dump`.

`drivers.rs` already treats a port as usable if it carries **either** sprdvcom
**or** a WinUSB-only inf (`inf_is_unisoc_for` / `inf_is_winusb_for`).

### 4.2 The flapping failure (diagnosed and fixed)

On the test machine, **two leftover libwdi WinUSB infs** (`oem100`/`oem102`)
were installed for `1782:4d00` **alongside** sprdvcom. With both matching the
same hardware ID, Windows **oscillated between them** on each enumeration,
leaving the device in a `problem 18` ("reinstall") state intermittently.

Observed consequences:

- The audible **"USB cycling every second"** was this driver re-binding, **not
  the device resetting.**
- `spd_dump` would open the port and then fail the first bulk write
  (`usb_send failed (0/8)`), or the serial write would time out
  (`error 121`), because the binding changed under it.
- The installer's own detection (`nusb::list_devices()` in `detect.rs`) saw the
  device drop in and out, so it **could not reliably find the device.**

**Fix:** remove the competing WinUSB infs so **only sprdvcom matches**
`1782:4d00`. After removal the port bound sprdvcom cleanly (status OK), the
flapping stopped, and a stable serial connection was achieved
(`connected through Unisoc's driver (COMx, Channel9.dll)`).

**Implication for the installer:** before using the port it should ensure a
**single** usable driver is bound and actively remove/disable a competing one,
rather than assuming "a matching inf exists" is sufficient. A `driver:ensure`
that detects and resolves a two-driver conflict is the robust behavior.

### 4.3 The BootROM timing window

Independently of drivers, the T820 BootROM presents only **briefly (~1 s)** per
cycle unless a tool immediately begins loading, and Windows PnP polling is far
too slow to catch it. Two techniques made capture reliable:

- **Pre-arm, then fresh-plug:** start `spd_dump --wait N` *first*, then power
  the device fully off, hold the download key, and plug in. The tool catches
  the **first** BootROM appearance before the cycling begins. Plugging in and
  *then* starting the tool misses that first window and only sees the cycling.
- **`keep_charge 1`:** keeps the device alive during the exchange (the installer
  already passes this in `spd_invocation`).

### 4.4 Driver choice per tool

The driver requirement follows the **tool**, not the device:

| Tool | Transport | Driver needed |
|------|-----------|---------------|
| Installer's patched `spd_dump` | serial (`Channel9.dll` / Windows serial) | **sprdvcom** (no WinUSB) |
| A libusb-based `spd_dump` build | libusb | **WinUSB** (Zadig/libwdi) |

The installer should standardize on **its own serial build + sprdvcom** for
consistency with flashing, so a single driver serves both unlock and flash and
no WinUSB swap is ever needed. (A libusb build + WinUSB is a valid alternative
but introduces the two-driver conflict in §4.2 unless sprdvcom is removed.)

## 5. The exploit component (external, referenced)

The unlock requires a `spd_dump` command that performs the T820 signature
bypass. That command is **not** in the installer's current serial build (which
derives from `ilyakurdyukov/spreadtrum_flash`); it exists in the public
upstreams below. Integration means obtaining the exploit-capable tool from
these sources — **this repo does not reproduce the exploit's design or
implementation.**

- **TomKing062/spreadtrum_flash** — a `spd_dump` fork that carries the
  unlock command.
- **TomKing062/CVE-2022-38694_unlock_bootloader** — the generators and the FDL
  payload files for the T820 unlock.
- **GammaSqueeze's published unlock package** — the prebuilt tool + FDL set
  currently used manually (the `UnlockBootloader` folder).

The CVE identifier (CVE-2022-38694) and these upstreams are the canonical
references; the FDL/payload binaries are consumed as-is from the published
package.

**Open build task (left to the implementer):** producing a single tool that has
both the serial transport (so it uses sprdvcom, §4.4) and the exploit command.
That is a merge of the two public sources. It is **not** specified here.

## 6. Installer integration shape

1. **Lock-state detection.** Decide locked vs unlocked before offering unlock —
   e.g. from `getvar`/vbmeta device-state in the pre-flash probe, or the boot
   state the device reports. Only offer unlock when locked.
2. **Catalog.** Add an `unlock` step to the T820 family entry, gated on the
   locked state, ordered before `download_mode`/flash.
3. **`driver:ensure`** `{ usb: 1782:4d00, driver: <installer serial driver> }`,
   resolving any two-driver conflict (§4.2) first.
4. **Consent & warnings (mandatory, single confirmation):**
   - Unlocking **erases all data** (factory reset) — explicit, up-front.
   - The device shows a **permanent unlock warning at every boot** afterward.
   - Back up ROMs/saves/BIOS first.
5. **Run** the unlock via the exploit component (§5), using the pre-arm +
   fresh-plug + `keep_charge` capture technique (§4.3). Surface progress and a
   clear success/failure result.
6. **After unlock:** the device reboots and wipes; on the next boot proceed into
   the normal flash flow.
7. **`driver:restore`** if the port's driver was changed for the unlock
   (not needed when standardizing on sprdvcom per §4.4).

## 7. Validation status

Proven on the test machine (2026-12-23):

- sprdvcom binds `1782:4d00` cleanly after the competing WinUSB infs are removed.
- The installer's serial `spd_dump` build (serial transport) **connects** to the
  device over sprdvcom (`Channel9.dll`, COMx) with the pre-arm + fresh-plug
  technique — no `usb_send 0/8`, no `error 121`.
- Driver flapping, previously seen as "USB cycling," is eliminated by the
  single-driver fix.

Not yet done:

- A tool that has **both** serial transport and the exploit command (§5) — the
  serial build lacks the command; the libusb build that has it needs WinUSB.
- An actual end-to-end unlock run and the subsequent flash.

## 8. Open questions

- **Bundle vs guide the exploit component.** Ship the exploit-capable tool with
  the installer, or fetch/guide it from upstream at unlock time? Licensing of
  the upstream sources must be checked before bundling.
- **Driver standardization.** Confirm the serial build + sprdvcom is the single
  supported driver path for both unlock and flash (recommended, §4.4).
- **Lock-state detection** signal(s) that are reliable across the T820 family.
- **Family coverage.** Which other T820 devices (RG556, RG406H/V, RG476H, RG
  Slide) share the exact unlock inputs.

---

🤖 Generated with [Claude Code](https://claude.com/claude-code)

## 9. Implementation status (2026-12-26)

Built, following the three-round design review of this document:

- **Catalog** (`guides.unlock`): `method` (`fastboot` | `spd-t820`,
  required iff `route: automated`), `hosts`, `wait_seconds` and the
  external `component` (`file`, optional `sha256` pin, `args` with
  `{wait_seconds}` / `{component_dir}` / `{device}` placeholders, and
  `requires` companion files that must sit beside the exe), all
  validated in `catalog.rs`: unknown route/method refused, `spd-t820`
  requires `flash.method: spd`, a fastboot unlock on an spd device is
  refused (the route hazard), guided/none carry no executable parts.
  The RG Cube is `automated` / `spd-t820` / Windows-only; siblings stay
  guided. Guided steps remain the fallback on other hosts.
- **Driver conflict detection and fix** (`drivers.rs`): published infs
  for `1782:4d00` are classified sprdvcom-only / WinUSB-only / both /
  neither (`drivers` status `conflict` for the middle two). With the
  user's explicit consent (app checkbox / `--consent-driver-fix` /
  `drivers --install --fix-winusb`) and one administrator prompt, WinUSB
  packages scoped strictly to Unisoc hardware IDs are deleted
  (`pnputil /delete-driver oem*.inf /uninstall /force`, stale instances
  included), Unisoc's driver is installed if absent, Windows re-scans,
  and the store is re-read: sprdvcom alone must remain. A package shared
  with non-Unisoc devices is never removed. Nothing is removed silently;
  a declined prompt or a failed stage is a named refusal. Neither
  installs the bundled Unisoc package as flashing does, then re-checks.
  Flashing refuses the flapping conflict instead of starting.
- **Engine flow** (`unlock.rs`): six-T820-device allowlist (catalog
  validation refuses `spd-t820` on any other device; the unlock path
  re-checks), host check, lock-state gate (locked /
  already-unlocked success-noop / unknown refuses), engine-side erase
  consent bound to the selected device (its name/id, or the connected
  unit's USB serial), workspace lock, exactly-one
  download-mode device, and pre-arm prompt (naming the model, with the
  download-mode-can't-tell-models-apart warning) then plug-in. The
  tool has no confirmation prompt, so refusals happen before launch
  or at its pre-stub identity gate (BootROM `VER` must be exactly
  `"SPRD3"`; generic across Unisoc chips, so the confirmed selection
  carries the residual mistaken-device risk — see
  `docs/native-unlock-tool.md` section 1);
  staged errors distinguish "nothing was erased" (never reached the
  stub stage, identity aborts included)
  from "may already be erased but isn't flashed yet" (stub stage
  reached), and a clean exit is `unlocked_unverified` — the tool
  prints no lock-flag signal — confirmed by the user on screen after
  the reboot and wipe prompt. `--dry-run` shows the tool invocation.
- **Component boundary**: the unlock tool is the published
  UnlockBootloader package, bundled with the installer by the owner's
  decision (2026-12-26, knowing the payloads are proprietary and the
  upstream carries no redistribution licence): its files are committed
  under `installer/tools/unlock-t820/` with provenance recorded there,
  shipped in the Windows artifact's `engine/tools/unlock-t820/`, and
  pinned per file by sha256 in the catalog (every payload including
  the `exec_addr` one; a partial pin list refuses the catalog). The
  engine verifies every pin before any device step and reports the
  sha256s; no folder is asked for. A command-line `--component-dir`
  override must match the pins unless `--allow-unpinned-component`
  is explicit. The sequence is the published UnlockBootloader
  package's as inspected on the owner's machine on 2026-12-26
  (`exec_addr ... fdl ... exec`; the catalog's 300 s wait instead of
  the bat's 60 s, because the installer prompts first), run by
  Thimsy's native tool — the package's `spd_dump.exe`/`Channel9.dll`
  are not committed in `tools/unlock-t820/` and nothing loads them
  (payloads only; the flashing copies are separate). It asks no
  confirmation and prints no lock-flag signal; a WinUSB connection
  line, if one appears, is stopped and reported after the fact.
- **App**: the unlock screen prompts through consent (erase + permanent
  boot warning, naming the device; a separate named-model checkbox —
  the device being plugged in is the selected T820 model, since
  download mode can't tell Unisoc models apart; driver-fix consent
  when a conflict is detected), plug-in sequence, progress, and the
  reboot/charging-screen/wipe verification steps; no folder choice.
  Automated devices on a host where their unlock doesn't run get the
  guided steps.
- **Policy**: `universal_installer.md` amended, describing the bundled,
  hash-pinned component and the consented driver fix.

Still open:

- **Device validation** (owner + Cube): one locked Cube end-to-end over
  sprdvcom with the bundled component, one already-unlocked re-run, one
  cable-pull mid-sequence. Nothing here has run against a real device
  yet; the tool's actual output wording is unconfirmed, so
  connection/sequence detection is best-effort.
- **Windows driver behaviour** on a machine with both infs (removal,
  re-enumeration, UAC-decline and reboot-required paths) and a clean-VM
  packaged-artifact run: fixture-tested logic, not yet run on Windows.
- **Native tool**: superseded component — Thimsy's own C tool
  (`docs/native-unlock-tool.md`) replaces the package's exe/Channel9
  for all six T820 devices on Linux/macOS/Windows in code, catalog
  `validated: false` for every device and hosts still Windows-only
  until per-device/per-host locked-unit validation.
- **Relock / restore-stock**: not offered; the boot warning is
  permanent while unlocked.
