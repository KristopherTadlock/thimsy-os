# Thimsy library format: the card contract

Version 1 of the contract, written 2026-11-26, revised 2026-11-27 for the owner's rethink of config portability (OA-46 to OA-54), 2026-11-28 for the owner's answers to its design questions (OA-55), and 2026-11-29 for the storage-attach model (OA-56) and the owner's answers to the questions it raised (OA-60). This is the document `android_launcher_plan.md` §3 and `linux_handheld_plan.md` §7 call `LIBRARY-FORMAT.md`. It says what every file and folder on a Thimsy game card means, who may write it, and how each side treats what it does not know. Android Thimsy and Linux Thimsy both implement it. Tests are written against this document, not against either build.

Where this comes from:

- The owner's answers OA-8, OA-19, OA-21, OA-22, OA-25, OA-35, OA-37, OA-46 to OA-58 and OA-60, and the interop questions decided autonomously (Q4, Q6, Q12), in `docs/linux/DECISIONS.md`. OA-46 to OA-56 replace OA-20's card file, OA-23, OA-26, OA-32, OA-38, OA-39 and OA-40 where they differ. OA-55 replaces OA-21's same-core rule, OA-50, and OA-53's per-core folders. OA-56 replaces OA-25's remembered choice, OA-46's mirror refresh and OA-55 Q20's merge-back. OA-60 narrows OA-55 Q2 and withdraws the waiting changes proposed under OA-56.
- `per_device_config_plan.md`, the design for OA-46 to OA-58 and OA-60. Section numbers written "plan §n" below are that plan's, unless another plan is named.
- The interop audit, `docs/linux/INTEROP-AUDIT.md`, and its raw reports in `docs/linux/interop-2026-11-26/` (a 2026-11-26 snapshot; where they differ from OA-46 to OA-55, this document wins).
- `user_emulators_plan.md` §1 and §1a, the emulator definition (OA-54, 4.27).
- `linux_handheld_plan.md` §6.2 to §7.10, superseded in part by OA-46 to OA-55.

**What changed on 2026-11-27.**

- Emulator settings and the launch configuration (which emulator, core or app launches each system and each game, `systems.json`'s launch fields included) are per device (OA-46). Each device's set lives in `emulator_config/devices/<id>/` (4.24, 4.25). No settings are shared between devices, and no pick made on one device changes another's.
- Emulated system storage (Eden's NAND and SD, Dolphin's Wii NAND, PPSSPP's memory stick, PS2 memory cards) is shared on the card, the same for every device, with no device mirror; the emulator's settings stay per device (OA-52, 4.15). Exception (nano-144 internalonly-1, internalonly-6 and hakuxhdd-1, both builds): Azahar's and Vita3K's whole user folders and hakuX's hard disk stay on the device; only their small settings, and hakuX's `states`, follow the card (`emusync::internalOnly()`). hakuX on Linux is different (CU-HAKUX-LINUX-6): its hard disk is on the card, in `hakux/native/hdd`, because a Linux card has no internal storage it could fit in.
- In-game saves, save states and BIOS are shared on the card by every device and both platforms, with no device mirror (OA-53, 4.17). Where they sit is OA-55's (below). The per-platform folders `retroarch/linux/` and `<emu>/linux/` are withdrawn; no card has them.
- Every per-emulator rule here (which files are settings, which are shared storage, how an emulator is pointed at them, its launch entries) comes from emulator definition files, the shipped emulators included (OA-54, 4.27). Not implemented yet.
- Thimsy's own settings stay on the device (OA-47). `Thimsy/settings.ini` is gone (4.21).
- The theme is the one exception: the theme switches and each theme's settings are on the card in `Thimsy/theme.json`, shared by every device (OA-51, 4.26).
- Playlists, box art, media, gamelists and collections are on the card only, with no device mirror (OA-48, OA-49).
- PortMaster was kept off the card (OA-50). OA-55 replaces that (below).
- `systems.linux.json` is retired (4.9).

**What changed on 2026-11-28 (OA-55).**

- RetroArch's in-game saves stay beside the ROM, as shipped builds put them: one save for every core and every device. Save states stay where RetroArch stores them. Thimsy redirects neither, and there are no save-family or per-core folders (4.13, 4.17).
- RetroArch's live config on Android moves to device storage; under OA-56 its live file holds the set in use (the card set while the card is in use, else the local set), with nothing synced; the card slot (markers, kept copies, put-back) is dropped (4.17, 4.24).
- With the card out, an emulator whose shared storage is on the card starts from an internal fallback, merged back when the card returns. *(Replaced by OA-56, below.)*
- A system with no emulator set on a device is disabled on that device until the user picks one (4.20).
- PortMaster and its ports are ordinary folders on the card with the ROMs, `ROMs/ports/`, for Linux only (4.20).
- On Linux the card is the boot card's exFAT game partition; a second slot works like Android's card slot (1.1, 4.24).
- A set's id is the platform and the raw chip serial (4.24).

**What changed on 2026-11-29 (OA-56).**

- When Thimsy is set up for external storage and a storage device is attached, Nano asks "Use the files on this storage device?", once per attachment and again after a reboot with it attached. The answer is not remembered. No: the card's settings and game lists are ignored. Yes: they are used (section 6). *OA-64 A2 replaces the first part:* the device last used is remembered and used at once; only a new one asks.
- The device's own settings and media are never changed by a card. A device keeps its own set, game lists, media and shared storage; a card adds to them while it is in use and never writes over them.
- One merged view: the device plus one storage device at a time. Game lists from both are shown; settings that conflict are taken from the card. Changes made while a card is in use go to the card only.
- Emulated system storage, saves and BIOS are separate per location: the card's copy while it is in use, else the device's own; nothing is merged back. The internal fallback and its merge-back, and the clash copies in `conflicts/`, are withdrawn; no build wrote `conflicts/` or `fallback/` (4.15).
- "Yes" on a card with no set for this device copies the device's local set there first (4.24).
- A Linux boot card in an Android device may also be Android's emulator-files card (4.24).

**What changed on 2026-11-29 (OA-60).**

- Changes to a game that exists only on the device (its emulator pick, a favourite, a rating, a rename, scraped media), made while a card is in use, stay on the device: the one exception to "changes go to the card", since a card's files cannot name that game (4.2, 4.25).
- A device not set up for external storage gets no prompt and uses only a card's games; the card's emulator sets and theme are ignored. ES-DE's store mode works as today: a library store moved to the card is still used (4.24, 4.26; decided by the coordinator, for owner audit).
- Attaching a new storage device that holds settings asks to use it, even while another is in use; "Yes" switches to it, after the changes in the live files have gone into the one in use, which is still attached; a switch asked for during a game waits until the emulator exits (*OA-64 A4:* no longer; a switch is never deferred). With several attached at start, the user picks one, or none. The Linux boot card is always in use and never in that list (1.1).
- A change a card cannot take (a card pulled during a game, one that turns read-only, a write that fails) is lost: nothing waits on the device for a card, and there is no Discard action (4.24). A run cut short while its card stays attached is still taken into that card's set at the next start (*OA-64 A2:* no longer; no special handling).
- Systems: a device's system and a card's of the same platform show as one entry, with the card's name and icon; a different system with the same name gets a number in the view; the merge is at run time only and writes neither list; Move ES-DE to microSD and Move Emulator Files copy what they always copied (4.8).

**What changed on 2026-11-30 (OA-64, the owner's audit of groups 1 to 5).**

- The storage device last used for settings and playlists is remembered, by its volume id: a reboot does not ask again, the same card put back is used at once, and only a new card asks (A2; 1.1, 4.24). A run cut short gets no special handling: the take-back at the next start is dropped (A2; 4.24).
- A change a card cannot take is lost at once: nothing is held in the live files and nothing is tried again, inside the drive-out grace or for a card that turned read-only (A3; 4.24). A switch during a game is not deferred, and a switch flushes no play line (A4, A12; 1.1, 4.2).
- Nothing copies a folder the user chose inside an emulator; files reach the card only through the menus (A9; 4.15).
- Migrated playlists go to the card (A29; 4.22).
- The compatibility floor is dropped: Linux writes `names.json`, `index.json` and its scrape data normally (A30; 1.4, 4.11).
- Cards may be cloned, and a clone is the same card: of two clones in one device, the one attached first, or at start the one in the lower slot, is used and the other ignored (A54; 1.1).

**Status.** Most of this describes what the Android build already writes. The new parts (`card.json`, `format.json`, the per-device sets, `picks.json`, `theme.json`, the storage-attach prompt) are not implemented by either build yet. Section 9 lists every known gap and where its fix lands. Anything marked ***proposed*** is a choice made while writing this contract or `per_device_config_plan.md` that the owner has not decided; section 10 lists them. Choices the coordinator made under OA-55 and OA-56 are marked "decided by the coordinator, for owner audit".

**Machine-checkable parts.** The JSON files have JSON Schemas (draft-07, the subset `linux/tools/thimsy-import/thimsy_import/devicejson.py` validates):

| File on the card | Schema |
|---|---|
| `emulator_config/card.json` | `linux/schema/card.schema.json` |
| `emulator_config/devices/<id>/device.json` | `linux/schema/emu-set.schema.json` |
| `emulator_config/devices/<id>/picks.json` | `linux/schema/picks.schema.json` |
| `Thimsy/theme.json` | `linux/schema/theme.schema.json` |
| `ES-DE/nano/format.json` | `linux/schema/format.schema.json` |
| `ES-DE/nano/systems.json` | `linux/schema/systems.schema.json` |
| `ES-DE/nano/emulators.json` | `linux/schema/emulators.schema.json` |
| `ES-DE/nano/names.json` | `linux/schema/names.schema.json` |
| `ES-DE/nano/index.json` | `linux/schema/index.schema.json` |

`linux/tests/test_card_contract.py` validates the test vectors in `linux/tests/fixtures/card/` against them and checks the rules between an Android-written card and the same card after a Linux visit (section 8).

Schemas of Thimsy's new files (`card.json`, a set's `device.json`, `picks.json`, `theme.json`, `format.json`) are strict at the top: they describe exactly what a writer of this major version emits. `picks.json` entries and `theme.json`'s keys stay open, so a newer writer's fields survive. Schemas of files already in users' hands (`systems.json`, `emulators.json`, `names.json`, `index.json`) allow unknown fields, because real cards carry them. In code, no reader ever refuses a file for an unknown field (rule 1.3).

## 1. Rules for every file

### 1.1 The card

- **One `games` volume, exFAT recommended, FAT32 accepted.** NTFS, ext4, f2fs and btrfs are not supported for interop (D8, `linux_handheld_plan.md` §7.8); an NTFS drive with games on it opens all the same (CU-DRIVERS-4).
- **Regular files and folders only.** No symbolic links, device nodes or permission bits. A link an emulator needs lives on the device's internal storage and points at the card (`linux_handheld_plan.md` §7.4). Linux's PortMaster image (4.20) is one regular file to every reader; only Linux mounts it.
- **Names** are UTF-8 and avoid `: * ? " < > |` and trailing dots. No two names differ only by case.
- **The volume id must be usable.** Linux refuses an all-zero serial (`0000-0000`), as stock Android does.
- **A clone is the same card** (OA-64 A54, replacing decision 17's refusal of both): cards cloned from one image share a serial and so a volume id, and count as one card. With two clones attached at once, one is used and the other ignored: the one attached first, or at start the one in the lower slot *(decided by the coordinator, for owner audit)*. On Linux thimsy-session mounts only that one (the other is listed as `duplicate`) and uses the other once it goes. It should almost never happen.
- **One storage device at a time** (OA-56, replacing OA-25's remembered choice; OA-60 Q33; OA-64 A2): Nano uses the device plus at most one storage device. It remembers the storage device last used, by its volume id (a device setting, `persist.gammaos.nano.storage_last`, *name proposed*): at start and when put back, that device is used at once, with no prompt. A new storage device asks "Use the files on this storage device?"; "Yes" switches to it and remembers it, "No" is not remembered (plan §4.1). Only the card in use is read or written. Attaching another that holds settings asks about it too, even while one is in use, and "Yes" switches to it; with several attached at start the user picks one, or none (plan §4.1, §4.4). The one in use is still attached at a switch, so the changes in the live files go into its set first and only a change it cannot take is lost (OA-56, OA-60 Q34). A switch is never deferred (OA-64 A4): asked for while an emulator runs, it is made at once and that run's changes are lost (plan §4.4). The Linux boot card is always in use and is never asked about or listed (OA-58). Nothing on the card records the choice.
- **On Linux the card is the boot card's exFAT game partition** (OA-55 Q10). It holds the library, art and media, the theme, the playlists, the device's set and the shared storage, as an Android device's card does; the ext4 `/storage` partition holds only the local copies. A second slot works like Android's card slot: Linux's emulator files can be moved to the card in slot 2, which is then the storage device in use, with the boot card's partition as the device's own storage beside it (OA-56). The boot card is the default (4.24).

### 1.2 Writes

- **Every structured file** (XML, JSON, INI, playlists) and every file a set sync writes is written to a temporary name in the same folder, `fsync`ed, renamed over the old file, and then the folder is `fsync`ed (`linux_handheld_plan.md` §7.8). The temporary names in use are `.<name>.<pid>-<n>.tmp`, `<name>.nanotmp`, `<name>.tmp` and `<name>.tmp.<pid>`.
- **Readers ignore temporary files.** A reader may remove a stale one only after the final file has parsed (`portable_settings_plan.md` §4.5).
- **An unreadable file is never overwritten.** A writer that cannot parse the current file leaves it as it is and logs why. Nano's writers already do this for gamelists, `emulators.json`, `names.json`, `index.json` and the music library; `picks.json` and `theme.json` follow the same rule (plan §5.3). A `names.json` or `index.json` that was read whole and is damaged is renamed beside itself (4.12), and a new one is started.
- **One device at a time.** Nothing writes the card from two devices at once. Unclean removal is the failure the format is designed for.
- **Linux moving an emulator's files to the card** (4.15) writes them in `emulator_config/<emu>/.thimsy-move/`, one move at a time, and renames each into place. The folder is gone at the end; one left by a power cut is not a save, and Linux clears it at the emulator's next start.

### 1.3 Unknown data is kept

- **Unknown files and folders** are left alone, on both sides. Another device's set (4.24) is unknown data to every other device.
- **Unknown XML tags** in gamelists, and unknown keys in `es_settings.xml`, are kept when the file is rewritten.
- **Unknown JSON fields** are kept by every writer that edits a file in place. Android rebuilds `systems.json`, `names.json` and `index.json` from its own structs, so a field only Linux knows does not survive an Android save there. That is why Linux puts nothing of its own in those files (sections 4.8 and 4.11).
- **Emulator settings files are copied as bytes.** A set sync never parses them (4.24). Where Nano edits one line of an emulator's config (RetroArch's hotkey provisioning, BIOS paths), every other line is kept byte for byte.
- **Values a side cannot use** (an emulator label or pick with no emulator on this device, a system with no emulator here, a path to a volume that is not in, a theme set that is not installed) are kept and shown as unavailable, never deleted.

### 1.4 Compatibility with builds already in users' hands

Shipped Android builds never check a `version` field (INTEROP-AUDIT.md). So:

- **Changes are additive only.** A new file, a new field or a new folder. Never a new meaning for an existing field. `devices/`, `theme.json`, the playlists and what PortMaster has in `ROMs/ports/` are new; shipped builds leave them alone (plan §6.3).
- **Labels are kept.** No writer removes or rewrites an existing `<altemulator>` or `<alternativeEmulator>`. From the per-device change on, neither build writes them at all; Android reads them once, at migration (OA-55 Q5, plan §2.3). Older builds and the real ES-DE app read only these labels, and they stay valid.
- **`names.json` and `index.json` keep their absolute form**, which every build reads and writes; relative keys would be pruned or cleared by every shipped build (check.md B1, B2). Linux writes them that way too (4.11, OA-64 A30).
- **The ROMDirectory re-root rule stays "only when the stored folder is missing"**, widened only to "or the stored id is a known alias of this card" (check.md B6).
- **Theme keys in `es_settings.xml`** are written only for a theme that exists in `<store>/themes` (4.1).

**No compatibility floor** (OA-64 A30, extending OA-55 Q12 to every file): Thimsy does not design for older Thimsy releases sharing a card beyond a one-time import at migration (plan §6.3). There is no compatibility mode: Linux writes `names.json`, `index.json` and its scrape data normally (4.11). A shipped Android build that meets an entry it cannot resolve may prune or clear it (check.md B1, B2); that is accepted. The labels stay as they are for the ES-DE app's sake (above), not for a floor. Where this document still says "the floor", it names only the first Thimsy Android release that carries this contract's Android changes (interop Q12), from which Android does what that section says; Linux waits for nothing.

### 1.5 JSON values

Android's JSON writer (`NanoJson`) prints numbers with `%.6g` and turns infinity into `null` and a lone surrogate escape into U+FFFD. So JSON files on the card hold only strings, booleans and whole numbers below 10^15 (`linux_handheld_plan.md` §7.6). `theme.json` holds strings only. Dates are strings, `YYYY-MM-DD`, and are informational only: handheld clocks are often wrong, so nothing is ordered by them.

### 1.6 What readers skip

`Android/`, `LOST.DIR`, `System Volume Information`, `.Trashes`, `.Spotlight-V100`, names starting with `.` (macOS `._*` files included) except Thimsy's own `.previous/` (4.24), and the temporary names in 1.2. Syncthing markers, if Android Syncthing shares a card folder, are left alone.

## 2. Identity and paths

### 2.1 Volume ids

| Who | The card is `/storage/<id>` with `<id>` = | Notes |
|---|---|---|
| Linux Thimsy | the FAT or exFAT serial, `XXXX-XXXX`, upper case | thimsy-session mounts it there (`Blkid.cpp`, `VolumePolicy.cpp`) |
| Stock LineageOS 21 | the same serial | paths match Linux's |
| Thimsy Android (GammaOS Next's vold) | a mount-order index, `00000000-0000-0000-0000-NNNNNNNNNNNN` | not a property of the card: a USB drive mounted first, or another volume on the card (OA-2's FAT README entry), can shift it (`linux_handheld_plan.md` §7.3) |

OA-19 decides both fixes: Linux keeps an alias list (section 4.16) and resolves Cube paths through it, which works with every card already in use; and a later Thimsy Android build names public volumes by serial (D20(c)), so new paths match everywhere.

A device's own id (the unit, not the card) is a different thing: 4.24.

### 2.2 Path forms

Best first. A writer uses the first form the file allows.

| Form | Example | Used by |
|---|---|---|
| (a) relative to the owning folder | `./Crash Bandicoot (USA).chd` | gamelist `<path>`; playlist entries |
| (b) `%ROMPATH%/<system>/<rel>` | `%ROMPATH%/psx/Crash Bandicoot (USA).chd` | collections; `custom_systems` paths |
| (c) a game key, `<ES-DE folder>/<rel>` | `n64/Mario Kart 64 (USA).z64` | `picks.json` `games`; `emulators.json` (legacy) |
| (d) `%CARDID%` for the store's own volume | `/storage/%CARDID%/ROMs/psx` | `systems.json` scan sources |
| (e) absolute, `/storage/<id>/...` | `/storage/9602-C755/Homebrew/demo.nes` | only where the file's format needs an absolute path (ES-DE's ROMDirectory and collection lines outside ROMDirectory), and `names.json` and `index.json` until the floor |
| by name, no path | `downloaded_media/psx/covers/<name>.png` | media |

**Rules:**

- **Form (d) is spelled `/storage/%CARDID%/<rel>`**, as `systems.json` already writes it. Readers also accept `%CARDID%/<rel>`, the spelling `portable_settings_plan.md` and contract.md C1 use (***proposed***, W7-INTEROP-14).
- **Nothing new is written as an absolute path when another form fits.** Thimsy's own files (`card.json`, `format.json`, a set's `device.json` and `picks.json`, `theme.json`, the playlists) never hold one. Emulator settings files in a set are the emulator's own bytes and may (4.24).
- **Every reader accepts every form**, and these legacy spellings of (e), read-only: `/storage/<serial>`, `/storage/00000000-0000-0000-0000-NNNNNNNNNNNN`, `/mnt/media_rw/<id>`, `/sdcard`, `/data/media/0`, `/storage/emulated/0`.
- **An id the card's alias list names is this card.** A path `/storage/<alias>/...` found in the card's own files resolves to the card. When `card.json` is missing, Linux builds the list from the `/storage/00000000-0000-0000-0000-NNNNNNNNNNNN/` prefixes it finds in the card's own files (D20(b)): `es_settings.xml`, the collections, `nano/*.json` and the text configs in `emulator_config` (three levels deep, skipping `app/`).
- Limit: the Cube's `...0001` is the same string for every card first mounted on a Cube, so it identifies "this card" only for paths found in this card's own files. It is never used to find a card.

### 2.3 Foreign ids

A path to an id that is neither mounted nor an alias is a missing volume. Nothing creates folders under it. On Linux, `/storage/<id>` is a directory on the ext4 data partition, so a `mkdir -p` there would quietly write to internal storage (G12): shared code refuses, and adopted mount points are immutable (`linux_handheld_plan.md` §7.3).

## 3. Layout and owners

```
<card>/                                 exFAT (recommended) or FAT32
  ES-DE/                                the library, in ES-DE's own formats       both
    settings/es_settings.xml            listed keys only (4.1)                    both
    gamelists/<folder>/gamelist.xml     favourites, play stats, metadata (4.2)    both
    collections/custom-<name>.cfg       (4.3)                                     both
    downloaded_media/<folder>/<type>/   box art and the rest, by name (4.4)       both
    themes/<set>/                       (4.5)                                     both
    custom_systems/es_systems.xml       append-only (4.6)                         both
    nano/format.json                    contract major (4.7)                      both
    nano/systems.json                   the shared system list (4.8)              both; launch fields kept as read
    nano/systems.linux.json             retired, never written (4.9)              none
    nano/emulators.json                 legacy per-game picks (4.10)              shipped Android builds
    nano/names.json, nano/index.json    titles, scrape index (4.11)               both
    nano/not-in-a-system-folder.txt     the move's report (4.12)                  the move
    nano/pack-ins.txt                   the pack-in games it has met (4.12)       Linux
  ROMs/<es-de system name>/             games, with RetroArch's in-game saves     user; RetroArch
                                        and states beside them (4.13, 4.17)
  bios/                                 BIOS drop folder (4.14)                   user
  emulator_config/                      (4.15)
    card.json                           identity hints, aliases (4.16)            both
    devices/<id>/                       one device's emulator set (4.24, 4.25)    that device
    retroarch/system/, cheats/          BIOS, cheats (4.17)                       shared
    retroarch/saves/, states/           only where RetroArch's own settings       shared
                                        send saves or states (4.17)
    retroarch/retroarch.cfg, config/    shipped builds' live RetroArch settings,  shipped Android builds
                                        read once at migration (4.17)
    retroarch/playlists/, ...           Android's own data (4.17)                 Android
    ppsspp/...                          shared storage; Android's live settings   shared and Android
                                        files (4.18)
    scummvm/saves/                      shared saves (4.19)                       shared
    <emu>/<shared folders>              drives, saves, states, BIOS (4.15)        shared
    <emu>/<settings files>              Android's live settings files (4.15,      Android
                                        4.24)
    <emu>/app/                          legacy shared app-preference mirror       shipped Android builds
  Thimsy/
    theme.json                          the theme, shared (4.26)                  both
    playlists/<name>.m3u8               music playlists (4.22)                    both
    emulators/*.json                    user emulator definitions (4.23)          user
    PortMaster.img                      the ports of an older Linux build, an     Linux
                                        ext4 image; moved to ROMs/ports/ and
                                        deleted (4.20)
  .thimsy-installer.json                what the Universal Installer wrote:       the installer
                                        path, sha256, origin (4.28)
```

"Both" means both platforms read and write it under the rules of its section. "Shared" means one copy for every device on both platforms, which only the emulators write inside, with no device mirror (OA-52, OA-53). "Android" or "Linux" means only that platform writes it; the other reads it where its section says so and never deletes it. "That device" means only the device whose id the folder carries writes it; every other device leaves it alone (4.24). "Shipped Android builds" means only builds from before the floor write it; builds with this contract read it once, at migration, and never write it again.

Nothing in the layout is device specific except `devices/<id>/`: every device that uses the card sees the same library, gamelists, collections, media, playlists and theme (OA-48, OA-49, OA-51), and the same saves, save states, BIOS and emulated system storage (OA-52, OA-53, OA-55), merged with its own while the card is in use (OA-56, section 6). There is no `conflicts/` or `fallback/` folder (OA-56, 4.15). No folder is per platform; `Thimsy/PortMaster.img` is used only by Linux devices (4.20).

## 4. File by file

### 4.1 `ES-DE/settings/es_settings.xml`

- **Owner:** ES-DE's format. ES-DE itself may write any key. Nano edits single `<type name="" value="" />` lines and keeps every other line, tag type and order (`esdeSettingsSet`).
- **Keys Nano writes, both platforms:**
  - `ROMDirectory`: absolute (OA-20), written only when empty, as `/storage/<id>/ROMs` for this card. Readers expand a leading `~` to the ES-DE folder (Android ES-DE's meaning), and re-root a stored folder that is missing (or whose id is an alias of this card) to the same relative path on the store's volume.
  - `CollectionSystemsCustom`: comma list of enabled custom collections.
  - `MediaDirectory`: cleared in store mode (the media is `<store>/downloaded_media`).
  - **The theme mirror** (OA-51, OA-55 Q4, plan §2.4): the theme set, `ThemeVariant`, `ThemeColorScheme` and `ThemeFontSize`, copied from `Thimsy/theme.json` (4.26) so the standalone ES-DE app shows the same theme. Written only into the store on the card whose theme is shown, after "Yes" for that card, and only when the chosen set exists in `<store>/themes`; a card with no store mirrors nothing, and the device's own store is never written by a card's theme (OA-56). ES-DE 3.x names the set key `Theme`, older versions `ThemeSet`; Nano updates whichever the file has, and with neither, writes the name the bundled ES-DE version uses **(verify which name 3.5.0 writes)**. This is a display copy: `theme.json` is the truth. A theme change made in the ES-DE app is taken back into `theme.json` only under plan §2.4's checks against ES-DE's stale rewrites (OA-55 Q4). Nano never writes `ThemeAspectRatio`: aspect ratio stays local to each device (OA-51, W7-INTEROP-9).
- **The 12 scraper keys** (`Scraper`, `ScraperRegion`, `ScraperOverwriteData`, `ScrapeScreenshots`, `ScrapeTitleScreens`, `ScrapeBackCovers`, `Scrape3DBoxes`, `ScrapePhysicalMedia`, `ScrapeMarquees`, `MiximageGenerate`, `ScrapeManuals`, `ScrapeVideos`, `kEsdeSettingProps`): shipped Android builds copy them from this file into local properties in store mode and write them back on a change. They are Thimsy settings, so under OA-47 they become local only: from the per-device change on, Nano neither adopts them from this file nor writes them, and the card keeps what the ES-DE app wrote last (OA-55 Q14, plan §2.6). That is not built yet: until it is, the code both platforms share still does both, on Linux too (section 9, `docs/linux/PARITY.md` PA-63).
- **No other Thimsy key is ever written here** (OA-20).
- **Version:** none; ES-DE's format.

### 4.2 `ES-DE/gamelists/<folder>/gamelist.xml`

- **Owner:** ES-DE's format. `<folder>` is the ES-DE system name of the ROM folder, or the folder's own name when ES-DE has no system for it.
- **Paths:** `<path>` is form (a), `./<rel>`, matched case-insensitively.
- **Fields both platforms write:** `favorite`, `hidden`, `name` (title overrides), `desc`, `rating` (0 to 1), `releasedate` (`YYYYMMDDT000000`), `developer`, `publisher`, `genre`, `players`, `playcount` (only ever incremented) and `lastplayed` (`%Y%m%dT%H%M%S`, local time, ES-DE's own format; a later time always wins).
- **Favourites, hidden games and Recently Played live here, on the card only** (OA-23, OA-49): every device using the card sees the same ones, and the card always takes priority. While the card is in use, a device shows them merged with its own store's (the games from both; the card's entry wins where both list a game), and edits go to the card (OA-56, section 6). Recently Played is rebuilt from `<lastplayed>` on each side. The device keeps only a cache (`nano_xmb_recent.list`) and a journal of game starts (`nano_esde_played.txt`, written at the start so no gamelist is rewritten before the game starts). Each line names the store in use at that start: the card in use (its card id) or the device's own. A start with no card in use is flushed into the device's own store's `<playcount>` and `<lastplayed>`, never onto a card; a start made while a card was in use is flushed into that card's gamelist only while that same card is in use, so a line whose card left first, or got "No", waits until that card is in use again (decided by the coordinator under OA-56, for owner audit; plan §2.5). A switch to another card flushes no line first (OA-64 A12). A start of a game only on the device, made while a card is in use, goes to the device's own store, the one gamelist that can name it, and so do that game's favourite, rating, rename and scraped media (OA-60 Q30). A line keyed to a card keeps today's 30-day expiry of the wait file: OA-60 Q34 withdraws the no-expiry rule and the Discard action proposed under OA-56 (decided by the coordinator, for owner audit). No play journal on the card (Q6).
- **Emulator labels:** `<altemulator>` per game and `<alternativeEmulator><label>` per gamelist hold ES-DE `android`-table labels, as ES-DE and shipped Android builds wrote them. They are not Thimsy's picks: Thimsy's picks are per device (4.25). From the per-device change on, neither build writes, changes or deletes either tag; Android reads them once, at migration (plan §6.1 step 3), and Linux never reads them (OA-55 Q5, plan §2.3). The ES-DE app's picks therefore stay its own.
- **`<folder>` entries** (PSP folders seeded with `<folderlink>`) are handled like `<game>` entries, so an edit never adds a second entry for the same title (G20).
- **Unknown tags are kept.** An unreadable gamelist is never replaced.

### 4.3 `ES-DE/collections/custom-<name>.cfg`

- **Owner:** ES-DE's format. Both platforms read and write. On the card only, shared by every device (OA-49).
- **Lines:** form (b) for a game under ROMDirectory; else form (e), the absolute path with this card's current id (ES-DE's format has no other form, OA-20). Readers resolve (e) through the alias list.
- **A line that does not resolve is kept verbatim.** File names are cleaned of the characters FAT forbids.
- A collection loads only when `CollectionSystemsCustom` lists it.

### 4.4 `ES-DE/downloaded_media/<folder>/<type>/<name>.<ext>`

- **Owner:** ES-DE's layout. Both write (the scraper, the move). On the card only, with no device mirror (OA-49).
- **Found by name:** `<name>` is the game's path below its folder without the extension. No index is needed to find art, so covers show on both sides even when `index.json` cannot be used.
- **Types:** `covers`, `backcovers`, `3dboxes`, `physicalmedia`, `marquees`, `miximages`, `screenshots`, `titlescreens`, `fanart`, `manuals`, `videos`.
- **Extensions read:** images `png`, `jpg`, `jpeg`, `webp`; manuals `pdf`, `cbz`, `cbr`, `cb7`; videos `mp4`, `mkv`, `webm`, `avi`. Writers use only these. Known quirk: Nano names its own covers `.png` whatever the bytes (check.md row 11).
- **A side that cannot show a type shows the next one and deletes nothing.** Video and manuals are required on Linux for the alpha (OA-16, OA-24).

### 4.5 `ES-DE/themes/<set>/`

Read by both as a theme root. Downloaded themes go to the theme card's `ES-DE/themes` (4.26), not to the device, so a theme choice in `theme.json` finds its set on every device (contract A6, OA-37, plan §2.5). Today they still go to `/data/system/nano_esde_themes` (G14); Android's migration copies the sets there to the card (plan §6.1 step 8). The theme list also reads `<theme card>/ES-DE/themes` when the store is elsewhere.

### 4.6 `ES-DE/custom_systems/es_systems.xml`

- **Owner:** ES-DE's format. Append-only: one entry per folder in ROMDirectory that ES-DE has no system for. No writer ever changes or removes an existing entry.
- **Both read** `name`, `fullname`, `path` (form (b)), `extension`, `platform` and `theme`.
- `<command>` lines carry Android ES-DE commands (for the ES-DE app). A reader ignores commands it cannot interpret. Linux appends entries in the same form Android does.

### 4.7 `ES-DE/nano/format.json`

- `{"version": 1}`. Schema: `linux/schema/format.schema.json`.
- The contract major the library needs a reader to understand. A missing file means 1. A reader that meets a higher major uses the library read-only and says so.
- It guards only new builds against newer ones: no shipped build reads it. Major 1 is today's layout plus this contract's additive files, the per-device sets and `theme.json` included (plan §6.3). The launcher plan's `{"version": 2}` (relative `names.json` and `index.json`) would be a new major (***proposed***, W7-INTEROP-5); nothing writes it now.

### 4.8 `ES-DE/nano/systems.json`

- **What it is now:** the shared system list of this card's library: which folders hold which system, how the systems are named and sorted, the custom systems the card adds. On the card only, the card wins, adopted as today (`esdeStoreAdoptSystems`) (OA-49, OA-55 Q15, plan §2.6). `enabled` is the library's choice; a system with no emulator set on a device is also disabled on that device, without writing `enabled` (4.20).
- **Shared fields** (both may write): `id`, `builtin`, `enabled`, `order`, `displayName`, `shortname`, `romDir`, `scanSources` (the card's id written `%CARDID%`), `disabledDefaultFolders`, `extensions`, `icon`, and `scraper` with `override` and `platform` only. The scraper accounts (`user`, `pass`, `key`) are never on the card (OA-32 Q6, kept); the schema refuses them.
- **Launch fields are no longer picks** (`launchType`: `libretro-core`, `custom-package`, `retroarch-intent`; `coreSo`, `package`, `launchArgs`, `intentTemplate`). A device's system picks are in its set (4.25). A writer keeps each existing system's launch fields exactly as it read them, and writes this device's own launch fields only for a system it adds, because the format requires them and shipped builds launch from them. Reading, Nano takes the shared fields and keeps this device's launch fields (***proposed***, plan §2.3). This replaces Q4's "Android owns the launch fields": no build changes an existing system's launch fields.
- **The merged view of systems** (OA-60, plan §2.3): while the card is in use, the device's systems and this list are merged at run time only, in the view; the merge never writes this list or the device's.
  - *The same platform:* a device system and a system here are one when their ROM folders map to one catalog platform, or they share a ROM folder name. The view shows one entry, with this list's name and icon, the device's emulator and the games from both, each listed once.
  - *A different system with the same name:* the view adds a number to the device's ("New System 2"); the stored name is unchanged.
  - *A system only on the device* (in its local `nano_systems.json`, not in this list) is shown beside this list's; edits to it, and to the device's own system shown beside one here, are saved on the device (OA-60 Q30). A system the user adds while the card is in use is written here, as changes go to the card.
  - *The moves:* "Move ES-DE to microSD" and "Move Emulator Files" are unchanged: they copy the internal files to the card, overwriting nothing, then ask Keep Files, Backup or Delete Internal Copies, so the systems in the device's internal store reach this list the way the move always copied them. This replaces OA-56's coordinator note that a system only on the device is never written here (`step/w12-picks`'s exclusion from the move is reverted).
- **Format:** `{"version": 1, "systems": [...]}`. Schema: `linux/schema/systems.schema.json`. Android rebuilds the file from structs; a field only Linux knows is lost on the next Android save.
- **Linux writing it:** only with every system's launch fields byte-identical to what it read, and every system kept, used or not. The code both platforms share does that (`esdeSystemsJson`, `keepCardLaunchFields`), so Linux writes this file; an entry it cannot use is written back as it was, and a file it cannot read is left alone (W7-INTEROP-4).
- **Android, from the floor:** never replaces a launch tuple it does not know with its own (android_launcher_plan.md §3 item 4).

### 4.9 `ES-DE/nano/systems.linux.json` (retired)

- **Never written.** It was to hold Linux's own emulator choices (W7-INTEROP-2). OA-38 first moved those into the shared files, and OA-46 then made picks per device, so Linux's picks are in its set's `picks.json` (4.25). No Linux build shipped with it, so no card carries one.
- A reader that finds one ignores it and never deletes it. Its schema is gone.

### 4.10 `ES-DE/nano/emulators.json` (legacy)

- **Owner:** shipped Android builds. Per-game choices that ES-DE has no label for: `{"version": 1, "items": [{"game", "label", "am"}]}`. Schema: `linux/schema/emulators.schema.json`.
- Shipped builds edit it in place: unknown top-level keys and other games' items survive; the item of the game the user re-picks is rebuilt or removed (`linux_handheld_plan.md` §7.6). Android loads an item only when its `am` matches its catalogue.
- **From the per-device change on, no build writes it.** Android reads it once, at migration, and keeps the picks it actually launched where they were read: from the device's own store into its local pick files, from a store on a card into this device's `picks.json` on that card at its first "Yes", never into the local pick files (plan §6.1 step 3). Linux never reads it: Linux does not import Android's picks (plan §6.2).
- The `key` field this contract once added (contract A3) is dropped: the file is no longer written.

### 4.11 `ES-DE/nano/names.json` and `ES-DE/nano/index.json`

- **Owner:** both (OA-64 A30: no floor).
- **names.json**, version 1: `{"rom": <absolute path>, "name"}` items. Schema: `linux/schema/names.schema.json`. Every shipped build prunes an item whose `rom` fails `stat`.
- **index.json**, version 2: items `rom`, `box`, `fan` (absolute), `title`, `scraper`, `desc`, `genre`, `players`, `rating`, `date`, `dev`, `pub`, `when` (32-bit), `kept`, `later` (pictures the service has that did not arrive: 1 cover, 2 fan art), `search` (the search name the game was found under, absent for the file's own name), `xmiss`, `xwhen`, the "not found" note `nfwhen`, `nfby`, `nfq`, `nfplat` and `nffile` (scrape44-4), plus a `journal`. Schema: `linux/schema/index.schema.json`. On a card, shipped builds clear `box` and `fan` unless they start with `<store>/downloaded_media/` or the scrape cache.
- **Neither may hold a platform-only field:** Android rebuilds both from structs.
- **Linux** (OA-64 A30, replacing the compatibility mode of W7-INTEROP-7): reads both, resolving aliases, and writes them normally, as Android does: absolute paths under the card's `/storage/<id>` as Linux mounts it, titles in `names.json`, its scrape index in `index.json`, art in `downloaded_media`. It keeps every item it does not own and every unknown field it can (1.3).
- **Later** (android_launcher_plan.md §3 item 3): portable keys may go in new files beside these (for example `names.v2.json`), and the legacy files are still written in their absolute form for the id in use. A legacy file is never rewritten in place with relative keys (check.md B1). The names of the new files are for the Phase 3 work.

### 4.12 Other files in `ES-DE/nano/`

- `not-in-a-system-folder.txt`: the move's report of favourites, hidden games, titles and emulators it could not place, as tab-separated absolute paths. Informational; readers do not act on it.
- `pack-ins.txt` (Linux, CU-PACKINS-KEPT): the pack-in games this library has met, a line each: `new`, `list`, `art` or `ok`, a space, the game's file under `ROMs/`. A game marked `ok` is never copied here again, whatever became of its files; `new` and `list` are a copy under way, and `art` is a game that is here and in the lists while pictures of it are still to be copied (no room, an error, or a system that has only the index of the games). `#` starts a comment, and a line that is neither is skipped. The games it copies are ordinary files in `ROMs/` and `downloaded_media/`. Android leaves the file alone.
- `<name>.damaged-<date>-<time>`: a damaged file (`index.json` and `names.json`; at a move also others), renamed so that a new one can be written (`sdadopt::setAside`). Never deleted.
- Temporary files: rule 1.2.

### 4.13 `ROMs/<es-de system name>/`

- Folder names are ES-DE system names. Aliases are read (`esdeCanonSystemName`), never written.
- **RetroArch's in-game saves and save states sit beside the ROM** (OA-55, 4.17): shipped Android builds put them here (their `retroarch.cfg` has `savefiles_in_content_dir` and `savestates_in_content_dir` true), and builds with this contract keep them here on both platforms. Every core and every device uses the one save beside the ROM. The files and folders a core keeps itself in its save folder (`opera/per_game/`, `yabasanshiro/backup.bin`, `mame/`, Sega CD's `scd_U.brm`) are here too. So are the files of a game with several discs: RetroArch's disc index file, `<game>.ldci`, which Nano writes too when a disc is picked, and the resume points Nano puts aside for the other discs, `<game>.nano-disc<N>.state.auto`, or `<game>.nano-prev.state.auto` and `<game>.nano-prev<N>.state.auto` (N from 2 to 99) for one whose disc is not known or whose disc's place is in use (`NanoDiscs.h`, `NanoDiscs.cpp`), each with its `.png` when it has one.
- **RetroArch's screenshots are here too,** beside the game, on both platforms (`screenshots_in_content_dir` true; on Linux since CU-CARD-FILES-11).
- `ROMs/androidgames/<name>.app` holds one package name on its first line (Android only; `/` and what follows it are ignored). `ROMs/scummvm/*.scummvm` holds a ScummVM game id on its first line. `ROMs/ports/` is Android ES-DE's `ports` system and holds Linux's PortMaster ports: `<name>.sh` and a folder for each (4.20).
- Both scan by extension, so `.srm`, `.state*` and screenshot files are never listed as games.

### 4.14 `bios/`

The drop folder the BIOS installer offers first, matched case-insensitively at the card root. Both read it; only the user writes it. Installed-file records stay on each device (`nano_bios/installed.json`).

BIOS files are shared storage (OA-53): one copy on the card for every device, with no device mirror, in `bios/`, `retroarch/system/` and each emulator's BIOS folder, which its definition's `bios` block names (4.27). Key files (Eden's `keys/`, Azahar's `sysdata/`) count as BIOS. The BIOS installer installs into those folders.

### 4.15 `emulator_config/`, in general

Every file an emulator keeps is one of the kinds below, and the emulator's definition says which (OA-54, 4.27). `per_device_config_plan.md` §2.7 has the first cut per emulator that the shipped definitions carry.

| Kind | Examples | Where | Rule |
|---|---|---|---|
| Shared storage | emulated system drives (installed games, updates, DLC, firmware, system save areas: Eden's NAND and SD, Dolphin's Wii NAND, PPSSPP's memory stick folders, PS2 memory cards; not Azahar's or Vita3K's whole folders or, on Android, hakuX's hard disk, which stay on the device: internalonly-6, hakuxhdd-1); in-game saves; save states; BIOS and keys; cheats | the emulator's card folder `emulator_config/<emu>/<shared folders>`, `bios/`, `retroarch/system/`; RetroArch's saves and states beside the ROM (4.17) | one copy on the card for every device and both platforms; never in a set; no device mirror (OA-52, OA-53); a device's own copy is separate and never merged with it (OA-56) |
| Per-device settings | graphics, controls, performance, folders, per-game settings: RetroArch's main config, core options, overrides and remaps; PPSSPP's and ScummVM's ini files; Android app preferences | `devices/<id>/<emu>/` on the card (4.24), the device's local set, the live file | each device uses only its own (OA-46); the card set while the card is in use, else the local set (OA-56) |
| Android's live settings files | the settings files an Android emulator reads only in its own card folder (`ppsspp/PSP/SYSTEM/`, Flycast's `emu.cfg`, Azahar's `config/` and the like: a definition with `files.live: folder`) | the emulator's card folder | written from the launching Android device's card set before each launch and taken back into it after (4.24). Linux never reads or writes them. RetroArch has none: its live config is on device storage (4.17) |
| Left out | caches, shader caches, logs, crash dumps, temporary files | the emulator's local folders (Linux: `/storage/.config/<emu>`, `/storage/.local/share/<emu>`; Android: app data) | never synced, never on the card |

**Settings no longer travel between devices** (OA-46 replaces OA-26 and OA-39). There are no per-platform override layers and no shared settings files, so OA-26's per-emulator key lists are not needed.

**Separate per location** (OA-52, OA-53, OA-56; OA-56 replaces OA-55 Q20's internal fallback and its merge-back). The local set holds settings only, and no device mirrors the card's shared storage. Each device has its own shared storage instead: with the card in use an emulator uses the card's copy, otherwise (the card out, "No" at the prompt, or the device not set up for external storage) the device's own, and data stays on the side it was written. Nothing is merged between the two; the only copies are the ones plan §2.7 names (the first "Yes" on a card with no set, settings only; the one-time migration, card to card), decided by the coordinator and marked for owner audit. Each writes only the card, after "Yes"; none writes the device's own storage from a card (OA-56). On Android the device's own copy is under each emulator's internal root (below); on Linux with the emulator files on slot 2, it is the boot card's `emulator_config/<card folder>/`. An emulator whose definition sets `storage.needs_card_to_start` does not start with no card in use. On single-card Linux the boot card is always in use (OA-58, plan §4.1, §9 question 31).

**Saves are shared across cores** (OA-55, replacing OA-21's same-core rule and OA-53's note on keeping cores apart). Saves are taken to work across cores, which is true most of the time: RetroArch's save beside the ROM is every core's (4.17). Standalone emulators keep saves and states in their own shared folders, which no other emulator writes, so they stay apart by folder. No converters are written.

**The shared root.** A definition's shared paths are under the emulator's shared root: while a card is in use, `emulator_config/<card folder>/` on it. With no card in use it is the device's own: on Android the emulator's internal folder that Move Emulator Files would move (RetroArch's `/storage/emulated/0/RetroArch`, ScummVM's `/data/data/org.scummvm.scummvm/files`), the only root while `emu_sd` is off. Keys point there and no card is needed; a `link` entry's local folder is a real folder there, renamed aside while a card is in use and put back after. Shared storage reaches the card only through Move Emulator Files, which moves the whole root so the paths under it stay the same. A key the user pointed at another folder is left as it is while no card is in use (OA-55 Q19, OA-56, plan §2.7).

**Where settings and storage share a folder**, the settings stay per device and the emulator is pointed at the shared storage on the card (OA-52), by a method its definition names (4.27): its folder is on the card and its settings files there are written from this device's set before each launch (Android); a link on internal storage to the card folder; a key in the emulator's settings, written before each launch from where the shared root is now and kept between launches; RetroArch's per-launch append config (Linux); or a bind mount for an emulator that refuses a link (Linux). The order is a key, then a link, then a bind mount (OA-55 Q23, plan §2.7). A real local folder where a link belongs, found while a card is in use, joins the device's own copy, never the card's: data stays on the side it was written (OA-56); nothing is dropped. *(Not on Linux since 2026-12-28: what the device has joins the card's copy, below.)* A key that names a folder the user chose inside an emulator is left as it is, and nothing copies that folder on its own: its files reach the card only through the menus (Move Emulator Files moves from it, overwriting nothing, so the card wins) (OA-64 A9, plan §2.7).

**No clash copies** (OA-56, replacing OA-55 Q11 and the coordinator's rule for shared files): nothing on a device is ever overwritten from a card and the two sides are never merged, so there is no `emulator_config/conflicts/` folder. No build wrote one. *(Linux since 2026-12-28 merges, below, and keeps both of two different saves.)*

**The card has the emulators' files, on Linux from the first start** (the owner, 2026-12-28: "emulator settings should follow the move to sd card format/schema. A card from a linux install can be moved to an andriod thimsy install and all the playlists and saves follow with it."; `docs/linux/DECISIONS.md` CU-CARD-FILES). The layout is the one Android's Move Emulator Files makes, so a card made by Linux and one made by Android are the same. Two rows are Linux's alone so far: Android's YabaSanshiro 2 keeps its files in the app's own folder and is not in Move Emulator Files yet, and Mupen64Plus is not on Android (M64Plus FZ has `m64plus/`, laid out differently):

| Emulator | On the card, under `emulator_config/` | Linux's own path to it |
|---|---|---|
| PPSSPP | `ppsspp/PSP/SAVEDATA`, `PPSSPP_STATE`, `GAME`, `Cheats`, `TEXTURES`, `flash0/font` | links in `/storage/.config/ppsspp/PSP/` |
| Flycast | `flycast/data/` (memory cards, console memory, states, BIOS files) | `/storage/.local/share/flycast` is a link to it: Linux's Flycast has no `data/` folder of its own |
| ScummVM | `scummvm/saves/`, `scummvm/extra/` | links in `/storage/.local/share/scummvm/` |
| YabaSanshiro 2 | `yabasanshiro2/` (`*.ram`, `states/`, `bios/`) | none: the launch names the folder in `THIMSY_CARD_FILES` |
| Mupen64Plus | `mupen64plus/save/` | a link at `/storage/.local/share/mupen64plus/save` |
| RetroArch | `retroarch/cheats`, `screenshots`, `system` (BIOS files); `saves` and `states` only where the user's settings send them there (4.17) | links in `/storage/.config/retroarch/`; the launch's append config names `system` |
| SeedlessDS | `seedlessds/` (`.sav`, `.dss`), `seedlessds/system/` | links in `/storage/.config/seedlessds/`. By default a save is beside the game, on both |
| hakuX | `hakux/native/` (`hdd/`: the Xbox's hard disk with the games' saves; `states/`), `hakux/cache/` (made again when it is missing; no other device reads it) | links in `/storage/.local/share/hakux/`. Android copies a card's `hdd` in only while it has none of its own (hakuxhdd-5), and always uses its `states` |
| Joey64 | `joey64/` | its own data folder setting; its start script takes the card from `THIMSY_CARD_FILES` |

- **Which card:** the boot disk's games drive; with none, the first card that can be written to.
- **What an older image left on `/storage`** is moved at the emulator's next start: copied under a temporary name, flushed, read back, compared, renamed, and only then removed. A PSP save folder is one save and never a mix of two. A character exFAT refuses in a name becomes `_`, and so do bytes that are no UTF-8 and dots at the end; two files of one save that get the same name both stay, the second with ` (2)`.
- **Two different saves of one name are both kept.** The newer is used. The other is in `emulator_config/<emu>/older-saves/<YYYY-MM-DD>/`, under the path it had, and the user is told. When the device's clock cannot be believed the card's is used. `older-saves/` is no emulator's folder: every program leaves it alone, and the user may delete it.
- **With no card, a full one or one that cannot be written to,** the emulator has real folders on `/storage` and the user is told once. What it saves there is moved at the next start with a card, by the same rules. A full card that has saves already is still used by a device that has none of its own.
- Settings files do not move by this.

**Rules for Linux in `emulator_config/`:**

- There is no `<emu>/linux/` folder: the per-platform folders are withdrawn (OA-53), and no card has one. Linux's saves and states go where Android's do: RetroArch's beside the ROM (4.17), the standalone emulators' in their shared folders.
- Linux points its emulators at shared storage with keys, the append config or links on `/storage` (ext4), never with a link on the card (1.1).
- Linux never reads or edits `<emu>/app/`, Android's live settings files, `Android/`, or another device's set, except through Copy emulator settings from another device (4.24).
- An emulator folder that exists only for Android (Dolphin, Azahar, ARMSX2, Vita3K, M64Plus FZ, Flycast's `emu.cfg`) is left untouched by Linux (OA-22). When Linux gets one of these emulators, its definition gains Linux entries and Linux shares the same storage, except what stays on the device on both builds (Azahar's and Vita3K's whole folders: internalonly-6). Open: the definition schema (`files.shared` and the rest) has no "internal only" notion yet; add one before either of these two gets a Linux definition, so OA-54 can express it.

### 4.16 `emulator_config/card.json` (new)

- **Owner:** both. Linux writes it first; Android from the floor (OA-19).
- **Format:** schema `linux/schema/card.schema.json`.

```json
{ "version": 1,
  "aliases": [
    { "id": "9602-C755", "kind": "serial", "platform": "linux", "source": "self", "first": "2026-11-22", "last": "2026-11-22" },
    { "id": "00000000-0000-0000-0000-000000000001", "kind": "android-index", "platform": "android", "source": "found" } ],
  "writers": [ { "device": "anbernic-rg-arc-d", "platform": "linux", "thimsy": "0.1", "contract": 1, "last": "2026-11-22" } ],
  "emulators": { "ppsspp": { "android": "1.20.4", "linux": "1.20.4" } },
  "copies": [ { "from": "flycast/data/dc_boot.bin", "to": "retroarch/system/dc/dc_boot.bin", "by": "linux" } ] }
```

- **`aliases`:** every id the card has been seen under, one entry per id. Each platform adds the id it sees now (`source: self`); Linux also adds the Cube prefixes it finds in the card's files (`source: found`). Entries are objects, not bare strings, so a reader knows each id's kind (***proposed***, W7-INTEROP-6).
- **`writers`:** one entry per device model and platform, for "last used in" wording. `device` is multi_device_plan.md's descriptor id, the same on both builds. `contract` is the major of this document the writer implements; it is how a reader learns the floor has written the card. Which units have sets is told by `devices/` (4.24), not here.
- **`emulators`:** the version of each emulator that last wrote its shared storage, per platform, for a warning when the other side's was newer (the same PPSSPP on both platforms shares one `SAVEDATA` and one `PPSSPP_STATE`, 4.18).
- **`copies`:** files one platform copied into another emulator's folder for its own use (Flycast BIOS into `retroarch/system/dc/`). Paths are relative to `emulator_config/`.
- **It is a hint, never a safety gate** (`linux_handheld_plan.md` §7.7): any build without this contract leaves it stale.
- **Safe for shipped builds:** they ignore it, and `repoint` rewrites an id only when `/emulator_config` follows it, so bare ids are never edited.
- **Where:** `emulator_config/card.json` (OA-19). Linux writes it only where `emulator_config/` already exists or Linux is creating it for its own data, so a card that holds only `ES-DE/` does not gain an `emulator_config/` folder that Android's foreign-card check might react to. On such a card the aliases come from the prefix scan alone (***proposed***, W7-INTEROP-8).

### 4.17 RetroArch, saves and save states (OA-53, OA-55)

| Path | Class | How RetroArch is pointed at it |
|---|---|---|
| `retroarch/system/` | shared BIOS | `system_directory`, naming the shared root's folder: on Android in RetroArch's live `retroarch.cfg` on device storage, on Linux in the per-launch append config. Linux's launcher puts the image's own files for a core there where they are missing, never over one that is there: C-BIOS, in `Machines/MSX - C-BIOS/`, `MSX2 - C-BIOS/` and `MSX2+ - C-BIOS/`, when an MSX game starts |
| `retroarch/cheats/` | shared | `cheat_database_path`, the same way |
| `ROMs/<system>/[<folders>/]<game>.srm`, `.rtc`, `.state*`, a core's other per-game save files, and the files and folders a core keeps itself in its save folder | shared: RetroArch's in-game saves and states | RetroArch's own `savefiles_in_content_dir` and `savestates_in_content_dir`, `true` as shipped; no Nano launch sets a save or state key |
| `retroarch/saves/`, `retroarch/states/` | shared | used only when RetroArch's own settings in a device's set send saves or states there (`savefile_directory`, `savestate_directory` naming the shared root's folders, the content-dir keys `false`), in whatever layout RetroArch's own sort keys give |
| `devices/<id>/retroarch/retroarch.cfg`, `config/` | that device's set (4.24) | written into RetroArch's live files while the card is in use and taken back after each run (OA-56): on Android `retroarch.cfg` and `config/` on device storage, in RetroArch's internal root (`/storage/emulated/0/RetroArch`); on Linux `/storage/.config/retroarch/retroarch.cfg` and its `config/`; before and after each run |
| `retroarch/retroarch.cfg`, `config/` | shipped builds' live RetroArch settings | read once, at Android's migration, into this device's set on that card (`devices/<id>/retroarch/`, card to card, at its first "Yes"), never into the local set or the internal root (plan §6.1 step 4); then never read or written; Linux never reads or writes them |
| `retroarch/cheats/`, `retroarch/screenshots/` | shared | links on Linux (4.15) |
| `retroarch/playlists/*.lpl`, ... | Android | Linux never reads or writes them. RetroArch `.lpl` playlists stay per platform (OA-23) |

- **One copy for every device and both platforms** (OA-53), on the card, with no device mirror; with no card in use a device uses its own, separate copy (OA-56, 4.15).
- **In-game saves stay beside the ROM** (OA-55 Q17), where shipped builds put them. Every core and every device, on both platforms, uses that one save: saves are taken to work across cores, which is true most of the time. Two games of one name in two subfolders keep two saves, each beside its own ROM (Q28). The keys are settings like any other: a user who turns `savefiles_in_content_dir` off in this device's set saves into `retroarch/saves/` under the shared root, through RetroArch's own `savefile_directory`. Linux's image ships the same values (`linux/package/retroarch/retroarch-default.cfg`, put in place by S00base only where there is no `retroarch.cfg`), and with them RetroArch's sort keys off: RetroArch 1.22.2 sorts by core by default, and does so inside the game's folder too (`<system>/Snes9x/<game>.srm`), so the content-dir keys alone are not enough.
- **Save states stay where RetroArch stores them** (OA-55 Q13, Q18): beside the ROM as shipped, else in `retroarch/states/` through `savestate_directory`. A state is offered to whatever core RetroArch runs. A state another core or another platform's build cannot read just fails to load (Q27). An auto state older than the save rolls the save back when it loads (the SRAM inside it is written at exit); that is RetroArch's own behaviour, and OA-55 accepts it.
- **Files a core keeps itself** (`opera/per_game/`, `yabasanshiro/backup.bin`, `mame/`, `fbneo/`, `cdata/`, Sega CD's `scd_U.brm`) land in the same folder as the saves, beside the ROM as shipped, shared by every device. MAME's `cfg/` (its own per-game input, DIP switch and counter settings) stays shared with the rest of `mame/`; pad controls stay per device in RetroArch's remaps, which are in the set (OA-55 Q24).
- **Nothing is redirected and nothing is taken in.** No save family, no per-family or per-core folder, no `{subdir}` level, no copy of older saves, no Older saves list, no sweep after a run and no hidden loading menus (OA-55 Q25, Q26, Q28). A core or game loaded from RetroArch's own menus during a Nano launch saves where RetroArch puts it.
- **Which fields name the keys:** RetroArch's definition's `files.shared` entries (4.27), with `point` `config_key` on Android and `append` on Linux, each naming the shared root's own folder, never a folder per game or core. Nano's code names no core and no key.
- **RetroArch's live config on Android is on device storage** (OA-55 Q9): its `retroarch.cfg` and `config/` stay in RetroArch's internal root whatever `emu_sd` says, and its live file holds the set in use: the card set while the card is in use, else the local set (4.24). Move Emulator Files moves only RetroArch's shared storage to the card. Every Nano launch, and the framework's home-screen launch (`NanoRetroArchConfig.java`, changed at the next AOSP build), passes that file. Its folder keys keep the shared root's path between launches, so RetroArch opened outside Nano uses the same one copy of the BIOS and cheats. No file on the card is a live RetroArch config: no slot, no marker, no kept copy, no put-back, no per-launch copy.
- **Linux's append config** is written by Nano to `/run/thimsy/ra-append.cfg` at each RetroArch launch, whole, and passed with `--appendconfig` after the `--config` file (`retroarchAppend`, `nano/platform/linux/Launcher.cpp`). Nano does not read or change these keys in the `--config` file, before the run or after it. So where RetroArch's `config_save_on_exit` writes the running values there **(verify)**, a set's file does hold a launch's values; every Nano launch's append config sets the same keys again over them, and on Linux RetroArch is started only by Nano, so none is read stale. It holds none of RetroArch's three keys for what it draws over a game (`menu_enable_widgets`, `video_font_enable`, `input_overlay_enable`): RetroArch itself leaves those out while it turns the picture and changes no setting (CU-TURN-5), so a user's own values stand at every launch. A put-back (each key's value recorded before the run and restored after it, or the key removed when it was absent) was planned here and is not written; it is an open item in `TODO.md`, decided once the device check shows what RetroArch saves (`docs/linux/DECISIONS.md` CU-LAUNCH-NANO-8). Besides the folder and pad keys it holds `stdin_cmd_enable`, `video_driver` and `video_rotation` (W40-D2b, `docs/linux/DECISIONS.md` CU-W40-D2-4 and CU-TURN-5), and at every launch `savestate_auto_save` (the user's own value) and `savestate_auto_load` (`true` for the boot's resume launch, the user's own value otherwise), so a value Quick Resume appended never holds for the next launch (parity-07, CU-AUTOSAVE-OFF-1). The state Quick Resume needs is asked for at the power off and changes no setting (CU-AUTOSAVE-OFF-2). RetroArch may save the appended value into the `--config` file, so Nano keeps the user's own two in `persist.thimsy.retroarch.autostate` with the file's stamp and what it appended last: a value in the file counts as the user's only when it differs from the appended one (CU-GROUP-PARITY-A-2).
- This replaces `linux_handheld_plan.md` §6.2's sorted saves, OA-21's same-core rule, W7-INTEROP-15's `retroarch/linux/saves/<system>/` and `retroarch/linux/states/<system>/`, and the save-family and per-core folders this document drafted on 2026-11-27 (`retroarch/saves/<family>/<system>/`, `retroarch/states/<core>/<system>/`, `thimsy-older/`, `.thimsy-run.json`, `.thimsy-legacy.json`). No card has those folders.
- A screenshot goes beside the game on both platforms (`screenshots_in_content_dir` `true` as shipped; CU-CARD-FILES-11, replacing W7-INTEROP-10).

### 4.18 PPSSPP

| Path under `emulator_config/ppsspp/` | Class |
|---|---|
| `PSP/SAVEDATA/`, `PSP/PPSSPP_STATE/`, `PSP/GAME/`, `PSP/Cheats/`, `PSP/TEXTURES/`, `PSP/flash0/font/` | shared storage: one copy for every device on both platforms (OA-52, OA-53) |
| `PSP/SYSTEM/ppsspp.ini`, `controls.ini`, `<GAMEID>_ppsspp.ini` | Android's live settings files (4.15): written from the launching Android device's set before each launch and taken back after (4.24). Linux never reads or writes them |
| `PSP/SYSTEM/CACHE/`, shader caches | left out: never in a set **(verify the names)** |
| `PAUTH/`, `EXDATA/` | Android |

Each device's PPSSPP settings are in its set, `devices/<id>/ppsspp/PSP/SYSTEM/<same names>` (Android's also `devices/<id>/ppsspp/app/shared_prefs/`).

**At a Linux launch:**

1. Linux's live settings hold its set in use (4.24): the card set's files while the card is in use, else the local set's. They are its local memory stick's `PSP/SYSTEM` files, under `/storage/.config/ppsspp/` **(verify the path PPSSPP uses on Linux)**.
2. PPSSPP runs with that internal memory stick, whose shared folders are symbolic links on `/storage` to the card's (4.15, CU-CARD-FILES). The settings sit inside the memory stick, so the stick cannot be pointed at the card whole. Bind mounts only if PPSSPP refuses the links (OA-55 Q23) **(verify)**.
3. After the game, changed settings files go to the set in use only (OA-56).

The same emulator on both platforms shares one `SAVEDATA` and one `PPSSPP_STATE`; `card.json`'s `emulators` versions warn when the other side's build was newer (4.16). W7-INTEROP-11's override layer (`ppsspp/linux/PSP/SYSTEM/`) and Linux's `ppsspp/linux/PSP/PPSSPP_STATE/` are withdrawn (OA-46, OA-53; never built).

### 4.19 ScummVM

- `emulator_config/scummvm/saves/` is shared storage (OA-53), if both sides derive the same game target ids (to test). Android points ScummVM at it through `savepath` in its own `scummvm.ini`, written before each launch from where the card is now (plan §2.7). Linux writes no `savepath`: ScummVM's default folder is a link to the card's (CU-CARD-FILES), and a `savepath` the user set is used as it is.
- **Settings are per device** (OA-46): Linux's `/storage/.config/scummvm/scummvm.ini` is in its set as `devices/<id>/scummvm/scummvm.ini`; Android's app file is in its set as `devices/<id>/scummvm/app/files/scummvm.ini`. The legacy shared mirror `scummvm/app/files/scummvm.ini` is read once, at Android's migration. There is no shared `scummvm/scummvm.ini` and no `scummvm/linux/scummvm.ini`: W7-INTEROP-12 and OA-39 are withdrawn.
- Game targets whose `path` is a `/saf/` or `content://` path are Android-only. Linux resolves a target's game files from `ROMs/scummvm/`.

### 4.20 Systems with no emulator on a device (OA-22, OA-55 Q15), and PortMaster (OA-55 Q22)

- On Linux, Android's "Android Games" system is replaced by PortMaster's Ports.
- **A system with no emulator set on a device is disabled on that device by default** (OA-55 Q15): one with no system pick in this device's set and no image default, such as GameCube on a device too weak to ship Dolphin, or a custom system another device added. The user enables it by choosing an emulator as this device's default for that system, which writes the system pick (4.25). `enabled` in `systems.json` is not written for this: it stays the library's choice, and a system shows on a device only when both allow it (plan §2.6).
- Such a system's games, saves and settings on the card are left untouched for the devices that run it.
- A system can be enabled when an emulator definition on the device gives it a launch entry for this platform (4.27) and the device profile says the device can run it, so no card format changes when stronger devices arrive.
- **PortMaster is on the card, for Linux** (OA-55 Q22, replacing OA-50; the owner, 2026-12-30, CU-PORTS-FOLDERS: "Yes, switch"). Its ports are ordinary folders in `ROMs/ports/`: `<name>.sh` beside `<name>/` with the game and its saves, `gamelist.xml`, and `PortMaster/` with the program, its settings and runtimes. thimsy-session shows the folder at `/storage/ports`. Nothing is reserved. A card with scripts in `ports/` at its top and none in `ROMs/ports/` keeps that folder. Older Linux builds had all of it in an ext4 image file, `Thimsy/PortMaster.img`; its ports are moved to `ROMs/ports/` and the file is then deleted. What cannot be moved is named in `ROMs/ports/.thimsy-move/image/not-moved.txt`, and the image stays. Names there that begin with `.thimsy-` are Thimsy's own marks.
- **What a port saves in its home folder** is in `ROMs/ports/.home/` (CU-PORTS-FOLDERS-5). The folder itself is on the device, as ports make links in it and the card holds none. `.home/.thimsy-card` has a random number by which a device knows the card again.
- **Portable between Linux devices.** Removing the card removes the ports and their list. The ports of one card are used at a time: the one that has ports, and when both have, the card set for emulator files (4.24). Without a card PortMaster uses a folder on the device, whose ports go to the next card's `ROMs/ports/`.
- **Android leaves it alone.** It never writes or deletes PortMaster's files in `ROMs/ports/` or `Thimsy/PortMaster.img`, and its Ports system stays disabled. `ROMs/ports/` is also Android ES-DE's `ports` system; Linux lists the `.sh` files in it.

### 4.21 `Thimsy/settings.ini` (removed)

- **Not part of the contract** (OA-47 replaces OA-32 and OA-20's card file). Thimsy's own settings live only in the device's settings store: Android's `persist.*` properties, Linux's ConfigStore (`/storage/.config/thimsy/persist.props`). No build writes `settings.ini`, and a file found there is neither read nor deleted. No build ever wrote one.
- `tools/nano-tree/prefs.json` stays as the settings inventory (OA-47). Its classes P, M, A and L no longer put anything on a card; its `card` field (`"theme"`, plan §2.4) marks the keys that go to `Thimsy/theme.json`.
- **The one exception is the theme** (OA-51): 4.26.
- The rules OA-32 set for the file (hotkey buttons, RGB settings, slide actions, scraper accounts and API keys never on the card) still hold for the card as a whole: none of them is ever written to it.

### 4.22 Music playlists (OA-48)

- Music files and any `.m3u` or `.m3u8` already in the user's music folders are on the card as they are; Nano rebuilds those playlists from each scan. A change the user makes to one in Nano goes into that file, only the entry in question, every other line kept, and deleting it in Nano deletes the file (REFACTORING-165).
- **User-created playlists are on the card** as `.m3u8` files: UTF-8, first line `#EXTM3U`, optional `#EXTINF` lines, one entry per line, each entry a path relative to the playlist file's own folder with forward slashes. No tokens, no URLs. A song that is not on the card has its full path; it plays only where that path exists. A PC can edit them.
- **Where:** `Thimsy/playlists/<name>.m3u8` on the card the emulators' files are on (4.15). The playlist's name is its file name, cleaned of the characters FAT forbids. On Linux always; on Android when Keep Emulator Files on microSD is on or ES-DE's folder is on that card. Else, and with no card, a playlist stays in the device's `nano_music.json` (CU-CARD-FILES-18; the folder on internal storage that OA-40 and OA-56 had is not built). The playlists of every card that is in are shown, on both.
- **No device mirror; the card always wins** (OA-48). Playlists are not device specific: every device using the card shows the same ones. While the card is in use, the device's own playlists show beside them, the card's winning a name both hold, and new or changed playlists go to the card (OA-56). The device's `nano_music.json` is a cache of the scan (track metadata), and keeps a change until the file has it.
- **Migration** (both; built, `moveToFolder` in `nano/NanoM3u.h`; OA-64 A29, replacing the coordinator's choice under OA-56): user playlists in `nano_music.json` go to the card, as OA-48 says: `Thimsy/playlists/` on the card in use, written when a card is first in use after the update; a name already taken there is written as `<name> (<model name>).m3u8`. Until then `nano_music.json` keeps them. One the card has already with all of its songs is not written twice.
- Linux hides the music player until it has a media decoder (OA-23, OA-24); the files stay on the card meanwhile.

### 4.23 `Thimsy/emulators/*.json`

User emulator definitions to import (`user_emulators_plan.md` §1 and §1a: `schema` 1, with `launch.linux` and `files` for Linux; `linux_handheld_plan.md` §6.4's draft schema 2 is superseded). Neither platform acts on them straight from the card. Each imports through a confirm screen into internal storage and records the origin. Their format is that plan's, not this document's; 4.27 says what a definition decides on the card.

### 4.24 `emulator_config/devices/<id>/`: one device's emulator set (OA-46)

- **What:** one device's emulator settings files and its emulator picks. One card holds several devices' sets side by side, so different devices keep different settings on the same card. Design: plan §1 to §5. Neither build implements it yet (section 9).
- **The id** (OA-55 Q8, plan §1): `<platform>-<serial>`: `android` or `linux`, then the unit's raw chip serial as read, lower-cased, with each character outside `[a-z0-9._-]` written as `_` and a trailing `.` written as `_` (FAT and exFAT drop it, 1.1), at most 64 characters *(proposed)*, so the id is a valid folder name on exFAT and FAT32. A set is keyed by the unit and the platform (OA-46, decided by the coordinator for owner audit), so a dual-boot ARC-D keeps two sets on one card, and two units of one model keep one each. The raw serial is on the card, readable by anyone the card is lent to; OA-55 Q8 accepts that. With no usable serial, the id is `<platform>-random-` and 16 random hex digits (`"source": "random"`); two units with one serial give the second a collision id, `<platform>-<serial>-` and the first 8 hex digits of its fingerprint (`"source": "serial+fp"`).
- **`device.json`:** the set's label, written last, so a set folder without it is partial (a copy that did not finish) and is never used as the truth. Schema `linux/schema/emu-set.schema.json`:

```json
{ "version": 1, "id": "linux-9c1d0e7a42b35f86", "platform": "linux",
  "model": "anbernic-rg-arc-d", "name": "Anbernic RG ARC-D", "source": "serial",
  "fp": "5e0a9c41d2b7f318", "thimsy": "0.2", "first": "2026-12-01", "last": "2026-12-03" }
```

  `model` is multi_device_plan.md's descriptor id and `name` its display name; menus show both the model name and the id. The user's own device name is never written. `fp` is a hash of a second hardware value, used only to catch two units with one serial (plan §1). The id must equal the folder's name. The device's local copy also has `live` (which set the live files hold now) and `migration`, which never go to the card. OA-55 Q6's `changed` is dropped (OA-56).
- **`picks.json`:** this device's system and game picks (4.25).
- **Settings files:** `<emu>/<rel>`, each at the path it has in the emulator's folder, and `<emu>/app/<rel>` for Android app-private settings. Which files they are comes from the emulator's definition (`files.settings`, 4.27); Nano holds no list of its own. A first cut the shipped definitions carry (plan §2.7, ***proposed***; that table also covers Vita3K, Eden, Dolphin, Azahar, ARMSX2 and hakuX):

  | Emulator | In the set | Shared storage (4.15) or left out, never in the set |
  |---|---|---|
  | RetroArch | `retroarch.cfg`; `config/` (core options, overrides, remaps); user-made `autoconfig/` profiles (Android only) | shared: `system/`, `cheats/`, the saves and states beside the ROM or where RetroArch's settings send them (4.17); left out: `.lpl` playlists, thumbnails, shaders, caches |
  | PPSSPP | `PSP/SYSTEM/ppsspp.ini`, `controls.ini`, `<GAMEID>_ppsspp.ini`; Android `app/shared_prefs` | shared: `PSP/SAVEDATA`, `PSP/PPSSPP_STATE`, `PSP/GAME`, `Cheats`, `TEXTURES`, `flash0/font` (4.18) |
  | ScummVM | `scummvm.ini` (Android `app/files/scummvm.ini`) | shared: `saves/` |
  | Flycast (Android) | `emu.cfg`, `mappings/` | shared: `data/` (BIOS, VMUs, states) |
  | Other Android emulators | their `app/` items and config files **(list to check per emulator)** | shared: emulated drives, saves, memory cards, states, BIOS; left out: caches |

  Caches, logs, shader caches and anything over 16 MiB are never in a set. Settings files are copied as bytes, never parsed, so they may hold absolute paths; Nano sets folder keys from where the card is now before each launch (plan §5.6 step 3).
- **`emulators/<def id>.json`:** this device's user emulator definitions in its card set, copied there with the local set at the first "Yes" (OA-56); a reinstalled device gets them back by using the card. A copy changed on the card is used only after the user accepts it on the device through the import screen; shipped definitions are never copied (OA-55 Q21, plan §2.8).
- **`.previous/`:** the set as it was before the last replace (Copy emulator settings from another device), kept once.
- **Who writes it:** only the device whose id it is. Every other device leaves it alone and never deletes it. The one reader from outside is Settings > Game Settings > Copy emulator settings from another device (OA-55 Q7, plan §4.5): it lists every device's set on the card, of any model and either platform, by its label, and this device's own local set (on Linux with the emulator files on slot 2, the boot card's set), and copies one into this device's card set after a confirm (never into the local set, OA-56). From a set of the same platform every emulator's files and the picks are copied; across platforms only the emulators whose definitions mark their settings files compatible (`files.settings[].cross_platform`), and no picks (decided by the coordinator, for owner audit).
- **Using a storage device** (OA-56, replacing OA-46's "SD card settings" switch, which was never built, and OA-55 Q6 and Q16): when the device is set up for external storage (Android: `emu_sd` on; Linux: a card in slot 2, the boot card being always in use, OA-58) and a card is attached, Nano uses the storage device last used at once, with no prompt, at start and when it is put back, and asks "Use the files on this storage device?" about a new one; "Yes" is remembered, "No" is not (OA-64 A2, replacing "once per attachment, again after a reboot"; plan §4.1). The Linux boot card is the device's primary storage: always in use, never asked about; the prompt is only for other storage, a card in slot 2, a USB drive or a network share (OA-58; plan §4.1, §9 question 31). No: the card set is neither read nor written. Yes on a card with this id's set: it is used as it is. Yes on a card without one: the device's local set is copied there first (each file, `picks.json`, then `device.json` last), then the card's copy is used (OA-46's rule; decided by the coordinator, for owner audit). A device not set up for external storage gets no prompt, ignores the card set and the card's theme, and uses only the card's games (OA-55 Q16, OA-60 Q32); ES-DE's store mode works as today, so a library store moved to the card (Move ES-DE to microSD: gamelists, media, collections) is still used, and only the emulator sets and the theme are ignored (decided by the coordinator, for owner audit, plan §4.1). Attaching another storage device that holds settings while one is in use asks about it, and "Yes" switches to it: the live files' changes go into the card set in use first, since that card is still attached, then the live files are put back and the new card comes into use; a switch during a game is not deferred, and that run's changes are lost (OA-64 A4); several attached at start are listed (unless the remembered one is among them, which is used), and the user picks one or none (OA-60 Q33, plan §4.4). Defaults: on for Linux; on Android, `emu_sd` (OA-55 Q10, plan §4.1, §4.6).
- **The set in use** (OA-56, replacing OA-46's mirror refresh and three-way sync): the local set is the device's own and no card ever writes it. While the card is in use, its live files hold the card set (a file the card set lacks comes from the local set: the card wins a conflict), and every change goes to the card set only; when the card stops being in use, the live files are put back from the local set. Nothing goes from one side to the other except the copy at the first "Yes". No clash copies are kept (4.15). Sync state stays on the device (plan §5.1, §5.2). The live files are a view for the emulator, not the device's data, and nothing is put back over a change not yet in its set (plan §5.1). Android's migration makes the local set from the device's own files only; a shipped build's settings files on the card it adopted become this device's set on that card, card to card, at its first "Yes" (plan §6.1 step 4).
- **A change a card cannot take is lost** (OA-60 Q34, replacing the waiting changes proposed under OA-56; OA-64 A3; plan §5.1): a change bound for a card that cannot reach it (the card pulled during a game, a card that turns read-only, a write that fails, inside `usb_storage_plan.md`'s 10 s grace or after it) is lost at once. Nothing waits on the device for a card: there is no `held/` folder on Android or Linux, no Discard action, nothing held in the live files and no retry, and nothing is taken in when that card is in use again. It never goes into the local set instead. Nano says once that the changes were not saved.
- **In use, card can't be written** (plan §4.1, §5.5): a card set Nano cannot read, or a card that turns read-only or fails a write while present: the card's library is still shown, and each change that cannot be written is lost at once, a change Nano could write only to the card (a gamelist edit, a scraped image) included (OA-60 Q34, OA-64 A3). A drive that comes back, inside the grace or after it, is the remembered one and is used again at once, with no prompt; the changes not yet in its set were lost when the writes failed (plan §4.3).
- **A run cut short** (a power cut, a flat battery, a reboot during a game; plan §5.6) gets no special handling (OA-64 A2, dropping the take-back at the next start that the coordinator decided and OA-60 Q34 kept). When the card that run used is the remembered one and attached at the next start, it is in use at once and the next sweep takes the changed live files into its set as it does any change; otherwise the run's changes are lost, like a pulled card's (OA-60 Q34): nothing is kept on the device for it. A run of another unit's set (single-card Linux, the card moved) loses its changes too; this unit never writes that unit's set. A card pulled during a game loses that run's settings changes (OA-60 Q34, plan §4.3).
- **Android's live settings files.** An Android emulator that reads its settings only from its own folder on the card (a definition with `files.live: folder`: PPSSPP's `PSP/SYSTEM`, Flycast's `emu.cfg`, Azahar's `config/` and the like) keeps reading `emulator_config/<emu>/`. Before each Nano launch the device writes the copies of its set in use there (the card set's, a file it lacks from the local set; a missing or empty copy is not written), and after the run takes the changed files back into its card set, only while the launch's card is in use and the file matches no other set's copy of it. Nothing is marked or kept: the files there are the last launching device's, and that device's set already has them (OA-55 Q9; plan §5.6). RetroArch has none (4.17). Linux never reads or writes these files.
- **PC edits:** a file of a card set edited from a PC is used the next time its live file is written, while that card is in use. To change one device's settings from a PC, edit `devices/<id>/...`. A PC edit to an Android live settings file in a card folder is replaced at that emulator's next Nano launch, and `emulator_config/retroarch/retroarch.cfg` is not read after migration (plan §5.3).
- **Single-card Linux:** `/storage` moves with the card, so the local set can belong to another unit. The local set is then parked on the device and this unit's own set put back (plan §5.4). Nothing on the card changes for it. A bootable card boots only on its own model for now (a board check at boot shows "This card is for <model>" and powers off; `TODO.md`), so it moves only between units of one model.
- **Linux's cards** (OA-55 Q10, plan §4.8). The card is the boot card's exFAT game partition: Linux writes its set there in this layout, with its local set in ext4 `/storage`, because Android can read only the exFAT partition. Since the boot card is always in use (OA-58), every change goes to its set, and the ext4 local set keeps what it held at first boot. A Linux boot card in an Android device works as a game card: Android uses its library, art and media, and Copy emulator settings offers the Linux set. It may also be Android's emulator-files card: Move Emulator Files to its exFAT partition puts Android's set and shared storage there beside Linux's (OA-56). Android never writes a Linux set and never reads the ext4 partitions. A second slot works like Android's card slot: Linux's emulator files can be moved to the card in slot 2, which is then the storage device in use, its library shown merged with the boot card's (OA-56). Move Emulator Files to slot 2 also copies this id's set from the boot card to slot 2, unless slot 2 already has a set for this id, which is used as it is. From then on the boot card's `devices/<id>/` is this device's local set: it is used whenever slot 2 is not in use, the copy at "Yes" takes it to a fresh card, and Copy emulator settings lists it as this device's own; slot 2 never writes it, and the ext4 set's first-boot copies are not used (decided by the coordinator, for owner audit; plan §4.8). The move also moves the boot card's shared storage into slot 2's card folders, as Android's move does, with nothing overwritten (a file slot 2 already holds is kept as slot 2 has it); what was not moved stays on the boot card as the device's own shared storage. Moving back (with slot 2 in use) moves slot 2's shared storage back with nothing overwritten (a file the boot card holds is kept as it has it) and does not copy slot 2's set over the boot card's `devices/<id>/`, which is the device's own until the move finishes (OA-56); afterwards it is the card set again and the ext4 set the local set, which the move does not touch. Nano then offers once to copy slot 2's set for this id into the boot card's set (Copy emulator settings; the old one kept once in `.previous/`, `device.json` last) (***proposed***, plan §4.8). The boot card stays the default. With slot 2 out or "No", the boot card's own library, its set and its shared storage are used (4.15).
- **A set never holds shared storage** (4.15): no emulated drive, save, state, BIOS or cheat file, and no file the definition leaves out.
- **Shipped builds** ignore `devices/`. `repoint` rewrites only an absent card id followed by `/emulator_config`, which is right for this card anyway.

### 4.25 `emulator_config/devices/<id>/picks.json`

- **Owner:** the device whose set it is (4.24). Schema `linux/schema/picks.schema.json`: strict at the top, open per entry.

```json
{ "version": 1,
  "systems": { "psx": { "launchType": "libretro-core", "coreSo": "pcsx_rearmed_libretro_android.so",
                        "key": "core:pcsx_rearmed" } },
  "games":   { "n64/Mario Kart 64 (USA).z64": { "label": "Mupen64Plus-Next", "am": "",
                                                  "key": "core:mupen64plus_next" } } }
```

- **`systems`** is keyed by `systems.json`'s `id`, with the launch fields' own names (`launchType`, `coreSo`, `package`, `launchArgs`, `intentTemplate`), which both builds use. Only systems whose pick differs from the device's image default (`nano_emu_defaults.json`, W8) are written; a system with no entry uses the image default. Choosing an emulator for a system that is disabled on this device (4.20) writes its entry here and enables it on this device.
- **`games`** is keyed by the game key, form (c), with `emulators.json`'s fields (`label`, `am`). On the device, local game picks are keyed `<card id>/<system>/<rel>`. Local picks and `picks.json` never update each other (OA-56), except at the first "Yes" on a card with no set for this device, when the local entries with this card's id are copied in with the card id stripped (plan §2.2, §4.2). Games outside a card's `ROMs/` keep their path. A pick for a game or system only on the device, made while a card is in use, goes to the device's local picks, never here (OA-60 Q30).
- **`key`** is the portable key of the same pick (section 5), informative only.
- **A pick this device cannot run** is kept and falls back at launch (section 5); a fallback is never written here.
- **The merged view** (OA-56): while the card is in use, a pick is the entry here, else the device's local entry; a pick changed meanwhile is written here only. The device's local picks are never changed from it (plan §5.1). Per-device picks on the card are phase 3 work, after `linux-next`'s phase-2 rework (decided by the coordinator, for owner audit).
- An unreadable `picks.json` is not used and not overwritten (1.2): the local picks are used, and Settings says so.

### 4.26 `Thimsy/theme.json` (OA-51)

- **What:** the theme switches (which interface Nano shows: XMB, ES-DE, Minima and the like, with their style switches) and each theme's settings (theme set, variant, colour scheme, font size). Not device specific: every device using the card shows the same theme. The card takes priority over the device's local value while the card is in use; otherwise the device's local value is used (OA-51, OA-56). A card's theme applies only on a device set up for external storage, after "Yes" (OA-60 Q32, narrowing OA-55 Q2): a device not set up for it ignores this file.
- **Where:** `Thimsy/theme.json` on the theme card: the storage device in use (OA-56, plan Conventions). So a card in use with no store on it still gives its theme.
- **Format:** schema `linux/schema/theme.schema.json`. Keys are `prefs.json`'s portable `ini` names; values are strings in the device store's own encoding, so nothing is converted. Unknown keys are kept, and a key missing from the file uses the device's own value until the theme next changes (plan §2.4).

```json
{ "version": 1,
  "theme": { "home.theme": "3", "esde_theme.set": "colorful-simplified-es-de",
             "esde_theme.color_scheme": "colorful-dark" } }
```

- **The theme keys (30)** (plan §2.4, OA-55 Q3; the rule: a key that chooses which interface Nano shows, or how it looks, and does not depend on the screen or the buttons):
  - interface: `home.theme`, `home.xmb`, `home.carousel`, `home.minima`;
  - look: `home.font`, `home.wallpaper_effect`, `home.wallpaper_dim`;
  - XMB style: `xmb.theme`, `xmb.color`, `xmb.color_custom`, `xmb.background`, `xmb.font`, `xmb.day_night`, `xmb.wave`, `xmb.wave_explicit`;
  - DSi style: `dsi.dark`, `dsi.effect`, `dsi.tile_icon`, `dsi.rom_title`;
  - Minima style: `minima.background`, `minima.long_names`;
  - ES-DE theme: `esde_theme.set`, `esde_theme.variant`, `esde_theme.color_scheme`, `esde_theme.font_size`;
  - ES-DE home: `esde.menu_color_scheme`, `esde.platform_sort`, `esde.menu_blur`, `esde.transition`, `esde.clock`, `esde.variant_triggers`.
- **Never in it, kept local:** the aspect ratio (OA-51, decided by the coordinator for owner audit) and the other screen-dependent keys; the two-screen keys; sounds, `nav_sounds` included (OA-55 Q3); the battery percentage, boot target and theme download URL; wallpaper images that are not on the library card.
- **Wallpaper images** (OA-55 Q3): a custom wallpaper image stored on the library card travels with the card's theme. Its key (`home.wallpaper_xmb_top`, `home.wallpaper_xmb_bottom`, `home.wallpaper_dsi_top`, `home.wallpaper_dsi_bottom`) goes into `theme.json` as a path relative to the card's root, and each device reads it against its own mount of the card. An image anywhere else stays local: its key is not written, and the device's own value is used.
- **The device's own theme** (OA-55 Q1, plan §4.7): the card's theme and the device's are separate values. Before a card's theme is shown, the device's own values are saved on the device; when the card leaves, they are put back. Theme edits made while a card is in use go to `theme.json` and the live keys, not to the device's own values. There is no switch for it: the storage prompt is the only question (OA-55 Q2, OA-56).
- **Seeding:** a theme card with no `theme.json` gets one written from the device's current values. On a new device those are the image's seeded defaults (OA-35).
- **A missing theme set** (OA-37): when `theme.json` names a set this device cannot find, Nano shows the default theme without changing the stored choice, and shows the chosen one again when it appears.
- **The ES-DE app:** four keys are mirrored into `es_settings.xml`, and a theme change made in the app is taken back under plan §2.4's checks (4.1, OA-55 Q4).
- **One storage device at a time** (OA-56): only the card in use gives its `theme.json`.
- Shipped builds ignore it.

### 4.27 Emulator definitions (OA-54)

- **What:** every per-emulator rule in this contract comes from the emulator's definition file, `user_emulators_plan.md` §1's definition, extended in its §1a: which files are per-device settings (`files.settings`, 4.24), which are shared storage and where on the card (`files.shared`, `storage.card_folder`, `bios`; 4.15), which are left out (`files.exclude`), how the emulator is pointed at its files and how its config reaches it at launch (`files.live`, `files.shared[].point`, `files.after`; 4.15, 4.17), its launch entries per platform (`launch.android`, `launch.linux`, with each libretro entry's `core_file`, the core's file name per platform, through which `systems.json`'s `coreSo` is read and written; 4.8, section 5), its hotkeys and controller map, and what needs the card (`files.shared[].place`, `storage.needs_card_to_start`).
- **The shipped emulators use the same files**, so a definition written by hand gets the same integration. The first-cut tables in 4.15 to 4.19 and 4.24 are what the shipped definitions carry; they are data, not code.
- **What stays in code:** the file formats, the pointing methods (4.15), the base folders a definition may name on each platform, and the safety rules no definition can loosen (the 16 MiB cap, caches never synced, the path limits and origin rules of `user_emulators_plan.md`). No list of emulators, packages, files or folders, except, for now, Android's framework launch of a `libretro-core` system from the home screen, compiled into system_server (plan §2.8 says why); Nano's own libretro launch reads the `frontend: libretro` definition.
- **Where:** shipped definitions are in the image (Android `/system/etc/gammaos/hotkeys/`, Linux `/usr/share/thimsy/emulators/` *(proposed)*); user definitions are local (Android `/data/system/gammaos/hotkeys/`, Linux `/storage/.config/thimsy/emulators/` *(proposed)*). On the card there are only `Thimsy/emulators/*.json` to import (4.23) and a set's copy of its device's user definitions (4.24).
- **Format:** plain, documented JSON a user can read and write. Its schema, `linux/schema/emulator-def.schema.json`, is shared with `user_emulators_plan.md`; its Linux half (`launch.linux`, extensions, BIOS targets, devices) is written, uncompiled (EMU-DEFS, DECISIONS.md CU-EMU-DEFS-1), as are an image definition's `defaults` (Linux's default emulator per system) and a core definition's `core_options` (CORES, CU-CORES-1, -4), and the `files.*` fields come with PCFG-B.
- **Not implemented now** (OA-54): `per_device_config_plan.md` §2.8 and `user_emulators_plan.md` carry the design, and nothing built now may hard-code what a definition should say.

### 4.28 `.thimsy-installer.json` (the Universal Installer's record)

- **What:** the files the Universal Installer's Prepare-storage job (`thimsy-installer storage`, `installer/docs/engine-protocol.md`) wrote onto the card, so a later run refreshes only its own unmodified pack-ins and never overwrites a file the user changed or put there (universal_installer.md section 15, decision 14).
- **Format:** JSON, `{"version": 2, "files": {"<card-relative path>": {"sha256": "<64 lowercase hex>", "origin": "packin" | "user"}}}`. Paths are `/`-separated and relative to the card's root. `packin` is a pack-in the installer may refresh while the card's copy still has the recorded hash; `user` is a file the user chose (ROMs, BIOS), recorded so it is never taken for a pack-in. A version 1 entry is a bare hash string, read as `origin: user`; a hash in upper case is read in lower case. Unknown fields, at the top and in an entry, are kept (1.3). `pending`, an object of path to hash at the top level, is there only while pack-ins are being copied, or after a run that was stopped then: the pack-ins that run was about to write. A file on the card with its pending hash is the installer's, and is written into `files` by the next run; with other contents it is the user's, unless `files` already says otherwise. The next run empties `pending`. A record of another version, or one that is not a small regular file (a link, a FIFO, over 64 MiB), is refused: the job stops with the card unchanged.
- **Who writes it:** only the installer, through the temporary-name rule of 1.2 (`.thimsy-installer.json.tmp.<pid>`, then a rename). Nano and the Linux and Android builds never read, change or delete it, and a card mover copies it as any other file.
- **A stopped run's leftovers:** the installer copies each file to `<name>.tmp.<pid>` (or `<name>.tmp.<pid>-<n>`) beside it first. At the start of its copies it removes the plain files of those names, and only beside the files that run is to place (and the record itself); a name the user chose or the record holds is never taken for one. Decisions: `docs/linux/DECISIONS.md`, CU-INST-LINUX-2 and CU-GROUP-SYNC54-INSTALLER-1.

## 5. Emulator choice

**Portable keys** (the schemas' `emu_key`):

- `core:<libretro name without suffix>`, normalised through an alias map (`mupen64plus_next_gles3` is `mupen64plus_next`).
- `emu:<id>` for a standalone emulator, a platform-neutral id: `emu:ppsspp`, `emu:scummvm`, `emu:flycast`, `emu:dolphin`, `emu:azahar`, `emu:melonds`, `emu:m64plus-fz`, `emu:armsx2`, `emu:hakux`, `emu:vita3k`, `emu:seedlessds`.
- `family:<name>` for one engine under several names (`family:melonds`: WatermelonDS and the melonDS DS core).

**The family table** is shared data: generated from ES-DE's `android` and `linuxarm` tables at one pinned ES-DE commit, plus a hand-kept alias list. It maps labels, `coreSo` names and Android packages to keys, and fills the informative `key` fields. It no longer decides saves: the save beside the ROM is every core's (OA-55, 4.17), so there is no `saveCompatible` column and no `save_family` in the definitions.

**Picks are per device** (OA-46, replacing OA-38's shared picks and W7-INTEROP-2's `systems.linux.json`). The launch configuration, which emulator, core or app launches each system and each game, is the device's own, `systems.json`'s launch fields included (4.8). A pick made on one device never changes another device's, on either platform.

| Where | Per system | Per game |
|---|---|---|
| The device (the local picks, the device's own) | `nano_systems.json`'s launch fields (Android `/data/system/`, Linux the same file under `/storage/.config/thimsy/data/system/`) | `nano_game_emulators.json`, keyed `<card id>/<system>/<rel>` |
| The card, this device's set (while the card is in use) | `picks.json` `systems` (4.25) | `picks.json` `games` |
| Legacy, read once at Android's migration as picks, then never | `<alternativeEmulator>`; `systems.json`'s launch fields | `<altemulator>`, else the `emulators.json` item |

**Resolution, per launch, both platforms** (plan §5.7): the first that can run here (`nanoplat::Emulators`, which answers from the definitions' launch entries, 4.27) of: the game's pick in this device's set in use (the card set's entry, else the local one, OA-56); the system's pick in that set; the image default (seeded once into the device's store, W8); the system's own emulator (for a game pick that cannot run); a custom system's first catalog emulator; else "Emulator not installed", shown, with every stored value kept. A fallback is never recorded. Only a system enabled on this device launches; `systems.json`'s launch fields are never read for a launch, so a system with no pick and no image default here is disabled until the user picks one (OA-55 Q15, 4.20).

**The ES-DE app** keeps its own picks in its labels; Thimsy's picks do not reach it, and its picks do not change Thimsy's (OA-55 Q5, plan §2.3).

**Wave 8.** `step/w8-emu`, merged into `linux-next`, built OA-38's shared picks. Its platform interface, the seeded image defaults and the fallback chain stay; Linux writing labels and `emulators.json`, keeping an unrunnable label as a pick, and the store-mode heal skip are reverted. This is done on `linux-next` before `linux-next` merges into `linux` (OA-46, plan §7).

## 6. Direction of travel

**Using a card** (OA-56). A device shows its own files plus those of one storage device, the card in use after "Yes" at the prompt. Game lists, media and ROMs from both appear together; where a game list conflicts the games from both are shown, and where a setting conflicts the card wins. A change made while the card is in use (a setting, a scraped image, a list edit) is written to the card only; the device's own copy stays as it was. With no card in use, changes are local. A card never changes the device's own settings or media. "No" at the prompt ignores the card's settings and game lists for that attachment. Changes to a game or system only on the device stay on the device, also while a card is in use (OA-60 Q30), and a change the card cannot take is lost, never kept on the device for it (OA-60 Q34, 4.24).

Between any two devices that use one card, whatever their platform:

| Data | Rule |
|---|---|
| The library, gamelists (favourites, hidden games, play counts, Recently Played), collections, media, downloaded themes, `systems.json`'s shared fields, ES-DE settings | shared by every device; on the card only, the card wins (OA-49) |
| The theme (`Thimsy/theme.json`) | shared by every device; the card wins; the device's own value with no card (OA-51) |
| Music playlists | shared by every device; on the card only (OA-48) |
| BIOS, emulated system storage, in-game saves and save states | shared by every device and both platforms; on the card, no mirror; each device's own copy is separate, used with no card in use and never merged (OA-56); RetroArch's saves and states beside the ROM, one for every core (OA-52, OA-53, OA-55) |
| Emulator settings and the launch configuration (picks, `systems.json`'s launch fields) | per device: each device's set rides on the card in `devices/<id>/` and is used only by that device (OA-46) |
| RetroArch `.lpl` playlists | per platform (OA-23) |
| Thimsy's own settings, scraper accounts | never on the card (OA-47) |
| PortMaster and its ports | Linux only: on the card in `ROMs/ports/`, shared by every Linux device using the card; Android leaves it alone (OA-55 Q22) |
| Systems with no emulator on a device | kept on the card; disabled on that device until the user picks an emulator (OA-22, OA-55 Q15) |

| From | To | Arrives | Does not arrive |
|---|---|---|---|
| Either Thimsy build | Thimsy Home, mainline ES-DE | ES-DE's own files (OA-20) | Nano's own files; Thimsy's picks |

## 7. What each side must tolerate

- **Both:**
  - unknown files, folders, tags, keys and fields (kept);
  - labels, picks and keys they cannot run (kept, shown as unavailable);
  - every legacy path form;
  - a missing `format.json`, `card.json`, `picks.json` or `theme.json`, and a partial set (no `device.json`);
  - other devices' sets in `devices/` (left alone, never deleted);
  - save and state files of cores it does not have, beside the ROM or in RetroArch's own folders (left alone);
  - PortMaster's folders in `ROMs/ports/`, or an older build's `Thimsy/PortMaster.img` (Android leaves both alone; Linux moves the image's ports out, 4.20);
  - a `systems.linux.json` or `Thimsy/settings.ini` (ignored, never written);
  - gamelists and media from mainline ES-DE;
  - temporary files left by a pull.
- **Linux additionally:** never reads or edits Android's `app/` mirrors, Android's live settings files, `Android/`, Android's RetroArch config files or `emulators.json`; reads another device's set only through Copy emulator settings from another device; ignores the `<command>` lines in `custom_systems`; treats Android packages as not installed (fail closed).
- **Android additionally (from the floor):**
  - never deletes another device's set or another core's saves and states;
  - keeps a launch tuple it does not know;
  - resolves forms (c) and (d);
  - treats an id in `card.json`'s aliases as this card;
  - skips `devices/` in its emulator_config move;
  - never writes or deletes what PortMaster has in `ROMs/ports/`, nor `Thimsy/PortMaster.img`.

## 8. Tests

**Now:** `linux/tests/test_card_contract.py` validates every JSON file in `linux/tests/fixtures/card/` against its schema and checks that each schema refuses what this contract forbids: path aliases, absolute or `..` copy paths, scraper accounts in `systems.json`, relative keys in `names.json` and `index.json`, emulator keys that are paths or packages, set ids that are not `<platform>-<serial>` (lower case, folder-safe, 6 to 64 characters), a random id or a collision id, local-only fields in a card set's `device.json`, and theme values that are not strings. It also checks the rules between `android-cube/` (a card as the Cube leaves it) and `linux-written/` (the same card after a Linux visit):

- `names.json`, `index.json` (the visit scraped nothing; Linux writes them normally when it scrapes, OA-64 A30), `emulators.json`, `es_settings.xml` and Android's PPSSPP live settings file are byte-identical;
- `systems.json`'s launch fields are as they were;
- labels and unknown tags survive;
- play counts only grow;
- collection lines are kept verbatim;
- no file the card had is gone;
- no `emulator_config/conflicts/` or `emulator_config/fallback/` folder is written (OA-56);
- every file Linux added is one this contract lets Linux write: the library files (`es_settings.xml`, gamelists, collections, `downloaded_media/`, `es_systems.xml`, `format.json`, `systems.json`, `names.json`, `index.json` and a damaged `names.json` or `index.json` set aside; 4.1 to 4.4, 4.6 to 4.8, 4.11, 4.12), its own set, `card.json`, `theme.json`, playlists, PortMaster's files in `ROMs/ports/` (4.20), saves and states beside the ROM with the disc files (4.13) and the files a core keeps itself there, the BIOS folders the emulator definitions name (4.14), and shared storage in the per-emulator folders (4.17 to 4.20);
- each RetroArch save and state Linux added sits beside its own ROM (4.17), and none is in a save-family or per-core folder;
- nothing Thimsy owns holds an absolute card path;
- every Cube prefix in the card's files is in `card.json`'s aliases;
- no `settings.ini`, `systems.linux.json`, `linux/` folder, PPSSPP override layer or shared `scummvm.ini` is written;
- `theme.json` holds only the 31 theme keys and the four wallpaper keys, the latter as paths relative to the card;
- playlists are relative `.m3u8`.

`multi-device/` holds a card with two Android sets (one with a random id), one Linux set, one partial set and a `theme.json` with a key from a newer writer; the test checks each set's folder name against its id and platform.

The vectors are hand-written: no build produced them. The real writers are checked on their own: the host scenario `esde_store_cube_card.jsonl` plays a Linux visit to a Cube's card (its collection, `names.json`, `es_settings.xml` and a gamelist with tags Nano does not know), and Nano's unit tests cover `systems.json`'s launch fields (`NanoSystemsHeal_test`), the disc files (`NanoDiscs_test`) and the `.m3u` playlists (`NanoM3u_test`).

**Later** (interop-2026-11-26/contract.md §4, plan §8.5, `linux_handheld_plan.md` Phase 3):

- T1: the shared parsers load and save each vector unchanged; Linux-only fields survive the Android writers compiled for the host.
- T2: the host Nano in the e2e jail mounts the Cube vector at its serial and replays the user actions above.
- T3: the same on loop-mounted exFAT and FAT32 images.
- T4: the device round trips on the ARC-D with the one spare card (OA-18): Android and Linux each keep their own set on the one card, and the theme follows both ways.
- Plan §8.5's host scenarios: two fake devices sharing one card image, single-card Linux moved between units, two units with one serial, a card from a shipped build, two devices running different cores for one game (both use the one save beside the ROM), PPSSPP on Android and Linux sharing `SAVEDATA` and states, a Linux boot card in an Android device, Linux with the emulator files on slot 2 and the card pulled (the boot card's own storage used, nothing merged when it returns), the card last used remembered (in use at once after a reboot and when put back, with no prompt; only a new card asked about, OA-64 A2), a second card saying "Yes" mid-game (the switch made at once, not deferred, and that run's changes lost, OA-64 A4), a clone of the card in use put in beside it (ignored; both clones in at start: the lower slot used, OA-64 A54), the local set unchanged by a card in use, PortMaster's image used from the emulator-files card when both cards have one, a hand-written definition getting the same handling as a shipped one.

## 9. Known gaps and where each fix lands

From INTEROP-AUDIT.md and its reports, and from `per_device_config_plan.md` §8. "Android-surface" means the change alters what the Android build does or writes: an H.3 verified move, the AOSP build and the owner's smoke test before nano-144. Every fix in this table is later work; none is made by this document. Line numbers are approximate.

| Gap | Severity | Fix lands in | File and function |
|---|---|---|---|
| G1: Linux never enters store mode by itself | CRIT | Linux | `nano/platform/linux/Volumes.cpp` (a default-store hook), setting `persist.gammaos.nano.esde.dir=<cardRoot()>/ES-DE` at first run; shared `NanoEsdeStore.cpp` `esdeDataDir`/`esdeStoreMode` (120-132) read it. Not the internal path: `esdeStoreFollowCard` skips `emulated` (check.md C-1). **Written, uncompiled (CU-ESDE-STORE-1, -2):** the boot card's games drive's `ES-DE` folder, through the StorePaths seam's `defaultStoreDir()` and the shared `esdeStoreTick` |
| N1: every libretro launch from the XMB refused on Linux | CRIT | Linux, via OA-4 | `NanoMenuXmb.cpp` `NanoMenu::coreSoExists` (3345) to a new `nanoplat::Emulators::installed`; Linux answers from the shipped definitions' `launch.linux` entries, which are the image's emulator manifest (4.27) |
| G2, C-2, C-3: Cube paths do not resolve; names.json pruned, index.json art cleared | CRIT | Linux, then Android | alias resolution in an extended `nanoplat::Volumes` (`canonicalStorePath`, `cardAliases`); `NanoMenuScraper.cpp` `saveRomNameOverrides` (prune) and `loadScrapeIndex` (`artOk`) resolve aliases; Linux in compatibility mode (4.11). **Written, uncompiled (CU-ESDE-STORE-3 to -7):** as a StorePaths seam (`nano/platform/seams/StorePaths.h`), not in `nanoplat::Volumes`; the collection reader, ROMDirectory and the `names.json` and `index.json` readers call it. Android's half is G8, G9 |
| OA-46: one emulator set and one set of picks shared by every device on a card | HIGH | shared, Android-surface, and Linux | plan §8: `NanoDeviceId`, `NanoEmuSets` (new), `NanoEmuSync` (set paths, keys with the set id), `NanoSdMove.cpp` (`emuSettingsSync`, the card-folder settings files, the storage prompt and the set in use, `emuSdForeignDialog` replaced), the `DeviceIdentity`, `DeviceStore` and `EmulatorFiles` interfaces, thimsy-session's `/run/thimsy/unit-serial` |
| G2: id repair ignores the Cube form | HIGH | shared, Android-surface | `NanoEmuSync.cpp` `emusync::isVolumeId` and `repoint` learn the 36-character form (check.md B9); `repoint` also walks `devices/` |
| G5, C-4: Linux deletes `<alternativeEmulator>`, rebuilds `<altemulator>` with Android `am`; Android per-game `am` choices applied on Linux then fail | HIGH | shared, Android-surface | `NanoMenuPS3EmuCatalog.cpp` `setGameEmulator` writes local and card picks (4.25), never `esdeStoreSaveGameEmu`; `esdeStoreSaveSystemEmus` and `esdeStoreApplySystemEmus` (833-913) stop writing and adopting labels; `NanoEsdeStore.cpp` `esdeStoreLoadGameEmus` and `esdeStoreSaveGameEmu` used only by Android's migration (plan §8.2) |
| C-5, G10: `systems.json` launch tuples ping-pong | HIGH | shared, then Android | `NanoMenuXmb.cpp` `esdeStoreAdoptSystems` (1123-1215) adopts the shared fields only; `esdeSystemsJson`, `esdeStoreSaveSystems` keep every existing system's launch fields as read (4.8); `loadSystemsConfig` applies this device's picks |
| G4, N2: no Linux fallback; Linux defaults are Android cores; PPSSPP and ScummVM refused | HIGH | Linux | `nano/platform/linux/Launcher.cpp` `argvFor` (398-415) and the missing-core path (196-197); the built-in table in `NanoMenuXmb.cpp` (`kXmbSystemDefs`, 233-248) to `Emulators::defaultFor` |
| G3, C-6: Linux RetroArch saves to ext4, states unset | HIGH | Linux | the image's `retroarch.cfg` ships `savefiles_in_content_dir` and `savestates_in_content_dir` true and the four sort keys false, as Android's does (4.17; CU-FIRST-IMAGE-3, no device has shown it); `Launcher.cpp` writes `/run/thimsy/ra-append.cfg` and passes `--appendconfig`, its folder keys from RetroArch's definition |
| OA-52, OA-53, OA-55: shared storage; RetroArch's live config on Android on device storage | HIGH | shared, Android-surface, AOSP and Linux | plan §8: `NanoSdMove.cpp` `emuMoveStart` moves the definitions' shared storage, RetroArch's settings staying on device storage; `EmulatorFiles::point` (links on `/storage`, keys, binds through thimsy-session) and the device's own shared root with no card in use (OA-56); `raLaunchConfig`, `retroarchConfigFile()` and the framework's `NanoRetroArchConfig.java` name RetroArch's live config on device storage (OA-55 Q9) |
| OA-55 Q15: systems with no emulator on this device are shown | MED | shared, Android-surface | `NanoMenuXmb.cpp` `loadSystemsConfig` disables them on this device; `NanoMenuPS3EmuCatalog.cpp`: choosing a system's emulator enables it (4.20) |
| OA-55 Q22: PortMaster has no home on Linux | MED | Linux | `linux/src/thimsy-session` shows the card's `ROMs/ports/` at `/storage/ports`, and moves the ports of an older `Thimsy/PortMaster.img` there; Linux's Ports system lists its scripts (4.20, plan §8.3) |
| OA-54: per-emulator tables in code | MED | shared, Android-surface | `nano/NanoEmuDefs.cpp` (new, `user_emulators_plan.md` phase 1) loads the definitions; `NanoEmuSync`'s `items()`, `raDirKeys` and the Dolphin and hakuX link lists become the shipped definitions' data, with no change of behaviour (plan §2.8) |
| G7: BIOS on the card unusable on Linux | HIGH | Linux, via OA-4 | `NanoBiosWorker.cpp` slot-base check (557-575) and `NanoBiosUtil.cpp` `canonical` behind the platform; `NanoRaConfig.cpp` `retroarchConfigFile` gains Linux's system folder; copy rules for Flycast BIOS (4.16 `copies`) |
| G6, N5: `packageInstalled` fails open | HIGH | Linux, via OA-4 | `NanoMenuXmb.cpp` `NanoMenu::packageInstalled` (3357) to `Emulators::installed`, failing closed on Linux; emulator_config move and app-mirror sync report unsupported on Linux |
| G8, G9: paths Linux writes do not resolve on the Cube; the Cube id moves | HIGH | Android | Android reads `card.json` aliases (A4, A5); vold names volumes by serial (D20(c), OA-19) |
| G12: foreign-id writes land on ext4 | MED | shared and Linux | shared `makeDirs`/`sdMkdirs` refuse a foreign id (`Volumes::isForeignId`); thimsy-session keeps `/storage` from gaining unknown names |
| G14, OA-51: the theme is local properties only; downloaded themes stay on the device | MED | shared, Android-surface | `NanoThemeCard` (new): `theme.json`, the device's own values, the lock, the ES-DE mirror (4.1, 4.26); `NanoMenuEsdeMenu.cpp` `esdeMenuApplyOption` and `NanoMenuPS3Menu.cpp`'s bound rows through it; theme downloads to `<theme card>/ES-DE/themes` (plan §8.2) |
| G13: videos static on Linux | MED | Linux | the OA-24 media interface replacing `nano/compat/stubs/src/ndk_media.cpp` |
| G15: PPSSPP and ScummVM data not wired on Linux | MED | Linux | the saves: done, `CardFiles.cpp` before a package launch (4.15, 4.18, 4.19; CU-CARD-FILES). Open: the set's before and after syncs (4.24) |
| G16: kernel does not pin the FAT and NLS options | MED | Linux | `linux/tools/thimsy-import/kernel-critical.conf`: `CONFIG_EXFAT_DEFAULT_IOCHARSET="utf8"`, `CONFIG_VFAT_FS`, `CONFIG_NLS_UTF8`, `CONFIG_NLS_CODEPAGE_437` |
| G17: two-slot Linux prefers the boot card | MED | Linux | `nano/platform/linux/Volumes.cpp` `cardRoot` (103-116): OA-56's prompt and one storage device at a time (replacing OA-25's ask-and-remember), with the boot card always in use and never prompted (OA-58) and slot 2 the prompted device (OA-55 Q10, 4.24); a new drive that holds settings asked about while one is in use, and the list of drives attached at start (OA-60 Q33) |
| OA-48: user playlists only on the device | MED | shared, Android-surface | done: `Thimsy/playlists/*.m3u8` on the card (4.22; CU-CARD-FILES-18). Open: a folder on internal storage for a device with no card |
| OA-47: the scraper preferences are adopted from and written to `es_settings.xml` | LOW | shared, Android-surface | `NanoEsdeStore.cpp` `esdeStoreApplySettings` (1733-1757) and `esdeStoreSettingChanged` (1771) drop the 12 scraper keys (4.1; OA-55 Q14) |
| G24: names.json and index.json renamed without fsync | LOW | shared, Android-surface | `NanoMenuScraper.cpp` `saveRomNameOverrides`, `saveScrapeIndex`: the shared write helper (1.2) |
| N3: temp files left after a pull | LOW | shared | readers skip them (1.2); a stale one is removed after the final file parses |
| N4: Linux refuses a `0000-0000` serial | LOW | none | kept as the rule (1.1); the installer gives every card it formats a non-zero serial |
| G11: the move can stamp an internal ROMDirectory | LOW (Linux) | shared, Android-surface | `NanoSdMove.cpp` (470-475, 780) |
| G18: `<lastplayed>` is local time | LOW | none | ES-DE's format; kept |
| G19: starts with the card out stay on the device | LOW | none | Q6: no journal on the card |
| G20: duplicate PSP folder entries | LOW | shared | `NanoEsdeStore.cpp` gamelist edit (399-404) matches `<folder>` entries |
| G21: `custom_systems` holds Android commands | LOW | none | harmless; readers ignore commands (4.6) |
| G22: Android-only files | LOW | rule | 4.15 and section 7; a Linux build of such an emulator shares its storage through its definition (4.27) |
| G23: fsck before mounting | LOW | done in design | OA-13: only when the filesystem is dirty |

The order of the work is plan §8.6's phases. Phase 2 (per-device picks, reworking W8) lands on `linux-next` before it merges into `linux`.

## 10. Choices this document made (proposed) and questions for the owner

Proposed in wave 7 (W7-INTEROP), and where each stands now:

- **W7-INTEROP-1:** this file lives at the repository root, as the plans list it. Holds.
- **W7-INTEROP-2:** Linux's per-game choices in `systems.linux.json` `games`. **Replaced**, first by OA-38, then by OA-46: picks are per device, in `devices/<id>/picks.json` (4.25); `systems.linux.json` is retired (4.9).
- **W7-INTEROP-3:** Linux never writes, changes or deletes `<altemulator>` or `<alternativeEmulator>`. **Replaced** by OA-38, then by OA-46. Its effect returns for both builds, for a new reason: labels are no longer picks, so no build writes them after migration (OA-55 Q5).
- **W7-INTEROP-4:** Linux does not write `systems.json` until its writer keeps the launch fields verbatim. Met: the shared writer keeps them, on both platforms (4.8).
- **W7-INTEROP-5:** `format.json` stays at major 1 until the floor. Holds as "stays at major 1": the per-device files are additive, and with no floor (OA-64 A30) nothing waits for it.
- **W7-INTEROP-6:** `card.json` aliases are objects, and a writer's `contract` field marks the floor. Holds.
- **W7-INTEROP-7:** in compatibility mode, Linux's scrape index stays internal. *Replaced by OA-64 A30:* no compatibility mode; Linux writes its scrape data into `names.json` and `index.json` normally (4.11).
- **W7-INTEROP-8:** `card.json` is not written to a card that holds only `ES-DE/`. Holds.
- **W7-INTEROP-9:** `ThemeAspectRatio` is never written. Holds: OA-51 keeps aspect ratio local (coordinator, for owner audit).
- **W7-INTEROP-10:** Linux screenshots stay internal. Replaced by CU-CARD-FILES-11 and -17: RetroArch's go beside the game, the Screenshot tile's to `Pictures/Screenshots` on the card.
- **W7-INTEROP-11:** PPSSPP's Linux override layer at `ppsspp/linux/PSP/SYSTEM/`. **Withdrawn** (OA-46; never built).
- **W7-INTEROP-12:** a new shared `scummvm/scummvm.ini`. **Withdrawn**: OA-39 confirmed it, and OA-46 replaces OA-39 (never built).
- **W7-INTEROP-13:** playlists in `Thimsy/playlists/`. **Confirmed** by OA-40 and OA-48.
- **W7-INTEROP-14:** form (d) is written `/storage/%CARDID%/<rel>`; `%CARDID%/<rel>` is also read. Holds.
- **W7-INTEROP-15:** OA-21's `linux/saves/<system>/` replaces `sort_savefiles_enable`. **Replaced**, first by OA-53's save-family and per-core folders, then by OA-55: saves stay beside the ROM and states where RetroArch stores them, on both platforms; there is no `linux/` folder and no per-family or per-core folder (4.17).
- **W7-INTEROP-16:** schemas of Thimsy-new files are strict; schemas of Android files in the field allow unknown fields. Holds, with `picks.json` entries and `theme.json`'s keys kept open.

Wave 7's owner questions, all answered:

1. Should a choice made on Linux change Android's? OA-38 said yes; OA-46 replaces it: picks are per device, so no device's pick changes another's.
2. Linux's per-game choices in `systems.linux.json` or in `emulators.json`? Neither: in the device's set (OA-46).
3. ScummVM's shared settings? None: settings are per device (OA-46).
4. Where user music playlists live? `Thimsy/playlists/` (OA-40, OA-48).

Owner questions since, all answered:

- `per_device_config_plan.md` §9, questions 1 to 29: answered by OA-55 (2026-11-28); this document follows them.

Open now:

- How a custom emulator's settings are handled between devices when one of them does not have that emulator installed (OA-55 Q21's to-do, `TODO.md`).
- The choices the coordinator made under OA-55, for owner audit: the cross-platform rule of the copy action (Q7, 4.24), PortMaster in an ext4 image file with a plain folder as the fallback (Q22, 4.20), the copy from a folder the user chose inside an emulator (4.15; *replaced by OA-64 A9:* no copy), a trailing `.` in a serial written as `_` (4.24), and interop Q12's compatibility floor kept for `names.json`, `index.json` and the labels (1.4; *dropped by OA-64 A30*). The fallback's merge-back and the clash copies are moot under OA-56.
- The choices the coordinator made under OA-56, for owner audit: "Yes" on a card with no set for this device copies the local set first (4.24); RetroArch's migration copies settings files only, into this device's set on that card, never into the device's own files (4.17, plan §6.1); the migration's playlists go to the device's own folder (4.22; *replaced by OA-64 A29:* to the card); a run cut short is finished into its card set before the prompt, the one recorded exception to OA-56's "only after Yes" (4.24; kept by OA-60 Q34; *dropped by OA-64 A2*); per-device picks on the card are phase 3 work (4.25). The coordinator's note that a system only on the device is never written into the card's systems list is replaced by OA-60's systems rules (4.8).
- Decided since by OA-58: no prompt for the Linux boot card, which is the device's primary storage and always in use (plan §9 question 31).
- Decided since by OA-64 (2026-11-30, `docs/linux/DECISIONS.md`): the storage device last used is remembered (A2; 1.1, 4.24); no hold or retry for a change a card cannot take (A3; 4.24); a switch during a game is not deferred (A4); nothing copies a folder the user chose (A9; 4.15); no held-switch notice, pending-switch drop or play-journal flush at a switch (A12; 4.2); migrated playlists go to the card (A29; 4.22); no compatibility floor (A30; 1.4, 4.11); a clone is the same card (A54; 1.1). The coordinator's choices under OA-64, for owner audit: "No" is not remembered, and with the remembered device in at start the others are not asked about (plan §4.1); of two clones, the one attached first, or at start the lower slot (1.1); a device not set up for external storage writes its migrated playlists to its own folder (4.22).
- Decided since by OA-60 (plan §9, questions 30 and 32 to 34): changes to a game or system only on the device stay on the device (4.2, 4.25); a device not set up for external storage uses only a card's games (4.24, 4.26); a new storage device that holds settings is asked about even while one is in use, and several at start are listed (1.1); a change a card cannot take is lost, so the waiting changes, their `held/` folder, the Discard action and the play lines with no expiry are withdrawn (4.2, 4.24). The coordinator's choices under OA-60, for owner audit: a play line keeps today's 30-day expiry (4.2); a drive with no settings is not asked about while another is in use (plan §4.4); a switch to another card waits while an emulator runs, after the old card has taken the live files' changes (1.1, 4.24; *dropped by OA-64 A4*); changes kept in the live files while a card in use cannot be written or is inside the grace, taken in if it takes writes again or returns (4.24; *dropped by OA-64 A3*); ES-DE's store mode working as today on a device not set up for external storage (4.24).
- Proposed with OA-56, open: the offer after Linux's move back (4.24).

Settled since the last revision:

- **Which core decides a shared save** (4.17): none. The save beside the ROM is every core's (OA-55, plan §2.7).
- **The schema name for a set's `device.json`**: `linux/schema/emu-set.schema.json`, which the plan now uses too.
