# The Linux custom-firmware flow: a Thimsy Linux microSD card

Date: 2026-11-29. Implemented but not compiled: the engine's and the app's
code and tests are written, and none of it has been built or run yet. The
hosts' own drive layers (5.4 step 3, 5.6) aren't written, so on a real
computer listing and writing cards fail with `unsupported_host`. Revised
the same day after the reviews (section 9 lists what changed).

This file is the installer's half of one design. The fork's half, the device
catalog and where firmware lands on the card, is `docs/linux/DEVICE-CATALOG.md`
in the Thimsy fork (`thimsy-os-linux`, branch `step/w15-catalog`, cut from
`linux`). Section numbers written "catalog 4.5" point there.

The owner's decisions of 2026-11-29 it follows: the installer gets a
step-by-step workflow for Linux custom firmware that identifies the SD card
that will hold the image, downloads all the relevant files (the Thimsy Linux
image parts, the device's firmware and the rest) right to the SD card with
appropriate prompts, and tells the user what to do with the card when it is
finished; it uses the catalog to source each device's firmware; and for now a
Linux card boots only on the exact device it was made for.

Rules it keeps: the SD-only principle (nothing is ever written to the
handheld's internal storage; the installer never talks to the handheld at all
in this flow), the app is never elevated, the engine does every check and the
app only shows them (`engine-protocol.md`), D13 (the card is assembled from
parts by one assembler in the engine), OA-7 and device-safety-2 (an existing
games library is kept unless the user asks to erase it), OA-9 (random GUIDs
on every card), and the card rules of `linux_handheld_plan.md` 8.2, 8.4 and
8.5 (drive safety, variant questions, write order, verify), which this file
makes concrete and departs from in the places section 5.4 lists.

## 1. Summary

- On the Device step the user picks **Linux on a microSD card** instead of
  Android firmware, then an exact device from the Linux catalog (answering
  variant questions where a product has variants).
- **microSD card**: a live list of SD cards only (OA-61): a card in the
  computer's SD slot or in a USB card reader. An attached card is never
  hidden: empty slots and devices that don't answer are listed too, and a
  USB device that may be a card reader is listed with a note. Internal
  disks, USB flash drives and external disks are never listed. Empty
  slots, devices that don't answer, a card that holds the computer's
  running system, too small and read-only cards are shown disabled; an unsure USB device, a card over 512 GB and a
  card with other volumes need a typed confirmation. "My card isn't
  listed" says what to try.
- **Downloads**: what will be fetched (the device's card parts, its firmware
  files from linux-firmware and ROCKNIX, optional packs) and how large.
- **Review**: the card, what is erased, what is kept (an existing Thimsy
  games drive is kept by default, OA-7), what is not touched; Write.
- **Write**: the engine downloads and checks the firmware first, then
  assembles the card from its parts, each streamed from the release straight
  onto the card and checked, makes the info partition with the firmware,
  makes the games drive (exFAT THIMSY over the rest of the card, OA-66 A65),
  writes a partition table with the card's own GUIDs last (OA-9), and ejects
  it. The device's first start then finds the card ready. Nothing has to fit on the computer's disk unless the user asks to keep
  a copy.
- **Done**: which slot to put the card in, how to start it (a key to hold, if
  the device needs one), what the first start does, how to get back to
  Android, and that the card only starts on that model.

## 2. What exists today

- Engine (`engine/crates/thimsy-engine`): catalog, resolve, fetch (resume,
  sha256, cache), Thimsy packages, PAC and `super` editing, jobs with a
  workspace lock, USB detection, `spd_dump` flashing, run logs, 22 languages,
  minisign verification (`manifest.rs`, `TRUSTED_KEYS` empty: "A downloaded
  catalog is only used when its signature verifies"). `disk.rs` is only the
  workspace drive's free space and FAT32 check; there is **no drive
  enumeration and no card writer** yet (the plan's reserved `sdcard` crate
  does not exist).
- Catalog loading: `build.rs` embeds `installer/catalog/**/*.yaml`;
  `Catalog::from_dir` walks only `*.yaml`; `Catalog::from_files` parses
  `catalog.yaml`, `profiles/` and `devices/` and keeps every file raw in
  `files` (that is how `i18n/` is read). `CatalogRoot` is `version` and
  `release`, `deny_unknown_fields`.
- App (`app/lib`): one window, a step rail (`WizardStep`: device, profile,
  journey, build, backup, unlock, connect, review, install, firstBoot, done),
  steps skipped through `AppState.isSkipped`, `RunState` per streaming run,
  `Notice` and `ErrorNotice` widgets, the Stop confirmation
  (`stopNeedsConfirmation`), the space dialog, `FakeEngine` for tests and
  `--dart-define=FAKE_ENGINE=true`. `_resetFrom(s)` sets `furthest` to
  `WizardStep.values[s.index - 1]`, so it must never be given the first step;
  `selectDevice` calls `_resetFrom(WizardStep.profile)`.
- Catalog: Android devices only (`catalog/devices/*.yaml`; `Hardware` needs
  `android_api`). The RG DS, RG Vita Pro and others are listed as Android
  "microSD card install" candidates; that is a different job (Android
  self-installer cards) and is not this flow.
- Packaging: there is no Flatpak manifest yet. The one that comes later needs
  `--system-talk-name=org.freedesktop.UDisks2` for this flow (5.4).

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
  everything after the Device step, as changing the device does now.
- Linux lists the products of the Linux catalog (`linux-catalog`, section 4)
  in the same grid and search. Only **installable** ones are shown and
  selectable (`installable: true`: imported, published parts, boot facts and
  a board identity). "Show all" adds the rest, disabled, each with its reason
  ("Not ready yet", "Not offered: needs OpenABL written to internal
  storage").
- **Variant questions** (plan 8.4, D14). A product whose models can't be
  told apart by name or detected (H700 DDR3 or DDR4, a panel revision) is
  listed once. Picking it shows its questions under the grid, each a set of
  choices with a picture and a short "how to tell" line from the catalog:

  ```
  │ Which memory does your RG35XX Plus have?                      │
  │  (•) DDR4  [picture]   ( ) DDR3  [picture]                    │
  │  How to tell: the label under the battery says DDR3 or DDR4.  │
  ```

  There is no "not sure" answer that guesses: Next stays disabled until
  every question is answered, and the answers pick one exact device. No
  installable product has variants yet (RK3566 has none); the step is built
  and tested with `FakeEngine`.
- A device whose level is `built` (never reported working) asks once, on
  Next: "This device hasn't been tested with Thimsy Linux yet. The card may
  not start, or parts may not work. Nothing on the device itself is changed."
  [Continue] [Cancel] (plan 8.3's "untested device" confirmation).

### 3.2 microSD card

```
┌ Choose the microSD card ──────────────────────────────────────┐
│ Put the SD card in this computer's SD card slot or in a USB   │
│ card reader.                                                  │
│                                                               │
│ (•) SD card · 31.9 GB · Generic STORAGE DEVICE · NO NAME      │
│ ( ) Card reader · No card in it. Put the SD card in.   (off)  │
│ ( ) SD card · 4.0 GB · Too small: needs 7.0 GB         (off)  │
│ ( ) SD card · 15.9 GB · Write-protected: slide … up    (off)  │
│ ( ) USB device · 63.9 GB · Thimsy Installer can't tell if     │
│     this is a card reader. Choose it only if your SD card is  │
│     in it. You'll type its size to confirm                    │
│ ( ) USB device · Not responding. Unplug it, then plug it      │
│     back in. It didn't answer in time.                 (off)  │
│ ▸ My card isn't listed                                        │
└───────────────────────────────────────────────────────────────┘
```

- **Only SD cards (OA-61)**: a card in the computer's own SD slot or in a
  USB card reader. The engine decides what is a card (5.2 and
  `sd-card-detection.md`); the app only shows it.
- Live list from `drives --watch --device ID` (section 5.2). Each row: what
  it is (SD card; Card reader for a slot with no card; USB device for one
  the engine can't tell), size, vendor and model, the volume labels on it
  now, what is mounted from it, and "Has a Thimsy games drive" when the
  engine finds one at this device's games start.
- **Never hidden** (the owner, 2026-11-29: "We can't have users have cards
  attached and not be able to find them in the installer"): a card is
  listed whatever reader it is in: a USB reader that doesn't name itself,
  every slot of a multi-slot reader, a built-in reader on USB or PCIe, a
  card put in after the list opened, a reader whose card shows up late. A
  USB device the engine can't tell from a flash drive is listed as "USB
  device" with the note "Thimsy Installer can't tell if this is a card
  reader. Choose it only if your SD card is in it.", and its Write needs
  the size typed (3.4).
- Shown but disabled: a slot with no card ("No card in it. Put the SD
  card in."), a device that didn't answer ("Not responding. Unplug it,
  then plug it back in." and "It didn't answer in time." or "It
  reported an error.", from its `probe`), write-protected
  ("Write-protected: slide the card's lock switch up"), too small for this
  device ("Too small: needs 7.0 GB"), and a card that holds the computer's
  running system, a computer started from its SD card ("This card is
  running your computer's system"; OA-65 item 2: listed, never hidden,
  never written).
- **Never listed**: the computer's internal disks (every disk on SATA,
  ATA, NVMe, SAS, SCSI, RAID or PCIe, whatever its hot-plug flags say,
  unless it sits behind a card reader's PCI device or driver), eMMC,
  virtual disks, external disks (on USB when they say so: a
  SATA or NVMe bridge or a disk that reports it spins, multi-bay docks
  included, or "SSD" or "HDD" in the name; on Thunderbolt, FireWire and
  other buses always), and USB flash drives that say so (by their id or a
  flash drive brand name). A USB device that reports a fixed medium and
  nothing else is listed as "USB device": some readers report their card
  so. There is no "Show all": nothing that could be a card
  is held back, and nothing else is ever offered.
- **My card isn't listed** (collapsed, under the list): push the card all
  the way in; take it out and put it back (the list updates by itself);
  plug a USB reader straight into the computer, not a hub, or try another
  port; a reader listed with no card can't read the card, so try another
  card or reader; only SD cards are listed, not USB flash drives or
  external disks; on a Mac, allow Thimsy Installer to use removable
  volumes (System Settings > Privacy & Security > Files and Folders),
  since without it macOS lists no drives at all (Raspberry Pi Imager
  issue 973).
- The pick is bound to the drive's fingerprint. If the drive goes away or its
  fingerprint changes (another card in the same reader), the pick is cleared
  and a notice says "The card was removed or changed. Choose it again." The
  one exception is the installer's own wipe during a failed write (3.5). A
  card put into an empty slot keeps the slot's row and can be picked.
- Nothing at all: an empty state with the same sentence as the subtitle
  and a small picture of a card going into a reader. When the engine
  can't list drives at all, the app says it stopped looking for cards,
  with Try again, never "No card found yet".
- Next needs a pick.

### 3.3 Downloads

```
┌ What will be downloaded ──────────────────────────────────────┐
│ Thimsy Linux 0.1.0-alpha1 for the Anbernic RG ARC-D   612 MB  │
│   ▸ 5 parts: boot loader, kernel, system, settings            │
│ Device firmware: 5 files (linux-firmware, ROCKNIX)    204 KB  │
│   ▸ Files and licences                                        │
│ Extras                                                        │
│   [ ] USB Wi-Fi and Bluetooth adapters                        │
│       Firmware for USB Wi-Fi and Bluetooth adapters · 4.8 MB  │
│ Total: 612 MB, written straight to the card.                  │
│ ▸ Advanced: [ ] Keep a copy on this computer  [Folder…]      │
└───────────────────────────────────────────────────────────────┘
```

- From `card-plan` (section 5.3): the release and the card's parts (each
  with what it is, "Boot loader", "Boot loader (second stage)", "Linux kernel
  and device tree", "System", "Settings partition", and its download size),
  the firmware (count, size, where from), each pack with a switch, and the
  total. The firmware is the device's own list (OA-62), not the family's:
  204 KB in 5 files on the RG ARC-D, about 4 MB at most on the Rockchip, Allwinner
  and Amlogic devices (about 5 MB with the USB adapter pack), and up to about 45 MB on the Qualcomm ones (the AYN
  Thor; the fork's firmware-sizes.md, section 11).
- The pack: "USB Wi-Fi and Bluetooth adapters", with "Firmware for USB
  Wi-Fi and Bluetooth adapters" and its size under it. Off unless the
  catalog says otherwise. On a device whose Wi-Fi comes from a USB adapter
  it is on by default: the switch is on and can't be turned off, and a line
  under it says "Always on for this device: its Wi-Fi comes from a USB
  adapter." A pack that doesn't fit the card's info partition with the
  device's own firmware has its switch off and disabled, and a line in the
  error colour says "It doesn't fit on this device's card, so it can't be
  added." It is never squeezed in: the engine refuses it (`bad_input`) if
  it is asked for anyway. Review lists the packs that are on ("Extras").
- "Files and licences" expands to each firmware file: its path, what it is
  for (Wi-Fi, Bluetooth, GPU…), where it comes from, and its licence as the
  catalog records it.
- "Keep a copy on this computer" (advanced, off): the parts and firmware are
  downloaded into the workspace's cache first (named by the start of their
  sha256 and their name, so a part two devices share is kept once), then
  written; a second card writes from the copy, and an interrupted download
  resumes. When on, the space check runs (in `card-plan`, and again at the
  start of `card-write`) and the existing space dialog handles a full
  drive.
- Untested device: the notice from 3.1 stays visible here.

### 3.4 Review

```
┌ Review ───────────────────────────────────────────────────────┐
│ Device     Anbernic RG ARC-D                                  │
│ Card       SD card reader · 31.9 GB · NO NAME                 │
│ Downloads  612 MB                                             │
│ ⚠ Everything on this card is erased.                          │
│ ✓ Your RG ARC-D is not changed: Android and its internal      │
│   storage stay as they are.                                   │
│ ▸ Advanced: [ ] Dry run   [x] Check the card after writing    │
│                     [ Write the card ]                        │
└───────────────────────────────────────────────────────────────┘
```

On a card with a Thimsy games drive at this device's games start (the
engine's `library` field, 5.2), the erase line becomes a choice:

```
│ This card has a Thimsy games drive (29.4 GB, THIMSY).         │
│ (•) Keep the games drive. Only the Thimsy system is replaced. │
│ ( ) Erase everything, the games too.                          │
```

- **Keep is the default**, because OA-7 says D60 never formats an existing
  games library and "a fresh start is a format from the PC (or a future
  installer option)"; "Erase everything" is that installer option. With
  Keep, the engine writes nothing inside the games drive (only the backup
  partition table in the card's last sectors, past it), gives it its
  table entry as D60 would, and does not run the full capacity probe
  there (5.4). This conflicts with plan 8.5's
  probe over the whole card, and the owner has not ruled on it: section 8,
  question 1. Until then the design follows OA-7 and device-safety-2.
- Write opens a confirmation, naming the card's model, size and labels:
  "Erase this card and write Thimsy Linux?" (erase), or "Write Thimsy Linux to
  this card? The games drive is kept; everything else on the card is
  replaced." (keep). When the engine marks the drive `typed` (a USB device
  it can't tell is a card reader, a card over 512 GB, or one with NTFS,
  APFS, HFS+, ext4 or BitLocker volumes), the dialog has a field and the
  button stays
  disabled until the user types the drive's size in whole GB as shown
  ("1000"): a number, so it needs no translation. The app passes it as
  `card-write --confirm-size`, and the engine refuses to write a `typed`
  drive without the right number (`bad_input`), so a slip in the app can't
  skip the dialog. For an unsure USB device the dialog repeats its note.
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
│ ● Writing the card                                            │
│   Downloading and writing: System ███████░░░ 412 of 580 MB    │
│ ○ Checking the card                                           │
│ ○ Adding the firmware                                         │
│ ○ Finishing the card                                          │
│ ○ Ejecting the card                                           │
│ Don't remove the card.                         [ Stop ]       │
└───────────────────────────────────────────────────────────────┘
```

- One line per engine stage (section 5.4), the current one with its progress
  bar and label ("Downloading and writing: {part}", and its bytes). Prompts show above
  the list: `allow_disk_access` ("Windows will ask whether Thimsy Installer
  may make changes. Choose Yes." / "Enter your Mac's password to let Thimsy
  Installer write the card." / "Enter your password to let Thimsy Installer
  write the card.").
- Stop: before anything is written to the card, it stops at once. Once the
  card is being written it asks "Stop writing? The card will be left empty,
  and you can write it again." (keep: "Stop writing? The card won't start,
  but its games drive is kept. You can write it again."). The card never ends
  up half-bootable (section 5.4).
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

- **Trying again after the card was wiped.** From step 4 of the write job the
  card has no partition table, so its fingerprint changes and the live
  listing would clear the pick. Every error after step 4 therefore carries
  `drive_after`: the drive's path, serial, size and the fingerprint the
  engine computed from its handle after its own wipe. While that error is
  shown, the app keeps the pick when the listing shows a drive with the same
  path, serial and size and exactly that fingerprint, and rebinds it. Any
  other change clears the pick as usual. "Try again" then goes back to Review
  and asks for the erase confirmation again (typed when the drive is
  `typed`). A run in keep mode writes nothing inside the games drive, so
  after it fails or is stopped the games drive is still intact: the card
  has no partition table, but `drives` finds the games drive by its exFAT
  (5.2), so the retry (or a new pick of the same card after a Stop) offers
  Keep again, selected, and keeps it. After an erase-mode run the games
  drive is gone, as the user chose.
- Next appears once the result is `ok` and goes to Done. A dry run ends on a
  summary of the plan instead ("Dry run finished: nothing was written").

### 3.6 Done

```
┌ Your card is ready ───────────────────────────────────────────┐
│ 1. Take the card out of this computer.                        │
│ 2. Put it in slot 1 (TF1) of your Anbernic RG ARC-D.          │
│ 3. Turn the RG ARC-D on. It starts Thimsy from the card.      │
│ 4. The first start finds your games drive and keeps it.       │
│ • To start Android again, turn the device off and take the    │
│   card out. Android and the internal storage are not changed. │
│ • This card only starts on this model: Anbernic RG ARC-D.     │
│ • If Android or a computer offers to format or set up the     │
│   card, choose No or Cancel.                                  │
│ • After the first start the card shows one drive, THIMSY,     │
│   for your games.                                             │
│        [ Write another card ]   [ Free up space ]             │
└───────────────────────────────────────────────────────────────┘
```

- The steps come from `card-plan`'s translated `guides` (section 5.3), built
  from the catalog's boot facts (catalog 4.1): `slot` and `slot_label`,
  `start`, `back_to_internal`, `internal` and `first_boot_minutes`, and from
  the write's result.
- `ejected: false` (the eject failed): step 1 becomes "Eject the card in your
  computer's file manager, then take it out." and a notice says "Thimsy
  Installer couldn't eject the card. The card is complete."
- A device that needs a key: step 3 becomes "Hold {keys} and turn the
  {device} on. Let go when the screen lights up." (or the boot-menu text).
- Step 4 says "The first start finds your games drive and keeps it." when
  the card already has its games drive: the installer made it (OA-66 A65)
  or kept it (keep mode). On a card left with no games drive (under 64 MiB
  after the games start), step 4 is "The first start takes longer, up to {minutes} minutes, while Thimsy
  sets up the games drive on the card. Don't turn it off." `card-plan`,
  before a card is chosen, gives that text too.
- "Write another card" goes back to 3.2 with the same device and options; with
  a kept copy it downloads nothing.
- "Free up space" is the existing section, shown only when a copy was kept.

## 4. The Linux catalog in the installer

The installer reads one file: the release's cards file (catalog 4.5). It does
not edit it and keeps no second copy of its data.

- **Bundled:** `installer/catalog/linux/cards.json`, the copy from the newest
  release when the installer was built. `build.rs` embeds `linux/*.json`
  beside the YAML (it walks `*.yaml` only today), and `Catalog::from_dir`
  does the same for `--catalog DIR` (it also walks `*.yaml` only);
  `from_files` already keeps every file raw in `files`, so `linuxcat.rs`
  reads it from there.
- **Fetched, only when signed.** A fetched cards file is a catalog: it adds
  devices and names the URLs every byte comes from. So it follows
  `manifest.rs`'s rule: it is used only when its minisign signature verifies
  against `TRUSTED_KEYS`. While `TRUSTED_KEYS` is empty, `linux-catalog`
  does not fetch at all and uses the bundled copy, with a `log` line saying
  why; a new device or a firmware fix then needs a new installer build.
  Once a key exists, `catalog.yaml` gains `linux: { cards_url, sig_url }`
  (`CatalogRoot` gets the optional field) pointing at the fixed release tag
  the fork publishes to (`.../releases/download/linux-cards/thimsy-linux-cards.json`
  and its `.minisig`, catalog 4.5 step 7; not `latest/download`, which skips
  prereleases). `linux-catalog` fetches both (10 s timeout); the engine uses
  the file when the signature verifies, it parses and checks, and its
  `(release, manifest_version)` is newer than the bundled one; otherwise the
  bundled one, with a `log` line saying why. The verified copy and its
  signature are cached in the user's state folder and verified again on each
  read, so the next run works offline.
- **Checks** (`linuxcat.rs`, serde `deny_unknown_fields`, the same style as
  `package.rs`): `kind` is `thimsy-linux-cards`; `format` 1 (a higher one:
  `bad_package`, "needs a newer installer"); `min_installer` not newer than
  this installer; every sha256 is 64 lowercase hex digits; file names plain;
  URLs `https://` only (test builds also take `file://`); firmware paths
  relative, no `..`, no backslash, no FAT-invalid characters, no case-only
  clashes; every layout is consistent (entries in order, aligned, inside the
  image, the info entry right behind `data`, exactly one entry vold mounts,
  at entry 7 or lower, the games start 2 MiB after info); every installable
  device has its parts, each part fits its region, boot facts, a
  `board_id`, and default firmware that fits its info partition by the FAT
  spec's count (catalog 6.1.1); variant answers pick exactly one device.

## 5. The engine

### 5.1 New modules

In `thimsy-engine/src`, so the tests follow `src/tests/`:

| Module | What |
|---|---|
| `linuxcat.rs` | the cards file: types, parse, checks, bundled or fetched and signed |
| `cardplan.rs` | a device's plan: parts, files, sizes, packs, translated guides |
| `drives/mod.rs`, `drives/{windows,macos,linux}.rs` | listing, classification, fingerprint, the library probe; test hooks like `detect.rs` |
| `bmap.rs` | bmap 2.0 (per-range sha256) reader, with `roxmltree` |
| `gpt.rs` | GPT build and read: protective MBR, both headers, entries from a layout, CRC32, mixed-endian GUIDs, the vold check |
| `fatpack.rs` | makes the info FAT whole, in memory, by the fork's spec (`docs/linux/info-fat.md`); no FAT crate |
| `exfat.rs` | formats the games drive's exFAT by Microsoft's exFAT specification (OA-66 A65): boot regions and their checksum, FAT, allocation bitmap, up-case table (the specification's recommended one, checksum `E619D30Dh`) and its checksum, root folder with the label; no exFAT crate |
| `cardwrite.rs` | the assembler and write job (5.4) over a `Target` (write at, read at, flush, size), with `FileTarget` for tests; `card-assemble` uses it with a file target |
| `broker.rs` | Windows only: the elevated `disk-broker` and its pipe protocol |
| `mountveto.rs` | macOS only: a DiskArbitration mount-approval callback that refuses every mount of the target disk until eject |

New dependencies, to be added when the work is done: `getrandom` (random
GUIDs), on Linux `zbus` (UDisks2), on macOS DiskArbitration and IOKit through
their C APIs (`core-foundation`); new `windows-sys` features for disk I/O,
IOCTLs, Configuration Manager eject and pipes. `zstd`, `sha2`, `roxmltree`,
`minisign-verify` and `ureq` are already there. This is the plan's `sdcard`
writer, kept inside the engine for now; it can move to its own crate later.

### 5.2 Commands

`linux-catalog [--cards FILE] --json` (no log): one line.

```json
{"type":"linux_catalog","release":"0.1.0-alpha1","manifest_version":1,"source":"bundled",
 "products":[{"id":"anbernic-rg-arc-d","name":"Anbernic RG ARC-D","maker":"Anbernic",
   "family":"rk3566","soc":"Rockchip RK3566","questions":[],
   "devices":[{"id":"anbernic-rg-arc-d","answers":{},"status":"imported","level":"built",
     "installable":true,"reason":null,"min_bytes":7000000000,"download_bytes":612203610}]}]}
```

`reason` is translated; `source` is `bundled`, `fetched` or `cached`. A
product with variants has `questions` (`id`, translated `text`, `answers`
with `value`, translated `text`, `how_to_tell` and `picture` with its URL
and sha256, fetched and cached on demand) and one device per answer set.
`linux-catalog` fetches each picture into `pictures` in the user's state
folder, checks its size and sha256, and gives the local copy as
`picture.path` (null when it couldn't be fetched; after one fails to
download the rest aren't tried). It still prints one line.

`drives [--watch] [--device ID] --json` (no log): a `drives` line, again on
every change with `--watch`. The engine waits on the host's disk events
(Windows `CM_Register_Notification`, macOS DiskArbitration, Linux UDisks2
signals), lists again once they settle (400 ms), and lists at least every
2 s in any case: a card put into a reader that is already plugged in
raises no device event on Windows, and the poll re-reads each known slot's
media state. Each device is asked in its own thread with a 3 s limit
(`drives::Prober`), so one hung device never holds up or hides the others.

```json
{"type":"drives","drives":[{"id":"…","path":"\\\\.\\PhysicalDrive3",
  "kind":"sd","reader":"usb_id","bus":"usb","vendor":"Generic","model":"STORAGE DEVICE",
  "serial":"…","usb_id":"05e3:0751","slot":"…","lun":0,
  "media":true,"probe":"ok","problem":null,
  "bytes":31914983424,"sector_bytes":512,"read_only":false,
  "labels":["NO NAME"],"filesystems":["fat32"],"mounted":["E:\\"],
  "partitions":[{"offset":4194304,"bytes":31910789120,"filesystem":"fat32","label":"NO NAME"}],
  "library":null,
  "confirm":"plain","confirm_reason":null,"refused":null,
  "fingerprint":"…"}]}
```

The drive layers report evidence (`RawDisk`: media, probe, SD protocol,
mmc type, eMMC, the USB and PCI device above the disk, the reader's
enumerator or driver, slot and LUN; where each comes from per host is in
`sd-card-detection.md`); `drives::identify` decides, in this order:

1. **Never**: a system or virtual disk; eMMC (Linux mmc type `MMC` or
   `SDIO`, Windows `BusTypeMmc`, boot and RPMB areas).
2. **`sd`, firm**: the host says SD (`sd_protocol`: Windows `BusTypeSd`,
   macOS "Secure Digital", Linux mmc type `SD` or `SDcombo`, also behind a
   USB reader); a disk on the SD or MMC bus (`sd_slot`); behind a PCI SD
   host (class 0805) or a known PCI card reader such as Realtek's RTS5xxx
   (`pci_reader`); run by a reader's own driver (`reader_driver`: Windows
   enumerators such as `RTSPER`, `SD`, `O2SD`; Linux `ums-realtek`,
   `rtsx_usb`, `rtsx_pci`). These override the bus: a built-in reader that
   Windows puts on SCSI is a card's slot.
3. **Off USB**: `maybe` for a disk that names itself a card reader (and
   no disk) with a removable medium or none: a built-in reader on a
   vendor driver no table knows. **Never** for any other disk not on USB
   (internal disks on SATA, ATA, NVMe, SAS, SCSI, RAID or PCIe, whatever
   their hot-plug flags; eSATA, Thunderbolt and FireWire disks). This
   answers question 9 (OA-61).
4. **Never (USB)**: a disk's own hardware, a SATA or NVMe bridge's id or
   a medium the device itself says spins (never Linux's sysfs
   `queue/rotational`, which is 1 for USB readers too). No reader has
   either, so it comes first: a multi-bay dock has a slot per bay.
5. **`sd` (USB)**: a known reader `vid:pid` (`usb_id`).
6. **Never (USB)**: "SSD", "HDD", "SATA", "NVMe" or "hard disk" in the
   name, with no reader's name.
7. **A reader's sign (USB)**: a second disk under the same USB interface,
   i.e. a multi-slot reader (`multi_slot`); an empty slot, which a flash
   drive never has (`empty_slot`); a reader's name ("Card Reader",
   "SD/MMC", "microSD", "*Reader*SD*" and the like: `name`). `sd`, or
   `maybe` when a disk's name or a flash drive's sign is there too.
8. **Never (USB)**: with no sign of a reader, a flash drive that says so
   (its id, udisks' thumb flag, "Cruzer", "DataTraveler", "JetFlash" and
   other brand names; not "Flash Disk" or "USB Disk", which nameless
   readers use too).
9. **`maybe`**: every other USB device, one that reports a fixed medium
   included (some readers report their card so). Listed, `typed`
   (`unsure`).

The rules use one listing only, never an earlier one, so the fresh
listing `card-write` checks against (5.4 step 1) decides the same. A
nameless single-slot reader is `sd` while it is empty and `maybe` once the
card is in.

- `kind`: `sd` or `maybe`; `reader`: what showed an `sd` drive is a card
  (above), null for `maybe`.
- `media` false is an empty slot (`bytes` 0, no partitions); `probe` is
  `ok`, `timeout` or `error`; `problem` is the host's own words when it
  isn't `ok` and the host gave any, else null (the app words it from
  `probe`).
- `confirm`: `plain`, or `typed` with `confirm_reason` `unsure` (every
  `maybe`), `large` (over 512 GB) or `filesystems`.
- `refused`: `not_responding`, `no_card`, `read_only`, `too_small` (with
  `--device`: below its `min_bytes`), or null.
- `library` (with `--device`): when a partition starts at the device's games
  start and the OS reports it exFAT, `{"offset", "bytes", "label"}`; on a
  disk with no partition table, also when a complete exFAT (boot sector,
  allocation bitmap and up-case table, as D60 checks) starts there, read
  from the disk, with its size and label from the exFAT: a keep-mode write
  that failed or was stopped leaves the card so. The engine confirms it
  from the raw handle at write time (5.4 step 3). Null otherwise.
- `fingerprint`: sha256 over path, bus, vendor, model, serial, size, sector
  size, the partition table's id and the partition offsets (plan 8.5).
- The protocol doc has every field (`engine-protocol.md`).

`card-plan --device ID [--pack ID]... [--keep-in DIR] --json` (no log): one
line.

```json
{"type":"card_plan","device":"anbernic-rg-arc-d","device_name":"Anbernic RG ARC-D",
 "release":"0.1.0-alpha1","installable":true,"level":"built",
 "parts":[{"name":"idbloader","title":"Boot loader","bytes":1048576,"download_bytes":180224},
          {"name":"root","title":"System","bytes":812646400,"download_bytes":608174080}],
 "image_bytes":2660237312,
 "firmware":{"files":5,"bytes":203610,"sources":["linux-firmware 20260309","ROCKNIX 20261101"],
   "list":[{"path":"rtw88/rtw8821c_fw.bin","purpose":"wifi","source":"linux-firmware 20260309","licence":"…","bytes":139472}]},
 "packs":[{"id":"usb-adapters","name":"USB Wi-Fi and Bluetooth adapters",
   "summary":"Firmware for USB Wi-Fi and Bluetooth adapters","note":null,
   "default":false,"fits":true,"on":false,"bytes":4800000}],
 "download_bytes":612203610,"min_bytes":7000000000,"recommended_bytes":32000000000,
 "space":null,
 "guides":{"insert":[{"title":"…","body":"…","link":null}],"boot":[…],"first_boot":[…],"notes":[…]}}
```

- `space` is set with `--keep-in`: the same fields as the `space` command
  (`need`, `free`, `ok`, `reason`, `hint`).
- The firmware figures are the RG ARC-D's own list as the fork measured it
  at linux-firmware 20261124 (5 files, 203,610 bytes); the pack's 4.8 MB is
  approximate.
- `packs`: each pack's translated `name` and `summary`, `default`, `on`,
  `bytes` (what it adds), `fits` and `note` (why it is always on, or why it
  can't be added); `engine-protocol.md` has the rules.
- An unknown pack, or one that doesn't fit, is `bad_input`; a device that
  isn't installable gives the plan with `installable: false` and its
  reason.

`card-write --device ID --drive PATH --fingerprint FP (--keep-library |
--erase-library) [--confirm-size GB] [--pack ID]... [--keep-in DIR]
[--no-verify] [--dry-run] --json` (streaming, logged): stages in section
5.4, then:

```json
{"type":"result","ok":true,"device":"anbernic-rg-arc-d","drive":"\\\\.\\PhysicalDrive3",
 "release":"0.1.0-alpha1","parts":5,"firmware_files":5,"firmware_bytes":203610,
 "disk_guid":"…","library":"erased","verified":true,"ejected":true,
 "drive_after":{"path":"\\\\.\\PhysicalDrive3","serial":"…","bytes":31914983424,"fingerprint":"…"},
 "kept":null,"plan":["…"]}
```

- One of `--keep-library` or `--erase-library` is required when the drive
  has a library (`bad_input` otherwise); without a library, `--keep-library`
  is `bad_input`. `library` in the result is `kept`, `erased` or `none`.
- `plan`: the write plan as text lines (the regions, in order), always; on a
  dry run it is the main output.
- Error lines after step 4 carry `drive_after` too (3.5).
- Run log: `<time>Z-card-write-<device>.log`, in `DIR/logs` with `--keep-in`,
  else in the user's log folder (as `unlock`).
- With `--keep-in DIR` it holds the workspace lock (`busy` otherwise); the
  cache is `DIR/cache/linux/` (parts and firmware by sha256).
- Always (with `--keep-in` too), an engine-wide lock on the drive (a lock
  file in `locks` in the user's state folder, named by the drive's path,
  not the fingerprint, which the wipe changes) stops two runs writing one
  card (`busy`).

`card-assemble --device ID --out FILE [--pinned-guids] [--no-firmware]
[--cards FILE] --json` (streaming, logged): the same assembler into a regular
file, no drive and no elevation; `--out` must be a new path or a regular
file. The fork's release build runs it to make
complete images for certified devices and, with `--pinned-guids
--no-firmware`, to check that the parts give genimage's image byte for byte
(D13; catalog 4.5 step 5). The release build's ordinary engine runs it:
`card-assemble` alone takes `file://` addresses in a cards file in every
build, so the parts can come from the build's own folder before they are
published (`card-write` and the rest take only `https://`, outside test
builds). Not shown in the app.

The protocol doc (`engine-protocol.md`) gains these five commands, the new
stages, prompts and error codes, and the samples below.

### 5.3 Guides

The catalog carries facts, not sentences; the engine turns them into steps
in English source text and translates them through `catalog/i18n/*.yaml`, as
it does device guides now. Templates, with `{device}`, `{slot}`, `{label}`,
`{keys}` and `{minutes}`:

- insert: "Take the card out of this computer." (`ejected: false`: "Eject the
  card in your computer's file manager, then take it out."); "Put it in slot
  {slot} ({label}) of your {device}." (without "({label})" when there is
  none; "Put it in your {device}'s card slot." for one slot).
- boot, from `start`: `none`: "Turn the {device} on. It starts Thimsy from the
  card."; `hold`: "Hold {keys} and turn the {device} on. Let go when the
  screen lights up."; `menu`: "Hold {keys} while you turn the {device} on, then
  choose the card in the menu." `{keys}` joins the translated key names with
  the language's "and".
- first boot: "The first start takes longer, up to {minutes} minutes, while
  Thimsy sets up the games drive on the card. Don't turn it off." (when the
  card already has its games drive, made by the installer or kept: "The
  first start finds your games drive and keeps it.").
- notes, from `back_to_internal` and `internal`: `remove_card` with
  `android`: "To start Android again, turn the device off and take the card
  out. Android and the internal storage are not changed."; `remove_card` with
  `stock-linux`: "To start the device's own system again, turn it off and
  take the card out."; `hold`: "To start Android with the card in, hold
  {keys} while you turn the device on."; `none`: no sentence. Then "This card
  only starts on this model: {device}."; "If Android or a computer offers to format or
  set up the card, choose No or Cancel."; "After the first start the card
  shows one drive, THIMSY, for your games."

### 5.4 The write job

Stages and their titles (English source, translated): `check` "Checking",
`fetch_firmware` "Downloading the firmware", `unmount` "Getting the card
ready", `elevate` "Asking for permission", `probe` "Checking the card's real
size", `write` "Writing the card" (its progress label "Downloading and
writing: {part}"), `verify` "Checking the card", `firmware` "Adding the
firmware", `finish` "Finishing the card", `eject` "Ejecting the card"; with
`--keep-in`, `download` "Downloading" between `fetch_firmware` and
`unmount`.

1. **check.** The cards file and the device (installable; this host can
   write cards); the drive from a fresh listing: present, the same
   fingerprint, not read-only, at least `min_bytes`, not refused, and the
   library flag matching the chosen mode. An empty slot or a device that
   doesn't answer is `drive_changed`. The packs asked for are known and
   fit the info partition with the device's own firmware and its default
   packs, by the FAT writer's count; one that doesn't is `bad_input`, never
   squeezed in. Errors: `drive_changed`, `drive_protected`,
   `drive_too_small`, `bad_input`.
2. **fetch_firmware.** Every firmware file of the device and the chosen
   packs, each from its URLs in order, checked by size and sha256, by the
   download cache's rule (`Cache::get`): at each address an attempt that
   got nothing is tried again, up to three of them (attempts that make
   progress don't count); a resumed download that doesn't match is
   downloaded once more from the start; a file with the wrong sha256 moves
   on to the next address. `hash_mismatch` when the last address gave a
   wrong file, else `download_failed`. Into a temporary folder (removed at
   the end; folders that killed runs left, over a day old or of a process
   that has ended, are removed first), or the cache with `--keep-in`; then each is
   read into memory for `fatpack`. Peak memory is the firmware plus the
   whole info volume (64 MiB on RK3566, 96 MiB at most: SM8250's,
   SM8550's, SM8650's and SM8750's, by the fork's OA-63), which
   a computer that writes cards has to spare. Reading the files from disk
   while `fatpack` makes the volume would lower it, if a device's firmware
   ever grows that large.
   `thimsy-release` files come out of the release's fixes tar, which is
   checked first. Then `fatpack` makes the whole info FAT in memory (the
   README, `firmware/`, the licence texts, `firmware.json`; catalog 6.1.1;
   64 MiB on RK3566); a full FAT is `bad_package`. A pack that doesn't fit
   never gets here: step 1 refuses it (`bad_input`), before anything is
   downloaded. Nothing has touched the
   card yet, so a failure here leaves it as it was.
3. **unmount, elevate.** On macOS, first register the mount veto
   (`mountveto.rs`) for the disk and all its partitions; it refuses every
   mount until step 10 ends, so nothing mounts the card's new FAT (plan
   8.5). Unmount every volume of the drive and open it for exclusive raw
   access (plan 8.5's table): Windows through the elevated `disk-broker`
   (one UAC prompt, `allow_disk_access`); macOS `authopen` (one password
   dialog); Linux UDisks2 `OpenDevice` (one polkit prompt). There is no
   `pkexec` fallback: a Linux host without UDisks2 gets `unsupported_host`
   with a hint, and the Flatpak build needs
   `--system-talk-name=org.freedesktop.UDisks2`. Declined:
   `elevation_declined`; a volume that won't unmount: `drive_busy`. The
   process holding the handle recomputes the fingerprint **from that
   handle** and re-applies the rules (the drive layer refuses a system,
   virtual or internal disk from the handle; the writer checks the handle's
   read-only flag, `drive_protected`, and the fingerprint covers the size);
   a difference is `drive_changed`. Only cards with 512-byte sectors are
   written (every SD card and reader reports them): another size, in the
   listing or from the handle, is `unsupported_host`. In
   keep mode it also reads the exFAT at the games start and checks it as D60
   does (boot sector, allocation bitmap and up-case table in the first root
   cluster, REV4-4), on a card whose table has an entry there or, after a
   keep run that failed, a card with no table at all; if it is not
   complete, `drive_changed` ("The games drive on this card is not
   complete").
4. **Zero the old tables.** Always: the card's first 1 MiB (the old
   protective MBR and primary GPT), and the old backup GPT's sectors, found
   from the old primary header before it is zeroed (its last 33 sectors on a
   GPT card). Erase mode also zeroes the card's last 1 MiB and 1 MiB at the
   layout's games start (an old library's exFAT boot region), before step 9
   makes a fresh games drive. **Keep mode writes nothing inside the games
   drive**: its only writes past the games start are the old backup GPT
   and, in step 9, the new one, which by GPT's rules lie after the last
   usable sector, so they touch no partition, and the engine checks that
   against the old table and the kept exFAT's size first. On a card with no table (a keep run that failed) it writes
   nothing at or past the games start at all. Flush. From here until the last write
   of step 9, the card has no partition table. The engine computes
   `drive_after` from its handle before the first zero is written (the
   handle's size and no table), so errors of the wipe itself carry it too,
   and checks after the flush that the card reads back with no table.
5. **probe.** The capacity probe (plan 8.5 step 2): random blocks at the
   last MiB and spread over the reported size, read back uncached, then
   zeroed. After the writes the first MiB (zero since step 4) must still
   read zero, and no block may show up again where a card that drops its
   high address bits would put it (its address modulo each power of two
   from 2 MiB up). A mismatch or a block found lower down:
   `drive_fake_capacity`; a read
   that fails (the card pulled out, a failing card): `verify_failed`. In keep
   mode the probe stays inside the image region (from 1 MiB to the image's
   end): a card that already held a working library at its full size is less
   likely to be counterfeit, but this is a weaker check, and question 1 of
   section 8 asks the owner about it.
6. **write.** For each part in the layout's order (`idbloader`, `uboot`,
   `boot`, `root`, `data`): download it (`ureq`), hash the compressed stream,
   decompress (`zstd`), and write its bmap's mapped ranges at its region's
   offset in aligned 4 MiB blocks, in one thread (the download, the
   decompression and the writes of a part take turns). Ranges its bmap does
   not map are left as they are, as bmaptool does; the fork's lock checks
   that every part's bmap maps every non-zero block. The first 1 MiB is
   **held back** in memory (the protective MBR and primary GPT the engine
   builds in step 9, and the first part of the `idbloader`, which starts at
   32 KiB). At each part's end: its compressed sha256 and its decompressed
   length and sha256 must match the cards file (`hash_mismatch`; so is a
   stream the decoder refuses once all of it has arrived, while a download
   that breaks off is tried again). Progress:
   "Downloading and writing: {part}", bytes of the compressed file. A part
   whose hash is already in the cache (`--keep-in`) is written from there.
   With `--keep-in`, every part and every bmap is downloaded into the cache
   after step 2 and before step 3 (stage `download` "Downloading"), so the
   card is never left wiped while a part downloads; without it, only the
   bmaps are fetched then, and each part streams in this step.
7. **verify** (unless `--no-verify`). Flush, then read back every mapped
   range of every part uncached and check it against the part's bmap sha256,
   taking the held-back bytes from memory. `verify_failed`.
8. **firmware.** Write the info FAT made in step 2 to the info region, flush,
   read it back uncached and compare. `verify_failed`.
9. **finish.** Make the games drive (below, "Before the first start"),
   then build the GPT from the layout: the entries with their names,
   types, offsets and sizes, the games entry when the card gets one, and a
   fresh random version-4 GUID for the disk and for each entry from the OS
   (distinct from each other and from the layout's pinned ones; OA-9, so
   D60firstboot's step R finds no pinned GUID and leaves them). Check it
   (exactly one entry vold mounts, at entry 7 or lower: games when the card
   has it, else info; `bad_package` otherwise). Write the backup GPT at the
   card's end (at the image's end when the card has no games entry), flush,
   verify; then the held-back first 1 MiB **last**, flush, verify. Only this
   last write makes the card a card.
10. **eject.** Eject before releasing the handle where the OS allows it, so
    nothing mounts the new FAT in between: macOS `diskutil eject` (or
    DiskArbitration's eject) while the veto still holds, then the veto ends;
    Linux UDisks2 `Drive.Eject` with the file descriptor still open, then
    close; Windows, in the broker, `IOCTL_STORAGE_EJECT_MEDIA` on the open
    physical-drive handle, else `CM_Request_Device_Eject` on the USB device
    right after closing it. An eject that fails is a `warn` log and
    `ejected: false`, not an error: the card is complete, and the Done step
    tells the user to eject it (3.6). If Windows or a Linux desktop mounts the
    info FAT before the user ejects it, the OS may add its own folders there
    (`System Volume Information`); Linux ignores them.

Cancelling or failing at any point before step 9 leaves a card with no
partition table: blank to every OS, never half-bootable; in keep mode the
games drive's sectors are untouched, `drives` still lists it (5.2), and the
retry keeps it. On success the result's `drive_after` has the fingerprint of
the card with its new table, which a fresh listing shows. The app's Stop kills the engine; the
Windows broker watches the engine and its pipe and stops writing when either
goes away (plan 8.5).

**Before the first start (OA-66 A65).** The owner: "Let's do as much of
the installation as we can before the user boots the device." The engine
does D60firstboot's work while it writes the card, so D60firstboot (the
fork's `etc/init.d/deferred/D60firstboot`, `linux/docs/init.md`) finds
nothing to do on a card the installer wrote. Its first-start steps, and
who does each now:

| D60firstboot | What it does | The installer |
|---|---|---|
| R | replaces the image's pinned (version 5) GUIDs with random ones | already (OA-9): every card gets random version 4 GUIDs, so D60 leaves them |
| 0 | moves the backup GPT from the image's end to the card's | now: the backup GPT is written at the card's end |
| 1 | creates entry 6 from 2 MiB after the last entry (the layout's games start) to the card's end, Linux reserved, named `games`; none under 64 MiB | now: entry 6, named `games`, from the games start to the card's last usable sector (as sfdisk makes it), attributes zero; none under 64 MiB |
| 2 | `mkfs.exfat -L THIMSY` on it | now: `exfat.rs` formats it by Microsoft's exFAT specification, label `THIMSY`, mkfs.exfat's cluster sizes and 1 MiB alignment |
| 3 | retypes entry 6 Microsoft basic data | now: entry 6 is basic data from the start. The table is written after the format, so a basic-data entry never lacks its filesystem, as in D60 |
| 4 | retypes entry 5, info, Linux reserved, so games is the one entry vold mounts | now: info is written Linux reserved. Safe: S00base finds info by its name, not its type, so the firmware pack is still found; a card in Android or on a computer shows the one THIMSY drive from the start |
| re-adoption | an old library's complete exFAT at the games start becomes entry 6, basic data, over its `VolumeLength`, without a format | now, in keep mode: entry 6 over the kept exFAT, nothing inside it written |

D60 reads entry 6 as basic data and named `games` ("games is done") and
entry 5 as no longer basic data, so it changes nothing. It stays as the
fallback for cards written by other tools (Etcher, `dd`, a plain image
cannot know the card's size) and for what the installer leaves to it:
`card-assemble`'s files (the image only), a card with under 64 MiB after
the games start, a kept exFAT that reaches into the card's last 33 sectors
(the backup GPT's place), and a layout whose info is not entry 5 of 5. The
result's `games_drive` (`made`, `kept`, `first_start`) and the plan's lines
say which. Nothing else of the first start moves: `D62fwcheck` checks the
firmware pack on the device once per pack (the installer already reads the
info FAT back whole as it writes it), and the rest of `rcD` sets up the
running system.

The format's order keeps a stopped write safe: the wipe has zeroed the
games start's first MiB; the FAT's unused part is zeroed, then the FAT's
head, the allocation bitmap, the up-case table and the root folder are
written, then the backup boot region, then the main boot region last, each
read back; then the exFAT is checked as D60 checks one (boot sector, bitmap
and up-case entries, label). A write that stops before the main boot
region leaves no exFAT, so `drives` shows no games drive and the retry
makes a fresh one; one that stops after it but before the table leaves a
complete, empty exFAT that `drives` lists (5.2) and the user may keep or
erase.

Where this departs from the plan's write order (8.5), on purpose:

- **Streaming.** The plan said "write from the verified cache, never straight
  from the network". The owner asked for the files to go right to the card;
  this design streams each part by default, like Raspberry Pi Imager, and
  keeps the safety the cache gave: nothing is bootable until every range is
  verified and every part's hash matches, because the partition table is
  written last. The cache stays as the advanced "Keep a copy" option.
- **The info FAT is made, not edited.** Instead of editing a FAT on the card
  through a recording wrapper (plan 8.5 steps 6 and 7), the engine makes the
  whole info FAT in memory by the fork's spec, writes it once and reads it
  back whole.
- **Keeping a library** (pending the owner, section 8 question 1): keep mode
  writes nothing inside the games drive and limits the probe to the image
  region.
- **The games drive is made here** (OA-66 A65), not at the first start:
  the plan left it to D60firstboot.

`--dry-run`: steps 1 and 2 (the firmware is downloaded and checked: it is
small), the fit check, and the plan lines; no part download, no unmount, no
permission prompt, no write, no drive lock. With `--keep-in` it holds the
workspace lock, since the firmware goes into the workspace's cache.

### 5.5 Error codes

New in `error.rs` (`Code`, `as_str`, the protocol doc's list, and the app's
titles): `drive_changed`, `drive_protected`, `drive_too_small`,
`drive_busy`, `drive_fake_capacity`, `elevation_declined`, `write_failed`,
`verify_failed` (plan 8.6's list). Reused: `download_failed`,
`hash_mismatch`, `not_enough_space`, `busy`, `bad_input`, `bad_package`,
`cancelled`, `unsupported_host`.

### 5.6 The Windows broker

`thimsy-installer disk-broker --pipe NAME --parent PID` runs as
administrator, started with the `runas` verb. It takes no URLs and no file
paths. Its pipe protocol is a closed set of length-prefixed messages: `open
{disk_number, fingerprint}` (it opens `\\.\PhysicalDriveN` itself,
recomputes the fingerprint and refuses a mismatch or a disk the drive rules
refuse), `lock_and_dismount`, `write {offset, bytes}` (data follows; offset
and length aligned to the sector size, inside the disk), `read {offset,
length}`, `flush`, `eject`, `close`. Anything else, a path, a URL, a second
`open`, or a message before `open`, ends the broker. It exits when the parent
process ends or the pipe closes, and stops writing at once. It is reviewed on
its own (section 8).

### 5.7 Test hooks and fake modes

- Unit tests: thread-local fake drive lists in `drives` (as `detect::test`),
  and `FileTarget` (a regular file as the card), plus targets that fail on
  purpose: one that wraps around above a size (fake capacity), one that flips
  a byte on read (verify), one that records every write's offset and order.
  A fake mount-approval layer for `mountveto.rs`.
- CLI tests and the samples: a `test-hooks` cargo feature, never in release
  builds, where `THIMSY_TEST_DRIVES` names a JSON list of fake drives backed
  by regular files and `THIMSY_TEST_ELEVATION=decline` declines the prompt.
- A synthetic test card, `testcard` (like `testdev`): a cards file with
  `file://` URLs, five small parts with their bmaps, a layout of a few MiB
  with a small FAT16 info, and the image they must give with pinned GUIDs.
- The fork's golden FAT fixture (`docs/linux/info-fat.md` section 10,
  `linux/tests/fixtures/fwpack/`), copied unchanged into the engine's test
  data (`src/tests/data/fwpack`, `-text` in `.gitattributes` so no
  checkout changes a byte).
- App: `FakeEngine` answers the new calls (section 6.4).

## 6. The app

### 6.1 State

- `enum InstallTarget { android, linux }`, `AppState.target` (default
  `android`); `selectTarget` calls `_resetFrom(WizardStep.profile)`, the step
  after Device, as `selectDevice` does (`_resetFrom` reads
  `WizardStep.values[s.index - 1]`, so it can never take Device itself).
- `WizardStep` gains `card`, `contents` (after `connect`) and `write` (after
  `install`): device, profile, journey, build, backup, unlock, connect,
  **card, contents**, review, install, **write**, firstBoot, done.
  `isSkipped`: in the Android flow `card`, `contents` and `write`; in the
  Linux flow `profile`, `journey`, `build`, `backup`, `unlock`, `connect`,
  `install` and `firstBoot`. `review` and `done` are shared; `HomeShell`'s
  `_screen` picks `CardReviewScreen` and `CardDoneScreen` for Linux.
- New state: `linuxCatalog`, `linuxCatalogError`, `linuxProduct`,
  `variantAnswers`, `drives`, `driveId`, `driveFingerprint` (cleared when the
  listing no longer has that drive with that fingerprint, except for the
  rebind below), `driveAfter` (from the last card run's error or result),
  `cardPlan`, `packs`, `keepLibrary` (true when the drive has a library),
  `keepCopy`, `verifyCard` (true), `typedConfirmation`, `cardRun`
  (`RunState`), `_cardHandle`, `_drivesHandle`.
- `canProceed`: `device` needs an installable device, with every variant
  question answered; `card` a drive that is listed, not refused, with its
  fingerprint; `contents` a plan (and, with a kept copy, an `ok` space
  check); `review` false (its Write button instead); `write` `cardRun.ok`
  and not a dry run.
- `busy` includes `cardRun.running`. `stopNeedsConfirmation` is also true
  while `cardRun` is in `probe`, `write`, `verify`, `firmware` or `finish`
  and not a dry run, with its own question (3.5).
- `drives --watch` runs while the card, contents, review and write steps
  show (write: for the rebind after a failure), as `detect` runs on connect
  and review today; leaving them stops it.
- **Rebind after a wipe** (3.5): while `cardRun` ended in an error that
  carries `drive_after`, a listing whose drive has the same path, serial and
  size and the fingerprint `drive_after.fingerprint` sets `driveFingerprint`
  to it and keeps the pick; `typedConfirmation` and the confirmation are
  reset, so "Try again" asks again.
- `_resetFrom`: a new device, target, variant answer or drive resets the
  plan, the library choice, the confirmation and the card run, and cancels a
  running one, with the generation check `RunState` already has.

### 6.2 Screens

`linux_device_list.dart` (the Linux half of the Device step, with the
variant questions), `card_screen.dart`, `contents_screen.dart`,
`card_review_screen.dart`, `card_write_screen.dart`, `card_done_screen.dart`,
using `StepPage`, `Notice`, `ErrorNotice` and the existing dialogs. Keys for
tests: `target-linux`, `linux-device-<id>`, `linux-show-all`,
`variant-<question>-<value>`, `drive-<id>`, `card-help`, `card-help-<n>`,
`confirm-write-unsure`, `pack-<id>`, `pack-note-<id>`, `row-packs`,
`keep-copy`, `keep-library`, `erase-library`, `write-button`,
`confirm-write`, `confirm-write-yes`, `typed-size`, `card-stage-<stage>`,
`write-another`.

### 6.3 Strings

Every new string goes through the ARB files (all 22: `app_en.arb` and the
rest), with keys such as `targetAndroid`, `targetLinux`, `stepCard`,
`stepContents`, `stepWrite`, `cardTitle`, `cardSubtitle`, `cardNone`,
`driveKindCard`, `driveKindReader`, `driveKindMaybe`, `driveMaybeNote`,
`driveNoCard`, `driveNotResponding`, `cardHelpTitle` and its six steps
(`cardHelpInsert`, `cardHelpReinsert`, `cardHelpReader`, `cardHelpNoCard`,
`cardHelpSdOnly`, `cardHelpMac`), `driveReadOnly`, `driveTooSmall`,
`driveTyped`, `driveChanged`,
`driveHasLibrary`, `contentsTitle`, `contentsParts`, `contentsFirmware`,
`contentsFiles`, `contentsTotal`, `keepCopy`, `untestedTitle`, `untestedBody`,
`eraseCard`, `libraryFound`, `keepLibrary`, `eraseLibrary`, `deviceUntouched`,
`confirmWriteTitle`, `confirmWriteBody`, `confirmWriteKeepBody`,
`typeSizeToConfirm`, `writeButton`, `stopWriteTitle`, `stopWriteBody`,
`stopWriteKeepBody`, `cardReadyTitle`, `notEjected`, `writeAnother`, and one
title per new error code. Stage titles, prompts, hints, guide steps, part
titles, pack names, variant questions and reasons come from the engine,
translated there (`catalog/i18n`).

### 6.4 Engine interface

`Engine` gains `Future<LinuxCatalog> linuxCatalog()`,
`EngineRun drives({String? device})`,
`Future<CardPlan> cardPlan({required String device, List<String> packs = const [], String? keepIn})`
and `EngineRun cardWrite({required String device, required String drive,
required String fingerprint, required bool? keepLibrary, int? confirmSize,
List<String> packs = const [], String? keepIn, bool verify = true,
bool dryRun = false})`. `keepLibrary` is null when the drive has no games
drive; `confirmSize` is the size in whole GB the user typed for a `typed`
drive (rounded as the engine's `whole_gb`: bytes / 10^9, halves up), sent
as `--confirm-size`; the engine refuses a `typed` drive without it. `events.dart`
parses the `linux_catalog`, `drives` and `card_plan` lines into
`LinuxCatalogEvent`, `DrivesEvent`, `CardPlanEvent`, and `drive_after` on
results and errors. `ProcessEngine` builds the command lines (`--keep-library`
or `--erase-library` only when the drive has a library); `FakeEngine` answers
with an ARC-D (`built`), an ARC-S, a product with DDR3 and DDR4 variants, a
catalogued RG353V and a deferred Retroid Pocket 5, and drives as the
engine's rules list them: a 32 GB card in a USB reader, a 32 GB card in the
SD slot with a Thimsy library, a 4 GB card, a read-only card, a 1 TB card
(`large`), a 64 GB card in an unsure USB device (`maybe`), the empty slot of
a multi-slot reader and a device that doesn't answer; knobs `cardErrors`
(errors the next writes
fail with, after a given stage, with `drive_after`), `holdCardWrite`,
`notEjected`, `drivesSequence` (listings to step through: unplugging,
swapping a card, the wipe's new fingerprint). Like the engine, it refuses a
`typed` drive written without `confirmSize` (or with another size).

## 7. Tests (written with the work, run later)

### 7.1 Engine (`src/tests/`, plus each module's own small tests)

- `tests/linuxcat.rs`: `bundled_cards_load`; `bundled_linux_cards_present`
  (`Catalog::bundled().files` has `linux/cards.json`);
  `from_dir_keeps_linux_json`; `catalog_root_linux_field` (parses with and
  without `linux:`, still refuses an unknown field);
  `rejects_unknown_fields`; `newer_format_needs_newer_installer`;
  `newer_min_installer_refused`; `malformed_sha256_refused`;
  `http_url_refused`; `firmware_path_rules` (absolute, `..`, backslash, `:`,
  case-only clash); `firmware_must_fit_info`; `layout_rules` (order,
  alignment, info behind data, one vold entry, games start);
  `variant_answers_pick_one_device`; `no_fetch_without_trusted_key`;
  `fetched_unsigned_ignored`; `fetched_bad_signature_ignored`;
  `fetched_signed_newer_wins_older_ignored` (a test key);
  `cached_copy_verified_again`; `fetch_failure_falls_back_to_bundled`;
  `installable_rules` (status, level, parts, boot facts, board id);
  `a_default_pack_is_on_and_a_pack_that_doesnt_fit_is_refused`.
- `tests/cardplan.rs`: `sizes_add_up`; `shared_parts_counted_once`;
  `default_packs_only`; `unknown_pack_is_bad_input`;
  `the_pack_is_explained_in_plain_words`;
  `a_default_pack_is_on_without_asking`;
  `a_pack_that_doesnt_fit_is_refused_not_squeezed_in`;
  `a_default_pack_that_doesnt_fit_refuses_the_cards_file`;
  `guides_for_android_device`, `..._for_stock_linux_device`,
  `..._single_slot`, `..._device_that_needs_a_key` (`start: hold`),
  `..._back_to_internal_by_key`, `..._not_ejected`, `..._keep_mode`;
  `guides_translated` (German); `space_with_keep_in`.
- `tests/drives.rs` (fake raw disks, the matrix of `sd-card-detection.md`):
  `a_card_in_an_sd_slot_is_offered` (also a built-in slot, and the SD
  protocol on any bus); `linux_mmc_cards_are_offered_and_emmc_never`;
  `a_built_in_pcie_reader_is_offered_whatever_bus_it_reports` (Realtek,
  O2Micro, class 0805, reader enumerators and drivers; not a JMicron SATA
  or Ricoh FireWire port); `a_usb_reader_that_is_identified_is_offered`
  (by id, name, driver, UAS); `a_usb_device_that_cant_be_told_is_listed_as_maybe`;
  `a_multi_slot_reader_lists_every_slot_with_the_empty_ones_refused`;
  `a_device_that_doesnt_answer_is_listed_with_the_reason`;
  `a_hung_device_never_holds_up_the_others` (`Prober`);
  `a_card_put_in_after_the_list_opened_shows_up` (`watch`);
  `usb_flash_drives_that_say_so_are_never_listed`;
  `usb_disks_are_never_listed`; `internal_and_other_bus_disks_are_never_listed`;
  `virtual_disks_are_never_listed`;
  `a_card_running_the_system_is_listed_and_refused` (OA-65 item 2);
  `over_512_gb_needs_typed`;
  `foreign_filesystems_need_typed`; `read_only_and_too_small_are_refused`;
  `library_at_games_start`; `fingerprint_stable_and_changes_per_field`;
  `raw_disks_read_from_json_with_their_defaults`; the fake-drive tests.
  `tests/cardwrite.rs` adds `an_empty_slot_or_a_device_that_doesnt_answer_is_never_written`
  and `a_system_card_is_never_written`.
- `tests/gpt.rs`: `builds_gpt_from_layout`; `reads_synthetic_gpt`;
  `guid_mixed_endian`; `random_guids_six_distinct_v4_not_pinned`;
  `both_copies_agree_and_crcs_valid`; `pinned_guids_give_genimage_bytes`;
  `refuses_two_vold_entries`; `refuses_info_beyond_entry_7`;
  `refuses_missing_names`.
- `tests/bmap.rs`: `parses_bmap_2_with_sha256`; `refuses_bmap_without_checksums`;
  `refuses_ranges_outside_image`; `refuses_unsorted_or_overlapping`;
  malformed input never panics.
- `tests/fatpack.rs`: `the_forks_golden_fixture_comes_out_byte_for_byte`
  (each of the fixture's five cases: the inputs' hashes, the image's
  sha256 and its sector dumps, and `Cards::firmware_json` giving
  `expected/firmware.json` with only `written_by` this installer's); `adds_nested_files_with_long_names`
  (commas, spaces, mixed case); `link_written_as_copy`;
  `hidden_and_system_attributes`; `firmware_json_lists_every_file`;
  `full_fat_refused_before_writing`; `same_input_same_bytes`.
- `tests/cardwrite.rs` (`FileTarget` and the failing targets):
  `assembles_a_card_that_reads_back`; `assembled_card_equals_image_with_pinned_guids`;
  `first_mib_written_last` (the recording target: parts, info, then the
  backup GPT, then offset 0 last); `stop_at_each_stage_leaves_no_partition_table`;
  `part_hash_mismatch_leaves_no_partition_table`;
  `verify_failure_writes_no_gpt`; `fake_capacity_stops_after_probe`;
  `fingerprint_change_is_drive_changed`; `read_only_is_drive_protected`;
  `too_small_is_drive_too_small`; `erase_zeroes_games_start_and_probes_whole_card`;
  `keep_library_never_writes_at_or_past_games_start` (the recording target,
  every stage, also on a failure); `keep_without_complete_library_is_drive_changed`;
  `library_flag_required`; `retry_after_wipe_rebinds_fingerprint` (an error
  after step 4 carries `drive_after`, equal to a fresh listing's fingerprint
  of the wiped drive; a retry with it passes step 1);
  `firmware_hash_mismatch_before_card_opened`;
  `keep_in_caches_and_second_write_downloads_nothing`;
  `dry_run_touches_no_drive`; `two_runs_one_drive_is_busy`;
  `eject_before_handle_released` (the recording target: eject, then close);
  `eject_failure_is_ejected_false_not_error`;
  `a_default_pack_goes_on_the_card_without_asking`;
  `a_pack_that_doesnt_fit_is_refused_before_anything_is_downloaded` (only
  the `check` stage, the card never opened). For the games drive (OA-66
  A65): `a_card_gets_its_games_drive_before_the_first_start` (entry 6 basic
  data from the games start to the last usable sector, attributes zero,
  info Linux reserved, the backup GPT at the card's end, a complete exFAT
  THIMSY, its main boot region written just before the table);
  `a_dry_run_plans_the_games_drive_and_writes_nothing`;
  `a_cut_format_leaves_no_table_and_no_games_drive`;
  `a_card_written_again_keeps_the_games_drive_the_installer_made` (nothing
  inside it written, its bytes unchanged);
  `the_games_drive_needs_room_and_the_layouts_entry_numbers`; the keep
  tests check entry 6 over the kept exFAT; `assembled_image_is_the_same_bytes_every_time`
  checks `card-assemble` still writes the image only.
- `tests/exfat.rs`: `volumes_from_4_gb_to_1_tb_read_back` (a small reader
  of the tests' own: every boot-sector field in the specification's range,
  the boot checksum and the backup region, the FAT chains, exactly the used
  clusters in the bitmap, the up-case table's checksum and its 65,536
  mappings, the label, and the card writer's D60 check);
  `the_cluster_size_follows_the_volume_size`;
  `the_up_case_table_is_the_specifications_recommended_one`;
  `the_main_boot_region_is_written_last`;
  `the_serial_number_is_the_callers_and_nothing_else_changes`;
  `labels_and_sizes_are_checked`.
- `tests/broker.rs` (Windows, the protocol over an in-memory pipe and a
  `FileTarget`): `broker_protocol_rejects_paths_and_urls` (and a second
  `open`, a message before `open`, an unaligned or out-of-disk write);
  `broker_refuses_fingerprint_mismatch`; `broker_stops_when_engine_dies`
  (the parent handle signalled, the pipe closed: no write after it).
- `tests/mountveto.rs` (macOS, the fake approval layer):
  `mount_veto_held_until_eject`; `veto_only_for_the_target_disk`;
  `veto_released_on_cancel`.
- `tests/events.rs`: the new codes serialize as their protocol names.
- `tests/samples.rs`: new samples, regenerated with
  `THIMSY_UPDATE_SAMPLES=1`: `linux-catalog.jsonl`, `drives.jsonl`,
  `card-plan-rg-arc-d.jsonl`, `card-write-dry-run.jsonl`, `card-write.jsonl`
  (`testcard` on a file drive), `card-write-keep-library.jsonl`,
  `error-drive-changed.jsonl`, `error-drive-fake-capacity.jsonl`,
  `error-verify-failed.jsonl` (with `drive_after`),
  `error-elevation-declined.jsonl`.
- `thimsy-installer/tests/cli.rs`: `card-write` without `--fingerprint` is a
  usage error (exit 2, no JSON); `disk-broker` without `--parent` is one too.

### 7.2 App (`app/test/`)

- `linux_flow_test.dart`: choose Linux; the rail shows only the Linux steps;
  pick the ARC-D (the untested dialog appears once); pick the 32 GB card;
  Downloads shows the parts and the firmware; Review shows the erase and "not
  changed" notices; confirm; the write screen walks the stages; Done shows
  "slot 1", the Android sentence and the first-start sentence; Write another
  card returns to the card step with the device kept.
- `card_packs_test.dart`: a default pack is on, its switch disabled, with
  its note, and is never passed as `--pack`; an optional pack is off until
  it is turned on, then `card-plan` and `card-write` get `--pack
  usb-adapters` and Review lists it; a pack that doesn't fit has its switch
  disabled and its note, and can't be asked for.
- `linux_variants_test.dart`: the variant product shows its questions; Next
  stays disabled until both are answered; the answers pick the exact device;
  changing an answer resets the plan.
- `card_safety_test.dart`: read-only and too-small rows can't be picked;
  an empty slot and a device that doesn't answer are listed, with their
  texts, and can't be picked; a card running the computer's system is
  listed with its text and can't be picked; a card put into the empty slot can; the
  unsure USB device shows its note on its row and in the confirmation; "My
  card isn't listed" shows its six steps; the 1 TB card's and the unsure
  device's Write stays disabled until the size is typed; unplugging the
  picked card clears it and disables Next; a swapped
  card (new fingerprint) clears it; Stop before the write stage needs no
  confirmation, during it does; events from a replaced run are ignored; the
  rail is locked while writing; each error code shows its title and its
  buttons (`drive_changed` goes back to the card step); switching to Android
  and back resets the plan (and does not touch `furthest` below Device).
- `card_library_test.dart`: the card with a library shows the choice with
  Keep selected; the confirmation text follows the choice; Erase sends
  `--erase-library`; a failed keep run offers Keep again.
- `card_retry_test.dart`: a `verify_failed` with `drive_after` and a listing
  with that fingerprint keeps the pick; "Try again" asks for the confirmation
  again (typed for the 1 TB card); a listing with another fingerprint clears
  it.
- `card_done_test.dart`: `ejected: false` shows the eject step and notice; a
  device that needs a key shows the key step.
- `events_test.dart`, `protocol_samples_test.dart`: the new lines and samples
  parse.
- `error_titles_test.dart`: every new code has a title in every language.
- `l10n_test.dart`: the new keys are in all 22 ARB files.
- `flow_test.dart`: the Android flow is unchanged (its steps and keys).

## 8. Open questions, with recommendations

1. **Keeping an old library, and the capacity probe (owner).** OA-7 says D60
   never formats an existing games library and "a fresh start is a format
   from the PC (or a future installer option)"; device-safety-2 makes the
   image end before the games start for the same reason. Plan 8.5's probe
   writes random blocks over the whole card, which damages an old library.
   Options: (a) always erase, as the first draft did: needs the owner to
   change OA-7; (b) a "Keep the games on this card" choice that skips the
   probe's writes past the image and the games-start zeroing, rewrites only
   the image region, and lets D60 re-adopt; (c) erase by default with (b) as
   an advanced option; (d) (b) shown and selected by default whenever the
   card has a library, with erase as the other choice. **Recommend (d)**: it
   follows OA-7 as written, needs no change to it, and gives the "fresh
   start" OA-7 allows. Its cost is the weaker probe in keep mode. The design
   is written for (d); the tests name its rules, and they change with the
   owner's answer.
2. **Signing the cards file.** Recommend minisign from the first release that
   has a key (`manifest.rs` exists; `TRUSTED_KEYS` is empty). Until then the
   installer uses only its bundled copy (section 4), so each new device or
   firmware fix needs an installer build.
3. **Streaming by default.** Recommend yes (the owner's "right to the SD
   card"; no disk space needed). If downloads often fail half-way, publish
   each part in independent zstd frames with a seek table, so a retry can
   resume from the last verified range instead of restarting the part.
4. **Windows elevation.** The broker is new code running as administrator.
   Recommend it stays the minimal protocol of 5.6 and is reviewed on its own.
5. **The ARC-D's slot and boot facts.** `slot 1 (TF1)`, `start: none` and the
   Android sentence depend on the SD-only route Phase 0 proves (plan 8.6).
   Recommend: the ARC-D stays `built` (with the untested dialog) until Phase
   0 passes, and its boot facts and board identity are corrected in the
   fork's override then.
6. **Package profile.** The first flow has no profile step: the handheld's
   first-boot wizard asks (decision 12 allows it). Recommend adding the
   profile later as `install.json` in the info FAT (catalog open question 5).
7. **Minimum card.** Recommend `min_bytes` 7,000,000,000 (so every card sold
   as 8 GB passes) and a recommendation of 32 GB shown on the Downloads step.
8. **Android hosts.** Not offered: the engine doesn't run on Android yet.
9. **eSATA and Thunderbolt NVMe. Answered by OA-61:** only SD cards are
   targets, a card in a built-in SD slot or in a USB card reader. USB
   flash drives and external disks (SATA, NVMe, Thunderbolt and other
   buses) are never offered; internal disks never were. The owner added
   (2026-11-29) that finding cards must be robust: an attached card must
   never be missing from the list. Section 3.2 and 5.2 and
   `sd-card-detection.md` are written to both. Still open, for testing on
   real readers: which bus Windows reports for vendor-driver PCIe readers
   and for eMMC, and SD Express cards, which come up as NVMe in an SD
   Express slot and so are not listed (any USB reader takes them in UHS
   mode).

## 9. Changes after the review (2026-11-29)

- D13: the card is assembled from the release's parts (catalog 4.5), each
  streamed, hash-checked and verified by its own bmap; Downloads lists the
  parts; complete images exist only for certified devices, made by the same
  assembler (`card-assemble`).
- OA-7: an existing games library is kept by default, with erase as a choice;
  the conflict with the plan's probe is an owner question (8.1), cited on
  Review and in the write job.
- Drive safety: internal disks are never listed, with or without "Show all";
  every `other` drive needs the typed confirmation.
- Retry after a wipe: `drive_after` and the app's rebind.
- The cards file: used only when signed or bundled; a fixed release tag
  instead of `latest/download`; `build.rs` and `from_dir` keep
  `linux/*.json`.
- Host details: the macOS mount veto until eject; eject before releasing the
  handle; a Done line for `ejected: false`; no `pkexec` fallback; the Flatpak
  permission noted.
- App: `selectTarget` resets from the step after Device; variant questions
  with pictures (plan 8.4).
- Boot facts: `start` and `back_to_internal` drive the Done steps.
- Tests added for each of these, the broker and the mount veto.

The engine's review (2026-11-29) then changed:

- Drives: every SATA, ATA, NVMe, SAS, SCSI, RAID or PCIe disk is internal,
  whatever its hot-plug flags (question 9); the table rules the drive
  layers must follow are written down, and a superfloppy counts as no table.
- `card-write`: `--confirm-size` for `typed` drives; the handle's read-only
  flag checked; the drive lock in the user's state folder, taken with
  `--keep-in` too; with `--keep-in`, the space check and every part
  downloaded before the card is touched; `drive_after` on wipe errors too.
- Error codes: a refused zstd stream that arrived whole is `hash_mismatch`;
  a probe read that fails is `verify_failed`.
- The cache names every file by the start of its sha256 and its name.
- The cards file: one path as two files is refused; `card-assemble` takes
  `file://` addresses in every build.

The second review (2026-11-29) then changed:

- The games drive survives a failed or stopped keep run: `drives` reports
  it on a card with no table from its exFAT, `card-write --keep-library`
  accepts such a card, and the app offers Keep again.
- The app sends `--confirm-size` with the size the user typed.
- `drive_after` on success has the new table's fingerprint.
- The capacity probe also reads back the first MiB and looks for wrapped
  blocks; only 512-byte sectors are written; a dry run with `--keep-in`
  takes the workspace lock; `card-assemble` refuses links and Windows
  device paths; a GPT whose header isn't at LBA 1 or whose entries lie
  outside the disk is no GPT; old temporary download folders are removed.
- Variant pictures are fetched, checked and cached, with a local `path`.

The SD-only change (2026-11-29, OA-61 and the owner's rule that an
attached card must always be found) then changed:

- Drives: only SD cards; the drive layers report evidence and
  `drives::identify` decides (5.2): `sd`, `maybe` (listed, typed,
  `unsure`) or never. Empty slots (`no_card`) and devices that don't
  answer (`not_responding`) are listed, refused. The `usb_flash`,
  `usb_disk` and `other` kinds, the `usb_disk` and `other_bus` reasons and
  `--all` ("Show all") are gone. eMMC is never a card; a built-in reader on
  SCSI or PCIe is.
- `drives --watch`: host events plus a 2 s poll; each device asked in its
  own thread with a 3 s limit.
- App: the card step's texts say SD slot or USB card reader; rows for an
  empty slot, a device that didn't answer and an unsure USB device; "My
  card isn't listed"; the confirmation repeats the unsure note.
- `sd-card-detection.md`: the research, its sources, where each field comes
  from on each host, and the test matrix for real readers.

The owner's answers of 2026-11-30 (the fork's DECISIONS.md OA-65 and
OA-66) then changed:

- OA-66 A65: the games drive is made before the first start. `card-write`
  makes entry 6 (`games`, basic data, exFAT `THIMSY`, from the games start
  to the card's last usable sector), writes the backup GPT at the card's
  end and info typed Linux reserved, so D60firstboot finds the card done
  (5.4, "Before the first start"); keep mode gets entry 6 over the kept
  exFAT. The result's `games_drive` says `made`, `kept` or `first_start`;
  `card-assemble` still writes the image only. New module `exfat.rs`.
- OA-65 item 2: a card that holds the computer's running system is listed,
  refused (`system`, "This card is running your computer's system"), never
  hidden, and never written.
- The fork's golden FAT fixture is copied into the engine's tests, which
  reproduce it byte for byte.
