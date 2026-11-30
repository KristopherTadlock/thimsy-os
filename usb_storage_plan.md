# USB storage plan: a USB drive works like the microSD card

Status: draft for review (2026-11-21), revised with the user's storage rules the same day, and on 2026-11-29 for `docs/linux/DECISIONS.md` OA-56 (sections 2 to 5): one storage device at a time, asked at each attachment, and the device's own files never changed by a drive; and for OA-60 (2026-11-29): one storage drive plus the primary boot drive (question 3), a new drive that holds settings asked about even while one is in use, and a change a drive cannot take lost; and for OA-64 (2026-11-30): the drive last used is remembered, so a reboot does not ask again and the same drive put back is used at once (A2), nothing held or retried for a change a drive cannot take (A3), a switch during a game not deferred (A4), and a clone the same drive (A54). Not started. The network storage plan (`network_storage_plan.md`) builds on this one: a network share becomes one more drive in the same model.

## Requirement (user, 2026-11-21)

- A USB drive attached to the device works essentially the same as a microSD card.
- Emulator settings can live on it, and so can ROMs and ES-DE settings.
- Apps and emulators can use it by default.

Refined by the user the same day:
- **Setup offers to move the emulator settings and ES-DE files to the microSD card,** which is the default storage device.
- **Another card or USB drive alongside it** can be chosen in the menus for **ES-DE, for emulator settings, or for both**, separately.
- **A storage device can be added at any time.** The user changes the setting, and ES-DE files and emulator settings are then read from that drive.
- **Removing the drive a setting uses falls back to internal storage** for that setting. Removing the microSD card with no other drive in reverts to internal storage.

Refined by OA-56 (owner, 2026-11-29): Thimsy shows the device plus one storage device at a time, chosen by the prompt "Use the files on this storage device?" (OA-64 A2: the drive last used is remembered, and only a new drive asks). So ES-DE files and emulator settings use the same drive, the drive in use, and choosing them on two drives separately is replaced. Internal storage holds the device's own files, which no drive changes.

Confirmed by OA-60 (owner, 2026-11-29): for now, one storage drive plus the primary boot drive (internal storage on Android, the boot card on Linux); ES-DE's files and the emulator settings both use the one storage drive in use. Several drives in use at once, merged, with a priority menu, is later work (`TODO.md`).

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

> **Replaces the two drive settings, the return to a remembered drive and the internal fallback's options (OA-56, 2026-11-29); OA-64 A2 (2026-11-30) brings back a remembered drive, below.** Earlier notes here (OA-49, OA-52, OA-53; OA-55 Q20's internal fallback merged back when the drive returns) are superseded. `per_device_config_plan.md` §4 and §5 hold the design; this section is how drives fit it.

- **The setting:** Settings > Storage > **Storage Drive** (`persist.gammaos.nano.storage.drive` *(name proposed)*): the drive Thimsy is set up to use for external storage, or `internal` (not set up). It replaces the two settings this plan drafted, ES-DE Drive and Emulator Settings Drive, because OA-56 uses one storage device at a time. The row lists Internal Storage and every drive present, as "microSD card" or "USB drive "<label>"", with free space and whether that drive already holds `ES-DE/` or `emulator_config/`.
- **Default:** setup's "keep ES-DE / emulator files on the microSD card" sets it to the card (today's setup move, unchanged). Without that, it is `internal`.
- **What the setting does:** it switches external storage on, and names the drive the moves and setup write to. It does not limit the prompt to the drive it names: any drive attached while no drive is in use is offered, and with several attached at start the user picks from a list (`per_device_config_plan.md` §4.4, OA-60 Q33). With the setting on `internal` there is no prompt: only a drive's games are used, and its emulator set and theme are ignored (OA-60 Q32). ES-DE's store mode works as today: a library store moved to the drive (Move ES-DE to Drive...) is still used; only the emulator set and the theme are ignored (`per_device_config_plan.md` §4.1; decided by the coordinator, for owner audit).
- **The prompt:** while the setting names a drive, attaching a new drive asks "Use the files on this storage device?". Yes: the drive is in use; its ES-DE files, emulator set, theme, playlists and shared storage are used, shown together with the device's own (game lists merged, the drive winning a setting that conflicts), and changes go to the drive only. No: its files are ignored for this attachment.
- **The drive last used is remembered** (OA-64 A2, replacing OA-56's and OA-60's "once per attachment, again after a reboot"): Nano keeps its volume id (`persist.gammaos.nano.storage_last`, *name proposed*). A reboot with it attached does not ask: it is in use at once. The same drive removed and put back is in use again at once, with no prompt. A new drive asks, and "Yes" switches to it and remembers it. "No" is not remembered: that drive asks again at its next attachment *(decided by the coordinator, for owner audit)*. A clone of a drive (cloned from one image, so the same volume id) is that drive (A54, Risks).
- **One at a time (OA-60 Q33):** attaching a new drive that holds settings (an emulator set, `ES-DE/` or `Thimsy/theme.json`) asks to use it, even while another is in use; "Yes" switches to it. The one in use is still attached, so it is not a removal: the emulators' live files' changes go into its set first, then the device's own settings are put back and the new drive comes into use; only a change the first drive cannot take (read-only, a failed write) is lost (OA-56, OA-60 Q34). A switch asked for during a game is not deferred (OA-64 A4): it is made at once, and that game's settings changes are lost (`per_device_config_plan.md` §4.4). A drive with no settings on it is not asked about while another is in use *(decided by the coordinator, for owner audit)*. With several attached at once (at start), Nano lists them and the user picks one, or none. On Linux the boot card is always in use and never in that list (OA-58). When the drive in use leaves and another is still attached, Nano asks about the other (`per_device_config_plan.md` §4.4).
- **Choosing a drive at any time:** the setting changes, and Nano asks the prompt for that drive. No files are copied, except that "Yes" on a drive with no emulator set for this device copies the device's own set there first (`per_device_config_plan.md` §4.2). Moving the library or the emulator files onto a drive stays Move ... to Drive (section 5). Re-pointing goes through `fileJobRelocate` with nothing to copy, which rewrites the emulators' paths, the SAF grants and the symlinks.
- **The drive in use is removed:** after the existing 10-s grace (the drive-out banner's), the device's own files are used again.
  - A drive that comes back, inside the grace or after it, is the remembered drive: it is in use again at once, with no prompt (OA-64 A2, `per_device_config_plan.md` §4.3).
  - A write to the drive that fails, during the grace or with the drive present (read-only, an I/O error), loses that change at once: nothing is held in the emulators' live files and nothing is tried again (OA-64 A3, OA-60 Q34). A drive present that cannot be written shows "In use, card can't be written" (`per_device_config_plan.md` §4.1, §5.5). Nothing is kept on the device for a drive (`per_device_config_plan.md` §4.3, §5.1).
  - A drive pulled during a game loses that run's settings changes (OA-60 Q34). A run cut short by a power cut gets no special handling (OA-64 A2, `per_device_config_plan.md` §5.6).
  - ES-DE reads the device's own store (`/sdcard/ES-DE`), never a copy of the drive's.
  - The emulators get the device's own settings and shared storage back (`per_device_config_plan.md` §2.7, §4.3); nothing written on the drive is copied to the device, and nothing written on the device later is merged into the drive.
  - A banner says "<drive> was removed: using this device's files".
  - When the drive comes back, it is used again at once (OA-64 A2).
- **No new drive is used without "Yes".** Pulling one of two drives can't silently switch to the other, unless the other is a clone of it (the same drive, A54).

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
- **Duplicate volume ids:** two FAT drives cloned from one image share a serial and so an id. vold's behaviour with both inserted is unknown. *Changed by OA-64 A54 (replacing decision 17's refusal of both):* a clone counts as the same drive. With two clones attached at once, one is used and the other ignored: the one attached first, or at start the one in the lower slot *(decided by the coordinator, for owner audit)*. Linux's thimsy-session mounts only that one and lists the other as `duplicate`; Android detects two volumes with one id and uses only that one (`NanoStorageUse.h` folds them the same way). It should almost never happen. This is the card contract on both platforms (`LIBRARY-FORMAT.md` 1.1).
- **Drives that come and go** (USB hubs, docks that power-cycle the port) must not trigger the drive-out banner flapping. Keep the existing 10-s grace before treating a drive as gone. A return, inside the grace or after it, is the remembered drive and is used again at once (OA-64 A2). A change the drive could not take meanwhile is lost at once, with nothing held and no retry (OA-64 A3, OA-60 Q34; section 2; `per_device_config_plan.md` §4.3, §5.1).
- **Hard-coded ids in about 12 emulator configs, the SAF grants and the Dolphin/hakuX symlinks:** every change of drive goes through `fileJobRelocate`, never a property flip.

## Questions for the user
1. The internal fallback: A (mirror, recommended) or B (plain)? *Answered by OA-56:* no mirror; internal storage holds the device's own files, never changed by a drive (section 2).
2. When the drive that was removed comes back, should the settings return to it automatically, or stay on internal storage until the user chooses it again? *Answered by OA-56:* Nano asks again at each attachment; the answer is never remembered. *Changed by OA-64 A2:* the drive last used is remembered, and it is used again at once when it comes back, with no prompt.
3. *(New with OA-56)* The user's 2026-11-21 rule allowed ES-DE and emulator settings on two different drives. OA-56 uses one storage device at a time, so this plan has one Storage Drive setting. Confirm. *Answered by OA-60:* yes, for now one storage drive plus the primary boot drive (internal storage on Android, the boot card on Linux), with ES-DE's files and the emulator settings both on the one storage drive in use. Several drives at once, merged, with a priority menu, is later work (`TODO.md`).

## Tests
- **Unit:** the setting; the drive last used remembered: used at once after a reboot and when put back, a new drive asked about, "No" not remembered (OA-64 A2); a clone of the drive in use ignored, and of two clones at start the lower slot used (A54); a second drive that holds settings asked about while one is in use, "Yes" switching to it after the live files' changes went into the first drive's set; "Yes" for a second drive mid-game: the switch made at once, the run's changes lost (A4); a store moved to a drive used with the setting on `internal`; several at start listed, one or none picked; removal to the device's own files, with nothing merged on return and the changes not yet on the drive lost; `repoint()` only to the drive in use or the device's own storage; the label and kind parser (from sysfs fixtures).
- **On hardware:**
  - USB only, a card only, both;
  - pull and reinsert each, during a game and at the home;
  - two drives with ES-DE: one in use at a time; the second asked about when attached, and "Yes" switches, during a game too (that run's changes lost); both in at start: the remembered one used, else the list; the other asked about when the one in use leaves;
  - a reboot and a pull and reinsert of the drive in use: used again at once, no prompt;
  - a cloned pair: one used, the other ignored, the first attached (or at start the lower slot);
  - USB 2 and USB 3 ports, and a USB-C hub with the monitor.
