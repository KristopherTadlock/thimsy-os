# Thimsy to-do list

Built 2026-11-21 from the plan docs in this folder, each checked against the README and the source. Statuses in some plan files are stale; this list is the current view. Items that need a decision from the user are marked **(decide)**.

## Priority

1. **Network Shares security fix** (network_storage_plan.md phase 0). The shipping share client runs as root on an old libsmb2 with known memory bugs, and stores passwords in a form the public image can decode.
   - Update libsmb2 to 6.3.2.
   - Rename over an existing file, and SMB2 FLUSH on fsync.
   - A `statfs` fallback instead of reporting 0 bytes free.
   - Passwords out of properties: Keystore, AES-GCM, store only the NT hash.
   - `PR_SET_DUMPABLE` off.
   - A README section on Network Shares.
   - **(decide)** OK to ship this in the next build, ahead of the rest of the plan?
2. **Device checks that are still owed.** These need someone with a Cube; the code is in.
   - Dual Screen and Mirror: display_mirror_plan.md risks, dual_screen_plan.md risks.
   - The Docked checklist (external_display_modes_plan.md §8).
   - The button map checklist (button_map_overlay_plan.md §9.6).
   - First-boot game launch: capture a real first-boot log, then run acceptance tests 1-8 (first_boot_game_launch_plan.md).
   - The USB-C dock fix, which test 40 ships without a device test (the first run on a Cube is test 40 itself), and the display mode checks (Displays: USB-C docks and display modes).
3. **First-boot game launch fixes** (first_boot_game_launch_plan.md).
   - A: reload the config explicitly after setup, show "Preparing game library...", and give feedback on a launch tried during it.
   - B: add `mEsdeTheme` to the animation predicate, and record a pending reload while a submenu is open.
   - D: install `nano_systems.json` atomically in `mods/50-nano.sh`, and report a failure.
   - Launch diagnostics: config generation token, rejected-launch reasons.
4. **Multi-device support** (multi_device_plan.md). Phase 0 (facts from one firmware image per chipset family, no hardware needed) and the owner's decisions 1-6 (first device after the Cube, shared system image, devices without odm, scope, BROM unlock and patched SPLs, hardware) come before any code.
5. **Linux handhelds** (linux_handheld_plan.md). Decided 2026-11-25: a Thimsy Base (Buildroot, mainline kernel, Thimsy's own U-Boot, BusyBox init), a 3 s cold boot on RK3566, and ROCKNIX's coverage as the first goal, reached by "Thimsy Base + importer" (`thimsy-import` tracks ROCKNIX's hardware layer; families arrive in waves 0 to 4; decision 21). **SD-only (owner, 2026-11-25):** the Linux install never writes internal storage and erasing Android is dropped; writing a bootloader with a verified backup is deferred to later, so the Qualcomm families (wave 3) wait. Phase 0 spikes (the ARC-D's three SD-only routes, FlipBase ported to the ARC, the Panfrost and libmali A/B, the rotation contract, a `thimsy-padd` prototype) and the open decisions 2, 4 and 11 (first device, display stack, GPU driver: the most stable driver ships first), with 7 (the order of the six plans), 22 (kernel per family) and 23 (input), come before any code. Decision 18 (BL31) is decided for RK3566: the unit's own vendor BL31, as FlipBase does.

## Global shaders: multi-pass filters like RetroArch (user request, 2026-11-21)

- **Today:** the global shader runs in SurfaceFlinger, over the whole composition.
  - Built-in single-pass types: CRT Simple, LCD3x, LCD, Blur Fill.
  - The 4:3 and 8:7 Cropped surface scalers.
  - Three custom multi-pass chains already exist:
    - SkSL from `.slangp`: history and feedback are faked, and many shaders don't compile (CRT 26/116, LCD 36/80).
    - Vulkan `.slangp` (`custom-vk`): has history, feedback, LUTs and float/sRGB framebuffers, but waits on the CPU each frame.
    - GLES `.glslp` (`custom-gl`): up to 8 passes, no sRGB framebuffers, no history, no feedback.
- **RetroArch slang presets as global shaders, with `#pragma thimsy_target` (OA-74): Linux v1, tackled at the first Linux build; design done, not implemented.**
  - The design: [`docs/linux/slang-global-shaders.md`](docs/linux/slang-global-shaders.md). It covers both builds:
    - one compiler (`thimsy-shaderc`, with its own exception-enabled glslang and SPIRV-Cross on both builds) and one bundle format;
    - one shared GL runner and per-frame planner in `nano/shade/`, with only the import and hand-back per build (the hook on Linux, RenderEngine on Android), and one shared compile launch policy;
    - the pragma, with **surface** as the default; on Linux, composition covers the whole mode (bars included) for a plane-scaled game;
    - the **Parameters sub-menu** under Global Shaders, on both builds (OA-74; slang design section 9): an Apply To row with **Preset's Choice**, **Just Games** (surface) or **Whole Screen** (composition), and a slider per `#pragma parameter`. The values are saved per preset in Nano's override file; since OA-78 the target is one property, `persist.gammaos.shader.custom.target`, cleared on a new preset, as Android built it (slang design 9.3, Q15, confirmed by OA-79). Nothing is written to the preset or shader files, and Reset returns both to the preset's own. Target precedence: the menu, then the preset key, then the pragma, then surface. A change is a runtime input and never recompiles. The pragma generalises Android's existing per-type choice (`GammaShaderMode` Off/Surface/Composition, `ThimsySurfaceFilter`) to per preset (slang design sections 8.2 and 8.5). Linux in SL3; on Android the Apply To row is written (ad08f59) and takes the bundle's target in SA1;
    - the status values, the tests, the phases (SL1-SL4 on Linux, SA0-SA3 in the AOSP windows), the parity table with its proposed `FEATURE-GAPS.md` exceptions, and the owner's questions (Q8 and the `thimsy_target` part of Q11 answered by OA-74; Q15, Q16 and Q17 added by OA-78 and answered by OA-79; the rest of Q1-Q17 open).
    - **Native pixels (OA-78, 2026-12-06):** a surface preset runs on the game's native pixels, rebuilt from the detected pixel grid; 4:3 and 8:7 Cropped detect only with Sharpen Pixels on (off by default). Written on Android (branch `claude/global-shader-locking-fix-b24c3c`, ad08f59), not built or run on a Cube. Linux has no pixel-grid code yet: the plan is slang design 7.3.2 (the detector ported once to C11 in `nano/shade/PixelGrid.h`, run in the hook only while a surface preset or Sharpen Pixels needs it, Android's `tests/fixtures/pixel_grid` shared), in SL2 and SL3. `global-shaders.md` on `linux-next` follows in 4.3 and 4.4 (Android's `gammaCropScale` and Sharpen Pixels), 6.1 (the new keys), 7 (the Apply To, Shape and Sharpen Pixels rows) and 14 (divergences); `overlay.md` on `linux-next` follows in 2A.7 (the detector's worker, readback and per-game state) and 2A.6 (slang design 7.3.2).
  - The Android to-do lines below are folded into that design; each names its section there.
- **To do:**
  - Make RetroArch presets work fully (slang design sections 2 and 4): per-pass `scale_type`/scale, `filter_linear`, `wrap_mode`, `mipmap_input`, `float_framebuffer`, `srgb_framebuffer`, `alias`, `frame_count_mod`, LUTs, `OriginalHistory`/`PrevTexture` (history), `PassFeedback`, and parameters.
  - One chain engine for both formats, with no pass limit (slang design sections 7.6, 8.3 and 8.6).
  - Remove the CPU syncs and readbacks (`vkWaitForFences`, `readPixels`) so a chain fits the composition frame without added latency (slang design section 8.4).
  - Run a chain on the game's own surface (the plan's `surface` target), not only on the whole composition, so the menus and overlays stay sharp. This needs per-surface render targets: their lifetime, resizing when the game's buffer changes, and composition-cache invalidation (slang design sections 8.2 and 8.5).
  - Per-shader parameters in Nano's Parameters sub-menu (the `#pragma parameter` values), saved per preset, and the Apply To target row, one property cleared on a new preset (OA-78; slang design section 9).
  - Measure GPU cost and latency on the Cube's Mali-G57. Publish a compatibility list, as the README does today for the SkSL chain (slang design section 14).
  - Fold in global_shader_extension_plan.md:
    - `#pragma thimsy_target surface|composition` (§4), renamed and with **surface** as the default by OA-74 (slang design section 3);
    - separate surface and composition slots (§5);
    - per-app profiles (§6);
    - touch remapped through the projection (§11);
    - geometry test image and cost measurement (§13).
  - The plan's status line ("not implemented") is stale and should be updated.

## Storage

### USB drives (usb_storage_plan.md): not started
- A drive model (`NanoDrives`) replacing `sdCardRoot`/`sdIsSlot`/`emuSdSlotCard`.
- Settings > Storage: one **Storage Drive** (OA-56 replaced the ES-DE Drive and Emulator Settings Drive pair; OA-60 confirmed it) and the prompt "Use the files on this storage device?" for a new drive; the drive last used is remembered, so a reboot does not ask and the same drive put back is used at once (OA-64 A2); one drive in use at a time, plus the primary boot drive. A new drive that holds settings is asked about even while one is in use, and "Yes" switches to it, after the live files' changes went into the first drive's set; a switch during a game is not deferred (OA-64 A4); several at start are listed, one or none picked, unless the remembered one is in (OA-60 Q33).
  - A change the drive cannot take (pulled during a game, a failed write, during the grace or after it) is lost at once; nothing is held or retried, and nothing is kept on the device for it (OA-60 Q34, OA-64 A3).
  - Removal brings back the device's own files, with a banner; nothing is merged when the drive returns.
  - "Yes" on a drive with no emulator set for this device copies the device's set there first.
- The set in use from the drive in use, of any kind. `repoint()` only to the drive in use or the device's own storage. Migrate `emu_sd`/`emu_sd_card` and today's USB mixed state.
- Replace `esdeStoreFollowCard()`, and fsync after the ES-DE store's renames.
- "Move ... to Drive..." with a drive picker. Setup offers a USB drive when there is no card.
- Drive names on screen: "microSD card" / "USB drive <label>". Re-key about 60 strings in 21 languages.
- Clones (one volume id on two drives) are one drive: use the one attached first, or at start the lower slot, and ignore the other (OA-64 A54, replacing the refusal of both; done for Linux in thimsy-session's `VolumePolicy` on step/w20-audit-next, uncompiled). Keep the 10-s grace for the drive-out banner only (OA-64 A3: nothing held during it).
- Reword the known issue about USB and the storage privacy rules.
- **Answered (OA-56, 2026-11-29):** no mirror: internal storage holds the device's own files, which no drive changes (the plan's question 1); a returning drive is asked about again, never remembered (question 2). *Changed by OA-64 A2:* the drive last used is remembered and used again at once when it comes back.
- **Answered (OA-60, 2026-11-29):** one storage drive plus the primary boot drive (internal storage on Android, the boot card on Linux), with ES-DE's files and the emulator settings both on the drive in use (the plan's question 3). Several drives at once, merged, with a priority menu, is later work (the Linux handhelds entry).

### Per-emulator storage location (owner, 2026-12-03): not started, no analysis yet
- **Goal:** the user picks, emulator by emulator, whether its internal files live on the SD card or on internal storage. Emulators with large internal storage, such as hakuX (Xbox) or PS3 emulation, can perform much worse from an SD card than from internal storage.
- **Default:** everything moves to the SD card; keeping an emulator on internal storage is the user's choice.
- **Where the choice appears:**
  - during install;
  - in the move dialog;
  - in the menus, per emulator, changeable later.
- Same behaviour on Android and Linux (OA-72).
- **To work out later:** which emulators to list and which of their files count; free-space checks; card removal; how it fits the one Storage Drive (OA-56, OA-60) and the USB drives plan above.

### Network shares (network_storage_plan.md): not started, not to be implemented until approved
- Phase 0: see Priority 1.
- Phase 1: prove on a Cube (§4):
  - FUSE passthrough; a stub volume by hand; `getExternalFilesDirs`;
  - throughput; sleep and wake; mmap and locks; rename-over; 1 MiB reads.
- Phase 2: shares as vold stub volumes with stable UUIDs.
  - vold patches; no MediaProvider scan; the denylist enforced inside sharefs.
  - Nano drive kind "network"; correct launch links.
  - Depends on the USB plan.
- Phase 3:
  - an async context pool and libfuse's low-level API with caches;
  - BoringSSL crypto with GMAC and GCM;
  - reconnect and wake handling.
- Phase 4: streaming block cache, Keep on Device, warm on highlight, launch traces.
- Phase 5: Move Installed Content to Network (Vita3K, Eden, Dolphin, ARMSX2, PPSSPP); a library index and thumbnail cache.
- Phase 6: discovery (mDNS, WS-Discovery, NetBIOS), an Add Share wizard, clear errors, Wake-on-LAN, save backup to the share.
- Fix README: Dolphin does have settings for its Load and resource-pack folders. Review the libfuse static-link licence.
- **(decide)** Keep NFS, WebDAV and FTP, or hide them?
- **(decide)** Allow ES-DE and emulator settings on a share?
- **(decide)** Cache on internal storage only, or the card too?

### File sharing server (file_sharing_plan.md): not started
- Phase 1: libsmb2 server spike on the Cube, then the client compatibility matrix, then go/no-go.
- Phase 2: SMB MVP.
  - The `thimsy-fileshare` daemon with its SELinux domain, and a 0600 config.
  - Share roots on the lower filesystem with `openat2` beneath them.
  - mDNS (`thimsy.local`).
  - Settings > Network > File Sharing, with translations.
- Phase 3: FTP on port 2121.
- Phase 4: change notify, WS-Discovery, FTPS, SMB3 encryption, rescans, a status-bar icon.
- Also: a Wi-Fi high-performance lock, a failed-login lockout, `SCHED_IDLE` transfers, stress and game-impact tests.
- **(decide)** Drop root after binding?
- Shares the discovery code with the network plan.

## Controllers

### Controller layout (controller_layout_plan.md): partly done, differently from the plan
- **Built in test 36:** positional keylayout, ABXY Swap on by default, Nano un-swapping gammapad's pad so A confirms.
- **Test 37 (user's rule, 2026-11-21):** gammapad always gives the built-in (Nintendo-layout) pad by position, so the Cube's B is Xbox A in games; ABXY Swap (off by default again) swaps every controller. gammapad tags each face button's source layout (`EV_MSC`/`MSC_SERIAL`); Nano's menus read every pad by print; the DS player and Nano's Quick Resume players play by position, through the swap. Settles §16's question: ABXY Swap stays gammapad's input swap, for all pads.
- Only 484b:1101 counts as Nintendo layout; other handhelds' pads and a Switch Pro controller would need adding (Phase 1).
- A tester who saved ABXY Swap on in test 36 or earlier gets the swapped layout now (the saved value's meaning flipped).
- **(decide)** SeedlessDS's default map has DS A on BUTTON_A (the bottom button), WatermelonDS and drastic-nano on the right button (controller_layout_plan.md §1.7).
- A pad read directly (Controller Enable off, or a pad gammapad doesn't merge) keeps its print in the DS player and Nano's Quick Resume players.
- Phase 1: layout table (`families.json`, `face_layout`), per-device normalisers, the Xbox North/West and Switch Pro model fixes.
- Phase 2:
  - prompts follow the primary pad's printed labels;
  - a "Menus & Players" section: Merge Controllers, Primary Controller, Button Prompts.
- §11: migrate `abxy_swap`, `face_swap`, `face_glyphs` and the hotkeys.
- Phase 3: drastic-nano and the in-process runners use position-based roles.
- Phase 4: PhoneWindowManager tracks the primary controller; hotkeys by `FACE_*`.
- Phase 5: Merge Controllers actually merges (`persist.gammaos.gamepad.merge` is only logged today), and per-emulator positional provisioning.
- Phase 6: gammapad reads `_Version_` and `/product` keylayouts (a DS4 is scrambled today); per-source swap (done for the built-in pad in test 37).
- Phase 7 (optional): Identify Controller.
- README and HOTKEYS wording; the §13 device checklist.
- **(decide)** Q11 (other handhelds' layouts), and the §15 defaults "chosen pending objection".
- **Pending from the user:** RetroArch buttons with Controller Enable off reported wrong; waiting on the adb output (keylayout in use, `retroarch.cfg` binds, remaps).

### Button map overlay (button_map_overlay_plan.md): phases 1-5 done
- [ ] **Android change: the button map pauses the game (owner, OA-71, 2026-11-30).** `NanoMenuButtonMap` never pauses today (`nano/NanoMenuButtonMap.cpp`:17-20: the overlay is up with `drop_input` only). Over a running app it must pause the foreground game while the map is shown, the same way the Quick Menu will (OA-69 Q4), and resume it when the map closes; opened from the Quick Menu, the game stays under the one pause. Linux does the same through the hook's gate (`docs/linux/overlay.md` 2A.5, 9.2).
- Phase 6:
  - pad drawings (`rg_cube`, `xbox`, `playstation`, `switch_pro`, `generic`);
  - an optional mouse-mode list;
  - a Table view in drastic-nano's panel.
- gammapad publishes the source pad's bottom button (`sys.gammaos.gamepad.south`).
- §10 side fixes:
  - README: the browser controls need Controller Enable;
  - stale HOTKEYS wording for drastic-nano;
  - default Dolphin (`GCPadNew.ini`) and Azahar pad binds;
  - hotkey rows labelled with Android keycodes.

## Displays

- **Monitor resolutions other than 1080p60:** implemented for test 40 on the 1.4.4 base, untested on a device; see "USB-C docks and display modes" below. external_display_modes_plan.md §R ("Resolution") still describes the old 1080p60-only rule.
- **Mirror mode** (display_mirror_plan.md): document it in README; the "External monitors" section still says nothing is mirrored. Known gaps:
  - clock drift between panel and monitor;
  - the boot splash on the panel only;
  - FLAG_SECURE layers black on the monitor;
  - shimmer below 720 lines;
  - touch depends on display order;
  - a two-panel device shows only the top screen;
  - unfiltered frames while switching.
- **Dual Screen known gaps to re-check on a device** (dual_screen_plan.md):
  - touch while the UI is on the monitor;
  - a panel app's keyboard only while it has the controller;
  - a stale monitor frame under a panel menu;
  - a menu staying on the monitor right after a game or plug-in.
- **(decide)** Confirm that brightness drives the Cube's screen in Dual Screen (marked "assumed").
- **(decide)** Unplugging the monitor closes the app on the Cube's screen. Keep that, or keep it open?
- external_display_modes_plan.md §8 host tests: check which still exist or are obsolete.
- external_display_routing_plan.md is superseded: archive it.

### USB-C docks and display modes (usb_c_dock_plan.md, display_modes_plan.md): implemented for test 40, nothing run on a device
- **Goal:** a powered USB-C dock gives power in, picture and USB at once; a monitor can run at modes other than 1080p60 (1440p60, 1080p120, later 4K30), chosen in Nano with confirm-and-revert.
- **Decisions taken** (dock plan §12; display plan §7):
  - D1 dtbo entry 2 only; D2 the PPS APDO dropped from sink-pdos; D3 device-tree route, no module patches; D4 DP-B ships, DP-A, DP-C and DP-D don't; D5/D11 no charging step 2 (unidentified sources stay at 1.05 A); D6 no F4; D7 source PDO v3 (5 V 900 mA); D8 no other devices' firmware; D9 back up first, recovery is a Full install; D10 the core c2c set (stage 1b) with `vbus-supply`, no `use-pdhub-c2c` on pd@e00, no 1d.
  - Test 40 ships the dtbo fix untested on a device (the owner's decision; no phase-1 hand test): `DOCK_FIX` defaults to 1 (`DOCK_FIX=0` keeps the stock dtbo), and `tested_sha256` in `scripts/patch_dtbo.py` holds `94c0f3d4bb1fbbf518a0461db39908d02fd67e320e52c45ced540076d09c5536`, approved without a device test; `build.sh` still refuses any other image, and needs `fdtoverlay`. README tells testers to back up, be ready for a Full install, plug a dock's charger in first, and what to report.
  - Display modes: kernel route; link-bandwidth check with 1000 (no audio headroom); Auto stays at 1080p60 (stage 1); 3840x2160 only with Step 5 (hidden for now), DCI 4096 wide never; 1440p60 offered; kept per monitor model (a hash of `DeviceProductInfo`); modes below 50 Hz hidden in Dual Screen; 15 s with the cursor on Revert; physical and render range pinned to the mode's rate; no "render at 1080p, output 4K".
  - Every mode user-defined (1B) only with `SYSTEM_IMG` (`THIMSY_DP_ALL_MODES`, set by `build.sh`, in place of the plan's `--all-modes` flag); recovery never gets it.
- **Done:**
  - Build: `scripts/avb_footer.py`, `scripts/patch_dtbo.py` (pure Python, with an `fdtoverlay` merge check that `build.sh` runs against the build's vendor_boot, `fdtoverlay` from `device-tree-compiler` in the Docker image), the `DOCK_FIX` step in `build.sh`, `tests/unit/test_dtbo.py`. The approved image is `out/.dock/dtbo-c2c.img`, sha256 `94c0f3d4bb1fbbf518a0461db39908d02fd67e320e52c45ced540076d09c5536`, checked offline against vendor_boot's base DT and `live.dtb`.
  - `scripts/sprd_drm.py`: the link-bandwidth check and the DCI reject (display plan 1A, 1C), DP-B as its own list (`HPD_PATCHES`), 1B behind `all_modes`. Checked statically against the original module only.
  - Framework (1.4.4): the monitor's mode filtered, held, tried, kept and reverted in system_server; the applying marker; `cmd display gammaos-monitor-mode`; `sys.gammaos.display.monitor_mode`.
  - Nano (1.4.4): Output Resolution, Refresh Rate, Keep This Resolution? and Forget Monitor Resolutions (`NanoMenuMonitorMode.cpp`, `NanoMonitorMode`); NanoTypec 4e items 1-4 and 7 (docks left alone, the flip branch, no dwc3 debugfs, port found by what it can do); `tests/unit/test_nano_units.py` builds both host test suites with g++.
  - Installer (repo thimsy-os, branch universal-installer): DTBO and DTBO_B written by Update and no longer read back, the `update`/`update_check` overlap check, `MIN_INSTALLER` 0.1.0-test20, e2e and package tests.
  - README: External monitors (the driver, Output Resolution, USB-C docks, the port lookup), Building (`DOCK_FIX`, `patch_dtbo.py`, `avb_footer.py`).
- **Still to do without a device:**
  - Display plan Step 3's SurfaceFlinger part: restart a monitor's vsync window (`gammaCheckMonitorVsync`) when its mode changes. Not implemented (§12 says so); without it a slow modeset can trip the "no composer vsync from monitor" fallback.
  - Step 5: client composition for a monitor at 3840 wide; then set `ro.gammaos.display.uhd=true` so 3840x2160 is listed.
  - A full `SYSTEM_IMG` build: the framework code was compiled only against stubs, and Nano's `NanoMenu.cpp`, `NanoMenu.h`, `NanoMenuMtp.cpp`, `NanoMenuPS3Menu.cpp` and `NanoMenuSettings.cpp` (the `ro.thimsy.release` suffix in System Information) edits were never compiled. The text shader's `highp` (`NanoMenuShaders.cpp`) is GLSL compiled only on the device.
  - A native speaker's review of the 19 new strings in each translation.
  - Run the installer's `installer/tests/e2e.sh` with a real `WORKSPACE` and `PACK_DIR` before release: `run-all.sh` skips it without them. Meanwhile the engine test `rg_cube_update_writes_dtbo_and_reads_back_the_rest` checks the RG Cube's update plan (both dtbo slots written, no dtbo read back, the rest of the boot chain read back).
  - Set the executable bit on `scripts/patch_dtbo.py` and `scripts/avb_footer.py` when committing (`git update-index --chmod=+x`).
  - Optional: `test_vendor_patches.py`'s footer tests onto `avb_footer`, then drop the `footer_info` wrapper in `patch_vendor_boot.py`.
  - Stale text: external_display_modes_plan.md §R.
  - Auto stage 2 and a "native" mark in Output Resolution: the framework can't tell the native mode once every mode is user-defined.
- **Needs the device:**
  - Phase 1a: back up, confirm download mode, `lpdump` and fastboot `--set-active` (Q6, Q11, Q12).
  - **The dtbo fix on a device, with test 40** (it ships untested; phase 1's hand test was skipped): boot, a plain charger, a dock with its charger plugged in first (power, HDMI, USB3 and USB2), an HDMI dongle or hub without a charger, and a self-powered dual-role USB-C monitor without PD (VBUS from tcpm `set_vbus` with c2c, never observed; test 40 is a 1.2-base build without NanoTypec, so only the first plug-in after a boot tests the fix, and the NanoTypec flip case waits for a 1.4.4 build); check the installed DTBO's sha256 is `94c0f3d4…`; an Update from a clean install and a Full install (phase 2). If it fails: a Full install of an earlier Thimsy or stock PAC, then debug against build 40 (dock plan §9 stage 1b on slot A) and record the results in dock plan §2.
  - Before test 40 leaves draft (DP-B changes today's behaviour): matrix rows 1, 3 and 5, and a dongle whose first Attention is 0x18a.
  - Display modes: display plan §6 for 1440p60, 1080p120 and (after Step 5) 4K30; the revert paths; the applying marker; SELinux for the `sys.` property and `/data/system/gammaos_monitor_modes.txt`; that Nano's `cmd` call passes the uid check; the side panels and dialog in every theme.
  - Nano's text shader at `highp` (`NanoMenuShaders.cpp`): it compiles on the Mali-G57 (no shader error in logcat at Nano's start), and glyphs packed past texel 1024 of the atlas are sharp. The atlas is 2048 texels tall on every device (`mAtlasH`, `NanoMenuRender.cpp`), so this applies everywhere, not only where it is 2048 wide.
  - DP-A (with variant (a), or with DP-D), phase 3, after phase 1; Nano's DP retry (4e.5) needs it.
  - Charging step 2 (phase 5): measure first; needs D5, D11 and Q5.
  - 4K60 over YCbCr 4:2:0 for video (display plan §8): only after the modes above work on the device.
  - Phase 6 dock matrix, phase 7 other T820 devices (D8), the Wi-Fi drops (dock plan §11), and the open questions Q1-Q13.

## Packaging

### Device profiles (device_profiles_plan.md): not started
- Phase 0: layer files and resolver (`devices/`, `displays/720x720`, `socs/unisoc-t820`, `gpus/mali-valhall`). The output must stay byte-identical.
- Phase 1: Small and Medium profiles; rename `heavy` to `large`; additions to `pack.json`.
- Phase 2: an installer profile picker with Recommended and fit labels.
- Phase 3: a second T820 device (RG556).
- Phase 4: more chipset families.
- Phase 5: Ultra (Eden, Winlator, GameNative, RPCSX).
- **(decide)** §11:
  - Ultra fetched from upstream, or not shipped?
  - label wording;
  - hide systems with no emulator;
  - Small's home theme;
  - Medium's DS default;
  - keep the H700? (linux_handheld_plan.md Phase 7 and its decision 12 depend on it)
- Phase 3 (RG556) is the same work as multi_device_plan.md phase 2.

### Multi-device support (multi_device_plan.md): not started (user request, 2026-11-24)
- **Goal:** every handheld GammaOS supports with an Android build (47 entries in scope; the two Konkr devices run GammaOS Pico, which isn't Android, and are excluded), from one tree, one shared system image and one installer.
- **Android 14:** 26 entries already run an Android 14 system on their vendor (25 a GammaOS build, the RP Classic its stock firmware), 6 likely work, 15 are assumed (plan §2).
- **Known or likely incompatible** (plan §2.1):
  - GameMT E6 Max: MTP crashes;
  - RP Classic made from March 2026 and RG557 on stock v1.26+: hardware revisions that boot loop;
  - Helio G99 devices: KeyMint/TEE OS-version lock;
  - RP Duo Lite: Android 14 system on an Android 15 vendor.
- **Works, with limits:** A133P vendors boot Android 14 but fail a strict VINTF check, and Android 14 is their last release; RK3566 has no Android 14 boot yet (an Android 12 GSI runs on the RG353P/V/M and ARC-D stock vendor); 1 GB devices (RG DS Plus, TrimUI Brick, TSP, most RK3566) are short of memory.
- **Bases:** only public GammaOS releases can be fetched: the RG DS is on v1.4.1 (v1.4.4 is supporter-only), and the RG DS Plus has no public download at all.
- [ ] Phase 0: unpack one image per family; record partition tables, super sizes, vbmeta, vendor props, kernels, power-supply names and maskrom IDs; diff GammaOS system images against Thimsy's; offline `checkvintf`.
- [ ] Phase 1: device descriptors and `build.sh DEVICE=` (the release-system build stays Cube only), container and logo backends, optional vendor steps, a byte-identical Cube golden test; `ro.thimsy.device` and Cube facts moved out of the shared system image; upstream's updaters (`gammaos-ota`, `NanoOtaCheck`) dealt with before any device that has a GammaOS OTA endpoint; installer Backend/Container traits, family files, typed recipes, identify probe and model check by readback, variants and preconditions.
- [ ] Phase 2: the other T820 devices, RG556 first, then RG406H, RG406V, RG476H, RG Slide.
- [ ] Phase 3: T618 PAC devices: RG Rotate, RG Vita.
- [ ] Phase 4: installer fastboot backend: RG405V, RG405M, RG505, the three Helio G99 devices, RP4 Pro, RP Classic.
- [ ] Phase 5: installer SD-card backend: RG DS, RG Vita Pro, GKD 350H Ultra, then the three 2 GB A133P devices (MagicX Mini Zero 28, Zero 40, XU20 V32).
- [ ] Phase 6: qdl (Air X), SP Flash (Pocket Air Mini, RG557, RG477M, RG477V), PhoenixSuit walkthrough (E6 Max).
- [ ] Phase 7: deferred: RP Duo Lite (after GammaOS 1.5.0 is public), RK3566 Core devices (after a test boot; kept: linux_handheld_plan.md decision 3, 2026-11-25, makes the ARC-D offer both Android and Linux Thimsy), TrimUI Smart Pro, RG DS Plus (also needs a public release), TrimUI Brick and other 1 GB devices.
- [ ] Alongside: package format 2 with a shared system artifact (a minimum-size system grown per device); signed remote catalog.
- **(decide)** The plan's §12 decisions 1-18. First: RG556 or RG Rotate as the first device after the Cube. Also: release-system builds Cube only (15), supporter-only bases (16), Format All on the Pocket Air Mini (17), upstream updaters (18).

### Redistribution clean-up (plan_remove_unlicensed_files.md): partly done
- Step 0.3: `scripts/banned_files.txt` and a build check that fails on banned files.
- Replace the PS3 Rodin font (used by the XMB and Minima) and the six PS3 sound effects. It no longer blocks a Linux image: until it lands the original ships (OA-64 A45, no licence gate).
- Replace the ASSETS.md REPLACE rows for the XMB:
  - icons, including the PSN and Walkman logos, and their normal maps;
  - the wave data;
  - `cinfo-bg-photogallery.jpg`;
  - the player control-panel icons.

  Drop the unused files (gradients, `noise.png`, `icon_fw_folder.png`, `wave_boot.bin`).
- Replace the DSi theme's Mirsany font (`dsvec.ttf`), its sprites, `menu_ambiance.wav` and the five navigation sounds.
- **(decide)** The ASK items: `icon_amb.png`/`texenv.png`, `canyon_normalmap.png`, and the 13 ES-DE controller badges.
- **(decide)** M64Plus FZ ships ad SDKs, so there's no complete source for it. Keep it or drop it?
- Step 6: NOTICE items and the vendor-blob origin note. §4: full check on a fresh flash.

### ES-DE on the 1.2 base (plan.md): mostly superseded
- Only matters for the 1.2-base build with a private APK.
  - Ask the ES-DE developers for permission and record the answer; no public build may include the APK without it.
  - Decide on the public-build preconfiguration step.
  - Release notes for installing a purchased APK.
  - On-device tests 1-5.

## Emulators

### User-installed emulators (user_emulators_plan.md): not started (user request, 2026-11-23)
- **Goal:** an emulator the user installs (example: DuckStation for PS1, which Thimsy can't ship) works like a pack-in. That means a launch option per system and per game, universal hotkeys, controller mapping and the button map, Move Emulator Files and the BIOS installer, all driven by an **emulator definition** file.
- **Today on 1.4.4:** a sideloaded DuckStation is already usable from Nano's catalog and ES-DE labels. Quit works through the fallback profile. Save, load, fast forward and rewind, the button map, card storage and All files access don't.
- **1.2 base:** ES-DE already lists DuckStation (Standalone). Everything else needs Nano (D8).
- Phase 0: DuckStation facts on a Cube: signer, launch templates, settings store, bind format, injected F-keys, BIOS folder.
- Phase 1: definition validator (Nano and Java), the deterministic profile precedence fix, Custom > Installed App..., a per-game Custom row, a `playerRepair` fallback, and `mods/hotkeys/duckstation.json` (launch only).
- Phase 2: hotkeys: provisioning into app data, provision before launch, Add Emulator... and Bind Mode, the Quit row in the button map.
- Phase 3: `ThimsyEmulatorRegistry` (signer pinning, consent), registry-owned All files access grants, Import Definition...
- Phase 4: declarative button map readers. Phase 5: data-driven storage groups and a definition BIOS slot. Phase 6: pad provisioning and players (with controller_layout_plan.md phase 5). Phase 7: a signed community definition index.
- **(decide)** D1-D10 in the plan's "Decisions for the user": profile vs separate definitions directory, community index, the All files access prop, fallback on uninstall, generic card storage, DuckStation's load and quit keys, 1.4.4 only or a 1.2 port, signer lineage, grants for imported definitions.

## Kiosk Mode and Toddler Mode (owner, 2026-11-30)

- [ ] **Kiosk Mode blocks every system change, on Android and Linux (OA-72).** While it is on, nothing about the system can be changed: Nano's settings and Toolbox, the Quick Menu's settings tiles, Wi-Fi and Bluetooth, storage moves, themes, installs and deletes. It also suppresses emulator windows and settings: RetroArch's own menu, the standalone emulators' settings screens and menus (PPSSPP, DraStic, Dolphin and the rest), and any hotkey that opens them, so a game can be played but nothing can be changed. Starting and closing games still works.
- [ ] **Toddler Mode (nickname): Kiosk Mode that can only be turned off by editing a file.** No menu, button combination or PIN turns it off; only a change to a file on the device's storage does (from a PC over MTP or a card reader, or over SSH). Decide the file's name and place, what it holds, and how a change is noticed (at start or while running); document it in the user guide.
- Both features follow the shared-code rule (OA-73): the policy lives in shared Nano code, with per-platform hooks only where a platform needs them, and tests for the policy.

## Cross-platform runtimes (owner, 2026-11-30)

- [ ] **Explore: run PortMaster ports on Android with a Linux runtime environment.** PortMaster's ports are Linux programs (SDL2, GLES, often box64 or box86) that expect a Linux userland. Look at what it would take to run them on the Android build: a Linux root filesystem in a container or chroot (as Termux's proot or Winlator do), how the port reaches the screen (SDL on an Android surface, or a Wayland or X server in an app), sound, controllers through gammapad with the same positions and ABXY Swap (test 37), the Quick Menu and pause over a port (OA-68, OA-71), and storage paths shared with the Linux build. Measure the cost on the weakest Android devices.
- [ ] **Explore: run Android games on Linux with an Android runtime environment.** Look at Waydroid (an Android container on Linux: needs binder in the kernel and a Wayland compositor) and the alternatives (Android in a VM, ATL or similar translation layers). Check which kernels in the catalog can enable binder, how it fits with no compositor in the game path (docs/linux/overlay.md), GPU support per chip family (Mali/Panfrost, Adreno/Freedreno, PowerVR), controllers through padd with the same identity, the Quick Menu over an Android app, memory on 1 GB devices, and how apps are installed and shown in Nano.
- Both items follow OA-72 and OA-73: the same behaviour and the same Nano front end on both builds, with only the runtime layer per platform.

## Tiny devices (owner, 2026-11-30)

- [ ] **Explore (later, no investigation yet): devices with as little as 32 MB of memory, such as the Powkiddy V90.** Unverified: these are thought to use an Allwinner F1C100s (ARM9, no GPU, 32 MB built in, 320x240), which MiyooCFW already supports. Nano, the overlay, shaders, ES-DE and Android cannot fit. Cheaper first step: the installer writes MiyooCFW plus Thimsy's folder layout, PC-side scraped art and playlists, so the card and saves move between these devices and bigger Thimsy devices. Bigger option: a Thimsy "micro" tier (ARMv5 toolchain, a small software-drawn launcher sharing Nano's hardware-free headers, a simple Quick Menu while the emulator is suspended), with the parity exceptions listed per feature.

## Game streaming and media streaming (owner, 2026-11-30)

- [ ] **Game streaming app support, on Android and Linux.** Streaming games from a PC or console to the device, for example Moonlight (with Sunshine or a GameStream host), Steam Link, and remote play or cloud gaming services where a client exists. Decide which clients, how they show in Nano (a system or the apps menu), controllers through gammapad and padd with the same positions and ABXY Swap, the Quick Menu over a stream, and hardware video decode per chip (docs/linux/video-decode.md). On Linux, look at Moonlight's Linux clients.
- [ ] **Media streaming app support, on Android and Linux.** Video and music from a home server or service, for example Jellyfin, Plex and Kodi. Decide which apps, how they show in Nano, controller navigation, and hardware decode. Linux depends on the media apps that come after v1 (OA-66 A75).
- Both follow OA-72 and OA-73: the same behaviour and Nano front end on both builds, with only the app layer per platform; a gap on one build gets a FEATURE-GAPS.md row.

## Controller file browser (owner, 2026-12-06): not started, no analysis yet

- [ ] **A file picker and browser app made for controller input, on Android and Linux.** Browse the device's storage, cards and drives with the D-pad, sticks and face buttons, with no touch or mouse needed, and act as the file picker when an app or emulator asks for a file or folder. Same behaviour on both builds (OA-72), shared code where possible (OA-73).
- To work out later: what it replaces or works beside (Android's file picker, Nano's own pickers), which actions it offers, and how it fits the storage and drive model (OA-56, OA-60).

## Security audit (owner, 2026-12-02)

A comprehensive audit comes later; these are the owner's priorities and a broad outline. It covers both builds (OA-72): the same threat model and, where possible, the same protections on Android and Linux.

- [ ] **1. Hardening against remote attacks (highest priority).** A Thimsy device on public Wi-Fi must not be easy to compromise.
  - List every listening service on each build (SSH, MTP/network shares, RetroArch's command port, ADB, netplay, any HTTP or discovery service, the stage/padd/overlay sockets) and close or bind to loopback whatever does not need the network.
  - Default-deny inbound firewall on both builds; services that must listen (SSH when the user turns it on) stay LAN-only (OA-3's rule) and are off by default.
  - Network-facing code runs unprivileged and sandboxed (the share client running as root on an old libsmb2 is already Priority item 1); keep network libraries patched and track their CVEs.
  - Strong defaults: no default passwords, SSH keys or a user-set password, rate limiting, nothing exposed by mDNS/UPnP unless the user turns it on.
  - TLS checked properly for every download (scraper, updates, firmware, shader and core downloads); signed updates.
- [ ] **2. A compromised device must not attack the home network.** If a Thimsy device does get malware, limit what it can do to other devices.
  - Outbound limits: per-app network permission, rate limits and connection caps so a device cannot be used for denial-of-service floods or scanning.
  - No services that relay or bridge traffic; no open proxies; nothing that trusts other devices on the LAN by default.
  - Integrity: verified boot or read-only system image (Linux squashfs, Android dm-verity) so malware does not survive a reboot, and a clear "reset to factory" path.
  - Detection: a simple way for the user to see unusual network activity, if cheap enough.
- [ ] **3. Side-loaded apps are untrusted until the user grants them access.**
  - First-party Thimsy apps (Nano, ShaderControl, the shipped emulators and services) are trusted.
  - Apps the user side-loads start with minimal permissions: no root, no system settings, no access to Thimsy's private data (settings store, scraper credentials, other apps' saves), no raw input devices or display control, restricted network.
  - The user grants the extra permissions an app needs to integrate with Thimsy (storage for ROMs and saves, controller access, the overlay, network), from a clear prompt or the app's page in Settings; grants can be revoked.
  - Android: rely on Android's permission and SELinux model; review what Thimsy's AOSP changes widen (all-files access, system signatures, property contexts, shell access). Linux: decide the app sandbox (separate users, namespaces, seccomp, Flatpak-style portals) and how a side-loaded app or port asks for access.
  - Ports (PortMaster) and side-loaded emulators count as side-loaded unless Thimsy ships them.
- Related existing items: Network Shares security fix (Priority 1), Kiosk Mode and Toddler Mode, ScreenScraper credentials kept unreadable on device (OA-64 A21).

## Android launcher

### Thimsy Home: Nano as an installable Android home app (android_launcher_plan.md): not started (user request, 2026-11-24)
- **Goal:** Nano's features, UI and navigation as a launcher APK for stock-Android handhelds (Anbernic, AYN, Retroid Pocket), installable as the home app. Its game lists, media and theme are interchangeable with Thimsy OS through the `ES-DE` folder, `ROMs` and `Thimsy/theme.json`; like every device, it keeps its own emulator settings and picks in `emulator_config/devices/<id>/` (OA-46, `LIBRARY-FORMAT.md`).
- **Today:** Nano is a root native process tied to the patched framework (properties, raw evdev, DRM/SurfaceFlinger, `/data/system`), so nothing runs on stock Android. The library is portable only in store mode, which only a move to a card turns on. The installer speaks no ADB.
- **Approach (plan §1; D1 decided by the user, 2026-11-24):** one Nano source with a platform layer under it: today's code for the firmware, JNI to a Kotlin shell for the app. Features work by access level: plain, user grants (Accessibility, overlay), shell (Shizuku), root, firmware only (plan §6).
- Phase 0: facts and spikes, nothing run on a device yet:
  - build Nano outside AOSP with the NDK and list every non-NDK call. **Fetch, patch and list done 2026-11-24** (`tools/android-launcher/fetch_nano.sh`, `ndk_probe.py`; plan, "Phase 0 results"): 114 source files, 156,985 lines; 26 compile unchanged, 17 more need only easy headers; platform headers spread through `NanoMenu.h`, `NanoMenuDrm.h` and `NanoVideo.h`; 2,739 privileged uses, 1,639 of them property calls a link-time shim covers. Go so far. **Still open:** a build to object files with shim headers and FreeType, libpng and tinyxml2 from source;
  - draw the ES-DE theme in a plain activity;
  - the launch matrix (each pack-in emulator from an ordinary app) and the input matrix (what the Accessibility key filter sees per device);
  - hotkey drivers without system_server; store mode on the internal `ES-DE` folder; the licence and asset audit; vendor root switches.
- Phase 1: the platform seam in the Nano patch, firmware behaviour unchanged.
- Phase 2: launcher MVP: home role, ES-DE theme with Minima settings, store-mode library, launches, Applications, Android Games, keyboard, scraper, setup.
- Phase 3: the library contract: `LIBRARY-FORMAT.md`, `nano/format.json`, `names.json` and `index.json` without volume-bound paths, store mode on internal storage in the firmware, an ES-DE command and `custom_systems` reader on both sides, shared emulator definitions in `Thimsy/emulators`, round-trip tests.
- Phase 4: over a game: Accessibility key filter with `ThimsyHotkeyController`, the overlay window (Quick Menu, Applications, button map), Close Current App.
- Phase 5: emulator files: guided Move Emulator Files, Shizuku and root providers, hotkey provisioning, button-map readers and the BIOS installer by level.
- Phase 6: the installer's "Keep my Android: add Thimsy Home" journey: an `adb` module, `pack.json` format 2 (`kind: "launcher"`), catalog `launcher:` blocks, devices with no firmware source (AYN, Retroid Pocket 5 and Mini).
- Phase 7: XMB and DSi themes (after the redistribution clean-up), players, File Explorer, share client, Nano Keyboard as an input method, Kiosk Mode, second-screen devices. Phase 8: Thimsy Home as the Boot Android home.
- Shares work with: usb_storage_plan.md (ES-DE Drive = Internal Storage is the same switch as store mode on internal storage), user_emulators_plan.md (the emulator definition becomes the shared profile format), device_profiles_plan.md (profiles pick the launcher journey's emulators), controller_layout_plan.md Phase 1 (`face_layout`), multi_device_plan.md (one device descriptor for firmware, installer and app; one package format 2 covering both the shared system artifact and the launcher kind), plan_remove_unlicensed_files.md (blocks the XMB and DSi themes in an APK).
- **(decide)** D13 (new, from Phase 0): the scraper's built-in ScreenScraper developer credentials in an APK.
- **(decide)** D2-D12 in the plan's "Decisions for the user": name and package id, where the code lives, lowest Android version, distribution, whether Shizuku and root are in scope, store mode on internal storage by default, first themes, whether the app installs emulators, test devices, Thimsy Home as the Android-mode home, a card-less library export.

## Linux handhelds

### Thimsy OS on Linux firmware (linux_handheld_plan.md): not started (user request, 2026-11-24; base changed 2026-11-25)
- **Goal:** a Linux build of Thimsy OS for handhelds with no Android 14 base, with the same Nano UI, one card profile that works in Android and Linux devices, an installer that writes bootable cards, and boot time tracked from the first build. **Coverage (owner, 2026-11-25):** the broadest device support, initially ROCKNIX's (16 families, about 83 products, 97 DTBs, AYN, Retroid and AYANEO included); devices that already boot Linux first; the Odin 2 not a focus.
- **Features Linux is missing compared with Android (owner, OA-66 A76):** [`docs/linux/FEATURE-GAPS.md`](docs/linux/FEATURE-GAPS.md) lists each one with its Linux status (in v1, later, not planned, unknown), decision and plan, the two v1 must-haves (the Nano Quick Menu over a game, A75; ES-DE parity with Nano on Android, A78) and the open questions for the owner. Any change that drops or defers an Android feature on Linux adds a row there.
- **Base (decided 2026-11-25; decision 1):** a Thimsy Base in the FlipBase mould, not a ROCKNIX downstream: a Buildroot external tree forked from FlipBase, mainline kernel, BusyBox init with no systemd, no initramfs, an EROFS (or squashfs) root, Nano as the one frontend; one card per device.
- **Device layer (decided 2026-11-25; decision 21): Thimsy Base + importer.** `thimsy-import` reads ROCKNIX at a tag Thimsy chooses and writes kernel patch series (flattened, ROCKNIX's file names kept, each under ROCKNIX's licence with a provenance line; no author recovery for the about 160 bare diffs, owner 2026-11-25), device trees, `config.xml`'s DTB lists, firmware lists, and device facts as `device.json` data written fresh (no quirk script or InputPlumber YAML copied). U-Boot and the boot chain stay Thimsy's (FlipBase's series); ROCKNIX's U-Boot is only consulted. Imperative blocks are hand-ported with hash guards; CI compares against ROCKNIX's release images (`extract-ikconfig`, pre-fragment config, DTBs). Not chosen: hand imports per family; Nano as a ROCKNIX frontend package for the long tail; back to a ROCKNIX downstream; ROCKNIX-built hardware packs; Batocera's board tree (plan §3.1, §3.2).
- **Waves (decision 26, proposed):** 0 the ARC-D and ARC-S; 1 the rest of RK3566 and H700; 2 RK3326 image b, RK3399, RK3576, S922X; 3 the Qualcomm families through OpenABL, SM6450 included (about 32 to 35 Qualcomm products, depending on how variants are counted; the Odin 2 Portal and RP Duo as test units only), **deferred: later, needs bootloader writing**; 4 RK3326 image a, RK3588, not waiting for wave 3. AMD64 as QEMU only. Each product shows a status (built, boots, works, certified) instead of a support claim, fed by hardware-in-the-loop units, a Device check screen and opt-in tester reports (plan §2.4, §8.3, §11).
- **Boot target (decided 2026-11-25; decision 5):** 3 s cold on RK3566, power-on to Nano's first complete home frame (FlipBase's figure on the same SoC). 1.5 s is the owner's stretch goal: measured, not promised; realistic for wake from sleep or for the launcher's start. Other families have guessed targets; Qualcomm states measured totals (plan §9.4).
- **SD-only principle (owner, 2026-11-25):** "Putting Linux on an SD card should always be reversible and non-destructive." Now: the Linux install never writes internal storage; removing the card gives back the untouched device; erasing Android is dropped permanently (no erase guide, no last resort). Later, deferred and not excluded: writing a bootloader to internal storage with a verified backup (ARC-D route (c); OpenABL on the Qualcomm families, so wave 3 waits) (plan §1, §8.6).
- **First device (open question 2 answered; decision 2 reopened):** the owner's RG ARC-D, keeping Android on eMMC and booting Thimsy from card slot 1. Phase 0 reads the eMMC loader read-only, then tries three SD-only routes in order: (d) Anbernic's own eMMC U-Boot boots our kernel from SD directly (cheapest, may not boot a mainline kernel); (a) the stock eMMC loader hands off to our card's mainline U-Boot (JELOS and FlipBase precedent); (b) the vendor U-Boot chainloads it. Pass: boots from slot 1, Android untouched with the card out, deep sleep works, loader time measured. If none passes, the ARC-D waits for bootloader writing and the ARC-S becomes the first device; the RG353P/M/V follow the ARC-D. Recommended beside it: a Linux-only reference unit (RG ARC-S) for the 3 s number and the 1 GB floor (plan §8.6, §11.1).
- **Card contract (`LIBRARY-FORMAT.md`; plan §7; decision 8; OA-46 to OA-55):** the drive mounts at `/storage/<VOLID>` on Linux too; no symlink ever lives on a drive. Every device using a card shares the library, gamelists, collections, media, playlists, the theme, BIOS, emulated system storage, in-game saves and save states. RetroArch's saves stay beside the ROM, one for every core and device, and states where RetroArch keeps them; nothing is redirected, and there are no save-family or per-core folders (OA-53, OA-55). Emulator settings and picks are per device (each device's set in `emulator_config/devices/<id>/`), not shared between platforms or devices; a system with no emulator set on a device is disabled there (OA-55 Q15). On Linux the card is the boot card's exFAT game partition, and a second slot works like Android's card slot (OA-55 Q10). PortMaster is on the card in `Thimsy/PortMaster.img`, for Linux only (OA-55 Q22). Emulator definitions drive all of it (OA-54). Thimsy's own settings stay on the device. `/storage/roms` is gone with ROCKNIX.
- **"Paper Plane" is FlipBase or BaseOS** (owner, 2026-11-25). FlipBase is the boot reference and the template for the base (plan §9).
- Phase 0: spikes, no product code:
  - the ARC-D dual-boot routes, nothing written to the eMMC: read the eMMC loader read-only, then (d), (a) and (b), each with deep sleep and the loader's boot-time cost measured;
  - FlipBase built unmodified (amd64 cross build in Docker), then ported to the ARC on a card: panel, pad, touch, Wi-Fi chip, audio, sleep current with the unit's vendor BL31 (decision 18; rkbin's as the fallback to confirm), boot timeline; no serial console (on-screen U-Boot, USB gadget console, arch-counter timing);
  - the DRM hand-off with RetroArch and PPSSPP on Panfrost; the GPU A/B (Panfrost against libmali on the ARC-D across the v1 emulator set; v1 ships the more stable one, performance second; both switchable until then); the rotation contract on the ARC's portrait panel (Nano, first cuts of the SDL3 KMSDRM and RetroArch `drm_ctx.c` patches, plane against blit, touch); a `thimsy-padd` prototype on the ARC's three input nodes (hiding under libudev-zero, intercept with a held button, an external pad);
  - build Nano outside AOSP (shared with android_launcher_plan.md Phase 0, whose fetch, patch and list are done: only the build to object files with shim headers and FreeType, libpng and tinyxml2 from source is left);
  - mount a Cube-made card at `/storage/<VOLID>` on the spike image and load a save;
  - a Windows raw-write spike (broker, lock, write, verify).
- **Where the work happens (owner, 2026-11-25):** a fork of this repository (the nano fork). The refactor lands there first, then the Linux build; this repository keeps moving and is merged into the fork often; the fork merges back into nano or mainline later (plan §4.3). Builds run on this machine, in a WSL2 distro on the 21.8 TB D: drive, one build at a time (16 GB RAM). Proposed build shape (decision 25): a userland per CPU tier, GPU packs (Mesa Panfrost, Mesa Freedreno), a hardware pack per family; a full rebuild roughly 10 to 20 h *(guess)*, incremental much less. GitHub-hosted runners are an optional later CI path that needs chained jobs (plan §10).
- Phase 1: the `NanoPlatform.h` seam, `compat/` shims, CMake, the config store. Same work as android_launcher_plan.md Phase 1; the Cube image stays byte-identical.
- Phase 2 (wave 0): Thimsy Base and the Linux alpha on the ARC, as a plain `.img.zst` per device. 2a, the base: FlipBase forked and made multi-board in the tier and pack layout, BaseOS-derived files per the owner (most replaced by Thimsy's own parts, the four C files used as-is), RK3566's kernel version chosen from the ROCKNIX tags of the day, a hand import of RK3566 in the importer's layout with FlipBase's series as Thimsy's overlay, the ARC-D and reference-unit boards, `thimsy-session` (mounting, hotplug, power key, sleep, launch hand-off), A/B update, RetroArch and core recipes, `make legal-info`. 2b, Nano: KMS/GBM display with the rotation contract (the SDL3 patch offered upstream through SDL issue 14905, the RetroArch patch), `thimsy-padd` and the ARC pad, config store, fork/exec with the DRM hand-off, Wi-Fi through `wpa_ctrl`, BlueZ with D-Bus on demand, ALSA, `thimsy-fonts`, boot instrumentation.
- Phase 3: card interop v1: `LIBRARY-FORMAT.md`, the drive model, the immutable mount point, links and re-pointing, the per-system core table, emulator definitions per `user_emulators_plan.md` §1a (`schema` 1 with `launch.linux`; the plan's schema 2 draft is superseded), `card.json`, the per-device emulator sets and the card theme (per_device_config_plan.md, below; `systems.linux.json` is retired), and the Android-side changes (no label writes, not overwriting unknown launch tuples, dialog wording).
- Phase 4: installer: the SD-card writer in the reserved `sdcard` crate (pulled forward from multi_device_plan.md Phase 5; decision 7), `pack.json` format 2, the card picker, the ARC-D's dual-boot card layout (no step writes the eMMC), the storage job (below), images with bmap and `legal-info` sources.
- **Storage job (owner requirement, 2026-11-25):** the universal installer writes microSD game cards and USB drives as a first-class job, with the same flow as the firmware install (pick device, pick card or drive with the same safety rules, pick contents, write, verify), for Android and Linux devices. All four parts: (1) format and lay out (exFAT, basic-data type, non-zero serial, the card contract's folders `ES-DE/`, `ROMs/<system>/`, `emulator_config/`, `bios/`); (2) pack-in games, art and gamelists for the chosen package profile; (3) ROMs and BIOS copied from the PC into system folders, BIOS checked by hash; (4) a non-destructive update or repair of an existing card, never a format. Replaces the plan's "Prepare a game card" step (plan §8.4; also a requirement in `universal_installer.md`).
- Open the ARC-D and wire its serial pads (tx/rx/gnd, 1.5 Mbaud, 3.3 V, CP2102N/FT232 adapter): owner, later. Phase 0 starts without it (plan §11.1, open question 13).
- [ ] **ScreenScraper credentials in the Linux build (OA-59), checks for the first build window:** a with-header, without-header, with-header sequence on one commit (CMake's recorded dependency on a removed `NanoScraperDevCreds.gen.h` must not fail the rebuild; if it does, remove the consumer's object or depfile in the hook); that the compiled Nano holds no plaintext credential (`strings` on the binary); a build with `THIMSY_NANO_OVERRIDE_SRCDIR` uses the Linux header, not one left in `nano/` by the Android flow (or document that it uses `nano/`'s); whether a `--publish` build without the credentials file should warn or refuse. For the nano branch's owner: `nano/gen_ss_creds.py` touches `NanoMenuScraper.cpp`, but the only file that includes `NanoScraperDevCreds.h` is `NanoScrapeQueue.cpp`, so an Android rebuild after regenerating can keep a stale object; and the no-credentials default softname is still `gammaos-nano`.
- [ ] **Later (owner, 2026-11-29): several storage drives at once.** For now Thimsy uses one storage drive plus the primary boot drive (internal storage on Android, the boot card on Linux; OA-56, OA-58). Later: several storage drives in use together, their game lists (playlists) and settings merged, with a Settings menu to set each drive's priority (which wins in a clash, which is asked about first). Builds on per_device_config_plan.md's merged view and usb_storage_plan.md.
- [ ] **Device catalog with per-device firmware (owner, 2026-11-29; replaces D24's licence gate):** each device's entry in the catalog (`linux/board/*/devices/*.json`, or a catalog file beside them) names the firmware that device needs (Wi-Fi, Bluetooth, GPU and other blobs, and board files such as Wi-Fi NVRAM and Bluetooth configs), each with its source, version and sha256, so every device gets its best firmware. First pass: `linux-firmware` plus ROCKNIX's fixes for that device, pinned with provenance; adjusted per device after testing. Possible later sources: chip vendors' repositories, Armbian's firmware collection, and reading the device's own stock firmware read-only (Android vendor partitions, a Linux-only device's stock card). The build installs only each device's own list into its card.
  - Info partition sizes (OA-63, `docs/linux/firmware-sizes.md` 1): each family takes the smallest 32 MiB step that holds its largest single device's list (default packs included, measured at linux-firmware 20261124), plus 32 MiB of padding: 64 MiB for H700, RK3326, RK3399, RK3566, RK3576, RK3588, S922X, SDM845, SM4450 and SM6115, 96 MiB for SM8250, SM8550, SM8650 and SM8750. Set in `families.json`; `tools/catalog.py check` holds the rule while a family's `info_fixed` is false; set it to true when the family's first card ships (then growth uses the padding, and a list that no longer fits moves files to packs). RK3566's layout still moves from the 1 MiB FAT12 to 64 MiB before its first card (info 2408 to 2472 MiB, image end 2473 MiB, games at 2474 MiB). Each other family's `genimage.cfg` and `card.conf` take its size when it is imported.
  - **Per-device firmware (OA-62, `docs/linux/DEVICE-CATALOG.md` 4.8):** each card carries only its device's own list (`linux/catalog/components.json`, `linux/catalog/hardware.json`), with the optional `usb-adapters` pack, on by default only where Wi-Fi comes from a USB adapter.
    - Confirm the inferred hardware on real devices (a boot log, `lsusb`, `dmesg`): RG351M and RG351V (RTL8188FU or RTL8821CU on internal USB), RG552 (RTL8188FU), RG Vita Pro (RTL8852BE, and its Bluetooth part), Retro Lite CM5 and RetroLED CM5 (which M.2 card), ARC-S (no radio fitted?), RG28XX (RTL8821CS fitted?), RG35XX 2024 (USB host on its USB-C port). Then set `hardware_source` to `confirmed`; the confirmed ones are read from device trees and need the same check.
    - Trim rtw89 to the firmware formats Thimsy's kernel loads once the kernel is pinned (`rtw89-8852b` keeps `rtw8852b_fw.bin`, `-1` and `-2` now).
    - Test each device's list on the device: Wi-Fi, Bluetooth, GPU, video, audio, DSPs; run `catalog.py lock --modinfo` with the built modules and read its warnings; move or add files in `hardware.json` with the test that showed it.
    - *Done (OA-63, 2026-11-30):* the info sizes: the step that holds the largest device's list with its default packs, plus 32 MiB of padding, set in `families.json` and held by `check` (replaces OA-62's "16 MiB free" note).
    - The installer's tables need the pack id `usb-adapters` (it replaces `usb-wifi`), and its pack choice must refuse a pack that does not fit.
  - *Done (OA-65 items 5 to 7, 2026-11-30):* S922X's `meson/vdec/gxl_mpeg12.bin` and SM8750's `qcom/gen80000_aqe.fw` are Thimsy additions beyond ROCKNIX's pool (`families.json`'s `thimsy_additions`, with the driver source that names each); the RK3588 CM5 boards carry the Intel AX210's files only. Test MPEG-1/2 decoding on an S922X device and the Adreno 830 on an SM8750 device.
  - *Done:* linux-firmware's growth across recent tags was measured (`docs/linux/firmware-growth.md`); OA-62 and OA-63 answered it. Before each family's first card ships, measure its largest list again at the newest tag and check it against the fixed size.
  - Test on each device the built-in drivers that ask for firmware before `S00base` mounts info (for example SM4450's built-in AW88166 amplifier and its `aw88166_acf.bin`, and `regulatory.db` for a built-in cfg80211): build the file into the kernel or make the driver a module where it misses the info FAT.
- [ ] **Replace every asset with copyright implications (owner, 2026-11-29, OA-64 A45; later):** ship the replacements that exist now (ASSETS.md); assets not replaced yet ship as they are until replaced. No licence gate on committed files. *Done for the Linux packaging (step/w20-audit):* `thimsy-data`'s list keeps everything and denies only the originals `ASSETS.md` records a replacement for (`linux/tools/assets_allowlist.py`'s `REPLACED`: Akrobat, Gilroy, the theme's `quake.webp`), and the lint checks it. To do: replace the rest (every REPLACE and ASK row of `ASSETS.md`: the Rodin font, the PS3 and DSi sprites and sounds, the XMB icons and the like), and add each new replacement to `REPLACED` (and `REPLACEMENTS` when it ships under the original's name) with its `ASSETS.md` record.
- [ ] **Board check at boot (owner, 2026-11-28): a bootable card boots only on a perfect device match, for now.** Today `linux/board/rk3566/uboot/boot.cmd` boots the card's default FIT configuration without checking the board, so a card for one RK3566 device placed in another RK3566 device boots with the wrong device tree (wrong regulators or display timings in the worst case). Add a check before `bootm`: U-Boot reads the device's own identity (Rockchip's board id from vendor storage, the model the factory loader reports, or a board ADC/hardware-revision reading, per family; to find in Phase 0) and compares it with the card's device (its `device.json` id, written into the FIT or the boot header); on a mismatch it shows "This card is for <model>" and powers off, never guessing a device tree. Chips of other families never reach this (their boot ROMs reject the card, and a device with internal storage boots its own firmware). Tests in linux/tests for the script; a Phase 0 check on the ARC-D and ARC-S. **Later:** explore sharing one bootable card between devices (one image, the device tree picked by the board check).
- [ ] **Hardware video decoding (OA-64, A59; `docs/linux/video-decode.md`): written 2026-11-30, not built or tested.** RK3566's kernel fragment builds in Hantro (H.264, MPEG-2, VP8) and rkvdec; `thimsy-ffmpeg` (FFmpeg 9.0 with Karlman's v4l2-request series as ROCKNIX carries it) is in every tier; Nano's policy, V4L2 probe, dma-buf import and FFmpeg glue are in `nano/platform/linux/media/` (uncompiled, OA-36).
  - First build window: compile and run `hwdecode_test` and `primeframe_test`; build `thimsy-ffmpeg` (configure accepts every option, the patch applies to 9.0, the `ffmpeg` program's filter list is enough); record the tarball, patch and licence hashes.
  - With the OA-24 media back end: define `NANO_MEDIA_FFMPEG` and link the libraries; follow `HwDecodeFfmpeg.h`'s open sequence; a two-plane (NV12, P010) shader for the copy path.
  - On the ARC-D (dev image), the checks in `video-decode.md`: Hantro probes; `ffmpeg -hwaccel v4l2request` on H.264 snap, 720p, 1080p, MPEG-2 and VP8 files with CPU load against software; 10-bit and 4K H.264 fall back; HEVC and VP9 play in software; NV12 import colours in Panfrost; no stall after many videos; `persist.thimsy.video.hwdec=off` works.
  - Non-root Nano (OA-27): `/dev/video*` and `/dev/media*` in the `video` group.
  - HEVC and VP9 in hardware when the imported kernel has the VDPU346 (Hewitt's series, not merged on 2026-11-30); each other family's decoder in its own kernel fragment at its import.
- [ ] **Explore rotation on Linux and Android (OA-70, later):** portrait panels such as the ARC-D and ARC-S (480x640 mounted sideways), the RG28XX, OGA-class RK3326 devices and the Odroid Go Ultra; whether games and apps should see a landscape screen (the overlay hook reporting landscape, the display plane rotating where free, the hook rotating otherwise), forced rotation and the Screen Orientation and Force Orientation settings on both builds, the console and boot messages, and a portrait test list. Not presented to apps for now.
- [ ] **Explore escaping a game that holds the screen (owner, 2026-11-30; overlay.md question 15, later):** thimsy-session opens the DRM device and hands the game a dup of that file, so the session (root) can drop the game's master from its own copy without the game's help and give the screen to Nano (as logind and libseat do); a CPU-drawn recovery screen ("The game stopped responding": Close Game, Restart) for a hung GPU; and drawing the whole overlay on the CPU (Mesa llvmpipe running Nano's GLES code unchanged, about 30-40 MB, or a separate 2D path) as a fallback or as the default while the game is paused under either overlay. Measure on RK3326 and H700: the Quick Menu's and the button map's frame rate and CPU use, and, for a game run with the gate off only, its frame loss under either overlay. Not in the overlay design for now; v1 keeps OA-17's forced reboot as the last resort.
- Linux v1 release: the Nano Quick Menu and the button map overlay over every running game, DraStic and the other standalones included (OA-66 A75, OA-68). The design is `docs/linux/overlay.md`:
  - `thimsy-stage`, a per-game wlroots compositor; the home stays bare KMS;
  - `nano --overlay` on a layer-shell surface;
  - padd's hotkey layer and router;
  - a `display: kms` fallback for games that cannot run under Wayland, cached per game (per port) only after the `kms` retry has worked and the failure was Wayland-specific;
  - every launch started by `thimsy-session` (the game forked with `uinput` only for ports, OA-45), one cgroup per launch;
  - pre-rotated client buffers or Cluster0 rotation on portrait panels, so the hidden overlay costs no composite;
  - its phases O0 to O5 on the ARC, with Phase 0 checks S0 to S9 (S3a and S3b, the rotated-scanout checks, moved into Phase 0).

  Also in v1: the same ES-DE features as Nano on Android (A78), RetroArch hotkeys (its own menu) and Close Current App, scraper, BIOS manager, File Explorer, setup wizard, update file, PPSSPP and ScummVM recipes, the ARC's HDMI in Docked mode (Nano and games on the TV, panel off; mirroring later), 3 s on the reference unit.

  Also in v1, tackled at the first build: the global shaders (OA-70), including RetroArch slang presets with `#pragma thimsy_target` (OA-74). See the OA-74 item under "Global shaders" above and [`docs/linux/slang-global-shaders.md`](docs/linux/slang-global-shaders.md).
- Phase 5: ~~Nano's Quick Menu through an in-process libretro host and padd's intercept mode; a DRM-lease spike for standalones; button map overlay~~ *(superseded 2026-11-30: the Quick Menu and the button map over a game are v1 by OA-66 A75 and OA-68, designed in `docs/linux/overlay.md`, phases O0 to O5)*. What stays after v1 is `overlay.md`'s O6 and O7:
  - the H700 and RK3326 checks;
  - plane offload of the menu (`wlr_output_layer` or libliftoff, the lease design's spikes S1a to S1c);
  - Xwayland for X11 ports;
  - the lease-while-hidden mode (Nano's menu still shown) for a family that still misses the latency or battery gate;
  - a volume and brightness HUD over a game;
  - game switching over a game.

  An in-process libretro host is no longer planned for the Quick Menu. Phase 6: boot time and the 1.5 s stretch measured. Phase 7, coverage waves 1 to 4: 7a builds `thimsy-import` (generator, hash guards, release-image check, catalog with status levels, Device check, hardware-in-the-loop rig), done when it regenerates the RK3566 hand import and imports H700; 7b runs the waves, about 1 to 2 weeks per family plus testing, and per-device quirk hooks, pad sections and rotation and touch checks (wave 1's H700 needs the H700 kept in device_profiles_plan.md, its §11 question 6). Phase 8: bootloader writing with a verified backup once allowed (ARC-D route (c), wave 3), shared save states for cores that pass the state test *(superseded by OA-55: states are shared and stay where RetroArch stores them; a state another core or build cannot read just fails to load)*, HDMI mirroring, heavy emulators on Qualcomm, media apps, Quick Resume, dual-screen layouts.
- Effort: about 22 to 36 person-weeks to the alpha and 38 to 62 to v1 on RK3566 *(guess)*; the importer 4 to 8 *(guess)*; the 14 further families 20 to 40 *(guess)* plus per-device work; **the whole program about 60 to 100+ person-weeks** *(guess)* (plan §12).
- Shares work with: android_launcher_plan.md (seam, library format), multi_device_plan.md (descriptors, SdCard backend, package format 2), device_profiles_plan.md (resolver, Small and Medium), user_emulators_plan.md (definitions), usb_storage_plan.md (drive model), controller_layout_plan.md Phase 1 (`face_layout`). Plan §4.5 names an owner for each piece.
- **Owner answers, 2026-11-25 (second batch; plan §17.5):** question 11, save states load across same-commit 64-bit cores, "yes, but we need to test it" (per core: save on the Cube, load on the ARC and back; shared later, after v1) *(superseded by OA-55: states are shared and stay where RetroArch stores them; a state another core or build cannot read just fails to load)*; 12, test both GPU drivers, ship the most stable first; 13, serial later (to-do above); 14, Docked HDMI in v1, mirror later; 20 and 21, Phase 0 items with a pass rule; 22, "I don't care who wrote it. Use the ROCKNIX license." (no author recovery; a provenance line per patch); 23, the recommended recipe approach (our own recipes, ROCKNIX's `package.mk` ported into `gpl/`, cores built from the commits of `retroarch-cores.lock`), not objected to; 24, "use the FlipBase TF-A" (decision 18 for RK3566); 26, don't weigh the BaseOS licence (most files replaced anyway; the four C files used as-is). Questions 7 and 17 are moot (no erase). Question 10 is still being researched.
- **(decide)** The plan's §14 decisions. Decided: 1 (base; amended by 21: ROCKNIX's hardware layer is a tracked upstream, its runtime unused), 3 (the Android build stays, maintained separately; the ARC-D will offer both), 5 (boot target), 18 for RK3566 (the unit's own vendor BL31 with FlipBase's pm-config patch, never redistributed; rkbin's as the fallback; other families as proposed) and 21 (device layer: Thimsy Base + importer). Reopened, each with a recommendation: 2 (first device: ARC-D dual boot by an SD-only route plus an ARC-S; erasing Android out by the SD-only principle), 4 (display stack: KMS/GBM hand-off first, no compositor; amendment proposed: the rotation contract confirmed for the Mali families only, a per-family display setting on Qualcomm, a per-game kiosk fallback), 6 (an MIT build tree with a `gpl/` area), 9 (real ES-DE: not in v1), 11 (GPU: Panfrost, GLES, no Vulkan; extension proposed: Mesa only on every family; amended by the owner: v1 ships the more stable driver from the Phase 0 A/B, both switchable until then), 12 (package profiles), 13 (image distribution; reopened again, proposed: the installer assembles each card from verified parts, which would supersede the earlier complete-images recommendation), 14 (H700 panel: variant images), 16 (public alpha: credit for imported patches, each with a provenance line), 17 (one clause moot). New: 19 (fork FlipBase at a pinned commit), 20 (card identity on the Cube), 22 (kernel per family: ROCKNIX's version at a Thimsy-chosen tag, skipping tags freely; about 6 version changes a month across families; RK3566's version chosen at Phase 2a), 23 (input: `thimsy-padd` everywhere, InputPlumber never in the image), 24 (firmware: ship only known-licence `linux-firmware`, fetch the rest from the user's device), 25 (image structure: tiers, GPU packs, hardware packs), 26 (coverage waves, wave 3 deferred until bootloader writing is allowed, and per-product status). Still open: 7 (the order of the plans), 8, 10, 15. New open questions 28 to 35 include ROCKNIX's tag cadence (33), stable updates on its .0 kernels (34) and Vulkan rotation on Qualcomm (35).

### Non-root Nano on Linux and Android (nonroot_nano_plan.md): not started (follows OA-14, 2026-11-26)
- **Goal:** Nano runs below root on both builds, with privileged work behind the platform layer (OA-4): `thimsy-session` on Linux; init services, NanoNetBridge and a small root helper on Android.
- **Today:** Nano is root on both.
  - Linux: every capability except `CAP_MKNOD`, inside NanoJail (OA-14 accepted the partial eMMC guard).
  - Android: root in the reused `bootanim` domain with 11 capabilities, on a build that is permissive device-wide.
  - Every handheld distro checked runs its frontend as root too. ArkOS's `ark` user has `NOPASSWD: ALL` sudo.
- **Linux (recommended: before the alpha; about 10 to 16 days, guess):** almost no shared code changes.
  - A `nano` user, with device-node groups set by the session (there is no udev).
  - A group-owned config store and padd socket.
  - exFAT and vfat mounted with `uid=`/`gid=`.
  - A one-time chown of `/storage`.
  - Session verbs `wifi:`, `bt:` and `perf:`.
  - RLIMIT_RTPRIO, RLIMIT_NICE and RLIMIT_MEMLOCK in place of capabilities, then `setresuid` and `no_new_privs`.
  - The session checks that the game pid Nano names is its own.
  - A non-root mode in the headless E2E.
- **Android (recommended: groundwork now, switch later; about 31 to 51 days, guess):**
  - A1: remove `nsenter` and drop `SYS_ADMIN`, `SYS_PTRACE` and `SYS_CHROOT` at the next Android-surface batch.
  - Fold the seam moves (Wi-Fi and Bluetooth to NanoNetBridge, `Power`, `AppControl`, `AppFiles`) into the OA-4 migration.
  - Then a `thimsy-nanod` helper and a switch to uid `system` with `SYS_NICE` and `BLOCK_SUSPEND`.
- **Decided (2026-11-26, DECISIONS.md OA-27 to OA-31):** user `nano` (1000) before the Linux alpha; games run as `nano`; idmapped mounts for PC-made ext4 drives, else ask; the session runs the Wi-Fi and Bluetooth scripts; Android moves to uid `system` with `thimsy-nanod` and towards SELinux enforcing (Nano's domains first, device-wide later); one interim release may keep `DAC_OVERRIDE`.

### Per-device emulator config and the theme on the card, Linux and Android (per_device_config_plan.md): design answered, code not started (OA-46 to OA-54, 2026-11-27; OA-55, 2026-11-28; OA-56 and OA-60, 2026-11-29)
- **Goal (owner's rethink of config portability):**
  - Emulator settings (RetroArch, PPSSPP, ScummVM and the rest of `emulator_config/`) and emulator picks are per device. One card holds several devices' sets side by side in `emulator_config/devices/<id>/` (OA-46).
  - When Thimsy is set up for external storage (Android `emu_sd`; Linux a card in slot 2, the boot card being always in use, OA-58), attaching a new storage device asks "Use the files on this storage device?" (OA-56, replacing OA-46's switch and mirror and OA-25's remembered choice); the storage device last used is remembered, so a reboot does not ask again and the same card put back is used at once (OA-64 A2, replacing OA-56's "once per attachment"). No prompt for the Linux boot card, the device's primary storage, which is always in use (OA-58; plan §4.1, §9 question 31). Yes uses the card's set and files, shown with the device's own (game lists merged, the card winning a setting); No ignores them. One storage device at a time: a new one that holds settings is asked about even while one is in use, and "Yes" switches, after the live files' changes went into the card in use, which is still attached; a switch during a game is not deferred (OA-64 A4); several at start are listed, one or none picked (OA-60 Q33); clones of a card are that card, the first attached or the lower slot used (OA-64 A54). A device not set up for external storage gets no prompt and uses only a card's games, ignoring its sets and theme; ES-DE's store mode works as today there (OA-60 Q32; store mode decided by the coordinator, for owner audit).
  - The device's own set and media are never changed by a card. Changes made while a card is in use go to the card only, except changes to a game or system only on the device, which stay on the device (OA-60 Q30). A change a card cannot take (pulled during a game, read-only, a failed write) is lost at once: no waiting folder, no Discard action, nothing held in the live files and no retry (OA-60 Q34, OA-64 A3); a run cut short gets no special handling (OA-64 A2 drops the take-back at the next start). Nothing copies a folder the user chose inside an emulator; files reach the card only through the menus (OA-64 A9). "Yes" on a card with no set for this device copies the local set there first.
  - Thimsy's own settings stay on the device (OA-47), except the theme: the theme switches (XMB, ES-DE, Minima and the like) and each theme's settings are on the card in `Thimsy/theme.json`, shared by every device, card first, the local value with no card (OA-51).
  - Playlists, media, gamelists and collections are on the card only, with no mirror (OA-48, OA-49), shown with the device's own while the card is in use (OA-56). Migrated playlists go to the card (OA-64 A29). PortMaster is on the card in `Thimsy/PortMaster.img`, for Linux only (OA-55 Q22, replacing OA-50).
  - Emulated system storage (Vita3K's `ux0`, Eden's NAND, Dolphin's Wii NAND and the like) is shared on the card, with no device mirror; the emulator's settings stay per device (OA-52). With no card in use the device's own copy is used, and the two are never merged (OA-56, replacing OA-55 Q20's fallback and merge-back).
  - In-game saves, save states and BIOS are shared on the card, with no mirror. RetroArch's saves stay beside the ROM, one for every core and device, and states where RetroArch keeps them; Thimsy redirects neither (OA-53, OA-55, plan §2.7).
  - A system with no emulator set on a device is disabled on that device until the user picks one (OA-55 Q15). The device's systems and the card's are merged at run time only, writing neither list: one entry per platform (the card's name and icon, this device's emulator, the games from both once), a number added in the view to a different system with the same name; Move ES-DE to microSD and Move Emulator Files copy the internal files as always (OA-60).
  - Everything an emulator integration needs comes from editable emulator definition files, the shipped emulators included; no per-emulator cases in code (OA-54, plan §2.8, `user_emulators_plan.md` §1a).
- **Today:** every Android device using a card shares one emulator set (`NanoEmuSync`, the emulator folders on the card), and picks travel in the card's ES-DE labels and `emulators.json`. The theme is local properties only.
- **Design (plan §1 to §6, revised to OA-55):** a set id of the platform and the unit's raw chip serial (`linux-9c1d0e7a42b35f86`), so a dual-boot ARC-D keeps two sets on one card; `device.json` written last; `picks.json` per entry; the set in use (the card set while its card is in use, else the local set) with no three-way sync and no clash copies (OA-56); RetroArch's live config on Android on device storage (an AOSP change to `NanoRetroArchConfig.java`), the other Android emulators' card-folder settings written from the launching device's set, with no slot markers; ES-DE labels read once at migration and never written; `theme.json` with 31 keys and the wallpaper paths, four keys mirrored into `es_settings.xml` both ways; the aspect ratio local; on Linux the boot card's exFAT partition is the card, with slot 2 working like Android's card slot; a Linux boot card may also be an Android device's emulator-files card (OA-56). The card contract is in `LIBRARY-FORMAT.md` 4.24 to 4.26.
- [ ] Phase 0: the docs, the three schemas and fixtures, `prefs.json`'s `card` field. LO, 2-3 days *(guess)*. Done on step/w9-config (merged into `linux`) and revised for OA-55 on step/w10-oa55, not yet merged: `per_device_config_plan.md`, `user_emulators_plan.md` §1a, `LIBRARY-FORMAT.md`, the `emu-set` schema (raw-serial ids), the card fixtures and `test_card_contract.py` (saves beside the ROM), `docs/linux/research/portmaster.md` §5, the superseded notes in `linux_handheld_plan.md` and `docs/linux/INTEROP-AUDIT.md`, this entry. Revised for OA-56 on step/w12-attach, not yet merged: `per_device_config_plan.md` (§4 rewritten), `LIBRARY-FORMAT.md`, the `emu-set` and `picks` schema descriptions, `test_card_contract.py` (no `conflicts/` or `fallback/`), `user_emulators_plan.md`, `usb_storage_plan.md` §2 to §5, `network_storage_plan.md`'s notes, this entry. Still open: `docs/linux/IMPLEMENTATION.md`'s new interfaces. `prefs.json`'s four wallpaper rows get their `card` value with the code that uses them (phase 4); the `emu_card_sets` row is not added (OA-56 drops the switch).
- [ ] Phase 0b: emulator definitions: `user_emulators_plan.md` §1a's fields in `NanoEmuDefs` and `linux/schema/emulator-def.schema.json`, the shipped definitions carrying today's tables (`NanoEmuSync`'s `items()`, `raDirKeys`, the link lists, RetroArch's argv), and the no-emulator-cases lint. AS + LO, 4-6 days *(guess)*. Needs `user_emulators_plan.md` phase 1's loader, or is its first part.
- [ ] Phase 1: device identity: `nanoplat::DeviceIdentity` on firmware, Linux and host, `NanoDeviceId` (the raw serial with the folder-name rule, the refusal list, random and collision ids), thimsy-session publishing `/run/thimsy/unit-serial`. AS + LO, 2-3 days *(guess)*.
- [ ] Phase 2: per-device picks: rework wave 8's shared-pick code (OA-38, `step/w8-emu`, on `linux-next`); local picks only (`picks.json` on the card is phase 3, OA-56); systems adoption keeps the device's launch fields; systems merged at run time only, in the view, writing neither the device's list nor the card's, one entry per platform and a numbered name for a clash (OA-60); labels never written; a system with no emulator set on this device disabled there (OA-55 Q15). AS, 1-1.5 weeks *(guess)*. **`step/w8-emu`'s shared-pick code on `linux-next` must be reworked before `linux-next` merges into `linux`** (OA-46): kept are `nanoplat::Emulators`, the seeded image defaults and the fallback chain; reverted are Linux writing labels and `emulators.json`, an unrunnable label kept as a pick, and the store-mode heal skip (plan §7). Added by OA-55: only a system enabled on this device launches, and `systems.json`'s launch fields are never read for a launch (plan §5.7). Its `LIBRARY-FORMAT.md` rewrite (f933326, 350fcb8, f303d13) gives way to step/w9-config's and step/w10-oa55's at the merge. **To change on `linux-next` for OA-60:** `step/w12-picks` left device-only systems out of Move ES-DE to microSD only because the move's first save went through the card-list writers (`esdeSystemsJson` in `NanoMenuXmb.cpp`, `esdeStoreWriteCustomSystems` in `NanoEsdeStore.cpp`), whose `nanosys::cardSystems` filter skips `deviceOnly`. So at the move, clear `deviceOnly` on the device's systems (or write them into the moved store) so the move carries them as before W12, and keep `cardSystems` for the saves made while a card is in use: a plain revert of `cardSystems` would let those saves write device-only systems into the card's list, against OA-60's "the merge never writes the device's list or the card's". Its clash handling (a device-only system with the card's id kept as `psx_2`) gives way to OA-60's view: one entry when the two are the same platform, and a number added to the shown name, never to the stored one, for a different system with the same name. *Done on `linux-next` by W14-code (2be46b6: `systemsToMovedCard`, called from `sdMoveFinish`, clears `deviceOnly` for a card with no systems list; 8f6def0: the view; merged at 3483669; uncompiled, OA-36).*
- [ ] Phase 3: emulator sets: `NanoEmuSets`, `NanoEmuSync` generalised, `DeviceStore` and `EmulatorFiles` (moves), the card-folder settings files, parked sets for single-card Linux, the attach prompt with the remembered storage device (`nano/NanoStorageUse.h`, written on step/w20-audit-next for OA-64 A2 and A54, uncompiled; phase 3 calls it), the list of storage devices at start and the switch to a new one that holds settings (plan §4, OA-60 Q33), the set in use and the loss of a change a card cannot take with its one notice (plan §5.1, OA-60 Q34), per-device picks on the card (`picks.json`), the copy action and the Settings rows, the before and after steps, the pointing methods and the device's own shared storage (plan §2.7), Android's migration and its one question. AS + LO, 2.5-3.5 weeks *(guess)*.
- [ ] Phase 3b: RetroArch's live config on Android on device storage (OA-55 Q9): `raLaunchConfig`, `retroarchConfigFile()`, the migration copy, Quick Resume's preview folders; `NanoRetroArchConfig.java` at the next AOSP build. AS + AOSP, 3-5 days *(guess)*.
- [ ] Phase 4: the theme on the card: `NanoThemeCard`, the call sites in `NanoMenuEsdeMenu.cpp` and `NanoMenuPS3Menu.cpp`, the ES-DE mirror both ways, the wallpaper paths, theme downloads to the card (G14). AS, 1-1.5 weeks *(guess)*.
- [ ] Phase 5: playlists on the card (OA-48), `nano_music.json` as the scan cache, the migration writing them to the card (OA-64 A29). AS, 3-5 days *(guess)*.
- [ ] Phase 6: Linux's cards: slot 2 as the storage device, its library merged with the boot card's, Move Emulator Files to slot 2 carrying this device's set from the boot card, and the boot card's set then used as the device's own whenever slot 2 is not in use (plan §4.8), PortMaster's image in thimsy-session (plan §2.5). LO, 3-4 days *(guess)*.
- [ ] Phase 7: host scenarios (two devices on one card image, single-card Linux moved between units, two units with one serial, a card from a shipped build, a Linux boot card in an Android device, slot 2 pulled with the boot card's own storage used and nothing merged, single-card Linux then slot 2 set up with the boot card's up-to-date set carried to slot 2 and used with slot 2 out or after "No", never the first-boot ext4 set, the remembered card used at once after a reboot and when put back (OA-64 A2), a second drive that holds settings attached while one is in use, a card pulled during a game losing that run's changes, a power cut with the card attached and no special step (OA-64 A2), two clones in at once (OA-64 A54), a game only on the device keeping its edits on the device, one systems entry per platform), the card contract checks, the ARC-D round trip at the next build window. AS + LO, 4-5 days *(guess)*.
- About 8.5 to 12.5 person-weeks in all *(guess)*, down from 9.5 to 13: OA-55 drops the save and state machinery and the RetroArch slot, and adds phases 3b and 6. Phases 0, 0b and 1 can start at once; 3 needs 0b and 1; 3b needs 3, and its framework half waits for an AOSP build; 4 needs 1 and does not need 2 or 3; 6 needs 3. Phase 2 lands on `linux-next` before it merges into `linux` (OA-46). Every AS step is an `android-surface:` commit, cherry-picked after the AOSP build; nothing is compiled until the next build window (OA-36).
- **Answered (owner, 2026-11-28, `docs/linux/DECISIONS.md` OA-55):** all 29 of the plan's §9 questions, and the plan follows them. Awaiting the owner's audit: the coordinator's choices under OA-55 (the cross-platform rule of the copy action, Q7; PortMaster in an ext4 image with a plain folder as the fallback, Q22; the files a folder the user chose inside an emulator holds copied to the card before pointing (*replaced by OA-64 A9:* no copy); Quick Resume's preview using RetroArch's folders; migration copying RetroArch's `autoconfig/` to the internal root; a trailing `.` in a serial written as `_`; interop Q12's compatibility floor kept for `names.json`, `index.json` and the labels, `LIBRARY-FORMAT.md` 1.4 (*dropped by OA-64 A30*)), and under OA-56 ("Yes" on a card with no set copies the local set first; a system only on the device never written to the card's list; RetroArch's migration copying settings files only, its large folders left where they are; picks on the card in phase 3; Linux's set carried from the boot card to slot 2 and the boot card's set then the device's own, plan §4.8; the three copies between the card's and the device's sides that plan §2.7 names). Moot under OA-56: the fallback's contents, its card id and merge-back, and shared-storage clash copies.
- **Answered (owner, 2026-11-29, OA-60):** the plan's §9 questions 30 and 32 to 34 (question 31 by OA-58) and the systems rules; the plan, `LIBRARY-FORMAT.md` and `usb_storage_plan.md` follow them (step/w14-oa60). Awaiting the owner's audit, the coordinator's choices under OA-60: a play-journal line keyed to a card keeps today's 30-day expiry; a storage device with no settings on it is not asked about while another is in use; when the one in use leaves, Nano asks about another still attached; changes kept in the live files while a card in use cannot be written or is inside the grace, taken in if it takes writes again or returns before it leaves; a switch to another card waits while an emulator runs, after the old card has taken the live files' changes; ES-DE's store mode working as today on a device not set up for external storage. *Audited by OA-64 (2026-11-30):* the 30-day expiry, the drive with no settings, the ask when the one in use leaves and store mode are kept; the keeping in the live files is dropped (A3), and so is the switch's wait (A4).
- **Answered (owner, 2026-11-30, OA-64):** the audit of groups 1 to 5 (`docs/linux/OWNER-AUDIT.md`). The plan, `LIBRARY-FORMAT.md`, `usb_storage_plan.md` and `mtp_plan.md` follow it (step/w20-audit): the storage device last used is remembered (A2); no hold or retry for a change a card cannot take, no switch wait, no held-switch notice or play-journal flush (A3, A4, A12); no copy of a folder the user chose (A9); migrated playlists to the card (A29); no compatibility floor (A30); clones one card (A54). Code: `nano/NanoStorageUse.h` and its test, and thimsy-session's clone rule, on step/w20-audit-next (uncompiled). Awaiting the owner's audit, the coordinator's choices under OA-64: "No" not remembered; with the remembered device in at start the others not asked about; of two clones the first attached, or at start the lower slot; a device not set up for external storage writing its migrated playlists to its own folder. Under OA-60 for MTP (mtp_plan.md): the sixteen slots' split (four SD, eleven USB); the session keeping the switch value in `/run` and adopting a live connection after a restart.

- [ ] **(design, owner request 2026-11-28)** Custom emulators across devices: how a user emulator's definition (OA-54), its per-device settings and its shared storage on the card are handled on a device that does not have that emulator installed at all. To settle: whether that device keeps the definition and its set untouched on the card and in its local set, how Nano shows the emulator there (hidden, or listed as not installed with the systems it would run), what happens to games whose pick on another device is that emulator (this device's own pick or default applies), whether the other devices' sets and the shared storage are ever cleaned up, and what happens if the emulator is installed later (the definition and any set are picked up, after the import screen accepts them). Goes into per_device_config_plan.md and user_emulators_plan.md.

### Portable settings on the card, Linux and Android (portable_settings_plan.md): superseded in part (OA-47, 2026-11-27)
- **Dropped:** the card file. OA-47 makes Thimsy's own settings local only: no `Thimsy/settings.ini`, the device's settings store is the only copy, and Nano does not write ES-DE's `ThemeSet` for portability. OA-32's answers and the plan's §8 questions are closed.
- **Except the theme:** the theme switches and each theme's settings go on the card in `Thimsy/theme.json` (OA-51), done under per_device_config_plan.md's phase 4 (above), not this plan.
- **Still applies:** phase 0's inventory, `tools/nano-tree/prefs.json` with `prefs.py` and `test_prefs.py` (done, and it stays as the inventory); the device store (Android properties, Linux `ConfigStore`); OA-35's seeding of theme defaults; the `Prefs` facade in front of wave 6's `Settings` (plan §6 and phases 2, 3 and 5, OA-4 migration step 8), now with no card layer except the theme's.
- **No longer planned:** the INI dialect and file, the card merge, migration to the card, and phases 1, 4, 7, 8 and 9.

### USB file transfer (MTP) on Linux, the handheld as the MTP device (mtp_plan.md): planned, not started (owner request, 2026-11-29; OA-57; owner's answers OA-60)
- **Goal:** the Linux build supports MTP as the Android build does: a PC plugged into the handheld sees every storage device attached to it, SD cards and USB drives alike, never the system partitions, and copies ROMs, saves and media both ways (OA-60 Q4). On by default, with an on/off switch in Settings, as on Android (OA-60 Q2). Linux v1 (OA-60 Q1). Replaces `linux_handheld_plan.md`'s "USB file transfer (MTP): Later".
- **Design (mtp_plan.md):** uMTP-Responder 1.8.1 from Buildroot's own `umtprd` package (GPL-3.0+, a separate program, so the MIT tree is unaffected); a configfs gadget with FunctionFS on the ARC's peripheral-only USB 2.0 port (`fcc00000.usb`; no Type-C controller, no role to switch); `thimsy-session` (root) owns the gadget and the responder, binding only when the PHY reports a computer (SDP or CDP), never touching debugfs; the responder runs as `nano` in Nano's namespace; Nano asks through a new `nanoplat::UsbTransfer` and Android's MTP code moves to `platform/firmware`; the "File Transfer (MTP)" row becomes an on/off switch on both builds, on by default (`persist.gammaos.nano.usb_transfer`, name proposed): Nano sends `usb:transfer:on|off` at start, on change and when the session's state reads `waiting`, idempotent, so a Nano or session restart never cuts a connection (the session keeps the value in `/run` and adopts a live connection), and with it off the session never binds the gadget and ends a connection as an unplug (Android: `setUsbMode` writes the new key, never the retired `usb_mode`, and `usbModeProp()` reads it, unset as on); offered: every attached storage, never the data or system partitions; sixteen fixed storage slots, all uMTP allows, "Game card", "SD card" to "SD card 4" and "USB drive 1" to "USB drive 11" (the split for owner audit), a drive taking the lowest free slot of its kind, bind-mounted at `/run/thimsy/mtp/<slot>` and `notmounted` when empty, filled and emptied with uMTP's `mount:` and `unmount:` messages, which tell the PC (its `addstorage` and `rmstorage` don't, so they are not used); one fresh `umtprd` per USB connection: on plug-in the session renders the config from the slots, starts `umtprd` and binds once FunctionFS accepts it, and on unplug it unbinds and stops it, because uMTP writes slot events with a blocking write while holding the lock OpenSession needs, so a responder kept across an unplug could hang the next connection; `mount:` and `unmount:` are sent only while the UDC is configured, and a change while unplugged goes into the next connection's config. The W6 guard (masked `/sys/class/typec`, `Cap::TypecRole` false on Linux) stays.
- [ ] M0: Phase 0 checks by hand on the ARC-D and ARC-S (which socket, the UDC name, extcon cables, binding without the RK3566 ep0 failure, the host matrix, a 5 GiB file, throughput, a card pulled mid-copy, eject during a long copy, a `mount:` just after SET_CONFIGURATION, a host that reads interrupt-IN only after OpenSession, the session's queue reaching `umtprd` in Nano's namespace, a USB drive on the host port with a PC on the device port). 1-2 days *(guess)*, on a booting ARC.
- [ ] M1: ten `[RK3566]` lines in `kernel-critical.conf` (held on the ROCKNIX tag Phase 2a imports, Q30), the kernel fragment, `BR2_PACKAGE_UMTPRD=y` in `hw-rk3566.fragment`. 0.5 day *(guess)*; can go into Phase 2a now.
- [ ] M2: `device.json`'s `usb.gadget` block and schema. 0.5 day *(guess)*.
- [ ] M3: `nanoplat::UsbTransfer` on firmware (android-surface), Linux and host; `Cap::Mtp` from the session; the "File Transfer (MTP)" on/off switch and its setting on both builds (OA-60 Q2; on Android check whether a PC sees MTP before Nano's first tick after boot with the switch off). 3.5-5.5 days *(guess)*. **Must merge before anything binds a gadget on an image that runs Nano**, M4 and the dev ACM console alike: the shared `usbModeTick` reads every UDC's state and fires refused `gammaos-net usb` commands once any gadget is configured.
- [ ] M4: the session's `UsbGadget` core and I/O, the `usb:` requests (`usb:transfer:on|off` included) and `sys.thimsy.usb.*` keys (`waiting`, `off`), a fresh `umtprd` per connection, the sixteen slots with USB drives in theirs (OA-60 Q4), the kept switch value and a live connection adopted after a session restart, storages on mount, removal and eject (messages only while the UDC is configured, and `mount:` sent again when an eject fails busy), the sleep step. 5.5-8 days *(guess)*.
- [ ] M5 and M6: tests (core, `--fake-hw` E2E, host scenarios, the no-debugfs lint, on-device matrix) and docs. 2.5-4 days *(guess)*.
- About 14 to 21 days in all *(guess)*. **Answered (OA-60, mtp_plan.md §6):** Linux v1, on by default (Q1); `1d6b:0100` until a pid.codes id before v1 (Q3); the fixed slot names on the PC (Q5); the responder as `nano` (Q6); idle sleep held off while connected, power-key sleep allowed (Q7). Changed by the owner: an on/off switch in Settings, on by default (Q2), and every attached storage offered, USB drives included (Q4). These answer the plan's old text: Android had no off switch and Linux offered no USB drives.
- [ ] Android: check on the Cube whether `MtpService` lists a USB drive (OA-60 Q4 takes it that Android offers every attached storage); if it does not, offering it is an Android change to plan.

## Scraping

### ScummVM scraping (scummvm_scraping_plan.md): listing done, scraping phases open
- Phase 0: measure which `romnom` spelling ScreenScraper accepts, `jeuRecherche` on systems 123 and 135, folder queries.
- Phase 2: a second-spelling fallback; the ini description as the search title; cached ScreenScraper ids; a 30-day not-found back-off.
- Phase 3: a bundled `games.tsv`; TheGamesDB by title; the original-platform fallback (DOS, Amiga, Windows); Beneath a Steel Sky's pack-in media.
- Phase 4 (optional): detection fingerprints.
- **(decide)** §4 Q1-7 and R.8 Q8-10; some may be moot now that the listing comes from the ini.

## Small items from this session

- **Game list folders:** removing a default ROMs folder (e.g. ROMs/snes) removes it on every drive at once. **(decide)** Remove only the chosen location instead?
- **Dual-screen text diagnostics:** test 36 logs the panel's text drawing state every 10 s. Remove it once the block letters are confirmed fixed.
- **Mixed-up translations noticed in review:**
  - ru "Remove" and ja "Remove" read as "delete";
  - de "Open" is "Offen" where "Öffnen" is meant in places.
