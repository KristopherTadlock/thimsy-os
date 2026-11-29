# The Linux custom-firmware flow: a Thimsy Linux microSD card

Date: 2026-11-29. Design only: no code here is written, built or tested yet.

This file is the installer's half of one design. The fork's half, the device
catalog and where firmware lands on the card, is `docs/linux/DEVICE-CATALOG.md`
in the Thimsy fork (`thimsy-os-linux`, branch `step/w15-catalog`, cut from
`linux`). Section numbers written "catalog 4.5" point there.

The owner's decisions of 2026-11-29 it follows: the installer gets a
step-by-step workflow for Linux custom firmware that identifies the SD card
that will hold the image, downloads all the relevant files (the Thimsy Linux
image, the device's firmware and the rest) right to the SD card with
appropriate prompts, and tells the user what to do with the card when it is
finished; it uses the catalog to source each device's firmware; and for now a
Linux card boots only on the exact device it was made for.

Rules it keeps: the SD-only principle (nothing is ever written to the
handheld's internal storage; the installer never talks to the handheld at all
in this flow), the app is never elevated, the engine does every check and the
app only shows them (`engine-protocol.md`), and the card rules of
`linux_handheld_plan.md` 8.2 and 8.5 (drive safety, write order, verify),
which this file makes concrete and changes in two places (section 5.4).

## 1. Summary

- On the Device step the user picks **Linux on a microSD card** instead of
  Android firmware, then an exact device from the Linux catalog.
- **microSD card**: a live list of cards and USB drives; internal and system
  disks are never listed; too small, read-only and risky drives are shown
  disabled or need a typed confirmation.
- **Downloads**: what will be fetched (the device's card image, its firmware
  files from linux-firmware and ROCKNIX, optional packs) and how large.
- **Review**: the card, what is erased, what is not touched; Write.
- **Write**: the engine downloads the firmware first, then streams the image
  from the release straight onto the card, checks it, adds the firmware to the
  card's info partition, gives the card its own GPT GUIDs (OA-9), and ejects
  it. Nothing has to fit on the computer's disk unless the user asks to keep a
  copy.
- **Done**: which slot to put the card in, how to start it, that the first
  start takes longer, that Android and internal storage are not touched, and
  that the card only starts on that model.

## 2. What exists today

- Engine (`engine/crates/thimsy-engine`): catalog, resolve, fetch (resume,
  sha256, cache), Thimsy packages, PAC and `super` editing, jobs with a
  workspace lock, USB detection, `spd_dump` flashing, run logs, 22 languages.
  `disk.rs` is only the workspace drive's free space and FAT32 check; there is
  **no drive enumeration and no card writer** yet (the plan's reserved
  `sdcard` crate does not exist).
- App (`app/lib`): one window, a step rail (`WizardStep`: device, profile,
  journey, build, backup, unlock, connect, review, install, firstBoot, done),
  steps skipped through `AppState.isSkipped`, `RunState` per streaming run,
  `Notice` and `ErrorNotice` widgets, the Stop confirmation
  (`stopNeedsConfirmation`), the space dialog, `FakeEngine` for tests and
  `--dart-define=FAKE_ENGINE=true`.
- Catalog: Android devices only (`catalog/devices/*.yaml`; `Hardware` needs
  `android_api`). The RG DS, RG Vita Pro and others are listed as Android
  "microSD card install" candidates; that is a different job (Android
  self-installer cards) and is not this flow.

## 3. The flow, screen by screen

Same window, same rail, same Back and Next. The rail shows only the steps of
the chosen flow: for Linux, Device, microSD card, Downloads, Review, Write,
Done.

### 3.1 Device

```
┌ Choose your device ───────────────────────────────────────────┐
│ ( Android firmware )  (• Linux on a microSD card )            │
│ Running on Windows                                            │
│ [Search devices…]                         [ ] Show all        │
│                                                               │
│  Anbernic RG ARC-D    Rockchip RK3566   Untested              │
│  Anbernic RG ARC-S    Rockchip RK3566   Untested              │
│  (Show all:) Anbernic RG353V  Not ready yet: wave 1           │
│              Retroid Pocket 5 Not offered: needs OpenABL …    │
└───────────────────────────────────────────────────────────────┘
```

- A two-way choice at the top (`SegmentedButton`, keys `target-android`,
  `target-linux`). Android keeps today's screen exactly. Changing it resets
  the flow from the Device step, as changing the device does now.
- Linux lists the devices of the Linux catalog (`linux-catalog`, section 4)
  in the same grid and search. Only **installable** devices are shown and
  selectable (`installable: true`: imported, a published card, boot facts).
  "Show all" adds the rest, disabled, each with its reason ("Not ready yet",
  "Not offered: needs OpenABL written to internal storage").
- Every entry is one exact model. Where models are easy to mix up (H700 panel
  revisions, DDR3 and DDR4), the card shows the catalog's `variant_note`.
- A device whose level is `built` (never reported working) asks once, on
  Next: "This device hasn't been tested with Thimsy Linux yet. The card may
  not start, or parts may not work. Nothing on the device itself is changed."
  [Continue] [Cancel] (plan 8.3's "untested device" confirmation).

### 3.2 microSD card

```
┌ Choose the microSD card ──────────────────────────────────────┐
│ Put the card in this computer's card reader or a USB reader.  │
│                                                               │
│ (•) SD card reader · 31.9 GB · labels: NO NAME               │
│ ( ) USB flash drive · 4.0 GB · Too small: needs 8 GB  (off)   │
│ ( ) SD card · 15.9 GB · Write-protected: slide the lock up (off)│
│ ( ) USB disk · 1.0 TB · You'll type its size to confirm       │
│                                                [ ] Show all   │
└───────────────────────────────────────────────────────────────┘
```

- Live list from `drives --watch --device ID` (section 5.2). Each row: what
  it is (SD card, USB flash drive, USB disk), vendor and model, size, the
  volume labels on it now, and what is mounted from it.
- Never listed: the computer's internal and system disks, virtual disks
  (plan 8.5's rules, applied in the engine). Shown but disabled: read-only
  ("Write-protected: slide the card's lock switch up"), too small for this
  device ("Too small: needs 8 GB").
- "Show all" (advanced) adds drives on other buses; it never adds a system
  disk.
- The pick is bound to the drive's fingerprint. If the drive goes away or its
  fingerprint changes (another card in the same reader), the pick is cleared
  and a notice says "The card was removed or changed. Choose it again."
- No card: an empty state with the same sentence as the subtitle and a small
  picture of a card going into a reader.
- Next needs a pick.

### 3.3 Downloads

```
┌ What will be downloaded ──────────────────────────────────────┐
│ Thimsy Linux 0.1.0-alpha1 for the Anbernic RG ARC-D   612 MB  │
│ Device firmware: 6 files from linux-firmware and ROCKNIX 1 MB │
│   ▸ Files and licences                                        │
│ [ ] USB Wi-Fi and Bluetooth adapter firmware          38 MB   │
│ Total: 613 MB, written straight to the card.                  │
│ ▸ Advanced: [ ] Keep a copy on this computer  [Folder…]      │
└───────────────────────────────────────────────────────────────┘
```

- From `card-plan` (section 5.3): the image (its release and size), the
  firmware (count, size, where from), each optional pack with a switch (off
  unless the catalog says otherwise), and the total.
- "Files and licences" expands to each firmware file: its path, what it is
  for (Wi-Fi, Bluetooth, GPU…), where it comes from, and its licence as the
  catalog records it.
- "Keep a copy on this computer" (advanced, off): the image and firmware are
  downloaded into the workspace's cache first, then written; a second card
  for the same device writes from the copy, and an interrupted download
  resumes. When on, the space check runs and the existing space dialog
  handles a full drive.
- Untested device: the notice from 3.1 stays visible here.

### 3.4 Review

```
┌ Review ───────────────────────────────────────────────────────┐
│ Device     Anbernic RG ARC-D                                  │
│ Card       SD card reader · 31.9 GB · NO NAME                 │
│ Downloads  613 MB                                             │
│ ⚠ Everything on this card is erased.                          │
│ ✓ Your RG ARC-D is not changed: Android and its internal      │
│   storage stay as they are.                                   │
│ ▸ Advanced: [ ] Dry run   [x] Check the card after writing    │
│                     [ Write the card ]                        │
└───────────────────────────────────────────────────────────────┘
```

- Write opens a confirmation: "Erase this card and write Thimsy Linux?",
  naming the card's model, size and labels. When the engine marks the drive
  `typed` (a USB disk, a drive over 512 GB, or one with NTFS, APFS, HFS+, ext4
  or BitLocker volumes), the dialog has a field and the button stays disabled
  until the user types the drive's size in whole GB as shown ("1000"): a
  number, so it needs no translation.
- Dry run (advanced, as on Android's Review): checks everything and shows the
  plan, writes nothing, asks for no permission.
- "Check the card after writing" (advanced, on): the read-back verify. Off
  only on request (plan 8.5).

### 3.5 Write

```
┌ Writing the card ─────────────────────────────────────────────┐
│ ✓ Checking                                                    │
│ ✓ Downloading the firmware                                    │
│ ✓ Getting the card ready                                      │
│ ✓ Checking the card's real size                               │
│ ● Downloading and writing Thimsy     ███████░░░  412 of 612 MB│
│ ○ Checking the card                                           │
│ ○ Adding the firmware                                         │
│ ○ Finishing the card                                          │
│ ○ Ejecting the card                                           │
│ Don't remove the card.                         [ Stop ]       │
└───────────────────────────────────────────────────────────────┘
```

- One line per engine stage (section 5.4), the current one with its progress
  bar and label. Prompts show above the list: `allow_disk_access` ("Windows
  will ask whether Thimsy Installer may make changes. Choose Yes." / "Enter
  your Mac's password to let Thimsy Installer write the card." / "Enter your
  password to let Thimsy Installer write the card.").
- Stop: before anything is written to the card, it stops at once. Once the
  card is being written it asks "Stop writing? The card will be left empty,
  and you can write it again." The card never ends up half-bootable
  (section 5.4).
- Errors (one `ErrorNotice` with the engine's details and log, and buttons):

| Code | Title | Buttons |
|---|---|---|
| `drive_changed` | The card was removed or changed | Choose the card again (back to 3.2) |
| `drive_protected` | The card is write-protected | Try again |
| `drive_too_small` | This card is too small | Choose another card |
| `drive_busy` | Another program is using the card | Try again (hint: close it) |
| `drive_fake_capacity` | This card is smaller than it says | Choose another card (hint: it is likely counterfeit) |
| `elevation_declined` | Thimsy Installer needs your permission to write the card | Try again |
| `download_failed` | The download stopped | Try again (the card was left empty) |
| `hash_mismatch` | A download was damaged | Try again |
| `write_failed` | The card couldn't be written | Try again, Choose another card |
| `verify_failed` | The card doesn't read back what was written | Try again, Choose another card (hint: the card may be failing) |
| `not_enough_space` | (keep a copy only) the space dialog | as today |
| `bad_package` | This Thimsy Linux release can't be used | (hint from the engine, e.g. a newer installer is needed) |

- Next appears once the result is `ok` and goes to Done. A dry run ends on a
  summary of the plan instead ("Dry run finished: nothing was written").

### 3.6 Done

```
┌ Your card is ready ───────────────────────────────────────────┐
│ 1. Take the card out of this computer.                        │
│ 2. Put it in slot 1 (TF1) of your Anbernic RG ARC-D.          │
│ 3. Turn the RG ARC-D on. It starts Thimsy from the card.      │
│ 4. The first start takes longer, up to 3 minutes, while       │
│    Thimsy sets up the games drive on the card. Don't turn it  │
│    off.                                                       │
│ • Android and the internal storage are not changed. To start  │
│   Android again, turn the device off and take the card out.   │
│ • This card only starts on an Anbernic RG ARC-D.              │
│ • If Android or a computer offers to format or set up the     │
│   card, choose No or Cancel.                                  │
│ • After the first start the card shows one drive, THIMSY,     │
│   for your games.                                             │
│        [ Write another card ]   [ Free up space ]             │
└───────────────────────────────────────────────────────────────┘
```

- The steps come from `card-plan`'s translated `guides` (section 5.3), built
  from the catalog's boot facts: `slot` and `slot_label`, `internal`
  (`android`: the Android sentence; `stock-linux`: "To start the device's own
  system again, take the card out."; `none`: no sentence), and
  `first_boot_minutes`.
- "Write another card" goes back to 3.2 with the same device and options; with
  a kept copy it downloads nothing.
- "Free up space" is the existing section, shown only when a copy was kept.

## 4. The Linux catalog in the installer

The installer reads one file: the release's `thimsy-linux-<release>-cards.json`
(catalog 4.5). It does not edit it and keeps no second copy of its data.

- **Bundled:** `installer/catalog/linux/cards.json`, the copy from the newest
  release when the installer was built. `build.rs` bundles `.json` files under
  `linux/` beside the YAML (it walks `*.yaml` only today), and
  `Catalog::from_files` keeps it raw (as it keeps `i18n/`).
- **Fetched:** `catalog.yaml` gains `linux: { cards_urls: [...] }` (the
  release page's `latest/download/thimsy-linux-cards.json`; `CatalogRoot`
  gets the optional field). `linux-catalog` fetches it (10 s timeout), and the
  engine uses it when it parses and checks and its `(release,
  manifest_version)` is newer than the bundled one; otherwise the bundled one,
  with a `log` line saying why. The fetched copy is cached in the user's state
  folder so the next run works offline.
- **Checks** (`linuxcat.rs`, serde `deny_unknown_fields`, the same style as
  `package.rs`): `kind` is `thimsy-linux-cards`; `format` 1 (a higher one:
  `bad_package`, "needs a newer installer"); `min_installer` not newer than
  this installer; every sha256 is 64 lowercase hex digits; file names plain;
  URLs `https://` only (test builds also take `file://`); firmware paths
  relative, no `..`, no backslash, no FAT-invalid characters, no case-only
  clashes; every installable device has an image, a bmap, boot facts and an
  info partition its default firmware fits.
- A signature (`.minisig`) is checked once `manifest.rs` has a trusted key
  (open question 1); until then the file is trusted the way a `pack.json` is.

## 5. The engine

### 5.1 New modules

In `thimsy-engine/src`, so the tests follow `src/tests/`:

| Module | What |
|---|---|
| `linuxcat.rs` | the cards file: types, parse, checks, bundled or fetched |
| `cardplan.rs` | a device's plan: files, sizes, packs, translated guides |
| `drives/mod.rs`, `drives/{windows,macos,linux}.rs` | listing, classification, fingerprint; test hooks like `detect.rs` |
| `bmap.rs` | bmap 2.0 (per-range sha256) reader, with `roxmltree` |
| `gpt.rs` | GPT read and patch: CRC32, mixed-endian GUIDs, the layout and vold checks |
| `fatpack.rs` | adds the firmware tree to the info FAT, in memory (`fatfs`, new dependency) |
| `cardwrite.rs` | the write job (5.4) over a `Target` (write at, read at, flush, size), with `FileTarget` for tests |
| `broker.rs` | Windows only: the elevated `disk-broker` and its pipe protocol |

New dependencies, to be added when the work is done: `fatfs`, `getrandom`
(random GUIDs), on Linux `zbus` (UDisks2); new `windows-sys` features for
disk I/O, IOCTLs and pipes. `zstd`, `sha2`, `roxmltree` and `ureq` are already
there. This is the plan's `sdcard` writer, kept inside the engine for now; it
can move to its own crate later.

### 5.2 Commands

`linux-catalog [--cards FILE] --json` (no log): one line.

```json
{"type":"linux_catalog","release":"0.1.0-alpha1","manifest_version":1,"source":"bundled",
 "devices":[{"id":"anbernic-rg-arc-d","name":"Anbernic RG ARC-D","maker":"Anbernic",
   "family":"rk3566","soc":"Rockchip RK3566","status":"imported","level":"built",
   "installable":true,"reason":null,"variant_note":null,
   "min_bytes":7000000000,"download_bytes":641728512}]}
```

`reason` is translated; `source` is `bundled`, `fetched` or `cached`.

`drives [--watch] [--all] [--device ID] --json` (no log): a `drives` line,
again on every change with `--watch` (polled about once a second, as `detect
--watch`).

```json
{"type":"drives","drives":[{"id":"…","path":"\\\\.\\PhysicalDrive3",
  "kind":"card","bus":"usb","vendor":"Generic","model":"STORAGE DEVICE",
  "bytes":31914983424,"sector_bytes":512,"read_only":false,
  "labels":["NO NAME"],"filesystems":["fat32"],"mounted":["E:\\"],
  "confirm":"plain","confirm_reason":null,"refused":null,
  "fingerprint":"…"}]}
```

- `kind`: `card`, `usb_flash`, `usb_disk`, `other` (only with `--all`).
- `confirm`: `plain`, or `typed` with `confirm_reason` `usb_disk`, `large`
  (over 512 GB) or `filesystems`.
- `refused`: `read_only`, `too_small` (with `--device`: below its
  `min_bytes`), or null.
- `fingerprint`: sha256 over path, bus, vendor, model, serial, size, sector
  size, the partition table's id and the partition offsets (plan 8.5).
- System and virtual disks are never in the list, with or without `--all`.

`card-plan --device ID [--pack ID]... [--keep-in DIR] --json` (no log): one
line.

```json
{"type":"card_plan","device":"anbernic-rg-arc-d","device_name":"Anbernic RG ARC-D",
 "release":"0.1.0-alpha1","installable":true,"level":"built",
 "image":{"file":"thimsy-linux-0.1.0-alpha1-anbernic-rg-arc-d.img.zst","bytes":641728512,"image_bytes":2559574016},
 "firmware":{"files":6,"bytes":1048576,"sources":["linux-firmware 20260309","ROCKNIX 20261101"],
   "list":[{"path":"rtw88/rtw8821c_fw.bin","purpose":"wifi","source":"linux-firmware 20260309","licence":"…","bytes":140368}]},
 "packs":[{"id":"usb-wifi","name":"USB Wi-Fi and Bluetooth adapter firmware","bytes":39845888,"default":false,"chosen":false}],
 "download_bytes":642777088,"min_bytes":7000000000,"recommended_bytes":32000000000,
 "space":null,
 "guides":{"insert":[{"title":"…","body":"…","link":null}],"boot":[…],"first_boot":[…],"notes":[…]}}
```

- `space` is set with `--keep-in`: the same fields as the `space` command
  (`need`, `free`, `ok`, `reason`, `hint`).
- An unknown pack is `bad_input`; a device that isn't installable gives the
  plan with `installable: false` and its reason.

`card-write --device ID --drive PATH --fingerprint FP [--pack ID]...
[--keep-in DIR] [--no-verify] [--dry-run] --json` (streaming, logged): stages
in section 5.4, then:

```json
{"type":"result","ok":true,"device":"anbernic-rg-arc-d","drive":"\\\\.\\PhysicalDrive3",
 "release":"0.1.0-alpha1","image_sha256":"…","firmware_files":6,"firmware_bytes":1048576,
 "disk_guid":"…","verified":true,"ejected":true,"kept":null,"plan":["…"]}
```

- `plan`: the write plan as text lines (the regions, in order), always; on a
  dry run it is the main output.
- Run log: `<time>Z-card-write-<device>.log`, in `DIR/logs` with `--keep-in`,
  else in the user's log folder (as `unlock`).
- With `--keep-in DIR` it holds the workspace lock (`busy` otherwise); the
  cache is `DIR/cache/linux/` (images by file name, firmware by sha256).
- Without it, an engine-wide lock on the drive (a lock file in the user's
  state folder named by the fingerprint) stops two runs writing one card
  (`busy`).

The protocol doc (`engine-protocol.md`) gains these four commands, the new
stages, prompts and error codes, and the samples below.

### 5.3 Guides

The catalog carries facts, not sentences; the engine turns them into steps
in English source text and translates them through `catalog/i18n/*.yaml`, as
it does device guides now. Templates, with `{device}`, `{slot}`, `{label}` and
`{minutes}`: "Take the card out of this computer."; "Put it in slot {slot}
({label}) of your {device}." (without "({label})" when there is none; "Put it
in your {device}'s card slot." for one slot); "Turn the {device} on. It starts
Thimsy from the card."; "The first start takes longer, up to {minutes}
minutes, while Thimsy sets up the games drive on the card. Don't turn it
off."; the `internal` sentences of 3.6; "This card only starts on an
{device}."; "If Android or a computer offers to format or set up the card,
choose No or Cancel."; "After the first start the card shows one drive,
THIMSY, for your games."

### 5.4 The write job

Stages and their titles (English source, translated): `check` "Checking",
`fetch_firmware` "Downloading the firmware", `unmount` "Getting the card
ready", `elevate` "Asking for permission", `probe` "Checking the card's real
size", `write` "Downloading and writing Thimsy", `verify` "Checking the
card", `firmware` "Adding the firmware", `finish` "Finishing the card",
`eject` "Ejecting the card".

1. **check.** The cards file and the device (installable; this host can
   write cards); the drive from a fresh listing: present, the same
   fingerprint, not read-only, at least `min_bytes`, not refused. Errors:
   `drive_changed`, `drive_protected`, `drive_too_small`.
2. **fetch_firmware.** Every firmware file of the device and the chosen
   packs, each from its URLs in order, checked by size and sha256
   (`hash_mismatch` after one retry from the next URL), into memory (up to
   64 MiB, else a temporary folder), or the cache with `--keep-in`.
   `thimsy-release` files come out of the release's fixes tar, which is
   checked first. The engine also checks that the files fit the device's
   info partition; the FAT itself is written at step 8. Nothing has touched
   the card yet, so a failure here leaves it as it was.
3. **unmount, elevate.** Unmount every volume of the drive and open it for
   exclusive raw access (plan 8.5's table): Windows through the elevated
   `disk-broker` (one UAC prompt, `allow_disk_access`); macOS `authopen`
   (one password dialog); Linux UDisks2 `OpenDevice` (one polkit prompt;
   `pkexec` running the broker as the fallback). Declined:
   `elevation_declined`; a volume that won't unmount: `drive_busy`. The
   process holding the handle recomputes the fingerprint **from that
   handle** and re-applies the rules; a difference is `drive_changed`.
4. **Zero the old tables.** The card's first 1 MiB and last 1 MiB (old
   partition tables, both GPT copies), and 1 MiB at the layout's games start
   (an old Thimsy library's exFAT boot region there, so D60firstboot formats a
   fresh games drive instead of re-adopting a damaged one). Flush. From here
   until the last write of step 9, the card has no partition table.
5. **probe.** The capacity probe (plan 8.5 step 2): random blocks at the
   last MiB and spread over the reported size, read back uncached, then
   zeroed. A mismatch, wrap-around or timeout: `drive_fake_capacity`.
6. **write.** Download the image (`ureq`), hash the compressed stream,
   decompress (`zstd`), and write the bmap's mapped ranges in aligned 4 MiB
   blocks, on separate threads, **holding back** three regions in memory:
   the image's first 1 MiB (protective MBR, primary GPT, the idbloader's
   start), the info partition (its offset and size from the image's own GPT,
   which must match the cards file), and the image's last 1 MiB (its backup
   GPT). Progress: "Downloading and writing {file}", bytes of the compressed
   file. At the end: the compressed sha256 and the decompressed length must
   match the cards file (`hash_mismatch`). With `--keep-in`, the image goes
   into the cache first (with the existing resume), then is written from
   there the same way.
7. **verify** (unless `--no-verify`). Flush, then read back every mapped
   range uncached and check it against the bmap's sha256, taking the
   held-back bytes from memory for the parts in held-back regions.
   `verify_failed`.
8. **firmware.** Open the held-back info region as a FAT (`fatfs` over a
   `Cursor`): it must be the image's `THIMSY-INFO` with an empty or missing
   `firmware/` and no `firmware.json` (else `bad_package`: the image isn't a
   bare card image). Write each file under `firmware/<path>` (a `link_to`
   entry as a copy of its target), the licence texts under
   `firmware/LICENCES/`, and `firmware.json` (catalog 6.1), with the hidden
   and system attributes on `firmware/` and `firmware.json`; a full FAT is
   `bad_package`. Write the region to the card, flush, read it back and
   compare.
9. **finish.** Parse the held-back primary and backup GPTs and check the
   layout: entries named `uboot`, `boot`, `root`, `data`, `info` with their
   types, exactly one entry vold mounts (info, basic data, entry 7 or lower),
   no entry beyond the image (`bad_package` otherwise). Replace the disk GUID
   and the five entries' unique GUIDs with fresh random version-4 GUIDs from
   the OS (distinct from each other and from the image's), in both copies,
   and recompute every CRC32 (OA-9: D60firstboot's step R then finds no
   pinned GUID and leaves them). Write the backup GPT region, flush, verify;
   then the first 1 MiB **last**, flush, verify. Only this last write makes
   the card a card.
10. **eject.** Through the OS (`diskutil eject`, UDisks2 `Drive.Eject`;
    Windows: release the handle and eject the volume), so the user can take
    it out at once. An eject that fails is a `warn` log and `ejected: false`,
    not an error: the card is complete.

Cancelling or failing at any point before step 9 leaves a card with no
partition table: blank to every OS, never half-bootable. The app's Stop kills
the engine; the Windows broker watches the engine and its pipe and stops
writing when either goes away (plan 8.5).

Two changes to the plan's write order (8.5), on purpose:

- **Streaming.** The plan said "write from the verified cache, never straight
  from the network". The owner asked for the files to go right to the card;
  this design streams by default, like Raspberry Pi Imager, and keeps the
  safety the cache gave: nothing is bootable until every range is verified
  and the compressed file's hash matches, because the partition table is
  written last. The cache stays as the advanced "Keep a copy" option.
- **The FAT edit is in memory.** Instead of editing the FAT on the card
  through a recording wrapper (plan 8.5 steps 6 and 7), the info region is
  held back, edited in memory and written once, then read back whole.

`--dry-run`: steps 1 and 2 (the firmware is downloaded and checked: it is
small), the fit check, and the plan lines; no image download, no unmount, no
permission prompt, no write, no lock.

### 5.5 Error codes

New in `error.rs` (`Code`, `as_str`, the protocol doc's list, and the app's
titles): `drive_changed`, `drive_protected`, `drive_too_small`,
`drive_busy`, `drive_fake_capacity`, `elevation_declined`, `write_failed`,
`verify_failed` (plan 8.6's list). Reused: `download_failed`,
`hash_mismatch`, `not_enough_space`, `busy`, `bad_input`, `bad_package`,
`cancelled`, `unsupported_host`.

### 5.6 Test hooks and fake modes

- Unit tests: thread-local fake drive lists in `drives` (as `detect::test`),
  and `FileTarget` (a regular file as the card), plus targets that fail on
  purpose: one that wraps around above a size (fake capacity), one that flips
  a byte on read (verify), one that records every write's offset and order.
- CLI tests and the samples: a `test-hooks` cargo feature, never in release
  builds, where `THIMSY_TEST_DRIVES` names a JSON list of fake drives backed
  by regular files and `THIMSY_TEST_ELEVATION=decline` declines the prompt.
- A synthetic test card, `testcard` (like `testdev`): a few MiB image made by
  `testutil` with the five named entries, a small FAT16 info, its bmap and a
  cards file with `file://` URLs.
- App: `FakeEngine` answers the four new calls (section 6.4).

## 6. The app

### 6.1 State

- `enum InstallTarget { android, linux }`, `AppState.target` (default
  `android`); `selectTarget` resets from the Device step.
- `WizardStep` gains `card`, `contents` (after `connect`) and `write` (after
  `install`): device, profile, journey, build, backup, unlock, connect,
  **card, contents**, review, install, **write**, firstBoot, done.
  `isSkipped`: in the Android flow `card`, `contents` and `write`; in the
  Linux flow `profile`, `journey`, `build`, `backup`, `unlock`, `connect`,
  `install` and `firstBoot`. `review` and `done` are shared; `HomeShell`'s
  `_screen` picks `CardReviewScreen` and `CardDoneScreen` for Linux.
- New state: `linuxCatalog`, `linuxCatalogError`, `drives`, `driveId`,
  `driveFingerprint` (cleared when the listing no longer has that drive with
  that fingerprint), `cardPlan`, `packs`, `keepCopy`, `verifyCard` (true),
  `typedConfirmation`, `cardRun` (`RunState`), `_cardHandle`, `_drivesHandle`.
- `canProceed`: `device` needs an installable device; `card` a drive that is
  listed, not refused, with its fingerprint; `contents` a plan (and, with a
  kept copy, an `ok` space check); `review` false (its Write button instead);
  `write` `cardRun.ok` and not a dry run.
- `busy` includes `cardRun.running`. `stopNeedsConfirmation` is also true
  while `cardRun` is in `probe`, `write`, `verify`, `firmware` or `finish`
  and not a dry run, with its own question (3.5).
- `drives --watch` runs while the card, contents and review steps show, as
  `detect` runs on connect and review today; leaving them stops it.
- `_resetFrom`: a new device, target or drive resets the plan, the
  confirmation and the card run, and cancels a running one, with the
  generation check `RunState` already has.

### 6.2 Screens

`linux_device_list.dart` (the Linux half of the Device step), `card_screen.dart`,
`contents_screen.dart`, `card_review_screen.dart`, `card_write_screen.dart`,
`card_done_screen.dart`, using `StepPage`, `Notice`, `ErrorNotice` and the
existing dialogs. Keys for tests: `target-linux`, `linux-device-<id>`,
`linux-show-all`, `drive-<id>`, `drives-show-all`, `pack-<id>`, `keep-copy`,
`write-button`, `confirm-write`, `confirm-write-yes`, `typed-size`,
`card-stage-<stage>`, `write-another`.

### 6.3 Strings

Every new string goes through the ARB files (all 22: `app_en.arb` and the
rest), with keys such as `targetAndroid`, `targetLinux`, `stepCard`,
`stepContents`, `stepWrite`, `cardTitle`, `cardSubtitle`, `cardNone`,
`driveKindCard`, `driveKindUsbFlash`, `driveKindUsbDisk`, `driveReadOnly`,
`driveTooSmall`, `driveTyped`, `driveChanged`, `contentsTitle`,
`contentsFirmware`, `contentsFiles`, `contentsTotal`, `keepCopy`,
`untestedTitle`, `untestedBody`, `eraseCard`, `deviceUntouched`,
`confirmWriteTitle`, `confirmWriteBody`, `typeSizeToConfirm`, `writeButton`,
`stopWriteTitle`, `stopWriteBody`, `cardReadyTitle`, `writeAnother`, and one
title per new error code. Stage titles, prompts, hints, guide steps, pack
names and reasons come from the engine, translated there (`catalog/i18n`).

### 6.4 Engine interface

`Engine` gains `Future<LinuxCatalog> linuxCatalog()`,
`EngineRun drives({String? device, bool all = false})`,
`Future<CardPlan> cardPlan({required String device, List<String> packs = const [], String? keepIn})`
and `EngineRun cardWrite({required String device, required String drive,
required String fingerprint, List<String> packs = const [], String? keepIn,
bool verify = true, bool dryRun = false})`. `events.dart` parses the
`linux_catalog`, `drives` and `card_plan` lines into `LinuxCatalogEvent`,
`DrivesEvent`, `CardPlanEvent`. `ProcessEngine` builds the command lines;
`FakeEngine` answers with an ARC-D (`built`), an ARC-S, a catalogued RG353V
and a deferred Retroid Pocket 5, and drives: a 32 GB card, a 4 GB USB stick,
a read-only card and a 1 TB USB disk; knobs `cardErrors` (errors the next
writes fail with, after a given stage), `holdCardWrite`, `drivesSequence`
(listings to step through: unplugging, swapping a card).

## 7. Tests (written with the work, run later)

### 7.1 Engine (`src/tests/`, plus each module's own small tests)

- `tests/linuxcat.rs`: `bundled_cards_load`; `rejects_unknown_fields`;
  `newer_format_needs_newer_installer`; `newer_min_installer_refused`;
  `malformed_sha256_refused`; `http_url_refused`; `firmware_path_rules`
  (absolute, `..`, backslash, `:`, case-only clash); `firmware_must_fit_info`;
  `fetched_newer_wins_older_ignored`; `fetch_failure_falls_back_to_bundled`;
  `installable_rules` (status, level, image, boot facts).
- `tests/cardplan.rs`: `sizes_add_up`; `default_packs_only`;
  `unknown_pack_is_bad_input`; `guides_for_android_device` and
  `..._for_stock_linux_device` and `..._single_slot`;
  `guides_translated` (German); `space_with_keep_in`.
- `tests/drives.rs` (table driven over fake raw disks):
  `sd_bus_is_card`; `usb_removable_is_card_or_flash`;
  `usb_fixed_needs_typed`; `over_512_gb_needs_typed`;
  `foreign_filesystems_need_typed`; `system_disk_never_listed`, also with
  `--all`; `virtual_disk_hidden`; `read_only_refused`;
  `too_small_with_device`; `fingerprint_stable`; `fingerprint_changes_per_field`.
- `tests/gpt.rs`: `reads_synthetic_gpt`; `guid_mixed_endian`;
  `randomise_gives_six_distinct_v4_guids`; `both_copies_agree_and_crcs_valid`;
  `names_types_offsets_unchanged`; `refuses_two_vold_entries`;
  `refuses_info_beyond_entry_7`; `refuses_missing_names`.
- `tests/bmap.rs`: `parses_bmap_2_with_sha256`; `refuses_bmap_without_checksums`;
  `refuses_ranges_outside_image`; `refuses_unsorted_or_overlapping`;
  malformed input never panics.
- `tests/fatpack.rs`: `adds_nested_files_with_long_names` (commas, mixed
  case); `link_written_as_copy`; `hidden_and_system_attributes`;
  `firmware_json_lists_every_file`; `full_fat_refused_before_writing`;
  `non_bare_image_refused`; `same_input_same_bytes`.
- `tests/cardwrite.rs` (`FileTarget` and the failing targets):
  `writes_a_card_that_reads_back`; `first_mib_written_last` (the recording
  target: info, then the backup GPT, then offset 0 last);
  `stop_at_each_stage_leaves_no_partition_table`;
  `compressed_hash_mismatch_leaves_no_partition_table`;
  `verify_failure_writes_no_gpt`; `fake_capacity_stops_after_probe`;
  `fingerprint_change_is_drive_changed`; `read_only_is_drive_protected`;
  `too_small_is_drive_too_small`; `zeroes_old_tables_and_games_start`;
  `firmware_hash_mismatch_before_card_opened`;
  `keep_in_caches_and_second_write_downloads_nothing`;
  `dry_run_touches_no_drive`; `two_runs_one_drive_is_busy`.
- `tests/events.rs`: the new codes serialize as their protocol names.
- `tests/samples.rs`: new samples, regenerated with
  `THIMSY_UPDATE_SAMPLES=1`: `linux-catalog.jsonl`, `drives.jsonl`,
  `card-plan-rg-arc-d.jsonl`, `card-write-dry-run.jsonl`, `card-write.jsonl`
  (`testcard` on a file drive), `error-drive-changed.jsonl`,
  `error-drive-fake-capacity.jsonl`, `error-verify-failed.jsonl`,
  `error-elevation-declined.jsonl`.
- `thimsy-installer/tests/cli.rs`: `card-write` without `--fingerprint` is a
  usage error (exit 2, no JSON).

### 7.2 App (`app/test/`)

- `linux_flow_test.dart`: choose Linux; the rail shows only the Linux steps;
  pick the ARC-D (the untested dialog appears once); pick the 32 GB card;
  Downloads shows the image, firmware and an off pack; Review shows the erase
  and "not changed" notices; confirm; the write screen walks the stages;
  Done shows "slot 1", the Android sentence and the first-start sentence;
  Write another card returns to the card step with the device kept.
- `card_safety_test.dart`: read-only and too-small rows can't be picked; the
  1 TB disk's Write stays disabled until its size is typed; unplugging the
  picked card clears it and disables Next; a swapped card (new fingerprint)
  clears it; Stop before the write stage needs no confirmation, during it
  does; events from a replaced run are ignored; the rail is locked while
  writing; each error code shows its title and its buttons (`drive_changed`
  goes back to the card step); switching to Android and back resets the plan.
- `events_test.dart`, `protocol_samples_test.dart`: the new lines and samples
  parse.
- `error_titles_test.dart`: every new code has a title in every language.
- `l10n_test.dart`: the new keys are in all 22 ARB files.
- `flow_test.dart`: the Android flow is unchanged (its steps and keys).

## 8. Open questions, with recommendations

1. **Signing the cards file.** Recommend minisign from the first release that
   has a key (`manifest.rs` exists; `TRUSTED_KEYS` is empty): the engine then
   refuses an unsigned fetched file and falls back to the bundled one.
2. **Streaming by default.** Recommend yes (the owner's "right to the SD
   card"; no disk space needed). If downloads often fail half-way, publish
   the image in independent zstd frames with a seek table, so a retry can
   resume from the last verified range instead of restarting.
3. **Keeping an old library.** Writing a card always erases it, the old
   games included (3.4 says so). Recommend a later "Update a Thimsy Linux
   card" flow that rewrites only the image entries and keeps games, as the
   storage job's non-destructive update (plan 8.4); not in this flow.
4. **Windows elevation.** The broker is new code running as administrator.
   Recommend it stays minimal (open by fingerprint, lock, write and read at
   offsets, flush, eject), takes no URLs or file paths, and is reviewed on its
   own.
5. **The ARC-D's slot and boot facts.** `slot 1 (TF1)` and the Android
   sentence depend on the SD-only route Phase 0 proves (plan 8.6).
   Recommend: the ARC-D stays `built` (with the untested dialog) until Phase 0
   passes, and its boot facts are corrected in the fork's override then.
6. **Package profile.** The first flow has no profile step: the handheld's
   first-boot wizard asks (decision 12 allows it). Recommend adding the
   profile later as `install.json` in the info FAT (catalog open question 5).
7. **Minimum card.** Recommend `min_bytes` 7,000,000,000 (so every card sold
   as 8 GB passes) and a recommendation of 32 GB shown on the Downloads step.
8. **Android hosts.** Not offered: the engine doesn't run on Android yet.
