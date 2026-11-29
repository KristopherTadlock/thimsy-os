# Per-device config plan: emulator sets per device, the theme on the card

Status: draft for review (2026-11-27), revised for OA-52 to OA-54 and after five rounds of review, then revised to OA-55 (2026-11-28), the owner's answers to section 9. Nothing here is built or run. It designs the owner's rethink of config portability (`docs/linux/DECISIONS.md` OA-46 to OA-55) for both builds. OA-55 removes most of what the reviews added: saves stay beside the ROM and states where RetroArch puts them, with no redirection (§2.7), and RetroArch's live config on Android moves to device storage, so the card slot and the per-launch copy go (§5.6). It also settles Linux's cards (§4.8), per-device enabling of systems (§2.6), the internal fallback (§2.7) and PortMaster on the card (§2.5); section 9 lists every answer. Revised again to OA-56 (2026-11-29), the storage-attach model: Nano asks "Use the files on this storage device?" at each attachment, a card never changes the device's own set or storage, the device and one storage device show as one merged view, and changes made while a card is in use go to the card only. That replaces the switch, the mirror and the three-way sync (§4, §5), the internal fallback and its merge-back (§2.7) and the clash copies in `conflicts/` (§2.7, §5.1). Line numbers are at `linux` 9cdec1c. Facts not checked on a device or in a tool's source are marked **(verify)**; estimates are marked *(guess)*.

## Requirement (owner, 2026-11-27)

- **OA-46:** emulator settings (RetroArch, PPSSPP, ScummVM and the rest of `emulator_config/`) and the launch configuration (which emulator, core or app launches each platform/system and each game, including the launch fields `systems.json` holds for each platform) are per device. One card holds several devices' sets side by side. Thimsy uses the card's set for this device, else the device's local set. A per-device "SD card settings" switch: turning it on copies the local set to the card; when it is on and the card has no set for this device, the local set is copied to the card. The device always keeps a local mirror; with the switch on, the card's set wins and refreshes the mirror, and device changes go to both. A set is keyed by the unit's chip serial and the platform (coordinator, for audit). *(Superseded in part by OA-56: the local set is the device's own and is never refreshed from the card; changes made while a card is in use go to the card set only; the switch becomes the external-storage setting and the prompt, §4. The per-device sets on the card stay.)*
- **OA-47:** Thimsy's own settings are local only. No `settings.ini`. `prefs.json` stays as the inventory. OA-35's seeding stays.
- **OA-48:** music playlists on the card (`Thimsy/playlists/<name>.m3u8`), no device mirror, card wins. `nano_music.json` becomes a scan cache.
- **OA-49:** box art, media, gamelists and collections on the card only, no mirror.
- **OA-50:** replaced by OA-55 Q22: PortMaster is on the card with the ROMs, portable between Linux devices (§2.5).
- **OA-51:** the theme switches (XMB, ES-DE, Minima and the like, with their style switches) and each theme's settings are on the card, shared by every device, card first; the local value is used with no card. Aspect ratio stays local (coordinator). Where on the card it lives is settled here (§2.4).
- **OA-52:** emulated system storage (Vita3K's `ux0`, Eden's NAND and SD, Dolphin's Wii NAND, Azahar's NAND and SD, PPSSPP's memory stick, PS2 memory cards) is shared on the card, the same for every device, with no device mirror. OA-56 adds that the device keeps its own separate copy, used when no card is in use, and the two are never merged (§2.7). The emulator's settings stay per device. Where settings and storage share a folder, Thimsy keeps the settings per device and points the emulator at the shared storage (§2.7).
- **OA-53:** in-game saves, save states and BIOS files are on the card, shared by every device, with no device mirror. OA-55 replaces its coordinator note and OA-21's same-core rule: RetroArch's saves stay beside the ROM, one save for every core and device, and states stay where RetroArch puts them; Thimsy redirects neither (§2.7).
- **OA-54:** everything an emulator integration needs (the per-device set, the shared storage, the hotkeys, the controller map, the launch configuration, card or local storage) comes from emulator definition files, `user_emulators_plan.md`'s definition extended, on both builds. The shipped emulators use the same files. Not implemented now, and nothing built now may hard-code what a definition says (§2.8).
- **OA-55:** the owner's answers to section 9 (2026-11-28). Section 9 gives each in one line; the sections below follow them.
- **OA-56:** using a storage device (2026-11-29). When Thimsy is set up for external storage and a storage device is attached, Nano asks "Use the files on this storage device?", once per attachment and again after a reboot with it attached; the answer is not remembered. No: the card's settings and game lists are ignored. Yes: they are used. The device's own settings and media are never changed by a card. Thimsy shows the device plus one storage device at a time: game lists merged, settings that conflict taken from the card. Changes made while a card is in use go to the card only. Emulated system storage is separate per location. No clash copies. A Linux boot card in an Android device may also be its emulator-files card. It replaces OA-25's remembered choice, OA-46's mirror refresh and OA-55 Q20's merge-back (§4, §5, §2.7).

## Conventions

- **Set:** one device's emulator settings files and its launch configuration (picks).
- **Card set:** this device's set on the card, `emulator_config/devices/<id>/`.
- **Local set:** this device's own set on its own storage (OA-46 called it the mirror). No card ever writes it (OA-56).
- **Storage device in use:** the card or drive whose files Nano uses after "Yes" at the prompt (§4.1). There is at most one at a time (OA-56). **Set in use:** this device's card set while a card is in use, else the local set.
- **Live file:** the file an emulator actually reads (an Android app's private folder, a folder on the card the emulator was pointed at, or Linux's `/storage/.config/<emu>`).
- **Shared storage:** an emulator's files that are the same for every device: emulated system drives (OA-52), in-game saves, save states and BIOS (OA-53). One copy on the card for every device, never in a set, never mirrored. The device keeps its own separate copy, used when no card is in use (OA-56, §2.7).
- **Definition:** an emulator definition file (`user_emulators_plan.md` §1 and §1a). It says which of an emulator's files are settings, which are shared storage and which are left out, and how the emulator is launched and pointed at its files (§2.8).
- **Library card:** the storage device in use when it holds `ES-DE/`. The emulator sets use the same storage device: OA-56 shows the device plus one storage device, so OA-25's remembered choice between two cards and `usb_storage_plan.md`'s separate ES-DE and Emulator Settings drives give way to one storage device in use (§4.4). On Linux it is the boot card's exFAT game partition unless the user set up the card in slot 2 (§4.8).
- **Theme card:** the card that holds `Thimsy/theme.json` (OA-51): the storage device in use (OA-56). With no storage device in use there is no theme card, and the device's own theme is shown (§4.7). Store mode is opt-in on Android (it is off while `persist.gammaos.nano.esde.dir` is empty, `esdeStoreMode`, `NanoEsdeStore.cpp` 128-132, and the default store is internal, `/storage/emulated/0/ES-DE`, line 59), so a card in use with no store on it still has a theme. On Linux it is the library card (§4.8).
- **Parked set:** a local set that belongs to another id, kept beside the live one (§5.4).
- **AS** / **LO** / **AOSP**: a step that changes Android-compiled code (an `android-surface:` commit, cherry-picked after the AOSP build), one that touches only Linux, tools or docs, or one that changes the framework patch (`patches/thimsy/0001-thimsy.patch`), built at an AOSP build.

## Where things stand

### Android (shipped)

- **Emulator folders on the card.** Move Emulator Files to microSD (`NanoSdMove.cpp` `emuMoveStart`, 1076) points each emulator's whole folder at `<card>/emulator_config/<emu>`: settings, saves and states together. RetroArch's folder is `persist.gammaos.retroarch.dir`, and its `retroarch.cfg` and `config/` (core options, overrides, remaps) live there (`NanoRaConfig.h` `raDirKeys`; launch config `raLaunchConfig`, mirrored by the framework's `NanoRetroArchConfig.java`). PPSSPP's memory stick holds `PSP/SYSTEM/*.ini`; Flycast's `emu.cfg`, DraStic's and drastic-nano's configs are in their folders too. `persist.gammaos.nano.emu_sd` says the files are on the card.
- **App-private settings mirrored.** `NanoEmuSync` keeps 18 items (Android preferences, ScummVM's `scummvm.ini`, Vita3K's `config.yml`, RetroArch autoconfig and the rest, `NanoEmuSync.cpp` `items`) in step with `<card>/emulator_config/<emu>/app/`, three ways per file with a base in `/data/system/nano_emu_sync.txt`; on a clash the card wins (`decide`). It runs at card adoption, every 10 s at the home screen and just before an emulator starts (`emuSettingsSyncLaunch`). A card new to the device with emulator files asks "Use the Card's / Keep This Device's" (`emuSdForeignDialog`).
- **So every Android device using a card shares one set today.** That is what OA-46 replaces.
- **Picks.** Per system: the launch fields of `/data/system/nano_systems.json`, and in store mode `ES-DE/nano/systems.json` on the card, whose copy wins (`esdeStoreAdoptSystems`, `NanoMenuXmb.cpp` 1123), plus ES-DE's `<alternativeEmulator>` (written by `esdeStoreSaveSystemEmus`, adopted by `esdeStoreApplySystemEmus`, `NanoMenuPS3EmuCatalog.cpp` 833-913). Per game: `/data/system/nano_game_emulators.json` outside store mode; in store mode `<altemulator>` or `ES-DE/nano/emulators.json` (`setGameEmulator`, 708; `esdeStoreSaveGameEmu`, `NanoEsdeStore.cpp` 1522).
- **Theme.** Local properties only (`persist.gammaos.nano.ndstheme`, `.esde.*`, `.ps3xmb.*` and the rest), read at start (`NanoMenu.cpp` 1535-1600) and by the theme engine (`NanoThemeEngine.cpp` 504-508). The ES-DE rows write through `esdeMenuApplyOption` (`NanoMenuEsdeMenu.cpp` 246); the XMB rows through the binding table (`NanoMenuPS3Menu.cpp` 9869 and the write at 12657-12667) and `applyThemeSetting` (12169). Defaults come from `mods/nano-theme.props` (OA-1, OA-35). Downloaded themes go to `/data/system/nano_esde_themes` (gap G14).
- **Thimsy settings read from the card.** In store mode, 12 scraper preferences (`persist.gammaos.scraper.*`, `kEsdeSettingProps`, `NanoEsdeStore.cpp` 1703-1723) are copied from the card's `es_settings.xml` into local properties (`esdeStoreApplySettings`, 1733-1757) and written back on a change (`esdeStoreSettingChanged`, 1771, called from `NanoMenuPS3Menu.cpp` 12667). `systems.json`'s shared fields are adopted from the card too (`esdeStoreAdoptSystems`). §2.6 decides both.

### Linux

- **Live config is on the system card's ext4** (`/storage/.config/retroarch/retroarch.cfg`, `Launcher.h` 81). RetroArch gets the card's shared folders through a per-launch append config (`LIBRARY-FORMAT.md` 4.17, drafted under OA-21; §2.7 keeps only its fixed folder keys). The PPSSPP and ScummVM merge layers (W7-INTEROP-11, -12) are designed, not built.
- **Wave 8 (`step/w8-emu`, merged into `linux-next`, uncompiled)** built OA-38: `nanoplat::Emulators` (`coreInstalled`, `appInstalled`, `imageDefaults`, 4c800fc); the image's defaults seeded once into `nano_emu_defaults.json` (ebc12c7); a launch whose pick cannot run starts with the image default, then the system's own emulator, then a custom system's first catalog emulator, for that launch only and never recorded (7712435, 9db53ae, 4aad6c0); a label for an emulator that cannot run kept as the pick (`esdeStoreLoadGameEmus`); the systems heal skipped in store mode (W8-EMU-20); `systems.linux.json` retired; `LIBRARY-FORMAT.md` rewritten for shared picks (f933326, 350fcb8, f303d13).
- **Single-card devices:** `/storage` is on the same physical card as the games partition, so the local set and Thimsy's local settings move with the card when it moves to another unit. §1 and §5.4 deal with that.

## 1. Device identity

**The id is the platform plus the unit's raw chip serial**, written `<platform>-<serial>` (OA-55 Q8): `android-0a1b2c3d4e5f` *(example)*, `linux-9c1d0e7a42b35f86`.

- **Serial form:** as read, lower-cased, with each character outside `[a-z0-9._-]` written as `_`, and a trailing `.` written as `_` too (FAT and exFAT drop trailing dots, `LIBRARY-FORMAT.md` 1.1, so the folder would not equal the id), at most 64 characters *(proposed)*, so the id is a valid folder name on exFAT and FAT32, which ignore case. The raw serial is on the card, readable by anyone the card is lent to; OA-55 Q8 accepts that.
- **Platform:** `android` or `linux`. A dual-boot ARC-D therefore has two sets on one card, as OA-46 decided. The two sides' serial strings may differ (different loaders write them); nothing depends on them matching.
- **Label:** `device.json` beside the set (§2.2) holds the model's descriptor id and display name (`multi_device_plan.md` decision 19, the same on both builds), where the id came from, and dates. Menus show both, the model name and the id ("Anbernic RG ARC-D, linux-9c1d0e7a42b35f86"). The user's own device name is not written (it stays on the device).

**How each platform reads the serial** (behind `nanoplat::DeviceIdentity::unitSerial()`, first good answer wins):

| Platform | Order | Notes |
|---|---|---|
| Android | `ro.serialno` (`ro.boot.serialno`, from the loader's `androidboot.serialno`); then `/sys/devices/soc0/serial_number` (Qualcomm); then a `Serial` line in `/proc/cpuinfo`; then the eMMC CID (`/sys/block/mmcblk0/device/cid`) | Unisoc loaders take the serial from the factory data; Rockchip's take vendor storage, else derive one from the chip id **(verify on the Cube and the ARC-D)**. The CID is the storage chip's, unique per unit, used only when no SoC serial is usable. |
| Linux, RK3566 and other Rockchip | the chip id from nvmem, read by thimsy-session as root and published as `/run/thimsy/unit-serial` (`rockchip-otp0` on RK3566/RK3568, `rockchip-efuse0` on RK3326, offsets per SoC **(verify)**); then `/proc/device-tree/serial-number` (U-Boot's `serial#`, NUL-terminated); then a `Serial` line in `/proc/cpuinfo` | The chip id comes first because it cannot move. U-Boot sets `serial#` only when the variable is empty, so if its environment is ever saved to the system card (env in MMC), `serial#` would follow the card to another unit **(verify per device where U-Boot keeps its environment)**. arm64 mainline kernels print no `Serial` line, so the last step only helps 32-bit kernels. |
| Linux, later families | that family's nvmem through thimsy-session first; then the device-tree node (Allwinner U-Boot sets `serial#` from the SID **(verify)**) | added with each family |

**A serial is refused** when it is empty, shorter than 6 characters, `unknown`, all one repeated character, or on a short list of factory placeholders (`0123456789ABCDEF`, `0000000000000000`, `1234567890`). The list is data, with a test.

**Waiting for the serial (Linux).** thimsy-session always writes `/run/thimsy/unit-serial`, empty when it found no chip id, so the file's presence means the answer is in. Nano waits for it (up to 15 s *(guess)* after start). Until then the id is pending: no set is synced, nothing is written to the card, and launches use the live files as they are. A random id is made only when every source of the platform has answered and none is usable, never because a source is not ready yet.

**Two units with the same serial.** A model whose units share one serial (a factory string, or a vendor-storage value cloned across units) would give one id to two units. To catch it, `device.json` records `fp`: FNV-1a 64 (the hash Nano uses for card files, `esdeTextHash`) of a second hardware value from a different source than the serial: on Android the eMMC CID, or the Wi-Fi MAC when the CID was the serial; on Linux the Wi-Fi MAC, or the nvmem chip id when the serial came from elsewhere. Never anything stored on the system card **(verify on the Cube and the ARC-D which values each exposes, and that the MAC read is the factory one, not a randomised one)**. When the card holds a set for this id whose `fp` differs from this unit's, the two units collide: this unit takes the id `<platform>-<serial>-` plus the first 8 hex digits of its `fp`, with `"source": "serial+fp"`, and offers §4.5's copy. The choice is kept in a local list, fingerprint hash to id (§3), so the id stays the same with the card out. With no readable fingerprint there is no check; Settings > About shows the id, so a clash can still be seen.

**With no usable serial**, the id is `<platform>-random-` plus 16 random hex digits, made once and kept locally (Android `/data/system/nano_device_id`, Linux `/storage/.config/thimsy/device-id`), with `"source": "random"` in `device.json`. Limits: a wiped Android device gets a new id (its old set stays on the card; §4.5 lets the user copy it); a Linux card with a random id that moves to another unit with no serial carries the id with it.

**The serial wins every start.** The id is recomputed from the serial at each start and the cached file is used only when no serial is readable. Reason: on single-card Linux, `/storage` moves with the card, so a cached id would follow the card to another unit and that unit would use the first unit's set. The fingerprint list is the only exception, and it is keyed by the fingerprint, so it never applies on another unit.

## 2. Card layout

### 2.1 Tree

```
<card>/
  ES-DE/                                   shared, card only (OA-49): ES-DE's own formats
    settings/es_settings.xml               ES-DE's keys; Nano also mirrors 4 theme keys (2.4)
    gamelists/  collections/  downloaded_media/  themes/  custom_systems/
    nano/systems.json                      shared system list; launch fields per device, kept as read (2.3, 2.6)
    nano/emulators.json                    legacy, read once at migration, never written again
    nano/names.json  index.json  format.json
  ROMs/<system>/                           games, with RetroArch's in-game saves beside them (2.7)
  bios/                                    BIOS drop folder
  emulator_config/
    card.json                              identity hints, aliases (unchanged)
    devices/<id>/                          one device's set (2.2)
      device.json                          label; written last, so it marks a complete set
      picks.json                           system and game picks
      <emu>/<rel>                          settings files, at the path they have in the emulator's folder
      <emu>/app/<rel>                      Android app-private settings (was the shared `<emu>/app/<rel>`)
      emulators/<def id>.json              this device's user emulator definitions (2.8)
      .previous/                           the card set as it was before the last replace (4.5)
    retroarch/system/  cheats/             shared BIOS and cheats, as today
    retroarch/saves/  states/              used only when RetroArch's own settings send files there (2.7)
    retroarch/retroarch.cfg  config/       shipped builds' live RetroArch settings: read once at migration (5.6, 6.1)
    <emu>/...                              shared storage (2.7): emulated drives, saves, states, BIOS;
                                           for some Android emulators also the settings files they read (5.6)
    <emu>/app/                             legacy shared mirror: read once at migration (6)
  Thimsy/
    theme.json                             the theme, shared; on the theme card (2.4)
    playlists/<name>.m3u8                  music playlists (OA-48); on the library's volume (2.5)
    emulators/*.json                       user emulator definitions to import (unchanged)
    PortMaster.img                         Linux only: PortMaster, its runtimes, the ports and their list (2.5)
```

Nothing that exists moves or is deleted. New: `emulator_config/devices/`, `Thimsy/theme.json`, `Thimsy/PortMaster.img`. The `emulator_config/conflicts/` and `emulator_config/fallback/` folders an earlier revision added are withdrawn (OA-56: no clash copies, no fallback merge); no build wrote them. `systems.linux.json` stays retired (W8-EMU-1). The per-platform folders the contract drafted for Linux (`retroarch/linux/saves/`, `retroarch/linux/states/`, `<emu>/linux/`) are withdrawn (OA-53, OA-55); no Linux card has shipped, so no card has them.

### 2.2 A set

`device.json` (schema `linux/schema/emu-set.schema.json`, new, strict; not `device.schema.json`, which is the hardware `device.json` of `docs/linux/IMPLEMENTATION.md` E.7):

```json
{ "version": 1, "id": "linux-9c1d0e7a42b35f86", "platform": "linux",
  "model": "anbernic-rg-arc-d", "name": "Anbernic RG ARC-D", "source": "serial",
  "fp": "5e0a9c41d2b7f318", "thimsy": "0.2", "first": "2026-12-01", "last": "2026-12-03" }
```

The local set's `device.json` has the same form. Its `id` names the unit whose local set it is (§5.4), and it adds `live` (which set the live files hold now: `local`, or the card set in use, §5.1) and `migration` (§6.1). OA-55 Q6's `changed` flag is dropped with Q6's question (§4.2).

`picks.json` (schema `linux/schema/picks.schema.json`, new, strict at the top, open per entry):

```json
{ "version": 1,
  "systems": { "psx": { "launchType": "libretro-core", "coreSo": "pcsx_rearmed_libretro_android.so",
                        "key": "core:pcsx_rearmed" } },
  "games":   { "n64/Mario Kart 64 (USA).z64": { "label": "Mupen64Plus-Next", "am": "",
                                                  "key": "core:mupen64plus_next" } } }
```

- `systems` is keyed by `systems.json`'s `id`; the fields are the launch fields' own names (`launchType`, `coreSo`, `package`, `launchArgs`, `intentTemplate`), which both builds use (`NanoPlatform.h`'s `Emulators` names emulators the Android way on every platform). `games` is keyed by the game key, form (c) of `LIBRARY-FORMAT.md` 2.2, with `emulators.json`'s fields. `key` is the portable key, informative only.
- **Local game picks use the same key plus the card id:** `<card id>/<system>/<rel>`, for a game under a card's `ROMs/` (migration's keys, §6.1). The launch path converts the path apps open (`gameEmuKey`, `NanoMenuPS3EmuCatalog.cpp` 651-655) by stripping `/storage/<vol>/ROMs/`. `picks.json` keys a game on its own card by form (c), with no card id. With a card in use, a game's pick is the card set's entry, else a local entry with that card's id (the merged view, §5.1). Local entries and `picks.json` never update each other (OA-56), except the copy at "Yes" on a card with no set for this device (§4.2), which takes the local entries whose card id is that card, with the card id stripped. Games elsewhere (internal storage, outside `ROMs/`) keep their path. Where a pick made for such a game while a card is in use is kept is open (§9, question 30).
- **A system pick** is a system whose launch fields in `nano_systems.json` differ from its entry in `nano_emu_defaults.json` (W8). Only those are written to `picks.json`; a system with no entry uses the image default (§5.7).
- **Settings files per emulator** come from the emulator's definition (§2.8): its `files.settings` entries, one per file or folder, each with its base folder on each platform and its flags (`many`: not checked just before a launch; `skip`: subfolders left out). Nano holds no list of its own. §2.7 gives the first cut the shipped definitions carry.

  A set never holds shared storage (§2.7) or a definition's `files.exclude` entries. Caches, logs, shader caches and any file over 16 MiB are never in a set either; that is a rule of the set code, whatever a definition says.

  SeedlessDS's `files/SeedlessDS/user` item (`NanoEmuSync.cpp` 51) syncs the whole folder except `backup` and `savestates`, so it may hold in-game saves **(verify what it holds)**. Until checked, its definition keeps the folder out of the set and today's shared mirror stays; then its settings files go under `files.settings` and its saves under `files.shared` (OA-53).

### 2.3 Picks and ES-DE's files

- **Thimsy keeps picks only in its per-device sets.** From this change on, neither build writes ES-DE's `<altemulator>` or `<alternativeEmulator>` labels or `nano/emulators.json`, and neither adopts a label change afterwards. Existing labels are read once, at migration (§6), and then left as they are (OA-55 Q5).
- **What the standalone ES-DE app sees:** the labels it or a shipped Thimsy build wrote last, unchanged. Its picks are its own and do not change Thimsy's; Thimsy's picks do not reach it. Its files stay valid, since nothing removes or rewrites a label.
- **`nano/systems.json`** stays the shared system list (folders, names, order, extensions, scan sources). Its launch fields are per device (OA-46 names them): a device's own are in its set's `picks.json` and its local `nano_systems.json`. A writer keeps each existing system's launch fields on the card exactly as it read them, and writes this device's own only for a system it adds (the format requires launch fields, and shipped builds launch from them). A system that exists only on the device (in its local `nano_systems.json`, not in the card's list) is shown through the merged view and never written into the card's list (OA-56, decided by the coordinator, for owner audit; `step/w11-picks` wrote it with an empty core, to change). Reading it, Nano takes the shared fields and keeps this device's launch fields (§5.7). The card's launch fields then serve only shipped builds: new builds never launch from them (§5.7). Which fields are shared: §2.6.

### 2.4 The theme on the card (OA-51)

**Where:** both a Thimsy file and ES-DE's own keys.

- **`<theme card>/Thimsy/theme.json` is the truth.** It holds every theme key below, by the portable names `prefs.json`'s `ini` column already gives them, with values in the device store's own encoding (so no conversion):

  ```json
  { "version": 1,
    "theme": { "home.theme": "3", "esde_theme.set": "colorful-simplified-es-de",
               "esde_theme.color_scheme": "colorful-dark", "esde.settings_theme": "minima" } }
  ```

  Schema `linux/schema/theme.schema.json` (new). Unknown keys are kept. JSON, not INI: `settings.ini` and its dialect are dropped (OA-47), and Nano already reads and writes JSON (`NanoJson`) on both builds.
- **ES-DE's `es_settings.xml` gets four keys mirrored**, so the standalone ES-DE app shows the same theme: the set, `ThemeVariant`, `ThemeColorScheme`, `ThemeFontSize`. They go into the `es_settings.xml` of the store Nano uses, only when the chosen set exists in that store's `themes` (the rule `LIBRARY-FORMAT.md` 1.4 already has). This is a display copy for the ES-DE app under OA-51, not OA-32 Q4's portability write: `theme.json` is the truth. The bundled ES-DE app keeps its settings in `/sdcard/ES-DE` (`mods/37-esde.sh`), so the mirror reaches it only when that is the store **(verify which `es_settings.xml` the bundled ES-DE app reads)**. ES-DE 3.x names the set key `Theme`, older versions `ThemeSet`: the writer updates whichever the file has, and when it has neither, uses the name of the app version Thimsy bundles (`mods/37-esde.sh`, `VERSION="3.5.0"`) **(verify which name 3.5.0 writes)**. `ThemeAspectRatio` is never written (W7-INTEROP-9 stays). The other ES-DE keys Nano has counterparts for (`MenuColorScheme`, `MenuBlurBackground`, `ThemeTransitions`) are not mirrored in v1: their values differ from Nano's **(verify)**.
- **A theme edit made in the ES-DE app** is taken into `theme.json` at the next sweep only when all of these hold: `es_settings.xml` is newer than Nano's last mirror write; the ES-DE app is not running; one of the four keys differs from what Nano mirrored last and is not the value it mirrored before that; and the set exists on the card. Reason: ES-DE rewrites the whole file from memory whenever any of its settings is saved, so an app that read an older theme at start writes that theme back; without these checks Nano would take it and revert the theme on every device (OA-55 Q4).
- **The theme keys (31).** The rule: a key that chooses which interface Nano shows, or how it looks, and does not depend on the screen or the buttons.

  | Group | `theme.json` key (`prefs.json` `ini`) | Device-store key (`persist.gammaos.nano.`...) |
  |---|---|---|
  | Interface | `home.theme`, `home.xmb`, `home.carousel`, `home.minima` | `ndstheme`, `ps3xmb`, `xmb_mode`, `minima` |
  | Look | `home.font`, `home.wallpaper_effect`, `home.wallpaper_dim` | `font`, `wallpaper`, `wp.scrim` |
  | XMB style | `xmb.theme`, `xmb.color`, `xmb.color_custom`, `xmb.background`, `xmb.font`, `xmb.day_night`, `xmb.wave`, `xmb.wave_explicit` | `ps3xmb.theme`, `.color`, `.color_custom`, `.bg`, `.font`, `.daynight`, `.wave`, `.wave_explicit` |
  | DSi style | `dsi.dark`, `dsi.effect`, `dsi.tile_icon`, `dsi.rom_title` | `nds.dark`, `nds.effect`, `nds.tileicon`, `nds.romtitle` |
  | Minima style | `minima.background`, `minima.long_names` | `minima.bg`, `minima.namescroll` |
  | ES-DE theme | `esde_theme.set`, `esde_theme.variant`, `esde_theme.color_scheme`, `esde_theme.font_size` | `esde.themeset`, `.variant`, `.colorscheme`, `.fontsize` |
  | ES-DE home | `esde.settings_theme`, `esde.menu_color_scheme`, `esde.menu_blur`, `esde.transition`, `esde.clock`, `esde.variant_triggers` | `esde.settingstheme`, `.menucolorscheme`, `.menublur`, `.transition`, `.clock`, `.variant_triggers` |

- **Kept local:** the aspect ratio (`esde.aspectratio`) and the other screen-dependent keys (`ndstheme.stack`, `ndstheme.gap`, `ps3xmb.uiscale`, `fontscale`, `ps3xmb.halfres.*`); the two-screen keys (`ps3xmb.bottomclock`, `.bottomclock.fps`, `.controlcenter`); sounds (`nav_sounds`, `boot_sound`, `nds.ambiance`, `esde.videoaudio`); `battpct`, `boot_to`, `esde.themes_url`. Sounds stay local, `nav_sounds` included, although `nano-theme.props` sets it with the theme (OA-55 Q3).
- **Wallpaper images (OA-55 Q3).** A custom wallpaper image stored on the library card travels with the card's theme: its key (`home.wallpaper_xmb_top`, `home.wallpaper_xmb_bottom`, `home.wallpaper_dsi_top`, `home.wallpaper_dsi_bottom`; device-store `wp.xmb.top` and the rest) goes into `theme.json` as a path relative to the card's root, and each device reads it against its own mount of the card. An image anywhere else (internal storage, another card) stays local: its key is not written to `theme.json`, and the device's own value is used.
- `prefs.json` gains a `card` field, `"theme"` on these 31 rows, and on the four wallpaper rows with the code that writes them as card paths; `test_prefs.py` checks the list against the code's table.

### 2.5 What else is shared, and how

| Data | Where | Rule |
|---|---|---|
| Theme | `Thimsy/theme.json` on the theme card, mirror in `es_settings.xml` | the card's while its card is in use; the device's own otherwise, never changed by the card (§4.7, OA-56) |
| Playlists | `Thimsy/playlists/*.m3u8` on the library's volume: the library card while it is in use, and the device's own on internal storage (Android `/storage/emulated/0`; on Linux the boot card's when slot 2 is in use) | no mirror; while a card is in use both lists show, the card's winning a name both hold, and new or changed playlists go to the card (OA-48, OA-56, `LIBRARY-FORMAT.md` 4.22) |
| Gamelists, collections, media, downloaded themes | `ES-DE/` on the card, and the device's own store | no mirror (OA-49); while a card is in use the device's and the card's are one merged view (the games from both; the card's entry wins where both list a game), changes go to the card, and the device's own are never changed by a card (OA-56); downloads go to `<theme card>/ES-DE/themes` and existing ones are copied there at migration (G14, §6.1 step 8), so a theme choice finds its set on any device |
| `systems.json`'s shared fields | `ES-DE/nano/systems.json` | library data, card wins, as today; its launch fields are per device (OA-46, §2.6); a system only on the device is shown, never written to the card's list (OA-56, §2.3) |
| PortMaster (Linux) | `Thimsy/PortMaster.img` on the partition that holds the ROMs: an ext4 image file that thimsy-session loop-mounts at `/storage/ports`, so ports that use symlinks work; a plain folder (`Thimsy/PortMaster/`, *name proposed*) when the image cannot be made or mounted. The image is made at PortMaster's first install (4 GiB *(guess)*, grown with `resize2fs` while unmounted when nearly full) and needs an exFAT card | portable between Linux devices; card only: removing the card removes the ports and their list; with two cards that both have PortMaster, the emulator-files card's is used, which is the storage device in use (OA-56); Android leaves it alone and keeps the Ports system disabled (OA-55 Q22) |
| Scraper preferences | local properties | local only (OA-47, §2.6) |
| Emulated system storage | the emulator's card folder; the device's own copy on device storage (§2.7) | shared on the card, no mirror (OA-52); the card's copy while it is in use, else the device's own, never merged (OA-56) |
| BIOS | `bios/`, `retroarch/system/`, each emulator's BIOS folder | shared on the card, no mirror (OA-53, §2.7); the device's own folders while no card is in use (OA-56) |
| RetroArch in-game saves | beside the ROM, in `ROMs/<system>/` | one save for every core and device, as today (OA-55, §2.7) |
| Save states, standalone emulators' saves | where the emulator puts them: RetroArch's as its own settings say (beside the ROM as shipped), each standalone emulator's under the shared root in use | shared, not redirected (OA-53, OA-55, §2.7); separate per location (OA-56) |

### 2.6 Thimsy data the card holds today

OA-47 makes Thimsy's settings local. Two existing paths take Thimsy data from the card; each is decided here.

- **The 12 scraper preferences** (`kEsdeSettingProps`): they choose how Nano's scraper works, so they are Thimsy settings and local. Decided (OA-55 Q14): `esdeStoreApplySettings` stops copying them from `es_settings.xml`, and `esdeStoreSettingChanged` stops writing them, so the card keeps whatever the ES-DE app wrote last. Its `ROMDirectory` fill-in stays (that is ES-DE's own data). `LIBRARY-FORMAT.md`'s list of them (157) goes.
- **`systems.json`'s fields, checked against OA-46.** OA-46 makes the launch fields per device: `launchType`, `coreSo`, `package`, `launchArgs`, `intentTemplate`. They are the set's system picks (`picks.json` `systems`, §2.2) and the device's local `nano_systems.json`; the card's copies are kept as read (§2.3). The other fields (`enabled`, `order`, `displayName`, `shortname`, `romDir`, `scanSources`, `disabledDefaultFolders`, `extensions`, `icon`, `scraper.override`, `scraper.platform`) choose no emulator, so they do not conflict with OA-46. Decided (OA-55 Q15): they stay library data under OA-49, on the card only, card wins, adopted as today (`esdeStoreAdoptSystems`, `NanoMenuXmb.cpp` 1123). Reason: they describe this card's library (which folders hold which system, how the systems are named and sorted, the custom systems the card adds); they mean nothing without the card, and shipped builds already share them. Two edges:
  - **Custom systems:** the entry (folder, name, extensions, icon) is shared; its launch fields are per device. The device that adds one writes its own launch fields into the entry only because the format needs them. Every other device has no emulator set for it, so it is disabled there until the user chooses one (next point).
  - **A system with no emulator set on this device is disabled on this device by default** (OA-55 Q15): one with no system pick in this device's set and no image default, such as GameCube on a device too weak to ship Dolphin, or a custom system another device added. The user enables it by choosing an emulator as this device's default for that system, which writes the system pick. `enabled` on the card is not written for this: it stays the library's choice, and a system shows on a device only when both allow it.

### 2.7 Shared storage and settings, per emulator (OA-52, OA-53, OA-55)

Every file an emulator keeps is one of three kinds, and its definition says which (§2.8):

| Kind | Examples | Where | Rule |
|---|---|---|---|
| Per-device settings | graphics, controls, performance, folders, per-game settings | the live file, the local set, the card set (§2.2) | OA-46 |
| Shared storage | emulated drives (installed games, updates, DLC, firmware, system save areas), in-game saves, save states, memory cards, BIOS and keys | the emulator's card folder `emulator_config/<card folder>/`, `bios/`, `retroarch/system/`; the device's own copy under its internal root | one copy on the card for every device; never in a set; no device mirror (OA-52, OA-53); the device's own copy is separate (OA-56) |
| Left out | caches, shader caches, logs, crash dumps, temporary files | the emulator's local folders | never synced, never on the card |

**Separate per location (OA-56; replaces OA-55 Q20's internal fallback and its merge-back).** The local set holds settings only, and the device keeps no copy of the card's shared storage. It has its own shared storage instead. With a card in use the emulator uses the card's copy; otherwise (the card out, "No" at the prompt, or Thimsy not set up for external storage, §4.1) it uses the device's own. Data stays on the side it was written: nothing is copied or merged between the two, in either direction. So the *shared root* is the card folder `<card>/emulator_config/<card folder>/` while a card is in use, and the device's own root otherwise (below). A `folder` emulator (its whole folder on the card, the methods below) is pointed at its internal root when the card stops being in use (its folder setting or SAF grant, the way Move Emulator Files points it) and at the card folder again at the next "Yes"; §5.6 step 2 writes the set in use's settings files into whichever folder it reads. An emulator whose definition sets `storage.needs_card_to_start` does not start with no card in use, as shipped Android builds do today (`README.md` 586-587). On single-card Linux the boot card is always in use (§4.1). With Linux's emulator files on slot 2, the device's own root is the boot card's `emulator_config/<card folder>/`.

**The device's own root on Android** is the emulator's internal root, `files.roots.android.internal` (`user_emulators_plan.md` §1a): the folder Move Emulator Files moves into the card folder, for RetroArch `/storage/emulated/0/RetroArch` (`kRaDefSd`), for ScummVM `/data/data/org.scummvm.scummvm/files`, whose `saves/` is `kScummvmDefSaves`. With `emu_sd` off it is the only shared root, as today: the emulator files stay there until the user runs Move Emulator Files, and nothing is mirrored either way (OA-55 Q19). With no card in use:

- `config_key` and `append` values name the internal root: RetroArch's `system_directory` is `/storage/emulated/0/RetroArch/system`, and ScummVM's `savepath` stays `kScummvmDefSaves`, so its saves are found.
- A `config_key` whose live value names another folder (one the user chose) is left as it is; Move Emulator Files moves from that folder, as today (`NanoSdMove.cpp` 1231-1242).
- A `link` entry's local folder is a real folder, the device's own copy. While a card is in use that folder is renamed aside in the same place (`<name>.thimsy-own`, *name proposed*) and the link made in its place; when the card stops being in use the link is removed and the folder renamed back. It is a rename, so nothing is copied.
- No card is needed to start, and nothing waits for one.
- Shared storage reaches the card only through Move Emulator Files, the user's own action. It moves the whole root, so the paths under it do not change, and the next launch with the card in use points at the card.

**How an emulator is pointed at the shared storage.** The definition names a method for each shared entry (`point`, §2.8). The code implements the methods, never a per-emulator case:

| Method | Platforms | What it does | Shipped use |
|---|---|---|---|
| `folder` | Android | the emulator's whole folder is on the card (Move Emulator Files put it there), so its storage is already there; with no card in use it is pointed at its internal root; the settings files it reads in that folder are written from this device's set in use before each launch and taken back after it (§5.6) | PPSSPP's memory stick, Azahar's SAF folder, Flycast, DraStic: the folders Move Emulator Files already puts on the card, other than RetroArch's |
| `link` | both | the folder stays local, and each shared subfolder becomes a link to the shared root in use (on Android, with no card in use, the device's own real folder instead, above). Android: today's Dolphin and hakuX link lists (`NanoSdMove.cpp`; apps reach `Android/data` directly, `README.md` 575-579). Linux: a symbolic link on `/storage` (ext4) to the card's folder, which the exFAT card itself could not hold | Dolphin's `Wii/`, `GC/`, `StateSaves/` on Android; PPSSPP's shared subfolders on Linux |
| `config_key` | both | a key in a per-device settings file names the card folder. Nano writes it into the live file before each launch from where the shared root is now (§5.6 step 3), and the key keeps that path between launches (the internal root while `emu_sd` is off). So the emulator opened outside Nano (Vita3K, Eden or Azahar from the app drawer, to install firmware, games, updates or DLC in their own UI; ScummVM's own launcher) works on the same one copy, as it does after Move Emulator Files today. When the card stops being in use the live file is written from the local set (§5.1), whose key names the internal root again; only if the card is pulled while Nano is not running does the stored path still name the card, and the emulator opened outside Nano then finds the folder missing | Vita3K's `pref-path` in `config.yml` **(verify)**; Eden's and Azahar's `[Data%20Storage]` `nand_directory` and `sdmc_directory` **(verify on the Android builds)**; Dolphin's `NANDRootPath`, `MemcardAPath`, `MemcardBPath`, only as the alternative to its links once checked **(verify)**; a PS2 emulator's `[Folders]` keys **(verify)**; ScummVM's `savepath` |
| `append` | Linux | a per-launch append config written to `/run/thimsy/`; each of its keys in the live `--config` file is recorded before the run (its value, or that it is absent) and put back after it (§5.6 step 4) | RetroArch's folder keys (`system_directory`, `savefile_directory`, `savestate_directory`, `cheat_database_path`, `LIBRARY-FORMAT.md` 4.17), each naming the shared root's own folder, never a folder per game or core |
| `bind` | Linux | thimsy-session bind-mounts the card folder over the local one for the run, through the OA-30 request path | only an emulator that refuses a link **(verify per emulator)**; definitions of origin `system` or `index` only |

Where a definition could use more than one, the order is `config_key`, then `link`, then `bind` (OA-55 Q23). `append` counts as the emulator's own key: it is how RetroArch on Linux takes its folder keys. `LIBRARY-FORMAT.md` 4.18's bind mounts for PPSSPP become links unless PPSSPP refuses them **(verify)**.

**A real folder where a link belongs** while a card is in use (an app update made the folder again, the link was lost): what it holds was written on the device's side, so it joins the device's own copy, never the card's (OA-56: data stays on the side it was written). On Android, with no copy set aside yet, the folder is renamed aside as that copy; else its files are moved into the copy set aside, and a file both hold with different content stays in the folder, which is then kept as `<name>.thimsy-found` *(name proposed)*, and Settings says so once. On Linux its files are moved into the device's own root on the boot card the same way. Then the link is made under a temporary name and renamed into place. Nothing goes to the card and nothing is dropped.

**A folder the user chose inside an emulator** (decided by the coordinator, for owner audit; review finding 4; adjusted for OA-56): with a card in use, when a `config_key`'s live value names a folder other than the shared root and other than the value Nano last wrote there (ScummVM's `savepath`, Vita3K's `pref-path`, Eden's or Azahar's storage keys, set in the emulator's own settings), the files the card folder lacks are copied there from that folder before Nano points the key at the card. A file both hold stays as the card has it. The user's folder is left as it is, so nothing is lost and no clash copy is made. Settings says so once.

**No clash copies** (OA-56, replacing OA-55 Q11's copies and the coordinator's `conflicts/` rule for shared files): nothing on the device is ever overwritten from a card, the two sides' shared storage are never merged, and the one copy above leaves its source as it is. So there is no `emulator_config/conflicts/` folder and no Kept copies list.

**The first cut the shipped definitions carry.** Paths are relative to the emulator's own folder; the card folder is `emulator_config/<card folder>/`. Rows marked Android have no Linux build today; when one is added, its definition gains Linux roots and a Linux method, and the table does not change.

| Emulator | Settings (per device) | Shared storage | Left out | Pointed by |
|---|---|---|---|---|
| RetroArch | `retroarch.cfg`; `config/` (core options, overrides, remaps); user-made `autoconfig/` profiles (Android only, as today); on Android all on device storage (§5.6) | `system/` (BIOS and each core's own system data, a core's NAND included), `cheats/`; `saves/` and `states/` for what RetroArch's own settings send there (in-game saves sit beside the ROM, below) | `.lpl` playlists (per platform, OA-23), thumbnails, shaders, overlays, caches, logs | Android `config_key` for its folder keys (`raDirKeys`, now data) in its live `retroarch.cfg`: those of shared storage name the shared root, those of settings and left-out folders RetroArch's folder on device storage (except a left-out folder that migration left on the card, §6.1 step 4); Linux `append` |
| PPSSPP | `PSP/SYSTEM/ppsspp.ini`, `controls.ini`, `<GAMEID>_ppsspp.ini`; Android `app/shared_prefs` | the memory stick's `PSP/SAVEDATA`, `PSP/PPSSPP_STATE`, `PSP/GAME`, `PSP/Cheats`, `PSP/TEXTURES`, `PSP/flash0/font` | `PSP/SYSTEM/CACHE`, shader caches **(verify names)** | Android `folder`; Linux `link` per subfolder (the settings sit inside the memory stick, so the stick cannot be pointed at the card whole) |
| ScummVM | `scummvm.ini` (Android `app/files/scummvm.ini`; Linux `/storage/.config/scummvm/scummvm.ini`) | `saves/` | logs | `config_key` (`savepath`) |
| Vita3K (Android) | `config.yml`; `app/shared_prefs` | `ux0/` (installed games, updates, DLC, saves); the firmware partitions `os0/`, `vs0/`, `sa0/`, `pd0/` | `cache/`, `shaderlog/`, logs **(verify names)** | `config_key` `pref-path` **(verify)**, else `link` |
| Eden (Android) | `config/config.ini` **(verify)** | `nand/` (firmware, installed updates and DLC, system saves), `sdmc/`, `keys/` (BIOS class), `load/` (mods) | `shader/`, `cache/`, `log/` | `link` **(verify)**; `config_key` where the build has the storage keys |
| Dolphin (Android) | `Config/*.ini`, `GameSettings/*.ini`; `app/shared_prefs` | `Wii/` (the NAND), `GC/` (memory cards, GCI folders), `StateSaves/`, `Load/` (texture packs) | `Cache/`, `Shaders/`, `Logs/`, `Dump/` | `link` (today's list); `config_key` (`NANDRootPath`, `MemcardAPath`, `MemcardBPath`) is the alternative to verify |
| Azahar (Android) | `config/config.ini` **(verify)** | `nand/`, `sdmc/` (installed titles), `sysdata/` (BIOS class), `states/`, `cheats/`, `load/` | `shaders/`, `log/` | `folder` (its SAF folder is on the card) |
| ARMSX2 (Android) | `inis/*.ini` **(verify)** | `memcards/`, `sstates/`, `bios/` | `cache/`, `logs/` | `config_key` or `link` **(verify)** |
| Flycast (Android) | `emu.cfg`, `mappings/` | `data/` (BIOS, VMUs, states) | shader caches | `folder` |
| DraStic, drastic-nano (Android) | `config/` files and `app/shared_prefs` **(list to check)** | `backup/` (saves), `savestates/`, `system/` (BIOS), `cheats/` | none known | `folder` |
| hakuX (Android) | its settings files **(list to check)** | the hard disk image and the EEPROM (an emulated drive), BIOS and flash files | caches | `link` (today's list) |
| M64Plus FZ, SeedlessDS, WatermelonDS (Android) | their settings files **(list to check per emulator)** | saves, states, BIOS | caches | as today |

**Saves and states (OA-55).** Thimsy redirects neither. Saves are taken to work across cores, which is true most of the time.

- **RetroArch in-game saves stay beside the ROM**, where shipped builds put them today (`savefiles_in_content_dir` `true` in the shipped `retroarch.cfg`, `nano/test/fixtures/retroarch/retroarch_shipped.cfg`). Every core and every device, on both platforms, uses that one save. The key is a setting like any other: a user who turns it off in this device's set saves into `retroarch/saves/` under the shared root, through RetroArch's own `savefile_directory` (one of its folder keys, above). Linux's image `retroarch.cfg` ships the same values as Android's **(verify when the Linux image's file is written)**.
- **Save states stay where RetroArch stores them today:** beside the ROM with the shipped `savestates_in_content_dir` `true`, else in `retroarch/states/` through `savestate_directory`. A state is offered to whatever core RetroArch runs. A state another core or another platform's build cannot read just fails to load. An auto state older than the save rolls the save back when it loads (the SRAM inside it is written at exit); that is RetroArch's own behaviour, and OA-55 accepts it.
- **Files a core keeps itself** in the save folder (`opera/per_game/`, `yabasanshiro/backup.bin`, `mame/`, `fbneo/`, Sega CD's `scd_U.brm`) land in that same folder, beside the ROM as shipped, shared by every device. MAME's `cfg/` (its own per-game input, DIP switch and counter settings) stays with the rest of `mame/`, shared: a path cannot be both a setting and shared storage (OA-55 Q24). Pad controls stay per device in RetroArch's remaps, which are in the set.
- **Nothing to take in.** Shipped builds' saves and states are already where new builds look, so there is no copy-in, no list of older saves and no sweep after a run. A core or game loaded from RetroArch's own menus during a Nano launch saves where RetroArch puts it, as today.
- **No per-core or per-platform folders.** `retroarch/linux/saves/`, `retroarch/linux/states/` and `<emu>/linux/` stay withdrawn. `LIBRARY-FORMAT.md` §10's "which Android core decides a shared save" is settled: none does.
- **Standalone emulators** keep saves and states in their own shared folders (PPSSPP's `SAVEDATA` and `PPSSPP_STATE`, Dolphin's `GC/` and `StateSaves/`). No other emulator writes there, so they stay apart by folder. The same emulator on both platforms (PPSSPP) shares one folder; `card.json`'s `emulators` versions (`LIBRARY-FORMAT.md` 4.16) warn when the other side's build was newer. `ppsspp/linux/PSP/PPSSPP_STATE/` is withdrawn.
- **BIOS** is one copy: `bios/` (the drop folder), `retroarch/system/` and each emulator's BIOS folder named by its definition's `bios` block (`user_emulators_plan.md` §6). The BIOS installer writes there; its installed-file records stay on each device (`LIBRARY-FORMAT.md` 4.14). Key files (Eden's `keys/`, Azahar's `sysdata/`) count as BIOS.

**Sizes.** Shared storage is the bulk of `emulator_config/`, and these rules keep one copy of it, on the card:

- An emulated drive can be large *(guesses)*: Vita3K's `ux0` holds installed Vita games of 1 to 4 GB each; Eden's NAND and SD hold firmware (a few hundred MB) plus installed updates and DLC (GBs); Azahar's `sdmc` holds installed titles (hundreds of MB to GBs); hakuX's disk image is GBs; Dolphin's Wii NAND is up to 512 MB. PPSSPP's `SAVEDATA` and PS2 memory cards (8 MB each) are small.
- No mirror means no second copy of the card's storage: Android's internal storage and Linux's 256 MiB `/storage` (`linux/board/rk3566/genimage.cfg`) never hold a copy of a drive; the device's own copy holds only what was written there. The sets stay small: settings only, each file capped at 16 MiB.
- More devices cost nothing: one copy serves them all.
- The card needs the room. An install inside an emulator that fills the card fails in that emulator. Move Emulator Files and the migration check free space before they copy, as today.
- A FAT32 card cannot hold a file over 4 GiB (a disk image, a large installed title). `LIBRARY-FORMAT.md` 3 already recommends exFAT; Nano warns when a definition's `drive` entry is on a FAT32 card *(proposed)*.

### 2.8 Emulator definitions drive it (OA-54)

Every per-emulator rule in this plan is a field of the emulator's definition: `user_emulators_plan.md` §1's file, extended in its §1a. The shipped emulators (RetroArch, PPSSPP and ScummVM on both builds, and on Android the pack-ins Move Emulator Files handles today) are described by the same files, so a definition written by hand gets the same integration.

| What this plan needs | Definition field (`user_emulators_plan.md` §1a) | Used in |
|---|---|---|
| where its config files are, per platform | `files.roots` | §3, `EmulatorFiles` |
| which files are per-device settings, and which of them another platform's build reads | `files.settings` (`cross_platform`) | the set (§2.2), the sync (§5), the copy (§4.5) |
| which files are shared storage, and its card folder | `files.shared` (`class`: `drive`, `saves`, `states`, `bios`, `content`), `storage.card_folder`, `bios` | §2.7, Move Emulator Files, the BIOS installer |
| which files are left out of the set | `files.exclude` | §2.2, the move |
| how config reaches the emulator at launch and comes back | `files.live` (`local` or `folder`, per platform), `files.shared[].point`, `files.after` | §5.6 |
| launch entries per platform | `launch.android` (today's `players`), `launch.linux` (argv templates, the core and its `core_file`) | §5.7, the catalog |
| hotkeys | `actions`, `provision` | `ThimsyHotkeyController`, `NanoHotkeys`, Linux's session |
| controller map | `controls` | the button map, pad provisioning |
| card or local storage | `files.shared[].place` (`card` or `local`), `storage.needs_card_to_start` | §2.7, §3 |

- **Where they live.** Shipped definitions are in the image: Android `/system/etc/gammaos/hotkeys/` (from `mods/hotkeys/`), Linux `/usr/share/thimsy/emulators/` *(proposed)*. User definitions are kept locally too, as the local set's copies (next point): Android `/data/system/gammaos/hotkeys/`, Linux `/storage/.config/thimsy/emulators/` *(proposed)*. Both pairs come from `DeviceStore` (§3). They are plain JSON with a published schema (`linux/schema/emulator-def.schema.json`, new), so a user can read and write one.
- **On the card (OA-55 Q21, OA-56).** User emulator definitions are part of this device's set: the local set's copies are in the local folder above, and the card set has its own as `devices/<id>/emulators/<def id>.json`, copied there with the rest of the local set at the first "Yes" (§4.2). The card's copies are used while that card is in use and are never copied over the local ones, so a reinstalled device gets them back by using the card. Nano acts on a definition as root, so a copy that changed on the card (a PC edit, a copy from another device) is not used until the user accepts it on the device through `user_emulators_plan.md` §8's import screen; until then the local copy, if any, is used. Shipped definitions are never copied to the card. Not designed yet (`TODO.md`): how a custom emulator's settings are handled between devices when one of them does not have that emulator installed.
- **What stays in code:** the file formats (ini, `retroarch_cfg`, yaml, `xml_prefs`, JSON), the pointing methods (§2.7), the base folders a definition may name on each platform, and the safety rules no definition can loosen (the 16 MiB cap, caches never synced, the path limits and origin rules of `user_emulators_plan.md` §1a, §4, §6 and §8). No list of emulators, packages, files or folders. One RetroArch-specific path stays for now: the framework's own launch of a `libretro-core` system from the home screen (`RootWindowContainer`, with `NanoRetroArchConfig.java` choosing `CONFIGFILE`), which names RetroArch's package, activity, extras and cores folder. Reason: it is compiled into system_server, which has no definition loader, and changes only at an AOSP build; it takes the config path from Nano (§5.6) through a system property whose name system_server knows. OA-55 Q9 changes it at the next AOSP build: `NanoRetroArchConfig.java` passes RetroArch's live file on device storage instead of choosing among the card mounts (§5.6). Nano's side of that hand-off is data, not code: Nano's own libretro launches read the package, activity, extras, cores folder and that property's name from the `frontend: libretro` definition's `launch.android` entry (`package`, `activity`, `extras`, `cores`, `config_prop`: RetroArch's `com.retroarch.aarch64`, `/data/data/com.retroarch.aarch64/cores/`, `sys.gammaos.retroarch.cfg_dir`). That covers the overlay's `am start` (`NanoMenuOverlay.cpp` 1992-2004), the home launches' tuples (`NanoMenuXmb.cpp` 3945-3952 and 4141-4150, which spell out the package and the cores folder today), Quick Resume's handoffs (`NanoMenu.cpp` 3704, 4003) and `retroarchConfigFile()`, which publishes the property (`NanoMenuPS3Folder.cpp` 969-984). So `kRaCfgDirProp` leaves `NanoRaConfig.h`. The entry's `config_prop` must name the property system_server reads; only an origin `system` definition may carry one. Moving the framework's launch to that entry, with Nano handing it the whole intent, is later work (`user_emulators_plan.md` §3).
- **Today's per-emulator tables become data** in the shipped definitions, moved with no change of behaviour. This plan moves the ones it changes: `NanoEmuSync`'s `items()`, RetroArch's `raDirKeys` and its settings file list, and the Dolphin and hakuX link lists where §2.7 uses them. The rest move with `user_emulators_plan.md`'s phases: `NanoSdMove.cpp`'s `kGroupPkg[]` groups (phase 5), the BIOS installer's `SlotKind`s (phase 5). The 14 C++ button-map readers and the hotkey provisioning formats stay as named formats a definition chooses (`user_emulators_plan.md` §5).
- **Linux's "emulator manifest"** (`LIBRARY-FORMAT.md` 9, N1) is the set of shipped definitions: `nanoplat::Emulators` answers what is installed from their `launch.linux` entries and the files they name.

## 3. Local storage

| | Android | Linux |
|---|---|---|
| Local set root (`nanoplat::DeviceStore::localSetDir()`) | `/data/system/nano_emu_set/` | `/storage/.config/thimsy/emu-set/` |
| Its `device.json`, sync state | `nano_emu_set/device.json`; `/data/system/nano_emu_sync.txt` (today's base, new key form §5.2) | `emu-set/device.json`, `emu-set/sync.txt` |
| Parked sets (§5.4) | `nano_emu_set/parked/<id>/` | `emu-set/parked/<id>/` |
| Local picks | `/data/system/nano_systems.json` launch fields, `/data/system/nano_game_emulators.json` (game keys §2.2) | the same files under the `/data` link (`/storage/.config/thimsy/data/system/`) |
| Image default emulators | `nano_emu_defaults.json` (W8, kept) | the same |
| Local copies of settings files | the live files (app-private files, RetroArch's `retroarch.cfg` and `config/`, §5.6) while the local set is in use; saved into `nano_emu_set/<emu>/<rel>` before a card set is written into them and put back from there when the card stops being in use (§5.1); files an emulator reads only in its own folder: `nano_emu_set/<emu>/<rel>`; with the emulator folders on internal storage (`emu_sd` off), those folders | the live files (`/storage/.config/<emu>`, `/storage/.local/share/<emu>`) while the local set is in use; saved into `emu-set/<emu>/<rel>` while a card set is in use (§5.1) |
| Thimsy settings (OA-47) | `persist.*` properties | ConfigStore, `/storage/.config/thimsy/persist.props` |
| Local theme value | the same theme properties | the same keys in ConfigStore |
| The device's own theme while a card's is shown (§4.7) | `/data/system/nano_theme_local.json` | `/storage/.config/thimsy/theme-local.json` |
| Theme lock (§4.7) | `/data/system/nano_theme.lock` | `/storage/.config/thimsy/theme.lock` |
| Device id cache (random ids only) | `/data/system/nano_device_id` | `/storage/.config/thimsy/device-id` |
| Fingerprint ids (§1) | `/data/system/nano_device_ids.txt` | `/storage/.config/thimsy/device-ids.txt` |
| Shipped emulator definitions (§2.8) | `/system/etc/gammaos/hotkeys/` | `/usr/share/thimsy/emulators/` *(proposed)* |
| User emulator definitions (§2.8) | `/data/system/gammaos/hotkeys/` | `/storage/.config/thimsy/emulators/` *(proposed)* |
| Shared storage (§2.7) | the device's own: each emulator's internal root, used whenever no card is in use, with a `link` entry's folder renamed aside while a card is in use; with `emu_sd` off it is the only copy, as today | none on `/storage`: links or keys to the shared root in use; with the emulator files on slot 2, the device's own is the boot card's (§2.7) |
| The storage device in use at this attachment (§4.1) | `sys.gammaos.nano.storage_in_use` (a `sys.` property: gone at reboot, by design) *(proposed)* | `/run/thimsy/storage-in-use` (tmpfs: gone at reboot) *(proposed)* |
| PortMaster (OA-55 Q22) | none: Android leaves it alone | none: on the card (§2.5), mounted at `/storage/ports` |

Every path in this table comes from `nanoplat::DeviceStore` (§8.1), so the shared code holds none of them (OA-4).

On single-card Linux the whole Linux column is on the card that also holds the games partition. That is fine: the per-device sets on the games partition are what let each unit get its own settings back (§5.4).

## 4. Using a storage device (OA-56)

OA-56 replaces the per-device "SD card settings" switch (`persist.gammaos.nano.emu_card_sets`, never built, so no `prefs.json` row exists), its mirror and OA-55 Q6's and Q16's rules with one setting and one prompt.

### 4.1 The setting and the prompt

**Set up for external storage** is the setting that says where Thimsy's external files go (OA-55 Q10):

- **Android:** `emu_sd` on (Move Emulator Files, or setup's "Keep emulator files on the microSD card"). With `usb_storage_plan.md`, its storage drive setting.
- **Linux:** always on. The storage device is the boot card's exFAT game partition, or the card in slot 2 when the user moved the emulator files there (§4.8).

**The prompt.** When Thimsy is set up for external storage and a storage device is attached, Nano asks **"Use the files on this storage device?"**:

- **Yes:** the card is *in use*. Its settings, game lists, media, theme, playlists and shared storage are used, merged with the device's own (§5.1), and changes go to it (§5.2).
- **No:** its settings and game lists are ignored for this attachment. Nano neither reads nor writes its files, and the device's own are used, as with no card.
- **Once per attachment.** Nano asks every time a storage device is attached, and again at start when one is already attached. Removing it and attaching it again asks again. The answer is not remembered, on the device or on the card: OA-25's remembered choice is gone. The answer lives only in §3's runtime record, which a reboot clears.
- **Until the answer**, nothing on the card is read or written, and the device's own files are used. While a game runs, the prompt waits until Nano is in front again.
- **Not set up for external storage** (Android with `emu_sd` off): Nano does not ask and no storage device is in use, so the card's set is ignored (OA-55 Q16). Whether the library store on a card (store mode) and the card's theme then still apply is open (§9, question 32).
- **The Linux boot card.** It is attached at every start and cannot leave while Linux runs, and with the boot card chosen it holds the only library. Proposed: Nano does not ask about it; it is always in use. Open (§9, question 31).

**States** (the row Settings > Game Settings > **Storage Device**, with a status line):

| State | Meaning | Status line |
|---|---|---|
| Not set up | no prompt; only the device's own files | "Using this device's files" |
| Asking | a storage device attached, no answer yet; the device's own files | "Waiting for an answer" |
| In use | "Yes": the card's set and files, merged with the device's | "Using <device>'s files" |
| Ignored | "No": the device's own files; asked again at the next attachment or start | "Not using <device>" |
| In use, set unusable | a card set Nano cannot read, or a card that turned read-only or failed a write: the card's library is shown, the local set is put back into the live files for settings, and the card is retried at each sweep (§5.5) | "Card settings unreadable: using this device's" |

### 4.2 "Yes"

1. **The card has a set for this id:** it is used as it is. The local set is not compared, copied or changed. This replaces OA-55 Q6's question (which set to use when the switch was turned on): the card's set is the one used. To replace a stale card set with the device's own, the user runs §4.5's copy action, which lists this device's local set too.
2. **The card has no set for this id** (a fresh card, another device's card, a card from before this change): the local set is copied to the card first (OA-46's rule; decided by the coordinator under OA-56, for owner audit): each settings file, then `picks.json`, then `device.json` last. A copy that stops part-way has no `device.json`; it is a partial set, the local set stays in use, and the copy resumes at the next sweep (§5.5). Once `device.json` is written, the card's copy is the set in use. Other devices' sets are never read or changed.
3. **The live files** are saved into the local set and then written from the card set (§5.1). The theme follows §4.7.

### 4.3 The card stops being in use

When the card in use is removed (after the 10 s grace of `usb_storage_plan.md`), the live files are put back from the local set (§5.1), the device's own shared storage is used again (§2.7) and the device's own theme comes back (§4.7). Nothing from the card is kept on the device, and the card set stays on the card as it was last written. An emulator still running when the card goes keeps its live files until it exits; its changes from that run cannot reach the card and are not taken into the local set, so they are lost, and Settings says so once *(proposed)*. "No" at the prompt for a card that was not in use changes nothing.

### 4.4 One storage device at a time

Thimsy shows the device plus one storage device (OA-56). While one is in use, another attached is not offered: Nano says once that one storage device is used at a time, and asks about the other when the one in use leaves. At start with two attached, Nano asks first about the one the setting names (Linux: the boot card or slot 2, §4.8; Android with `usb_storage_plan.md`: its storage drive), and about the other only after "No" *(proposed; open, §9 question 33)*. OA-25's ask-and-remember between two cards is replaced.

### 4.5 Copying another device's set

Settings > Game Settings > **Copy emulator settings from another device** (OA-55 Q7) lists every device's set on the card, of any model and either platform, by its label (model name, id, last used). Choosing one copies it into this device's card set, the set in use, after a confirm; the local set is never written from a card (OA-56). The list also offers this device's own local set, to replace a stale card set with it. From a set of the same platform, every emulator's files and the picks are copied, replacing this device's. Across platforms (decided by the coordinator, for owner audit), only the emulators whose definitions mark their settings files as compatible (`files.settings[].cross_platform`, `user_emulators_plan.md` §1a) are copied, matched by definition id; the rest are skipped and listed after the copy, and the picks are not copied, since the two platforms' launch entries differ. Before the copy, the card set is kept in `devices/<id>/.previous/`, overwriting the copy kept before, so it can be undone. It needs a card in use and is never automatic. It covers a new unit, a device whose id changed (a random id after a wipe) and a Linux boot card's set on an Android device (§4.8).

### 4.6 First-boot defaults

- **Linux:** set up for external storage, with the boot card's exFAT game partition as the storage device: Linux writes its set there, `emulator_config/devices/<id>/` in the layout Android uses, and keeps the local set in ext4 `/storage` (§3), because Android can read only the exFAT partition (§4.8).
- **Android, new install:** set up for external storage when setup's "Keep emulator files on the microSD card" is chosen (today it sets `emu_sd`), else not.
- **Android, update from a shipped build:** as `emu_sd` was (§6).

### 4.7 The theme follows the card in use

OA-51's theme applies while its card is in use (OA-55 Q2, OA-56): there is no separate switch, and the prompt (§4.1) is the only question. "No", or no card in use, shows the device's own theme.

How the local value and the card's relate (OA-55 Q1): **they are separate values.**

- Card in use: the card's `theme.json` is shown. Before its values go into the live theme keys, the device's own values are saved to the local theme file (§3), once. Theme edits go to the live keys and to `theme.json`; the device's own values are not touched.
- Card no longer in use (removed): the device's own values are put back from the local theme file, and the file is removed.
- No `theme.json` on the card yet: it is written from the device's current values (the card is seeded, as with emulator sets in §4.2).
- A key missing from `theme.json` (an older writer, a PC edit) uses the device's own value; it is written to the card the next time the theme changes.
- At start, a leftover local theme file is applied back first, before the prompt, so a power cut while a card's theme was shown leaves nothing behind.
- **One writer.** The home and the overlay are two Nano processes, so both take `DeviceStore::themeLock()` (a file lock, like `nano_emu_sd.lock`) around apply, restore and every `theme.json` write; only the home process applies and restores, and the overlay writes edits under the lock. The local theme file is written atomically and `fsync`ed (§5.5) before the first live key is overwritten, and removed only after every key is put back.

The live keys stay the ones every reader uses today (both Nano processes read them), so no reader changes. When the `Prefs` facade (OA-4 step 8) lands, this becomes a card layer in it instead.

### 4.8 Linux's cards (OA-55 Q10)

- **The boot card is the card.** Its exFAT game partition holds the library, art and media, the theme, the playlists, this device's set and the shared storage, as an Android device's card does. Ext4 `/storage` holds the local copies only.
- **A Linux boot card in an Android device** works as a game card: Android uses its library, art and media like any card's, and §4.5's copy action offers the Linux device's set. It may also be Android's emulator-files card (OA-56): Move Emulator Files to its exFAT game partition puts Android's set and shared storage there beside Linux's. Android never writes a Linux set and never reads the ext4 partitions.
- **A second slot works like Android's card slot.** Linux's emulator files can be moved to the card in slot 2 (Move Emulator Files, as on Android). Slot 2 is then the storage device the prompt asks about, and the boot card's exFAT partition is the device's own storage: after "Yes" the two libraries show as one merged view, and changes go to slot 2 (OA-56). So OA-55 Q10's two slot-2 choices (emulator files, primary library) become one. The boot card stays the default. With slot 2 out or "No", the boot card's own library, the local set and the boot card's shared storage are used (§2.7).
- **A boot card boots only on its own model** (OA-55): a board check at boot shows "This card is for <model>" and powers off on a mismatch (`TODO.md`, not this plan's work). So a Linux boot card moves only between units of one model (§5.4). Sharing one bootable card between models is later work.

## 5. Sync rules

### 5.1 The set in use and the merged view (OA-56)

- **Emulator settings.** The live files hold the set in use. While a card is in use, each settings file comes from the card set, or from the local set when the card set has no copy of it (the merged view: the card wins a conflict). With no card in use, every file comes from the local set. There is no three-way sync, no base and no mass-deletion rule: nothing goes from the card set to the local set or back, except the one copy at "Yes" on a card with no set for this device (§4.2).
- **Switching.** When a card comes into use, the live files are first saved into the local set (§3) and `fsync`ed, the local `device.json`'s `live` is set to the card set, and then the card set's files are written in. When it stops being in use, the live files are put back from the local set and `live` is set to `local`. A running emulator's files wait until it exits (§5.2's rule). At start, a `live` that names a card set not in use is put back first, so a power cut leaves nothing behind.
- **Picks:** per entry. While a card is in use, the card set's `picks.json` entry, else the local entry. A pick changed while a card is in use goes to `picks.json` only; with no card in use, to the local pick files only.
- **Systems:** the card's list and the device's own, merged; a system only on the device is never written to the card's list (§2.3, §2.6).
- **Theme:** the card's while it is in use (§4.7).
- **No clash copies** (OA-56 replaces OA-55 Q11): nothing local is ever overwritten, so there is no `emulator_config/conflicts/` folder.

### 5.2 Writes

- **Nano's own changes** (a pick, the hotkey provisioning in `retroarch.cfg`, BIOS paths written into an emulator's config, a theme row) go to the live file and to the set in use at once: the card set while a card is in use, else the local set. The device's copy stays as it was while a card is in use (OA-56).
- **An emulator's own changes** during a game come back after it exits: the after-run step (§5.6) for that emulator, and the sweep.
- **Sync state** is one line per file: the set (`local`, or `<card id>\x1f<set id>`), `<emu>`, `<rel>`, then the hash and stamp of the file as last written into the live file (`emusync::baseKey`, `baseSave`, reused). The hash is what tells a change from a FAT time change.
- **When:** at "Yes" and at removal (§5.1), before and after each emulator run, every 10 s at the home screen (today's `emuSdTick` timing), and before sleep and shutdown. Never into an emulator that is running (today's rule).

### 5.3 PC edits

A file of this device's card set edited from a PC changes its hash; it is written into the live file the next time that file is brought up to date (the sweep, or before that emulator's next launch), while the card is in use. `picks.json` and `theme.json` edits are read at the next sweep (`esdeStoreSweep` watches both, `esdeNoteWrite` keeps Nano's own writes from counting). A `picks.json` or `theme.json` that does not parse is not used and not overwritten (`LIBRARY-FORMAT.md` 1.2); the local values are used and Settings says so. To change one device's settings from a PC, edit `devices/<id>/...`. A PC edit to a settings file in an Android emulator's card folder (PPSSPP's `PSP/SYSTEM/ppsspp.ini`) is replaced at the next launch of that emulator (§5.6), and `emulator_config/retroarch/retroarch.cfg`, the path users know, is no longer read after migration.

### 5.4 A card from another device, card removal, two cards

- **Another device's card:** no set for this id, so at "Yes" the local set is copied there first (§4.2). The card's theme is shown (OA-51), and the device's own theme comes back when the card leaves.
- **Single-card Linux, the card moved to another unit** (of the same model: the boot check stops any other, §4.8): `/storage` moves with the card, so its live files hold the last unit's settings, and the local `device.json`'s `id` says whose. At start, before any three-way pass, when that id is not this unit's:
  1. The live files and local picks are parked as that id's set (`emu-set/parked/<that id>/`). Its sync base stays as it is (keyed by set id, §5.2).
  2. If this id has a parked set, it is put back into the live files. Else this unit starts from a copy of the parked files as its own set. A card set for this id is not copied into the local set (OA-56); it is the set in use whenever the card is.
  3. `device.json` is rewritten with this id, last; then the normal sync runs.

  So unit A's settings come back on A however long the card spent in unit B; B's never reach A's card set, and they stay parked (and in B's card set) for B's next visit. The same check runs on Android, where it fires only when the id changes (a random id after a wipe, a collision id, §1).
- **Card removal** (§4.3): the live files are put back from the local set, which is complete, and launches use it; shared storage is the device's own (§2.7). Edits made with no card in use stay local and never go to the card; edits made while it was in use stay on the card (OA-56).
- **Two storage devices** (§4.4): only the one in use is read or written. On Linux the boot card is the storage device unless the user set up slot 2 (§4.8).

### 5.5 Partial and damaged files, atomic writes

- Every file a sync writes, on the card or on the device, is written to a temporary name in the same folder, `fsync`ed, renamed over the old one, and the folder `fsync`ed (`LIBRARY-FORMAT.md` 1.2). App-private files keep `sdWriteAppFile`'s owner, mode and SELinux label.
- A set folder without `device.json` is partial: a copy that did not finish. When this device made it, the copy resumes; it is never used as the truth until `device.json` is there.
- A settings file is copied as bytes; Nano does not parse it. Files over 16 MiB and the temporary names are skipped. A missing or empty local copy is never written over a live file (§5.6).
- A card set Nano cannot read, or a card that turns read-only or fails a write: the state is "In use, set unusable" (§4.1): the local set is put back into the live files and used for settings until the card is attached again, and edits made meanwhile stay local *(proposed)*.

### 5.6 Emulators that read their own storage

Before an emulator starts (`emuSettingsSyncLaunch` on Android, the launch path on Linux), an after-run step still pending from an earlier run on this device (the home's or the overlay's: both Nano processes share one pending-run file, under a lock) runs first. Then:

1. That emulator's files are taken from the set in use (§5.1): the card set's, a file it lacks from the local set; with no card in use, the local set's.
2. Its live files are brought up to date from them:
   - **Live file on device storage** (Android app-private files, RetroArch's `retroarch.cfg` and `config/` on Android, below, and all Linux files): a file is written only when it differs from the live one (the switch of §5.1 has usually done it already).
   - **Live file in the folder the emulator reads** (Android only: a definition with `files.live: folder`, today PPSSPP's `PSP/SYSTEM`, Flycast's `emu.cfg`, Azahar's `config/` and the others whose emulator reads its settings only in its own folder: the card folder while a card is in use, else its internal root, §2.7): step 1's copy is written there. A file whose local copy is missing or empty is not written: the card's file is left as it is. Nothing is marked or kept: the files there are the last launching device's, and that device's set already has them (step 4). A change made there outside a Nano launch (the emulator opened from the app drawer or the ES-DE app, a PC edit) is replaced at the next Nano launch of that emulator.
   - **Emulator folders on internal storage** (`emu_sd` off): they hold the local set's live files; nothing more is written.
3. The definition's pointing (§2.7) is applied from where the shared root is now (the card folder while a card is in use, else the device's own root, §2.7): its `config_key` entries are written into the live files, each naming the shared root (with a card in use, the files the card lacks are first copied from a folder the user chose, §2.7), where it stays between launches (for RetroArch on Android, into its live `retroarch.cfg` on device storage); its links are checked and made (a real folder where a link belongs joins the device's own copy first, §2.7); on Linux each `append` key's value in the live file, or its absence, is recorded with the run, the append config written and any bind requested. Then the hotkey provisioning runs.

After it exits (the definition's `files.after`: `exit` once the emulator's process has ended, which Nano checks on Android when it is in front again, at each sweep and at start, and on Linux through `pollChild`; `foreground` when Nano is in front again on Android). RetroArch's definition uses `exit` on both platforms: it can stay alive in the background, so Nano coming to the front does not end its run. A definition with an `append` point must use `exit`, so no key is put back while the emulator is still alive (§5.2: never into an emulator that is running):

4. On Linux each `append` key is put back as step 3 recorded it, the value restored or the key removed only when it was absent (§2.7). Then live files changed during the run are copied into the set that launch used, which the pending-run file records: the card set while the launch's card is still in use, else the local set when the launch used it. Changes from a launch whose card is no longer in use are not taken into the local set (§4.3). For a file in a card folder, only while the launch's card is in use (its card id is in the pending-run file) and the file is not the same as another set's copy of it on that card, which would mean another device launched the emulator after this run: another device's settings are never taken as this device's. Shared storage is never copied: the emulator wrote it in place. On Linux a bind is released when the game's process group ends.

At start, a run cut short (a crash, a power cut, a flat battery) is finished first for every emulator that is not running: its step 4 runs, Linux's `append` keys put back first, before any hash is compared.

**Quick Resume** is a Nano launch like any other and gets the same steps. The state it resumes from and the snapshot it writes before the handoff stay where they are today (`NanoMenu.cpp` 3440-3447, 3737-3738). Decided by the coordinator, for owner audit (review finding 5): its preview, which runs the core in Nano's `LibretroRunner`, uses the save and system folders RetroArch uses for that game, read from this device's `retroarch.cfg` (the save folder beside the ROM as shipped, else `savefile_directory`; the system folder `system_directory`), not `/data/system/nano_cache` (`nano/LibretroRunner.cpp` 681-689). So the files a core keeps itself (`scd_U.brm`, `yabasanshiro/backup.bin`, Beetle memory cards) are not split.

**RetroArch on Android (OA-55 Q9).** Its live `retroarch.cfg` and `config/` (core options, overrides, remaps) are on device storage, in RetroArch's internal root (`files.roots.android.internal`, `/storage/emulated/0/RetroArch`, `kRaDefSd`) whatever `emu_sd` says. They hold this device's set in use, like any other live file (§5.1). Move Emulator Files moves only RetroArch's shared storage (`system/`, `cheats/`, `saves/`, `states/`) to the card; its folder keys name the shared root for those and the internal root for its settings and left-out folders (§2.7). Every launch from this device passes that file: the overlay's `am start` as `CONFIGFILE`, and the home's launches and Quick Resume's handoffs through the framework's launch, which takes it from `sys.gammaos.retroarch.cfg_dir`: `raLaunchConfig` and the framework's `NanoRetroArchConfig.java` name the file on device storage instead of choosing among the card mounts (an AOSP change, built at the next build window). So no RetroArch launch on this device reads another device's settings, and no file on the card is a live RetroArch config: there is no slot, no marker, no kept copy and no put-back. Shipped builds' `emulator_config/retroarch/retroarch.cfg` and `config/` are read once at migration (§6.1) and then left as they are. The ES-DE app's own RetroArch launches pass the config path its rules name, as today **(verify which file that is)**.

### 5.7 Which emulator a launch uses

Only a system enabled on this device launches (§2.6: it has a system pick or an image default here). Per launch, first that can run here (`nanoplat::Emulators`): the game's pick in this device's set; the system's pick in this device's set; the image default (W8's seeded store); the system's own emulator (for a game pick that cannot run); a custom system's first catalog emulator (W8-EMU-20 to -22); else "Emulator not installed". A fallback is never recorded (W8, kept). `systems.json`'s launch fields are never read for a launch: a system with no pick and no image default here is disabled until the user picks one (OA-55 Q15).

## 6. Migration

### 6.1 Android, updating from a shipped build

Run once, on the first start of the build that carries this change. Nothing is deleted.

1. The device id is computed; the local set root and its `device.json` are made.
2. No new setting: `emu_sd` says whether Thimsy is set up for external storage (§4.1, §4.6). The prompt comes at this first start like any other.
3. **Picks:** the local pick files stay as they are, except that `nano_game_emulators.json`'s keys for games under a card's `ROMs/` are rewritten to §2.2's `<card id>/<system>/<rel>`. In store mode, the picks the device actually launches today are folded into them: each game's `<altemulator>`, else its `emulators.json` item, as `esdeStoreLoadGameEmus` resolves them, goes into `nano_game_emulators.json`; each system's `<alternativeEmulator>` adopted today is already in `nano_systems.json`'s launch fields. Labels for emulators that cannot run here are not folded in.
4. **Settings files:** taken only while the card named by `kEmuSdCardProp` (the card the device adopted, `NanoSdMove.cpp` 1997-1998) is in. The settings files in its emulator folders become the local copies: RetroArch's `retroarch.cfg`, `config/` and user-made `autoconfig/` profiles are copied to its internal root (§5.6), the others into the local set. Settings files only (decided by the coordinator under OA-56, for owner audit): the large folders RetroArch keeps beside them that Move Emulator Files put on the card (playlists, thumbnails, downloads, shaders, overlays) stay where they are, their keys in the copied `retroarch.cfg` keep naming them, and Nano leaves those keys alone at launch. This replaces the earlier coordinator choice to copy them to the internal root. Until then the local `device.json` has `"migration": "settings-pending"`: nothing is written into a card folder, the card set stays partial (no `device.json`, §5.5), and launches use the card's files as they are, as shipped builds do (RetroArch's through the card path until its file is on device storage). A different card in the slot gives nothing: its files are not taken. With the emulator folders on internal storage nothing is pending. App-private files are already local.
5. **Set up for external storage, step 4 done, "Yes" at the prompt:** §4.2 copies the local set to the card.
6. **Theme:** the live theme keys are this device's own values. If the card in use has no `theme.json`, it is written from them. If it has one (another device got there first), it is shown, and the device's own values go to the local theme file. A one-line notice says the theme came from the card.
7. **Playlists:** user playlists in `nano_music.json` are written to `Thimsy/playlists/` on the library's volume (§2.5). A name already taken there is written as `<name> (<model name>).m3u8`. `nano_music.json` keeps each until its file is written, then holds only the scan cache.
8. **Downloaded themes:** each set in `/data/system/nano_esde_themes` (`NanoMenuEsdeMenu.cpp` 197) that the theme card's `ES-DE/themes` lacks is copied there (copied, not moved; skipped when the card lacks room), so a `theme.json` naming it finds it on every device (OA-37). The theme list also reads `<theme card>/ES-DE/themes` when the store is elsewhere.
9. **Saves and states (OA-55):** no step. Saves stay beside the ROMs and states where RetroArch put them, which is where new builds look too (§2.7). Shared storage needs no step either: it is already in the emulator folders on the card (`emu_sd` on) or on internal storage (off), and nothing is mirrored.

A device with no settings of its own (a fresh install) meeting a card with legacy shared files (`<emu>/app/`, settings in the card folders) and no set for its id is asked once: "This card has emulator settings from before. Use them on this device?" Yes copies them in as this device's card set, never into the local set (OA-56), so they are used while that card is in use. This replaces `emuSdForeignDialog` and keeps today's restore-after-reinstall for old cards.

### 6.2 Linux

No Linux build has shipped, so devices need no migration. `linux-next`'s shared-pick code is reworked before it merges (§7). Linux never imports Android's settings files or picks (different emulators). On a card from Android, Linux's set starts from the image defaults. No card has `retroarch/linux/` or `<emu>/linux/`, so Linux uses the shared folders from its first build (§2.7).

### 6.3 Older builds on the same card

Thimsy does not design for older Thimsy releases sharing a card (OA-55 Q12). ES-DE's and the emulators' config formats rarely break between versions, so the one-time import at migration (§6.1) is all there is: no compatibility floor and no machinery for it.

- **Additive only.** `devices/`, `theme.json` and the playlists are new files and folders. `format.json` stays at major 1. Shipped builds ignore them: they leave unknown folders alone, and `repoint` rewrites only absent card ids followed by `/emulator_config`, which is right for this card anyway.
- **What an older build sees:** it keeps using and writing the shared legacy files (`<emu>/app/`, the labels, `emulator_config/retroarch/retroarch.cfg`). The new build read them once and does not read them again, so such a change does not reach it. The other card-folder settings files hold whichever build launched that emulator last (§5.6). Both save beside the ROM, so they share saves as today (§2.7).
- Legacy files are never cleaned up automatically.

## 7. What this replaces

| Earlier decision | Now |
|---|---|
| **OA-38, `step/w8-emu`** (picks shared, last pick wins) | Picks are per device (§2.3, §5.7). Kept from W8: `nanoplat::Emulators` (4c800fc); seeding image defaults (ebc12c7); the launch fallback chain and "a fallback is never recorded" (7712435, 9db53ae, 4aad6c0's CatalogFirst). Reverted: Linux writing labels and `emulators.json`; keeping an unrunnable label as a pick (`esdeStoreLoadGameEmus`'s `runnableOnly=false` call); the store-mode heal skip (W8-EMU-20): the heal repairs local picks again and never writes `systems.json`'s launch fields. `LIBRARY-FORMAT.md` f933326, 350fcb8 and f303d13 are rewritten. Done on `linux-next` before it merges into `linux`, as OA-46 says. |
| **OA-26, OA-39** (PPSSPP and ScummVM settings shared, per-platform override layers, a shared `scummvm/scummvm.ini`) | Settings are per device. No override layers, no shared `scummvm.ini`; W7-INTEROP-11 and -12 are withdrawn (never built). `<emu>/linux/` is withdrawn too: saves and states are shared (OA-53, OA-55, §2.7). PPSSPP's shared folders are linked into Linux's local memory stick at launch (§2.7; `LIBRARY-FORMAT.md` 4.18 step 2 drafted bind mounts). |
| **OA-32, OA-20's card file** (`Thimsy/settings.ini`) | Dropped (OA-47). `LIBRARY-FORMAT.md` 4.21 goes. `portable_settings_plan.md` is superseded except its phase 0 inventory (`prefs.json`). Classes P, M, A and L no longer put anything on a card; the new `card` field marks the theme keys. |
| **OA-32 Q4** (theme in settings.ini, mirrored to ES-DE) | The theme in `Thimsy/theme.json`, mirrored to ES-DE's four keys (§2.4). |
| **OA-23, OA-40** (playlists travel, device file kept as a cache) | OA-48: on the card only, no mirror, card wins. `nano_music.json` is the scan cache. |
| **OA-50** | Replaced by OA-55 Q22: PortMaster is on the card in `Thimsy/PortMaster.img`, loop-mounted at `/storage/ports`, so `/storage`'s 256 MiB does not limit it; not in any set (§2.5). |
| **OA-35** (seeded defaults) | Unchanged and local. The first card a device uses gets its theme from the device's seeded values (§4.7, §6.1 step 6). Seeded image default emulators (W8) are the fallback, not picks. |
| **OA-37** (a missing theme falls back) | Unchanged. A card's `theme.json` can name a set that is not on this device (a downloaded set kept on another card or on another device): the default is shown and the stored choice kept. Downloads going to `<card>/ES-DE/themes` (G14) makes this rare. |
| **OA-21** (saves), with OA-53 | Replaced by OA-55: RetroArch's saves stay beside the ROM, one save for every core and device, and states stay where RetroArch stores them; Thimsy redirects neither, and keeps no save family or per-core folder (§2.7). Its per-platform folders go: `retroarch/linux/` and `<emu>/linux/` are withdrawn. Owner question 13 is answered. SeedlessDS's `user` folder stays shared until checked (§2.2). |
| **OA-52** (emulated system storage) | Each emulator's drive is shared storage in its card folder, never in a set, never mirrored (§2.7). |
| **Linux's emulator manifest** (`LIBRARY-FORMAT.md` N1) and Android's per-emulator tables (`NanoEmuSync`'s `items()`, `raDirKeys`, the link lists) | Emulator definitions (OA-54, §2.8). |
| **Scraper preferences in `es_settings.xml`** (store mode) | Local only: not adopted from or written to the card (§2.6, OA-55 Q14). |
| **`systems.json`** | Launch fields per device (OA-46, §2.3); the other fields library data under OA-49, adopted from the card as today (§2.6, OA-55 Q15). |
| **G14** (downloaded themes on the device) | Downloads go to the theme card; existing sets are copied there (§6.1 step 8). |
| **OA-25** (two cards: ask once, remember the choice per pair of cards) | Replaced by OA-56: one storage device in use at a time, asked at each attachment, never remembered (§4.1, §4.4). |
| **OA-46's mirror** (the card set refreshes the local set; changes go to both) and the switch | Replaced by OA-56: the local set is never written from a card; changes made while a card is in use go to the card set only; the setting is "set up for external storage" plus the prompt (§4, §5.1). Per-device sets on the card stay. |
| **OA-55 Q6, Q16** (the switch's question and the switch off) | Q6: "Yes" uses the card's set; the copy action replaces it on request (§4.2, §4.5). Q16 holds for a device not set up for external storage (§4.1). |
| **OA-55 Q11** (clash copies in `conflicts/<id>/`) and the coordinator's shared-file clash rule | Moot (OA-56): nothing local is overwritten, so `conflicts/` is withdrawn (§2.7, §5.1). |
| **OA-55 Q20** (the internal fallback and its merge-back) | Replaced by OA-56: the device's own shared storage, used with no card in use and never merged (§2.7). `fallback/` is withdrawn. |

## 8. Code impact

AS marks Android-compiled code, AOSP the framework patch, built at an AOSP build. Every AS change is an `android-surface:` commit, verified as a move where it is one (H.3), cherry-picked to nano-144 after the AOSP build and the owner's smoke test. Nothing is compiled until the next build window (OA-36).

### 8.1 Platform interfaces (OA-4)

New in `nano/NanoPlatform.h` (AS, header), each with firmware, Linux and host implementations:

- **`DeviceIdentity`:** `unitSerial()` (raw, may be empty), `serialReady()`, `fingerprint()` (§1), `modelId()`, `modelName()`, `platform()`. Firmware: `platform/firmware/DeviceIdentity.cpp` (AS) reads §1's Android order. Linux: `platform/linux/DeviceIdentity.cpp` (LO) reads `/run/thimsy/unit-serial`, then the device tree. Host: `platform/host/FakeDeviceIdentity.cpp`.
- **`DeviceStore`:** every per-platform path this plan adds (§3's table): `localSetDir()`, `parkedSetDir(id)`, `syncStateFile()`, `localPickFiles()`, `localThemeFile()`, `themeLock()`, `deviceIdCache()`, `deviceIdList()`, `shippedDefsDir()`, `userDefsDir()`, `storageInUse()` (§3, §4.1). Firmware `platform/firmware/DeviceStore.cpp` (AS), Linux `platform/linux/DeviceStore.cpp` (LO), host `FakeDeviceStore.cpp`. `NanoDeviceId`, `NanoEmuSets` and `NanoThemeCard` take every path from it.
- **`EmulatorFiles`:** `settingsItems()` and `sharedItems()` (the definitions' `files` entries resolved against this platform's base folders), `readLive`, `writeLive` (the app stopped first and its owner and label kept on Android; plain atomic writes on Linux), `emulatorRunning(emu)`, `point(emu)` and `unpoint(emu)` (§2.7's methods), `setAside(emu)` and `putBack(emu)` for a `link` entry's local folder, and `copyMissing(from, to)` for a folder the user chose (§2.7); no merge and no clash copies (OA-56). Firmware: `platform/firmware/EmulatorFiles.cpp` (AS), taking `NanoSdMove.cpp`'s `sdWriteAppFile`, `sdPkgRunning`, `sdStopIfRunning` as moves; `NanoEmuSync`'s `items()` table becomes the shipped definitions' data (§2.8). Linux: `platform/linux/EmulatorFiles.cpp` (LO): links on `/storage`, binds through thimsy-session. Host: `FakeEmulatorFiles.cpp`. None of the three names an emulator.
- **`EmuDefs`** (shared, `nano/NanoEmuDefs.cpp/.h`, `user_emulators_plan.md` phase 1): loads and validates the definitions from `DeviceStore`'s two folders. Every component below takes its per-emulator facts from it.
- `Emulators` (W8) keeps its interface; on Linux it answers from the definitions' `launch.linux` entries, and on Android the catalog also takes the definitions' `launch.android` entries (`user_emulators_plan.md` §3).

### 8.2 Shared code

| File | Change | Kind |
|---|---|---|
| `nano/NanoEmuDefs.cpp/.h` (new, `user_emulators_plan.md` phase 1) | the definition loader and validator with `user_emulators_plan.md` §1a's fields; the shared corpus | AS (new file) |
| `nano/NanoDeviceId.cpp/.h` (new) | id from platform and raw serial with the folder-name rule, the refusal list, the pending state, the fingerprint and collision ids, the random fallback and its cache | AS (new file) |
| `nano/NanoEmuSets.cpp/.h` (new) | set paths, `device.json` read and write, the owner check and parked sets, the prompt's answer and the set in use (§4.1), the live-file switch and its `live` record (§5.1), the copy at "Yes" (§4.2), `.previous` copies, partial sets, `picks.json` and the merged view per entry, the copy from another device's set with the cross-platform rule (§4.5), the migration's pending state; every per-emulator fact from `EmuDefs` | AS (new file) |
| `nano/NanoEmuSync.cpp/.h` | `Item` gains its live kind (app-private, card folder, local); `cardPath` goes to `devices/<id>/<emu>/[app/]<rel>`; `baseKey` gains the set id; `items()` is built from the definitions through `EmulatorFiles`, and its table becomes the shipped definitions' data; `repoint` also walks `devices/` | AS |
| `nano/NanoSdMove.cpp` | `emuSettingsSync` (target set, card-folder files), `emuSettingsSyncLaunch` plus a new after-run sync, run once the emulator's process has ended (`files.after`), and at start for a run cut short (§5.6), `emuSdTick` (the prompt at each attachment and the set in use instead of `emu_sd` adoption, §4.1), `emuSdForeign`, `emuSdForeignDialog`, `emuSdForeignChoice` replaced by §6.1's legacy question, `emuSdAdoptBegin`/`Done`, `emuSdMode`, `emuMoveStart` (moves the definitions' shared storage; RetroArch's settings stay on device storage; the per-emulator blocks it changes read the definitions; on Linux, a move to the card in slot 2, §4.8); the device's own shared root with no card in use (a `folder` emulator re-pointed there and back, a `link` folder set aside and put back), and the copy from a folder the user chose (§2.7) | AS, the largest |
| `nano/NanoRaConfig.cpp/.h` | RetroArch's facts move into its definition: `raDirKeys`, the default folders (`kRaPkgData`, `kRaDefSd`, `kRaDefCfgDir` and the rest, as `files.roots`) and its settings file list (`files.settings`, `files.shared[].point`). `raLaunchConfig` returns the live `retroarch.cfg` on device storage, in RetroArch's internal root, for every value of `emu_sd` (§5.6). `kRaCfgDirProp` moves to the entry's `config_prop` (§2.8). What stays is the `retroarch_cfg` format (quoted paths, the prefix rewrite, `raEditFile`, the lock), a format any definition may choose like ini or yaml; `raHealConfig` becomes the generic heal of a definition's `config_key` points | AS |
| `NanoRetroArchConfig.java` (framework, `patches/thimsy/0001-thimsy.patch`) | `choose(dir, verifiedDir, mounts)` no longer picks a card mount: the home-screen launch passes RetroArch's live `retroarch.cfg` on device storage, in the folder `sys.gammaos.retroarch.cfg_dir` names (§5.6, OA-55 Q9) | AOSP |
| `nano/NanoHotkeys.cpp` | provisioning writes the local copy (the live file, or for a card-folder file the copy the next launch writes there) | AS |
| `nano/NanoBiosWorker.cpp`, `NanoBiosInstall.cpp` | emulator configs they write go through the set write path **(verify which files)**; BIOS targets this plan touches come from the definitions' `bios` block | AS |
| `nano/NanoMenuPS3EmuCatalog.cpp` | `setGameEmulator` writes local and card picks, never `esdeStoreSaveGameEmu`; local game keys in §2.2's form; `loadGameEmulators` merges the card's; `esdeStoreSaveSystemEmus` and `esdeStoreApplySystemEmus` stop writing and adopting labels; choosing a system's emulator enables the system on this device (§2.6); W8's fallback code kept | AS |
| `nano/NanoEsdeStore.cpp` | `esdeStoreLoadGameEmus` and `esdeStoreSaveGameEmu` used only by the migration; `esdeStoreApplySettings` and `esdeStoreSettingChanged` drop the 12 scraper keys (§2.6); the sweep (`esdeStoreSweepBuild`, `esdeStoreSweep`) watches `theme.json` and this device's `picks.json`; the theme mirror through `esdeSettingsSet` | AS |
| `nano/NanoMenuXmb.cpp` | `esdeStoreAdoptSystems` adopts shared fields only; `esdeSystemsJson`/`esdeStoreSaveSystems` keep launch fields as read; `systemsHealTick` without W8's store-mode skip; `loadSystemsConfig` applies picks, disables on this device a system with no emulator set here (§2.6), and shows a system only on the device through the merged view without writing it to the card's list (§2.3); the two home RetroArch launches (3952, 4150) take the package and cores folder they spell out today (`.app("com.retroarch.aarch64")`, `/data/data/com.retroarch.aarch64/cores/`, 3945-3952 and 4141-4150) from the `frontend: libretro` entry (§2.8) | AS |
| `nano/NanoMenuPS3Folder.cpp` | `retroarchConfigFile()` (969-984) returns the live `retroarch.cfg` on device storage, and the `sys.gammaos.retroarch.cfg_dir` it publishes names that folder, the property's name taken from the `frontend: libretro` entry's `config_prop` (§2.8); the watcher (`retroarchConfigWatchStart`, 989ff), the folder move (1197), `NanoBiosInstall.cpp` 194 and 206, `NanoMenuButtonMap.cpp` 278 and 414 and `NanoSdMove.cpp` 2267 keep calling it | AS |
| `nano/NanoThemeCard.cpp/.h` (new) | the 31-key table and the wallpaper paths relative to the card, the theme card, `theme.json`, the local theme file, the lock, apply and restore, seeding, the ES-DE mirror and the adoption of ES-DE app edits | AS (new file) |
| `nano/NanoMenuEsdeMenu.cpp` | `esdeMenuApplyOption` through `NanoThemeCard` (aspect ratio stays local); theme downloads to `<theme card>/ES-DE/themes` and the migration copy (G14); the theme list (`esdeMenuEnumerateInstalled`, 194) also reads that folder | AS |
| `nano/NanoMenuPS3Menu.cpp` | the bound-row write (12657-12667) and `applyThemeSetting` (12169) through `NanoThemeCard` for the 31 keys; the Home Theme live switch (12690) reused when a card's theme arrives; the prompt and the new Game Settings rows (the Storage Device status, the copy action, §4.1, §4.5) | AS |
| `nano/NanoMenu.cpp` | the start-up theme latch (1535-1600) after `NanoThemeCard` has applied the card's or restored the device's values; a card that mounts later takes the live switch; Quick Resume's two handoffs (3704, 4003) run §5.6's steps before the handoff and its after-run step once RetroArch's process ends; their package and cores folder come from the `frontend: libretro` entry (§2.8) | AS |
| `nano/LibretroRunner.cpp` | the preview's save and system folders (681-689) from RetroArch's live config for the game, not `/data/system/nano_cache` (§5.6) | AS |
| `nano/NanoMenuMusic.cpp` | `loadMusicConfig`/`saveMusicConfig` (107-241): playlists from and to `Thimsy/playlists/` on the library's volume, clash names, `nano_music.json` as the scan cache | AS |
| `nano/NanoMenuOverlay.cpp` | the RetroArch launch (`am start`, 1992-2004): package, activity, extras and cores folder from the `frontend: libretro` definition's `launch.android` entry, and the live `retroarch.cfg` on device storage as `CONFIGFILE` (§5.6) | AS |
| `nano/NanoMenu.h` | members and declarations for the above | AS |

### 8.3 Linux only

- `nano/platform/linux/Launcher.cpp`: no sync code of its own; the shared launch path calls the before and after syncs on both platforms. `argvFor` takes the argv from the definition's `launch.linux` entry (RetroArch's: `{retroarch} -L {core.path} --config {config}/retroarch.cfg --appendconfig {append} {file.path}`), so `kRetroarchPackage` and the written-out argv go, and the append config's keys come from RetroArch's definition (§2.7). A `libretro-core` launch, and an empty `package` (which shipped `systems.json` files use for RetroArch), go to the entry whose definition declares `frontend: libretro` (origin `system` only). The libretro core-file name is definition data, not code (OA-54): each libretro launch entry carries `core_file`, a template with `{core}` (RetroArch's `launch.android` entries `{core}_libretro_android.so`, its `launch.linux` entries `{core}_libretro.so`), and `{core.path}` is the cores folder joined with the filled template. `systems.json`'s `coreSo`, which shipped builds write in the Android form, is read through the `frontend: libretro` definition's `launch.android` template to get `{core}`, then matched to this platform's entry by `core`; a device that writes `coreSo` for a system it adds fills the same template. So today's `coreName` rule goes, and the engine names no core-file form. LO.
- `linux/package/thimsy-data` (or each emulator's package): installs the shipped definitions for RetroArch, PPSSPP and ScummVM in `/usr/share/thimsy/emulators/`. LO.
- `nano/platform/linux/` settings dispatcher (W6-caps keyed table): the new rows, and on a two-slot device the slot-2 choice (§4.8). `platform/linux/DeviceStore.cpp` names the boot card's exFAT partition as the card, or as the device's own storage when slot 2 is set up, and `/run/thimsy/storage-in-use`. `platform/linux/Volumes.cpp` offers one storage device at a time (§4.4). LO.
- `linux/src/thimsy-session`: always publishes `/run/thimsy/unit-serial` at start, from nvmem, empty when there is no chip id (§1); takes a `bind` request for a definition of origin `system` or `index` and releases it when the game's process group ends (§2.7); loop-mounts `Thimsy/PortMaster.img` from the chosen card at `/storage/ports` (or binds the plain folder), makes and grows the image, and unmounts it before the card goes (§2.5). LO.

### 8.4 Data, schemas, docs

- `linux/schema/emu-set.schema.json`, `picks.schema.json`, `theme.schema.json` (new); `linux/schema/emulator-def.schema.json` (new, shared with `user_emulators_plan.md`); fixtures in `linux/tests/fixtures/card/` (a card with two Android sets and one Linux set, a partial set, a damaged `picks.json`, a `theme.json` with an unknown key) and a definition corpus. LO.
- `tools/nano-tree/prefs.json`, `nanotree/prefs.py`, `tests/test_prefs.py`: the `card` field (done); the four wallpaper rows' `card` value (§2.4), added with the code that reads it. The `emu_card_sets` row is not added: OA-56 drops the switch (§4). LO.
- `LIBRARY-FORMAT.md`: section 3's tree; 4.1's theme keys; 4.8 to 4.10 (launch fields kept as read, labels and `emulators.json` legacy); 4.15 to 4.19 rewritten for per-device sets and for OA-52 and OA-53 (shared storage per §2.7, saves beside the ROM and states as RetroArch stores them, no `linux/` folders, links on Linux); §10's "which Android core" question settled by §2.7 (none decides); 4.21 removed; 4.22 per OA-48; new sections for `devices/<id>/`, `picks.json`, `theme.json` and `Thimsy/PortMaster.img`; OA-56's prompt, merged view and separate storage (no `conflicts/`, no `fallback/`); sections 5 to 10. `docs/linux/INTEROP-AUDIT.md`, `linux_handheld_plan.md` §7.2, §7.5, §7.6 (and the save and state folders it names, 786-797 and 891) and `portable_settings_plan.md`: a superseded note. `usb_storage_plan.md` §2 and §3: OA-56's rules (one storage device, the prompt, no fallback merge); `network_storage_plan.md`: a note on the mirror it relied on; `user_emulators_plan.md` §6, D12 and its checklist: OA-56. `docs/linux/research/portmaster.md`: PortMaster on the card (Q22). `docs/linux/IMPLEMENTATION.md`: the new interfaces. `TODO.md`: a link to this plan. LO.

### 8.5 Tests

- **Unit (host):** `NanoEmuDefs_test` (`user_emulators_plan.md` §1a's fields and rules; the shipped definitions reproduce today's `items()`, `raDirKeys` and link lists); pointing (no launch writes a save or state folder per game or core, and RetroArch's in-game saves stay beside the ROM on both platforms; a user's own `savefiles_in_content_dir` `false` in the set is kept, and saves then go to `retroarch/saves/` under the shared root; on Linux each `append` key is put back in the live file as it was before the run (its value restored, or the key removed only when it was absent), after the run and at start after a run cut short, before any hash; a definition with an `append` point and `files.after` `foreground` is refused; a `config_key` entry keeps its shared-root path between launches: a game installed in Vita3K's own UI, firmware installed in Eden's or Azahar's and a save made from ScummVM's own launcher are found at the next Nano launch, on the card and, with `emu_sd` off, on the internal root; `emu_sd` off: ScummVM's `savepath` stays `kScummvmDefSaves` and its saves are found, a user-set `savepath` is left alone, RetroArch's `system_directory` is under `/storage/emulated/0/RetroArch`, nothing waits for a card); a folder the user chose in an emulator, with a card in use: the files the card lacks copied before the key is pointed, a file both hold kept as the card has it, the folder left as it was; Quick Resume's preview reading and writing a core's own files (`scd_U.brm`) in RetroArch's save and system folders; a `link` entry's local folder (set aside by a rename while a card is in use and put back after; a real folder found where a link belongs joins the device's own copy, never the card's, nothing dropped; both platforms); the device's own shared storage (no card in use: the internal root is the shared root, and a save made there stays there and never reaches the card; the card in use again: the card's copy is used and the device's left as it was; a `folder` emulator pointed at its internal root and back, with the set in use's settings written there; `needs_card_to_start` still blocks); `NanoDeviceId_test` (id form and the folder-name rule, refused serials, random fallback, serial wins over cache, pending while `unit-serial` is missing and no random id meanwhile, a fingerprint clash gives the collision id and keeps it with the card out); `NanoEmuSets_test` (the prompt once per attachment and again after a restart, never remembered; "No": nothing on the card read or written; "Yes" on a card with a set: used, the local set byte-identical; "Yes" on a card with none: the local set copied first, `device.json` last; removal: the live files put back from the local set; a power cut with a card set live: put back at start; changes while a card is in use in the card set only, the local set unchanged; the merged view of settings files and picks, the card winning; `.previous` copies on every replace, partial set resumed, damaged `picks.json`, game keys converted for a new volume id, system picks only where they differ from the image defaults, owner id differs: parked and swapped, migration pending with the adopted card out and with another card in: nothing taken, nothing written into a card folder; the copy from a same-platform set and from another platform's, which takes only `cross_platform` files and no picks and lists the rest); systems (a system with no pick and no image default here disabled on this device, enabled by a system pick, the card's `enabled` never written); card-folder files (written from the set before a launch and taken back after it; a missing or empty local copy never written; a run cut short taken back at the next start only while the launch's card is in use and the file matches no other set's copy of it); RetroArch on Android (its live file on device storage with `emu_sd` on and off, passed by the overlay, the home, Quick Resume and the framework's launch; nothing written into `emulator_config/retroarch/` after migration); `NanoEmuSync_test` (new keys, card paths under `devices/`); `NanoThemeCard_test` (seed, show and restore, power cut with the local file left, local file written before the keys, the lock, missing keys, the theme card with store mode off and with the store on internal storage, mirror only when the set is in the store, aspect ratio never written, `Theme` and `ThemeSet` spellings, a wallpaper on the library card written as a card path and one on internal storage kept local, an ES-DE app edit adopted, not adopted while the app runs or when it is the value mirrored before last).
- **Platform:** `platform/linux/tests/deviceidentity_test.cpp` (fake device tree, NUL byte, missing node, `/run` fallback); a firmware unit test of the property order with a fake property source.
- **Host scenarios:** two fake devices sharing one card image (each keeps its own RetroArch config and picks, both show one theme, the card removed and put back, a PC edit wins); single-card Linux: the card in unit A, then in unit B with edits, then back in A (A's settings come back, B's are parked and in B's card set, none of B's in A's set); two units with the same serial (a collision id, two sets); two devices running different RetroArch cores for one game (both use the one save beside the ROM); PPSSPP on Android and Linux sharing `SAVEDATA` and states; a Linux boot card in an Android device (its library used, its Linux set offered for the copy and left byte-identical); Linux with the emulator files on slot 2 (slot 2 pulled: the boot card's own storage used, a save made there stays there; slot 2 back with "Yes": slot 2's copy used, the boot card's left as it was); two storage devices attached (one in use, the other offered only when the first leaves); a card that left during a game (its run's changes reach neither side, Settings says so); PortMaster's image mounted from the emulator-files card when both cards have one; a hand-written definition for a new emulator getting the same set, storage and launch handling as a shipped one.
- **No per-emulator cases:** a lint (`tools/nano-tree/tests/test_no_emulator_cases.py`, new) fails when a shared file this plan adds names a shipped emulator's package, card folder or settings file. Phase 0b's exit check extends it to `NanoRaConfig.cpp/.h`, `platform/linux/Launcher.cpp`, the overlay's RetroArch launch in `NanoMenuOverlay.cpp`, the home launches in `NanoMenuXmb.cpp`, Quick Resume's handoffs in `NanoMenu.cpp` and `retroarchConfigFile()` in `NanoMenuPS3Folder.cpp` once their tables have moved into RetroArch's definition, allowing only the `retroarch_cfg` format, and to the framework's launch once it moves (§2.8). The property's name is no exception: it is the entry's `config_prop`. The core-file name is no exception: it is the definitions' `core_file` (§8.3).
- **Card contract** (`test_card_contract.py`): a Linux visit leaves every other device's set, every label, `emulators.json` and the legacy folders byte-identical; `theme.json` holds only `card: theme` keys.
- **Device:** on the ARC-D, Android and Linux each keep their own set on the one card, and the theme follows both ways (OA-18).
- **Verify list (next build window, the Cube and the ARC-D):** the serial each source gives, on two units of one model where possible; the fingerprint sources and whether the MAC is the factory one; where U-Boot keeps its environment (Linux); which `es_settings.xml` the bundled ES-DE app reads, and which set key 3.5.0 writes; what SeedlessDS's `user` folder holds; Vita3K's `pref-path`, Eden's and Azahar's storage keys and Dolphin's NAND and memory-card keys on the Android builds; whether PPSSPP on Linux follows links; that RetroArch on Android, given a `CONFIGFILE` on device storage, takes `config/` from that file's folder keys; which config file the ES-DE app's RetroArch launch passes; whether RetroArch on Linux writes `--appendconfig` values into the `--config` file at exit; that the Linux kernel config has loop devices and ext4, and that a loop-mounted image on the exFAT partition survives suspend and resume.

### 8.6 Phases

| # | Step | Kind | Size *(guess)* |
|---|---|---|---|
| 0 | `LIBRARY-FORMAT.md` and the other docs, the three schemas and fixtures, `prefs.json`'s `card` field | LO | 2-3 days |
| 0b | Definitions: `user_emulators_plan.md` §1a's fields in `NanoEmuDefs` and the schema, shipped definitions carrying today's tables, the lint | AS + LO | 4-6 days |
| 1 | Device identity: `DeviceIdentity` on three platforms, `NanoDeviceId`, thimsy-session's file | AS + LO | 2-3 days |
| 2 | Per-device picks: rework W8 on `linux-next` (§7), local picks only, systems adoption keeps local launch fields, labels never written, systems with no emulator set disabled per device | AS | 1-1.5 weeks |
| 3 | Emulator sets: `NanoEmuSets`, `NanoEmuSync` generalised, `DeviceStore`, `EmulatorFiles` (moves), the card-folder files, parked sets, the prompt and the set in use (§4), per-device picks on the card (`picks.json`, after phase 2's rework; OA-56, coordinator), the copy action and the rows, the before and after steps, the pointing methods and the device's own shared storage (§2.7), §6.1's migration and question | AS + LO | 2.5-3.5 weeks |
| 3b | RetroArch's live config on device storage: `raLaunchConfig`, `retroarchConfigFile()`, the migration copy, Quick Resume's preview folders; `NanoRetroArchConfig.java` at the next AOSP build | AS + AOSP | 3-5 days |
| 4 | Theme on the card: `NanoThemeCard`, the call sites, the ES-DE mirror, the wallpaper paths, downloads to the card | AS | 1-1.5 weeks |
| 5 | Playlists on the card (OA-48) | AS | 3-5 days |
| 6 | Linux's cards: slot 2's choices (§4.8), PortMaster's image in thimsy-session (§2.5) | LO | 3-4 days |
| 7 | Host scenarios, the card contract checks, the ARC-D round trip at the next build window | AS + LO | 4-5 days |

Total about 8.5 to 12.5 person-weeks *(guess)*, down from 9.5 to 13: the save and state machinery and the RetroArch slot are gone from phase 3, and OA-55 adds RetroArch's move to device storage (3b) and Linux's cards and PortMaster image (6). Phase 2 must land on `linux-next` before it merges into `linux` (OA-46). Phases 0, 0b and 1 can start at once; 0b needs `user_emulators_plan.md` phase 1's loader, or is its first part; 3 depends on 0b and 1; 3b depends on 3, and its framework half waits for an AOSP build; 4 depends on 1 and is independent of 2 and 3; 6 depends on 3.

## 9. Questions for the owner, answered

The owner answered every question on 2026-11-28 (`docs/linux/DECISIONS.md` OA-55). Each line gives the answer; the sections above follow it.

1. **The local theme while a card's is shown.** Answered: separate values: the device keeps its own theme underneath, it comes back when the card leaves, and a change made with a card in changes the card's theme (§4.7).
2. **A switch for the card theme.** Answered: none; the card's theme always applies when a theme card is in (§4.7).
3. **Borderline theme keys.** Answered: a wallpaper image stored on the library card travels with the card's theme as a card-relative path; sounds, `nav_sounds` included, stay local (§2.4).
4. **ES-DE app theme edits.** Answered: both ways: Thimsy writes the four theme keys into `es_settings.xml` and takes the ES-DE app's own changes back, only when the file is newer and the app is not running (§2.4).
5. **ES-DE labels.** Answered: imported once at migration, then never written or read; the ES-DE app and Thimsy keep separate picks (§2.3).
6. **Turning the switch on when the card already has this device's set.** Answered: ask, with "Use the card's" first when the local set is unchanged since install, else "Use this device's"; the replaced set is kept once in `.previous`. *Superseded by OA-56:* "Yes" uses the card's set; the copy action replaces it with the device's own on request (§4.2, §4.5).
7. **Copying another device's set.** Answered: a manual Settings action listing every device's set on the card, of any model; across platforms only emulators whose definitions mark their settings files compatible are copied (coordinator, for audit; §4.5).
8. **The id on the card.** Answered: the platform and the raw chip serial, with the model name beside it in `device.json`; menus show both (§1).
9. **RetroArch's live config on Android.** Answered: on device storage, synced with the device's set on the card, through an AOSP change to `raLaunchConfig` and `NanoRetroArchConfig.java`; the card slot (markers, kept copies, put-back) is dropped (§5.6).
10. **Switch defaults.** Answered: Linux on, the boot card's exFAT game partition being the card, with the mirror in ext4 `/storage`; a Linux boot card works as a game card in an Android device; Linux's slot 2 works like Android's card slot; Android follows `emu_sd` (§4.6, §4.8). *OA-56 adds:* the Linux boot card may also be Android's emulator-files card, and the slot-2 choices become one with the merged view (§4.8).
11. **Clashes.** Answered: the card wins, and the device's version is kept once in `emulator_config/conflicts/<id>/`. For shared storage each losing copy gets its own name and is never overwritten (coordinator, for audit). *Moot under OA-56:* nothing local is overwritten; `conflicts/` is withdrawn (§2.7, §5.1).
12. **Cards shared with older Thimsy releases.** Answered: not designed for: a one-time import at migration, no compatibility floor (§6.3).
13. **Save states.** Answered: stored as RetroArch stores them today, not redirected; this replaces OA-53's per-core folders (§2.7).
14. **Scraper preferences.** Answered: local only, neither written to nor read from the card's `es_settings.xml` (§2.6).
15. **`systems.json`'s shared fields.** Answered: the library fields stay shared on the card, card first; the launch fields are per device; a system with no emulator set on this device is disabled there until the user chooses one (§2.6, §5.7).
16. **Switch off, card holds this device's set.** Answered: the card set is ignored; turning the switch on then asks as in question 6. *Under OA-56:* a device not set up for external storage ignores it; "No" at the prompt does too (§4.1).
17. **Where RetroArch saves live.** Answered: beside the ROM, as today; every core and every device uses that one save (§2.7).
18. **Save states shipped builds left behind.** Answered: nothing to take in: states stay where RetroArch stores them, which is where new builds look (§2.7).
19. **Shared storage while Android's emulator files are on internal storage.** Answered: it stays internal until the user runs Move Emulator Files (§2.7).
20. **Card out, shared storage on the card.** Answered: the emulator starts from an internal fallback; what is written there is merged back when that card returns, and only into that card (coordinator, for audit). *Replaced by OA-56:* the device's own shared storage is used and never merged (§2.7).
21. **User definitions on the card.** Answered: in this device's set on the card with a local mirror; a copy changed on the card is used only after the import screen accepts it (§2.8).
22. **PortMaster's space on RK3566.** Answered: PortMaster moves to the card with the ROMs, portable between Linux devices, in an ext4 image `Thimsy/PortMaster.img` loop-mounted at `/storage/ports` with a plain folder as the fallback (coordinator, for audit); this replaces OA-50 (§2.5).
23. **Pointing on Linux.** Answered: the emulator's own key, else a symbolic link on `/storage`, and a bind mount only for an emulator that refuses links (§2.7).
24. **MAME's `cfg/`.** Answered: shared with the rest of `mame/`; pad controls per device in RetroArch's remaps (§2.7).
25. **A save of another family beside the ROM.** Answered: saves are taken to work across cores, so the save beside the ROM is every core's; there are no families and nothing is listed (§2.7).
26. **RetroArch's loading menus during a Nano launch.** Answered: not hidden: nothing is redirected, so a game loaded from RetroArch's menus saves where RetroArch puts it (§2.7).
27. **A core whose states or saves fail the cross-platform test.** Answered: no separate folders: a state another platform's build cannot read just fails to load (§2.7).
28. **Games of one name in subfolders of one system.** Answered: no `{subdir}` level: each save sits beside its own ROM, so the two games keep two saves (§2.7).
29. **RetroArch started from outside Nano while a Nano run is alive.** Answered: no longer a case: no Nano launch puts a launch value into RetroArch's config (§5.6).

Open since OA-56 (proposed in this revision, for the owner):

30. **A pick for a game or system only on the device, made while a card is in use.** OA-56 sends changes to the card, but `picks.json` keys only the card's games. Proposed: keep it in the card set under its local key, a `picks.schema.json` field added with phase 3; else keep it local (§2.2).
31. **The Linux boot card and the prompt.** It is attached at every start and holds the only library when it is the chosen storage. Proposed: no prompt for it; it is always in use. The prompt is for slot 2 and USB drives (§4.1).
32. **A device not set up for external storage** (Android, `emu_sd` off) with a card holding a library store or a `theme.json`. Proposed: no prompt; the card's set is ignored (Q16); the store setting works as today. Open: whether the card's theme then applies (OA-55 Q2 said always) (§4.1, §4.7).
33. **Two storage devices attached.** Proposed: one in use; at start the one the setting names is asked about first; the other is offered when the first leaves (§4.4).
34. **A card pulled during a game.** Proposed: that run's settings changes are lost (they cannot reach the card and do not go to the device), and Settings says so once (§4.3).

## 10. Review findings (2026-11-27), settled by OA-55

The sixth review round's findings, as OA-55 settles them. Nothing here is implemented.

1. **The home-screen RetroArch launch.** Moot: OA-55 Q9 moves RetroArch's live config to device storage with the framework change to `NanoRetroArchConfig.java` at the next AOSP build, and there is no per-launch copy to hand over (§2.8, §5.6).
2. **An older auto state rolls a shared save back.** Accepted: it is RetroArch's own behaviour (OA-55, §2.7).
3. **Question 26's recommendation accepts an overwrite.** Moot: the save families, the hidden menus and the sweep are dropped (§2.7).
4. **Settings the user chose inside an emulator.** Decided by the coordinator under OA-55, for owner audit: with `emu_sd` on, the user's folder is merged into the shared root before the key is pointed, never dropped (§2.7).
5. **Quick Resume's preview.** Decided by the coordinator under OA-55, for owner audit: the preview runs its core with the save and system folders RetroArch uses (§5.6).
6. **Case-insensitive cards.** Moot: there are no per-core save folders and no scan for older saves (§2.7).
7. **Wording to align.** Fixed in this pass for this plan and `user_emulators_plan.md` §1a: `files.launch_copy`, the save placeholders and the per-launch rule for `config_key` are gone, and every `config_key` keeps its shared-root path. `linux_handheld_plan.md` (786 to 797, 891) and `LIBRARY-FORMAT.md` 4.17 were rewritten on step/w10-oa55; the few `linux_handheld_plan.md` lines that still gave OA-53's save-family and per-core rule (principle 3, the sharing table, questions 10 and 11, the review notes) now carry an OA-55 note.
8. **Coordinator choices added in the OA-55 repair round, for owner audit:** a shared-storage clash is kept under its own name and never overwritten, and a fallback is named by its card id and merged only into that card (both moot under OA-56, §2.7); migration copies RetroArch's `autoconfig/` to the internal root (its left-out folders stay where they are under OA-56, §6.1 step 4); a trailing `.` in a serial is written as `_` (§1); `LIBRARY-FORMAT.md` 1.4 keeps interop Q12's compatibility floor for `names.json`, `index.json` and the labels, since OA-55 Q12 covered the per-device files (plan §9's subject), not those.
