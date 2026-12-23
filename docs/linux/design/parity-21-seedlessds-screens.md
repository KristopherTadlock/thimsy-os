# SeedlessDS: port the app's own screens to Linux
> Part of the Linux parity plan of 2026-12-20 (plan item 21 of 21). The design, reviewed and corrected on 2026-12-21. The thimsy-os side is implemented in this PR (section 11); the screens themselves are code in the owner's SeedlessDS fork, still to write (section 12).

> **Owner decision, 2026-12-20 (Round 2, #138 Q2).** Port SeedlessDS's own app screens to Linux (settings, cheats, multiplayer, RetroAchievements, key map and layout editors), in the owner's fork, split from plan item 17 when too big for one PR. General rule: where Android has a defined behaviour, Linux matches it. Android stays on SeedlessDS 1.0.1 (Q11, `OWNER_DECISIONS_45.md:2231`).

## Problem

On Android, Back over a SeedlessDS game opens SeedlessDS's game menu (`HOTKEYS.md` on linux-next, line 282: "Back opens its menu"; in the app, `BackHandler` sets `Overlay.MENU` unless `disableBackButton`, `EmulatorScreen.kt:228` at the reference commit). From there the user reaches every screen of the app. After plan item 17, the Linux frontend plays games but has no menu and writes no settings file: the user can change only what Nano's rows write.

The screens, as SeedlessDS 1.0.1 has them (reference commit in section 1; paths under `app/src/main/java/com/seedlessds/app/`):

| Screen | Android source | Files and native calls |
|---|---|---|
| Game menu: Resume, Save State, Load State, Reset, Cheats, Settings, Game Settings, Show/Hide Controls, Presets, Achievements, Leaderboards, Help, Close Lid, Exit | `emu/EmulatorScreen.kt` `GameMenu` | `SeedlessCore.reset`, `hinge`, `quit` |
| Save and load states, with slot pictures | `emu/StateMenu.kt` | `stateSave`, `stateLoad`, `snapshotSlot`; `savestates/<rom>_<n>.dss` |
| Settings, global and per game: Video, Screens, On-screen Controls, Physical Controller, Audio, DS System, Saves and States, Advanced, RetroAchievements, Licenses | `emu/SettingsScreen.kt`, model `emu/DsSettings.kt` | `seedless_config<suffix>.xml`, per game `pg<suffix>_<hash>.xml` (section 5), `profiles.xml` (`Profiles.kt`); `applyConfig`, `firmwareUser` |
| Key map editor and mapping info | `emu/KeyMapperScreen.kt`, `emu/KeyMap.kt`, `emu/MappingInfoScreen.kt` | `keymap.xml`: `k_0..k_11`, `s_1..s_9`, profiles `p1_`/`p2_`, `_KeyMapId`, `_KeyMapVer` 2; one key per binding (`KeyMap.assign`) |
| Cheats: database folders, custom codes | `emu/CheatsScreen.kt` | core API `nds_cheat_*` (`core/include/seedlessds/nds.h:141-162`); `usrcheat.dat` in the system folder (`core/src/cart/backup.c:20`); per game `cheats/<game>.cht` (`core/src/util/str.c:140`) |
| Layout: Screens settings, in-game Edit Controls (move and scale each screen and control, hide controls), Presets | `SettingsScreen.kt` `ScreenSettings`, `EmulatorScreen.kt` (edit mode), `emu/ControlLayout.kt`, `emu/PresetsScreen.kt`, `emu/SinglePanelPresets.kt` | `ctrl_layout.xml`: `top_scale`, `top_offx`, `top_offy`, `bot_*`, `<id>_x/_y/_s`, `hidden` (`ControlLayout.kt`) |
| RetroAchievements: login and toggles, achievements, leaderboards, in-game pop-ups | `SettingsScreen.kt` `RaCategory`, `emu/AchievementsScreen.kt`, `emu/LeaderboardsScreen.kt`, `ra/RetroAchievements.kt` | `ra_settings.xml`; token in `EncryptedSharedPreferences` `ra_creds`; client `app/src/main/cpp/ra_client.c` over rcheevos, HTTP through OkHttp |
| Multiplayer Wi-Fi (a Settings row) | `SettingsScreen.kt:210-218` | 1.0.1 has no multiplayer: the row opens a dialog, `R.string.settings_the_emulator_does_not_support_local` (section 7) |
| System tools: BIOS status and install, data export | `emu/SystemToolsScreen.kt` | Android file pickers |
| Help, Licenses | `emu/HelpScreen.kt`, `emu/LicensesScreen.kt` | `assets/licenses` |
| The controller model of every screen | `emu/MenuKeyRouter.kt`, `emu/MenuCursor.kt` (`RowCursorHost`) | section 3 |

Not screens of a running game, so not ported: the library and box art (`LibraryScreen.kt`, `BoxArt.kt`: Nano is the library), launch intro, external display and fold presentation (`ExternalDisplay.kt`, `Fold*.kt`; Dual Screen stays out, plan item 17), `PhantomActivity.kt`, `GamePanelActivity.kt`, and 1.0.4's layout editor (`layouteditor/`).

The owner's fork, `KristopherTadlock/SeedlessDS` at 437c7f8, is SeedlessDS 1.0.4 (versionCode 115) and carries no tags; Android ships 1.0.1 (versionCode 111), and Nano writes SeedlessDS's layout files only for 1.0.1 because "1.0.4 (115) changed its layout system" (`nano/NanoDsLayout.h`, `kSeedlessVersionCode = 111`).

## Goal

Over a SeedlessDS game on the RG ARC-D and ARC-S, the user opens SeedlessDS's game menu and uses its screens as on Android 1.0.1, with a controller, reading and writing the same settings files, so a setting, a key map, a cheat or a layout made on one build is the same on the other, and Nano's readers and writers see it.

## Scope

- In the SeedlessDS app fork, `linux/ui/`: the game menu, state screens, settings (global and per game, profiles), key map editor and mapping info, cheats, layout (Screens settings, Edit Controls, single-panel presets), RetroAchievements (settings, lists, pop-ups), the Multiplayer Wi-Fi row as 1.0.1 has it (section 7), system tools (BIOS status), help and licences; the in-game layer (on-screen controls on touch devices, RetroAchievements pop-ups).
- The way in, in thimsy-os: one data-driven Quick Menu row, the profile keys that ask for it, and padd's request that runs the game's menu action (section 4; implemented, section 11).
- Records: `PARITY.md` rows and `DECISIONS.md` entries for every difference (section 10).

## Not in scope

- The 1.0.4 layout editor (`layouteditor/`, `layout_profiles`): Android stays on 1.0.1, whose layout model Nano writes; a 1.0.4 layout would be left alone by Nano and not shown on Android.
- On-screen controls on the ARC-S (no touchscreen); external display and dual-panel presets.
- System tools' BIOS install and data export: Nano's Install Your Own BIOS Files fills the system folder (plan item 17), and the data folder is already on the card. The screen shows BIOS status only.
- Rows whose backend is Android only (alternate app icon, box art, library behaviour, Disable Back Button, microphone permission): hidden, as plan item 6 does for Nano's rows, and listed in `PARITY.md` (PA-282).
- Local multiplayer over Wi-Fi Direct: not in 1.0.1 (section 7, Open question 3).

## Proposed fix

### 1. Reference version

Each screen follows SeedlessDS 1.0.1 as Android ships it: **`SapphireRhodonite/SeedlessDS` commit `3bd4645d1a` ("Release core 1.0.1 with compatibility fixes and GPL licensing"; `app/build.gradle.kts`: versionCode 111, versionName "1.0.1")**. Upstream's tag `1.0.1` (cb801966f6) is not that source: it still says versionCode 110 and versionName "1.0.0", and lacks `LicensesScreen.kt` and the licence assets, which come with 3bd4645d1a, the first commit after the tag. Step 1's diff and every fixture are made against 3bd4645d1a, and `linux/ui/README.md` records its full sha (`3bd4645d1a5c9dacb2a485eadbb1089de44a0c73`). Plan item 17 (#138), whose frontend says "checked against tag 1.0.1", makes the same correction.

The first implementation step diffs each screen in the table against 3bd4645d1a and records the result in `linux/ui/README.md`. A screen or row that writes a file Nano reads or writes (`keymap.xml`, `seedless_config*.xml`, `pg*.xml`, `ctrl_layout.xml`, `profiles.xml`) follows 1.0.1 exactly. Nothing newer than 1.0.1 is ported unless the owner answers otherwise (Open question 3).

### 2. UI toolkit and drawing

- Dear ImGui (MIT), pinned at 1.92 or later as a submodule `linux/third_party/imgui`, with its SDL2 platform backend and its OpenGL renderer built for GLES2 (`IMGUI_IMPL_OPENGL_ES2`). It draws into item 17's GLES2 context after the game picture, through item 17's `ui_open()`/`ui_frame()` seam. No second window, no second GL context.
- One C++ file per screen in `linux/ui/`, over plain models in `linux/ui/model/` (prefs, key map, settings, profiles, control layout, menu cursor, cheats, RA) that hold no ImGui state, so the models are tested headless.
- Strings come from the app's `res/values/strings.xml` and `res/values-zh/strings.xml`, turned into a table at build time (`linux/tools/strings_gen.py`), so the wording is the app's. The language: the `zh` strings when `LANG` starts with `zh`, otherwise the default values. Nano's launcher sets `LANG` from `persist.sys.locale` for every game (`nano/platform/linux/Launcher.cpp`, the `LANG` and `LANGUAGE` entries).
- Fonts: the app's `res/font/manrope.ttf` and `space_grotesk.ttf` (OFL-1.1) first, then `/usr/share/fonts/thimsy/NotoSansCJK-Regular.ttc` merged as a fallback (the image ships it, `linux/package/thimsy-fonts`; the same family Android falls back to). ImGui 1.92's dynamic font atlas rasterises glyphs on first use, so the `zh` strings, cheat names from `usrcheat.dat` (largely Japanese and Chinese), RetroAchievements titles from the server, and ROM names all draw, with no build-time glyph list. The package depends on `thimsy-fonts`.
- Look: the app's colours (`emu/SeedlessColors.kt`) and spacing, with rows, groups and category cards; not a pixel copy of Compose.

### 3. Controller-first input: the app's own controller model

The app has its own controller model, the same in 1.0.1 and 1.0.4: `MenuKeyRouter.kt` and `MenuCursor.kt`/`RowCursorHost`. It is ported as a plain model, `linux/ui/model/menu_cursor.{h,cpp}`, and ImGui's own gamepad navigation stays off (`ImGuiConfigFlags_NavEnableGamepad` not set). The screens draw the selected row from the model's index.

- **Keys.** Accept is `KEYCODE_BUTTON_A`, `DPAD_CENTER`, `ENTER` or `NUMPAD_ENTER`; cancel is `BUTTON_B` or `BACK`; `BUTTON_L1`/`PAGE_UP` and `BUTTON_R1`/`PAGE_DOWN` switch tabs and categories; the D-pad moves. There is no Start key: Start does nothing in the menus, as on Android.
- **Stick and hat.** Edge-triggered with a 0.5 dead zone (`dispatchAxes`): a move fires once when the axis crosses 0.5 and again only after it returns inside.
- **Cursor.** A clamped index over `count` rows in `columns` (no wrap), whose row is scrolled to the centre; shortcut keys as `RowCursorHost` has them.
- **Buttons by position.** The model is fed Android key codes from item 17's key table (the same evdev-to-Android table the game's input uses), so each button works by the same position as in the game, with ABXY Swap applied for player 1 as for the game.
- **The pause.** While any screen is up (1.0.1's `emulationBlocked = overlay != NONE`, `EmulatorScreen.kt:191-192`), the frontend pauses the core and its audio as `EmulatorActivity.refreshPauseState` does (`SeedlessCore.pause(1)` for any overlay, `EmulatorActivity.kt:73-77` at 3bd4645d1a, reached through `onMenuVisibilityChange`), releases every one of the 16 DS buttons the moment the menu opens (`glView.setButton(b, false)`), and sends pad keys only to the menu cursor model: no DS keys and no `s_` shortcuts reach the core while a screen is up. Thimsy Keys' F2, F4 and F6 do nothing then either.
- **Touch (ARC-D).** Touch acts as a pointer (SDL touch to ImGui mouse); Edit Controls drags screens and controls with a finger, as on Android.
- **Text** (cheat names and codes, firmware nickname, RetroAchievements user): `SDL_StartTextInput` reaches Nano's on-screen keyboard through Thimsy SDL and the plane hook (CU-KEYBOARD-2; `libthimsy-plane/include/thimsy/plane.h`). The RetroAchievements password calls `thimsy_plane_osk_open(THIMSY_PLANE_OSK_PASSWORD)` (looked up with `dlsym`), polls `thimsy_plane_osk_poll` each frame and calls `thimsy_plane_osk_close` when the screen leaves, so Nano masks it. The keyboard is a Nano overlay, so the one-overlay rule applies to it unchanged.
- **Key map editor.** "Press a button" capture reads the pad and stores the Android key code item 17's table gives that control, so `keymap.xml` stays in Android key codes. `assign` clears the key from every other DS button (set to -1) and removes it from every other shortcut, as `KeyMap.assign` does.

### 4. How the screens are reached

- **Back opens the menu, as on Android.** The frontend opens the game menu, and inside a screen goes back one level, on Android `KEYCODE_BACK` (what item 17's table maps padd's Back code to: on a device with a separate Back key padd emits it on Thimsy Gamepad, `ChordAction::Kind::Back`) and on `KEYCODE_ESCAPE` (111). This applies only when `keymap.xml` does not bind that code to a DS button or a shortcut: 1.0.1's `dispatchKeyEvent` checks `dsForKey` and `specialForKey` before anything else (`EmulatorActivity.kt:584`), and the frontend keeps that order.
- **Quick Menu row "SeedlessDS Menu"** (implemented, section 11). The RG ARC has no Back button (`linux/board/rk3566/devices/anbernic-rg-arc-d.json`: the home key is `BTN_MODE`, Nano's Quick Menu button), so the Quick Menu over a SeedlessDS game gets one row, "SeedlessDS Menu" (`"%s Menu"` with the profile's name, translated). It goes **right after the Button Map row** (after Power) in `NanoMenu::buildQuickMenuItems`, so the cursor still lands on the row after Close Game (D11's landing row; `OWNER_DECISIONS_45.md` wiibmap53-8 put Button Map after Power for the same reason). It is data-driven: it shows only where Close shows, over a game, when the focused app's hotkey profile says `"menu_row": true` and has a `menu` action (`nano/NanoQuickEmuMenu.h`). No Android profile sets it (`linux/tools/hotkey_profiles.py` refuses it in a shared profile), and the firmware's GameMenu seam says it cannot run the action, so Android's Quick Menu is unchanged.
- **What the row does.** As the Button Map row does, the Quick Menu closes first (one overlay at a time) and the game resumes; then the seam asks for the action: on Linux Nano gives its intercept lease back (`intercept off`) and sends `action menu` on the same tap connection (`nanoseam::runGameMenuAction`, `LinuxInputPolicy::requestGameAction`). padd accepts only `action menu` (`padd_settings.d/router.inc` `kTapActionRequest`; `Router::tapRequest`) and runs the profile's `menu` action kThawNs (500 ms) after intercept went off (`HotkeyRouter::runAfterThaw`), so the key reaches the resumed game, not a paused one. While another lease still holds the menu it waits for that to go, then for the thaw.
- **The profile.** `mods/hotkeys/linux/seedlessds.json` (plan item 17 creates it) gains `"actions": {"menu": {"driver": "key", "key": "ESCAPE"}}` and `"menu_row": true`. Escape is what the frontend reads as Back. padd also runs this `menu` action when no Nano menu reaches the game (`Chords::summon`, `ChordAction::Kind::Menu`, `Router.cpp`'s `hot_.run("menu")`), which gives a way in if Nano's overlay is down.
- **No new chord.** The Function button, Function + Start, Function + the Button Map Button and the hotkey chords keep their meaning. On the ARC-D, the on-screen controls' menu button (control id `menu`, `ControlLayout.kt`) also opens it, as on Android.
- **Not a Nano overlay.** The SeedlessDS menu is the game's own picture: the Function button opens the Quick Menu over it as over any game, and closing the Quick Menu returns to it.

### 5. Settings files shared with Android

- Folder `/storage/.config/seedlessds/shared_prefs/` (item 17). Written: `keymap.xml`, `seedless_config.xml` and its profile variants, `pg<suffix>_<hash>.xml`, `profiles.xml`, `ctrl_layout.xml`, `ra_settings.xml`. Format: SharedPreferences XML as Android writes it (`<?xml ... standalone='yes' ?>`, `<map>`, typed entries: int, long, float, boolean, string and string set; `ctrl_layout`'s `hidden` and `profiles`' `_list` are string sets), written to a temporary file and renamed. Fixture tests compare the output with files written by the Android app.
- **The per-game game key.** `pg<suffix>_<hash>.xml`'s hash is Java's `String.hashCode` of the game key, and the game key is the ROM file name without its folder and extension (1.0.1's `gameBase`: the display name without its extension, which for a file launch is the file name), hashed over UTF-16 code units. Nano already computes exactly this (`javaHash`, `seedlessPerGameName` in `nano/NanoDsLayout.cpp`). Shared test vectors (ASCII, a Japanese name, an astral-plane character) are in `nano/test/unit/NanoDsLayout_test.cpp` (implemented), and the fork's prefs test uses the same expected names, so per-game settings cross between Android and Linux for any name.
- Profiles: `_current`, `_list`; a profile's file suffix is `"__" + hash(name)` (none for Default), its user folder `"p" + hash`.
- Cheats and states are the core's files (`cheats/*.cht`, `savestates/*.dss`) and are already shared.
- RetroAchievements: the user name and token (never the password) go in `ra_token`, mode 0600, Linux only; Android keeps its encrypted store, so a card move needs a new login on the other build (PA-281).
- Nano's own-layout rule works unchanged: a change made in Edit Controls or the Screens settings differs from what Nano recorded (`nanoowned::fileRecord`), so Nano stops writing that layout and Screen Layout shows "Emulator's Own". The Button Map reads the edited `keymap.xml` at its next open.
- Nano provisions SeedlessDS's files only before a launch, never while the game runs (plan item 17), so the screens and Nano never write the same file at once.

### 6. The in-game layer and RetroAchievements

- **On-screen controls (touch devices, `touch.present`).** 1.0.1 draws its controls over the game by default (`hideControlsWithGamepad` defaults to false, `DsSettings.kt:47`; the menu's Show/Hide Controls row). The frontend draws them with `ctrl_layout.xml`'s positions and scales and the app's control art, as 1.0.1 does, in one batched GLES2 pass, only while they are visible, and hit-tests them from SDL's touch events. `_HideControlsWithGamepad` hides them while the built-in pad is used; Android's default keeps them shown (Open question 4). The ARC-S has no touchscreen and draws none.
- **RetroAchievements pop-ups and trackers** (unlock, progress, leaderboard trackers, rich presence) draw over the game without pausing it, in a small persistent ImGui context that draws only while one is visible and costs nothing otherwise; the unlock sound plays through SDL audio.
- **No added per-frame cost.** Neither layer draws anything while nothing is visible; device check 11 measures frame time with and without the controls layer on the ARC-D.
- **The client.** `linux/ra/`: the app's `ra_client.c` with its JNI calls replaced by a C callback struct, and an HTTP transport (`http_curl.c`) on libcurl (in the image: `userland.fragment`, with CA certificates) on a worker thread. rcheevos comes from the app fork's submodule. `ra_settings.xml` goes through the prefs model; the token file is `ra_token` at 0600.
- Needs a network: the ARC-S has no Wi-Fi (its device card's note, a guess from Anbernic's specification), so there the login says no network, as Android does offline.

### 7. Multiplayer: as 1.0.1 has it

SeedlessDS 1.0.1 (versionCode 111, the version Android ships) has no local multiplayer: there is no `Multiplayer*.kt` and no `GuestTitlePicker` at 3bd4645d1a, and its Settings row "Multiplayer Wi-Fi" only opens a dialog saying the emulator does not support local multiplayer (`R.string.settings_the_emulator_does_not_support_local`, `SettingsScreen.kt:210-218`). Multiplayer first appears in 7f11ccc8bf (1.0.2). So Android Thimsy has no multiplayer, and by the Linux = Android rule the Linux port has none either: the frontend ports 1.0.1's row and its dialog (Open question 3, default (a)). Nothing for Wi-Fi Direct is added to thimsy-os: no root P2P helper, no `BR2_PACKAGE_WPA_SUPPLICANT_P2P`, no DHCP server and no socket rule.

If the owner chooses (b) instead (multiplayer from the fork's HEAD as a Linux-only addition), the pieces are, exactly:

- Fork: `linux/p2p/seedlessds-p2p.c`, run as root, speaking `wpa_supplicant`'s control socket (`P2P_FIND`, `P2P_SERVICE_ADD` with the DNS-SD records `MultiplayerDirectNetwork.kt` advertises, `P2P_GROUP_ADD`, `P2P_CONNECT`); `udhcpd` as group owner, `udhcpc` as client; a fixed command parser on `/run/seedlessds/p2p.sock` that refuses any peer whose `SO_PEERCRED` uid is not nano's (1000; games run as user nano through `dropToUser`, `Privileges.h`); the multiplayer screens from HEAD with HEAD's pause exception (`menuPaused = menuOpen && !MultiplayerSession.active`, `EmulatorActivity.kt:91` at 437c7f8); tests for the parser.
- thimsy-os: `CONFIG_UDHCPD=y` in `linux/board/common/busybox.fragment` (today only `CONFIG_UDHCPC`); `BR2_PACKAGE_WPA_SUPPLICANT_P2P=y` in `userland.fragment`; `p2p_disabled=0`, `device_name` and `config_methods` in the `wpa_supplicant.conf` that `D30net` writes (it starts `wpa_supplicant` only while `persist.thimsy.wifi.enabled=1`); a deferred init script installed by `linux/package/seedlessds` that starts the helper only while Wi-Fi is on and makes `/run/seedlessds` root:nano 0750 with the socket 0660; `test_defconfig.py` for the P2P option and a test for the init script; PA-283 becomes "Linux only".
- Cross-play then works only with Android devices running SeedlessDS 1.0.2 or later, not with Thimsy's Android build.

### 8. Low memory

The ARC-S (1 GB) is a low-memory device (MemTotal 1.3 GB or less, Round 2). The menu's ImGui context, its font atlas and the screen models are created when the menu opens and freed when it closes, so a game played without the menu pays nothing. The RetroAchievements pop-up context (section 6) is the only one kept, and only while logged in; it draws nothing while no pop-up is up.

### 9. Where the code lives

All screens, models, the in-game layer and the RA transport are in the app fork under `linux/`. thimsy-os has no SeedlessDS source; it changes only: the Quick Menu row (`nano/NanoQuickEmuMenu.h`, `NanoMenuPS3Menu.cpp`), the GameMenu seam (`nano/platform/seams/GameMenu.h` and its three platforms), padd's `action menu` request, `hotkey_profiles.py`'s `menu_row`, the SeedlessDS profile's two keys, and the package (pin, licence, `thimsy-fonts` dependency).

### 10. Records

- `PARITY.md`: PA-280 (the Quick Menu's SeedlessDS Menu row, Linux only because the ARC has no Back button), PA-281 (the RetroAchievements token in a 0600 file, not Android's encrypted store), PA-282 (the Android-only rows hidden), PA-283 (multiplayer: matches 1.0.1's "not supported" under default (a)).
- `DECISIONS.md`: CU-SEEDLESS-SCREENS-1 (the reference commit), -2 (the way in: the row, the seam, padd's request), -3 (the menu-cursor port and the pause), -4 (the font fallback and the language), -5 (the token store), -6 (the per-game game key), -7 (multiplayer as 1.0.1).

### 11. Implemented in thimsy-os (this PR)

- `nano/NanoQuickEmuMenu.h` (pure, Apache-2.0): `emuMenuProfile`, `emuMenuRowShown`, `emuMenuName`; `nano/test/unit/NanoQuickEmuMenu_test.cpp` (registered in `nano/build/sources.txt` [test-unit]; Android.bp's `test/unit/*_test.cpp` glob builds it).
- `NanoMenuPS3Menu.cpp`: `QA_EMU_MENU`, the row after Button Map with the label `trDyn("%s Menu")` (translated in all 21 languages), `NanoMenu::emuMenuRowShown` and `NanoMenu::emuMenuOpenFromQuickMenu` (the Button Map row's close sequence, then `overlayResume`, then the seam; a game gone under the menu is not asked).
- Seam `nano/platform/seams/GameMenu.h`: `gameMenuActionPresent()` and `runGameMenuAction()`. Firmware: false (the row never shows; logs). Linux: `LinuxInputPolicy::requestGameAction` (the lease given back, then `action menu`, on one connection; the standby connection kept; a new connection when none). Host: records `game-menu menu`. Registered in `nano/build/sources.d/seedless-menu.txt`; `nano/platform/linux/tests/gamemenu_test.cpp` (`mk.d/seedless-menu.mk`).
- thimsy-padd: `kTapActionRequest` in `libthimsy/include/thimsy/padd_settings.d/router.inc`, `Router::tapRequest`'s `action menu` branch, `HotkeyRouter::runAfterThaw`; tests in `hotkey_router_test.cpp`, `router_lease_test.cpp`, `protocol_tables_test.cpp`, and the replay trace `action-menu.trace`. `overlay.md` 5.5 lists the request.
- `linux/tools/hotkey_profiles.py`: `menu_row` (a boolean, only with a `menu` action, never in a shared profile), with tests and `mods/hotkeys/linux/README.md`.
- The host scenario `nano/test/host/scenarios/overlay_emu_menu.jsonl` (played in CI since 2026-12-22 (`tests/run.sh scenarios`, `host-tests.yml`'s "Host scenarios")).
- The shared per-game name vectors in `NanoDsLayout_test.cpp`.

### 12. Still to do

- **After #138 (plan item 17) lands:** `mods/hotkeys/linux/seedlessds.json` gains `"menu": {"driver": "key", "key": "ESCAPE"}` and `"menu_row": true`, with a `test_hotkey_profiles.py` case that the shipped SeedlessDS profile has both; `linux/package/seedlessds` gets the pin bump for 21a and 21b, `SEEDLESSDS_LICENSE` adds "MIT (Dear ImGui), OFL-1.1 (Manrope, Space Grotesk)", its dependencies add `thimsy-fonts`, and `test_packages.py` and `lint_packages.py` follow.
- **21a, in the app fork** (models first): `linux/ui/model/` from 3bd4645d1a: `prefs.{h,cpp}` (the SharedPreferences reader and writer, temporary file and rename), `keymap` (`k_`/`p1_k_`/`p2_k_` and `s_` prefixes, `_KeyMapId` clamped to 0-2, the migration that drops every `k_` below `_KeyMapVer` 2, `assign` as `KeyMap.assign`), `settings` (`DsSettings.readFrom` and `writeDiff`; a per-game file holds only the differences plus `_HasPerGame`; `clearPerGame`), `profiles`, `control_layout` (ids `dpad`, `face`, `lbtn`, `rbtn`, `startselect`, `menu`, `extra`, with `_x`/`_y`/`_s`, `top_*`/`bot_*`, `hidden`), `menu_cursor` (section 3). Then `linux/third_party/imgui` (1.92 or later), `linux/tools/strings_gen.py`, `linux/ui/font.cpp`, one file per screen (game menu, state menu with slot pictures, settings with the hidden-row table, key map with capture, mapping info, system tools, help, licences, the Multiplayer Wi-Fi dialog), `linux/ui/ui.cpp` implementing item 17's `ui_open()`/`ui_frame()` (create the context on open and free it on close; pause the core and audio; release the 16 DS buttons; feed `menu_cursor`; Escape and Back as Back), `linux/CMakeLists.txt` targets, ctest registration and the fork's Linux CI job. Tests: fixture round trips against files the Android app wrote; assign and clear for profiles 0 to 2; the per-game name vectors shared with Nano; the menu cursor (accept, cancel, tab, clamp at both ends, the stick's edge trigger); Escape and Back open the menu unless `keymap.xml` binds them; headless screen tests with ImGui's null backend and scripted keys (open, change a setting, back out, file changed).
- **21b, in the app fork:** `linux/ui/model/cheats` over `nds_cheat_*` with paging for `usrcheat.dat`, and the cheats screen; `edit_controls.cpp` and `presets.cpp` writing `ctrl_layout.xml` and `seedless_config*.xml` as 1.0.1 does; the in-game layer (section 6); `linux/ra/ra_client.c` with the callback struct and `http_curl.c`; `ra_settings.xml` and `ra_token`; the password through the plane keyboard; pop-ups and trackers. Tests: the cheat model over a stub; the RA client against a local fake server (login, token resume, unlock).
- **The owner's questions** below, and the device checks.

## Dependencies

- Plan item 17 (SeedlessDS on Linux, #138): the frontend, its `ui_open()`/`ui_frame()` seam, the package, the key code table, the path seam and `mods/hotkeys/linux/seedlessds.json`. Lands first. Its "checked against tag 1.0.1" changes to commit 3bd4645d1a (section 1).
- SYNC54 (on linux-next): the Quick Menu's Button Map row and landing row, and `NanoDsLayout`'s per-game names, which this item builds on.
- Plan item 6 (hide rows with no backend): the same rule for SeedlessDS's Android-only rows.
- Plan item 3 (light profile emulators): SeedlessDS is the DS default.
- Low-memory rule (Round 2): the memory budget on the ARC-S.

## Risks

- The fork's screens are 1.0.4's; porting a 1.0.4 row that writes a key 1.0.1 reads differently would break Nano's writer or Android. Step 1's diff against 3bd4645d1a and the fixture tests guard it.
- RetroAchievements token in a plain file on the card's data partition (PA-281).
- Long lists (the cheat database) need paging to stay fast on the RK3566.
- The 500 ms thaw before the menu action is padd's existing wait after a menu closes (HOTKEYS.md); a game that takes longer to resume would get Escape while still paused. Device check 1 times it.
- Two writers of `keymap.xml` (the editor, Nano's provisioning): safe only while provisioning never runs during a game. *(Checked, and one gap closed: CU-SEEDLESS-LINUX-9.)*

## Testing

### Host

- thimsy-os (implemented): `nano/test/unit/NanoQuickEmuMenu_test.cpp` (shown over a SeedlessDS game with `menu_row`; hidden over a RetroArch game, at the home, over an app, for the fallback, with `menu_row` false or not a boolean, without a menu action or with `none`; the landing row unchanged; Android's shipped profiles never show it); `NanoDsLayout_test.cpp` (per-game name vectors); `nano/platform/linux/tests/gamemenu_test.cpp` (the lease, then `action menu`, on one connection; the standby connection kept; no padd; no policy); thimsy-padd's `hotkey_router_test`, `router_lease_test`, `protocol_tables_test` and `action-menu.trace` (refused names; the action after the thaw; waiting under another lease; dropped by another launch); `linux/tests/test_hotkey_profiles.py` (`menu_row` rules); the host scenario `overlay_emu_menu.jsonl`.
- App fork, `linux/tests/` (ctest, the fork's Linux job): the cases listed under 21a and 21b in section 12, and the hidden-row table and the string table generation.

### Device (RG ARC-D / ARC-S)

1. Quick Menu over a SeedlessDS game shows SeedlessDS Menu after Power and Button Map, and the cursor still lands on Power; the row closes the Quick Menu and the game menu opens about half a second later, with the game paused; over a RetroArch game the row is absent.
2. Every game menu row works with the pad only; A accepts, B backs out of each screen and closes the menu at its top, L1/R1 switch tabs, the stick moves one row per push; Start does nothing in the menus.
3. A setting changed in Settings (global and Game Settings) applies at once or at the next start as on Android, and the XML matches the Android app's for the same change.
4. Key map: rebind A, then Nano's Button Map shows the new binding; Function + R1 still saves.
5. Edit Controls: move the bottom screen; Nano's Screen Layout shows "Emulator's Own"; picking a layout in Nano hands it back.
6. Cheats: enable a database cheat (a Japanese name draws) and add a custom code with Nano's keyboard; both survive a restart.
7. ARC-D: RetroAchievements login (password masked), an unlock pop-up, the achievement list.
8. ARC-S: opening and closing the menu ten times leaves resident memory where it started (within 2 MB).
9. Settings > Multiplayer Wi-Fi shows 1.0.1's "not supported" dialog (under default (a)).
10. A card moved to an Android device keeps the key map, settings (per-game ones included, for a game with a Japanese name), layout and cheats.
11. ARC-D: frame time in a 3D game with the on-screen controls shown and hidden; with them hidden, no difference against item 17's frontend.
12. With the Chinese system language, the menus show the `zh` strings in Noto Sans CJK.

## Acceptance criteria

- [x] thimsy-os: the Quick Menu row, the GameMenu seam, padd's `action menu` and `hotkey_profiles.py`'s `menu_row`, with their tests (section 11).
- [x] `PARITY.md` PA-280 to PA-283 and `DECISIONS.md` CU-SEEDLESS-SCREENS-1 to -7 recorded.
- [x] `mods/hotkeys/linux/seedlessds.json` has the `menu` action and `menu_row` (batch parity-3).
- [x] The fork's `linux/ui` and `linux/ra` exist with tests passing in its Linux job; `linux/ui/README.md` records the diff against 3bd4645d1a. *(2026-12-22, the fork's #3.)*
- [x] thimsy-os has no SeedlessDS source; the package pin, licence and `thimsy-fonts` dependency follow the fork. *(CU-SEEDLESS-PIN-6.)*
- [x] Every file the screens write parses in the Android app's format (fixture tests, in the fork).
- [ ] The Quick Menu row is absent on Android and over every non-SeedlessDS game (host tests pass in CI; device check 1).
- [ ] Device checks 1 to 12 pass.

## Success criteria

- A Linux user can do everything Android's SeedlessDS 1.0.1 menu offers over a game (settings, per-game settings, key map, cheats, layout, RetroAchievements) without a touchscreen, with the same buttons as on Android; Multiplayer Wi-Fi says what it says on Android.
- Settings, key maps, layouts and cheats move between Android and Linux on the same card.

## Open questions

1. **The way in.** Android uses Back, which the ARC lacks. Options: (a) a Quick Menu row; (b) a new chord, Function + the right face button (A), which no hotkey uses today; (c) both. Default: (a), implemented. Recommendation: (a), since it adds no chord to learn or clash with, works with Universal Hotkeys off, and follows the Button Map row's one-overlay rule. The cursor does not land on the row when it shows; say so if it should.
2. **Same-network multiplayer rooms.** Only if Open question 3 is (b) and the ARC-D's Wi-Fi driver has no P2P. Options: hide Multiplayer there, or add same-network rooms through the core's `seedless_mp_start`, Linux to Linux only. Default: hide.
3. **Multiplayer.** Android ships 1.0.1, which has none. Options: (a) match Android: port 1.0.1's row and its "not supported" dialog, and add no Wi-Fi Direct pieces; (b) keep multiplayer as a Linux-only addition from the fork's HEAD (section 7's list), recorded in `PARITY.md`, with HEAD's multiplayer pause exception, cross-play limited to Android devices on SeedlessDS 1.0.2 or later. Default: (a), per the Linux = Android rule.
4. **On-screen controls with the built-in pad.** Android 1.0.1 shows them by default (`hideControlsWithGamepad` false). Options: (a) the same on the ARC-D; (b) hidden while the built-in pad is used. Default: (a), as Android.
