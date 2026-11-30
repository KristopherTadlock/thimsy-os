# Finding SD cards: the rules, where the facts come from, and how to test

Date: 2026-11-29. The engine's rules are written (`drives.rs`,
`drives::identify`) and tested on fake disks, not compiled or run yet. The
hosts' drive layers that fill in the facts below are not written yet.

## What the owner decided

- OA-61: "For now only SD cards should be supported": a card in a built-in
  SD slot or in a USB card reader. USB flash drives and external disks
  (SATA, NVMe, Thunderbolt and other buses) are never offered; internal
  disks never were.
- 2026-11-29: "the routine for picking up the available SD cards and USB
  drives needs to be robust. We can't have users have cards attached and
  not be able to find them in the installer."

So the engine never hides a possible card, and never offers anything that
clearly isn't one. A USB device it can't classify is listed as `maybe`,
with a note and the typed size, not hidden. This follows the SD-card
target detection research report (2026-11-29): no single flag decides,
an empty or hung reader is a row of its own, and only clear disk or flash
drive identity drops a USB device.

## The rules, in order

The drive layer reports evidence (`RawDisk`); `drives::identify` decides.
It reads one listing only, so `card-write`'s fresh listing decides the
same as the list the user picked from.

1. Never: a virtual disk; eMMC (`emmc`, or mmc type `MMC` or `SDIO`).
   Holding the running system (`system`) doesn't decide whether a disk is
   a card: a card that does (a computer started from its SD card) is
   listed and refused `system`, never hidden and never written (OA-65
   item 2), and the computer's own disks stay out by the rules below.
2. `sd`, firm, on any bus: `sd_proto` or mmc type `SD`/`SDcombo`
   (`sd_protocol`); bus `sd` or `mmc` (`sd_slot`); behind a PCI SD host,
   class 0805, or a known PCI reader (`pci_reader`); a reader's own
   Windows enumerator or Linux/macOS driver (`reader_driver`).
3. Off USB: `maybe` for a disk that names itself a card reader ("SD Card
   Reader", "O2Micro SD" and the like, with no disk name) and has a
   removable medium or none: a built-in reader on a vendor driver no
   table knows (Rufus matches `SCSI\Disk..._O2Micro_SD_` by name too).
   Never for every other disk that isn't on USB.
4. Never, on USB: a disk's own hardware, a SATA or NVMe bridge id or a
   medium the device itself says spins (`spinning`). No card reader has
   either, so this comes before the signs of a reader: a multi-bay dock
   has a slot per bay, as a multi-slot reader does.
5. `sd`, on USB: a known reader `vid:pid` (`usb_id`).
6. Never, on USB: a disk's name ("SSD", "HDD", "SATA", "NVMe", "hard
   disk") with no reader's name.
7. A sign of a reader, on USB: a second disk under the same USB interface
   (`multi_slot`), no medium (`empty_slot`: flash drives always have
   theirs), a reader's name (`name`). `sd`, unless a disk's name or a
   flash drive's sign (its id, udisks' thumb flag, a flash brand name) is
   there too: then `maybe`.
8. Never, on USB, with no sign of a reader: a flash drive that says so.
   "Flash Disk" and "USB Disk" don't count: nameless readers use them.
9. `maybe`: every other USB device, a fixed medium included (some USB 3
   and UHS-II readers report their card as a fixed disk). Typed,
   `confirm_reason` `unsure`.

Then for every listed drive: `system` (it holds the running system),
`not_responding` (the probe failed), `no_card` (empty slot), `read_only`
and `too_small` are refused, in that order; `unsure`,
`large` (over 512 GB) and `filesystems` need the typed size.

Why this order (the research's lessons from other tools):

- No single flag decides. Every tool that gated on one (removable,
  hot-plug, udisks' MediaCompatibility, the macOS media icon, an
  enumerator name, the size) shipped a "card not shown" bug: Raspberry Pi
  Imager #606, #610 and #684 (built-in slots lost after util-linux 2.39
  stopped calling mmc devices hot-plug), drivelist #303 (mmcblk marked a
  system drive), Etcher #2357 (MacBook slot), Rufus hiding cards over
  500 GB (`MAX_DEFAULT_LIST_CARD_SIZE`).
- eMMC is told from SD by the kernel's or OS's protocol type, not by name
  (Raspberry Pi Imager #1658).
- The removable bit and Linux's `queue/rotational` don't decide on USB.
  Some readers report their card as fixed. `queue/rotational` is 1 for
  nearly every USB device, readers and flash drives too: usb-storage
  skips the VPD pages, so the kernel never reads page B1 and keeps its
  default (why `lsblk` shows ROTA 1 for USB sticks). Only a rotation rate
  the device itself reports counts as spinning.
- One device that fails never empties the list (Imager #1461, #1577):
  it is listed as `not_responding`.
- "Can't list drives" is not "no card" (Imager #973: macOS without the
  removable-volumes permission lists nothing).
- Large cards are real: 1 and 2 TB microSDXC cards are listed (typed),
  never hidden.

## Where each fact comes from

| Field | Windows 10/11 | macOS 12+ | Linux (UDisks2 and sysfs) |
|---|---|---|---|
| list of disks | `SetupDiGetClassDevs(GUID_DEVINTERFACE_DISK)`, each opened as `\\.\PhysicalDriveN` with access 0 (no admin), checked `FILE_DEVICE_DISK` | DiskArbitration, whole media (`kDADiskDescriptionMatchMediaWhole`) | UDisks2 `Drive` and `Block` objects |
| `bus` | `STORAGE_DEVICE_DESCRIPTOR.BusType` and the adapter's (`IOCTL_STORAGE_QUERY_PROPERTY`); a USB ancestor makes it `usb` | `DeviceProtocol` ("USB", "Secure Digital", "SATA", "PCI-Express", "FireWire", "Virtual Interface") | `ConnectionBus` (`usb`, `sdio`, `ieee1394`); mmcblk is `mmc` |
| `media`, `bytes` | `IOCTL_DISK_GET_DRIVE_GEOMETRY_EX` or `IOCTL_STORAGE_CHECK_VERIFY2`; `ERROR_NOT_READY` is no medium | a whole medium exists only with a card in it (an empty reader has none) | `MediaAvailable`, `Size`; sysfs `size` 0 |
| `removable_media` (used off USB only) | `RemovableMedia` (ignored without a medium) | `MediaRemovable` | sysfs `removable` (the SCSI RMB bit) |
| `sd_proto` | `BusTypeSd` | `DeviceProtocol` "Secure Digital" | (via `mmc_type`) |
| `mmc_type`, `emmc` | `BusTypeMmc` is eMMC | (none) | `/sys/block/X/device/type`; `mmcblkNbootM` and `rpmb` are eMMC |
| `usb` (`vid`, `pid`, `interface`, `serial`) | walk `CM_Get_Parent` up to `USB\VID_xxxx&PID_yyyy`; the interface is the devnode above the LUNs | the `IOUSBHostDevice` and `IOUSBHostInterface` ancestors | the `usb_interface` ancestor in sysfs and its device's `idVendor`, `idProduct`, `serial` |
| `uas` | adapter BusType USB under the SCSI enumerator | `IOUSBAttachedSCSI` in the ancestry | interface driver `uas` |
| `pci` (`vendor`, `device`, `class`) | the nearest `PCI\VEN_&DEV_&CC_` ancestor | the nearest `IOPCIDevice` ancestor | the nearest PCI ancestor's `vendor`, `device`, `class` |
| `enumerator` | first part of the device instance ID of the disk or of the reader's devnode (`SD`, `RTSPER`, `O2SD`, `USBSTOR`, `SCSI`) | (none) | (none) |
| `driver` | (none) | `AppleSDXC` for the built-in SDXC slot | the USB interface's or PCI device's driver (`usb-storage`, `uas`, `ums-realtek`, `rtsx_usb`, `rtsx_pci`) |
| `thumb` | (none) | (none) | udev `ID_DRIVE_THUMB` (not in Flatpak: no `/run/udev`) |
| `spinning` (only what the device reports; else none) | `StorageDeviceSeekPenaltyProperty` when it answers (Windows reads it from VPD page B1 and fails when the device gives no rate); the broker may read ATA IDENTIFY word 217 | "Device Characteristics" "Medium Type": "Rotational" true, "Solid State" false | udisks `RotationRate` (above 0 true, 0 false, -1 none); never sysfs `queue/rotational` |
| `slot`, `lun` | the disk's device instance ID; the LUN from its `&N` suffix | the `IOService` path; the LUN from `IOSCSIPeripheralDeviceNub` | the sysfs device path; the LUN from `H:C:T:L` |
| `read_only` | `IOCTL_DISK_IS_WRITABLE` | `MediaWritable` false | `ReadOnly`, sysfs `ro` |
| `system`, `virtual_disk` | the system and boot volumes' disks, page file, VHD, Storage Spaces | the boot APFS container, disk images | the root, `/boot`, swap; loop, zram, dm |
| `probe`, `problem` | a probe not done in 3 s is `timeout` (Rufus waits 3 s too) | same | same |

Hazards the drive layers must handle (Raspberry Pi Imager and Rufus met
them): probing an empty drive can raise Windows' "Insert a disk" dialog,
so the probe thread calls `SetThreadErrorMode(SEM_FAILCRITICALERRORS |
SEM_NOOPENFILEERRORBOX)`; `CreateFile` can block on a sick device, so
every probe runs through `drives::Prober` with its 3 s limit; a Windows
UAS reader sits under the SCSI enumerator while its adapter says USB.

## Refresh

- Events first: Windows `CM_Register_Notification` on the disk interface
  (registered before the first listing: it doesn't report what already
  exists), macOS DiskArbitration appeared, disappeared and
  description-changed callbacks, Linux UDisks2 `InterfacesAdded`,
  `InterfacesRemoved` and `PropertiesChanged` on `MediaAvailable` and
  `Size`. The watch lists again once events settle (400 ms).
- A 2 s poll in any case: a card put into a USB reader that is already
  plugged in raises no device event on Windows, and a card with only ext4
  partitions or none gets no volume either. Each poll re-reads the medium
  of every removable or empty slot (`CHECK_VERIFY2`, UDisks
  `MediaAvailable`, sysfs `size`).
- Each device is probed in its own thread with a 3 s limit; a slot whose
  probe still hangs is listed `not_responding` and not asked again until
  that probe ends.

## Sources

- Rufus `src/dev.c` (`GetDevices`, the reader enumerator list),
  `src/drive.c` (`IsMediaPresent`), `src/rufus.h`
  (`MAX_DEFAULT_LIST_CARD_SIZE`), `src/hdd_vs_ufd.h`.
- The SD-card target detection research report (2026-11-29), whose
  policy these rules follow.
- Raspberry Pi Imager `src/drivelist/drivelist_windows.cpp`,
  `drivelist_darwin.mm`, `drivelist_linux.cpp`,
  `drivelistmodelpollthread.cpp`; issues #92, #606, #610, #684, #973,
  #995, #1357, #1461, #1577, #1658.
- balenaEtcher's drivelist (`windows/list.cpp`, `darwin/list.mm`,
  `lib/lsblk/json.ts`, issues #241 and #303), etcher-sdk
  `block-device.ts`, Etcher issue #2357.
- Fedora Media Writer `linuxdrivemanager.cpp`, `macdrivearbiter.mm`,
  `windisk.cpp`; GNOME Disks `gdu-manager.c`.
- UDisks2 `org.freedesktop.UDisks2.xml`, `udiskslinuxdrive.c`,
  `data/80-udisks2.rules`; systemd `60-block.rules`; util-linux #2379.
- Linux `drivers/mmc/core/block.c`, commit 9e4f4fe5ec1a (mmc removable
  attribute, v6.6), `block/disk-events.c`, `drivers/usb/storage/Makefile`,
  `drivers/usb/storage/scsiglue.c` (`skip_vpd_pages`), `drivers/scsi/sd.c`
  (`sd_read_block_characteristics`),
  `drivers/misc/cardreader/rtsx_pcr.c`, `include/linux/pci_ids.h`
  (`PCI_CLASS_SYSTEM_SDHCI`); usb.ids.
- Microsoft docs: `CreateFileW` (access 0), `IOCTL_STORAGE_QUERY_PROPERTY`,
  `STORAGE_DEVICE_DESCRIPTOR`, `STORAGE_BUS_TYPE`, `STORAGE_HOTPLUG_INFO`,
  `IOCTL_STORAGE_CHECK_VERIFY2`, `CM_Register_Notification`, "Detecting
  Media Insertion or Removal".
- Apple `DADisk.h`, `IOStorageProtocolCharacteristics.h`.
- flatpak `flatpak-run.c` (what a sandbox sees of `/dev`, `/sys` and
  `/run/udev`).

## Test matrix for real readers

Run each case on Windows 10 and 11, macOS 12 and 14 (Intel and Apple
silicon) and Linux (GNOME and KDE on systemd; kernels 6.1 and 6.6 or
later; util-linux 2.38 and 2.39 or later; the native build and Flatpak).
For each: is it listed, with which `kind` and `reader`, which note and
confirmation; then put a card in, take it out, swap it.

| # | Case | Expected |
|---|---|---|
| T1 | Laptop PCIe Realtek reader (RTS522A/525A): card at start; put in after the list opened; taken out; swapped | `sd`; the row follows each change; a swap clears the pick |
| T2 | Windows PCIe reader on the inbox `sdbus`, on Realtek's `RtsPer` driver, on O2Micro/BayHub (`SCSI\Disk..._SD_`); a reader on a driver no table knows that names itself "SD Card Reader" | `sd` each time (`sd_protocol`, `reader_driver` or `pci_reader`); the unknown one `maybe` |
| T3 | Intel MacBook built-in reader (05ac:8406, USB, Internal); Apple silicon SDXC slot | `sd` |
| T4 | Single-slot USB 2.0 microSD reader (Genesys 05e3:0751); a nameless reader calling itself "Generic Mass Storage Device" or "USB Flash Disk", on Linux too (sysfs says rotational); a nameless USB 3 reader that reports its card as fixed | `sd` (`usb_id`); the nameless ones `sd` while empty, `maybe` with the card in |
| T5 | Multi-slot reader (Transcend 8564:4000, Realtek 0bda:0158, SanDisk ImageMate 0781:b4b5), the card in each slot in turn | every slot listed, the empty ones "No card in it" |
| T6 | USB 3 UAS reader (Realtek 0bda:0316/0326) | `sd` (`usb_id`), Windows SCSI enumerator and Linux `uas` alike |
| T7 | Realtek `rtsx_usb` reader (0bda:0129) on Linux: mmcblk over USB | `sd` (`sd_protocol`) |
| T8 | A reader plugged in empty, the card put in 30 s later; a reader whose card shows up after 5 to 10 s; a card with only ext4 partitions, and a blank one (no drive letter on Windows) | listed within the 2 s poll each time |
| T9 | A hub that drops and comes back; two identical readers; two identical cards | each listed once, with its own row |
| T10 | A hung or faulty reader (a never-ready LUN, or a probe that blocks) | `not_responding` with its reason; every other drive still listed |
| T11 | A write-protected card; a card too small; 1 TB and 2 TB cards; a 2 GB SD (not SDHC) | refused `read_only` / `too_small`; the large ones typed (`large`), never hidden |
| T12 | Never listed: SanDisk Cruzer Blade 0781:5567, Kingston DataTraveler, a SanDisk Extreme reporting a fixed medium (by its id), a USB SATA SSD on JMicron 152d:0578, a two-bay USB dock (JMicron 152d:0562) with a disk in each bay, an NVMe in an RTL9210 enclosure, a Thunderbolt NVMe, a Samsung T7, internal SATA and NVMe, a Linux eMMC laptop (mmcblk0 type MMC, boot0, boot1, rpmb), a Windows eMMC tablet, VHD, Storage Spaces, loop, zram, macOS APFS containers and disk images | not listed |
| T13 | A phone in MTP mode; a USB reader passed into a VM; Crostini | the phone isn't a disk; the VM's reader is listed; Crostini can't see the slot (say so) |
| T14 | macOS with the removable-volumes permission denied | "stopped looking for cards" with Try again, not "No card found yet" |
| T15 | Flatpak with only the UDisks2 talk-name and no `/run/udev` | the same results as the native build |
| T16 | A security flash drive with a locked LUN; an SD Express card in an RTS5261 slot (NVMe on Linux) | write down what happens (the locked LUN shows as an empty slot; SD Express is not listed) |
| T17 | A computer started from its SD card (a laptop booted from its slot, a single-board computer); a boot stick in a card reader | listed, refused `system` ("This card is running your computer's system"), never written |

## Open points, for the hardware tests

- Which bus Windows reports for vendor-driver PCIe readers (SD or SCSI)
  and for eMMC (SD or MMC). No authoritative statement was found. The
  rules cover both through the PCI ancestor and the enumerator, and a
  Windows eMMC is normally the system disk.
- SD Express cards in an SD Express slot come up as NVMe and are not
  listed; any USB reader takes them in UHS mode. Whether a "this looks
  like a card slot" exception is wanted is the owner's call.
- The reader id tables (`READER_USB_IDS`, `OTHER_PCI_READERS`) are short
  on purpose: a missing id only makes a reader `maybe`, never hidden.
  Enumerator tables are guesswork (Rufus spells Realtek's `RTSUER`,
  Raspberry Pi Imager `RTUSER`; both are listed), so the ancestry (USB
  and PCI ids) counts first.
