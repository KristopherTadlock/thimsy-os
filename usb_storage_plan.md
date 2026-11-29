# USB storage plan: a USB drive works like the microSD card

Status: draft for review (2026-11-21), revised with the user's storage rules the same day, and on 2026-11-29 for `docs/linux/DECISIONS.md` OA-56 (sections 2 to 5): one storage device at a time, asked at each attachment, and the device's own files never changed by a drive. Not started. The network storage plan (`network_storage_plan.md`) builds on this one: a network share becomes one more drive in the same model.

## Requirement (user, 2026-11-21)

- A USB drive attached to the device works essentially the same as a microSD card.
- Emulator settings can live on it, and so can ROMs and ES-DE settings.
- Apps and emulators can use it by default.

Refined by the user the same day:
- **Setup offers to move the emulator settings and ES-DE files to the microSD card,** which is the default storage device.
- **Another card or USB drive alongside it** can be chosen in the menus for **ES-DE, for emulator settings, or for both**, separately.
- **A storage device can be added at any time.** The user changes the setting, and ES-DE files and emulator settings are then read from that drive.
- **Removing the drive a setting uses falls back to internal storage** for that setting. Removing the microSD card with no other drive in reverts to internal storage.

Refined by OA-56 (owner, 2026-11-29): Thimsy shows the device plus one storage device at a time, chosen by the prompt "Use the files on this storage device?" at each attachment. So ES-DE files and emulator settings use the same drive, the drive in use, and choosing them on two drives separately is replaced. Internal storage holds the device's own files, which no drive changes.

## Where things stand

### Platform: already fine
- **The vendor fstab manages USB drives:** `voldmanaged=usbdisk:auto` on both the USB 2 (musb) and USB 3 (dwc3/xhci) controllers. That is `fstab.ums9620_2h10` on the 1.2 vendor partition, checked 2026-11-21.
- **phh's vold makes every managed disk adoptable** (`system/vold/main.cpp:280`). `StorageManagerService.java:1696` then makes it visible for write, so a USB drive is a FUSE `/storage/<uuid>` volume like the card.
- **App access:** apps get storage permissions, and the pack-in emulators have All files access (`NanoPermGrantBridge.java`).
  - Thimsy's storage denylist (`ThimsyStorageDenylist.java`) applies to every volume, USB included. It blocks other apps' `Android/data|obb|media`, Nano Backup, and owned files in DCIM and the other media folders.
  - `emulator_config`, `ES-DE` and `ROMs` are not blocked.
  - The test 35/36 known issue "USB drives are outside the storage privacy rules" doesn't match the code. All-files apps are exempt on every volume, which is what that note describes. Reword the note.
- **ROM scanning** already covers every `/storage/*` and `/mnt/media_rw/*` volume (`NanoMenuXmb.cpp:1815-1855`).
- **The path helpers** treat any volume the same (`NanoLaunch`, `NanoRaConfig`, `NanoBiosUtil`, `NanoAppFiles`, `NanoScraper`, the button-map readers).

### Nano: microSD-only in a few places
- **`sdIsSlot()` (`NanoSdMove.cpp:397`)** is the only place that tells microSD from USB. It looks for `/mmc` in the block device's sysfs path.
- **`sdCardRoot()` (:407)** prefers the slot's card but falls back to a USB drive. So Move ES-DE, Move Emulator Files, the BIOS default folder and the setup steps already target USB when there is no card.
- **`emuSdSlotCard()` (:2006)** excludes USB from emulator-settings adoption and sync:
  - `emuSdTick` ("a USB drive is never adopted");
  - `emuSettingsSyncLaunch`;
  - `emuMoveAuto`;
  - `sdMoveFinish`;
  - the foreign-card dialog;
  - setup.
- **The result today is a mixed state.** Move Emulator Files with only a USB drive points the emulators at it and sets `emu_sd=1`, but never adopts or syncs it. A card inserted later gets adopted on top.
- **`esdeStoreFollowCard()` (`NanoEsdeStore.cpp:157`)** permanently rewrites `persist.gammaos.nano.esde.dir` to the first removable volume, sorted by name, that has the same folder, once the saved one has been gone 10 s. With two drives that both hold ES-DE, pulling one silently switches to the other.
- **`emusync::repoint()`** rewrites every emulator setting that names an absent volume's `emulator_config` to the adopted card. With two drives, pulling one would retarget everything.
- **Wording:** about 60 strings in code and 46 keys in each of the 21 i18n files say "microSD" or "SD card". The settings rows are dispatched by matching their English label (`NanoMenuPS3Menu.cpp:6639`).

## Design

### 1. One drive model
Replace `sdCardRoot` / `sdIsSlot` / `emuSdSlotCard` with a drive list (`NanoDrives.h/.cpp`). Each drive has:
- the volume id (`/storage/<id>`, the vold fsUuid), its kind (microSD, USB, and later network), a label and free space;
- whether it holds `ES-DE/` and/or `emulator_config/`.

The label comes from `/dev/block/vold/public:M,m` (FAT/exFAT volume label), read once per mount. The kind comes from the sysfs block path (`/mmc` or `/usb`). The list refreshes on the existing one-second storage tick, plus the mount watcher.

### 2. One storage drive, the prompt and the device's own files (OA-56)

> **Replaces the two drive settings, the return to a remembered drive and the internal fallback's options (OA-56, 2026-11-29).** Earlier notes here (OA-49, OA-52, OA-53; OA-55 Q20's internal fallback merged back when the drive returns) are superseded. `per_device_config_plan.md` §4 and §5 hold the design; this section is how drives fit it.

- **The setting:** Settings > Storage > **Storage Drive** (`persist.gammaos.nano.storage.drive` *(name proposed)*): the drive Thimsy is set up to use for external storage, or `internal` (not set up). It replaces the two settings this plan drafted, ES-DE Drive and Emulator Settings Drive, because OA-56 uses one storage device at a time. The row lists Internal Storage and every drive present, as "microSD card" or "USB drive "<label>"", with free space and whether that drive already holds `ES-DE/` or `emulator_config/`.
- **Default:** setup's "keep ES-DE / emulator files on the microSD card" sets it to the card (today's setup move, unchanged). Without that, it is `internal`.
- **What the setting does:** it switches external storage on and, with two drives attached at start, says which is asked about first (`per_device_config_plan.md` §4.4). It does not limit the prompt to the drive it names: any drive attached while no drive is in use is offered.
- **The prompt:** while the setting names a drive, attaching any drive asks "Use the files on this storage device?", once per attachment and again after a reboot (device start) when it is already in. A Nano restart without a reboot keeps the answer. Yes: the drive is in use; its ES-DE files, emulator set, theme, playlists and shared storage are used, shown together with the device's own (game lists merged, the drive winning a setting that conflicts), and changes go to the drive only. No: its files are ignored for this attachment. The answer is never remembered.
- **One at a time:** while one drive is in use, another attached is not offered; it is asked about when the one in use leaves. At start with two in, the drive the setting names is asked about first (`per_device_config_plan.md` §4.4, *proposed*).
- **Choosing a drive at any time:** the setting changes, and Nano asks the prompt for that drive. No files are copied, except that "Yes" on a drive with no emulator set for this device copies the device's own set there first (`per_device_config_plan.md` §4.2). Moving the library or the emulator files onto a drive stays Move ... to Drive (section 5). Re-pointing goes through `fileJobRelocate` with nothing to copy, which rewrites the emulators' paths, the SAF grants and the symlinks.
- **The drive in use is removed:** after the existing 10-s grace, the device's own files are used again.
  - A drive that comes back inside the grace with the same volume id (a hub or dock power-cycling the port) is the same attachment: it keeps its answer, nothing is switched and the prompt does not come again. One that comes back after the grace is a new attachment and is asked about again (`per_device_config_plan.md` §4.3).
  - A write to the drive that fails during the grace waits: the change is kept on the device for that drive (`per_device_config_plan.md` §5.1), nothing is put back from the device's own settings, and nothing is switched. When the drive returns inside the grace the waiting changes go into its set; if the grace ends without it, they wait for its next "Yes" and are never dropped. Only a write that fails with the drive present (read-only, an I/O error) puts it in "In use, changes waiting" (§4.1, §5.5).
  - ES-DE reads the device's own store (`/sdcard/ES-DE`), never a copy of the drive's.
  - The emulators get the device's own settings and shared storage back (`per_device_config_plan.md` §2.7, §4.3); nothing written on the drive is copied to the device, and nothing written on the device later is merged into the drive.
  - A banner says "<drive> was removed: using this device's files".
  - When a drive comes back, Nano asks again.
- **No drive is used without "Yes".** Pulling one of two drives can't silently switch to the other.

### What internal storage contains (settled by OA-56)
The device's own files: its own ES-DE store, its own emulator set and its own shared storage. No drive ever writes them, and nothing is synced back when a drive returns. This is option B below, with the device's files kept as the device's own; option A's mirror is dropped.
- *A. Mirror (superseded):* Nano kept an internal copy in step with the drive and synced changes back when it returned.
- *B. Plain fallback (taken, refined):* internal storage has the device's own files; nothing is synced either way.

### 3. Emulator settings on any drive
- **The set in use** comes from the drive in use, whatever its kind (`per_device_config_plan.md` §5.1). `emuSdSlotCard()` becomes `emuSettingsDrive()`, the drive in use, with the same callers.
- **The sync base** (`/data/system/nano_emu_sync.txt`) is already keyed by volume id, so each drive keeps its own history.
- **`repoint()`** only ever retargets to the chosen drive or to internal storage, never to "any present drive". On removal it re-points the emulators that named the drive's `emulator_config` to the device's own settings and shared storage, which are never merged with the drive's (OA-56, `per_device_config_plan.md` §2.7; this replaces OA-55 Q20's internal fallback and its merge-back).
- **The leftover mixed state** (emulators pointed at USB, `emu_sd=1`, nothing adopted) becomes Storage Drive = that USB drive the first time this build runs; the prompt then asks about it.
- **`persist.gammaos.nano.emu_sd` and `emu_sd_card`** migrate into the Storage Drive setting.

### 4. ES-DE on any drive
- **`esdeStoreFollowCard()`** is replaced by the drive in use.
  - `esde.dir` is derived: `<drive>/ES-DE` while a drive is in use, else `/sdcard/ES-DE`. While a drive is in use, the device's own store is read beside it for the merged view and is never written (OA-56).
  - Nothing is rewritten permanently on a removal.
- **The ROM folder and the scraper's media folder** follow `esde.dir` as today.
- **USB drives get pulled more often than cards:** fsync the directory after the ES-DE store's atomic renames (`NanoEsdeStore.cpp:69`). The emulator sync writes already fsync.

### 5. Moves and setup
- **"Move ES-DE to microSD" and "Move Emulator Files to microSD"** become **Move ES-DE to Drive...** and **Move Emulator Files to Drive...**. They pick a drive, keep the move rules, and set the Storage Drive setting when done.
- **First-boot setup** is unchanged: it offers the microSD card, with its automatic, prompt-free move. With no card but a USB drive, it offers the USB drive.
- **"Keep Emulator Files on microSD"** is replaced by the Storage Drive row.

### 6. Names on screen
- Drives show as **microSD card** or **USB drive "<label>"**, with the id in small text when two drives share a label. This applies to the folder picker (`NanoMenuPS3Folder.cpp:470`), `sdShown`, the BIOS paths (`NanoBiosWorker.cpp:198`) and drastic-nano's overlay (`OverlayMenu.cpp:1839`).
- Generic wording ("storage drive", "the Settings Drive") replaces "microSD" where either kind applies. The i18n files are re-keyed with the existing generator scripts.

### 7. What stays the same
- Nano's ROM scan, the ES-DE ROM folder and the emulators' ROM access, which already work from USB.
- The move semantics (copy without overwriting, the drive wins, the leftovers prompt).
- The storage denylist rules, applied to USB as to the card.

## Risks
- **Duplicate volume ids:** two FAT drives cloned from one image share a serial and so an id. vold's behaviour with both inserted is unknown. Detect two mounted volumes with one id and refuse to choose between them, with a message: neither drive is used. This is the card contract on both platforms: `linux_handheld_plan.md` §7.3 adopts the same rule (decision 17), and it goes into `LIBRARY-FORMAT.md` (`android_launcher_plan.md` §3).
- **Drives that come and go** (USB hubs, docks that power-cycle the port) must not trigger the drive-out banner flapping. Keep the existing 10-s grace before treating a drive as gone. A return inside the grace is the same attachment and keeps the prompt's answer; a return after it asks again. A write that fails meanwhile waits on the device for the drive and is never lost (section 2; `per_device_config_plan.md` §4.3, §5.1).
- **Hard-coded ids in about 12 emulator configs, the SAF grants and the Dolphin/hakuX symlinks:** every change of drive goes through `fileJobRelocate`, never a property flip.

## Questions for the user
1. The internal fallback: A (mirror, recommended) or B (plain)? *Answered by OA-56:* no mirror; internal storage holds the device's own files, never changed by a drive (section 2).
2. When the drive that was removed comes back, should the settings return to it automatically, or stay on internal storage until the user chooses it again? *Answered by OA-56:* Nano asks again at each attachment; the answer is never remembered.
3. *(New with OA-56)* The user's 2026-11-21 rule allowed ES-DE and emulator settings on two different drives. OA-56 uses one storage device at a time, so this plan has one Storage Drive setting. Confirm.

## Tests
- **Unit:** the setting; the prompt once per attachment and never remembered; removal to the device's own files, with nothing merged on return; `repoint()` only to the drive in use or the device's own storage; the label and kind parser (from sysfs fixtures).
- **On hardware:**
  - USB only, a card only, both;
  - pull and reinsert each, during a game and at the home;
  - two drives with ES-DE: one in use at a time, the other asked about when the first leaves;
  - a cloned pair;
  - USB 2 and USB 3 ports, and a USB-C hub with the monitor.
