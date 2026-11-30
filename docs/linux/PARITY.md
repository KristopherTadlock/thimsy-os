# Android and Linux parity

> **Rule (OA-72, owner, 2026-11-30: "update android too. Linux and android should have the same behavior for nearly all features").** When a behaviour is decided for Linux, Android follows it, and the other way round, unless a platform truly cannot do it. A commit that decides or changes a behaviour on one build updates its row here in the same commit: the other build's status, the change it needs, and a `TODO.md` item when that change is not done. An exception (one build keeps a different behaviour because it cannot do the other's) is recorded in [`FEATURE-GAPS.md`](FEATURE-GAPS.md), as OA-72 says (a Linux gap in its areas 1 to 9, a Linux-only feature in its area 10), and listed in section 3 here. The logic of a shared behaviour lives once, in shared Nano code, with each platform behind `nanoplat` (OA-4, OA-73).

Compiled 2026-11-30 on `step/w28-android-pause` (`e31f97f`), read only, from `DECISIONS.md` OA-33 to OA-73, `FEATURE-GAPS.md`, `overlay.md` (this branch), `controls.md` (`step/w24-controls`, `cec5383`), `global-shaders.md` (`step/w26-shaders`, `b15a2b1`), `mtp_plan.md`, `per_device_config_plan.md`'s entry in `TODO.md`, and the Nano code on this branch and on `linux-next` (`aa0ba17`). Nothing here has been built or run (OA-36): "written" means written and uncompiled.

**What this file covers.** Section 1 takes every behaviour decided for Linux in OA-33 to OA-72 and its design documents, and says whether Android has it. Section 2 is the reverse direction, Android's behaviours that Linux does not have yet; `FEATURE-GAPS.md` already lists those one by one, so section 2 only summarises it and names the rows this sweep was asked about. Section 3 lists the exceptions, section 4 the parity questions still open, section 5 stale text found on the way.

**Status values.**

- **Matches:** Android already behaves this way (often Android is where the behaviour came from).
- **Written:** the change is written in shared or firmware Nano code in this fork, uncompiled. It reaches Android when the `android-surface:` commits are cherry-picked to `nano-144` after the AOSP job and built at the next build window.
- **Android change:** Android does not have it, and nothing is written yet. The last column names the work and the `TODO.md` item.
- **Linux change:** Android is the reference and Linux does not have it yet; the `FEATURE-GAPS.md` row is named.
- **Exception:** one build keeps a different behaviour because it cannot do the other's (section 3).
- **Open:** waits on an owner question (section 4). The row says what each answer would mean for Android.

## Summary

- **Done for Android in code:** the game pauses under the Quick Menu and the button map (OA-69 Q4, OA-71, OA-72), with one shared hold (`nano/NanoOverlayPause.h`) and `nanoplat::GamePause` on both builds; compile and device checks wait for the build window.
- **Written in shared code on `linux-next` and reaching Android at the cherry-pick:** the remembered attach prompt's decision logic and the clone rule (`nano/NanoStorageUse.h`, not called until phase 3), systems merged in the view, systems without an emulator disabled, ES-DE labels never written, the missing-theme fallback, comic manuals.
- **Android changes not started,** each with a `TODO.md` item: ABXY Swap on every pad with Controller Enable off, held buttons released and rumble stopped at the overlay raise, card names by serial and `card.json` aliases, two clones attached at once, the silent card follow replaced by the prompt, scraper preferences local, the MTP on/off switch, the shader disclaimer text, a status for every custom shader engine. Also the large shared storage work already in `TODO.md` (per_device_config_plan.md phases 0b to 5), which changes Android as much as Linux.
- **Open questions that decide an Android change:** RetroArch's command port on Android (keeps a pause the player made), rumble at the raise, player numbering and Merge Controllers, the cropped shaders' size, the menu shaded or not under a global shader, SSH on Android.

---

## 1. Decided for Linux: does Android have it?

### 1.1 The overlay over a running game

| Id | Behaviour (decision) | Linux | Android today | Status | Change needed, and where | TODO.md |
|---|---|---|---|---|---|---|
| PA-1 | The game pauses while the Quick Menu is over it, by default (OA-69 Q4, OA-72) | The shared hold and the stage's `pause`/`resume` verbs are written (`nano/platform/linux/GamePause.cpp`); the stage and the hook's gate are not (`overlay.md` 2A.5, phase O5) | Written 2026-11-30 (W28-android-pause): `nano/NanoOverlayPause.h`, `nano/platform/firmware/GamePause.cpp` (`lifecycle` through ShaderControl's `NanoPauseActivity`, `retroarch_cmd`, opt-in `sigstop`, `none`, per hotkey profile) | **Written** | Compile and run the tests, then the Cube checks | Controllers > Button map overlay: "The overlay pause, at the next build window" |
| PA-2 | The button map pauses the game too, alone or opened from the Quick Menu (OA-71) | As PA-1 (`overlay.md` 9.2) | Written, as PA-1 (`bmap::kPausesGame` true) | **Written** | As PA-1 | As PA-1 |
| PA-3 | One pause per raise, so the map opened from the Quick Menu keeps it; Close Game abandons the pause without resuming first; the setting `persist.gammaos.nano.overlay.pause` (default on) is the same key on both builds | Shared hold (`overlay.md` 2A.7) | The same shared hold | **Written** | None beyond PA-1 | As PA-1 |
| PA-4 | The game pauses under Applications over a game (summon 2) too | The shared hold pauses for every raise over a game | The same | **Written**, **Open** (`overlay.md` Q17 asks the owner to confirm) | If the owner says no, `raiseHolds` in the shared header changes for both builds | none |
| PA-5 | A pause the player made in RetroArch survives the menu's close | Kept: the stage reads `GET_STATUS` and toggles back only what it paused (`overlay.md` section 6) | Lost: RetroArch's command port is off as Thimsy ships it (`network_cmd_enable` listens on every interface, HOTKEYS.md), so RetroArch is paused through `lifecycle`, and regaining focus clears its own pause | **Open** (`overlay.md` Q17, recommended: the port on behind a loopback-only rule) | With a yes: turn RetroArch's network commands on in the `retroarch.cfg` Thimsy provisions, with a firewall rule that keeps UDP 55355 to loopback, and a device check that nothing off the device reaches it; `retroarch.json`'s `retroarch_cmd` then applies. With a no: a FEATURE-GAPS-style exception for Android | New: "RetroArch's command port on Android" |
| PA-6 | Rumble stops when an overlay opens over a game | padd stops every playing effect at intercept on (W24, written; `controls.md` P-38, 11.3 item 7) | Not stopped *(guess: nothing in the build-43 patch stops it; `controls.md` P-38)* | **Open** (`controls.md` Q3, recommended yes); Linux already does it | With a yes: stop the virtual pad's and each pad's effects at the raise (gammapad in the AOSP patch, or a stop the overlay sends at `overlayShow`) | New: "Rumble stops at the overlay raise" |
| PA-7 | Buttons held at the summon are released and axes centred in the game | Merger and each mirror release and centre at intercept on (`controls.md` P-35) | Not released explicitly: `drop_input` drops the events before they are queued, so a button held at the summon may stay held in the game *(unverified on the Cube)* | **Android change** (`controls.md` section 9) | Release and centre on raise: InputDispatcher's `drop_input` path (AOSP patch), or gammapad's virtual pad when Controller Enable is on | New: "Held buttons released at the overlay raise" |
| PA-8 | Every pad is silent to the game while an overlay is shown | Intercept on every padd device (W24, written) | `drop_input` drops every pad key and motion except the recovery keys (`controls.md` P-34) | **Matches** | None | none |
| PA-9 | A key typed on a keyboard while the menu is shown never reaches the game | padd grabs keyboards during intercept (`overlay.md` 5.4, new) | Not checked: `drop_input`'s scope for keyboard devices is not recorded | **Android change** if the check fails | Check on the Cube with a USB keyboard; if keys reach the app, extend `drop_input` to keyboards | New, in "Held buttons released at the overlay raise" |
| PA-10 | The Quick Menu and the button map work over every game (OA-68) | Designed (`overlay.md`), not built | Over every app (a SurfaceFlinger layer) | **Linux change** | FEATURE-GAPS Q-1, Q-9 | Linux handhelds |
| PA-11 | Over a game, the whole XMB and launching another game from the overlay | Linux v1 confines navigation to the Quick Menu category; the rest is phase O6 or later (`overlay.md` 5.4, 9.1) | Offered | **Linux change** (later) | `overlay.md` 9.1 | none |
| PA-12 | The overlay on the TV in HDMI docked mode (OA-69 Q10) | In v1, the ARC's Docked mode | Docked mode puts Nano and the game on the TV, and the overlay instance follows the display change (`external_display_modes_plan.md`: both instances retarget through `nanoRetargetDisplay()`) | **Matches** | None; the Docked checklist covers it | none |
| PA-13 | No Save State or Load State rows in the Quick Menu yet (OA-69 Q1); no per-game "Overlay off" (Q9) | As decided | Has neither | **Matches** | None | none |
| PA-14 | The Quick Menu and the button map are not shaded by a global shader | Not shaded: they sit on their own plane (`global-shaders.md` 3.5, divergence 1) | Shaded with everything (the composition post-process) | **Open** (`global-shaders.md` Q1, recommended: unshaded on Linux) | If Linux stays unshaded, Android's menus become sharp too: the surface-target work already in `TODO.md`'s Global shaders entry ("so the menus and overlays stay sharp") | Global shaders (existing) |

### 1.2 Hotkeys and controls (OA-69 Q2, Q3, Q14; `controls.md`)

| Id | Behaviour (decision) | Linux | Android today | Status | Change needed, and where | TODO.md |
|---|---|---|---|---|---|---|
| PA-20 | Function button tapped: the Quick Menu | padd's Chords, summon 1 (W24, written) | `qs_summon=1` | **Matches** | None | none |
| PA-21 | Function button held 3 s alone: quit the game (OA-69 Q3) | Chords; the session's MODE + Start combo goes with the stage (`controls.md` 11.3 item 4) | `ThimsyHotkeyController.QUIT` | **Matches** | None | none |
| PA-22 | Function + Start: Applications over a game (OA-69 Q2) | Summon 2 written in padd; what Linux's Applications lists is not designed | `qs_summon=2` | **Matches** | None on Android; Linux's Applications list is a Linux design item | none |
| PA-23 | Hotkey Combo, Universal Hotkeys off, Controller Bindings off, the 10 s recovery hold, chord keys withheld from the game, chord state reset when a game stops (`controls.md` P-17, P-25 to P-29, P-33) | Chords, from the build-43 rules (written) | The reference (build-43 tree) | **Matches** | None. This repository's `nano/` (the nano-144 copy) has no Hotkey Combo row yet; it comes with the build-43 sources | none |
| PA-24 | Function + Button Map Button, matched by position through ABXY Swap, on any pad | Crossed on xpad pads' mirrors until check C-5 gives each driver's position map (`controls.md` P-12, Q10) | `buttonMapKeycode` by position | **Linux change** | `controls.md` Q10 | Linux handhelds |
| PA-25 | Function + R1/L1 (save, load) and R2/L2 (fast forward, rewind) | Withheld and logged; the router is not built (`controls.md` 11.3 item 6) | The router's drivers | **Linux change** | FEATURE-GAPS C-7, Q-12 | Linux handhelds |
| PA-26 | Function + Select toggles the global shader, even with the menu shown | In v1 under OA-70 (`global-shaders.md` section 8); `controls.md` P-22 and `overlay.md` 5.1 still say it does nothing (section 5) | The reference | **Linux change** | `global-shaders.md` 8 | Linux handhelds |
| PA-27 | Function + Volume: brightness | Later (C-9) | The reference | **Linux change** (later) | FEATURE-GAPS C-9 | none |
| PA-28 | ABXY Swap swaps every pad, emulators included, always (test 37, OA-69 Q14) | padd swaps every pad's output while the key is on (W24, written) | Only with Controller Enable on, which is off by default; with it off each pad uses its own `.kl` and Swap does nothing (`controls.md` section 9) | **Android change** | Apply Swap with gammapad off too, or turn Controller Enable on by default (gammapad and the keylayout path in the AOSP patch; the default in `mods/`) | New: "ABXY Swap on every pad with Controller Enable off" |
| PA-29 | Every pad read by position, Nintendo-print and DualShock 4 pads included | Mirrors keep each driver's codes, so each game's own mapping gives positions; vendor `0x057e` tagged as Nintendo print (`controls.md` 5.2, Q5) | Only 484b:1101 counts as Nintendo print; a Switch Pro is read by its labels; a DS4 is scrambled because the `_Version_` keylayout is not looked up | **Android change** | gammapad's `KeyLayoutParser` and its Nintendo list | Controllers > Controller layout, Phases 1 and 6 (existing) |
| PA-30 | Nano's menus read every pad by its print (printed A confirms) | padd tags face buttons and sets phys `thimsy-padd/`; `nano/NanoAbxy.h` accepts that prefix (written, android-surface, no Android behaviour change) | `NanoAbxy::unswap` on gammapad's pad | **Matches** | None | none |
| PA-31 | Each external pad keeps its identity and is its own player; the built-in pad is player 1, then the lowest free number | padd's mirrors and `Players` (W24, written) | gammapad on: every pad merged into player 1; off: InputReader's numbering | **Open** (`controls.md` Q1: per-pad by default, with Merge Controllers for single-player use) | After Q1, Android does the same: Merge Controllers actually merging or not, per the answer | New: "(decide) Players and Merge Controllers on both builds"; Controller layout Phase 5 (existing) |
| PA-32 | The DS player and Quick Resume players read every pad by position | Out of Linux v1 (A75); mirrors are tagged, so `gameCode` is right | An external pad read directly (Controller Enable off) keeps its print | **Android change** | Follows PA-28 | Controller layout (existing line "A pad read directly ...") |
| PA-33 | Two-finger tap opens the Quick Menu (`persist.gammaos.nano.two_finger_quickmenu`) | Later (OA-69 Q11) | The reference | **Linux change** (later) | FEATURE-GAPS Q-18 | none |
| PA-34 | Power held: Quick Menu > Power; 7 s shutdown, 12 s forced, 60 s emergency (OA-17) | Decided (`overlay.md` 5.2) | The reference (`nano_powerwatch`) | **Matches** | None | none |
| PA-35 | Vibration rows, stick transforms, mouse mode, remaps (`controls.md` P-42, P-47 to P-49) | Later (C-2, C-4 to C-6) | The reference | **Linux change** (later) | FEATURE-GAPS C-2, C-4, C-5, C-6 | none |

### 1.3 Global shaders (OA-70; `global-shaders.md`)

| Id | Behaviour (decision) | Linux | Android today | Status | Change needed, and where | TODO.md |
|---|---|---|---|---|---|---|
| PA-40 | Every global shader and every feature around them, over every game | Designed for v1 (`global-shaders.md`); FEATURE-GAPS Q-15 becomes In v1 on that branch | The reference (SurfaceFlinger) | **Linux change** | `global-shaders.md` | Linux handhelds |
| PA-41 | The same `persist.gammaos.shader.*` keys and values, and the same custom-preset files | By design (`global-shaders.md` section 6) | The reference | **Matches** | None | none |
| PA-42 | The custom-shader disclaimer names the toggle chord the user has | Says function + Select | Says "hold Select first, then press Power", a chord that was removed | **Android change** | The disclaimer's text in every i18n file, flagged for `nano-144` (`global-shaders.md` section 7) | New: "The shader disclaimer names function + Select" |
| PA-43 | A custom shader's status is shown for every custom engine | The runner's status is authoritative for all three custom types | Only `custom-gl` publishes a status; Custom (Vulkan) and Custom (SkSL) show none | **Android change** | The SkSL and Vulkan chains publish the same status (SurfaceFlinger, AOSP patch); then the Cap that keeps Android's row as it is goes | New, in "The shader disclaimer names function + Select" |
| PA-44 | 4:3 Cropped and 8:7 Cropped sized from the output (10/9 of its largest 4:3 area), on both builds | Recommended (`global-shaders.md` Q2) | Fixed 800x600 and 800x720 (1600x1200 and 1200x1080 from 1080 rows); identical on the Cube's 720x720 panel and at 1080p | **Open** | With a yes: `gammaCropProjection` in SurfaceFlinger (AOSP patch) | New: "(decide) The cropped shaders' size" |
| PA-45 | Custom (Vulkan) and Custom (SkSL) presets get real history and feedback; `.glslp` gets history, feedback and sRGB | One GLES engine (`global-shaders.md` divergence 4) | SkSL fakes history and feedback; the GL chain has none of them | **Android change** | Global shaders' "one chain engine for both formats" | Global shaders (existing) |
| PA-46 | Nano's home is shaded | Recommended, as on Android (`global-shaders.md` Q3) | Shaded | **Matches** if Q3 is accepted | None | none |

### 1.4 Storage, cards and the library (OA-46 to OA-60, OA-64)

| Id | Behaviour (decision) | Linux | Android today | Status | Change needed, and where | TODO.md |
|---|---|---|---|---|---|---|
| PA-50 | Attaching storage asks "Use the files on this storage device?" on a device set up for external storage; the device last used is remembered, so a reboot or the same card put back asks nothing; a new card that holds settings asks to switch; several at start are listed (OA-56, OA-60 Q32 and Q33, OA-64 A2) | The decision logic is written in shared code (`nano/NanoStorageUse.h`, `step/w20-audit-next`, on `linux-next`), not called until phase 3 | No prompt. `esdeStoreFollowCard` (`nano/NanoEsdeStore.cpp`) switches silently to the same ES-DE folder on another card once the configured card has been out 10 s; the configured card put back is used again | **Android change** (with Linux) | per_device_config_plan.md phase 3: the prompt's caller in shared Nano code and the firmware `Volumes` attach events; the silent switch retired when the prompt lands | Phase 3 (existing); new: "Android's silent card follow gives way to the prompt" |
| PA-51 | Clones of a card are that card; of two attached at once, the first attached (or at start the lower slot) is used and the other ignored (OA-64 A54) | thimsy-session's `VolumePolicy` leaves the others unmounted; `nanostorage::oneOfEach` (written) | One clone at a time is the same card (same volume id, same `/storage/<id>`). Two at once (the Cube's card slot and a USB drive) is not handled: vold would give both the same `/storage/<id>` *(guess: check on the Cube)* | **Android change** | A Cube check; then a vold rule or Nano ignoring the second (`oneOfEach` already decides which) | New: "Two clones attached at once on Android" |
| PA-52 | Changes made while a card is in use go to the card; a game only on the device keeps its edits there; a change a card cannot take is lost, with no retry (OA-56, OA-60 Q30 and Q34, OA-64 A3) | Phase 3 | Edits go to the card's ES-DE folder in store mode; edits waiting for a card that left are dropped (`mEsdeGlPending.clear()`) | **Android change** (with Linux) | Phase 3 | Phase 3 (existing) |
| PA-53 | The device's systems and a card's merged in the view, one entry per platform, a number added to a different system with the same name; a system with no emulator on this device disabled; ES-DE's labels imported once, never written (OA-55 Q5 and Q15, OA-60) | Shared code on `linux-next` (W11, W12, W14), android-surface | Reaches Android at the cherry-pick | **Written** | Compile, cherry-pick | Phase 2 (existing) |
| PA-54 | Emulator settings and picks per device, one set per unit and platform on the card (OA-46, OA-55) | Phases 0b, 1 and 3 | One emulator set shared by every device using a card (`NanoEmuSync`) | **Android change** (with Linux) | Phases 0b, 1, 3 | Phases 0b, 1, 3 (existing) |
| PA-55 | RetroArch's live config on device storage (OA-55 Q9) | n/a (Linux keeps its live config on `/storage`) | On the card | **Android change** | Phase 3b, with the framework's `NanoRetroArchConfig.java` | Phase 3b (existing) |
| PA-56 | Playlists on the card, `nano_music.json` only a scan cache (OA-48, OA-64 A29) | Phase 5 (shared) | `/data/system/nano_music.json` | **Android change** (with Linux) | Phase 5 | Phase 5 (existing) |
| PA-57 | The theme on the card, shared by every device, four keys mirrored into ES-DE's `es_settings.xml` both ways (OA-51, OA-55 Q1 to Q4) | Phase 4 (shared); built on neither | Local properties only | **Android change** (with Linux) | Phase 4 | Phase 4 (existing) |
| PA-58 | Media, gamelists and collections on the card only (OA-49) | Blocked by G1 (FEATURE-GAPS E-9) | On the card in store mode, after Move ES-DE to microSD | **Matches** | None | none |
| PA-59 | Saves beside the ROM, states where RetroArch keeps them, BIOS shared, nothing redirected (OA-53, OA-55) | As decided | As today | **Matches** | None | none |
| PA-60 | Emulated system storage on the side it was written, card or device, never merged (OA-52, OA-56) | Phase 3 | Shared folders on the card when Move Emulator Files is on | **Android change** (with Linux) | Phase 3 | Phase 3 (existing) |
| PA-61 | One storage drive plus the primary drive at a time; several drives later (OA-60) | As decided | The same | **Matches** | None | Several storage drives (existing, both builds) |
| PA-62 | A card's paths mean the same on both builds: public volumes named by serial, and a card's old Cube-style paths resolved through `card.json`'s aliases (OA-19; LIBRARY-FORMAT G2, G8, G9) | Alias resolution in `nanoplat::Volumes` (FEATURE-GAPS E-11), not built | vold names public volumes by its own id; `card.json` is not read | **Android change** | vold's volume naming (AOSP patch) and the firmware `Volumes` reading the aliases | New: "Card names by serial and `card.json` aliases on Android" |
| PA-63 | Scraper preferences local only; Nano stops mirroring the scraper keys into `es_settings.xml` (OA-47, OA-55 Q14) | Built on neither (FEATURE-GAPS E-12, E-18) | Mirrors the 12 scraper keys (`esdeStoreApplySettings`, `esdeStoreSettingChanged`) | **Android change** (shared code) | `nano/NanoEsdeStore.cpp`, android-surface | New: "Scraper preferences local on both builds" |
| PA-64 | A missing theme shows the default without changing the stored choice (OA-37) | Shared code on `linux-next` | Reaches Android at the cherry-pick | **Written** | Compile, cherry-pick | none |
| PA-65 | Comic-archive manuals: `.cbz` and `.cb7` on both, `.cbr` on Linux only (OA-42) | Shared `NanoManual` and `NanoMenuPdf.cpp` on `linux-next` (W8-COMIC) | PDF only today | **Written** | Compile, cherry-pick; check a comic manual on the Cube | New: "Comic manuals on Android at the build window" |
| PA-66 | Move ES-DE to microSD and Move Emulator Files copy as always, device-only systems included (OA-60, OA-64 A9) | Shared code on `linux-next` (W14) | The reference | **Matches** | None | none |
| PA-67 | A Linux boot card works in an Android device as a game card, and may be its emulator-files card (OA-55 Q10, OA-56, OA-2, OA-33) | By the card layout | vold mounts the card's games partition | **Matches** by design; checked in Phase 0 | None | Phase 7 host scenarios (existing) |

### 1.5 USB, system and the rest

| Id | Behaviour (decision) | Linux | Android today | Status | Change needed, and where | TODO.md |
|---|---|---|---|---|---|---|
| PA-70 | MTP on by default, offering every attached storage, SD cards and USB drives, never system partitions (OA-57, OA-60 Q1 and Q4) | `mtp_plan.md`, not started | `MtpService` offers Android's volumes; whether it lists a USB drive is not checked | **Matches**, one check | The Cube check | MTP: "Android: check on the Cube whether `MtpService` lists a USB drive" (existing) |
| PA-71 | An MTP on/off switch in Settings, on by default (OA-60 Q2) | `mtp_plan.md` M3 | One action row that re-applies MTP; MTP cannot be turned off | **Android change** | M3: `setUsbMode` writes `persist.gammaos.nano.usb_transfer`, the row becomes a switch (`nano/platform/firmware/UsbTransfer.cpp`, android-surface) | MTP M3 (existing) |
| PA-72 | Idle sleep held off while a PC is connected over MTP (OA-60 Q7) | Nano's idle timer, `mtp_plan.md` 4.6 | Not checked *(guess: Android's USB stack holds a wakelock while configured)* | **Matches**, one check | A Cube check during a long copy | New: "MTP keeps an Android device awake" |
| PA-73 | ScreenScraper developer credentials compiled in, obfuscated; the software name `thimsy-os` (OA-59, OA-64 A21 and A24) | The fork's image hook | The nano branch's hook; with no credentials file the software name is still `gammaos-nano` | **Matches** except the no-credentials name | The default software name on the nano branch | Linux handhelds: ScreenScraper credentials item (existing) |
| PA-74 | Hardware video decoding (OA-64 A59) | Not built (FEATURE-GAPS E-5) | AMediaCodec | **Linux change** | FEATURE-GAPS E-5 | Linux handhelds |
| PA-75 | The default theme and the theme defaults (OA-1, OA-35) | `mods/nano-theme.props`, seeded at first boot | The same file, through `mods/50-nano.sh` | **Matches** | None | none |

## 2. Android has, Linux does not yet

[`FEATURE-GAPS.md`](FEATURE-GAPS.md) is that list: 128 rows on this branch, 54 in v1, 19 later, 15 not planned, 40 unknown. Under OA-72 an "Unknown" row there leans towards Android's behaviour unless Linux cannot do it; each still needs the owner's answer to its question. The rows this sweep was asked about are in section 1: hotkey + Start opening Applications (PA-22), the 3 s quit hold (PA-21), the controls (PA-20 to PA-35), the shader chord (PA-26). Others that Android has and Linux has decided to follow, not yet built: the Quick Menu and button map over a game (Q-1, Q-9), ES-DE parity (A78, area 2), global shaders (Q-15, under OA-70), hardware decoding (E-5), MTP (N-2).

## 3. Exceptions: one build keeps a different behaviour

| Behaviour | Which build differs | Why | Recorded |
|---|---|---|---|
| Games the plane hook cannot reach get the emulator's own menu, not Nano's | Linux | No hook, no Nano menu (static binaries, fbdev apps, a bundled libdrm) | `overlay.md` 4.5 and 5.1 divergence 1; FEATURE-GAPS Q-1 |
| An SDL game that deadlocks under the pause gate keeps running under both overlays | Linux | The gate is its only pause; the cgroup freezer would stop the hook too | `overlay.md` 2A.5, 5.1 divergence 2 |
| A long Back press does not close the game | Linux | No Linux v1 device has a Back button; the 3 s hold does the job | `overlay.md` 9.1; `controls.md` Q8 |
| The built-in pad's identity (`Thimsy Gamepad` 5448:0001 against Android's `Xbox Wireless Controller` 045e:0b13) | Both | I13 chose not to claim another vendor's id | `controls.md` Q12 (open) |
| SSH (a switch, a password, LAN only) | Linux only | OA-3 says "no Android change"; it predates OA-72 | FEATURE-GAPS area 10; question 6 below |
| PortMaster ports | Linux only | Linux ports do not run on Android; Android leaves the files alone and keeps the Ports system disabled (OA-55 Q22) | FEATURE-GAPS area 10 |
| A card is checked before mounting only when it is dirty (OA-13) | Linux only | On Android vold owns mounting and its own checks | none needed |
| A bootable card refuses to boot on another model (OA-55's boot card match) | Linux only | Android does not boot from the card | none needed |
| Android apps, Android settings, Recovery, Safe Mode, Boot Android and the other SurfaceFlinger or framework features without a Linux form | Android only | No Android framework on Linux | FEATURE-GAPS "Not planned" rows |

## 4. Parity questions still open

1. **RetroArch's command port on Android** (`overlay.md` Q17, PA-5): on behind a loopback-only rule, so a pause the player made in RetroArch survives the menu on Android as it does on Linux?
2. **Rumble at the overlay raise** (`controls.md` Q3, PA-6): stopped on both builds? Linux's padd already stops it.
3. **Players and Merge Controllers** (`controls.md` Q1, PA-31): per-pad players by default with Merge Controllers for single-player use, on both builds?
4. **The cropped shaders' size** (`global-shaders.md` Q2, PA-44): from the output on both builds?
5. **Menus under a global shader** (`global-shaders.md` Q1, PA-14): unshaded on Linux; and on Android too, through the surface-target work?
6. **SSH on Android:** OA-3 kept SSH off Android before OA-72. Should Android get the same switch, password rows and LAN-only rule, or does it stay a Linux-only feature (Android has adb)?
7. **Applications over a game** (`overlay.md` Q17, PA-4): paused, as written on both builds?

## 5. Stale text found while compiling

These are recorded here only; each is fixed in its own document when that branch is next edited.

- `controls.md` (`step/w24-controls`) P-39 says "The button map does not pause" and "The stage's freezer"; OA-71 pauses under the map, and `overlay.md` 2A.5 uses the hook's gate, not the freezer.
- `controls.md` P-22 and P-28's target, and `overlay.md` 5.1 divergence 4 and 5.2's Hotkey + Select row, say the shader chord does nothing on Linux; OA-70 puts it in v1 (`global-shaders.md` section 8 says so).
- FEATURE-GAPS Q-15 still says "Not planned" on this branch; `step/w26-shaders` changes it to In v1 (OA-70).
