# SeedlessDS: port the app's own screens to Linux
> Design only. Part of the Linux parity plan of 2026-12-20 (plan item 21 of 21). No code in this PR yet.

> **Owner decision, 2026-12-20 (Round 2, #138 Q2).** Port SeedlessDS's own app screens to Linux (settings, cheats, multiplayer, RetroAchievements, key map and layout editors), in the owner's fork, split from plan item 17 when too big for one PR. General rule: where Android has a defined behaviour, Linux matches it. Android stays on SeedlessDS 1.0.1 (Q11, `OWNER_DECISIONS_45.md:2231`).

## Problem

On Android, Back over a SeedlessDS game opens SeedlessDS's game menu (`HOTKEYS.md:261`: "Back opens its menu"; `EmulatorScreen.kt:397`, `BackHandler` sets `Overlay.MENU` unless `disableBackButton`). From there the user reaches every screen of the app. After plan item 17, the Linux frontend plays games but has no menu and writes no settings file: the user can change only what Nano's rows write.

The screens, as the app fork has them (`KristopherTadlock/SeedlessDS` at 437c7f8, `app/src/main/java/com/seedlessds/app/`; Overlay list `emu/EmulatorScreen.kt:142`, wiring `:564-655`):

| Screen | Android source | Files and native calls |
|---|---|---|
| Game menu: Resume, Save State, Load State, Reset, Cheats, Settings, Game Settings, Show/Hide Controls, Presets, Achievements, Leaderboards, Help, Close Lid, Exit | `emu/EmulatorScreen.kt:864` `GameMenu` | `SeedlessCore.reset`, `hinge`, `quit` |
| Save and load states, with slot pictures | `emu/StateMenu.kt` | `stateSave`, `stateLoad`, `snapshotSlot`; `savestates/<rom>_<n>.dss` |
| Settings, global and per game: Video, Screens, On-screen Controls, Physical Controller, Audio, DS System, Saves and States, Advanced, RetroAchievements, Licenses | `emu/SettingsScreen.kt:126-137`, model `emu/DsSettings.kt:170-236` | `seedless_config<suffix>.xml`, per game `pg<suffix>_<gameKey.hashCode()>.xml` (`DsSettings.kt:206-209`), `profiles.xml` (`Profiles.kt`); `applyConfig`, `firmwareUser` |
| Key map editor and mapping info | `emu/KeyMapperScreen.kt`, `emu/KeyMap.kt`, `emu/MappingInfoScreen.kt` | `keymap.xml`: `k_0..k_11`, `s_1..s_9`, profiles `p1_`/`p2_`, `_KeyMapId`, `_KeyMapVer` 2; one key per binding (`KeyMap.assign`, `:89-106`) |
| Cheats: database folders, custom codes | `emu/CheatsScreen.kt` | core API `nds_cheat_*` (`core/include/seedlessds/nds.h:141-162`); `usrcheat.dat` in the system folder (`core/src/cart/backup.c:20`); per game `cheats/<game>.cht` (`core/src/util/str.c:140`) |
| Layout: Screens settings, in-game Edit Controls (move and scale each screen and control, hide controls), Presets | `SettingsScreen.kt` `ScreenSettings`, `EmulatorScreen.kt:500-555`, `emu/ControlLayout.kt`, `emu/PresetsScreen.kt`, `emu/SinglePanelPresets.kt` | `ctrl_layout.xml`: `top_scale`, `top_offx`, `top_offy`, `bot_*`, `<id>_x/_y/_s`, `hidden` (`ControlLayout.kt:32-50`) |
| 1.0.4 layout editor (layout profiles, backgrounds) | `layouteditor/`, `layouteditor/ui/layouts/ui/LayoutsScreen.kt` | `layout_profiles.xml` with JSON layouts (`layouteditor/LayoutProfiles.kt:19`) |
| RetroAchievements: login and toggles, achievements, leaderboards, in-game pop-ups | `SettingsScreen.kt:719` `RaCategory`, `emu/AchievementsScreen.kt`, `emu/LeaderboardsScreen.kt`, `EmulatorScreen.kt:674-689`, `ra/RetroAchievements.kt` | `ra_settings.xml` (`RetroAchievements.kt:156-178`); token in `EncryptedSharedPreferences` `ra_creds` (`:563`); client `app/src/main/cpp/ra_client.c` over rcheevos 12.3.0, HTTP through OkHttp (`:88`) |
| Local multiplayer: host, join, lobby, room, guest title picker | `emu/MultiplayerActivity.kt`, `emu/Multiplayer*.kt`, `emu/GuestTitlePicker.kt` | Wi-Fi Direct only (`MultiplayerDirectNetwork.kt`: `WifiP2pManager`, DNS-SD rooms); `seedless_multiplayer.xml`; core `seedless_mp_start_direct` (`core/include/seedlessds/multiplayer.h:16-33`) |
| System tools: BIOS status and install, data export | `emu/SystemToolsScreen.kt` | Android file pickers |
| Help, Licenses | `emu/HelpScreen.kt`, `emu/LicensesScreen.kt` | `assets/licenses` |

Not screens of a running game, so not ported: the library and box art (`LibraryScreen.kt`, `BoxArt.kt`: Nano is the library), launch intro, external display and fold presentation (`ExternalDisplay.kt`, `Fold*.kt`; Dual Screen stays out, plan item 17), `PhantomActivity.kt`, `GamePanelActivity.kt`.

The fork is SeedlessDS 1.0.4 (`app/build.gradle.kts:22-23`); Android ships 1.0.1, and Nano writes SeedlessDS's layout files only for 1.0.1 because "1.0.4 (115) changed its layout system" (wt-sync54 `nano/NanoDsLayout.h:57-59`).

## Goal

Over a SeedlessDS game on the RG ARC-D and ARC-S, the user opens SeedlessDS's game menu and uses its screens as on Android 1.0.1, with a controller, reading and writing the same settings files, so a setting, a key map, a cheat or a layout made on one build is the same on the other, and Nano's readers and writers see it.

## Scope

- In the SeedlessDS app fork, `linux/ui/`: the game menu, state screens, settings (global and per game, profiles), key map editor and mapping info, cheats, layout (Screens settings, Edit Controls, single-panel presets), RetroAchievements (settings, lists, pop-ups), local multiplayer, system tools (BIOS status), help and licences.
- The way in: one Quick Menu row and one hotkey profile action in thimsy-os.
- The Wi-Fi Direct pieces thimsy-os must enable for multiplayer (a build option and a helper's start script).

## Not in scope

- The 1.0.4 layout editor (`layouteditor/`, `layout_profiles`): Android stays on 1.0.1, whose layout model Nano writes; a 1.0.4 layout would be left alone by Nano and not shown on Android.
- On-screen controls on the ARC-S (no touchscreen); external display and dual-panel presets.
- System tools' BIOS install and data export: Nano's Install Your Own BIOS Files fills the system folder (plan item 17), and the data folder is already on the card. The screen shows BIOS status only.
- Rows whose backend is Android only (alternate app icon, box art, library behaviour, Disable Back Button, microphone permission): hidden, as plan item 6 does for Nano's rows.
- Same-network multiplayer rooms: Android has none (see Open question 2).

## Proposed fix

### 1. Reference version

Each screen follows SeedlessDS 1.0.1's source (upstream tag 1.0.1, the version Android ships, `README.md:270`). The first implementation step diffs each screen in the table against 1.0.1 and records the result in `linux/ui/README.md`. A screen or row that writes a file Nano reads or writes (`keymap.xml`, `seedless_config*.xml`, `pg*.xml`, `ctrl_layout.xml`, `profiles.xml`) follows 1.0.1 exactly. A screen the owner named that is newer than 1.0.1 (if the diff finds one, for example in multiplayer or RetroAchievements) is ported from the fork's HEAD, writing only its own files, which 1.0.1 ignores.

### 2. UI toolkit and drawing

- Dear ImGui (MIT), pinned as a submodule `linux/third_party/imgui`, with its SDL2 platform backend and its OpenGL renderer built for GLES2 (`IMGUI_IMPL_OPENGL_ES2`). It draws into item 17's GLES2 context after the game picture, through item 17's `ui_open()`/`ui_frame()` seam. No second window, no second GL context.
- One C++ file per screen in `linux/ui/`, over plain models in `linux/ui/model/` (settings, key map, layout, cheats, RA, multiplayer) that hold no ImGui state, so the models are tested headless.
- Strings come from the app's `res/values/strings.xml` and `res/values-zh/strings.xml`, turned into a table at build time (`linux/tools/strings_gen.py`), so the wording is the app's. The language follows the system locale. Fonts: the app's `res/font/manrope.ttf` and `space_grotesk.ttf` (OFL-1.1); the atlas holds only the glyphs the string table uses.
- Look: the app's colours (`emu/SeedlessColors.kt`) and spacing, with rows, groups and category cards; not a pixel copy of Compose.

### 3. Controller-first input

- While a screen is up the core is paused (as Android's `Overlay.MENU` pause shade, `EmulatorScreen.kt:193`), audio stops, and the pad drives the UI through ImGui's gamepad navigation: D-pad and left stick move, A selects, B goes back, L1/R1 switch tabs and categories (the app README's "shoulder-button tab switching"), Start closes the menu. Thimsy Keys' F2, F4 and F6 do nothing while a screen is up.
- ARC-D: touch acts as a pointer (SDL touch to ImGui mouse); Edit Controls drags screens and controls with a finger, as on Android.
- Text (cheat names and codes, firmware nickname, RetroAchievements user, room name): `SDL_StartTextInput` reaches Nano's on-screen keyboard through Thimsy SDL and the plane hook (CU-KEYBOARD-2; `libthimsy-plane/include/thimsy/plane.h:39-62`). The RetroAchievements password calls `thimsy_plane_osk_open(THIMSY_PLANE_OSK_PASSWORD)` directly (looked up with `dlsym`), so Nano masks it. The keyboard is a Nano overlay, so the one-overlay rule applies to it unchanged.
- Key map editor: "press a button" capture reads the pad and stores the Android key code item 17's table gives that control, so `keymap.xml` stays in Android key codes. `assign` clears the key from every other DS button and shortcut, as `KeyMap.assign` does.

### 4. How the screens are reached

- **Quick Menu row "SeedlessDS Menu"** over a SeedlessDS game. Android has no such row because Back opens the menu there; the ARC has no Back button (`devices/anbernic-rg-arc-d.json` pad buttons: the home key is `BTN_MODE`, Nano's Quick Menu button). The row goes right under Close Game in `NanoMenu::buildQuickMenuItems` (`nano/NanoMenuPS3Menu.cpp:2031`). Choosing it closes the Quick Menu first, then runs the game's `menu` action, as the Button Map row closes the Quick Menu and then opens the map (one overlay at a time, wt-android `HOTKEYS.md:29, 33`). It shows only when the focused app's Linux hotkey profile has `"menu_row": true`; no Android profile sets it, so Android's Quick Menu is unchanged.
- `mods/hotkeys/linux/seedlessds.json` gains `"menu": {"driver": "key", "key": "ESCAPE"}` and `"menu_row": true`. The frontend treats Escape as Android's Back: it opens the game menu, and inside a screen it goes back one level. padd also runs this `menu` action when no Nano menu reaches the game (`mods/hotkeys/linux/README.md:16`, `Router.cpp:825-827`), which gives a way in if Nano's overlay is down.
- No new chord: the Function button, Function + Start, Function + the Button Map Button and the hotkey chords keep their meaning. On the ARC-D, the on-screen controls' menu button (control id `menu`, `ControlLayout.kt:10`) also opens it when the user shows the controls, as on Android.
- The SeedlessDS menu is the game's own picture, not a Nano overlay: the Function button opens the Quick Menu over it as over any game, and closing the Quick Menu returns to it.

### 5. Settings files shared with Android

- Folder `/storage/.config/seedlessds/shared_prefs/` (item 17). Written: `keymap.xml`, `seedless_config.xml` and its profile variants, `pg<suffix>_<hash>.xml` (the hash is Java's `String.hashCode` of the game key, as `DsSettings.kt:209`), `profiles.xml`, `ctrl_layout.xml`, `ra_settings.xml`, `seedless_multiplayer.xml`. Format: SharedPreferences XML as Android writes it (`<?xml ... standalone='yes' ?>`, `<map>`, typed entries), written to a temporary file and renamed. A test compares the output with files written by the Android app.
- Cheats and states are the core's files (`cheats/*.cht`, `savestates/*.dss`) and are already shared.
- RetroAchievements: the user name and token (never the password) go in `ra_token`, mode 0600, Linux only; Android keeps its encrypted store, so a card move needs a new login on the other build.
- Nano's own-layout rule works unchanged: a change made in Edit Controls or the Screens settings differs from what Nano recorded (`nanoowned::fileRecord`, wt-sync54 `NanoDsLayout.cpp:1884`), so Nano stops writing that layout and Screen Layout shows "Emulator's Own" (wt-android `README.md:599-611`). The Button Map reads the edited `keymap.xml` at its next open.
- Nano provisions SeedlessDS's files only before a launch, never while the game runs (plan item 17), so the screens and Nano never write the same file at once.

### 6. RetroAchievements

- `linux/ra/`: the app's `ra_client.c` with its JNI calls replaced by a C callback table, and an HTTP transport on libcurl (in the image: `userland.fragment:21-24`, with CA certificates) on a worker thread. rcheevos comes from the app fork's submodule. Pop-ups (unlock, progress, leaderboard trackers, rich presence) draw over the game with ImGui without pausing it; the unlock sound plays through SDL audio.
- Needs a network: the ARC-S has no Wi-Fi (its device card's note, a guess from Anbernic's specification), so there the login says no network, as Android does offline.

### 7. Local multiplayer (Wi-Fi Direct)

- Same as Android: rooms over Wi-Fi Direct, with cross-play with Android SeedlessDS and WatermelonDS where the app supports it. The game cannot configure interfaces from its sandbox (`thimsy-session` drops privileges, `io/Privileges.cpp:81`), so the fork adds a small helper, `seedlessds-p2p` (`linux/p2p/`, C): it runs as root, speaks to `wpa_supplicant`'s P2P control interface (find, DNS-SD records as `MultiplayerDirectNetwork.kt` advertises them, group add and connect), runs the group's DHCP with BusyBox, and answers the frontend on `/run/seedlessds/p2p.sock`. The frontend then calls `seedless_mp_start_direct` with the group's addresses and interface index, as `jni/core_multiplayer.c` does.
- thimsy-os enables `BR2_PACKAGE_WPA_SUPPLICANT_P2P` (today only NL80211, CTRL_IFACE and WPA3, `userland.fragment:25-28`), installs the helper's start script from the package, and lets the game's sandbox reach the socket.
- Gate: the Multiplayer row shows only when the helper reports P2P support on a Wi-Fi interface. The ARC-D's Wi-Fi chip and its driver's P2P support are unverified (the card guesses an RTL8821CS); a hardware probe is device check 9. If the probe fails, the row stays hidden on that device.

### 8. Low memory

The ARC-S (1 GB) is a low-memory device (MemTotal 1.3 GB or less, Round 2). The ImGui context, font atlas and screen models are created when the menu first opens and freed when it closes, so a game played without the menu pays nothing. Pop-ups for RetroAchievements keep a small atlas while logged in.

### 9. Where the code lives

All screens, models, the RA transport and the P2P helper are in the app fork under `linux/`. thimsy-os changes only: the Quick Menu row (data-driven, through a pure helper `nanoquick::emuMenuRowShown` in a new header), the hotkey profile's two keys, the P2P build option and start script, the sandbox socket rule, and the package pin bump.

### 10. Delivery

Three fork PRs, each followed by a thimsy-os pin bump: 21a game menu, states, settings, key map, mapping info, help, licences, system tools (and the thimsy-os row and profile change); 21b cheats, layout (Screens, Edit Controls, presets), RetroAchievements; 21c multiplayer (and the thimsy-os P2P option, script and socket rule).

## Dependencies

- Plan item 17 (SeedlessDS on Linux): the frontend, its `ui_open()`/`ui_frame()` seam, the package, the key code table, the path seam. Lands first.
- Plan item 6 (hide rows with no backend): the same rule for SeedlessDS's Android-only rows.
- Plan item 3 (light profile emulators): SeedlessDS is the DS default.
- Low-memory rule (Round 2): the memory budget on the ARC-S.
- No open PR covers this.

## Risks

- The fork's screens are 1.0.4's; porting a 1.0.4 row that writes a key 1.0.1 reads differently would break Nano's writer or Android. Step 1's diff and the fixture tests guard it.
- Wi-Fi Direct on the ARC-D is unproven (driver P2P support, DHCP on the group, cross-play with Android). A root helper is new attack surface: it accepts only its fixed commands from the socket and only from the game's user.
- RetroAchievements token in a plain file on the card's data partition.
- ImGui's gamepad navigation differs from Compose's focus order; long lists (cheat database) need paging to stay fast on the RK3566.
- CJK glyphs grow the atlas; the glyph list is limited to the strings in use.
- Two writers of `keymap.xml` (the editor, Nano's provisioning): safe only while provisioning never runs during a game.

## Testing

### Host

- App fork, `linux/tests/` (ctest, the fork's Linux job): prefs writer round trip against fixtures written by the Android app (each type, profiles, per-game names with `String.hashCode`); `KeyMap` assign and clear rules for profiles 0 to 2; key capture table equals item 17's; cheat model over a stub `nds_cheat_*`; RA client against a local fake server (login, token resume, unlock event); P2P helper command parser (fixed commands only, bad input refused); string table generation; the hidden-row table; headless screen tests with ImGui's null backend and scripted pad input (open menu, change a setting, back out, file changed).
- thimsy-os: `nano/test/unit/NanoQuickEmuMenu_test.cpp` (new, `tests/run.sh nano`): the row shows over a focused SeedlessDS game with `menu_row`, not over another game, not at home; `linux/tests/test_hotkey_profiles.py` (`menu_row` only with a `menu` action; Android profiles never have it); `test_defconfig.py` (P2P option set).

### Device (RG ARC-D / ARC-S)

1. Quick Menu over a SeedlessDS game shows SeedlessDS Menu under Close Game; it opens the game menu with the game paused; over a RetroArch game the row is absent.
2. Every game menu row works with the pad only; B backs out of each screen; Start resumes.
3. A setting changed in Settings (global and Game Settings) applies at once or at the next start as on Android, and the XML matches the Android app's for the same change.
4. Key map: rebind A, then Nano's Button Map shows the new binding; Function + R1 still saves.
5. Edit Controls: move the bottom screen; Nano's Screen Layout shows "Emulator's Own"; picking a layout in Nano hands it back.
6. Cheats: enable a database cheat and add a custom code with Nano's keyboard; both survive a restart.
7. ARC-D: RetroAchievements login (password masked), an unlock pop-up, the achievement list.
8. ARC-S: opening and closing the menu ten times leaves resident memory where it started (within 2 MB).
9. ARC-D: the P2P probe; if it passes, host a room, join it from an Android SeedlessDS, play a local multiplayer game.
10. A card moved to an Android device keeps the key map, settings, layout and cheats.

## Acceptance criteria

- [ ] The fork's `linux/ui`, `linux/ra`, `linux/p2p` exist with tests passing in its Linux job; `linux/ui/README.md` records the 1.0.1 diff.
- [ ] thimsy-os has no SeedlessDS source; its diff is the row, the profile keys, the P2P option, script and socket rule, and the pin.
- [ ] Every file the screens write parses in the Android app's format (fixture tests).
- [ ] The Quick Menu row is absent on Android and over every non-SeedlessDS game.
- [ ] Device checks 1 to 8 pass; check 9 passes or the Multiplayer row is hidden on that device.

## Success criteria

- A Linux user can do everything Android's SeedlessDS menu offers over a game (settings, per-game settings, key map, cheats, layout, RetroAchievements, and multiplayer where the radio allows it) without a touchscreen.
- Settings, key maps, layouts and cheats move between Android and Linux on the same card.

## Open questions

1. **The way in.** Android uses Back, which the ARC lacks. Options: (a) a Quick Menu row; (b) a new chord, Function + the right face button (A), which no hotkey uses today; (c) both. Default: (a). Recommendation: (a), since it adds no chord to learn or clash with, works with Universal Hotkeys off, and follows the Button Map row's one-overlay rule.
2. **Multiplayer where Wi-Fi Direct fails.** If the ARC-D's driver has no P2P, Android gives no answer. Options: (a) hide Multiplayer there; (b) add same-network rooms through the core's `seedless_mp_start` with an address, Linux to Linux only unless the Android app adds it too. Default: (a). Recommendation: (a) for this item, and decide (b) after device check 9.
