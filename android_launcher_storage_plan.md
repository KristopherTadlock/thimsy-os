# Android launcher: emulator settings and storage

2026-12-22. Owner decisions S1 to S4 are in section 12. Nothing here is built or tested on a device.

Companion to `android_launcher_plan.md`. It assumes the launcher is based on `linux-next` and builds on `per_device_config_plan.md` and `LIBRARY-FORMAT.md` as they are there (read at 8fabee355).

How sure each fact is:
- **source**: read in the emulator's current source on GitHub on 2026-12-22. A released version may differ.
- **docs**: from Android's documentation.
- **verify**: from general knowledge or from Thimsy's own notes; needs a check on a stock device.

## 1. Rules

1. **An emulator the user already had is theirs.** The launcher starts games in it and changes nothing until the user asks.
2. **Never guess that an emulator is unused.** If the launcher cannot see its files, it treats it as in use.
3. **Settings and saves are separate decisions.** Applying settings never moves, copies or replaces a save.
4. **Change named settings, never whole files**, in an emulator that has been used. Show the list first, back up the file, offer Undo.
5. **Never write into an emulator that may be running.**
6. **Never uninstall or replace an emulator to gain access.** Uninstalling deletes its private data and its `Android/data` folder, saves included.
7. **Never delete the original** after a copy or a move.

## 2. Two questions for each emulator

### 2.1 Whose is it?

| State | How it gets there | What the launcher may do |
|---|---|---|
| **Yours** | installed before the launcher, or by the user since | start games; read settings if allowed; change nothing |
| **New** | installed by the launcher and not opened since | set it up fully, within what access allows |
| **Managed** | the user chose Apply Thimsy Settings, or it was New and was set up | keep the agreed settings in place; leave the rest |
| **Thimsy build** | SeedlessDS, Joey64, YabaSanshiro 2 from Thimsy | as Managed, plus import and commands we add ourselves |

- The state is stored per package **and signing certificate**. A package reinstalled from another source goes back to Yours.
- New ends as soon as the emulator is opened outside setup.
- The user can move an emulator from Managed back to Yours at any time (**Stop Managing**). Settings stay as they are unless Undo is chosen.

### 2.2 What can the launcher reach?

Installing an emulator does not give the launcher access to its files. These do:

| Way in | Needs | Reaches |
|---|---|---|
| Shared storage and the card | All files access for the launcher | `ROMs`, `bios`, `emulator_config`, and any emulator folder kept there. Not other apps' `Android/data` (docs) |
| The emulator's own entry in Android's folder picker | the user picks it once | RetroArch's private folder; all of Dolphin's user folder (source) |
| Launch options | nothing | the game, and for RetroArch the core. Not used to swap its config (S2) |
| Root | a rooted device | everything, private folders included |

## 3. Symlinks

**Recommendation: no symlinks in the first version, not even with root.**

- **Without root they are not possible.** Making a link means writing inside the emulator's folder with real file access. The folder picker has no operation for it, and exFAT and FAT32 cards cannot store links at all.
- **With root the link can be made, but the emulator must still be allowed to follow it.** Thimsy OS solves that by giving its own emulators the card's access groups. On stock Android a link must name `/storage/<card>/...`, and the emulator needs permission for that folder. Dolphin does not ask for All files access (source), so its link would probably lead to a folder it cannot open (verify).
- A link also breaks when the card is out, and an emulator update or a reset can replace it with a real folder. Thimsy already carries repair code for both.

Later, on root only, a mount in place of a link is worth testing for Dolphin and hakuX.

## 4. Per emulator

"Settings" is what the launcher can change; "Card" is whether saves can live on the card. Neither column assumes root.

| Emulator | Settings | Card | Notes |
|---|---|---|---|
| **RetroArch** | **Limited:** its own config is used, and the launcher may not be able to reach it without root (verify) | **Yes**, where RetroArch's own settings put saves: beside the games, or a folder the user picks in RetroArch. It asks for All files access (source) | See 5.1 |
| **Dolphin** | **Full after one folder pick** (source): read, write, create, rename, delete | **No.** No folder setting. Copy only | Also has its own import and export of all user data as a zip (source). Import replaces what is there |
| **PPSSPP** | Full once its PSP folder is in shared storage or on the card | **Yes**, the user picks the folder in PPSSPP | Its Android preferences stay private |
| **Flycast** | Full if its home folder is in shared storage | Verify | Has its own import and export of its home folder (source) |
| **ARMSX2** | Files in its data folder; preferences stay private | **Yes**, folder chosen in the app (verify) | |
| **Azahar** | `config.ini` in the folder the user chose | **Keep internal**, as on Thimsy OS | Asks for All files access (source) |
| **Vita3K** | `config.yml` with root | **Keep internal**, as on Thimsy OS | |
| **ScummVM** | None | Saves folder can be chosen in the app (verify) | Settings are private |
| **M64Plus FZ** | None | Game data folder can be chosen in the app (verify) | Profiles are private |
| **WatermelonDS** | None | Saves sit beside the games | |
| **hakuX** | None | **No** | Ask upstream for a settings import |
| **SeedlessDS, Joey64, YabaSanshiro 2** | Full, through an import we add | Yes, where the app has a folder setting | Only in Thimsy's builds |

"None" means the launcher shows a short checklist and the button guide instead. Root turns every "None" into full.

These rows become data in the emulator definitions (`files`, `storage`), as OA-54 intends, with a new field for the way in on stock Android. No per-emulator code beyond the access methods.

## 5. Emulators the user already has

The setup card shows what was found and offers:

- **Keep My Settings** (default). Nothing is written. Hotkeys that need a setting inside the emulator show as unavailable, with the setting to change by hand.
- **Apply Thimsy Settings...** (only where the table allows). Shows each setting with its current and new value, grouped as Hotkeys, Controls, Picture. Each group can be left out. The original file is backed up first.

A hotkey already used for something else is reported and left alone unless the user picks it.

### 5.1 RetroArch: its own config, always

Decided by the owner (S2): **no separate Thimsy config**, and less control is accepted. Games started from the launcher and RetroArch opened by itself use the same settings and the same saves, so no save can appear to vanish because of the launcher. This replaces the card's `retroarch.cfg` as `CONFIGFILE` in `android_launcher_plan.md` section 4. If a launch needs a `CONFIGFILE`, it names RetroArch's own default config.

RetroArch is then handled like any other emulator:

- **Yours:** Keep My Settings. Apply Thimsy Settings only where the launcher can reach the config, with the usual list, backup and Undo.
- **Config out of reach:** a short checklist. The first item is RetroArch's **Network Commands** setting, which the launcher's pause, save state, load state, fast forward, rewind and shader actions depend on. Until RetroArch answers a status request, those actions show as unavailable, with that step.
- **Picture, core options and folders** are set in RetroArch's own menus.

Reach is not certain: the standard build's picker entry shows its private folder, not `Android/data/<package>/files` (source), where Thimsy's notes place the default `retroarch.cfg`. Verify on both the website and the Play builds.

## 6. Emulators the launcher installs

1. The user ticks emulators; each is downloaded from its official source and Android asks to confirm each install.
2. While it is still New, write what can be written, such as files in shared storage. RetroArch gets its checklist (5.1) unless its config can be reached.
3. Open the emulator once where it must create its folders or ask for permissions, with one line on what to tap.
4. For Dolphin, ask for its folder in Android's picker, then apply settings.
5. Show the result per emulator: **Ready**, **Needs a step**, or **Set up by hand**.

The launcher's own build of an emulator can never go over an official one with a different signature. It says so and uses the installed one.

## 7. The card

### 7.1 What is stored

The card format stays the one Thimsy OS uses, so a card moves both ways:

- **Settings, per device:** `emulator_config/devices/<id>/`. A picture setting for one screen never reaches another device.
- **Saves and emulated drives, shared:** `emulator_config/<emulator>/`, and beside the games for RetroArch.
- **The launcher's device id must be new.** Ordinary apps cannot read the serial number that the plan uses. Use `android-app-<16 hex digits>` from Android's per-app device id, with `"source": "app"` in `device.json`. This is an addition to `LIBRARY-FORMAT.md` 4.24.

### 7.2 Putting a card in

As decided for Thimsy OS (OA-56, OA-64): a new card asks **"Use the files on this storage device?"**; a known one is used at once; nothing is read or written before the answer.

After Yes, per emulator:

| Emulator is | Settings from the card | Saves from the card |
|---|---|---|
| Yours | not applied; offered on its setup card | used only if the emulator already points there |
| New | applied where reachable | pointed at the card where it has a folder setting |
| Managed | this device's set applied where reachable | as New, after asking if the emulator has saves of its own |

- **Settings from another device** are never applied automatically. **Copy Settings From Another Device...** lists the sets by device name. Hotkeys and emulation options are ticked; resolution, graphics driver and controller ids are not.
- **A card from Thimsy OS** may hold private preferences (`<emulator>/app/`). Without root they cannot be put back, except in Thimsy's own builds. The launcher keeps them unchanged and says which were not applied.

### 7.3 Emulators that cannot use the card directly

This is new: on Thimsy OS there is one copy of the saves, on the card. Dolphin on stock Android can only have its own copy.

**Recommendation: start with copying by hand.** **Copy Saves to Card** and **Copy Saves From Card** on the emulator's card, each showing dates on both sides, keeping a backup of whatever is replaced, and never merging.

Automatic copying around each game can follow as an opt-in. It needs all of this first:
- a record of both sides after each copy, so "changed on both sides" is detected and asked about, never resolved by date alone;
- proof that the emulator is closed before writing into it. Without root an app cannot check this reliably on current Android, so the copy in is skipped and the user is asked to close the emulator;
- whole units: a memory card file or a save folder is copied complete or not at all;
- save states left out by default, since they can fail to load in another version.

### 7.4 Taking a card out

- Emulators pointed at the card do not start until it is back. The launcher says which card is missing, and never repoints to an empty folder, which would look like lost saves.
- A change that could not be written is lost and is reported (OA-64).
- A card pulled while saving can damage that file. Large emulated drives stay internal for this reason: Azahar, Vita3K, hakuX's disk.

## 8. Safeguards

- **Backups** in `Internal storage/Thimsy Backups/<emulator>/<date>/`, with a list of what changed. Undo restores a setting only if it still has the value the launcher wrote.
- **Copy, check, then switch.** A move copies the files, checks them, points the emulator at the copy, and leaves the original.
- **Losing access** (root removed, folder permission withdrawn): the emulator keeps its last settings, and its card shows what paused.
- **Removing the launcher** leaves emulators working. RetroArch was never switched to another config, so nothing there needs undoing.
- **BIOS** files are copied only to folders the launcher can reach; otherwise it names the folder for the user.

## 9. What carries over from Nano

| Piece | Use |
|---|---|
| `NanoEmuSync.h` rules: `decide`, `mergeGames`, `mergeById`, `cardListBroken`, `localKeys`, `repoint` | as they are; most is file and text logic with host tests |
| `emulator_config/devices/<id>/` format | as designed, plus the new id form |
| `NanoSdMove.cpp` | the order of steps only; it writes as root |
| Links, card access groups, granting folders through system_server | firmware only |

New: the access methods (shared storage, picked folder, root) behind one interface, the ownership record, the settings preview, backup and Undo.

## 10. Order of work

1. **Checks on a stock device**, before design is final (section 11).
2. **RetroArch and PPSSPP**: RetroArch on its own config with the Network Commands step; PPSSPP's card folder.
3. **Dolphin**: folder pick, apply and Undo, copy by hand.
4. **Setup cards, installs, moving a card to and from Thimsy OS.**
5. **Imports in Thimsy's own builds.**
6. **Root**, then automatic copying if still wanted.

## 11. Checks

1. Android's folder picker grants the whole Dolphin folder and the whole RetroArch folder to another app, and the grant survives a restart and an update.
2. Dolphin takes settings written while it is closed, and does not write old ones back.
3. RetroArch, both builds: which config it uses by default, whether a launch without `CONFIGFILE` uses it, whether the launcher can reach it, and whether Network Commands is off on a new install.
4. An app can tell, or not, that another app is closed, on Android 13 to 16.
5. PPSSPP, Flycast, ARMSX2, ScummVM and M64Plus FZ: folder choice, and whether a card folder works.
6. Root reaches the files each emulator needs on the target devices.
7. Root: whether Dolphin can open a linked or mounted card folder.

## 12. Owner decisions (2026-12-22)

- **S1** Emulators the user already has: **Keep My Settings** is the default, with Apply Thimsy Settings offered.
- **S2** RetroArch: **no separate config**. It runs on its own config; losing some configurability is fine.
- **S3** Emulators that cannot use the card directly: **copy saves by hand first**. Automatic copying may follow later as an opt-in. This is an exception to OA-52 and OA-53 (one copy, on the card).
- **S4** Symlinks: **left out of the first version**.
