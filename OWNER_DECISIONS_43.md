# Owner decisions for build 43

Where a plan left a decision open, build 43 uses the plan's recommended option. Each entry says what was chosen and how to change it. Please review them.

## sdcard: card fixes (scummvm_autoadd_plan.md B1, B2, B5, B6)

### sdcard-D8: ship the card fixes first
- Plan: scummvm_autoadd_plan.md, D8.
- Chosen: yes (recommended). B1, B2 and B6 ship in build 43, before the ScummVM listing work. B5 ships with them because it is small.
- To change: leave the `sdcard` commit out of the release.

### sdcard-B1: how a long folder grant gets to system_server
- Plan: scummvm_autoadd_plan.md, B1 names two ways and recommends neither: a root-written file, or a short volume alias.
- Chosen: the file. An argument too long for the property goes in `/data/system/nano_uri_grant_<token>.txt`. The command then sends `<package>|@<token>`. Nano deletes the file after the answer, and before writing one it deletes any over a minute old (from a Nano stopped mid-command). Short arguments go as before. The file way needs no volume lookup in system_server. It needs no SELinux change while SELinux stays permissive, as for Nano's other `/data/system` files (Nano runs as bootanim).
- To change: `sdUriCommand` in NanoSdMove.cpp, and `NanoUriGrant.argFile` and `resolve` (with the caller in NanoNetBridge.java).

### sdcard-B1b: no length limit on hakuX's card folders
- Plan: scummvm_autoadd_plan.md, B1 (hakuX's card `ROMs/xbox` was exactly at the limit).
- Chosen: `nanohakux::folderOf` no longer leaves out a folder whose grant is long. The file carries it.
- To change: put a length check back in `folderOf` (NanoHakuxSetup.cpp).

### sdcard-B6: what a scummvm.ini merge keeps
- Plan: scummvm_autoadd_plan.md, B6 ("game sections only the app copy has").
- Chosen: every section but `[scummvm]`, `[keymapper]`, `[cloud]` and `[__...]` counts as a game, also one Nano does not know. Names compare ignoring case, as in ScummVM. Comments above a section go with it. The merged file goes to ScummVM and to the card's copy, so the card has the games at once. A ScummVM copy that another card's sync wrote, unchanged since, is not merged: its games are that card's, and this card's copy goes in whole. A game deleted from one copy can come back once, when the other copy changed in the same sync window.
- To change: `kOwn` in `emusync::mergeGames` and when it applies in `emusync::keepsAppGames` (NanoEmuSync.cpp). To stop writing the card's copy, remove the `sdWriteFileSync` after the merge in `emuSettingsSync` (NanoSdMove.cpp).

### sdcard-B5: which volume is named "microSD card"
- Plan: scummvm_autoadd_plan.md, B5 ("Show microSD card").
- Chosen: only the microSD slot's card (`emuSdSlotCard()`). A USB drive keeps "SD: <id>", also when no card is in. The raw "Removable: <id>" entries stay as they are.
- To change: `buildFolderBrowser` and `folderBrowserName` in NanoMenuPS3Folder.cpp.

## ctrlbind: Controller Bindings explanation (TODO.md, "Controller Bindings explanation (build 43)")

### ctrlbind-1: the shortened wording, plain On/Off, the toast, the Button Map hint
- Plan: TODO.md, "Owner OK on the shortened wording, plain On/Off, the toast, keeping the Button Map hint".
- Chosen: the item's final strings. Description: "Off until restart: games get Start + Select. Shortcuts, hold to quit, browser controls, mouse mode stop. %s opens this menu." Values stay On / Off. Turning it Off shows "Games get Start + Select" instead of "Setting changed"; turning it On still shows "Setting changed". The Button Map hint "Controller Bindings is off (Quick Menu)" is unchanged.
- Note: the description says more stops than does. Shortcuts and hold to quit stop only for Start + Select; the Anbernic button's hotkeys and its hold to quit keep working. README.md and HOTKEYS.md say this exactly. A closer wording would be longer, so it was kept as approved.
- To change: `buildQuickControllerSubmenu` (the description) and the `bindingsOff` toast in the settings chooser's commit (NanoMenuPS3Menu.cpp), and the same keys in the 21 `ps3xmb/i18n/*.json` files. tests/unit/test_text_fit.py checks the strings fit.

### ctrlbind-2: the shortened Start + Select Hotkeys description
- Plan: TODO.md, the item's "(optionally) the shortened Start + Select Hotkeys description".
- Chosen: the shortened one, which carries the cross-reference: "On: Start + Select works like %s for hotkeys; hold it to quit. If a game needs it, turn off Controller Bindings (Quick Menu)." Appended to the old description, the cross-reference would show only at 1280x720 and up. It drops details of the approved text: Start + Select + R1 saves, the 3 seconds, the game still sees Start and Select, and Start + Select always opens the Quick Menu in the menus. README.md and HOTKEYS.md still say them.
- To change: the Start + Select Hotkeys `desc` in `buildGpHotkeys` (NanoMenuPS3Menu.cpp) and its key in the 21 i18n files.

### ctrlbind-3: how many lines a description may use
- Plan: TODO.md, "let `drawDesc` use more than 4 lines when the screen has room" (no number given; the task said "e.g. 6").
- Chosen: 4 lines as before on landscape and square screens. A portrait screen gets up to 6, while the last line ends in the top 65% of the screen height (480x640, 720x1280: 6). A 4th line ends at about 61% on a 4:3 or 16:9 screen, so those keep 4, 640x480 included (the task said "portrait/small screens"). The cap is worked out from the label's settled place, so it doesn't change while the list scrolls.
- To change: `kDescLines`, `kDescLinesTall` and `kDescTallBottom` in NanoTextWrap.h (and `descLineCap` in NanoTextWrap.cpp for a different rule).

### ctrlbind-4: line breaks without spaces
- Plan: TODO.md, "drawDesc breaks only at spaces"; the task asked for per-character breaks for CJK and a Thai fallback, without ICU.
- Chosen: a line may break between Chinese and Japanese characters (ideographs, kana, CJK punctuation, full-width forms), except before closing punctuation, a small kana or the long vowel mark, and after an opening bracket (full-width and half-width forms). Korean breaks at spaces only, as Korean text has them. Thai keeps a phrase whole when it fits a line, and breaks a longer one between characters, never inside a character cluster or next to a leading or following vowel. With no dictionary it can still split a consonant cluster; no shipped string has a Thai phrase that long. A long word in any script breaks the same way.
- To change: `cjk`, `noLineStart` and `noLineEnd` in NanoTextWrap.cpp.

## refresh: refresh matching phases 1 and 2 (refresh_matching_plan.md)

### refresh-D1: which new modes the driver gets now
- Plan: refresh_matching_plan.md §10 decision 1 (recommended: 50 and 100, plus the game rates 55, 57, 59, 70 and 75; 56 and 72 on demand).
- Chosen: the recommended set, in the plan's phase order. Build 43 adds only 1080p50 and 1080p100 (phase 2). The game rates wait for phase 5 (RANGE gate, more code space). 56 and 72 are not added.
- To change: `REFRESH_MODES` in scripts/sprd_drm.py (a new record needs code space and a new pin).

### refresh-D3: the new modes are off by default
- Plan: §10 decision 3 (recommended: matching off until phase 4's soak passes and crash4 is settled).
- Chosen: off. The 1080p50 and 1080p100 records are only in a test module: build.sh `REFRESH_MODES=1` (SYSTEM_IMG builds only) writes it, pinned as `REFRESH_SHA256` (`f9a237f2...` with fix F; `8d85f3fc...` before it, fix-dptxpanic). `REFRESH_MODES=0`, or no `REFRESH_MODES` (the default, which follows `REFRESH`, off), keeps the release's module (MOD-Y1-E with fix F). A build switch rather than a separate tool, so the device test uses a normal build with the module's sha256 checked. Such a build is named `..._v1.0a_REFRESH.pac` (Settings shows that version too), and Nano's Quick Menu > Device and System Information add "REFRESH" after the release ("Thimsy 1.0a test 43 REFRESH", review round 2), so a tester can tell it from the release.
- To change: after the device test, set `REFRESH = True` in scripts/sprd_drm.py. The build then writes the module `REFRESH_SHA256` pins, and `REFRESH_MODES=0` still gives the release's module. Update the test in tests/unit/test_sprd_drm_refresh.py that checks `REFRESH` is off.

### refresh-D13: monitors that don't list 50 or 100 Hz get nothing new
- Plan: §10 decision 13 (recommended: EDID policy, no manual "try 50 Hz anyway").
- Chosen: the LISTED gate only. 1080p50 is offered only when the EDID lists exactly 1920x1080 at 50 Hz, 1080p100 only at 100 Hz. The owner's Hisense TV gets neither; the H27S17 gets both. The gate uses the frame rate, so an EDID that lists 1080i100 opens 1080p50 too (left as it is).
- To change: the gate in `REFRESH_MODES` (sprd_drm.py: least and highest Hz, exact size). An override for any monitor would need a new gate form in the driver.

### refresh-P1: the vsync grace also follows a power-on
- Plan: §5.5 names a mode switch and a connect.
- Chosen: those, and a monitor's power-on too (a wake, and the power-on that follows a connect). Test 42 B4's trip came 3.03 s after the display was powered on again. A power-on only waits longer: it does not try again a monitor whose vsync was given up on. A mode switch or an unplug does, as the plan says. A switch to a new size counts as a switch, though SurfaceFlinger recreates the display for it.
- To change: the `gammaStartVsyncGrace(displayId, /*switched=*/false)` call in `setPowerModeInternal` (SurfaceFlinger.cpp, in the patch). The grace and the 3 s are `kGrace` and `kStale` in GammaVsyncWatch.h.

## dslayouts: DS layouts, options 1 and 2 (ds_layouts_plan.md)

### dslayouts-D1: keep WatermelonDS's layouts on the card
- Plan: ds_layouts_plan.md, D1 (recommended: yes, with the .bak-and-merge safeguard).
- Chosen: yes, for `files/layouts.json` (backgrounds: D1c). It is a NanoEmuSync item. When the card's copy wins over a WatermelonDS copy that changed too, or was never synced on this card, the layouts only WatermelonDS's copy has are kept. They are matched by their `id`, ignoring case. The card's copy wins for a layout both have. The merged list goes into WatermelonDS and to the card. A copy another card's sync wrote, unchanged since, is not merged, as for scummvm.ini. A card copy that is not a JSON list (empty, cut short, broken on a PC) never goes into WatermelonDS over a copy that is one, merged or not: WatermelonDS would read it as no layouts. WatermelonDS's copy goes to the card instead, and the card's copy is kept as the .bak (D1b). WatermelonDS's copy not a JSON list: the card's goes in as it is. WatermelonDS's own "Save internal config as a file" is not turned on (Nano sets no ROM or save folder in it).
- To change: the `byId` line in `emusync::items` (NanoEmuSync.cpp). The merge is `emusync::mergeById`, and when it applies `emusync::keepsAppEntries`; the broken-card check is `emusync::cardListBroken`; the caller is `emuSettingsSync` (NanoSdMove.cpp).

### dslayouts-D1c: WatermelonDS's backgrounds are not synced
- Plan: ds_layouts_plan.md, D1 and option 1 ("layouts.json and backgrounds.json").
- Chosen: only `layouts.json`. This differs from the plan. Each background in `backgrounds.json` is `{id, name, uri}`, and the uri is a `content://` document picked in WatermelonDS. The read access to it was given to that install only (`BackgroundsViewModel.kt:49`). Nano gives back only folder (tree) grants, so after a reinstall, a data clear or on another device, WatermelonDS can't open a restored background. With the Vulkan renderer that is likely a crash at a game's start: `VulkanFrameRenderCoordinator.decodeBackgroundBitmap` opens the uri with no catch, in a coroutine with no handler [inferred from source]. The OpenGL paths and thumbnails catch it and show nothing. Without `backgrounds.json`, a restored layout's `backgroundId` finds no background and shows none, which is safe. On the same install nothing is lost, as WatermelonDS's own `backgrounds.json` stays. After a reinstall the owner adds each image again and picks it in its layout, as they would have to anyway.
- To change: add `{"watermelonds", "me.magnum.melondualds", false, "files/backgrounds.json", {}, false, false, true},` back under the layouts line in `emusync::items` (NanoEmuSync.cpp), and update `EmuSync.WatermelonDsLayoutsAreKept`. First check WatermelonDS with Vulkan and a background whose image it can't read.

### dslayouts-D1b: where the .bak goes
- Plan: ds_layouts_plan.md §2.1 ("keep the app's copy as layouts.json.bak").
- Chosen: on the card, beside the card's copy: `emulator_config/watermelonds/app/files/layouts.json.bak`. It is written only when the merge replaces something of WatermelonDS's: a layout both copies have, in another version on the card (compared as written), a second entry with an id WatermelonDS's copy has already, or all of WatermelonDS's copy when it is not a JSON list. A layout only added from WatermelonDS's copy needs none. A `.bak` that holds something else is never written over (review round 1): the next copy goes beside it as `layouts.json.bak-<YYYYMMDD-HHMMSS>` (`-2`, `-3` in the same second; `sdadopt::keepName`), and the log says "emusync: kept <name>" after "the app's copy as it was kept on the card as .bak". When the card's copy is the one that is not a JSON list, the .bak holds the card's copy instead, written before WatermelonDS's copy goes over it on the card (log: "is not a JSON list"). On the card it can be read on a PC and survives a reinstall. Not in WatermelonDS's folder: there a `<file>.bak` makes the sync hold the file back, as for a SharedPreferences write in progress. If the .bak can't be written, nothing goes into WatermelonDS, and the sync tries again next time.
- To change: the two `sdKeepCopy(f.c, ...)` lines in `emuSettingsSync` (NanoSdMove.cpp), in its ToApp and ToCard cases, and `sdadopt::keepName` (NanoSdAdopt.cpp) for the names.

### dslayouts-D2: display defaults for both DS emulators
- Plan: ds_layouts_plan.md, D2 (recommended: provision; the layout pair is left open, 2/1 or 1/2).
- Chosen: provisioned with `ifUnset`, so a value already there stays. WatermelonDS: `dual_screen_preset=internal_top_external_bottom`, only once WatermelonDS has made its preferences file. SeedlessDS `seedless_config.xml`: `_DsKeepRatio=true`, `_DsSameSize=false`, `_ExtDisplayDelay=0`, and the pair `_DefaultLayout=1` (Landscape x:1), `_ScreenLayout2=2` (Vertical). The file is made from a template once `shared_prefs` exists, because SeedlessDS writes it only when its settings are saved. Why 1/2: no Swap layouts button ships (D6), and with the default preset the pause menu's "Change layout" is hidden. So Vertical first would leave a portrait window on every monitor. Vertical on the Cube's screen is also unchecked (T6). x:1 never asks for portrait. Vertical is one Swap layouts press away once the owner maps one in SeedlessDS. Like every provision rule, these apply only with Universal Hotkeys on. A one-time `set` with an owner marker was not done.
- To change: the `seedless_config.xml` rules in mods/hotkeys/seedlessds.json (2/1: `_DefaultLayout` "2", `_ScreenLayout2` "1"), and the preferences rule in mods/hotkeys/watermelonds.json. tests/unit/test_ds_layouts.py checks the values.

### dslayouts-D6: no Cycle layout / Swap layouts hotkeys yet
- Plan: ds_layouts_plan.md, D6 (which buttons; the plan's only example is L3 and R3) and §2.2 (a free key code and new universal hotkeys).
- Chosen: none shipped, because L3 and R3 are not free. L3 + R3 is a Hotkey Combo choice in build 43 (hotkey_combo_plan.md D1): with it, every combo press would also cycle or swap the layout. New universal hotkeys would also need new Settings rows and a key code.
- To change: pick the buttons (D6). Then add SeedlessDS `s_5` (Swap layouts) and `s_8` (Cycle layouts) to its keymap rule, and WatermelonDS `CYCLE_LAYOUT` to its `melonds_mapper` binds, with the actions and keys in both profiles and HOTKEYS.md. Update `test_no_layout_hotkeys_yet` in tests/unit/test_ds_layouts.py.

## dualscreen: controller always on the main screen, phase 1 (dual_screen_43_plan.md)

### dualscreen-D6: Controller Screen is removed
- Plan: dual_screen_43_plan.md §9, D6 (recommended: remove the setting entirely).
- Chosen: removed. The row (External Display), the hand-over to the Cube's app on launch, on a touch and on the Switch Screen chord, Nano's focus pin in Dual Screen and the "Use Built-in Screen App" row are gone. Nano clears `persist.gammaos.nano.ctrl_screen` when its home starts (at boot and after every game; once it is empty this is one property read). In Dual Screen, WindowManager keeps display 0 as the top focused display, also when a pin is set. The two-panel devices' Control Center keeps its pin (not Dual Screen).
- To change: a hand-over would need the pin back in RootWindowContainer (`forceDefaultFocus || dualScreen`) and in Nano (`screenSwap`, `panelLaunch`, NanoScreenChoice.h).

### dualscreen-D7: Back on the second screen
- Plan: §9, D7 (recommended for build 43: Quick Menu > Second Screen App > Back, with the nav-key exemption).
- Chosen: that. Back runs `input -d <second screen> keyevent 4` after the menu closes. The display is the one in `sys.gammaos.display.second`, so it is always the one InputDispatcher lets through (the panel's layer stack only until the property is written). InputDispatcher lets an injected key that names a display keep it in Dual Screen (the nav-key rule still sends the controller's Back to the main screen), and lets it pass while Nano has the controller (`drop_input`). No touch gesture.
- To change: `panelAppBack` (NanoMenuOverlay.cpp) and `nanoscreen::backCommand`; the exemption is `injectedForDisplay` in `getTargetDisplayId` and `forSecondScreen` in `dispatchOnceInnerLocked` (InputDispatcher.cpp).

### dualscreen-D8: BrowserMode only for a browser on the main screen
- Plan: §9, D8 (recommended).
- Chosen: yes. In Dual Screen the gamepad bridge takes only display 0's tasks as the foreground app (`sys.gammaos.gamepad.fg_pkg`), and so do PhoneWindowManager's lookups (hotkey profiles, hold to quit). A browser on the Cube's screen never turns on BrowserMode.
- To change: `onTaskMovedToFront` and `updateForegroundPackage` in GammapadVibrationBridge.java, `getForegroundAppPackageName` in PhoneWindowManager.java.

### dualscreen-D9: a physical keyboard types on the main screen
- Plan: §9, D9 (recommended).
- Chosen: yes. In Dual Screen every key that is not injected loses its display at `notifyKey`, a USB or Bluetooth keyboard too. Text on the Cube's screen comes from its on-screen keyboard.
- To change: the first block of `InputDispatcher::notifyKey` (InputDispatcher.cpp), for example to keep the display of keys from a keyboard (`AINPUT_KEYBOARD_TYPE_ALPHABETIC`).

### dualscreen-P1: the Switch Screen chord's notice
- Plan: §4.3 ("a short notice: Swap Screens comes with the Main Screen setting").
- Chosen: "Swap Screens comes later", shown in Nano's menus, and the monitor glows at its edges. Over a game only the glow shows: Nano shows banners only in its own menus. The plan's text is too wide for the banner at 640x480 in English. Three translations were shortened to fit at 1280x720 (es, el, tr). The Switch Screen Button's description says "In Dual Screen, %s + this button is kept for Swap Screens. For now it only makes the main screen glow." (the glow is what shows everywhere). The setting keeps its name until Swap Screens ships.
- To change: `screenSwap` (NanoMenuOverlay.cpp), the Switch Screen Button's `desc` in `buildGpHotkeys` (NanoMenuPS3Menu.cpp), and the keys in the 21 i18n files. tests/unit/test_text_fit.py checks that they fit.

### dualscreen-P2: the Second Screen App submenu
- Plan: §4.3, §6.3 (Move to Main Screen, Back, Close).
- Chosen: one Quick Menu row "Second Screen App", shown while an app is on the Cube's screen. It opens Move to Main Screen (only while no app runs on the monitor, today's restart path until Move App), Back and Close. Close goes back to the Quick Menu. It replaces "Use Built-in Screen App", "Move Built-in Screen App to Monitor" and "Close Built-in Screen App". "Move Current App to Built-in Screen" stays as it was.
- To change: `buildSecondScreenSubmenu` and the `QA_PANEL_APP_*` cases (NanoMenuPS3Menu.cpp).

### dualscreen-P3: where the dual screen gate is read
- Plan: §4.2.2 ("Phase 1 adds `sys.gammaos.display.second`").
- Chosen: LogicalDisplayMapper writes the second screen's logical display id after each pass over the logical displays: the enabled panel it arranged beside the monitor in Dual Screen, else -1. InputDispatcher reads it per event (a property lookup), the bridge and PhoneWindowManager at each lookup. Docked, Mirror, no monitor and the two-panel devices give -1, so they keep today's input rules. A key waits for unfinished events only of windows and global monitors on its own display; a connection whose display is unknown still counts.
- To change: `gammaosPublishSecondLocked` (LogicalDisplayMapper.java) and `gammaosSecondDisplay` (InputDispatcher.cpp).

### dualscreen-P4: gammapad's virtual touchscreen on display 0
- Plan: §4.2.3 (`addUniqueIdAssociation` at runtime, "to be tried").
- Chosen: the gamepad bridge ties the input port `gammapad-touch` (VirtualTouchscreen's phys) to display 0's unique id in Dual Screen, checked each second, so a plug or an unplug re-ties it; outside Dual Screen it is untied. Not tried on the Cube.
- To change: `updateTouchscreenDisplay` in GammapadVibrationBridge.java.

### dualscreen-P5: taps on the second screen
- Plan: §4.2.4 (recommended: compare with the touched display's focused window; a guard in WindowManagerService).
- Chosen: both. In Dual Screen, InputDispatcher compares a tapped window with the focused window of its own display, so a tap on the Cube's focused app posts nothing. A tap on another window of the Cube's focused activity (a popup) only updates focus, with no task move. A tap on another activity there (one side of a split) or on another task still takes the usual path, which focuses it or brings it to the front of the Cube's screen.
- To change: `dispatchPointerDownOutsideFocus` (InputDispatcher.cpp) and `onPointerDownOutsideFocusLocked` (WindowManagerService.java).

### dualscreen-P6: the built-in pad's idc goes where its key layout goes
- Plan: §4.2.2, step 6 (an idc for the Cube's pad).
- Chosen: `mods/27-controller-layout.sh` installs `Vendor_484b_Product_1101.idc` beside the `.kl`, on every build, as the `.kl` is. Today's builds are for the RG Cube. Several other Anbernic devices have the same pad id (484b:1101). On a one-screen device the idc changes nothing: the pad's D-pad is a hat, so key rotation never applied. On a two-screen device without gammapad, the pad's keys would follow the focused display rather than the built-in screen. The RG DS's pad id is not in device-keys.json: check it before an RG DS build. device_profiles_plan.md moves the idc to the RG Cube's device layer with the `.kl`.
- To change: drop the `install_system_file` line for the idc in `mods/27-controller-layout.sh` (InputDispatcher's `notifyKey` clears the keys' display in Dual Screen without it).

## sdmove: Move Emulator Files to microSD (TODO.md, "Move Emulator Files to microSD (build 43)")

### sdmove-1: a folder already on the card stays where it is
- Plan: the owner's report from test 42 (Azahar's folder was the card's `Roms/Nintendo 3DS`); the task left open whether such an emulator is pointed at `emulator_config`.
- Chosen: it stays. A source on the card the move goes to, in any spelling (`/storage/<id>`, `/mnt/media_rw/<id>`, a folder picked through Android, the id in any case), is not copied and its emulator is not pointed anywhere else. The summary says "<emulator> already uses a folder on the microSD card. It stays there." One in `emulator_config` was moved before and says nothing. This holds for every emulator with a folder setting (RetroArch's folder, both DS emulators, PPSSPP, Flycast, DraStic, M64Plus FZ, ARMSX2, ScummVM, Vita3K, Azahar, SeedlessDS).
- To change: `onThisCard` in `emuMoveStart` (NanoSdMove.cpp), and `sdCardPlace` and `sdSameVolume` (NanoAppFiles.cpp).

### sdmove-2: Azahar's own folders
- Plan: the task ("config, sdmc, nand, sysdata, states, cheats, shaders, load, dump, log, gpu_drivers, amiibo and similar; check Azahar's source").
- Chosen: Azahar's `common_paths.h` folders config, sdmc, nand, sysdata, cheats, external_dlls, dump, load, states and icons, and the Android app's gpu_drivers, matched in any case. Not cache, log and shaders: Azahar makes them again, and the move left them out before too. Azahar's source has no amiibo folder. Everything else in its folder stays, games and other folders included. A folder that holds more than one program's files (the storage root, `ROMs`) still stops the move, as before.
- To change: `kOwn` in `azaharMoveParts` (NanoAppFiles.cpp).

### sdmove-3: game files are left out by extension
- Plan: the task ("never game files: .cci/.3ds/.cia/.iso/.chd/.zip ROM files").
- Chosen: Azahar: 3ds, cci, cia, cxi and their z-compressed forms (not zip: its gpu_drivers holds drivers as .zip; not 3dsx: homebrew is kept in `sdmc/3ds`, which moves, and games at the top of its folder never move, since only its own folders do). PPSSPP's `PSP` folder: iso, cso, chd, zso (homebrew in `PSP/GAME` still moves). ARMSX2: iso, chd, cso, zso. Both DS emulators: nds, dsi, srl, zip, 7z, rar. None for the others: their moves take only named folders already, Vita3K's installed games move on purpose, and Flycast's data folder has BIOS .zip files. A game left out stays in the old folder, so an emulator that listed games from its own folder (a PSP ISO in `PSP/GAME`) no longer sees it there after the move.
- To change: `sdGameExts` (NanoAppFiles.cpp); a pair's `skipExts` in `emuMoveStart`.

### sdmove-4: one emulator that cannot move does not stop the others
- Plan: the task (no room, unreadable, a grant that fails).
- Chosen: only Move Emulator Files works this way (`Hooks::groupsApart`); the ES-DE move and folder copies still stop as a whole. Room is given in the move's order (RetroArch, the DS emulator, PPSSPP, Flycast, DraStic, M64Plus FZ, ARMSX2, ScummVM, Vita3K, Azahar, SeedlessDS, Dolphin, hakuX): one that does not fit is left out and the next one may still fit. The summary has one line for each reason, naming every emulator it applies to ("Azahar, PPSSPP already use folders on the microSD card. They stay there."), so 13 emulators still fit a 640x480 dialog; one emulator alone gets the room it needs and what is left. It shows as lines on the setup page, a dialog from the menu, and only the log after a game. When a card is adopted, a banner says only "Not all emulators were moved to the microSD card." (a banner shows one short line; the menu's move names them). The clash dialog adds only the lines for emulators left as they were. When nothing moved, the reason comes first ("None of the emulators could be moved.", or "Some files could not be copied. Nothing was changed."), then the lines. A required folder that is not there says "its folder was not found". An emulator left out after a game is not tried again that boot, as before.
- To change: `groupsApart` in `fileCopyThreadFunc` (NanoMenuPS3Folder.cpp), the room check in `nanofilejob::run` (NanoFileJob.cpp), `emuMoveSummary` and `showSummary` in `sdMoveFinish` (NanoSdMove.cpp), and the 14 keys in the 21 i18n files.

### sdmove-5: a damaged index.json on the card
- Plan: the task ("find out what 'nano/index.json on the card cannot be read; nothing moved' means").
- Chosen: it was Move ES-DE to microSD stopping on a card `ES-DE/nano/index.json` that is there but not JSON (test 42's logs show it failing to parse at every boot). Such a file (empty, cut short or not an object) is copied to `Nano Backup/ES-DE/nano/<file>.damaged` and Nano's own copy replaces it; the same for `names.json` and `emulators.json`. A cancelled or failed move puts the card's file back, as for any file the move merges. A file that cannot be read at all still stops the ES-DE move. A missing file was never an error. Why the file did not parse is not proven: the boot log's parse failure came 3 to 40 ms after the open, so the file was small (not a big index read in parts). Nano's JSON reader reads everything its writer writes. The scraper now reads the whole file even when the card through `/storage` gives it in parts, and its log line gives the bytes read; the on-device test checks the `.damaged` file.
- To change: `stageItems` in `esdeMoveStart` (NanoSdMove.cpp).

## adopt: the card's ES-DE folder used whatever the moves do (TODO.md, "Card adoption without the moves")

### adopt-1: a damaged card file is set aside by the ES-DE move
- Plan: the task ("set aside (renamed, e.g. index.json.damaged-<date>), never blocks anything").
- Chosen: a card file the move reads in full but cannot use is renamed `<name>.damaged-<YYYYMMDD-HHMMSS>` (local time) beside itself, with `-2`, `-3` ... when that name is taken, and the move goes on. This covers `ES-DE/nano/index.json`, `names.json` and `emulators.json` (not a JSON object) and a gamelist (not XML, or no `<gameList>`). Nano's copy (or the internal one) takes its place. It replaces sdmove-5: no copy in Nano Backup, and the file stays set aside when the move fails. When a Nano item file cannot even be renamed, the card's stays as it is and Nano's copy goes to `Nano Backup/ES-DE/nano/<file>.internal`.
- A card file that cannot be opened or read in full (read twice) is not shown to be damaged, so it is kept as it is and the move stops, as before. This also covers a collection and `settings/es_settings.xml`. The card's folder is then still used as it is (adopt-3, adopt-4).
- To change: `stageItems`, the gamelist, collection and `es_settings.xml` parts of `esdeMoveStart`, `sdReadFileTwice` and `sdLoadXmlTwice` (NanoSdMove.cpp), and `setAside` (NanoSdAdopt.cpp).

### adopt-2: a damaged scrape index found at a load
- Plan: the task ("the index is rebuilt").
- Chosen: an index read whole that is not a JSON object, or one read short twice while its folder is there, is set aside the same way, and a new empty index is saved at once. It fills again as games are scraped; nothing is scraped again by itself (the card's covers in `downloaded_media` show without it). An index only unread because its folder is gone is kept and not saved over, as before. An index that is there but cannot be opened (an error other than "no such file") is also kept and not saved over; before, Nano saved a new one over it. When the other Nano process set the index aside first, the new one is read once more. Any scrape folder, the internal one too.
- Trade-off: two short reads while the folder is there count as damage. A card with a bad block gets a working index this way, but a one-off read error also sets a good index aside (its bytes are kept beside it).
- To change: `loadScrapeIndex` (NanoMenuScraper.cpp) and `indexVerdict` (NanoSdAdopt.cpp).

### adopt-3: setup uses the card's ES-DE folder when its move fails
- Plan: the task ("adopting the card's Nano/ES-DE data does not depend on the emulator-file move succeeding").
- Chosen: with Keep ES-DE on the microSD card On, when the ES-DE move does not start or does not go through, a card with an `ES-DE` folder is used as it is. What setup put in the internal ES-DE folder stays there and is not merged (it is the build's own data at setup).
- To change: `esdeSetupAfterMove` (NanoSdMove.cpp) and its two calls in `setupSdMoveTick` (NanoBiosUi.cpp).

### adopt-4: setup's choice is done later at the home screen
- Plan: the task ("an adoption that failed earlier is retried or completed at the next boot/card mount").
- Chosen: setup keeps its choice in `persist.gammaos.nano.esde_sd` (the card's id, `-` for none or done). Every 10 s at the home screen, when Nano does not use that card's ES-DE folder yet: the folder as it is when the internal ES-DE folder is empty, else Move ES-DE to microSD without questions. The card's copies win; internal copies that clash stay in Nano Backup (not deleted, no dialog); notices go to the log and a banner says "Thimsy now uses the ES-DE folder on the microSD card." A move is tried once each time the card comes in (`sys.gammaos.nano.esde_sd_tried`), so a move that fails does not run in a loop. Only the card setup chose. Not over a dialog, a scrape or another copy; one Nano process does it (`/data/system/nano_esde_sd.lock`). It runs before the emulator adoption and does not wait for it to succeed.
- When that move does not start or fails, a card with an `ES-DE` folder is used as it is, as in adopt-3, and the banner shows. With no `ES-DE` folder on the card, it is tried again when the card comes back.
- When the user cancels it (Back on its progress), nothing changes, the banner says "Moving was cancelled. Nothing was changed.", and it is never tried again (`esde_sd` becomes `-`). Move ES-DE to microSD in the menu still does it.
- When it goes through and the ES-DE app is installed, the "ES-DE Moved" dialog says ES-DE asks for its folder. Otherwise the banner shows.
- To change: `esdeSdTick` and `esdeHomeMoveEnd` (NanoSdMove.cpp), `esdeDecide` and `afterHomeMove` (NanoSdAdopt.cpp). To stop it on a device: `setprop persist.gammaos.nano.esde_sd -` (adb shell can set it on Thimsy's userdebug builds).

### adopt-5: a device set up before build 43
- Plan: the task ("the owner's current state recovers by itself after installing build 43").
- Chosen: with `persist.gammaos.nano.esde_sd` never set (setup ran on an older build), Nano takes the microSD slot card's ES-DE folder when emulator files are kept on the card (`persist.gammaos.nano.emu_sd=1`) and the folder has `ES-DE/nano/systems.json` (Nano kept its data there). The folder is used as it is: nothing is moved or copied, and nothing is asked. What is in the internal ES-DE folder and in Nano's own files in /data/system stays there. Such a device that turned Keep ES-DE Off in its setup is taken too: an older setup did not keep that choice. Its systems then come from the card. This is safer than the move the first version did (a large copy no one asked for, the card's systems winning anyway).
- To change: the `want.empty()` line in `esdeDecide` (NanoSdAdopt.cpp). To stop it on a device before it has run: `setprop persist.gammaos.nano.esde_sd -`. On an Update it runs within a minute of the first Nano home screen, so in practice there is no time to set it then: it can only be set beforehand, with adb on the build before the Update (the property is kept through an Update). Once it has run, `-` changes nothing (`esdeDecide` returns at once, and Nano is in store mode: `persist.gammaos.nano.esde.dir` names the card's folder). There is no menu item to undo it and no Move ES-DE to internal storage (review round 2): see adopt-7.

### adopt-7: no way back from an adoption (review round 2, owner to decide)
- Plan: none.
- Now: once Nano uses the card's ES-DE folder (adopt-3, adopt-4, adopt-5), nothing in build 43 takes it back to the internal folder. The internal ES-DE folder and Nano's files in /data/system are left as they were, so nothing is lost, but the only way back is by hand as root (the properties `esdeUseCard` sets: `persist.gammaos.nano.esde.dir`, `persist.gammaos.scraper.dir`, `persist.gammaos.nano.esde.mediadir`), which has not been tried. The release notes ask testers to report wrong lists rather than change anything.
- Options: (a) leave it for build 43 (recommended: the adoption only reads what Nano itself wrote on the card, and testers report); (b) a "Use internal ES-DE folder" item in Quick Menu > Device or the microSD menu that clears those properties and sets `esde_sd` to `-` (a new string in 21 languages); (c) a property that reverts it at the next start.
- To change: `esdeUseCard` (NanoSdMove.cpp) is what (b) or (c) would undo.

### adopt-6: a failed emulator adoption is tried again when the card comes back
- Plan: the task (retried "at the next boot/card mount").
- Chosen: `sys.gammaos.nano.emu_sd_adopt_failed` is cleared when no card is in, so taking the card out and putting it back tries the adoption again. Before, only the next start did.
- To change: the `card.empty()` branch in `emuSdTick` (NanoSdMove.cpp).

## autores: Auto picks the monitor's native resolution (auto_native_resolution_plan.md)

The owner's rules are used as written (native mode at the rate nearest 60 Hz, native 4K to 1080p60, wider than 16:9 cropped to 16:9 at its height, 1080p60 then test 42's order as the fallback, a saved choice wins, Dual Screen's under-50 Hz rule). The entries below are what the plan left open.

### autores-1: no rate under 50 Hz at the native size
- Plan: "the rate nearest 60 Hz that the Cube offers" (no lower limit given).
- Chosen: at the native size Auto takes only rates of about 50 Hz or more (49 Hz and up, as test 42's Auto counts them). A monitor whose native size the Cube offers only at 30 Hz (a dock with fewer lanes) gets 1080p60 instead, so games keep their speed. 1440p at 50 Hz is still picked over 1080p60 when it is the nearest rate the Cube has at 1440p.
- To change: the `rates[i] < 50f - NOMINAL_HZ` line in the native `autoMode` (GammaosScreenArrangement.java).

### autores-2: where the EDID comes from, and when it counts
- Plan: read `/sys/class/drm/card0-DP-1/edid` in system_server.
- Chosen: read when SurfaceFlinger reports the monitor (a connect, a hotplug change), not at every mode decision. Used only when the EDID's PnP id and product code are the ones in the display's `DeviceProductInfo` (so a stale or other display's EDID is never used), with a valid header and base-block checksum. Otherwise Auto is test 42's. Only `card0-DP-1` is read: an HDMI connector on another device is not.
- To change: `gammaosReadNativeSize` (LocalDisplayAdapter.java) and `GammaosEdid.DP_EDID`.

### autores-3: which timing is the native mode
- Plan: "the first detailed timing descriptor's active size".
- Chosen: the first of the base block's four descriptors that is a timing (it is the first one in any EDID that follows the standard). An interlaced timing counts both fields' lines (1080i is 1920 x 1080).
- To change: `GammaosEdid.parse`.

### autores-4: the crop's rounding
- Plan: "(height x 16 / 9) x height".
- Chosen: whole-number division, rounded down. The plan's sizes come out exact (2560, 1920, 3840). 1366 x 768 is a hair wider than 16:9 and crops to 1365 x 768, which no monitor lists, so it falls back to 1080p60 as the plan says.
- To change: `GammaosScreenArrangement.nativeSize`.

### autores-5: one "(native)" mark, at the cropped size
- Plan: "Mark the native mode in Output Resolution, for example 2560 x 1440 (native)".
- Chosen: one entry only: the entry at the native size (cropped to 16:9, as Auto uses it) with the rate nearest 60 Hz. A 4K TV marks "4K60 (4:2:0) (native)", not 4K30 too; a 3440 x 1440 ultrawide marks "2560 x 1440 (native)". system_server gives Nano the size as a new `native WxH` line of `gammaos-monitor-mode list`. Auto's row already named what Auto picks ("Auto (2560 x 1440)"); it is unchanged.
- To change: `monmode::nativeIndex` (NanoMonitorMode.cpp), `monitorModeChooser` (NanoMenuMonitorMode.cpp), the `native` line in `gammaosListMonitorModes` (DisplayManagerService.java).

### autores-6: the shorter texts that fit 640x480
- Plan: "Both labels must fit 640x480 in every language."
- Chosen: Output Resolution's description is now "Auto uses the monitor's own resolution at 60 Hz, or 1920 x 1080 on a 4K screen. A new mode shows for 15 s; choose Keep to keep it." (the old one said 1080p60 first; it no longer says what the row is for). The "(native)" word is "(egen)" in Danish, Norwegian and Swedish, "(własna)" in Polish, "(固有)" in Japanese, "(고유)" in Korean, "(родн.)" in Russian and "(أصلية)" in Arabic, so "4K60 (4:2:0) (native)" fits the chooser. "Auto (%s)" was already too wide in seven languages; it is now "Auto (%s)" in German, Spanish, Dutch, Polish and Portuguese, "Αυτόμ. (%s)" in Greek and "Oto (%s)" in Turkish. Checked at 640x480, 720x720 and 1280x720 (tests/unit/test_text_fit.py); at 480x640 the chooser draws these rows smaller, as before.
- To change: the strings in `monitorModeRows` and `nativeWords` (NanoMenuMonitorMode.cpp) and the same keys in the 21 `ps3xmb/i18n/*.json` files.

### autores-7: the SELinux rule
- Plan: "check SELinux access ... add the rule if needed".
- Chosen: `allow system_server sysfs:file r_file_perms;` in `system/sepolicy/private/system_server.te`. system_server could search sysfs directories but not read a plain `sysfs` file, and the DRM connector files carry no label of their own in the platform policy. Not mirrored into `prebuilts/api`: the patch mirrors only `file_contexts` there, and the freeze test checks public types only. Whether the Cube's vendor policy labels the file otherwise is not known (the Cube boots permissive, so the read works either way).
- Known: the rule goes against AOSP's full-Treble neverallow on `sysfs:file` for core domains (`private/coredomain.te`), which does not except system_server. The build accepts it because `device/phh/treble/base.mk` sets `SELINUX_IGNORE_NEVERALLOWS := true` (the patch's `gammaosota.te` and `syncthing.te` already rely on that), and init compiles the policy on the device with neverallow checks off. The rule is broad: system_server can read any `sysfs` file without a label of its own. If the vendor policy gives the connector's files a vendor type, the rule does nothing (a GSI's platform policy can't name that type). On-device step 1 (`ls -Z`) shows which.
- To change: that rule. If the device shows another label, allow that label instead.

### autores-8: a guard for Auto's native pick (review)
- Plan: none. Test 42's Auto was 1080p60, the mode the driver sets at connect, so it was the safe place to land when a stored mode crashed the Cube (the applying marker). Native Auto switches a 1440p monitor to 2560 x 1440 at every connect, a docked boot too.
- Chosen: an Auto mode the native step picked (one test 42's Auto wouldn't have given) gets the same applying marker as a stored mode: written before the mode is set, cleared after 20 s at it, or when the monitor is unplugged. Choosing Auto in Output Resolution marks it too. The markers left are settled when system_server next starts, before any monitor connects (review round 1). After a boot that ended cleanly (a reboot or power off from Android, Nano or adb: init's `on shutdown` writes `power_hold=0` in `/data/system/gammaos_clean_shutdown` and chowns it to system, which system_server reads and deletes at its start; review round 3 added the chown, without which init's root-only file could not be read and every end counted as a crash) they are only cleared, so rebooting within 20 s of a connect drops nothing. A shutdown started by holding the power button (PhoneWindowManager's or Nano's 7 s hold, nano-powerwatch's 12 s one) is not a clean end: each sets `sys.gammaos.power_hold=1` first, so init writes `power_hold=1` (review round 2; that hold is how a user gets out of a mode that hung the Cube or left the monitor black). After any other end (a panic, a hang the watchdog reset, a power-button hold, a system_server restart other than a Java crash outside the display code: see the cost paragraph) a marker drops the stored mode, as before, and adds a `nonative KEY` line to `/data/system/gammaos_monitor_modes.txt`: from then on that monitor's Auto skips the native step (1080p60 first, test 42's order). Forget Monitor Resolutions marks each monitor's native Auto pick too, and so does a native pick that only appears later (an EDID read at a later display change). Forget Monitor Resolutions keeps those lines. Choosing the native mode by hand (Keep) still works and is stored. `gammaos-monitor-mode list` prints `nativeauto on` or `off`; Nano ignores that line.
- Not covered: a monitor that shows no picture at its native mode without crashing anything, unless the user holds the power button within the 20 s. The marker clears, and Forget Monitor Resolutions puts it back at the same native Auto. Recovery is to choose another resolution by hand.
- The cost (review round 2): any crash or framework restart within 20 s of a connect counts, whatever caused it. The boot-with-monitor crash loop carried over from test 42 (an audio service crash) would turn off that monitor's native Auto for good and forget its stored mode. The release notes say so and keep telling testers not to boot docked. Merged with the owner bug fixes: a Java crash outside the display code no longer counts, at most twice in a row (the audio service's always), and the audio crash itself is fixed (fix-bootmonitor-1, fix-bootmonitor-2, fix-review1-4). A power-button hold still counts, unless system_server had just died of such a crash and had not started again to read its record: then that crash's rule applies (merge43-2).
- To change: `gammaosMarkApplyingLocked`, `gammaosSettleApplyingLocked`, `gammaosHeldChangedLocked` and `gammaosMonitorConnectedLocked` (DisplayManagerService.java), `MonitorModes.settle` and `isCleanEnd` (GammaosScreenArrangement.java), the `on shutdown` block in `system/core/rootdir/init.rc`, the `sys.gammaos.power_hold` lines in PhoneWindowManager's `mNanoPowerOff`, Nano's `powerHoldTick` and nano-powerwatch. To give a monitor its native Auto back: choose its native mode by hand and Keep it (a stored mode, not Auto), or, as root with the monitor unplugged, delete its `nonative` line and restart (system_server keeps the file in memory, so the line has to go before it starts).

### autores-9: review points not changed
- The plain "Auto" key stays "Automatisch", "Automático", "Automatycznie" and so on, while "Auto (%s)" is shorter in those languages (autores-6). The chooser shows the plain key only for a monitor with no modes, and the same key is used by other rows (Fan Speed, the DSi Dual Screen row), so shortening it would change them too.
- "Auto (2560 x 1440 at 50 Hz)" (autores-1) is drawn smaller in the chooser at 640x480, above the renderer's 0.6 floor, so it is not cut off (`test_output_resolution_rate_rows_fit`). At 480x640 it runs past the edge, as test 42's "Auto (1920 x 1080 at 50 Hz)" already did.
- To change: the "Auto" key in the 21 `ps3xmb/i18n/*.json` files; for 480x640, the side-panel chooser's floor in `renderPs3Dialog`.

## popups: Nano pop-ups for SystemUI dialogs (nano_systemui_plan.md phases 1a, 1b, 1c and S)

### popups-D4: Seedvault in Nano mode
- Plan: nano_systemui_plan.md D4 (recommended: never start it in Nano mode).
- Chosen: the recommended option. `com.stevesoltys.seedvault` is in `NanoProcessGuard.EXTRA`, so no Seedvault process starts in Nano mode (no crash on USB attach). Backup works in Android mode only.
- To change: `NanoProcessGuard.EXTRA` (frameworks/base/services/core/java/com/android/server/gammaos/NanoProcessGuard.java).

### popups-D5: System > Backup in Nano mode
- Plan: D5 (recommended: a null-safe fallback; hiding it left open).
- Chosen: the null-safe fallback only. Without the backup service the page opens Android's default backup screen, grayed out. It is not hidden.
- To change: `BackupSettingsHelper.java` and `PrivacySettingsUtils.java` (Settings). To hide it, a Nano mode check in its preference controller.

### popups-D9: the pop-up texts in other languages
- Plan: D9 (recommended: SystemUI's AOSP translations, in Phase 1c).
- Chosen: translations in all 21 i18n files, written for Nano and modelled on SystemUI's wording, not copied string by string (Nano's texts differ: "Network name (SSID)" on its own line, "Deny" and "Allow", a countdown). Checked to fit at 640x480, 720x720, 1280x720, 1920x1080 and 480x640 (tests/unit/test_thimsy_prompt.py).
- To change: the 11 keys in the 21 `ps3xmb/i18n/*.json` files and `renderPrompt` (NanoMenuPrompt.cpp).

### popups-D10: when no Nano can show a pop-up
- Plan: D10 (recommended: Wi-Fi denied at once; USB waits and is shown when a Nano is ready, denied at the timeout; no Settings fallback).
- Chosen: the recommended option. A Nano that does not answer within 3 s counts as gone; a home handing over to the overlay counts as busy for 10 s.
- To change: `ThimsyPromptPolicy.waitsForNano`, `REPLY_DEADLINE_MS`, `HANDOFF_WAIT_MS`.

### popups-D11: pop-ups over a game and over Nano's own screens
- Plan: D11 (recommended: over a game without pausing it, if the spike shows it works; over the Quick Menu or Applications on top; while the keyboard is up or an app is launching it waits).
- Chosen: the recommended option, without the spike (a device step). Over a parked overlay the layer is raised for the pop-up alone (no XMB, `drop_input` set), and lowered again after the answer. It also waits during the boot screen, first setup, a system update, a drastic-nano session, a closing app and with the screen off. If the raise does not work over some game, the pop-up times out as a deny.
- To change: `promptBusyReason` and `promptOpen` (NanoMenuPrompt.cpp).

### popups-D12: timeouts
- Plan: D12 (recommended: 60 s for both debugging pop-ups, with a visible countdown).
- Chosen: the recommended option. Nano closes a pop-up itself, as a deny, 2 s after its own 60 s.
- To change: `ThimsyPromptPolicy.answerTimeoutMs`; Nano takes the request's `timeout_ms`.

### popups-D17: which presses count for Allow
- Plan: D17 (recommended: physical controls only, if gammapad lets Nano tell its virtual pad and macros apart).
- Chosen: any key Nano reads from an input device, but not Nano's own replayed keys, scripted nav (`sys.gammaos.nano.nav`, dropped while a pop-up is up) or touch-help presses. Physical only is not possible: the built-in pad reaches Nano through gammapad's virtual pad.
- To change: `promptKey` (NanoMenuPrompt.cpp).

### popups-1: the reply carries the nonce only in an answer
- Plan: 5.2.4 (the nonce in every reply; "not treated as a secret").
- Chosen: `shown`, `busy`, `unsupported`, `error` and a deny carry "-" in place of the nonce; only an allow carries it. The Cube runs SELinux permissive, so in practice any process can read and set the reply property; the request file is readable by system and root only. With this, a process that sees a reply still can't send an allow: the nonce shows only after the user pressed Allow.
- Still open on a permissive Cube: system_server reads the reply every 150 ms, so a process could rewrite a real allow from "always=0" to "always=1" before it is read. With SELinux enforcing only Nano (bootanim) can set the reply.
- To change: `replyState` and `replyAnswer` (NanoPrompt.cpp) and `ThimsyPromptCodec.parseReply`.

### popups-2: the neverallows
- Plan: 5.2.4 (`neverallow { domain -init -system_server }` and `{ domain -init -bootanim }`).
- Chosen: `vendor_init` is excluded too. GammaOS's `vendor_init.te` lets it set any property, so the plan's rule would contradict it. The build ignores neverallows (`SELINUX_IGNORE_NEVERALLOWS`), so they document the rule.
- To change: `system/sepolicy/private/property.te`.

### popups-3: the file_contexts line is not mirrored into prebuilts/api
- Plan: 5.2.4 (mirror into `prebuilts/api/{34.0,202404}/private`).
- Chosen: not mirrored. Those policies don't declare `gammaos_prompt_data_file`, so a mirrored line would name an unknown type there. The freeze test compares public policy only.
- To change: add the line to both `prebuilts/api/*/private/file_contexts`, with the type in their `file.te`.

### popups-4: how system_server knows Nano is there
- Plan: 5.2.6 (`init.svc.<service>` plus the ready pid).
- Chosen: the ready pid only, checked against `/proc/<pid>/cmdline` (`/system/bin/gammaos-nano`). It needs no extra property rule. A Nano takes over the ready line when it is empty, handed off, or names no live gammaos-nano (Nano checks the command line the same way, so a reused pid doesn't keep the line).
- To change: `ThimsyPromptService.readNano`, `promptPoll` and `nanoCmdline` (NanoMenuPrompt.cpp, NanoPrompt.cpp).

### popups-5: the layer going down under a pop-up
- Plan: 5.2.5 (re-assert `show_overlay=1` while a pop-up is up; deny if the emergency exit hides it).
- Chosen: whatever lowers the layer (the emergency hold, a power hold, the drastic-nano relaunch gate) ends the pop-up as a deny. It is not raised again, so the user's way out always works.
- To change: `promptOnOverlayHidden` (NanoMenuPrompt.cpp).

### popups-6: the pop-up's text size
- Plan: 5.2.5 (no rule for Font Size).
- Chosen: the pop-up keeps its size whatever Font Size is set; it shrinks only to fit the screen (down to 60 %).
- To change: `unit` in `renderPrompt` (NanoMenuPrompt.cpp), `kMinScale` (NanoPrompt.h).

### popups-7: touch on a device with two panels
- Plan: 5.2.5 (touch answers the pop-up; the other panel shows "Answer on the other screen").
- Chosen: on a device with two built-in panels, or while the card is drawn, touch does not answer the pop-up; the buttons do. Nano puts touch from either panel in one space, so a tap on the card's panel could hit an Allow it does not show. Single-panel devices keep touch.
- To change: `promptTouchFrame` (NanoMenuPrompt.cpp). Touch there needs Nano to know which panel a touch came from.

### popups-8: SELinux is permissive on the Cube (review round 2, owner note)
- Plan: 5.2.4 (the property and file types keep the pop-ups' channel to system_server and Nano).
- Now: the RG Cube boots SELinux permissive (its init logs "Permissive SELinux boot"), `bootanim` is a permissive domain, and the build drops neverallows (`SELINUX_IGNORE_NEVERALLOWS`, `secilc -N`). So every "only X may set Y" rule in build 43's sepolicy (`gammaos_prompt_req_prop`, `gammaos_prompt_reply_prop`, `gammaos_prompt_data_file`, `gammaos_private_prop`) is documentation only there: any process can set `sys.gammaos.prompt.req`, `.reply` and `.ready`. What still holds: an allow needs the request's nonce, which only the request file holds, behind plain file modes (`/data/system/nano_prompt` 0700 and `current.json` 0600, system's), so no app can allow adb. Review round 2 also makes system_server take a ready line only from a gammaos-nano process running as root (`ThimsyPromptService.isNano` checks the uid as well as the command line), and corrects the comments in property.te, file.te and ThimsyPromptService.
- Still open: any app can end a Nano pop-up as a deny (a forged deny, a cancel in `.req`, a bogus ready line), which blocks the adb_usb and adb_wifi approvals in Nano mode (audit R2). Making that impossible needs the reply and the ready line out of properties (for example in the 0700 folder, which Nano as root can write), a change to Nano's and system_server's channel left for a later build.
- To change: `ThimsyPromptService.readNano`/`isNano`, `NanoPrompt.cpp`'s reply and ready writers.

## combo: the rebindable hotkey combo (hotkey_combo_plan.md phases 1-6)

### combo-D1: which combos Hotkey Combo offers
- Plan: hotkey_combo_plan.md, D1 (for build 43 the owner chose the short list).
- Chosen: Start + Select (default), L3 + R3 (only where the built-in controller has stick clicks), Off. The stored value is two keycode names (`BUTTON_THUMBL+BUTTON_THUMBR`) or `NONE`. The readers accept any two of Start, Select, L3 and R3, and Nano's menus hold back each button on its own, so a mixed pair would work, but none is offered.
- To change: `kHotkeyCombos` and `kHotkeyCombosNoSticks` in NanoMenuPS3Menu.cpp (a mixed pair also needs the plan's §9 checks).

### combo-D2: the default
- Plan: D2 (recommended: Start + Select, as before).
- Chosen: Start + Select. An update from a build with Start + Select Hotkeys Off gets Hotkey Combo Off.
- To change: `kDefault` in NanoHotkeyCombo.h, `hotkeyCombo` in ThimsyDeviceKeys.java, `hotkeyCombo` in gammapad's BrowserMode.cpp and the row's default in NanoMenuPS3Menu.cpp.

### combo-D3: the combo's buttons still reach the game
- Plan: D3 (recommended: delivered).
- Chosen: delivered, over apps and in DS games, as Start + Select always was. Known side effects with L3 + R3: M64Plus FZ's default profile gets Z and Start; drastic-nano's R3 toggles its touch cursor by default; PS2 and PS1 DualShock games get both stick clicks. HOTKEYS.md says so.
- To change: PhoneWindowManager's detector and drastic-nano's combo branch would have to swallow the buttons (adds lag, breaks hold-to-sprint).

### combo-D4: the hold to quit follows the combo
- Plan: D4 (recommended).
- Chosen: only the chosen combo held 3 s quits. With L3 + R3, Start + Select held does nothing special in a game.
- To change: a second chord state for Start + Select in PhoneWindowManager and drastic-nano.

### combo-D5: Start + Select in Nano's menus
- Plan: D5 (recommended: always opens the Quick Menu, and the chosen combo does too).
- Chosen: as recommended. With Off, Start + Select still opens the Quick Menu in Nano's menus.
- To change: `pairsRefresh` in NanoMenuInput.cpp (`mPairs[0]` is Start + Select).

### combo-D6: RetroArch's own menu combo
- Plan: D6 (recommended: Hold Start, value 7, while the combo is L3 + R3 and Universal Hotkeys is on).
- Chosen: as recommended. Only RetroArch's shipped 2 is moved, and only a 7 that Nano moved is put back, in RetroArch's default config and the one Nano's launches pass. `persist.gammaos.hotkeys.ra_combo_moved` is one marker for both files, not one per file: moving RetroArch's folder to the card (or back) copies the config with Nano's 7, and that copy is put back too. The cost: a 7 the user set in one file while Nano moved the other counts as Nano's. It runs in provisioning (each home start, before the Universal Hotkeys check) and when Hotkey Combo or Universal Hotkeys is changed, never while RetroArch runs. Left out: a third run right before a RetroArch launch; the run on the setting change does the same job.
- To change: `raComboPass` and `raComboActive` in NanoHotkeyCombo.h, `raComboSyncLocked` in NanoHotkeys.cpp.

### combo-D7: a hotkey or the Button Map Button on L3 or R3
- Plan: D7 (recommended: allowed).
- Chosen: allowed. Anbernic + L3 runs it; the combo never makes a chord with its own buttons (no "combo + L3"), and a Button Map Button that is one of the combo's buttons makes no combo chord in Nano's menus.
- To change: `hotkeyTakeButton` in NanoMenuPS3Menu.cpp could refuse or swap such a button.

### combo-D8: both buttons from one controller
- Plan: D8 (decided by the owner on 2026-11-27).
- Chosen: the same controller. PhoneWindowManager takes every input device that is not external as the built-in controller (one id), and an external one (USB, Bluetooth, gammapad's virtual pad) as itself. drastic-nano does the same by the node's bus (USB or Bluetooth is its own controller, any other bus is built-in). Nano's menus and gammapad's browser controls don't check it (gammapad merges the pads it reads into one).
- To change: `nanoComboController` in PhoneWindowManager.java, `comboController` in drastic-nano's InputMap.cpp; the rule itself is in `step` and `comboStep`. Device check: a handheld whose built-in buttons come from two nodes that report USB or Bluetooth would lose its chord (HOTKEYS.md lists the `getevent -lp` check).

### combo-D9: the button map's combo row with Controller Bindings off
- Plan: D9 (recommended: hidden).
- Chosen: hidden, also for the default Start + Select. It is hidden too with the combo Off and on a pad that lacks one of its buttons.
- To change: `chordRows` in NanoButtonMap.cpp.

### combo-D10: the time window for a pair with a stick click
- Plan: D10 (recommended: 200 ms; Start + Select has none).
- Chosen: 200 ms between the two presses for L3 + R3, in PhoneWindowManager, drastic-nano and gammapad's browser controls.
- To change: `kWindowMs` in NanoHotkeyCombo.h, `COMBO_WINDOW_MS` in ThimsyDeviceKeys.java and BrowserMode.cpp (tune on the Cube, plan §11 Q5).

### combo-1: which devices have stick clicks
- Plan: §5.1 (`"stick_clicks": false` per device after Phase 0's `getevent -lp`).
- Chosen: the field is read (default true) but no device sets it yet. The likely ones (TrimUI Brick, MagicX Mini Zero 28) share a table entry with devices that may have sticks, and none was checked. Until then L3 + R3 is offered everywhere. On a device without stick clicks, choosing it leaves no combo to press; the Anbernic or Menu button and Start + Select in Nano's menus still work.
- To change: add `"stick_clicks": false` to the device's entry in mods/device-keys.json (split the entry where a group differs).

### combo-2: what the old switch's Off becomes
- Plan: §4 rule 2 and §6.7.
- Chosen: while `persist.gammaos.hotkeys.combo` is unset or not valid, the old `persist.gammaos.hotkeys.startselect` Off means Off (every reader). At start Nano writes `NONE` for it, turns a stick-click pair into Start + Select where the device has no stick clicks, and stores a pair written in the other order as the menu lists it. The old property is left in place, unused.
- To change: the migration block next to the hotkey clean-up in NanoMenu.cpp.

### combo-3: the texts
- Plan: §2.1, §2.4, §6.10.
- Chosen: Hotkey Combo's description "In a game, the buttons shown work like %s for hotkeys; holding them 3 s quits. If a game needs them, choose another or Off." Controller Bindings: "Off until restart: games get %2$s. Shortcuts, hold to quit, browser controls, mouse mode stop. %1$s opens this menu.", or with the combo Off "Off until restart: browser controls and mouse mode stop. %s opens this menu." Toast "Games get %s" (the usual "Setting changed" with the combo Off). Quit Game Button no longer names Start + Select. The button map's RetroArch row reads "Hold Start" (new key "Hold %s"). The option names are the buttons' printed names and are not translated. The 21 languages have new translations; in Finnish and Korean the combo's name is not inflected ("%s goes to the games", "games get the %s buttons"). Nano now loads a translation whose numbered placeholders come in another order. Five retired keys were removed from every file.
- To change: `buildGpHotkeys` and `buildQuickControllerSubmenu` (NanoMenuPS3Menu.cpp) and the 21 ps3xmb/i18n files; tests/unit/test_text_fit.py checks that they fit.

### combo-4: the emulator profile notes
- Plan: §6.8 and §6.9 (a line in the RetroArch and M64Plus FZ profiles' `note`).
- Chosen: not added. The notes are added in English to the Emulator Support rows' descriptions, which have no room left at 640x480. HOTKEYS.md has both facts.
- To change: the `note` in mods/hotkeys/retroarch.json and mupen64plus-fz.json.

## mtp: MTP writes that failed partway (owner bug 1, 2026-11-29)

### fix-mtp-1: where the wakelock is held
- Bug report: new_bugs_2026-11-29.md 1a (Nano or the framework's MtpServer).
- Chosen: Nano. The USB-C thread of the Nano process that holds the USB-C lock looks once a second (`mtpActivityTick`, NanoMenuMtp.cpp). While files move it holds the `nano_mtp` kernel wakelock, re-armed with a 60 s timeout, so it lapses on its own if Nano dies. It publishes `sys.gammaos.nano.mtp_active`. Nano already sets MTP up, so no framework change is needed, and the render loop parking in sleep does not stop the thread.
- To change: `mtpActivityTick` in NanoMenuMtp.cpp. A framework version would take a wakelock in MtpServer's SendObject and GetObject paths instead.
- Changed in review round 2 (fix-review2-1): the wakelock, `sys.gammaos.nano.mtp_active` and the clocks also hold while a stopped copy is watched for a stall, through to its reset.

### fix-mtp-2: what counts as a transfer, and for how long
- Bug report: 1a ("only while the media module's /proc/<pid>/io changed in the last ~30 s").
- Chosen: the MediaProvider module's rchar + wchar growing by 256 KiB/s or more, held until 20 s after the last such second. A cable left in with nothing moving still sleeps. The screen timeout counts again from the end of the transfer. If Nano cannot read `/proc/<pid>/io`, nothing counts as a transfer (as before the fix).
- To change: `kActiveBytesPerSec` and `kActiveHoldMs` in NanoUsbGuard.h. To keep the Cube awake all the time a computer is connected, pass `up` as the activity in `mtpActivityTick`.
- Changed in review round 1 (fix-review1-3): measured on MTP's own threads (MtpServer, AsyncIO work) from `/proc/<pid>/task/<tid>/io`; writes are their wchar; the state-D check covers only those threads.

### fix-mtp-3: the clocks with the screen off during a transfer
- Bug report: 1a ("skip the powersave governor while it is held").
- Chosen: the user's performance mode (Stock by default), not Max. When a transfer starts or ends with the screen off, the clocks switch at once. The BT stability monitor follows the same rule.
- To change: `usbguard::screenOffClock` in NanoUsbGuard.h.

### fix-mtp-4: the cable debounce and the watchdog
- Bug report: 1b fixes 1 to 3.
- Chosen: a plug-in counts after 1 s. An unplug counts after 2 s with no computer on the link (the gadget not configured or suspended), or after 10 s in any case. Nothing is applied while an edge may be coming. The watchdog sets MTP up again only after two checks in a row (3 s apart) miss the host or the function link, and never for the link while files move.
- To change: the constants at the top of NanoUsbGuard.h, and `Watchdog::check` in NanoUsbGuard.cpp.

### fix-mtp-5: MTP is still applied with a charger typed as a computer's port
- Bug report: 1b fix 4 ("never apply when only a charger is present").
- Chosen: not done. Nano's own apply is what brings MTP up when Android's start of MtpService fails, and the gadget may not reach "configured" before it. A charger has no transfer to interrupt.
- To change: in `usbModeTick`, skip `usbApplyAsync` until the gadget state has left "not attached".

### fix-mtp-6: the USB-C monitor fix and computers
- Bug report: 1c.
- Chosen: a new partner is never tried in its first 4 s (`kHostWaitMs`), so a computer can enumerate the Cube first (then it is left alone all plug-in long, as before). A source with only the default USB current (`power_operation_mode` "default", as a USB-A port gives) that the charger manager typed a computer's port (`usb/online` 1) is left alone too, even when it never enumerates. The gadget states "attached" and "powered" do not count as a computer: a monitor's power could give them.
- To change: `kHostWaitMs` in NanoTypec.h, and the USB-A branch in `typec::step` (NanoTypec.cpp). If a monitor reads "default" and usb online 1 (device step 6), remove that branch.
- Changed in review round 1 (fix-review1-1): the USB-A branch is removed, and the try waits for Nano's USB set-up instead.

## plugwake: the screen going on and off with power plugged in at 100 % (owner bug 2, 2026-11-29)

### fix-plugwake-1: what counts as a real plug-in or unplug
- Bug report: new_bugs_2026-11-29.md 2 ("keep it on but debounce it").
- Chosen: Wake on plug stays on. A window of 20 s. A plug-in wakes the screen only after the power was out for 20 s or more (or the first plug-in since boot). An unplug or an AC/USB type change wakes it only after the power was steady for 20 s or more. Any change inside the window is no user activity either, so a source that keeps flipping does not hold the screen on. The times count deep sleep, so a Cube that slept unplugged wakes when it is plugged in. `dumpsys power` shows `mGammaosPlugWake`, and logcat has "Plug change not waking" for each change that does not wake.
- To change: `WINDOW_MS` in GammaosPlugWake.java (PowerManagerService's folder). To turn the screen wake off for every plug change, turn off Lineage's Wake on plug setting (`wake_when_plugged_or_unplugged` in LineageSettings.Global), or set `config_unplugTurnsOnScreen` to false in an overlay.
- Changed in review round 2 (fix-review2-3): at 95 % or more, a source that comes back by itself within 5 minutes of switching off no longer wakes the screen again. One case is left: a source that stays off 5 minutes or longer at full charge still wakes the screen each time it comes back.

### fix-plugwake-2: a full battery, and an unplug with the screen off
- Bug report: 2, causes 1 and 3.
- Chosen: with the battery at 95 % or more, an unplug or a type change never wakes the screen. It still counts as user activity. The first plug-in after a real unplug still wakes it at any charge. An unplug with the screen off waits 10 s and wakes the screen only if the power is still out then. A blip (the power back within 10 s) never wakes it. A suspend blocker (`PowerManagerService.GammaosPlug`) keeps the CPU up for those 10 s, so the check runs on time. This holds for any screen off, not only Nano's.
- To change: `FULL_LEVEL` and `UNPLUG_WAIT_MS` in GammaosPlugWake.java. `UNPLUG_WAIT_MS` must stay below `WINDOW_MS`, and GammaosPlugWakeCheck checks that.

### fix-plugwake-3: Nano's USB-C monitor try and a charger
- Bug report: 2 cause 2 (the try cuts a non-PD charger for 5 to 12 s).
- Chosen: no try while the screen is off (`sys.gammaos.nano.screenoff` is 1, or `sys.screen.state` is off). The try waits and runs once the screen is on, so a monitor plugged in while asleep still gets its picture after a wake. With the battery at 95 % or more, a source that did not negotiate is left alone for the plug-in when the charger manager typed it a wall charger (`power_supply/ac/online` 1), or when it gives only the default USB current (a USB-A charger). A source that offers Type-C current and is not typed a wall charger is still tried at full charge, because the KTC and LG monitors need the try for a picture. Below 95 % nothing changed. The low-battery guard (below 10 %) is as it was.
- Not done: remembering a charger for a minute after its try, as the bug report suggested. Nano cannot tell a charger from a monitor plugged in after it, so a monitor swapped in within that minute would get no picture. The framework fix already stops the wakes.
- To change: `kFullPercent` in NanoTypec.h, and the full-battery branch in `typec::step` (NanoTypec.cpp). If a monitor reads `ac/online` 1 (on-device step 5), drop `v.acOnline ||` from that branch.
- Changed in review round 1 (fix-review1-2): only `ac/online` 1 counts now; the default current alone no longer does.

## wide1440: hakuX rebooting the Cube on a 2560 x 1440 monitor (owner bug 3, 2026-11-29)

### fix-wide1440-1: which modes get one layer
- Bug report: new_bugs_2026-11-29.md device evidence 5 (HW overlays off fixed it).
- Chosen: every external display whose mode is wider than 1920, the driver's own bypass rule (P2 in scripts/sprd_drm.py). It holds in Mirror, Docked and Dual Screen, for every app, and nothing turns it off. 1920 x 1080 and narrower keep the composer's own composition, so 1080p costs no GPU time. The GPU now draws every frame at 1440p and 4K30 (4K60 4:2:0 already did).
- To change: `kNormalMaxWidth` in GammaDpuBypass.h (SurfaceFlinger's folder), and `SurfaceFlinger::gammaNeedsSingleLayer` for which displays count. If the driver's bypass rule changes, the test test_the_width_is_the_drivers fails until both agree.

### fix-wide1440-2: the earlier hakuX 1440p patches
- Bug report: 3 (fix options 1 and 2).
- Chosen: kept 0005 (density and the other display changes in configChanges), because a density change must not end a running game. Dropped 0006 (hold the window) and 0007 (cap the swapchain at 1920 x 1080). Both were guesses at the 1440p reboot before the device showed its cause, the two layers. Neither ran on a Cube. THIMSY_BUILD in tools/hakux/build.sh is now 2. mods/added-apps.txt still installs the mirrored thimsy1 until thimsy2 is built and mirrored. The README says so, and test_hakux accepts the build before while it does.
- To change: build hakuX (`docker compose run --rm hakux`), mirror `hakuX-1.3.0-a7cdb5a-thimsy2.apk` with its source and manifest, update its line in mods/added-apps.txt, and drop "not built or mirrored yet" from the README. To bring back 0006 or 0007, restore them from the build 43 work notes and add them to tools/hakux/patches/series.

### fix-wide1440-3: no kernel guard yet
- Bug report: device evidence 5 ("Optionally also make the kernel module refuse more than one plane in bypass").
- Chosen: not done for build 43. It needs a new code cave in sprd-drm.ko and a device run. The SurfaceFlinger rule already keeps every layer but the client target off DPU1. A composer that sends two layers on its own (outside SurfaceFlinger) could still hang it.
- To change: add a patch to scripts/sprd_drm.py that drops planes past the first in bypass in the atomic check, checked with llvm-objdump (dp_dock_findings.md B43-4).

## gamepad: hakuX controls, rumble on the pad in use, one gammapad (owner bugs 4 and 5, 2026-11-29)

### fix-gamepad-1: no change to the controls
- Bug report: new_bugs_2026-11-29.md 4, device evidence 3 and 4 (the 11:25 capture), and the owner's final rule of 2026-11-29.
- Chosen: no code change. The code gives an external pad to hakuX by position with ABXY Swap off. The EasySMX X05 (2345:e035) is not the built-in pad, so nothing is swapped (`mSourceNintendo` is false). It has no key layout of its own, so gammapad's key map is Generic.kl's identity. Android reads the virtual pad (045e:0b13) with the same codes, and hakuX's default profile binds Xbox A to `BUTTON_A`. ABXY Swap on swaps every pad, in hakuX too. A host test (gammapad's InputTransformer_test.cpp) now holds this rule. The README and HOTKEYS.md say it in plain words.
- To change: the swap is step 1b of `InputTransformer::transform`. A per-emulator rule would read `sys.gammaos.gamepad.fg_pkg` in `GamepadManager::checkForegroundApp`.

### fix-gamepad-2: what "the pad in use" is
- Bug report: 5 (fix 1, "the source pad that last sent input").
- Chosen: the pad whose button was pressed last, or whose d-pad hat was pushed. Sticks and triggers do not count, so a resting pad's drift never takes the rumble. Only a device with gamepad buttons (BTN_SOUTH to BTN_THUMBR) counts, so a captured System Control or Consumer Control node, or the volume keys, never does. Before any press, and after that pad is unplugged, the built-in pad counts.
- To change: `isPadPress`, `hasPadButtons` and `chooseRumbleRoute` in gammapad's RumbleRoute.h (with RumbleRoute_test.cpp).

### fix-gamepad-3: Auto is the existing Auto-detect, no new setting
- Bug report: 5; the owner's "default Auto".
- Chosen: no new menu row and no new strings. Vibration Device's existing Auto-detect row (`persist.gammaos.gamepad.ff_vibrate_device` empty, the default) is Auto. A device chosen there still wins. A captured pad of that name that can rumble gets every rumble. Else the device is opened by name, as before (the direct path). A name that is not found works as Auto. PWM Enable and PWM Intensity still apply to the Cube's motor only.
- To change: add a row to `buildGpRumble` in NanoMenuPS3Menu.cpp and a property that `ForceFeedback::loadConfig` reads.

### fix-gamepad-4: the Vibration Device is never gammapad's own pad
- Bug report: device evidence 4 ("tell them apart by phys/VID:PID, never by name").
- Chosen: the name lookup skips every device whose phys starts with `gammapad-`. gammapad's virtual pad is also called "Xbox Wireless Controller", and rumble written to it would come back to gammapad. A real Xbox pad that gammapad captures (and hides) is found among the captured pads instead.
- To change: `resolveFFDevicePath` in ForceFeedback.cpp.

### fix-gamepad-5: an update goes in the same slot
- Bug report: none (found while reading the code). Games upload a rumble again every 50 ms or so to change its strength (the test 42 log).
- Chosen: an update of an effect a pad already has goes into that pad's slot. Before, each update took a new slot until the pad had none left. An effect reaches a pad when it first plays there, not at upload, so a pad plugged in later gets it too.
- To change: `ForceFeedback::handleUpload` and `playOnPad`.

### fix-gamepad-6: one gammapad at a time
- Bug report: device evidence 1 (a second gammapad, pid 7897, beside the init service for 2 minutes).
- Chosen: at start, before it touches a property or a device node, gammapad binds the abstract socket name `gammapad_instance` and keeps it. A copy that finds the name taken logs "Another gammapad is running; this copy exits" and exits with 1. If the check itself fails (no socket, or a refused bind), gammapad runs as before and logs a warning. If a stray copy started first, init's service exits, and init starts it again after its usual delay, once the stray copy is gone.
- To change: InstanceLock.h and `main` in gammapad's main.cpp.

### fix-gamepad-7: quieter rumble logs
- Bug report: device evidence 1 and 2 (logd at 15 % CPU from gammapad's per-batch line; build 43 already logs "Device maps set" only when the maps change).
- Chosen: the lines gammapad logged for every rumble event (FF play/stop, FF upload, Sending PWM vibration, Bridge send OK, Direct FF) are VERBOSE now, which logd drops by default. A change of the pad in use, and of where rumble goes, is logged once, at INFO.
- To change: the `LOG(VERBOSE)` lines in ForceFeedback.cpp and `GamepadManager::handleUinputEvent`.

## nanousb: Nano's USB, dock and MTP robustness (owner bug fixes, 2026-11-29)

### fix-nanousb-1: when a copy to the Cube counts as stuck
- Bug report: device evidence 2 (the copy stopped halfway with the link up; `svc usb setFunctions` none, then mtp, brought the Cube back without a replug).
- Chosen: 25 s with no progress (`kStallMs`). Stuck means all of these: files moved (256 KiB/s or more), then the MTP host moved less than 64 KiB a second (the computer quiet); a storage file that the host has open for writing, written in the 15 s before the flow stopped, is still open at the same size; no thread of the host is in state D (waiting on the card or on its own FUSE daemon); and the kernel has less than 4 MiB to write back (Dirty + Writeback in /proc/meminfo). Any byte added to the file, or a thread in D, starts the 25 s again, so a slow card that still takes data is never reset. A closed file means the copy ended. Then one reset, and none until files move again, at most one per 2 minutes. Everything is read from /proc (`/proc/<pid>/io`, `task/*/stat`, `fd`, `fdinfo`, a stat of the open file). Only files below FUSE are looked at (`/mnt/media_rw`, `/data/media`, `/mnt/pass_through`, and `/storage` as the media module's own mount namespace names it, where it is the storage below FUSE): a stat through FUSE (`/mnt/user`) could wait on the stuck host itself. One false reset is possible: a copy ends just as another app (an emulator under the overlay) writes a file it keeps open through FUSE, and that file then stays the same size for 25 s. The computer then sees the Cube once more, with no copy running, so nothing is lost.
- To change: `kStallMs`, `kStallQuietBytes`, `kStallFreshMs`, `kStallRetryMs` and `kPendingKb` in NanoUsbGuard.h, and `Stall::update` in NanoUsbGuard.cpp.
- Changed in review round 1 (fix-review1-3): measured on MTP's own threads (MtpServer, AsyncIO work) from `/proc/<pid>/task/<tid>/io`; writes are their wchar; the state-D check covers only those threads.
- Changed in review round 3 (fix-review3-2): `/storage/...` links count too. The media module's files read `/storage/...` in its own namespace, so without them the watchdog never saw the file and never reset.

### fix-nanousb-2: what the reset does, and copies from the Cube
- Bug report: device evidence 2, fix (1).
- Chosen: Nano's own File Transfer set-up (`usbApplyAsync`): `gammaos-net usb none`, 1.5 s, then `gammaos-net usb mtp`, the same `setFunctions` path that worked on the Cube, with the media module pinned again. It logs "usb: mtp transfer stuck". Only copies to the Cube are watched. A copy from the Cube to a computer has no file that grows, so there is no safe sign of progress to watch.
- To change: the reset is the `usbApplyAsync(usbModeProp())` call in `mtpActivityTick` (NanoMenuMtp.cpp). Watching reads too would need a progress measure for a read-only file (its fdinfo `pos`, if MtpServer does not use `pread`).

### fix-nanousb-3: which card scans wait for a computer's writes
- Bug report: device evidence 2, fix (2) (the background scan thread every 32 s during the copy).
- Chosen: the 30 s ROM rescan (and a rescan queued behind a running one), and the music, photo and video scans that wait for storage. A computer writing counts when the MTP host's `write_bytes` grows by 256 KiB/s or more, and until 30 s after the last such second (`kWriteHoldMs`), or while a stopped copy is being watched. A copy from the Cube does not pause them. The Rescan Games action, the first scan after boot and a scan already running are not held: the user asked for them, or they are already reading. `sys.gammaos.nano.mtp_writing` says it, for both Nano processes.
- To change: `kWriteHoldMs` in NanoUsbGuard.h, and the `!mtpWritingNow()` checks in NanoMenu.cpp's render loop.
- Changed in review round 1 (fix-review1-3): measured on MTP's own threads (MtpServer, AsyncIO work) from `/proc/<pid>/task/<tid>/io`; writes are their wchar; the state-D check covers only those threads.

### fix-nanousb-4: when Nano may set the USB functions
- Bug report: device evidence 4 ("usb: applying mtp" at the dock attach, during the DR swap; "write UDC: No such device", adbd looping on FUNCTIONFS_BIND, `GammaosNet usb none` at 100 % CPU).
- Chosen: only once the port has been a USB device for 3 s after a plug-in (`kDeviceSteadyMs`), with the gadget controller registered (`/sys/class/udc` has an entry) and no PD port with a partner in the host data role. Nothing is applied while docked, and a set-up already running stops when the port turns host. When the port becomes a device again without an unplug, File Transfer is set up again. The PMIC's port (no PD) is not asked, so a wrong role there cannot block a computer. MTP now comes up about 3 s later after a plug-in than before (4 s after the cable flag).
- To change: `kDeviceSteadyMs` and `DeviceRole` in NanoUsbGuard.h/.cpp, and `udcPresent` and `typecHostPartner` in NanoMenuMtp.cpp.

### fix-nanousb-5: what wakes the Cube when a dock or monitor connects
- Bug report: device evidence 4 (Nano slept the Cube, and a monitor plugged in 20 s later stayed dark until a wake).
- Chosen: docked means a DisplayPort connector is up, a partner shows a DisplayPort alternate mode that can show a picture, or a PD partner made the Cube the USB host. A change to docked while Nano has the screen off wakes it. Nano's own sleep (the home) listens to the kernel's Type-C and DRM uevents (with EPOLLWAKEUP, like the input) and also looks every 5 s, and wakes fully, as the power button does. Under an app (the overlay), the USB-C thread asks Android to wake (`sys.gammaos.nano.dowake`). Android mode's own sleep is left to Android's Wake on plug (fix-plugwake-1). Not covered: a monitor that needs Nano's power try for a picture (no PD, the KTC and LG). The try waits for the screen on (fix-plugwake-3), so that monitor needs a button press, then the try runs.
- To change: `usbguard::docked` and `DockWake` in NanoUsbGuard.h, `NanoMenu::dockedNow` and `dockTick` in NanoMenuMtp.cpp, and the dock lines in `enterDrmSleep` (NanoMenuInput.cpp).

### fix-nanousb-6: a controller wakes a docked Cube
- Bug report: the owner ("when docked, any controller input or the power button wakes it").
- Chosen: asleep on a dock with outside power (the battery charging, full or held, or ac/usb online), Nano holds the `nano_dock` wakelock (60 s, re-armed every second), so the SoC does not suspend and the controllers stay live. In Nano's sleep, any key or button press (not a release or repeat, not touch or pen codes) and any d-pad hat push wakes it. Sticks never do, because they drift. Under an app, Android does not wake on a gamepad button (inputflinger's external-device wake is off in this tree), so gammapad wakes it (fix-review3-1). On battery alone, or undocked, nothing changed. Not covered: a pad plugged into the dock while asleep is not watched by Nano's sleep loop (the dock connection itself wakes it).
- To change: `holdDockAwake`, `dockPadWake` and `dockWakeInput` in NanoUsbGuard.h/.cpp, `dockTick` in NanoMenuMtp.cpp, and gammapad's DockWake.h.
- Changed in review round 3 (fix-review3-1): this entry first said Android wakes on a pad's button under an app. It does not, so the SoC was held up with the screen dark. Now gammapad wakes it.

## nanomode: Nano mode stability (owner bug fixes, 2026-11-29)

### fix-nanomode-1: what happens to an app that never runs in Nano mode
- Bug report: device evidence 3 and 4 (a stale `WifiDebuggingActivity` task came forward under hakuX in Nano mode, SystemUI crashed at once, and the screen stayed gray with no focus).
- Found: build 43 already stops new SystemUI activities in Nano mode (ActivityStarter aborts the start, ProcessList refuses the process, and Wi-Fi and USB debugging ask through Nano's pop-ups). Nano mode is chosen at boot, so no live task of Android mode can be there. A record that still comes forward (from a path that skips the start check) would get no process and freeze the screen as on 2026-11-29.
- Chosen: when such a record comes forward (ActivityTaskSupervisor.startSpecificActivity), it is finished, and the next task or Nano's home comes forward. This covers SystemUI, Seedvault and Android's launcher. It is logged once a minute per activity ("GammaOS Nano: refused activity ...; finishing it"). Tasks in the recents list are not removed at boot: Nano has no recents screen, and any of them that is opened is finished this way.
- The Back key with device id -1 that uncovered the task was right: it was PhoneWindowManager's own Back, sent on the release of a short press of the Back key over an app (`nanoInjectBack`). hakuX finished its library screen on it, as it should.
- To change: the `NanoProcessGuard.refusesNow` branch at the top of `startSpecificActivity` in ActivityTaskSupervisor.java.

### fix-nanomode-2: HOME in Nano mode
- Bug report: device evidence 4 (`am start` HOME in Nano mode started Trebuchet, which crash-looped about 3 times a second).
- Chosen: Trebuchet (`com.android.launcher3`) joins SystemUI and Seedvault in NanoProcessGuard, so no activity, service or process of it starts in Nano mode. A HOME intent that resolves to it is refused, and the app in front stays. Nano's own home path, when it cannot start the app it was asked for, now shows Nano (raises the overlay, or restarts Nano when the overlay is off, as its crash-loop path does) instead of falling back to Android's home. Other apps with a HOME screen (ES-DE) still run in Nano mode as apps.
- Not done: a HOME intent from an app over a game does not bring up Nano's menu. Nano's quit paths (long Back, the Quick Menu) do that.
- To change: `LAUNCHER3` and `EXTRA` in NanoProcessGuard.java, and the `if (minimalBoot)` block before the standard home in RootWindowContainer.startHomeOnTaskDisplayArea.

### fix-nanomode-3: a mouse event for a display without a mouse controller
- Bug report: device evidence 3 (tombstone_01, 2026-11-28 20:32:24: system_server aborted in InputReader, "There is no mouse controller created for display 0").
- Found: InputReader sends a device's new info after the motion events of the same read. So a mouse that was just added, or whose display just changed, can move before PointerChoreographer has a controller for its display. The log has gammapad's "Thimsy Virtual Mouse" (browser mouse mode) added at 20:32:04 and two orientation changes (20:32:12 and 20:32:21) before the abort, with no display added or removed. The exact trigger is not proven.
- Chosen: the controller is created when the event comes, as Android 15 does, with one warning line, instead of aborting system_server. The next device change keeps or removes it as usual.
- To change: `ensureMouseControllerLocked` in frameworks/native/services/inputflinger/PointerChoreographer.cpp.

### fix-nanomode-4: SurfaceFlinger's fence wait in the 4:2:0 converter
- Bug report: device evidence 3 (tombstone_00, 2026-11-27 21:45:37: SurfaceFlinger fdsan abort, fd 38 closed inside eglCreateSyncKHR while a unique_fd owned it, from ThimsyYuvConverter::State::wait).
- Chosen: wait() lets go of the fd before eglCreateSyncKHR, as SkiaGLRenderEngine does, and waits on its own dup if the GPU wait fails. If the driver ever fails to make the sync, the fd is not touched again (at most one is lost), and every later wait is a CPU wait, so no more can be lost.
- To change: `wait` and `cpuWaitsOnly` in ThimsyYuv420Converter.cpp.

## dptxpanic: the kernel panic when a dock is pulled during link training (owner bug fixes, 2026-11-29)

### fix-dptxpanic-1: fix F ships in the release's DisplayPort driver
- Bug report: device evidence 4, reboot 3 (pstore `reboot3/pst3/dmesg-ramoops-0`: a synchronous external abort in `dptx_core_program_ssc+0x1c8` from `dptx_threaded_irq+0x180`, irq/76-dw_dptx, 1 s after the dock's HOT_PLUG, at the moment pd_event's unplug path printed "dp suspend OK").
- Chosen: pd_event's unplug path takes the interrupt thread's own mutex before it powers DisplayPort down and lets it go after its flag is clear (fix F, `IRQ_LOCK_PATCHES` in `scripts/sprd_drm.py`, dp_dock_findings.md section 14). It is on by default in every variant, like fixes B and E, so the release's modules change: vendor_dlkm `47ad1bd2...` (MOD-Y1-E `6eefac58...` plus 15 words), recovery `ffa6102f...` (was `c7e8c829...`). Neither has run on a Cube. Every word was checked with AOSP llvm-objdump, on a model of the unplug path, and against the real module's relocations and alternatives (`SprdDrmIrqLock` in tests/unit/test_vendor_patches.py).
- Why: the panic reboots the Cube whenever a dock or cable is pulled in the first seconds after a plug-in, which is easy to do by hand. The fix uses the handler's lock as it is, adds no relocation, and cannot deadlock (only the handler takes that mutex, and neither side waits for the other under it). The cost: an unplug during link training now waits until the training gives up (its AUX and PHY timeouts, up to a few seconds) before DisplayPort is off, and the Type-C PD thread waits with it.
- Not done: the hard interrupt handler and the encoder's enable and disable paths take no lock (dp_dock_findings.md B43-8).
- Device test plan: TODO.md, "Build 43 owner bug fixes (2026-11-29)", the dptxpanic section (the dock with its charger first, pulled within 1 s, 20 times; then irqfix/NOTES.md's plug, sleep and replug steps).
- To change: `IRQ_LOCK = False` in `scripts/sprd_drm.py` builds MOD-Y1-E and the plain module before fix F again (patch_release then pins `RELEASE_NOLOCK_SHA256`); REFRESH_MODES=1 needs fix F on (its pin `REFRESH_SHA256` is with it).
- Checked in review round 2 (fix-review2-6): no kernel code waits for the PD side's lock under the dptx mutex, so the wait cannot deadlock. The PD side waits with its TCPM lock held, for at most a link training's timeouts.

## bootmonitor: booting with a monitor attached crash-looped system_server (known since test 42, 2026-11-29)

### fix-bootmonitor-1: the accessory-plug unmute waits for AudioService, it is not dropped
- Bug report: dp_dock_findings.md section 12 and `out\dp-evidence\test42\B2-hang\logcat-afterboot.txt` (158 restarts in 13 min). The log has only two crashes: 92 in `postAccessoryPlugMediaUnmute` (the audio handler is null) and 66 in `onAccessoryPlugMediaUnmute` (`mNm` is null). No other crash, native crash or watchdog kill is in that loop.
- Found: AudioDeviceBroker's constructor runs inside AudioService's constructor, and GammaHDMI's UniSoc path sends MSG_TOGGLE_HDMI from it. The broker's thread registers the monitor's audio about 30 ms later, before AudioService has made its audio handler. Restarts that got past that hit `mNm`, which AudioService sets only in `onSystemReady()`.
- Chosen: an unmute asked for before `onSystemReady()` waits, once per device, and is sent right after `mNm` is set (`GammaosEarlyUnmutes`, used by `postAccessoryPlugMediaUnmute` and `onSystemReady`). `onAccessoryPlugMediaUnmute` also skips an unmute that finds `mNm` null, with a warning. The monitor's audio is still registered from the broker's constructor, so the sound goes to the monitor from the start, as before.
- Why wait and not drop: the unmute does nothing for the monitor (HDMI is not in Android's unmute-on-plug set), but it matters for headphones, a USB headset or Bluetooth audio connected at boot. Waiting keeps Android's own behaviour for them.
- To change: drop the early unmutes instead by returning without `sendNow` in `postAccessoryPlugMediaUnmute` and removing the `ready()` loop in `onSystemReady` (AudioService.java). Or register the monitor's audio only from the broker's `onSystemReady()` (the `sendMsgNoDelay(MSG_TOGGLE_HDMI, ...)` in both AudioDeviceBroker constructors); the sound would then reach the monitor a few seconds later in the boot.

### fix-bootmonitor-2: a system_server crash outside the display code doesn't count against a monitor's mode
- Found: each restart of that loop came within 20 s of the monitor's connect, so the applying marker (a stored mode, or a mode native Auto picked) was left. The next start had no clean-shutdown file and dropped the monitor's stored mode and wrote `nonative` for it, for good.
- Chosen: when system_server dies of an uncaught Java exception with no frame in the display code (`com.android.server.display.`, `com.android.server.wm.Display*`, `android.hardware.display.`, `android.view.Display*`, `android.view.SurfaceControl*`, in the exception or its causes), DisplayManagerService writes `/data/system/gammaos_framework_crash` (the thread and the exception, one line) before Android's own crash handler runs. The next start reads and deletes it, logs it, and treats the markers as after a clean shutdown: they go, and the stored mode and native Auto stay. Panics, hangs, watchdog kills, native crashes, SurfaceFlinger restarts and Java crashes with display code on the stack still drop the mode, as before.
- Why: a crash elsewhere says nothing about the mode, and a crash loop like test 42's would otherwise cost the monitor its 1440p Auto at every docked boot. The risk: a mode that makes other code crash, with no display class on the stack, now loops until the monitor is unplugged instead of falling back to 1080p60.
- Not done: monitors that a crash loop already marked keep their `nonative` line. Choosing the monitor's own resolution by hand brings it back (README, Kept modes), or `adb shell su -c "sed -i '/^nonative /d' /data/system/gammaos_monitor_modes.txt"` and a reboot.
- To change: `DISPLAY_CODE` in GammaosScreenArrangement.java, or remove the `gammaosWatchFrameworkCrash()` call in `DisplayManagerService.onStart` to count every system_server restart again.

## prswap: a charger plugged into a dock after the dock is on the Cube (owner bug fixes, 2026-11-29)

### fix-prswap-1: the power-role swap is a build switch, off by default
- Bug: a dock or dongle plugged into the Cube before its charger keeps taking power from the Cube, and the Cube never charges. So does a dock whose charger is pulled and plugged in again (dp_dock_findings.md D-12, D-43, "Dock charger replug"; out\dp-evidence\test43\dongle_power_in.md).
- Found: the vendor's swap of power roles is off. The PD controller (pd@e00) has no `use-pdhub-c2c`, so a power_role write logs "can't power role swap" and does nothing, and a dock's own PR_Swap is accepted but the PMIC's half never runs (usb_c_dock_plan.md R3; DK1.kmsg "use_pdhub_c2c = 0").
- Chosen: `scripts/patch_dtbo.py --pr-swap` adds that one flag to TH2's PD controller node (usb_c_dock_plan.md stage 1c), nothing else. `build.sh PR_SWAP=1` (with SYSTEM_IMG and DOCK_FIX=1) ships it as `..._v1.0a_PRSWAP.pac`. `PR_SWAP=0` is the default, so build 43's release dtbo is still TH2 (`c87ece8c`), as in test 42.
- Why off: stage 1c has never run on a Cube. The flag changes every USB-C attach (Try.SNK, the PMIC's swap registers, the PD clock, another plug-in path in sc27xx_pd), and the dtbo is also used by recovery and off-mode charging, which run the stock modules. The code and the recorded evidence cannot show the PC cable, chargers, HDMI adapters, OTG devices, recovery and off-mode charging safe with it. The device matrix in TODO.md ("prswap") must pass first.
- The pin: `prswap_sha256` is `5fd109003ea5f57d286717e08908fc10996dc85b7ac95b1632cbd7d2d6ab2010`. It was made from the stock dtbo (`ca5a55ff`) with AOSP's avbtool and test key, which give TH2 byte for byte. Against TH2 only entry 2's `/fragment@14/__overlay__ use-pdhub-c2c` differs, and `avbtool verify_image` passes. The merge check with fdtoverlay did not run here (no fdtoverlay in this WSL); the build's Docker image runs it.
- To change: `PR_SWAP="${PR_SWAP:-0}"` in build.sh. To ship it by default after the matrix passes, make the PRSWAP image the device's `tested_sha256` in patch_dtbo.py, the way TH2 became it.
- Rollback: an Update (ThimsyInstaller) with a build made with `PR_SWAP=0` writes TH2 to both dtbo slots. If the Cube does not boot or its port does not charge, a Full install from download mode (in ROM) of build 43 or test 42 does the same, and erases user data.

### fix-prswap-2: Nano's part follows the device tree, not a build property
- Chosen: Nano runs the swap only when the PD port's own device tree node has the flag (`/sys/class/typec/<port>/device/of_node/use-pdhub-c2c`, read-only). Without it Nano reads nothing more and writes nothing.
- Why: the same system image can meet either dtbo (an Update of another build, the installer's rollback). The flag is what turns the kernel's swap on, so Nano's part is on exactly when the swap can work.
- To change: `swapEnabled()` in NanoMenuMtp.cpp.

### fix-prswap-3: one PR_Swap request, not a re-attach as a sink
- Chosen: Nano writes `sink` to the PD port's power_role once, which sends one PR_Swap. A dock with its charger accepts and powers the Cube; the Cube stays its USB host. One without refuses or does not answer, and tcpm keeps the Cube the source with VBUS, the contract and the picture as they were (vendor source, `zte/sprd_tcpm.c:2142-2146`, `:4166-4173`; not seen on a Cube).
- Why not a sink re-attach (port_type `sink`, then back): it goes through PORT_RESET, and the PMIC's `set_cc` and `start_drp_toggling` are stubs, so the port most likely stays blind until a replug (dongle_power_in.md section 4). A dock without its charger would then lose VBUS and its picture.
- Not covered: a dock whose charger was pulled and plugged in again and that then answers no offer ("SRC_READY without a contract"). With no contract the kernel refuses a power_role write (-EIO), so Nano asks nothing. Unplugging the dock from the Cube and plugging it in again stays the way out. Whether Try.SNK (on with the flag) changes that case is a device test.
- To change: the write in `NanoMenu::swapTick`.

### fix-prswap-4: who is asked
- Chosen: a partner whose id_header says USB hub (1) or alternate mode adapter (5), that the Cube has powered under a PD contract for 10 s, as the USB host, with the port dual role. The multi-function dock reports type 5 (DK1.kmsg "product_type 5").
- Risk: bus-powered HDMI adapters also report 5, and are asked too. A compliant one refuses and nothing changes. One that accepts and then fails ends in a hard reset; Nano then asks no more until a restart (fix-prswap-5), and a replug brings the adapter back.
- Not asked: phones and other peripherals (type 2), partners with no identity, a partner the monitor fix is trying (its flip, sink or kept states).
- To change: `kHubType`, `kAmaType` and the condition at the end of `swapStep` (NanoTypec.cpp).

### fix-prswap-5: when, and never in a loop
- Chosen: once per plug-in, at most once every 5 minutes. Out for 5 s or more counts as an unplug (a hard reset re-attaches sooner). A dock that drops out after the request turns the swap off until the next restart. Not while a computer is on the USB link, nor while adb runs over the network (adbd restarts at each role change), nor with the screen off, nor in the first 30 s after Nano saw the boot complete. The state is `sys.gammaos.nano.prswap`.
- The picture: Nano asks even when a monitor already shows a picture through the dock. An accepted swap may turn DisplayPort off (hpd 3 on the extcon change, inferred); unplugging HDMI at the monitor end and plugging it in again should bring it back. Charging was chosen over keeping the picture, because the Cube otherwise runs flat while docked.
- To change: `kSwapAfterMs`, `kSwapWaitMs`, `kSwapQuietMs`, `kSwapUnplugMs`, `kBootQuietMs` in NanoTypec.h. To keep a picture that is up, add a DisplayPort check to `SwapView` and `swapStep`.

## docknotice: a dock without its own charger gives no picture (owner bug fixes, 2026-11-29)

### fix-docknotice-1: when Nano says the dock needs its own charger
- Bug: the multi-function dock powered by the Cube (no charger, or the charger plugged in later) enters DisplayPort alternate mode and is configured, but never raises hot-plug, so no picture comes (dp_dock_findings.md DK2, DK3, D-11). Its HDMI side wants more than the Cube's boost gives (900 mA offered, 1 A rated). No code fixes that.
- Chosen: Nano shows "The dock needs its own charger" / "Plug the charger into the dock first, then the dock into the device" when the Cube is the power source, the partner's DisplayPort mode (svid ff01) reads `active` yes and its `displayport/configuration` is not `[USB]`, no `/sys/class/drm/*-DP-*` connector is connected 15 s later, and a USB hub is enumerated under `/sys/bus/usb/devices`. Once per plug-in; an unplug of 5 s or more starts the next plug-in over. The state is `sys.gammaos.nano.docknotice` (`d` a dock seen, `c` this notice shown, `r` the second one shown).
- Why 15 s: with its charger the dock raised hot-plug about 7 s after the configure (DK1.kmsg 101.92 / 108.88), and the HDMI-only adapter 1.1 s after it (dk3/NOTES.md). 15 s leaves room for both.
- Why read-only sysfs: these files are what the Cube showed in DK3 (`port0-partner.0 active=yes`, configuration `USB [sink]`). The tcpm logs are not read: the vendor's log ring reaches the kernel log late and in batches. Nothing is written, nothing in debugfs.
- To change: `kNoticeHpdMs`, `kNoticeUnplugMs` in NanoTypec.h; the conditions in `noticeStep` (NanoTypec.cpp).

### fix-docknotice-2: a USB hub is needed, a monitor is not
- Chosen: the notice needs a USB hub behind the port, so a bus-powered HDMI adapter with no monitor on it shows nothing (it has no charger port to name). The dock always shows its USB hubs, also without its charger (DK2, DK3).
- The risk: a dock without its charger and with no monitor on its HDMI port shows the notice too. Nano can't tell a missing monitor from a dock that doesn't light its HDMI side. The words hold for that dock anyway.
- Not shown: while the monitor fix tries or keeps a monitor (`flip:`, `sink:`, `kept:`), during a swap's ask (`ask:`), and with the screen off (it waits until the screen is on).
- To change: drop `v.usbHub` from the first condition in `noticeStep`.

### fix-docknotice-3: the charger-later case, where the power-role swap can't help
- Chosen: a second notice, "Plug the dock in again" / "Unplug the dock, then plug it in again with the charger in the dock", when a dock (a hub or an alternate mode adapter by its id_header) was powered by the Cube under a PD contract in this plug-in, and the Cube has then powered it without a contract for 5 s. That is the "Dock charger replug" state (caps unanswered, SRC_READY without a contract, dp_dock_findings.md 12.3). The swap (item prswap) needs a contract, so it can't reach it. A dock whose PD link with the Cube failed (DK3) ends the same way, and the same replug is the way out.
- Why this sign: the Cube's 5.4 kernel has no `usb_power_delivery` class in sysfs, so a dock's "externally powered" bit (in its Sink_Capabilities) can't be read. Losing the contract while the dock stays is the one sign Nano can read.
- Not covered: a charger added to the dock while it keeps its contract (D-12): nothing changes that Nano can see. The first notice has then already told the owner the order. A build with `PR_SWAP=1` asks the swap in that case.
- To change: `kNoticeContractMs` in NanoTypec.h, the second condition in `noticeStep`.

### fix-docknotice-4: the words and where they show
- Chosen: Nano's centred message (showXmbMessage, 300 frames), one line each, in all 21 languages; tests/unit/test_text_fit.py checks they fit at 640x480, 720x720, 1280x720 and 480x640. The text says "the device", not "the Cube", because Nano runs on other devices too. A notice waits while a game launch is waiting (it would cancel it).
- Where: the Nano process that watches the USB-C port shows it. In Nano's home it shows at once. With a game in front it shows the next time Nano draws its screen. Where no Nano process runs, there is no notice.
- To change: the strings in `NanoMenu::showDockNotice` (NanoMenuMtp.cpp), their i18n entries and `DOCK_NOTICES` in test_text_fit.py.
- Changed in review round 2 (fix-review2-4): a notice not shown yet is dropped when the dock is unplugged (5 s out), so it never shows after the dock is gone.

## easysmxrumble: EasySMX X05 rumble over USB (owner bug fixes, 2026-11-29)

### fix-easysmxrumble-1: no USB rumble for the X05 in build 43; it stays silent
- Bug report: new_bugs_2026-11-29.md, device evidence 4, and `out\dp-evidence\test43\device-1129\pad2\easysmx_hid.txt` and `ffinfo.txt`. The owner asked to try USB rumble for build 43, with the rule: no guessed bytes at the pad.
- Found: no documented rumble command for the X05 in its USB mode (2345:e035 on hid-generic). SDL's HIDAPI drivers, controller list and USB ids have no 0x2345 entry. Linux's hid drivers have none, and xpad lists 0x2345 only for Machenike's Xbox 360 pads (2345:e00b). EasySMX's support page and reviews have none. The descriptors declare no output report (report 7 is input only), and the OUT endpoint 0x02 on interface 0 is named by no descriptor. The same USB link carries EasySMX's firmware updater (hold X, Y and HOME), so unknown bytes on it could reach a mode or firmware path.
- Chosen: no rumble backend, no patch change. The gamepad item's rule stays: with the X05 on USB in use, rumble goes nowhere and the Cube's motor stays off (fix-gamepad-2, RumbleRoute.h). The capture method for later is in TODO.md, "EasySMX X05 rumble over USB".
- Why: a wrong report could change the pad's mode or settings, or worse. Bluetooth (045e:02e0) already rumbles.
- To change: with a capture of the pad's own rumble traffic (TODO.md steps 3 and 4), add a small hidraw backend in gammapad for 2345:e035 that writes only that report, with its ueventd, file_contexts and gammapad.te rules, an entry in RumbleRoute.h so the pad counts as one with its own motors, and a host test of the bytes. Or, for the Cube's motor while the X05 is in use, make `chooseRumbleRoute` send a silent pad's rumble to the built-in motor.

## joypadcpu: the built-in pad's SPI thread at about half a core (owner bug fixes, 2026-11-29)

### fix-joypadcpu-1: no change to the pad driver in build 43
- Bug report: new_bugs_2026-11-29.md, device evidence 2 and 4, and `out\dp-evidence\test43\device-1129\dock1052\t43c\sample.txt` (48 % in each top sample, mostly state R).
- Found: `[joypad_spi_read]` is a kernel thread of the vendor module `singleadcjoy.ko` (vendor_dlkm and vendor_boot, the same file, sha256 25530ce1bd53f7eba8cc642dac819e95d4ef954f60671f426c7b3f2ac354a325). It is not a busy loop. Disassembly (AOSP llvm-objdump): `scan_timer_func` (.text 0x9c18) sets a flag, wakes the thread and forwards its hrtimer by 1,000,000 ns (0x9c74, 0x9c7c). `joypad_spi_read_thread` (.text 0x8f4c) sleeps on that flag, then does one `spi_sync` of `buf-len` bytes (64, full duplex) in `joypad_spi_data_parse` (.text 0x54cc). At the device tree's 1.2 MHz that is about 427 us a poll, so about 43 % of a core at 1000 polls a second. The SPI controller driver is built into the kernel and, with no DMA on spi@60000, waits for the transfer by polling, in the thread's own time. The thread reads the sticks, as a moving average of its last 10 reads, and runs the vendor's key-to-touch and LED code. The buttons are GPIOs read by the input-polldev work every 4 ms (`poll-interval` 4). The timer stops only on input close, or when 0 is written to the vendor's `enable` attribute (`/sys/devices/platform/singleadc-joypad/enable`; 1 restarts it after 1 s, and the buttons stop too while it is 0).
- Chosen: no module patch, no init change. The driver already polls once per millisecond, the limit the owner set, so there is no spin to remove. A slower poll is the only module knob, and it breaks the 2 ms latency limit. A screen-off stop saves almost nothing: the screen off leads to a real suspend (sys.screen.state=off, then the vendor's force_sleep), where the timer does not run, and Nano keeps the screen on during an MTP copy (bug 1, fix-mtp-1 to fix-mtp-6).
- Expected saving if changed (estimates, to measure with TODO.md step 3): stopping the polls frees about 0.43 to 0.48 of a core. On a little core that is very roughly 40 to 80 mW, plus the 1 kHz wake no longer keeps the CPU out of its deep idle states. A 2 ms poll saves about half of that.
- To change later, one of these, each with the TODO.md steps on the Cube first:
  - A 2 ms poll: two words in `scan_timer_func`, file offsets 0xcc74 `52884802` to `52909002` (mov w2, #0x8480) and 0xcc7c `72a001e2` to `72a003c2` (movk w2, #0x1e, lsl #16), in a script like scripts/sprd_drm.py with the stock and patched sha256 pinned, wired into scripts/patch_vendor_dlkm.py. About half the CPU. Stick lag doubles (the 10-read average then spans 20 ms, about 10 ms behind instead of 5).
  - A faster SPI clock (`spi-max-frequency` on spi-mcu-joy@0, in the base device tree): CPU falls in step with the clock. The MCU's top SPI speed is not known, so it needs a test on the Cube.
  - Nano writes 0 to `enable` when the built-in pad is not wanted (for example docked with another pad as player 1) and 1 when it is. That also turns the built-in buttons off, and the sticks come back 1 s after the 1.
- Changed in review round 3 (fix-review3-3): one screen-off case does not suspend. Asleep on a powered dock, Nano holds `nano_dock` so a controller can wake the Cube (fix-nanousb-6), and `nano_mtp` holds during a copy. Then the thread keeps using about 0.45 of a core with the screen off, for as long as the Cube stays docked. That costs heat, not battery (the dock powers it). Writing 0 to `enable` would not suit it, because it also turns off the buttons meant to wake the Cube. TODO.md has a CPU check for it.

## dualscreen2: Main Screen and Controller Focus in Dual Screen (owner request, 2026-11-29)

### fix-dualscreen2-1: what the top and bottom screens are
- Request: "force focus on either the top or bottom screen", in External Display, only in Dual Screen with a monitor in.
- Chosen: Top Screen is the monitor and Bottom Screen the built-in screen, as in Nano's dual screen layouts (the DSi home's top screen on the monitor, its touch screen on the Cube). That holds whichever is the main screen. LogicalDisplayMapper turns the choice (`persist.gammaos.display.ctrl_focus` = main, top or bottom) into a display id each pass (`sys.gammaos.display.controller`, -1 for the main screen). Main Screen, the default, is exactly the phase 1 rule.
- To change: `GammaosScreenArrangement.controllerDisplay`.

### fix-dualscreen2-2: how Controller Focus moves the controller
- Chosen: InputDispatcher gives every device key and stick event the held screen's display at `notifyKey` and `notifyMotion`, so the app there gets them while display 0 stays the top focused display (the game keeps its window focus and stays resumed). With no app focused on the held screen the controller goes to the main screen, not nowhere. Back follows the held screen (a pad's B falls back to Back); Home and Recents stay with the main screen. Touch, injected keys and Nano's own menus (`drop_input`) are unchanged. A USB or Bluetooth keyboard follows Controller Focus too (its keys are device keys, dualscreen-D9).
- Not changed: gammapad's foreground app (profiles, BrowserMode) and PhoneWindowManager's hotkey and hold-to-quit lookups stay display 0's (dualscreen-D8). So BrowserMode does not turn on for a browser on the held screen (its mouse pointer would be on display 0 anyway), and hold to quit closes the main screen's game.
- To change: `gammaosControllerKeyDisplay` and the first blocks of `notifyKey` and `notifyMotion` (InputDispatcher.cpp); for BrowserMode, `GammapadVibrationBridge.updateForegroundPackage`.
- Changed in review-ds round 1: only over a game or app Nano started (fix-ds-review1-1), only to a focused app, not a window alone (fix-ds-review1-2), and a held button or stick is let go where it was pressed (fix-ds-review1-3).
- Changed in review-ds round 3 (fix-ds-review3-1): the Cube's own Back button follows the held screen too, not only a pad's B.

### fix-dualscreen2-3: the trial and its prompt
- Chosen: Built-in Screen runs as a trial in system_server (LogicalDisplayMapper, `cmd display gammaos-main try panel`), 15 s, like a resolution's: Keep This Main Screen? on the Cube's screen (the new main screen), Revert selected, no answer for its first 0.75 s. Revert, B, another dialog, a system_server restart and the timeout all give the monitor back. Going back to the monitor (the default, and the arrangement Dual Screen always had) is applied at once, with no trial.
- To change: `gammaosTryMainLocked` (LogicalDisplayMapper.java), `mainScreenChosen` and `mainScreenAsk` (NanoMenuMonitorMode.cpp).
- Changed in review-ds round 3 (fix-ds-review3-4): the prompt's seconds count from system_server's answer.

### fix-dualscreen2-4: kept across boots and plug-ins
- Plan: dual_screen_43_plan.md 5.5. Chosen: `persist.gammaos.display.main` = monitor or panel, written only by Keep or by choosing Monitor. With panel kept, a monitor plugged in (or there at boot) becomes the second screen and nothing moves. Nano's home then says "The built-in screen is the main screen", since the monitor shows nothing until an app is there. Docked and Mirror ignore it.
- Not done: a fallback after a framework crash with the panel kept. Recovery: unplug the monitor, or `adb shell setprop persist.gammaos.display.main monitor`.
- To change: `MAIN_PROP` in GammaosScreenArrangement.java; the notice in `mainScreenTick`.

### fix-dualscreen2-5: what a swap moves, and what Nano draws (D1, D2, D10, D11)
- Chosen: D1 as recommended: the screens' contents swap. The game moves to the Cube's screen without a relaunch (the screen swap game guard), and the second screen's app moves to the monitor. The second screen keeps one logical id (the panel's) whichever device it is, so both displays keep their apps. D2: Nano's menus on the Cube's screen in both arrangements.
- Chosen, beyond the plan: with the Cube's screen main, Nano runs there as on a handheld and draws nothing on the monitor (no wallpaper, no split ES-DE or DSi home). The monitor shows only the Android app there, black without one. Why: a second Nano layer on a monitor is multi-layer composition on its DPU (the 1440p reboots of test 42), and Nano's second screen surfaces were only ever made for a 720x720 panel. D10: the monitor as second screen is view-only (no touch, the mouse pointer stays on display 0); Controller Focus > Top Screen drives its app.
- To change: a second screen surface on the monitor would go in `setupSecondaryEglSurfaces` and `followDisplay0` (`Choice.secondMonitor` marks the case).

### fix-dualscreen2-6: when a swap is refused (D19, plan 5.2.10, 5.2.13, 5.6)
- Chosen: refused outside Dual Screen with a monitor; while a game Nano started runs whose manifest doesn't say it is a game (`CATEGORY_GAME` or `isGame`: the new screen would restart it, as the guard hands the change only to those); while the DS player runs; while any presentation window is shown (an emulator's second screen, which would be left on the wrong screen); during Keep This Resolution?; during another main screen trial; and within 3 s of the last swap (both screens re-apply their modes). So a game that would restart is never swapped.
- To change: `GammaosScreenArrangement.swapRefusal`, `gammaosMainCommand` (DisplayManagerService.java), `mainScreenChosen`.
- Changed in review-ds round 1: presentation windows are asked of WindowManager when a swap is tried (fix-ds-review1-5), and a pick during a pending revert is busy (fix-ds-review1-7).

### fix-dualscreen2-7: leaving Dual Screen with the Cube's screen main (D16)
- Chosen: one step in the arrangement. Outside Dual Screen the main screen is ignored, so the game on display 0 lands on the monitor in Docked (or stays on the Cube's screen, mirrored, in Mirror) and the monitor's app closes. That is what the plan's swap back first gives, with one configuration change instead of two. The kept choice stays for the next Dual Screen. Unplugging likewise: only the monitor's display goes.
- To change: `gammaosArrangeLocked` (LogicalDisplayMapper.java).

### fix-dualscreen2-8: Open on, and the monitor's app (D18)
- Chosen: with the Cube's screen main, apps open on the main screen; Open on Monitor and Open on Built-in Screen apply while the monitor is main. The Second Screen App submenu is for the Cube's screen's app only, so an app on the monitor as second screen is closed by swapping back (it comes to the Cube's screen) or by leaving Dual Screen.
- To change: `panelLaunch` and `panelAppTick` (NanoMenuOverlay.cpp) would need the monitor as their second screen.
- Changed in review-ds round 1 (fix-ds-review1-4): the second screen's app stays Nano's through a swap, so with the Cube's screen main Second Screen App works for the app on the monitor.

### fix-dualscreen2-9: sound, pacing and refresh (D13, D20, D21)
- Chosen: Audio Output unchanged (sound on the monitor unless Built-in Speakers). With the Cube's screen main SurfaceFlinger paces from it (the panel with layer stack 0, while `sys.gammaos.display.main_now` says panel); with the monitor main, as before. `MIN_DUAL_HZ` stays 50. Refresh matching is not changed for the Cube's screen as main.
- To change: `gammaPanelIsMain` and `gammaMonitorIsActivatable` (SurfaceFlinger.cpp).

### fix-dualscreen2-10: Output Resolution with the Cube's screen main
- Chosen: refused with "Make the monitor the main screen first": the monitor may show nothing as second screen, so a new resolution can't be judged.
- To change: `monitorModeOpen` (NanoMenuMonitorMode.cpp).

### fix-dualscreen2-11: rotation, size and keyboard of the monitor as second screen
- Chosen: the monitor never rotates there (rotation lock and orientation requests as for a monitor at display 0); forced sizes and densities stay display 0's rule. The on-screen keyboard keeps Android's rule for an external display (not local to it), as the monitor has no touch.
- To change: `DisplayWindowSettings.gammaosRotationLocked`; `DisplayContent.getImePolicy`.
- Changed in review-ds round 3: only a real monitor is locked, not a second built-in panel (fix-ds-review3-2), and the monitor as second screen takes no forced size either (fix-ds-review3-3).

### fix-dualscreen2-12: the Switch Screen chord
- Chosen: unchanged (the main screen glows, "Swap Screens comes later"), and it now works with either screen main. The owner asked for the menu rows; a swap on the chord would run a trial over a game with no prompt there.
- To change: `screenSwap` (NanoMenuOverlay.cpp).
- Changed in review-ds round 1 (fix-ds-review1-8): the screen that has the controller glows.

### fix-dualscreen2-13: nothing behind a switch
- Chosen: every part ships on, each gated on Dual Screen with a monitor (`sys.gammaos.display.second`, `main_now`), so Single, Docked and Mirror run the code of before: the arrangement, the power controllers and the old mode cleanup change only while the panel is, or was just, the main screen beside a monitor (a swap, or a switch between Docked and Dual Screen with Built-in Screen kept, which moves both displays' devices as a swap does), SurfaceFlinger only with the panel main, InputDispatcher only with a second screen. The parts judged unsafe were left out instead of switched off: Nano surfaces on the monitor, split homes, Move App (plan phase 2).
- To change: a kill switch would go in `gammaosWantMainPanelLocked` (LogicalDisplayMapper.java) and `mainScreenRowsShown`.

### fix-dualscreen2-14: what was checked here
- Checked, on the final patch: the 12 changed Java files compile against the build 43 services jar, and the arrangement check passes (`GammaosScreenArrangementCheck`). InputDispatcher.cpp, SurfaceFlinger.cpp and the changed Nano files pass the AOSP build's own clang command (`-fsyntax-only`); so does InputDispatcher_test.cpp, with libinputdispatcher's command plus the test's include paths. Nano's display target and screen choice tests run with g++ in the quick suite. Not run: inputflinger_tests (needs a build), and nothing on a Cube (TODO.md, item dualscreen2).
- Text fit: a few translations were shortened to fit the message box at 480x640 (de, fr, ja, nl, ru), a space was added in the Thai Controller Focus text so it wraps, and Finnish "Built-in Screen" is now "Laitteen näyttö" (the old one was 4 px too wide for the side panel; only Main Screen uses that string now).
- Checked again before the commit, on the tree merged with review rounds 1 to 3: the patch applies to the base with `git apply --cached`, and only the 47 dual screen sections differ from round 3's patch. The same Java and clang checks pass, now against the whole merged directories. The dual screen, Nano unit, text fit, SurfaceFlinger, screen arrangement and patch sync tests pass. The full quick suite ran 608 tests: all passed but the 14 sandboxed runs of the first-boot setup.sh (test_offline_mods, test_setup_sandbox). Those timed out because `sync` hung in the build PC's WSL on a virtual disk that had dropped out. setup.sh is not part of this item; run those two files again on a healthy WSL.

### fix-dualscreen2-15: the names of the choices
- Request: Main Screen "External (default) or Cube"; Controller Focus "Main screen / Top screen / Bottom screen".
- Chosen: Main Screen offers Monitor and Built-in Screen, the words Nano already uses for the two screens (Open on Monitor, Open on Built-in Screen, Audio Output's Monitor). Controller Focus offers Main Screen, Top Screen and Bottom Screen, as asked, in Nano's title case.
- To change: the options in `mainScreenOpen` and `mainScreenRows` (NanoMenuMonitorMode.cpp) and the Controller Focus binding in `kPs3Bindings` (NanoMenuPS3Menu.cpp), with new i18n keys in all 21 files.

## review43fix round 1: fixes from the first review of the owner bug fixes (2026-11-30)

### fix-review1-1: the USB-C monitor try waits for Nano's USB set-up, and the USB-A rule is gone
- Review finding: item nanousb (DeviceRole) moved Nano's first USB set-up to about 5 s after a plug-in, past the 4 s wait (`kHostWaitMs`), so the hold of fix-mtp-6 no longer covered it. A computer's USB-C port without PD that offers Type-C current, plugged in first after a boot with USB debugging off, could then be cut for up to 12 s before it ever saw the Cube.
- Chosen: the try also waits while the charger manager types the cable a computer's port (`usb/online` 1) and File Transfer is not applied yet, and for 3 s after each apply, at most 15 s from the plug-in (`typec::usbHold`). A computer that enumerates the Cube in that time is left alone all plug-in long, as before.
- Chosen: the USB-A rule of fix-mtp-6 (the default current with `usb/online` 1 left alone even with no enumeration) is removed. A monitor that powers the Cube is a USB host on that cable too, so it can read the same, and it would never get its picture. A computer that never enumerates the Cube (asleep) can now get one try of at most 12 s; no data moves on that link then.
- Cost: a monitor without PD gets its try about 3 to 4 s later than in test 42 when Nano first sets File Transfer up for it (about 8 s from the plug-in), and never later than 15 s.
- To change: `kHoldMaxMs` and `kHoldAppliedMs` in NanoTypec.h, `typec::usbHold` (NanoTypec.cpp) and where `typecTick` (NanoMenuMtp.cpp) fills `v.hold`.

### fix-review1-2: at full charge only a charger typed a wall charger is left alone
- Review finding: the full-battery rule of fix-plugwake-3 also skipped any source with only the default USB current, which a monitor's port may give.
- Chosen: at 95 % or more only `ac/online` 1 skips the try. A USB-A charger the charger manager types a wall charger (D+ and D- shorted) is still left alone. A charger it types a computer's port gets one try per plug-in of at most 12 s, then charges. The screen-off rule is unchanged, so bug 2 (the screen going on and off while asleep) is not affected.
- To change: the full-battery branch in `typec::step` (NanoTypec.cpp).

### fix-review1-3: MTP is measured on MTP's own threads
- Review finding: the MediaProvider module that hosts MTP is also the FUSE daemon, so its process-wide byte counts include every app's storage reads and writes. An app loading ROMs with a PC connected kept the Cube awake, held the card scans and could arm the stuck-transfer reset.
- Chosen: only the threads named `MtpServer` (MtpServer.java's thread and its event threads) and `AsyncIO work` (the worker MTP starts for each file, PosixAsyncIO.cpp, which reads and writes the file) count. Their `rchar` and `wchar` from `/proc/<pid>/task/<tid>/io` are summed look by look, so a worker that ends with its file loses at most the last second. Writing to the card now counts MTP's `wchar`, not the process's `write_bytes`. A thread in state D counts as the card still busy only for those threads. The open-file list for the stuck-transfer check is still the whole process's: only the files open when MTP's flow stopped are watched.
- To change: `usbguard::isMtpThread` and `usbguard::MtpCount` (NanoUsbGuard.cpp), `mtpThreads` (NanoMenuMtp.cpp). If a later Android renames these threads, MTP stops counting as activity (the copy then behaves as before build 43); TODO.md has the check.

### fix-review1-4: an unknown framework crash keeps a monitor's mode at most twice in a row
- Review finding: item bootmonitor kept a monitor's stored mode and native Auto after any system_server Java crash without a display frame, however often. A mode that crashes system_server elsewhere (window layout, an OutOfMemoryError) would loop for ever with the monitor attached.
- Chosen: a crash in the audio service (`com.android.server.audio.`, the test 42 docked boot loop) with no display frame still keeps the mode however often (the crash file's line starts with `known `). Any other crash outside the display code keeps it at most 2 starts in a row (`CRASH_KEEPS`, a `crashkeep KEY N` line in `gammaos_monitor_modes.txt`); the third drops it as after a panic (the stored mode goes and `nonative` is written). A start whose boot left no marker for that monitor, or a clean shutdown, starts the count again.
- Why 2: one or two unrelated crashes during the 20 s after a connect are rare, and a third in a row is a loop; the fallback (1080p60 Auto) is then the safer guess. The audio crash itself is fixed in build 43 (fix-bootmonitor-1).
- To change: `CRASH_KEEPS` and `KNOWN_OTHER_CODE` in GammaosScreenArrangement.java.

### fix-review1-5: an app Nano cannot resolve clears its launch request
- Review finding: when Nano's requested app cannot be resolved (uninstalled while set), the new Nano-mode home fallback showed Nano but left the request set, so every later home request restarted Nano.
- Chosen: in Nano mode the request is cleared first, as on the crash-loop path: `sys.gammaos.nano.app_launched` 0, `persist.gammaos.nano.qr_prepared` 0 (not while shutting down), the launch ROM, `launch_core`, `launch_intent` and `launch_app`. The next home request then finds no request and shows Nano without a restart.
- To change: the block after "could not resolve" in `startHomeOnTaskDisplayArea` (RootWindowContainer.java).
- Kept in review round 2 (fix-review2-5): Quick Resume is still cleared on any resolve failure.

### fix-review1-6: the log line for a plug change that does not wake
- Chosen: at most one "Plug change not waking" line per 20 s (`GammaosPlugWake.WINDOW_MS`), with how many were not logged before it, so a charger that drops out every second at full charge does not fill the log.

## review43fix round 2: fixes from the second review of the owner bug fixes (2026-11-30)

### fix-review2-1: the Cube stays awake while a stopped copy is watched
- Review finding: the `nano_mtp` wakelock held only while files moved, and that ends 20 s after the flow stops (`kActiveHoldMs`), before the stuck-transfer reset at 25 s (`kStallMs`). With the screen off the Cube could suspend in between. After a resume the watchdog starts over, finds the file too old and never resets, so the copy stayed stuck until a replug.
- Chosen: MTP counts as in use while files move or while a stopped copy is watched (`usbguard::mtpInUse`). The wakelock, `sys.gammaos.nano.mtp_active` (the screen timeout) and the clocks all follow it, through to the reset or until the file closes. A stopped copy that never resets because the card stays busy (a thread in state D, or more than 4 MiB to write back) keeps the Cube awake while the cable is in, as a copy in progress would.
- To change: `usbguard::mtpInUse` (NanoUsbGuard.h) and where `mtpActivityTick` (NanoMenuMtp.cpp) uses it. A gtest runs the whole stall and checks the hold through to the reset.

### fix-review2-2: MTP's threads are read only near a link
- Review finding: after the first MTP session, Nano read every thread of the media module (about 60 files) once a second for as long as it ran, also with the cable out and on battery.
- Chosen: the threads are read while File Transfer is up, and for 10 s after the link was last up (`kLinkGraceMs`), so a link that comes back at once is still measured over the whole time. After that the host is forgotten and found again (at most every 5 s) when the link is back.
- To change: `kLinkGraceMs` and `usbguard::readMtpThreads` in NanoUsbGuard.h.

### fix-review2-3: a full battery, and a source that is off for longer than the window
- Review finding: a power bank or dock that switches off for 20 s or more at a full battery's small current, then on again, still woke the screen each time it came back.
- Chosen: at 95 % or more, a plug-in does not wake the screen when the unplug before it was also at 95 % or more, less than 5 minutes ago (`FULL_REPLUG_MS`), and a plug-in already woke the screen before that unplug. It is no user activity either, so a screen that is on still times out. The first plug-in since boot, a plug-in after 5 minutes out, and any plug-in below 95 % (now or at the unplug) wake it as before.
- The cost: plugging a charger back in by hand within 5 minutes of pulling it at full charge does not light the screen. The power button does.
- To change: `FULL_REPLUG_MS` in GammaosPlugWake.java. 0 turns this rule off.

### fix-review2-4: a dock notice is dropped when the dock goes
- Review finding: the notice waits for the render thread of the Nano process that watches the USB-C port. That loop parks during a DS session, so the notice could show minutes later, with no dock attached.
- Chosen: when the dock has been out for 5 s (`kNoticeUnplugMs`, when the notice state clears), a notice not shown yet is dropped. A notice for a dock that is still attached still shows when Nano next draws, as before.
- To change: the `mDockNotice.store(0)` line in `NanoMenu::noticeTick` (NanoMenuMtp.cpp).

### fix-review2-5: Quick Resume after an app Nano cannot resolve (not changed)
- Review finding: the round 1 fallback clears `persist.gammaos.nano.qr_prepared` and the launch ROM on any resolve failure, so a failure that would pass (an app being updated) loses Quick Resume.
- Chosen: no change. Keeping `qr_prepared` at 1 would loop: Nano's start runs the Quick Resume path when it is 1 (NanoMenu.cpp), which asks for the same app again, and the fallback restarts Nano each time. With Nano's default `launch_app` (RetroArch, set at every menu build), `qr_prepared` 1 alone also lets a stray home request start RetroArch (the gate in `startHomeOnTaskDisplayArea`). A failure that passes is also unlikely here: the package manager is in system_server, the lookups match direct-boot-unaware apps, and a locked user takes the earlier "not yet unlocked" path. Only an update in progress at that moment remains, and it costs one boot's Quick Resume; the save states stay.
- To change: the block after "could not resolve" in `startHomeOnTaskDisplayArea` (RootWindowContainer.java). A version that keeps Quick Resume would need a retry limit (for example once per boot) on both sides, Nano's start and the fallback.

### fix-review2-6: fix F and the Type-C side's locks (checked, not changed)
- Review finding (a check, not a defect): fix F makes pd_event's unplug path wait for the dptx mutex. If anything under that mutex waited for a lock pd_event's caller holds, a pull during link training would hang the Type-C side instead of panicking.
- Checked with the AOSP llvm-objdump on the vendor_dlkm modules (sc27xx_pd, sprd_tcpm, sprd-drm, sprd_typec_displayport) and the live device tree: the DisplayPort extcon (id 44) is set by `sc27xx_pd_dp_altmode_notify`, which takes no lock itself; sprd_tcpm calls it from `sprd_tcpm_pd_rx_handler` (CMD_ATTENTION) with the TCPM port lock held; `sc27xx_pd_extcon_event` (its notifier on the Type-C extcon) sets it the same way. The off path already slept before fix F (glb->disable is clk_unprepare), so both callers may sleep. Under the dptx mutex the handler calls `extcon_set_state_sync` on its own extcon (id 40), which no kernel driver listens to (no device-tree node points at the dptx node), and `drm_helper_hpd_irq_event` (the DRM mode_config mutex). sprd-drm imports no Type-C, TCPM or PHY function. So nothing under the dptx mutex waits for the TCPM port lock, and there is no deadlock.
- The cost, as before: while a pull waits for a training to give up, the TCPM handles no PD message for up to a few seconds. The dock is being unplugged then.
- Device check added: TODO.md, "Review round 2 fixes", step 5 (no hung-task warning after the pulls, and the port still works).
- To change: nothing; `IRQ_LOCK = False` in scripts/sprd_drm.py still builds the modules without fix F (fix-dptxpanic-1).

## review43fix round 3: fixes from the third review of the owner bug fixes (2026-11-30)

### fix-review3-1: a controller wakes a docked Cube under an app
- Review finding: asleep under an app on a dock, a pad's button did not wake the Cube, and `nano_dock` kept the SoC up for nothing. Android does not wake on a gamepad button here: KeyboardInputMapper's external-device wake is commented out in this tree, and no key layout gives the pads' buttons WAKE. Only Nano's own sleep loop read the buttons.
- Chosen: gammapad wakes it. It reads every pad. While Nano holds `nano_dock` outside its own sleep loop (`usbguard::dockPadWake`), Nano sets `sys.gammaos.nano.dockwake` to 1. A button press or d-pad push on any pad then sets `sys.gammaos.nano.dowake` to 1 (Nano's WAKEUP key), at most once every 2 s (`kDockWakeGapMs`). Nano sets the flag back to 0 when it lets go of the wakelock or enters its own sleep, and its first look clears a flag a Nano that ended left behind. Sticks never wake it. The power button works as before.
- Not chosen: making every gamepad button a wake key in PhoneWindowManager. That changes Android's input policy for every case, not only a docked Cube.
- To change: `kDockWakeGapMs` and `DockWake` in gammapad's DockWake.h, `GamepadManager::dockWakeOnPress`, and `usbguard::dockPadWake` with the flag in `dockTick` (NanoMenuMtp.cpp). A `dockPadWake` that always returns false brings back the old behaviour.

### fix-review3-2: the stuck-transfer watchdog sees the file being received
- Review finding: the watchdog kept only fd links under `/mnt/media_rw`, `/data/media` and `/mnt/pass_through`. The media module (the MTP host) has its own mount namespace, where `/storage` is the storage below FUSE. Its fd links most likely read `/storage/emulated/0/...` or `/storage/<card>/...`, so the watchdog saw no file and never reset.
- Chosen: `/storage/` links count too (`usbguard::isStoragePath`). The link text is only a filter. The size comes from a stat of the `/proc/<pid>/fd/N` link itself, which reaches the open file without walking a path, so it never waits on FUSE. `/mnt/user` (the FUSE mount) is still never read. The FUSE daemon's own app files can now be seen too. fix-nanousb-1 already covers the one false reset that allows.
- To change: `isStoragePath` in NanoUsbGuard.cpp. TODO.md (item nanousb, step 1) checks what the links say on the Cube.

### fix-review3-3: the pad thread's cost while docked and asleep (docs only)
- Review finding: fix-joypadcpu-1 said a screen-off stop saves almost nothing because the screen off leads to a real suspend. On a powered dock (`nano_dock`) and during a copy (`nano_mtp`) it does not.
- Chosen: no driver change. fix-joypadcpu-1 names the case, and TODO.md has a CPU check docked and asleep.

### fix-review3-4: Android's PowerManagerServiceTest and the plug wake (not changed)
- Review finding: GammaosPlugWake changes what AOSP's own PowerManagerServiceTest expects. It runs on PowerManagerService's clock, which that test never moves.
- Found: `testWakefulnessAwake_ShouldWakeUpWhenPluggedIn` fails at its Test 7: the unplug comes at the same fake time as the plug changes before it, so it is not steady for 20 s, and an unplug with the screen off would wait 10 s anyway. The three dream tests that expect AWAKE after an unplug (`testWakefulnessDream_shouldStopDreamingWhenUndocked_whenNotConfigured`, `testWakefulnessDream_shouldStopDreamingWhenUndocked_whenDreamPrevents` and `testWakefulnessDream_shouldStopDreamingWhenUnplugging_whenDreamPrevents`) most likely fail the same way. Nothing in Thimsy's build or tests runs them.
- Chosen: the test stays as it is. These failures are expected and are not a regression. TODO.md (bug 2) says so. Fixing the test means moving its clock past `WINDOW_MS` and running the handler for `UNPLUG_WAIT_MS`. It can be done when the test is run with atest.

## review-ds round 1: fixes from the first review of dualscreen2 (2026-11-30)

### fix-ds-review1-1: Controller Focus only over a game or app Nano started
- Review finding: Nano's home reads the pads from evdev without a grab, and only `drop_input` keeps Android apps off them. With Top or Bottom set, a press in Nano's home also reached the held screen's app (A in Brave also launched the game under the cursor). The dispatcher also cleared `drop_input` when a window gained focus on the held screen, which let presses through for up to 1 s while Nano's menus were up.
- Chosen: InputDispatcher moves the controller to the held screen only while an app Nano started is in front: `sys.gammaos.nano.app_launched` is 1 and `sys.gammaos.nano.show_overlay` is not 1. In Nano's home and menus the controller stays on display 0, as with Main Screen. The `drop_input` clause for the held screen is gone, so only a focus gain on display 0 clears it, as before Controller Focus.
- Cost: an app started outside Nano (adb, another launcher) does not count as Nano's, so Controller Focus does nothing over it.
- Not chosen: Nano holding `drop_input` whenever its home or menus are up in Dual Screen. That touches every home and menu path, and a crash would leave the pads dropped until the 10 s Back escape.
- To change: `gammaosNanoAppInFront` (InputDispatcher.cpp).

### fix-ds-review1-2: an app on the held screen, not a window alone
- Review finding: an emulator's second screen (an Azahar or WatermelonDS presentation) is a focused window with no focused app. Controller Focus sent the controller there, and the game got nothing.
- Chosen: the held screen counts only with a focused app on it (WindowManager makes its top activity the focused app). A presentation alone is no app, so the controller stays with the game.
- To change: the focused application check in `notifyKey` and `notifyMotion` (InputDispatcher.cpp).

### fix-ds-review1-3: a held button or stick is let go where it was pressed
- Review finding: the target was chosen per event. A button pressed on one screen and let go after the held screen's app gained or lost focus had its up sent to the other screen. The app that got the down kept the button down, and the same for a stick.
- Chosen: a key's up (and its repeats) goes where its down went, per device and key. When a joystick's events move to the other screen, the app they leave gets the stick centred first (all axes 0, which is a joystick's neutral in Android).
- To change: `mGammaosKeyTargets` and `mGammaosStickTargets` (InputDispatcher.h, used in `notifyKey` and `notifyMotion`).

### fix-ds-review1-4: the second screen's app stays Nano's through a swap
- Review finding: with the Cube's screen main, Nano took the app on the second screen as gone. It cleared `sys.gammaos.nano.panel_app` and never took it back. After a swap back the app was on the Cube's screen but Nano did not know it: no Second Screen App, no touch through Nano's menus, no `drop_input` kept up.
- Chosen: Nano keeps the app while the monitor is the second screen, and through the moments of a swap with neither screen second. Only leaving Dual Screen or an unplug ends it (looked at twice a second, as the monitor's connector is read). With the Cube's screen main, Second Screen App (Back, Close, Move to Main Screen) works for the app on the monitor; Back names the second screen's id.
- To change: `panelAppTick` and `panelAppBack` (NanoMenuOverlay.cpp).

### fix-ds-review1-5: presentation windows are asked of WindowManager
- Review finding: the count of presentation windows went up before WindowManager's checks in `addWindow`, and a failed add never took it down. One failed add refused every swap until reboot.
- Chosen: no count. When a swap is tried, DisplayManagerService asks WindowManager whether any presentation window is on a display now (`WindowManagerInternal.gammaosHasPresentationWindow`), before it takes its own lock. AOSP's own `onPresentation` calls are unchanged.
- To change: `gammaosPresentationShown` (DisplayManagerService.java) and `gammaosHasPresentationWindow` (WindowManagerService.java).

### fix-ds-review1-6: the main screen and the second screen on a device with two panels
- Review finding: the second screen was the first secondary display by id. On a two-panel device with the panel main, the other panel could come first. The main screen then read as the monitor, so Built-in Screen always failed and Controller Focus mapped to the wrong screen.
- Chosen: the main screen is display 0's device. With a panel there, only the monitor beside it is the second screen, so Top is the monitor and Bottom is display 0. With the monitor main, the first panel beside it is the second screen, as before (on a two-panel device, the one with the lower id).
- Not tried: an RG DS with a monitor. TODO.md has a step for it.
- To change: `gammaosPublishSecondLocked` (LogicalDisplayMapper.java).

### fix-ds-review1-7: the trial's seconds, and a pick during a revert
- Review findings: `try panel` gave Nano the full 15 s, not what was left after the swap, so a late Keep could miss the trial. And a try of the panel within 3 s of a Revert answered "main panel" (nothing to change), then the screens went back to the monitor. Nano does not call then (its row still says Built-in Screen), so this was reached from the shell.
- Chosen: `try panel` prints the seconds left after the swap, rounded down; Nano's prompt still ends a second before. While a change is still to be applied (a revert waiting for the 3 s gap), a try is refused as busy ("Wait a moment, then try again").
- To change: `gammaosTryMainLocked` (LogicalDisplayMapper.java).

### fix-ds-review1-8: the Switch Screen glow names the screen that has the controller
- Review finding: the glow always named display 0.
- Chosen: over a game Nano started, with an app on the second screen, it names the screen Controller Focus holds (`sys.gammaos.display.controller`); otherwise display 0.
- To change: `screenSwap` (NanoMenuOverlay.cpp).

### fix-ds-review1-9: also fixed, and not changed
- Fixed: Finnish names the Cube's screen "Laitteen näyttö" in every new string, as the choice does. README says Output Resolution is refused, not that it waits, while the Cube's screen is main.
- Added: inputflinger cases for Nano's home in front, a presentation alone, a key's up after a focus change, a stick centred, Recents on the main screen and a pad's B falling back to Back on the held screen.
- Not added: a case for the `drop_input` clause, which is gone. A fit test for the Keep This Main Screen? dialog: Nano's dialogs shrink a long title to the panel and wrap the body, and test_text_fit has no model of the dialog (Keep This Resolution? has none either).
- Checked here: the changed Java files compile against the build 43 services jar and the arrangement check passes; InputDispatcher.cpp, InputDispatcher_test.cpp, NanoMenuOverlay.cpp and NanoMenuMonitorMode.cpp pass the AOSP build's clang command (`-fsyntax-only`). Not run: inputflinger_tests (needs a build), and nothing on a Cube.

## review-ds round 2: fixes from the second review of dualscreen2 (2026-11-30)

### fix-ds-review2-1: an Android game is named, and a game Nano can't name is refused
- Review findings: Nano named the game for system_server's check only for ROM launches, which are all emulators that say they are games. An Android game started from Android Games was never named, so one whose manifest doesn't say it is a game was swapped and restarted. And a ROM game whose package Nano could not resolve was sent unnamed too.
- Chosen: Nano names the app in front when Android Games lists it, shown or hidden, and an app Nano started is in front. system_server's manifest check then refuses one without `CATEGORY_GAME` or `isGame`. This is D19's rule, manifest flag or launched as a game, with "listed in Android Games" for "launched from it": the same app opened from Applications is refused too. A game Nano can't name (an emulator's, with no package known) is refused in Nano with "Close the game to change the main screen".
- Why: a refusal is the safe failure. A swap that restarts a game loses its progress.
- Cost: an app in Android Games that is not really a game and doesn't say it is one can't be swapped while it runs. Close it first.
- To change: `mainScreenChosen` (NanoMenuMonitorMode.cpp). Counting only shown entries: pass a `hidden` flag to `androidGameFile` and skip hidden ones.

### fix-ds-review2-2: no Controller Focus latch outlives Dual Screen
- Review finding: a key's latch was read and erased only in Dual Screen. A button held when Dual Screen ended kept its latch, and the next Dual Screen's first press of it went to the second screen's app, even with Controller Focus on Main Screen. A stick's latch sent a stray centred event the same way.
- Chosen: outside Dual Screen a latched key's next event drops its latch; its up goes where its down went, so the app that got the down lets go. A latched stick is centred once on the screen it went to. A device's reset drops its latches. Nothing else changes outside Dual Screen: with no latch left, the check is skipped.
- To change: `notifyKey`, `notifyMotion` and `notifyDeviceReset` (InputDispatcher.cpp).

### fix-ds-review2-3: Back's display is kept through a swap
- Review finding: the dispatcher checked Back's display against Controller Focus again when it dispatched it. A swap between Back's down and up (Bottom Screen, then the Cube's screen made main) sent the up to the main screen, and the second screen's app kept Back down.
- Chosen: a controller's Back keeps the second screen when notifyKey gave it that display, whatever Controller Focus says by then.
- To change: `getTargetDisplayId` (InputDispatcher.cpp).

### fix-ds-review2-4: the 3 s gap starts at every change of the screens, and the trial is tested
- Review finding: only a swap started the 3 s gap. Entering Dual Screen (the game moves) or a plug-in let a swap come at once, inside the screens' own mode change.
- Chosen: every re-arrangement with a monitor in starts the gap: a swap, a plug-in, a mode switch. A pick inside it says "Wait a moment, then try again".
- Also: the trial's decisions (what a try answers, its seconds, its timeout, its end, keep) are now pure functions in GammaosScreenArrangement, and GammaosScreenArrangementCheck runs their cases. TODO.md step 2 says "trial panel 14" (or less), as the reply is rounded down.
- Not changed: the review's note that InputDispatcher reads two properties per controller event. It reads several per key already, and the dispatcher also builds for the host, where libbase's cached property reader does not exist. Not worth a host-only path for this build.
- To change: the end of `gammaosArrangeLocked` (LogicalDisplayMapper.java); `SWAP_GAP_MS` (GammaosScreenArrangement.java).

## review-ds round 3: fixes from the third review of dualscreen2 (2026-11-30)

### fix-ds-review3-1: the Cube's Back button follows Controller Focus
- Review finding: over an app PhoneWindowManager holds the Cube's Back press and injects a new Back when it is let go. The injected Back had no display, so the dispatcher sent it to the main screen. With Controller Focus on Brave, the Cube's Back went to the game. Only a pad's B (a fallback key) reached Brave.
- Chosen: PhoneWindowManager keeps the display that notifyKey gave the press. When that is the second screen (`sys.gammaos.display.second`), the injected Back names it, and the dispatcher keeps an injected Back's display in Dual Screen. Any other press is injected with no display, as before. The long press still runs the long-press exit for the main screen's game (dualscreen-D8). The same holds where Back is also the function button.
- To change: `nanoInjectBack` (PhoneWindowManager.java).

### fix-ds-review3-2: the monitor's rotation lock skips a second built-in panel
- Review finding: the lock for the monitor as second screen matched any physical display the composer calls external. On a two-panel device (RG DS) the second panel is called external too. In Dual Screen with the monitor main, that panel lost its own rotation settings and app orientation requests.
- Chosen: the lock needs a real monitor, by the display service's rule (`externalIsMonitor`): on a device with two panels only a display whose EDID names it counts. That second panel keeps its saved rotation, as before.
- Not changed: that panel is still a dual screen second screen for WindowManager (`isGammaosDualScreenSecondary` matches internal and external types). So with the monitor main it gets phase 1's rules like the first panel: its own focus, never the top focus, and a tap there changes no focus. Before dualscreen2 only the first panel had them. Why: both panels are second screens beside the monitor, and the controller rule is the same for both.
- Not tried: an RG DS with a monitor. TODO.md has a step for it.
- To change: `DisplayWindowSettings.gammaosRotationLocked` and `gammaosExternalIsMonitor`. For phase 1's rules on the internal panel only: match `TYPE_EXTERNAL` in `DisplayContent.isGammaosDualScreenSecondary` only when `gammaosExternalIsMonitor` holds.

### fix-ds-review3-3: no forced size on the monitor as second screen
- Review finding: old builds' half_4k mode forced the monitor's size while it was display 0. That size is still saved under the monitor's id, and only display 0's forced size is cleared. A monitor was only ever display 0, where forced sizes are ignored. As second screen it would get that old size.
- Chosen: forced sizes are ignored on any display the rotation lock covers, so the monitor shows its own mode as second screen too. The saved entry stays on disk and does nothing. Densities stay display 0's rule.
- To change: `hasSizeOverride` in `DisplayWindowSettings.applySettingsToDisplayLocked`.

### fix-ds-review3-4: Keep This Main Screen? counts from system_server's answer
- Review finding: Nano takes a call's result only while its menus draw. If the Quick Menu over a game closed while `try panel` ran, the result waited until it opened again. The prompt then counted 15 s from then, longer than system_server's trial. A Keep in the extra time was too late.
- Chosen: the call's thread notes the time it returned, and the prompt ends a second before the trial, counted from then. With 0.75 s or less left to answer (the time the prompt takes no answer), Nano reverts and shows no prompt.
- To change: `mainScreenResult` (NanoMenuMonitorMode.cpp).

### fix-ds-review3-5: also fixed, and not changed
- Fixed: README's general Dual Screen lines (games on the monitor, Back to the game, unplugging) now say they are for the monitor as main screen, and name Controller Focus.
- Added: an inputflinger case for a device reset dropping its Controller Focus latches (`ControllerFocus_DeviceResetDropsItsLatches`). Host string checks for the Back display, the monitor rule, the size rule and the prompt's deadline.
- Not added: an inputflinger case for PhoneWindowManager's held Back. The dispatcher test policy does not hold Back; the case that matters is the injected Back with a display (`InjectedBackForTheSecondScreenGoesThere`), which exists.
- Checked here: the changed Java files compile against the build 43 services jar and the arrangement check passes. InputDispatcher.cpp, InputDispatcher_test.cpp, NanoMenuMonitorMode.cpp and NanoMenuPS3Menu.cpp pass the AOSP build's clang command (`-fsyntax-only`). Not run: inputflinger_tests (needs a build), and nothing on a Cube.

## merge43: the merge of the owner bug fixes into build 43 (2026-11-30)

### merge43-1: a PR_SWAP=1 build says PRSWAP in Nano's Quick Menu
- Found at the merge: review round 2 put "REFRESH" after the release name for a `REFRESH_MODES=1` build (refresh-D3). Item prswap's `PR_SWAP=1` build had its own .pac name and Settings version (`_PRSWAP`), but Nano's Quick Menu > Device and System Information show the release name (`ro.thimsy.release`), so a tester could not tell it from the release there.
- Chosen: build.sh adds "PRSWAP" after the release name for `PR_SWAP=1` (`THIMSY_RELEASE`, "Thimsy 1.0a test 43 PRSWAP"; with `REFRESH_MODES=1` too, "... REFRESH PRSWAP"). README's PR_SWAP paragraph says so, and `test_pr_swap_switch` in tests/unit/test_dtbo.py checks the line.
- To undo: remove the `export THIMSY_RELEASE=...PRSWAP"` line after `VARIANT+="_PRSWAP"` in scripts/build.sh, its line in `test_pr_swap_switch`, and the sentence in README.

### merge43-2: a power-button hold after a crash (merge review)
- Found: the merged settle call is `store.settle(cleanEnd || knownCrash, crash != null)`. A hold writes `power_hold=1` (not a clean end), but a crash outside the display code writes `/data/system/gammaos_framework_crash`, which only the next system_server start reads. A hold while system_server is down after such a crash (a crash loop, the time a user holds the button) leaves both. The next boot then keeps the mode after the audio crash, and counts the hold as one of the 2 keeps after another crash. README, autores-8 and the javadocs said a hold always drops the mode.
- Chosen: keep the code. The crash record says more than the hold, and `CRASH_KEEPS` still bounds it. README's Kept modes bullet, autores-8, display_modes_plan.md step 10 and the javadocs of `MonitorModes` and `gammaosSettleApplyingLocked` now say so. GammaosScreenArrangementCheck checks both cases (`power held after the audio crash, kept`, `power held after another crash, counted`).
- To change: to make the hold win, read `held` (`power_hold=1`) in `gammaosSettleApplyingLocked` and call `store.settle(!held && (cleanEnd || knownCrash), !held && crash != null)`. That gives up fix-bootmonitor-2's keep when the hold is used to get out of an audio crash loop.
- Also fixed here: refresh_matching_plan.md phase 2 and TODO.md still pinned the REFRESH module at `8d85f3fc...` (before fix F). They now say `f9a237f2...`, and that REFRESH_MODES=0 keeps the release's module (MOD-Y1-E with fix F, `47ad1bd2...`). `test_docs` in tests/unit/test_sprd_drm_refresh.py checks the plan names the pin.

## sto: the screen timeout on Nano's menu (owner decision 2026-12-01, test 43)

Test 43 found that the Cube's menu never slept: `dumpsys power` showed a screen off timeout of 9223372036854775807 ms with the setting at 240000. GammaOS's `isNanoDisplayForcedOn` in PowerManagerService pinned the panel on while the resident overlay was the home (`show_overlay=1`, `app_launched=0`), and Nano's own timer skips the overlay. The owner chose "Yes, fix it": the menu follows Settings > Display > Screen timeout. The pins existed because Android never saw the pad on the menu. The cause was InputDispatcher dropping the input while Nano reads it (`drop_input`), not a missing focused window. The dropped input is now reported as user activity, and the menu's pins are gone. tests/unit/test_screen_timeout.py checks all of it on the host.

### fix-sto-1: the menu dims and sleeps on the normal timeout
- Chosen: the overlay home and the cold-boot home drawn through SurfaceFlinger follow Screen timeout (Dual Screen's Control Center keeps its own timer for the bottom panel), with Android's dim (7 s, at most a fifth of the timeout). A press while the screen is dimmed brightens it, and the press also acts in the menu, as it does in Android. InputDispatcher reports a press it drops for Nano at most once a second per kind (button, touch, other), to every display group (`GammaosDroppedActivity.h`). A key's release, a stick resting off centre (under half its travel), a trigger under half, SLEEP and WAKEUP, and the keys that pass the drop (Back, Mode, F10, Home, Power, the volume keys, the slide key) are not reported, the last because they reach the policy anyway. A slide close and a short Power press still sleep at once. Neither ever depended on the pin.
- To change: put a `"sys.gammaos.nano.menu_active"` or a `show_overlay && !app_launched` pin back in `GammaosNanoScreenPin.reason`. To report fewer presses, raise `DroppedActivityThrottle::kIntervalNs` or `kStickDeflection` in GammaosDroppedActivity.h.

### fix-sto-2 (owner question): docked, a monitor and Dual Screen use the handheld's timeout
- Chosen for now: one timeout for every screen. The dispatcher reports activity to every display group (`ADISPLAY_ID_NONE`), so the panel and the monitor dim and sleep together. A controller (gammapad DockWake, fix-review3-1) or Power wakes them, as before. Charging on a dock does not hold the screen on (`def_stay_on_while_plugged_in=false`).
- Question: should a docked Cube, used like a TV console, get a longer timeout or none? The alternative would be a pin while a monitor is the main screen. To keep a docked screen on, add a docked prop, for example `sys.gammaos.nano.docked`, to `GammaosNanoScreenPin.PINS`, set by Nano's dock detection (fix-nanousb-5).
- Linux: Linux docking is not specified yet. `enterDrmSleep` blanks a monitor through `drmFrameEnd`, and a monitor has no backlight to dim, so the dim stage there is the panel's only. This needs the same answer when Linux docking is built.

### fix-sto-3 (owner question): games, DS games, Nano's video and the setup wizard still never idle off
- Chosen: unchanged, these stay pinned: `app_launched`, `drastic_nano.session`, `media_playing` (video only, so music lets the screen sleep) and `setup_active`. Some games hold no FLAG_KEEP_SCREEN_ON of their own (the comment names AM2R), and a game is often watched with nobody touching it. The pin now looks again every 10 s instead of never, and when it ends (a game exits, a video stops) the timeout counts in full from that moment, its dim included, instead of sleeping at once on the last press before the game.
- Question: should a game nobody touches sleep after the timeout, as on a phone? Removing the `app_launched` pin needs no new code: a game's own input reaches Android, and the overlay over a game is covered by fix-sto-1. A DS game in drastic-nano reads the pads from evdev itself, so its pin would need drastic-nano to report activity first. Linux has the same rule (no idle sleep while `app_launched=1`), so the two builds agree.
- To change: remove `APP_LAUNCHED` (or `DRASTIC_SESSION`) from `GammaosNanoScreenPin.PINS`.

### fix-sto-4: what Nano busy holds
- Chosen: a file copy over MTP (`mtp_active`), a scrape or folder copy, a system update being checked, downloaded, prepared or copied, and a video in Nano's player keep the screen on (`sys.gammaos.nano.screen_hold` for the home, `sys.gammaos.nano.overlay.screen_hold` for the overlay; `NanoIdlePolicy.h` `holdScreen`). The timeout counts again from their end, consistent with fix-mtp-2. A launch in flight and a Power press being timed do not hold it, because the press that started them is activity already. They still pause Nano's own timer where Nano runs it. A hold cannot outlive its instance: each instance clears its own at start, when it parks behind an app and when the overlay hides, and init clears it when the service stops.
- To change: `holdScreen` and `pauseTimer` in NanoIdlePolicy.h.

### fix-sto-5: a DRM home, a grab-input home and Linux keep Nano's own timer, now with the dim
- Chosen: where Android does not drive the panel or does not see the pad (a home that draws through DRM, such as the RG DS: `drm_active`; a home that grabs every input device: `grab_input`), PowerManagerService pins the panel and Nano runs the timeout itself, as before. That case replaces `menu_active` for the RG DS. Nano now dims first, using the same rule as Android (`dimLevel`: at least 10 lower, at most 26 of 255, never off), and any input brightens it before the sleep. The sleep is the power button's (`enterDrmSleep`). Nano's own timer no longer asks a home drawn through SurfaceFlinger to sleep (`dosleep`), because Android runs that one, so two timers no longer race there.
- To change: `ownsTimeout`, `dimLeadMs` and `dimLevel` in NanoIdlePolicy.h.

### fix-sto-6: Linux parity (to carry at the next sync of the Linux branch with nano-144)
- Chosen: the same behaviour on Linux. Linux is always the non-overlay DRM-direct Nano, so `ownsTimeout` is true and Nano's shared timer, now with the dim, stays the authority. Linux has no PowerManager and no dispatcher, and Nano already counts every evdev event as input there. To carry over:
  - copy NanoIdlePolicy.h, its test and the new `idleSleepTick`/`idleDim`/`idleUndim` unchanged;
  - bring the `mtp_active` hold that the Linux tree lacks (OA-57/Q7);
  - route `publishScreenHold` through a new `nanoplat::Power::setScreenHold(bool)` (firmware: the prop; Linux: nothing; host fake: recorded), so shared code sets no Android prop on Linux;
  - mark `sys.gammaos.nano.screen_hold` in tools/nano-tree/control-keys.json if its check asks.
- Open on Linux, not changed here: the Screen Timeout row reads a fixed 60000 ms, because ShellGate refuses `settings` (FEATURE-GAPS S-19). Owner choice: a ConfigStore key (portable-settings phase 6), or hide the row until then.

### fix-sto-7 (review): a direction held to scroll holds the screen
- Found in review: on the overlay home Android hears of a held direction once. A held d-pad key brings no repeats there, because EventHub turns the kernel's autorepeat off and the dispatcher repeats only a key it queues, and a dropped key is never queued. A held hat or a stick held still sends no more events. Nano scrolls on with its own repeat, so holding Down through a long list for longer than the timeout minus the dim (12 s at 15 s) dimmed the screen mid-scroll and then slept it. The SurfaceFlinger home (the dispatcher repeats the queued key) and a DRM home (each of Nano's repeats is input to its timer) were not affected.
- Chosen: Nano counts a held direction as a hold (`MenuState::navHeld` in NanoIdlePolicy.h `holdScreen`, set in `idleSleepTick` while `tickNavRepeat` steps it: `mNavHeldDir` set, no launch release awaited, no `mNavRepeatHold`). It goes out through the same `screen_hold` prop as the busy states, so PowerManagerService keeps the screen bright while it is held and counts the full timeout from the hold's end, seen within its 10 s recheck (`GammaosNanoScreenPin.fell`). A press after the release reports at once, as before. Where Nano runs the timer, the hold pauses it and the timer counts from the release, the same as before. The dispatcher was left alone: tracking held keys there needs a timer on its looper, and Nano already knows which hold is a scroll. GammaosDroppedActivity.h no longer says repeats reach it.
- Linux (fix-sto-6): NanoIdlePolicy.h is copied unchanged, so set `st.navHeld` in Linux's `idleSleepTick` too. Linux's timer already counted each repeat, so nothing changes there.
- To change: drop `s.navHeld` from `holdScreen`. A direction stuck down (a broken d-pad, a stick resting past Nano's nav threshold) holds the screen as long as it scrolls, as it already did on a DRM home and on Linux.
