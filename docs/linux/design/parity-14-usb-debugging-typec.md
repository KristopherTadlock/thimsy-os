# Linux: USB debugging and the Type-C role switch
> Part of the Linux parity plan of 2026-12-20 (plan item 14 of 20). Implemented in this PR (CU-PARITY-14); device checks owed (TEST-PLAN).

## Problem

On Android, Developer Options has USB Debugging and Wireless Debugging, and Toolbox > USB & Docking has the USB Controller Switch. On Linux none of the three rows shows. A developer with an ARC has no switch in Nano for a shell on the device: dev images start SSH at boot, and release images ship SSH off with no Nano row to turn it on.

Evidence on linux-next 6355ac24:

- The rows are shared Nano code: `nano/NanoMenuSettingsTree.cpp:763-766` (global `adb_enabled`, `adb_wifi_enabled`) and `:708-709` (`persist.gammaos.usbcontrollerswitch`, default `false`); XMB copy at `nano/NanoMenuPS3Menu.cpp:10237`. Wireless Debugging may turn on only on a joined Wi-Fi network (`nano/NanoMenuSettings.cpp:975-984`, `adbWifiRefused`, which mirrors Android's own switch).
- No Linux fragment supports the keys: `nano/platform/linux/Settings.cpp:284-285` includes `settings.d/usb.inc` by `__has_include`, and the file does not exist.
- The caps are never true: `nano/platform/linux/Capabilities.cpp:157` `Cap::UsbDebugging` is `marker("usb-debugging")`, installed by nothing; `:158` `Cap::UsbRoleSwitch` is `runtimeKey("sys.thimsy.usb.role_switch")` and `:115` `Cap::TypecRole` is `runtimeKey("sys.thimsy.usb.typec")`. Nothing under `linux/` writes either key.
- The gadget is MTP only. `linux/src/thimsy-session/src/core/UsbGadget.h:77` names one FunctionFS function (`kFfsName "mtp"`); `io/UsbIo.cpp:86-103` (`SystemUsbIo::prepare`) builds `configs/c.1` with `ffs.mtp` alone; `core/UsbGadget.cpp:106-108` refuses any `usb.gadget.role` but `peripheral`. The session publishes `sys.thimsy.usb.supported` (`UsbGadget.h:60`) as `1` only when `device.json` has a `usb.gadget` block, its UDC exists and the gadget was made (`modules/Usb.cpp:32-47`; `linux/docs/session.md:144`).
- SSH is in every image: dropbear is selected in `linux/configs/fragments/userland.fragment:36`. `board/common/rootfs-overlay/etc/init.d/deferred/D50ssh` starts it at boot when `persist.thimsy.ssh.enabled` is on (default on in dev, off in release) behind `usr/libexec/thimsy/ssh-gate`, which admits only private, link-local and loopback peers. The public default password's hash is `DEFAULT_HASH` (`D50ssh:44`). Nothing restarts SSH when the key changes, and no Nano row sets the key.

What Android does (nano-144 614ef51b):

- USB Debugging. Nano's toggle writes `adb_enabled` with no question of its own. Android's adbd then asks once per computer: NanoPrompt's `adb_usb` type shows "Allow USB debugging?" with the computer's RSA key fingerprint and "Always allow from this computer" (`nano/NanoMenuPrompt.cpp:547-551`). While the port has no gadget, adbd's USB side waits (`NanoMenu::adbUsbTick`, `nano/NanoMenuMtp.cpp:1601-1625`).
- Wireless Debugging. The switch refuses to turn on off Wi-Fi (`adbWifiRefused`, above). On a network it has not trusted, Android asks once: NanoPrompt's `adb_wifi` type shows "Allow wireless debugging on this network?" with the SSID and BSSID and "Always allow on this network" (`NanoMenuPrompt.cpp:541-545`).
- USB Controller Switch. `Cap::UsbRoleSwitch` is true on every firmware device (`nano/platform/firmware/Capabilities.cpp:94`, in the block that returns true), so the row shows everywhere. What the key does is GammaOS's base, which this repository does not carry. Android has no answer for a port that has no role to switch.

Hardware facts for the ARC, from the tree. `linux/board/rk3566/devices/anbernic-rg-arc-{d,s}.json` `usb.gadget`: UDC `fcc00000.usb`, role `peripheral`, cable `extcon`. Its note (ARC-D line 269) says this is a guess from mainline's `rk3566-anbernic-rgxx3.dtsi` (`usb_host0_xhci`, `dr_mode = "peripheral"`, high speed, extcon `usb2phy0`), and "there is no Type-C controller, so the role is fixed". The tree carries no copy of that device tree: `linux/board/rk3566/dts/` holds only the suspend `.dtsi`. The kernel options for the gadget are pinned in `linux/tools/thimsy-import/kernel-critical.d/mtp.conf` (`USB_DWC3`, `USB_DWC3_DUAL_ROLE`, `USB_CONFIGFS`, `USB_CONFIGFS_F_FS` and the rest; DECISIONS CU-W40-D8-1). `mtp_plan.md:10` and `:76` add that the ARC has a second, host-only controller (`usb_host1_xhci`) behind its other USB-C socket. None of this has run on a unit: Phase 0's M0 check (`docs/linux/TEST-PLAN.md:496`: the UDC name, which socket, the extcon cables) is still open, so whether the ARC's port can act as a USB device on Thimsy's kernel is not yet confirmed.

Owner decision (2026-12-20): "Both". USB debugging is SSH over a USB gadget network link, if the ARC's USB-C port can act as a USB device, plus SSH over Wi-Fi. Both are off by default and refuse to turn on until the user has set their own password or an authorized key. This replaces OA-83's adbd for this switch and reverses CU-W40-C9-2 for the two debugging rows.

## Goal

A developer can turn on a shell over the USB cable, and over Wi-Fi, from Developer Options on Linux, off by default and only after setting their own credentials. If the ARC's port cannot be a USB device, only Wireless Debugging shows. The USB Controller Switch is a recorded exception on the ARC.

## Scope

- Confirming the ARC port's device mode (step 1), and the gate that hides USB Debugging if it fails.
- SSH over a CDC NCM link next to MTP, and SSH over Wi-Fi, with the credential rule and Android's per-network question.
- The USB Controller Switch and the Type-C role on the shipped devices: a recorded exception, plus the contract a later device would use.
- `settings.d/usb.inc`, the `usb-debugging` marker, kernel options, tests and docs.

## Not in scope

- adbd (OA-83's choice, replaced by the owner's answer above).
- PTP and RNDIS file-transfer modes (FEATURE-GAPS N-2's other USB modes).
- Android's NanoTypec monitor-role fix (`NanoTypec.h`): it serves DisplayPort over USB-C on the RG Cube. The ARC has mini-HDMI.
- A session-held wake lock while a debug shell is open (see Risks).
- Stay Awake While Charging: plan item 13.

## Proposed fix

### 1. First step: confirm the port can be a USB device

Before any code, run M0's gadget checks on an ARC-D and an ARC-S with the dev image (which builds the MTP gadget): `ls /sys/class/udc` lists `fcc00000.usb`; `cat /sys/class/udc/fcc00000.usb/state` moves to `configured` when a computer is plugged into that socket; the computer enumerates the MTP gadget. Then read the kernel's view of the controller: `/proc/device-tree` for `usb_host0_xhci`'s `dr_mode`, and `dmesg | grep dwc3` for the mode it probed in. Record the results in `device.json`'s `/usb` note (dropping "guess") and in TEST-PLAN.

If the port cannot be a device (no UDC, or nothing enumerates), the `usb.gadget` block comes out of both `device.json` files, so the session publishes `sys.thimsy.usb.supported=0`, and USB Debugging hides through its Cap (below), as File Transfer already does through `Cap::Mtp` (`Capabilities.cpp:114`). Only Wireless Debugging remains, on the ARC-D (the ARC-S has no Wi-Fi). Sections 2 and 3 are then built for Wi-Fi only.

### 2. The USB link (CDC NCM beside MTP)

Gadget (thimsy-session, MIT):

- `core/UsbGadget.h`: a new published key `sys.thimsy.usb.debug` (`off`, `waiting`, `up`) and a read key `persist.thimsy.usb.debug` (`0`, `1`). With debugging on, the plan adds an `ncm.usb0` function next to `ffs.mtp` in `configs/c.1`. The gadget's `idProduct` becomes `0x0104` (Linux Foundation's Multifunction Composite Gadget) while composite, so a computer does not reuse the MTP-only driver binding.
- `io/UsbIo.cpp` `SystemUsbIo::prepare`: makes `functions/ncm.usb0` and links it while debugging is on; the configuration string becomes `MTP + Debug`. A change of `persist.thimsy.usb.debug` while a computer is connected ends the connection and starts a new one (unbind, re-prepare, bind), as a responder restart does today.
- `modules/Usb.cpp`: after the UDC reads `configured` with NCM linked, it brings `usb0` up at a fixed address, `10.73.0.1/30`, and starts BusyBox `udhcpd` on it serving `10.73.0.2` only (config rendered into `/run/thimsy/usb/udhcpd.conf`). No Wi-Fi or router is involved: the cable is the whole network, and a `/30` limits it to the one computer. `linux/board/common/busybox.fragment` selects only the DHCP client today (`CONFIG_UDHCPC=y`, line 13), so the PR adds `CONFIG_UDHCPD=y`. Both stop when the connection ends.
- Kernel: `linux/board/rk3566/linux.d/usb-debug.fragment` with `CONFIG_USB_CONFIGFS_NCM=y`, also pinned in `kernel-critical.d/mtp.conf`.

### 3. SSH, the credential rule and the gates

- A new session module, `modules/Debug.cpp`, owns D50ssh at runtime. It runs `D50ssh start` when either `persist.thimsy.usb.debug` or `persist.thimsy.ssh.enabled` turns on, and `D50ssh stop` when both are off.
- `ssh-gate` learns the interface rule. It reads `TCPLOCALIP` (set by BusyBox tcpsvd; an IPv4 address may arrive as `::ffff:10.73.0.1`, which the gate already unwraps for peers). A peer on `10.73.0.0/30` is admitted only while USB debugging is on; any other private peer only while `persist.thimsy.ssh.enabled` is on and the joined network is trusted (below). Turning on USB debugging alone never opens SSH on Wi-Fi.
- Wireless Debugging is `persist.thimsy.ssh.enabled`, D50ssh's existing switch. The shared `adbWifiRefused` rule applies unchanged.
- Android's per-network question, matched. When Wireless Debugging is on and the joined network's BSSID is not in the trusted list (built: `/storage/.config/thimsy/ssh/wifi_trusted`, root's, one BSSID a line, because a store key holds only five), the Debug module writes a NanoPrompt request of type `adb_wifi` with the SSID and BSSID (the session already writes NanoPrompt's files for its toasts, `modules/Battery.h:21-24` and `:80-89`). Allow admits Wi-Fi peers on that network; "Always allow on this network" adds the BSSID to the trusted list. Deny turns Wireless Debugging off. Leaving the network turns it off, as AOSP's AdbDebuggingManager does (framework code not in this repository; confirm against the GammaOS base when a Cube is at hand).
- No confirm on toggling. Android's Nano writes `adb_enabled` with no question of its own, so Linux asks none either.
- The credential rule (owner). Both switches refuse to turn on while root's SSH password is still the public default (`DEFAULT_HASH`) and `/root/.ssh/authorized_keys` is empty. Nano then opens its keyboard to set a password, which the session writes with `thimsy-ssh-passwd` (the hash only, never the text). The session answers a new request `debug:password-set` with `yes` or `no`, so Nano never reads the hash file. Built (review): the session publishes the answer as `sys.thimsy.ssh.credential`, which Nano reads without waiting, and Nano, which runs as `nano`, hands the password over in a new 0600 file of its own folder named by `debug:set-password:<nonce>`; the session pipes it to `thimsy-ssh-passwd --stdin` as root (linux/docs/session.md, "Debugging").
- The one difference from Android: Android's per-computer `adb_usb` question shows an RSA fingerprint. An SSH password login carries no client key to show, so on Linux the password or key the user set is the authorization. Recorded in PARITY.

Nano and settings:

- New `nano/platform/linux/settings.d/usb.inc`:
  `THIMSY_SETTING_IF(UsbDebugging, Global, "adb_enabled", "persist.thimsy.usb.debug", AsIs)` and
  `THIMSY_SETTING_IF(WirelessDebugging, Global, "adb_wifi_enabled", "persist.thimsy.ssh.enabled", AsIs)`.
- `Cap::UsbDebugging` becomes `marker("usb-debugging")` and `runtimeKey("sys.thimsy.usb.supported")`, so the row hides when the port is not a device (step 1).
- A new capability, `Cap::WirelessDebugging` (`NanoPlatform.h`; the firmware answers true). Linux's rule: `marker("usb-debugging")` and `runtimeKey("sys.thimsy.net.wifi")`, a new key that D30net writes `1` when a Wi-Fi interface exists. The ARC-S has no Wi-Fi, so the row hides there. (Since 2026-12-23 the session's Wlan module writes the key and only `0` hides: `Cap::Wifi`, IMPLEMENTATION.md.)
- Marker: `/usr/share/thimsy/features/usb-debugging`, installed by thimsy-session's package once the Debug module ships.
- The help text in `nano/NanoMenuPS3Data.h:343` describes Android's adb. Linux gets its own text ("Log in over SSH with the password or key you set"); the text table gets a per-platform override for `adb_enabled` and `adb_wifi_enabled`.
- `settings_sys_test`'s `AndroidOnlyRowsStayHidden` drops `adb_enabled` and `adb_wifi_enabled`.

### 4. The USB Controller Switch and the Type-C role

- On the ARC there is nothing to switch (see Problem). The session writes nothing to `/sys/class/typec` or `/sys/class/usb_role`, both runtime keys stay unset, and `Cap::TypecRole` and `Cap::UsbRoleSwitch` stay false, so no row shows. This matches `mtp_plan.md`'s safety rule.
- PARITY records the exception: "USB Controller Switch: the ARC's device port has a fixed role and controllers go in its host socket. Android shows the row on every device and has no answer for a port without role switching."
- The contract for a later device, written into `linux/docs/session.md` "Usb" but not built: `device.json` `usb.gadget.role` `otg` with `usb.role_switch` naming `/sys/class/usb_role/<name>/role`; the session publishes `sys.thimsy.usb.role_switch=1` when that file is writable and writes `host` or `device` on `persist.gammaos.usbcontrollerswitch`. A port under `/sys/class/typec` with a writable `data_role` publishes `sys.thimsy.usb.typec=1`.

## Dependencies

- Plan item 13 (Developer options): same category and the same test file; Stay Awake keeps a cable-powered device awake during a debug session.
- Plan item 6 (Hide rows that have no Linux backend): both edit `settings_sys_test.cpp`.
- Plan item 18 (Web browser) and plan item 19 (Keep Running in Background): no code overlap; a debug shell is the easiest way to read their logs on a unit.
- Open PR #108 (File Transfer retry) works on the same USB path; this PR rebases on it.

## Risks

- Root over a cable or Wi-Fi. Anyone with the device and its credentials gets root. The off default, the credential rule and the per-network question are the mitigation; a release image never ships SSH on.
- Linux's idle sleep suspends the device and ends the USB connection (OA-81). A debug shell drops at the Screen timeout unless Stay Awake (item 13) is on and the cable powers the device.
- NCM needs a class driver on the computer. Recent Linux and macOS have one; Windows must be checked on a Windows 11 machine (device check 6).
- `10.73.0.0/30` could clash with a computer's own network. The address is one constant in `UsbGadget.h`.
- A debug change while files are copying restarts the connection and interrupts the copy. Nano's notice says so when a transfer is active (`fileTransferActive()`).
- If step 1 fails, half the owner's answer cannot ship on the ARC; the gate makes that a hidden row, not a broken one.

## Testing

### Host

- `linux/src/thimsy-session/tests/usb_gadget_test.cpp`: the plan with debugging off is unchanged (only `ffs.mtp`, `idProduct` `0x0100`); with it on, `ncm.usb0` is linked and `idProduct` is `0x0104`; a key change while connected ends and restarts the connection.
- `usb_test.cpp`: `usb0` address and `udhcpd` start after `configured` and stop at unplug, through the fake `UsbIo`.
- New `debug_test.cpp` (thimsy-session's CMake test list): D50ssh start and stop follow the two keys; `debug:password-set` answers from a fake hash file; an untrusted network writes one `adb_wifi` request; Deny clears `persist.thimsy.ssh.enabled`; Always allow adds the BSSID.
- `linux/tests/test_rcs.py` (the D50ssh and ssh-gate section at `:2094`): ssh-gate admits `10.73.0.2` only with USB debugging on, and a Wi-Fi peer only with `persist.thimsy.ssh.enabled` and a trusted network.
- `nano/platform/linux/tests/settings_usb_test.cpp` (via `tests/mk.d/usb.mk`): both keys map to their properties; USB Debugging hides without the marker or with `sys.thimsy.usb.supported=0`; Wireless Debugging hides without `sys.thimsy.net.wifi`.
- `capabilities_test.cpp` and `settings_test`'s `EveryCapHasALinuxRule`: the new `WirelessDebugging` rule and the two-condition `UsbDebugging` rule.
- `linux/tests/test_defconfig.py`: no target selects adbd, and the NCM option is present for rk3566.

### Device (RG ARC-D / ARC-S)

1. The port's device mode (section 1): `/sys/class/udc` lists `fcc00000.usb`, the state reaches `configured` with a computer, MTP enumerates, and `dr_mode` and dwc3's probe log are recorded. If this fails, skip checks 3, 4, 6 and 7 and confirm the USB Debugging row is absent.
2. Release image: Developer Options shows USB Debugging off; `ssh root@10.73.0.1` from a computer on the cable fails.
3. Turn USB Debugging on with the default password: Nano asks for a new one; after it is set, the switch turns on.
4. Linux computer on the data socket: a new network interface gets `10.73.0.2`; `ssh root@10.73.0.1` logs in with the new password; File Transfer still lists the drives.
5. ARC-D on Wi-Fi: with only USB Debugging on, SSH to the Wi-Fi address is refused; turning Wireless Debugging on asks "Allow wireless debugging on this network?"; after Allow, SSH works; after Deny, the switch is off.
6. Windows 11 and macOS: both functions appear; record whether NCM needs a driver.
7. Turn USB Debugging off: the interface goes away and MTP reconnects.
8. ARC-S: USB Debugging shows (if check 1 passed), Wireless Debugging does not.
9. Both devices: no USB Controller Switch row; a pad in the host socket works in a game.

## Acceptance criteria

- [ ] Device check 1 is recorded, and `device.json`'s `/usb` note no longer says "guess".
- [ ] `settings.d/usb.inc` exists with the two rows; `Cap::UsbDebugging` needs `sys.thimsy.usb.supported`; `Cap::WirelessDebugging` added with a firmware answer of true.
- [ ] The session builds an NCM function beside MTP only while `persist.thimsy.usb.debug` is 1, at the fixed address.
- [ ] ssh-gate's interface and trusted-network rules and the Debug module's D50ssh control are in, with tests.
- [ ] Turning a row on refuses the default password with no authorized key; no extra confirm on toggle.
- [ ] The `adb_wifi` question is sent for an untrusted network, as on Android.
- [ ] No writer of `sys.thimsy.usb.role_switch` or `sys.thimsy.usb.typec` exists for the ARC; PARITY records the exception; `session.md` records the contract.
- [ ] DECISIONS records the owner's "Both" (2026-12-20), replacing OA-83's adbd for this switch and reversing CU-W40-C9-2 for the two rows.
- [ ] Host suites pass (`tests/run.sh cxx`, `tests/run.sh linux`); device checks 1-9 recorded.

## Success criteria

- A developer turns on a root shell over the cable (if the port is a device) or over Wi-Fi from Nano, and both are off on every fresh install.
- Nothing listens for SSH on Wi-Fi unless Wireless Debugging is on and the network is trusted.
- The USB Controller Switch is no longer an unexplained gap: it is a recorded exception on the ARC.

## Open questions

- Settled (owner, 2026-12-20): "Both". SSH over a CDC NCM gadget link beside MTP, plus SSH over Wi-Fi; Developer Options shows both rows on Linux.
- Settled (owner, 2026-12-20): off by default, and neither switch turns on until the user sets their own password or an authorized key.
- Settled (owner, 2026-12-20, same as Android): no confirm on toggle; Android's per-network question for Wireless Debugging; Wi-Fi only while joined to a network.
- Settled (recorded exception): the USB Controller Switch stays hidden on the ARC; Android has no answer for a port without role switching.
- Settled (owner, 2026-12-20): if device check 1 shows the port cannot be a device, the USB Debugging row hides and only Wireless Debugging remains.

None open.

### The whole plan (Linux parity, 2026-12-20, with the owner's answers)
| Item | PR | Design |
|---|---|---|
| 1 | #122 | Linux: first-boot setup finishes |
| 2 | #123 | Linux: ship the full systems list |
| 3 | #124 | Linux: build the light profile's emulator set in release images, and default only to installed emulators |
| 4 | #125 | Linux: launch games and apps from the Quick Menu over a game |
| 5 | #126 | Linux: power-hold menu at home and over a game |
| 6 | #127 | Linux: rows show only where their backend is in the image |
| 7 | #128 | Linux: Quick Resume for RetroArch games |
| 8 | #129 | Linux: volume and brightness bar over a game |
| 9 | #130 | Linux: the Control Center Screenshot tile |
| 10 | #131 | padd: block analog triggers during hotkey chords, and L2/R2 keys for unmerged axis-only pads |
| 11 | #132 | Linux: Button Map for the Flycast and Mupen64Plus standalones |
| 12 | #133 | Linux: turn on monitor modes and charging sounds; no screen lock sounds, as on Android |
| 13 | #134 | Linux: developer options (Stay Awake While Charging, Show Touches, Pointer Location) |
| 14 | #135 | Linux: USB debugging and the Type-C role switch |
| 15 | #136 | Linux: Black Frame Insertion |
| 16 | #137 | Linux: sharp bilinear set once (owner54), after SYNC54 |
| 17 | #138 | Linux: SeedlessDS as the DS emulator |
| 18 | #139 | Linux: a web browser (WPE WebKit with Cog, with tabs) |
| 19 | #140 | Linux: Keep Running in Background |
| 20 | #141 | Linux: per-app Screen Orientation |
| 21 | #142 | SeedlessDS: port the app's own screens to Linux |

Build order: #122, then #127; #123 with #124; #125; #126; #128; #131 and #132; #129, #133 and #130; #138 (SeedlessDS replaces the interim melonDS DS default), then #142; #139; #140 and #141; #134, #135 and #136; #137 once SYNC54 (#110 to #113) has merged. SeedlessDS's Linux code (#138, #142) lands in the owner's SeedlessDS forks; thimsy-os only packages it.

Low-memory devices (Android's cutoff, MemTotal of 1.3 GB or less; the ARC-S): no browser tabs and no Keep Running; going home closes the app.

Left to open PRs, with no new PR:
- Right-stick calibration after the SYNC54 merge: one added commit in the #110 to #113 stack, in which Linux reports the right-stick axes to the shared code (owner's choice, 2026-12-20). Planned, not pushed yet.
- Saturn (#119), the Linux installer (#115 to #118, #120), the CPU Quick Menu hold and text (#97, #100), auto-rotate (#96).

---
_Generated by [Claude Code](https://claude.ai/code)_