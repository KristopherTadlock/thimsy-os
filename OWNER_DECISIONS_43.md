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
- Chosen: off. The 1080p50 and 1080p100 records are only in a test module: build.sh `REFRESH_MODES=1` (SYSTEM_IMG builds only) writes it, pinned as `REFRESH_SHA256` (`8d85f3fc...`). `REFRESH_MODES=0`, or no `REFRESH_MODES` (the default, which follows `REFRESH`, off), keeps the release's MOD-Y1-E. A build switch rather than a separate tool, so the device test uses a normal build with the module's sha256 checked.
- To change: after the device test, set `REFRESH = True` in scripts/sprd_drm.py. The build then writes the module `REFRESH_SHA256` pins, and `REFRESH_MODES=0` still gives MOD-Y1-E. Update the test in tests/unit/test_sprd_drm_refresh.py that checks `REFRESH` is off.

### refresh-D13: monitors that don't list 50 or 100 Hz get nothing new
- Plan: §10 decision 13 (recommended: EDID policy, no manual "try 50 Hz anyway").
- Chosen: the LISTED gate only. 1080p50 is offered only when the EDID lists exactly 1920x1080 at 50 Hz, 1080p100 only at 100 Hz. The owner's Hisense TV gets neither; the H27S17 gets both. The gate uses the frame rate, so an EDID that lists 1080i100 opens 1080p50 too (left as it is).
- To change: the gate in `REFRESH_MODES` (sprd_drm.py: least and highest Hz, exact size). An override for any monitor would need a new gate form in the driver.

### refresh-P1: the vsync grace also follows a power-on
- Plan: §5.5 names a mode switch and a connect.
- Chosen: those, and a monitor's power-on too (a wake, and the power-on that follows a connect). Test 42 B4's trip came 3.03 s after the display was powered on again. A power-on only waits longer: it does not try again a monitor whose vsync was given up on. A mode switch or an unplug does, as the plan says. A switch to a new size counts as a switch, though SurfaceFlinger recreates the display for it.
- To change: the `gammaStartVsyncGrace(displayId, /*switched=*/false)` call in `setPowerModeInternal` (SurfaceFlinger.cpp, in the patch). The grace and the 3 s are `kGrace` and `kStale` in GammaVsyncWatch.h.
