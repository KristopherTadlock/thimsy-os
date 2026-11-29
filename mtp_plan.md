# MTP plan: USB file transfer on Thimsy Linux, with the handheld as the MTP device

Status: research and plan (2026-11-29). Not started. Nothing here was built or run on a device. It follows the owner's request that "the Linux build should also support MTP", with the Linux handheld as the MTP device a PC attaches to, and the coordinator's OA-57 (`docs/linux/DECISIONS.md`), which this plan fills in.

Tags: **[V]** checked in this repository's code or in a cited upstream source; **[I]** inferred, to be proven on a device; *(guess)* for anything not checked, and for sizes and times. Paths are relative to the repository root. Upstream sources are numbered `[n]` and listed in section 9, each pinned to a commit or tag where one exists. "ARC" means both the RG ARC-D and the RG ARC-S.

## 0. Short answer

- **Responder:** uMTP-Responder (`umtprd`) 1.8.1, from Buildroot's own `umtprd` package. GPL-3.0+, run as a separate program, so it sits in the image like RetroArch and puts nothing under the MIT tree. It uses FunctionFS through configfs, handles up to 16 storages, sizes above 4 GiB, and storages added and removed while a PC is connected. It is maintained (last commit 2026-11-04). ROCKNIX ships it on RK3566. [V]
- **Hardware:** on the ARC, mainline sets the RK3566's first DWC3 controller (`usb_host0_xhci`, `fcc00000.usb`) to `dr_mode = "peripheral"` with only the USB 2.0 PHY. There is no Type-C controller in the device tree, and ROCKNIX's RK3566 kernel has `CONFIG_TYPEC` off. So the port is a USB 2.0 device port and there is no role to switch. [V] Which of the ARC's two USB-C sockets that is: *(guess: the charging one)*, a Phase 0 check.
- **Kernel:** ROCKNIX's RK3566 config already has everything (gadget, DWC3 dual role, configfs, FunctionFS, the Inno USB2 PHY with extcon). Thimsy pins nine options in `kernel-critical.conf` so they can't drift. [V]
- **Design:** `thimsy-session` (root) owns the gadget and the responder. Nano expresses intent through a new `nanoplat::UsbTransfer` and never touches USB itself (OA-4). Android's MTP code moves into `platform/firmware` unchanged. On by default, as on Android. Offered storages: the boot card's exFAT `games` partition and a card in slot 2, never the data or system partitions.
- **Safety:** nothing writes a Type-C or USB-role file on the ARC. Nano's view of `/sys/class/typec` stays masked, and `Cap::TypecRole` stays false on Linux (the W6 guard). Nothing reads or writes debugfs, unlike ROCKNIX's RK3566 quirk.
- **Release:** recommended for the **Linux v1 release**, with the kernel options in Phase 2a so the alpha's kernel and Phase 0's gadget console already have them. About 13 to 19 days of work *(guess)*.

## 1. What Android does today, and what Linux must match

### 1.1 The Android code (read-only; `nano/NanoMenuMtp.cpp`, `nano/NanoTypec.*`, `nano/nano-typec-guard.sh`)

- **On by default, always MTP.** `usbModeProp()` returns `"mtp"` and ignores any stored mode (`NanoMenuMtp.cpp:139`). `mods/25-usb-mtp.sh` makes MTP Android's own default USB function on a fresh setup, so it applies from boot (`README.md:93`). [V]
- **Applied on every plug-in.** Android resets the gadget on each unplug, so whichever Nano process is up (the home, or the overlay over a game) re-applies MTP each time a computer is connected (`usbModeTick`, `NanoMenuMtp.cpp:368`). Presence comes from `/sys/class/power_supply/usb/online`, with the UDC's `state` (`configured`) as a fallback (`:92`). [V]
- **The "rejig".** MTP is applied as `gammaos-net usb none`, a 1.5 s wait, then `gammaos-net usb mtp` (`:182-184`), because a plain switch linked the function but did not start Android's `MtpService` on the RG DS Plus. It then pins MediaProvider's module process (`com.android.providers.media.module`, which hosts `MtpService`) at `oom_score_adj -1000` (`:191`), and a 3 s watchdog re-applies if the process or the `ffs.mtp` link disappears (`:402-423`). [V] None of this exists on Linux: it works around Android's framework.
- **The responder is Android's.** Nano only picks the USB function; the MTP protocol is `MtpService` in MediaProvider. [V]
- **Storages.** Nano does not choose them. Android's `MtpService` offers the storage volumes Android lists: internal shared storage (`/storage/emulated/0`) and the microSD card *(guess from Android's design: a USB drive is probably not offered; check on the Cube)*.
- **The Settings row.** One action row, Settings > USB & Docking > "File Transfer (MTP)" (`NanoMenuSettingsTree.cpp:689`), which re-applies MTP and shows "A connected computer sees the storage" (`setUsbMode`, `:154`). A `usb_charge` handler exists (`NanoMenuSettingsTree.cpp:1116`), but no row builds it, and the Quick Menu's USB submenu (`buildUsbSubmenu`, `NanoMenuPS3Menu.cpp:2642`) is not reachable: no item opens `QA_USB_MENU`. So Android users cannot turn MTP off. [V]
- **Type-C role handling** (`typecTick`, `NanoMenuMtp.cpp:291`; `NanoTypec.cpp`). This is the RG Cube's monitor fix. When the Cube takes power from a partner that did not negotiate, it writes the PD port's `port_type` to `source` for a moment so that a monitor takes power and DisplayPort comes up. A guard service (`nano-typec-guard.sh`, restarted with `ctl.restart`) writes `dual` back if Nano dies mid-try. It leaves a computer alone for the whole plug-in (`v.host`, from the UDC state, `NanoTypec.cpp:111`), and waits while MTP is being applied (`v.hold`). It only ever writes `port_type`, never DWC3's debugfs `mode`, which panics the Cube's kernel when the controller is suspended (`NanoTypec.cpp:19`). [V]

### 1.2 What the Linux build does today (the hazard to fix first)

- `NanoMenuMtp.cpp` is in `nano/build/sources.txt`'s `[core]`, so Linux compiles it, and `NanoMenu.cpp:4039-4040` calls `usbModeTick()` and `typecStart()` on every loop on Linux too. [V]
- Today nothing binds a gadget on Linux, so the UDC never reads `configured` and `usbModeTick` does nothing. **Once the session binds MTP, it would**: it would see a host, run `gammaos-net usb none` and `mtp` every 5 s (refused by the shell gate; `docs/linux/audit-2026-11-26/inv_shell.md:188`, REF ×3), and scan `/proc` for an Android package. So stage M3 (Nano moves) must land before stage M4 (the session binds), section 7. [V]
- `typecTick` polls `/sys/class/typec`, which thimsy-session masks in Nano's namespace with an empty read-only tmpfs (f4c72f4, step/w6-safety; `linux/docs/session.md`, Nano). On linux-next, `Cap::Mtp` and `Cap::TypecRole` are false on Linux (`nano/platform/linux/Capabilities.cpp`, W6-caps), and the `usb_mtp` row is hidden by `Cap::Mtp` (`NanoMenuSettingsTree.cpp`, `settingsActionAvailable`). **This plan calls these two together "the W6 guard".** [V]

### 1.3 What Linux must match

1. A PC sees the handheld's library as soon as the cable goes in, with no step on the handheld: on by default.
2. It stays up while a game runs, and survives Nano restarting. The session owns it, so this is easier than on Android.
3. The same "File Transfer (MTP)" row, doing the same thing: re-apply now, with the same message.
4. A charger alone never starts anything, and a computer is never interrupted by the Type-C logic.
5. The library drives are offered; nothing else is. Linux has no Android-style internal shared storage worth offering (section 4.4).

## 2. The responder

### 2.1 Options

| | uMTP-Responder (`umtprd`) | cmtp-responder | Ubuntu Touch / UBports `mtp-server` | Android's `MtpService` |
|---|---|---|---|---|
| Licence | GPL-3.0 [8]; Buildroot says GPL-3.0+ [14] | Apache-2.0 [15] | GPLv3 [16] | Apache-2.0 |
| Buildroot 2026.08.2 package | **yes**, `package/umtprd`, 1.8.1 [14] | no [V: Buildroot's package tree] | no [V] | n/a |
| Dependencies | libc, pthreads, librt; kernel headers 3.15 or later [14] | glib-2.0 and **libsystemd** [15] | boost, glog *(from layer-index listings, not checked)*; built on Android's MTP server | Android's framework |
| Kernel interface | FunctionFS through configfs, or GadgetFS [8] | FunctionFS [15] | Android's `f_mtp` gadget, not in mainline [16] | `f_mtp` or FunctionFS |
| Storages | up to 16; `ro`, `rw`, `removable`, `notmounted`, `locked`, per-storage `uid=`/`gid=`; add, remove, mount and unmount while running, each sending the MTP StoreAdded or StoreRemoved event to the PC [9][12] | *(not checked)* | *(not checked)* | Android's volumes |
| Files over 4 GiB | yes: 64-bit offsets (`_FILE_OFFSET_BITS 64`) [10], 64-bit sizes, and `0xFFFFFFFF` in ObjectInfo for sizes from 4 GiB, as the MTP spec asks [11]. Sending a file over 4 GiB from the PC: *(guess that it works; test)* | *(not checked)* | *(not checked)* | yes |
| Maintenance | active: last commit 2026-11-04; tag 1.8.1; 244 stars [8] | last commit 2024-02-15 [15] | Ubuntu Touch only; UBports itself moved mainline devices to uMTP [16] | n/a |
| Used on handhelds | ROCKNIX (1.6.8, on RK3566 among others) [6]; JELOS before it (the script's copyright line, [5]) | none found | none found | Thimsy Android |

Not a responder, but considered: USB mass storage (`CONFIG_USB_CONFIGFS_MASS_STORAGE`, which ROCKNIX's kernel has [4]). The PC then owns the block device, so the handheld would have to unmount the games partition (and Nano would lose its library) while the cable is in, and two writers on one filesystem corrupt it. MTP is file-level: the handheld's own kernel does every write, so the filesystem is never shared (section 4.5). Rejected.

### 2.2 Choice: uMTP-Responder 1.8.1 from Buildroot

- cmtp-responder needs libsystemd, and Thimsy Base has no systemd (D1); it has also not changed since February 2024. `mtp-server` needs Android's out-of-tree gadget. Android's `MtpService` needs Android. That leaves uMTP. [V]
- **Licence fit (D6, with I5, I9 and I41).** `umtprd` is a separate program the session starts, not linked into anything Thimsy writes, so the MIT tree (`linux/`, `libthimsy/`) and Nano's Apache-2.0 tree are unaffected. It comes from Buildroot's own package, so `make legal-info` saves its source and licence like any other package, and the image already carries GPL-3.0 programs (RetroArch). If Thimsy ever patches it, the patches go in `linux/gpl/patches/umtprd/` with an SPDX `GPL-3.0-or-later` line, as I9 allows for RetroArch's. [V] The configuration file the session writes is Thimsy's (MIT). GPL-3.0 section 6 asks for "Installation Information" when the program ships in a consumer device [27]; a Thimsy card can be rewritten by its owner and nothing is signed or locked, so the public source tarball (I41) is enough *(guess at the legal reading, not legal advice; the same already holds for RetroArch)*.
- **Version.** Buildroot 2026.08.2 (`linux/build.sh:57`) has 1.8.1 [14]; ROCKNIX ships 1.6.8 [6]. Upstream master has drop-in config files after 1.8.1 [8], not needed here.
- **What to configure.** `-conf <path>` takes a config file outside `/etc` [13] (the root is EROFS, read-only). `sync_when_close 0x1` flushes each file when its transfer ends [9], so a cable pulled after Windows says "done" loses nothing. `loop_on_disconnect 1` keeps it running across unplugs, as ROCKNIX does [6]. It is built without SuperSpeed descriptors by default [10], so the gadget's `max_speed` must be `high-speed`, which ROCKNIX found the hard way [5]. Its command channel is a POSIX message queue, `/umtprd`, mode 0600 [12], so only its own user and root can send commands.
- **Windows binding.** uMTP declares interface class 6/1/1 (still image) and the interface string "MTP" [9]; it sends no Microsoft OS descriptors [V: no `MSFT` or `0xEE` in `src/usb_gadget.c`]. Windows' MTP driver should bind by class *(guess; ROCKNIX's users do use it from Windows, but test Windows 10 and 11, macOS with OpenMTP or Android File Transfer, and Linux with libmtp/gvfs)*.
- **Performance.** The ARC's device port is USB 2.0 high speed (section 3.1), 480 Mbit/s. ROCKNIX measured 30 to 36 MB/s for network gadgets on an RK3326 [5]. Expect uMTP at 15 to 30 MB/s on RK3566 *(guess)*, also bounded by the card's write speed. Measured in Phase 0 (M0).

## 3. Kernel and gadget side on RK3566 (mainline)

### 3.1 The ARC's USB ports

- The ARC-D and ARC-S device trees both include `rk3566-anbernic-rg-arc.dtsi`, which includes `rk3566-anbernic-rgxx3.dtsi` [2]. No ARC file touches USB [V: no USB node in the three ARC files].
- `rgxx3.dtsi` sets `usb_host0_xhci` to `dr_mode = "peripheral"` with only `usb2phy0_otg`, under the comment that the port "works as a peripheral (and not a host or OTG port)" [1]. In the SoC file that node is `usb@fcc00000`, a `snps,dwc3` controller whose default is `dr_mode = "otg"` [3]. So the device port is the first DWC3 at USB 2.0 only, and its UDC is named `fcc00000.usb` *(guess at the exact name: DWC3 names its UDC after the device; ROCKNIX's log line "dwc3 fcc00000.usb" [5] supports it)*.
- `usb_host1_xhci` (the second DWC3, host only, with the USB 3 combo PHY) and the EHCI/OHCI pair are host ports [1]. Reviews say the ARC has two USB-C sockets, one for data and one for charging [28]. Which socket is wired to `fcc00000.usb`: *(guess: the charging one, as on Anbernic's RG353 family; Phase 0 check)*.
- **No Type-C controller.** The ARC's tree has no FUSB302, HUSB311 or other TCPC node, and the PMIC (RK817) handles charging only (`rk817_charger`, [2]). ROCKNIX's RK3566 kernel has `# CONFIG_TYPEC is not set` and `CONFIG_USB_ROLE_SWITCH=y` [4]. So on the ARC there is no `/sys/class/typec` and, with `dr_mode = "peripheral"`, no USB role switch to write. [V for the ARC device trees and ROCKNIX's config; I for the running kernel]
- **Cable type.** The Inno USB2 PHY driver does BC1.2 detection and reports `SDP`, `CDP` or `DCP` through extcon [20]. An SDP or CDP is a computer or a hub port; a DCP is a charger. ROCKNIX's script reads the same cables and gets a uevent on each change [5][7]. [V]

### 3.2 Kernel options for `linux/tools/thimsy-import/kernel-critical.conf`

All built in (`=y`): nothing on the Thimsy Base loads modules on hotplug (the file's own Panfrost note). ROCKNIX's RK3566 config (7.3.5) already has every one of them [4], so the check only pins them. New `[RK3566]` lines, each with its reason:

| Option | Why | ROCKNIX RK3566 [4] |
|---|---|---|
| `CONFIG_USB_GADGET=y` | the gadget core | `=y` |
| `CONFIG_USB_DWC3=y` | the controller | `=y` |
| `CONFIG_USB_DWC3_DUAL_ROLE=y` | **not** `USB_DWC3_GADGET`: the second DWC3 is the host port, and gadget-only mode drops host support for both [19] | `=y` |
| `CONFIG_PHY_ROCKCHIP_INNO_USB2=y` | the device port's PHY and its charger detection; depends on `EXTCON` [20] | `=y` |
| `CONFIG_EXTCON=y` | SDP, CDP and DCP from the PHY | `=y` |
| `CONFIG_CONFIGFS_FS=y` | the session mounts it; `USB_LIBCOMPOSITE` selects it [18] | `=y` |
| `CONFIG_USB_CONFIGFS=y` | gadgets made through configfs [18] | `=y` |
| `CONFIG_USB_CONFIGFS_F_FS=y` | FunctionFS, which uMTP uses [18] | `=y` |
| `CONFIG_USB_F_FS=y` | selected by the line above [18]; pinned so a fragment cannot make it `=m` | `=y` |

Not pinned: `CONFIG_TYPEC` (other RK3566 devices may need it, section 4.7), `CONFIG_USB_FUNCTIONFS` (the legacy `g_ffs` gadget, not used), `CONFIG_USB_GADGET_VBUS_DRAW` (legacy gadgets only *(guess)*). `CONFIG_DEBUG_FS=y` stays as ROCKNIX has it [4], but nothing Thimsy ships mounts or reads debugfs (section 4.7). Phase 0's USB gadget console (`linux_handheld_plan.md` §9.2, open question 13) needs the same options plus `CONFIG_USB_CONFIGFS_ACM` in dev images only.

### 3.3 The configfs gadget

The session builds one gadget, `/sys/kernel/config/usb_gadget/thimsy`, following the kernel's configfs steps [22], close to ROCKNIX's `prepare_usb_mtp` [5]:

```
mount -t configfs none /sys/kernel/config          (once)
mkdir usb_gadget/thimsy
  max_speed      high-speed      (uMTP has no SuperSpeed descriptors [10]; the DWC3 is SuperSpeed-capable [5])
  bcdUSB 0x0200  bDeviceClass 0  (per interface)
  idVendor/idProduct             (below)
  bcdDevice                      the release, 0xYYMM
  strings/0x409: manufacturer "Thimsy OS", product <device.json model name>, serialnumber <below>
  configs/c.1: MaxPower 500, bmAttributes 0xC0 (self powered), strings/0x409/configuration "MTP"
  functions/ffs.mtp, linked into configs/c.1
mount -t functionfs mtp /run/thimsy/usb/ffs -o uid=<responder uid>,gid=<gid>   (FunctionFS takes uid, gid and modes [21])
umtprd -conf /run/thimsy/usb/umtprd.conf             (it writes its descriptors into ep0)
echo fcc00000.usb > UDC                              (bind; echo "" > UDC unbinds [22])
```

- **USB ids.** Recommended: `1d6b:0100` ("PTP Gadget", Linux Foundation [24]) for the alpha and Phase 0, as ROCKNIX does [5][6]; the kernel's own FunctionFS gadget uses `1d6b:0105` [25]. These ids belong to the Linux Foundation's kernel gadgets; no published rule found that lets a distribution use them in a product *(guess that it is tolerated, given ROCKNIX)*. For v1, request a free product id under pid.codes' vendor id `0x1209`, which grants ids to open-source projects with a public repository and a LICENSE file [26]; Thimsy qualifies. Never Rockchip's or Anbernic's vendor id: they are not Thimsy's to use. Windows binds the MTP driver by class, not by id *(guess; section 2.2)*, so a later id change only makes Windows see a new device once.
- **Serial number.** A hash of the unit serial (`/run/thimsy/unit-serial`, per_device_config_plan.md phase 1), so Windows keeps one identity per unit across plugs without the raw chip serial going to every PC *(design choice)*.

## 4. Design

### 4.1 The platform layer (OA-4)

A new intent-named interface in `nano/NanoPlatform.h`, declared in the commit that moves the code (the header's rule):

```cpp
// --- UsbTransfer (mtp_plan.md) -------------------------------------------------------------
// File transfer to a computer over USB: the handheld is the USB device, the computer browses the
// library. The firmware's is NanoMenuMtp.cpp's usbModeTick and its helpers, moved; Linux's asks
// thimsy-session and reads its state; the host's records what was asked.
class UsbTransfer {
 public:
    virtual ~UsbTransfer() = default;
    enum class Link { Unplugged, Charger, Connecting, Connected, ChargingOnly, Failed };
    // Keeps transfer up while a computer is connected. Render thread, once a loop; never blocks.
    virtual void tick() = 0;
    // The Settings row: apply file transfer now (Android: setUsbMode("mtp")).
    virtual void applyNow() = 0;
    // For the hint line, the status icon and the idle-sleep rule. Any thread.
    virtual Link link() const = 0;
};
```

- **Android (`platform/firmware/UsbTransfer.cpp`):** `usbModeTick`, `usbApplyAsync`, `setUsbMode`, `usbMode`, `mtpUsbOnline`, the media-module pinning and the watchdog move here unchanged, with their members leaving `NanoMenu.h` (OA-11's rule). `typecStart`/`typecTick` move beside them behind `Cap::TypecRole`, because `v.hold` reads the USB apply state; `NanoTypec.cpp` (pure, host-tested) stays shared. An `android-surface:` commit, cherry-picked after the AOSP build (OA-36). `NanoMenu.cpp:4039-4040` becomes `platform.usb->tick()` plus, where `has(Cap::TypecRole)`, `platform.typec->start()`.
- **Linux (`platform/linux/UsbTransfer.cpp`):** `tick()` reads `sys.thimsy.usb.state` (section 4.2), nothing else; `applyNow()` writes the `usb:mtp` request; `Cap::Mtp` answers true only when the session publishes `sys.thimsy.usb.supported=1`. No sysfs, no command, no `/proc`.
- **Host (`platform/host/FakeUsbTransfer.cpp`):** records requests and plays back a scripted link state, for the scenarios in section 8.

### 4.2 `thimsy-session` owns the gadget and the responder (OA-27 to OA-30)

Nano runs as user `nano` (OA-27) and cannot write configfs or mount FunctionFS. The session (root) does both, as it already does mounts and, under OA-30, the Wi-Fi and Bluetooth scripts. New parts, in the session's existing split:

- **`src/core/UsbGadget.{h,cpp}` (pure, host-tested with the fake clock):** a state machine from inputs (the extcon cable: none, SDP, CDP, DCP; the UDC `state`; `volumes.json`'s drives; the user's request; sleep) to actions (build, bind, unbind, start or stop the responder, add or remove a storage) and the published state. It also renders `umtprd.conf` from the drives.
- **`src/io/UsbIo.{h,cpp}`:** configfs and FunctionFS (section 3.3), the extcon uevents (already in the session's uevent stream), `/sys/class/udc/<udc>/state` [23], starting `umtprd` and sending it `-cmd:addstorage` and `-cmd:rmstorage` [8][13].
- **The responder's process.** `umtprd` runs as `nano` (uid and gid 1000) once OA-27 lands, with no extra groups, no capabilities and `no_new_privs`, in the same namespace NanoJail gives Nano (the eMMC masked). It can then reach nothing Nano cannot already reach, and files a PC writes are owned by `nano` (exFAT and vfat get `uid=1000,gid=1000` from L1 of nonroot_nano_plan.md; ext4 drives are idmapped to `nano` by OA-29). Until OA-27 lands it runs as root inside that namespace, like Nano today. The FunctionFS mount is given to its uid [21]. The session supervises it like padd: restart on exit, with a back-off.
- **When.** Deferred until Nano's first frame, like `D10cards`, so it costs the 3 s boot target nothing (D5). A cable already in at boot gets MTP a second or two after the home appears *(guess)*.
- **Binding only with a computer.** The session binds the UDC when extcon says SDP or CDP, and unbinds on unplug or DCP. ROCKNIX found that on RK3566 a gadget bound with no cable fails with "failed to enable ep0out" and then never enumerates, and works around it by reading DWC3's debugfs and toggling `soft_connect` [5]. Binding only on SDP or CDP should avoid the failure without debugfs *(guess; the first Phase 0 check)*. If it does not, the fallback is `soft_connect` [23] driven by the cable state, still never debugfs.
- **Contract additions to `linux/docs/session.md`:**

| Key or verb | Who | Meaning |
|---|---|---|
| request `usb:mtp` | Nano | Apply file transfer now: rebuild and rebind if a computer is connected (the Settings row). `ok`, or `error:unsupported` |
| request `usb:charge` | Nano | Charging only until the cable is pulled. Not offered by any row yet (section 6, Q2) |
| `sys.thimsy.usb.supported` | session | `1` when `device.json` has a `usb.gadget` block and its UDC exists |
| `sys.thimsy.usb.state` | session | `unplugged`, `charger`, `connecting`, `connected` (UDC `configured`), `charging-only`, `failed:<why>` |
| `sys.thimsy.usb.serial` | session | Bumped when a computer disconnects, so Nano can refresh the lists it shows |

- **`device.json`** gets a `usb.gadget` block (`linux/schema/device.schema.json`): `udc` (`fcc00000.usb`), `role` (`peripheral`; the only value implemented, section 4.7), `cable` (`extcon`), `max_speed` (`high-speed`). No block, no MTP: the menu hides the row, as for a device whose MTP is unsafe (the GameMT E6 Max precedent on Android, `multi_device_plan.md:105`).
- **Nano's namespace** also gets `/sys/kernel/config` masked like `/sys/class/typec`, so a root Nano before OA-27 cannot touch the gadget either.

### 4.3 The Settings row

- The existing row, Settings > USB & Docking > "File Transfer (MTP)", shown where `has(Cap::Mtp)`, calling `applyNow()`, with Android's message "A connected computer sees the storage". The category's other rows (USB Controller Switch, DC Dimming Emulation) are Android-only and already hidden on Linux by W6-caps.
- A hint under the row from `link()`: "Connected to a computer", "Charging", or nothing. A small status-bar icon while connected is a later nicety *(design choice)*.
- No off switch, as on Android (OA-57: "as on Android"). Section 6, Q2.

### 4.4 The storages offered, and OA-56's attach model

- **Offered:** each drive in `volumes.json` with `state` `mounted` that is (a) the boot card's `games` partition (`boot_disk` true; I44's default library drive), or (b) a card in slot 2 (`kind` `sd`, `boot_disk` false). `read_only` drives are offered `ro`; the rest `rw`. Both are marked `removable`. [design, from OA-57]
- **Never offered:** the data partition (`/storage`, holding Nano's state, the device's local set and `/storage/emulated/0`), the boot card's `uboot`, `boot` and `root` partitions, the eMMC, drives in `checking`, `check_failed`, `mount_failed`, `unsupported`, `no_id` or `duplicate` state. The session's drive policy already never lists the system partitions, so they cannot reach the list by mistake. [V: `linux/docs/session.md`, Drives]
- **Names on the PC:** the drive's label when it has one, else "Game card" for the boot card's partition and "SD card" for slot 2 *(design choice; section 6, Q5)*.
- **OA-56 fit.** OA-56's prompt ("Use the files on this storage device?") decides whether Nano uses a card's settings and game lists; it is about Nano's view, not about the files. MTP offers every mounted library drive whatever the answer, because copying ROMs to a card the user said No to is still a normal thing to do. The device's own local set is never offered (OA-56: local is never touched by a card, and here not by a PC either). The answer is not changed by MTP, and MTP never triggers the prompt.
- **A card inserted while a PC is connected:** once mounted, the session sends `addstorage`; uMTP sends StoreAdded [12] and the PC shows it.
- **A card removed while a PC is connected:** the session sees the removal uevent, sends `rmstorage` first (uMTP sends StoreRemoved [12]; the PC drops it), then detaches the mount (`umount -l`, as today). A transfer in progress fails on the PC with an error, and the half-written file stays on the card, where the next insert's `fsck.exfat -p` (always run) cleans the filesystem. Nothing can land on the device instead: the empty mount point is immutable (`chattr +i`, `linux_handheld_plan.md` §7.3), so a late write fails. [V for the existing rules; I for uMTP's behaviour under a lazy unmount]
- **Eject from Nano (`eject:<id>`):** the session removes the storage from uMTP before unmounting, so uMTP's open files do not make every eject fail with "busy".
- **The boot card itself** cannot be removed while running (the root is on it).
- **USB drives** on the ARC's host port are not offered in the first release, matching OA-57's list and, probably, Android *(guess)*. Section 6, Q4.

### 4.5 Concurrent access with Nano

- MTP is file-level: every write goes through the handheld's own kernel and filesystem driver, so a PC copying files while Nano reads or writes others cannot corrupt the filesystem. This is the difference from USB mass storage. [V, by design]
- Knulli warns that MTP corrupted users' filesystems when "more than one writing process" ran at once and plans to remove it [17]. Their responder is not named, nor is the cause beyond that *(guess: unclean removal or an exFAT driver bug rather than MTP itself)*. Thimsy's mitigations: `sync_when_close` [9]; exFAT mounted `dirsync` (`linux/docs/session.md`); `fsck.exfat -p` on every insert; the stress test in section 8.
- **What can still clash is one file**: the PC overwriting `gamelist.xml` while Nano saves it, or a game launched from a ROM still being copied. The same is true on Android today. Mitigations: Nano writes its own files by temp file and rename where it already does *(guess at coverage; to list in M3)*; Nano refreshes its lists when `sys.thimsy.usb.serial` changes; no lock-out of the UI while connected *(design choice)*.

### 4.6 Sleep, charging and docks

- **Idle sleep:** Nano's idle timer does not sleep while `link()` is `Connected`, so a long copy is not cut off *(design choice; Android likely behaves the same because its USB stack holds a wakelock while configured, guess)*.
- **Power-key sleep while connected:** allowed. The session's sleep plan gains a step before `sync`: stop uMTP (SIGTERM, so it closes files), unbind the UDC. On wake it re-reads the cable and binds again. The PC sees an unplug and a replug.
- **Charging is not the gadget's business.** The RK817 charger charges from VBUS whether or not the gadget is bound [I]. A PC port (SDP) gives 500 mA by USB 2.0 rules *(guess at the RK817's actual input limit per cable type; measure)*; MTP does not change it. `MaxPower 500` only tells the PC what the device may draw.
- **Docks and hubs.** `usb_c_dock_plan.md` is the RG Cube's (Unisoc T820, DisplayPort over USB-C). The ARC shows pictures over mini-HDMI and its device port cannot be a host, so a dock in that port is a power source (DCP or a PD charger, which presents as DCP to BC1.2 *(guess)*) and nothing starts; a hub between a PC and the ARC passes SDP or CDP and MTP works. Nothing in this plan acts on DisplayPort, PD or roles.

### 4.7 The Type-C role handling and W6 safety

- **On the ARC there is nothing to switch:** peripheral-only, no TCPC, no Type-C class (section 3.1). The session writes only configfs files, the FunctionFS mount, and, if section 4.2's fallback is needed, `soft_connect`. It never writes `port_type`, `power_role`, `data_role`, `/sys/class/usb_role/*/role`, or anything in debugfs. [design]
- **The W6 guard stays:** `/sys/class/typec` masked in Nano's namespace and `Cap::TypecRole` false on Linux. The Android role flipper moves into `platform/firmware` (section 4.1), so on Linux it is not compiled into a running path at all.
- **No debugfs, anywhere.** ROCKNIX's RK3566 quirk reads `/sys/kernel/debug/usb/<udc>/ep0out/transfer_type` [5]. Reading DWC3's debugfs while the controller is suspended panics the kernel on the Cube (`NanoTypec.cpp:19`), and the same risk applies to any DWC3 *(guess that RK3566's DWC3 behaves the same; not to be tested)*. A lint fails the build if any Thimsy file names `/sys/kernel/debug/usb` (section 8).
- **Later devices with roles.** Other families have TCPM ports (`/sys/class/typec/port*/data_role`) or a role switch on a single dual-role port (RK3326). ROCKNIX's rules there: leave roles to TCPM when it owns the port; never switch to host while external VBUS is present ("can fry" a device without CC negotiation); never switch to device while a device is attached to that port as host (a pad or Wi-Fi dongle) [5]. Thimsy's `usb.gadget.role` will grow `tcpm` and `role-switch` values in their own design, following those rules; until then such a device has no `usb.gadget` block and reports MTP unsupported (OA-4: not attempted).

## 5. Risks

| Risk | Likelihood | Effect | Mitigation |
|---|---|---|---|
| The RK3566 ep0 failure (gadget bound with no cable) also hits binding on SDP [5] | medium *(guess)* | no enumeration until replug | Phase 0 check first; `soft_connect` fallback; never debugfs |
| The wrong socket: the device port is the one users plug PCs into least | medium *(guess)* | "MTP does nothing" reports | Phase 0 labels the socket; the hint line and the docs name it |
| Windows does not bind uMTP's class-only descriptors on some versions | low *(guess)* | no device on Windows | host matrix in M0; Microsoft OS descriptors as a small uMTP patch if needed (`linux/gpl/patches/umtprd/`) |
| A file clash between Nano and the PC (section 4.5) | low | one damaged list file | atomic writes in Nano; refresh on disconnect |
| A card pulled mid-copy | medium | a partial file; exFAT left dirty | `rmstorage` first; fsck on insert; immutable mount point |
| uMTP misbehaves under a lazy unmount | low *(guess)* | a stuck responder | the session restarts it; the removal test in section 8 |
| uMTP accepts a name with `/` or `..` from a PC | low *(guess; not checked)* | a write outside the storage | it runs as `nano` in Nano's namespace, so it can reach only what Nano can; a test sends such names |
| Linux Foundation USB ids questioned | low | a rename later | pid.codes id before v1 |
| The shared `usbModeTick` fires refused commands once the gadget binds | certain if M4 lands before M3 | log noise, 5 s churn | stage order (section 7); an E2E check |
| Performance below expectations | medium *(guess)* | slow large copies | measure in M0; buffer sizes in `umtprd.conf` [9]; the card-reader path stays |

## 6. Open questions for the owner

1. **Which release.** Recommended: **Linux v1**, on by default. The kernel options (M1) go into Phase 2a, so the alpha's kernel and Phase 0's gadget console already have them. If Phase 0's checks pass early, the alpha could carry it too, but the alpha's testers can move the card to a PC, and the alpha's scope is already large.
2. **An off switch.** Android has none and OA-57 says "as on Android". Recommended: none in v1 (the row re-applies, as on Android); if users ask, one persistent "USB File Transfer" toggle for both builds later, with the `usb:charge` verb already in place. Lands: not scheduled.
3. **USB ids.** Recommended: `1d6b:0100` for the alpha and Phase 0, a pid.codes id under `0x1209` for v1 [26]. Lands: the request before v1.
4. **USB drives on the host port.** Recommended: not in v1 (OA-57's list; Android probably does not offer them either, *(guess)*); reconsider with usb_storage_plan.md. Lands: later.
5. **Names shown on the PC.** Recommended: the drive's label, else "Game card" and "SD card". Lands: v1.
6. **The responder's user.** Recommended: `nano`, inside Nano's namespace (section 4.2). The alternative, a separate `mtp` user, needs group write on every library drive for no gain, since the PC is meant to write the same files Nano does. Lands: with OA-27.
7. **Idle sleep while connected.** Recommended: held off while connected, power-key sleep allowed (section 4.6). Lands: v1.

## 7. Staged plan

Sizes are guesses. LO is Linux-only code; AS an `android-surface:` commit, cherry-picked after the AOSP build. Nothing is compiled until the next build window (OA-36).

| Stage | Work | Kind | Size *(guess)* | Needs |
|---|---|---|---|---|
| **M0** | Phase 0, by hand on the ARC-D and ARC-S over SSH, on the spike image: which socket; the UDC's name; extcon's cables for a PC, a charger, a hub; bind on SDP without the ep0 failure (no debugfs); `umtprd` 1.8.1 by hand with two storages; Windows 10 and 11, macOS, Linux; a 5 GiB file both ways; throughput; card pulled mid-copy | device | 1 to 2 days | a booting ARC (Phase 0) |
| **M1** | `kernel-critical.conf` lines (section 3.2) and the matching `board/rk3566/linux.fragment` lines; `BR2_PACKAGE_UMTPRD=y` in `configs/fragments/hw-rk3566.fragment`; the package and licence lints; `legal-info` lists it | LO | 0.5 day | — |
| **M2** | `device.json` `usb.gadget` block and schema; the ARC-D and ARC-S entries (UDC name marked guess until M0) | LO | 0.5 day | — |
| **M3** | Nano: `nanoplat::UsbTransfer`; the Android code moved to `platform/firmware` with the typec thread behind `Cap::TypecRole`; Linux's and the host's implementations; `Cap::Mtp` from `sys.thimsy.usb.supported`; the row's hint; refresh on `sys.thimsy.usb.serial`; the idle-sleep rule | AS + LO | 3 to 5 days | linux-next's W6-caps (`Cap`) merged into `linux` |
| **M4** | Session: `UsbGadget` core and `UsbIo`; the requests and keys; `umtprd.conf` rendering; the responder as `nano` in Nano's namespace; storage add and remove on mount, removal and eject; the sleep step; `/sys/kernel/config` masked for Nano; clean-up of a stale gadget when the session restarts | LO | 5 to 7 days | M2; M3 merged first (section 1.2) |
| **M5** | Tests (section 8) | LO + AS | 2 to 3 days | M3, M4 |
| **M6** | Docs: `linux/docs/session.md`'s contract, `docs/linux/IMPLEMENTATION.md`'s interface list, the README's USB line for Linux, the user guide line naming the socket | docs | 0.5 to 1 day | M0 |

About 13 to 19 days in all *(guess)*, with M0 on a device and the rest buildable at the next window. M1 and M2 can start at once.

## 8. Tests

- **Session core (host, fake clock):** cable sequences (none, SDP, DCP, CDP, SDP to none mid-transfer, flapping); bind only on SDP or CDP; unbind on unplug and on DCP; `usb:mtp` rebinds; sleep stops the responder before `sync` and rebinds on wake with the cable still in; storage lists from `volumes.json` fixtures (boot card `games`, slot 2, read-only, every non-`mounted` state, the data partition never present, an eMMC never present); `rmstorage` before `umount -l` on removal and before eject; the rendered `umtprd.conf` against a golden file.
- **Session E2E (`--fake-hw`):** a fake configfs tree and UDC under `R/sys`, extcon uevents in `R/run/fake-hw/uevent`, a fake `umtprd` in `--tooldir` that records its arguments and `-cmd:` calls; assert the order of configfs writes, the FunctionFS mount options, and that nothing under `R/sys/class/typec`, `R/sys/class/usb_role` or `R/sys/kernel/debug` is opened.
- **Nano (host scenarios):** `Cap::Mtp` false hides the row; true shows it and the row writes `usb:mtp`; the hint follows `sys.thimsy.usb.state`; a `sys.thimsy.usb.serial` bump refreshes the lists; on the Linux platform no `gammaos-net`, `/proc` scan, `oom_score_adj` or `port_type` access happens with a connected host (the section 1.2 hazard).
- **Android (at the AOSP build):** the moved code behaves as before on the Cube: MTP up on plug-in from boot, the watchdog, the monitor fix with a monitor, a charger and a PC.
- **Lints:** no file in `linux/`, `libthimsy/` or `nano/platform/linux/` names `/sys/kernel/debug`; `kernel-critical.conf`'s new lines hold for RK3566; the asset and package lints know `umtprd`'s licence.
- **On a device (M0, then before each release):** the host matrix (Windows 10, Windows 11, macOS, a Linux desktop); copy 10,000 small files and one 5 GiB file each way and compare hashes; copy while a game runs; copy while Nano scrapes into the same card; pull the slot-2 card mid-copy, then reinsert and check `fsck.exfat` cleans it and nothing appeared under `/storage/<id>` while it was out; power-key sleep mid-copy; a charger, a PD charger and a hub; boot with the cable in; throughput and battery drain over 30 minutes connected.

## 9. Sources

Linux at `4f069ab1ec243e6b60dc438772905855c60774e8` (master, 2026-11-29); ROCKNIX at `e1ccfe503e722df800d8d5cc47280d4f9916739b` (`next`, 2026-11-28).

1. Mainline `rk3566-anbernic-rgxx3.dtsi`, USB nodes and the "peripheral" comment: https://github.com/torvalds/linux/blob/4f069ab1ec243e6b60dc438772905855c60774e8/arch/arm64/boot/dts/rockchip/rk3566-anbernic-rgxx3.dtsi#L663-L702
2. The ARC's device trees and their includes; the RK817 charger node: https://github.com/torvalds/linux/blob/4f069ab1ec243e6b60dc438772905855c60774e8/arch/arm64/boot/dts/rockchip/rk3566-anbernic-rg-arc.dtsi#L8 (charger at #L223-L230), https://github.com/torvalds/linux/blob/4f069ab1ec243e6b60dc438772905855c60774e8/arch/arm64/boot/dts/rockchip/rk3566-anbernic-rg-arc-d.dts#L8, https://github.com/torvalds/linux/blob/4f069ab1ec243e6b60dc438772905855c60774e8/arch/arm64/boot/dts/rockchip/rk3566-anbernic-rg-arc-s.dts#L8
3. The RK356x DWC3 nodes: https://github.com/torvalds/linux/blob/4f069ab1ec243e6b60dc438772905855c60774e8/arch/arm64/boot/dts/rockchip/rk356x-base.dtsi#L264-L292
4. ROCKNIX's RK3566 kernel config (Linux 7.3.5): https://github.com/ROCKNIX/distribution/blob/e1ccfe503e722df800d8d5cc47280d4f9916739b/projects/ROCKNIX/devices/RK3566/linux/linux.aarch64.conf (DWC3 #L4950-L4953, gadget #L5072-L5112, `TYPEC` and role switch #L5144-L5145, extcon #L5746, Inno PHY #L6487, configfs #L6701, debugfs #L7324, mass storage #L5110)
5. ROCKNIX's `usbgadget` script (the ep0 quirk and debugfs read #L80-L106, the MTP gadget #L267-L300, `max_speed` #L276-L280, role rules #L314-L359, network gadget benchmarks #L601-L628): https://github.com/ROCKNIX/distribution/blob/e1ccfe503e722df800d8d5cc47280d4f9916739b/projects/ROCKNIX/packages/rocknix/sources/scripts/usbgadget
6. ROCKNIX's `umtprd` package (1.6.8, GPL-3.0+) and config: https://github.com/ROCKNIX/distribution/blob/e1ccfe503e722df800d8d5cc47280d4f9916739b/projects/ROCKNIX/packages/sysutils/umtprd/package.mk, https://github.com/ROCKNIX/distribution/blob/e1ccfe503e722df800d8d5cc47280d4f9916739b/projects/ROCKNIX/packages/sysutils/umtprd/etc/umtprd.conf
7. ROCKNIX's extcon udev rule: https://github.com/ROCKNIX/distribution/blob/e1ccfe503e722df800d8d5cc47280d4f9916739b/projects/ROCKNIX/packages/rocknix/udev.d/80-usbgadget.rules
8. uMTP-Responder (licence, features, `-cmd:` commands; repository activity read 2026-11-29): https://github.com/viveris/uMTP-Responder, README at the tag: https://github.com/viveris/uMTP-Responder/blob/umtprd-1.8.1/README.md
9. uMTP's sample config (storage options, `sync_when_close`, buffers): https://github.com/viveris/uMTP-Responder/blob/umtprd-1.8.1/conf/umtprd.conf
10. uMTP's build options (64-bit offsets, SuperSpeed off): https://github.com/viveris/uMTP-Responder/blob/umtprd-1.8.1/inc/buildconf.h#L1-L8
11. uMTP's ObjectInfo size for files from 4 GiB: https://github.com/viveris/uMTP-Responder/blob/umtprd-1.8.1/src/mtp_datasets.c#L209-L214
12. uMTP's command queue (mode 0600) and StoreAdded/StoreRemoved events: https://github.com/viveris/uMTP-Responder/blob/umtprd-1.8.1/src/msgqueue.c#L131 , #L156, #L250
13. uMTP's `-cmd:` and `-conf` options: https://github.com/viveris/uMTP-Responder/blob/umtprd-1.8.1/src/umtprd.c#L136-L137
14. Buildroot's `umtprd` package at 2026.08.2 (1.8.1, GPL-3.0+, needs threads and headers 3.15): https://github.com/buildroot/buildroot/tree/2026.08.2/package/umtprd
15. cmtp-responder (Apache-2.0; glib-2.0 and libsystemd in CMakeLists.txt; last commit 2024-02-15): https://github.com/cmtp-responder/cmtp-responder
16. UBports' `mtp` (GPLv3): https://gitlab.com/ubports/development/core/mtp ; UBports on uMTP for mainline devices and the old server's Android gadget: https://forums.ubports.com/post/45785
17. Knulli on MTP and parallel writes: https://knulli.org/play/add-games/accessing-via-usb/
18. Gadget Kconfig (`USB_LIBCOMPOSITE` selects `CONFIGFS_FS`; `USB_CONFIGFS`; `USB_CONFIGFS_F_FS` selects `USB_F_FS`): https://github.com/torvalds/linux/blob/4f069ab1ec243e6b60dc438772905855c60774e8/drivers/usb/gadget/Kconfig#L145-L148 , #L228-L231, #L369-L373
19. DWC3 Kconfig (gadget-only "the host feature will be regressed"; dual role): https://github.com/torvalds/linux/blob/4f069ab1ec243e6b60dc438772905855c60774e8/drivers/usb/dwc3/Kconfig#L38-L51
20. Inno USB2 PHY: Kconfig (depends on `EXTCON`) and its SDP/CDP/DCP cables: https://github.com/torvalds/linux/blob/4f069ab1ec243e6b60dc438772905855c60774e8/drivers/phy/rockchip/Kconfig#L40-L49 , https://github.com/torvalds/linux/blob/4f069ab1ec243e6b60dc438772905855c60774e8/drivers/phy/rockchip/phy-rockchip-inno-usb2.c#L70-L75
21. FunctionFS mount options (`uid`, `gid`, modes, `no_disconnect`): https://github.com/torvalds/linux/blob/4f069ab1ec243e6b60dc438772905855c60774e8/drivers/usb/gadget/function/f_fs.c#L2052-L2067
22. The kernel's configfs gadget guide (mount, configs, `MaxPower`, binding through `UDC`): https://docs.kernel.org/usb/gadget_configfs.html ; `max_speed`: https://github.com/torvalds/linux/blob/4f069ab1ec243e6b60dc438772905855c60774e8/drivers/usb/gadget/configfs.c#L314
23. The UDC's sysfs files (`soft_connect`, `state`, `function`): https://github.com/torvalds/linux/blob/4f069ab1ec243e6b60dc438772905855c60774e8/Documentation/ABI/stable/sysfs-class-udc
24. USB ids, Linux Foundation `1d6b` (0100 "PTP Gadget", 0105 "FunctionFS Gadget"): https://github.com/usbids/usbids/blob/master/usb.ids
25. The kernel's FunctionFS gadget ids: https://github.com/torvalds/linux/blob/4f069ab1ec243e6b60dc438772905855c60774e8/drivers/usb/gadget/legacy/g_ffs.c#L57-L58
26. pid.codes, free product ids for open-source projects: https://pid.codes/howto/
27. GPL-3.0, section 6 (Installation Information for User Products): https://www.gnu.org/licenses/gpl-3.0.html
28. The ARC's two USB-C sockets, one for data and one for charging (review): https://droix.net/blogs/anbernic-rg-arc-s-arc-d-review-with-video/
