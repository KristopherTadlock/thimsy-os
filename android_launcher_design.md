# Thimsy Android launcher: design

2026-12-22. The work is split into the pull requests listed in `docs/android-launcher/README.md`. No launcher code exists yet, nothing has been compiled for the app, and nothing has been run on a stock Android device.

**Based on:** `linux-next` at `8fabee355`. All code facts and counts below are from that commit.

**Related documents**
- `android_launcher_storage_plan.md`: emulator settings, saves and SD cards in full. Section 9 here is its summary.
- `android_launcher_plan.md` (2026-11-24): the first plan. This document replaces its architecture, phases and RetroArch config design. Its library contract and Phase 0 measurements are still useful.
- `LIBRARY-FORMAT.md`, `per_device_config_plan.md`, `docs/linux/DECISIONS.md` (OA-n decisions), `docs/linux/PARITY.md`.

**Status words**

| Word | Meaning |
|---|---|
| **Decided** | the owner said so |
| **Proposed** | put forward in our discussion or here, not confirmed by the owner |
| **Open (Qn)** | needs the owner's answer; none left on 2026-12-22 |
| **Check (Cn)** | needs a test on a device; section 16 |

## Contents

1. Goal and scope
2. Decisions
3. Access levels
4. Architecture
5. The app's life cycle
6. Display and input
7. Over a game: Quick Menu, hotkeys, actions
8. RetroArch and other emulators
9. Emulator settings, saves and SD cards
10. Capabilities in full
11. Refactors on `linux-next`
12. Keeping the launcher up to date with Thimsy OS
13. Releases, signing and updates
14. Testing
15. Order of work
16. Checks on a device
17. Open questions
18. Risks

---

## 1. Goal and scope

**Goal (Decided).** An Android launcher that keeps as many Thimsy OS features as possible and installs on ordinary Android devices.

**In scope**
- One APK that works as the device's home app: themes, library, scraper, settings, launching.
- Quick Menu, Button Map and hotkeys over a running game, as far as the device allows.
- Setup help for emulators: finding, installing, configuring and storing their files.
- The same SD card working in the launcher and in Thimsy OS, both ways.

**Not in scope**
- Rooting a device, unlocking it, or changing its firmware.
- Being the home app of Thimsy OS's Boot Android (D-24).
- Moving a library without a card (D-26).
- Our own build of RetroArch, or games running inside the launcher.
- Changing how third-party emulators work. Dolphin in particular is config only (owner rule).

## 2. Decisions

### 2.1 Decided by the owner

| # | Decision | When |
|---|---|---|
| D-1 | The launcher is based on `linux-next` | 2026-12-22 |
| D-2 | One Nano source with a platform layer, not a separate Kotlin launcher | 2026-11-24 |
| D-3 | We do not maintain our own RetroArch. The launcher drives the standard app | 2026-12-22 |
| D-4 | No separate RetroArch config. RetroArch runs on its own config, and losing some configurability is fine | 2026-12-22 |
| D-5 | An emulator the user already has keeps its settings. Applying Thimsy settings is offered, never automatic | 2026-12-22 |
| D-6 | Where an emulator cannot use the card directly, saves are copied by hand first. Automatic copying may come later as an opt-in | 2026-12-22 |
| D-7 | No symlinks in the first version | 2026-12-22 |
| D-8 | The card's `ES-DE` folder and `emulator_config` work in both the launcher and Thimsy OS; emulator settings are kept per device | 2026-11-24, refined 2026-11-27 |
| D-9 | Code location: a short `android-launcher` branch for the proof, then inside `linux-next` (Q1) | 2026-12-22 |
| D-10 | Lowest version is Android 11 (Q2) | 2026-12-22 |
| D-11 | Test on stock devices from two different makers, plus the RG Cube in Boot Android (Q3). The exact models are still to be named | 2026-12-22 |
| D-12 | Features are switched on or off per platform in one place. A platform that cannot support a feature has no implementation of it (Q4) | 2026-12-22 |
| D-13 | `linux-next` will be merged into `main`, which becomes the branch everything merges into (Q5) | 2026-12-22 |
| D-14 | New features are added to all platforms at the same time, the launcher included (Q6) | 2026-12-22 |
| D-15 | The first launcher release has all themes (Q7). They ship with their current icons, fonts and sounds; nothing is replaced for now | 2026-12-22 |
| D-16 | The launcher uses the same ScreenScraper developer credentials as Thimsy OS, hidden the same way (Q8) | 2026-12-22 |
| D-17 | Two access levels: Standard and Root. No Shizuku (Q9) | 2026-12-22 |
| D-18 | Save State and Load State are in the Quick Menu on all platforms, along with every other function each emulator supports, even those without a hotkey (Q10). This replaces OA-69 Q1 | 2026-12-22 |
| D-19 | Menu tapping is tested with one emulator first and ships only if reliable, marked experimental (Q11) | 2026-12-22 |
| D-20 | The name is **Thimsy Launcher**, package id `org.thimsy.launcher` (Q12) | 2026-12-22 |
| D-21 | Published on GitHub, and the owner registers as a verified Android developer (Q13) | 2026-12-22 |
| D-22 | SeedlessDS, Joey64 and YabaSanshiro 2 accept commands and a settings import from the launcher, in the first release (Q14) | 2026-12-22 |
| D-23 | Load State in the Quick Menu asks first, on all platforms. The hotkey does not (Q18) | 2026-12-22 |
| D-24 | Thimsy OS does not use the launcher as its home in Boot Android (Q15). The RG Cube in Boot Android is still a test device | 2026-12-22 |
| D-25 | The Thimsy installer sets up the launcher over USB, in the first release (Q16) | 2026-12-22 |
| D-26 | No library export and import. A library moves on a card or by copying files (Q17) | 2026-12-22 |

D-3 was asked as a question ("What if we don't want to maintain our own version") and confirmed by D-4. Tell me if you read it differently.

### 2.2 Existing owner rules that apply here

| Rule | Meaning for the launcher |
|---|---|
| Android and Linux behave the same for nearly all features (OA-72) | The launcher joins this rule for every feature switched on for it (D-12, D-14) |
| Shared behaviour lives once, in shared code (OA-4, OA-73) | No launcher copy of a Nano feature |
| No added per-frame cost | Every refactor in section 11 is measured or is off the frame path |
| Quick Menu always reachable | Several ways to open it (7.1); never only one that can be switched off |
| Holding Back returns to Nano | Offered when Accessibility is on; Home always works |
| Games never run as root | Root is used by a small helper only, never to start a game |
| A unit test for each concrete case | Applies to every refactor |
| ScreenScraper developer credentials never published in the clear | The launcher uses the same hidden form (D-16, 13.2) |

### 2.3 Proposed in our discussion

| # | Proposal |
|---|---|
| P-1 | One APK for all devices, which finds out what it can do and shows only that |
| P-2 | Standard is complete by itself; Root only adds to it (levels: D-17) |
| P-3 | Accessibility is the one main permission; "Display over other apps" is the fallback |
| P-4 | One shared list of game actions, used by both hotkeys and Quick Menu |
| P-5 | Emulators are downloaded from official sources, never bundled in the APK |
| P-6 | An **Access & Features** page showing what works, what is missing and what would unlock it |
| P-7 | Global shaders and the pixel grid stay Thimsy OS features |

## 3. Access levels

| Level | What the user does | What it adds |
|---|---|---|
| **Standard, nothing granted** | installs and sets as home | home screen, library, launching, Quick Menu through Home |
| **Standard, storage** | allows All files access | games, BIOS, artwork and settings on shared storage and card |
| **Standard, Accessibility** | switches it on in Android Settings | Quick Menu drawn over a game, function button and hotkeys, which app is in front, Back and Home actions, power menu, screenshot |
| **Standard, Display over other apps** | switches it on | a floating button and the overlay, for people who refuse Accessibility |
| **Root** | already has root, approves the launcher | private app files and `Android/data`, key presses into other apps, force close, controller remapping and merging, freezing games, system actions |

Rules:

1. **Never ask before it is useful.** Each permission is asked for by the feature that needs it, with one sentence on why.
2. **Never test for root to decide a feature.** Test the feature: can it create a virtual controller, freeze an app, write this file?
3. **Access can go away.** Root is withdrawn, Android turns off Accessibility after an update. The launcher drops back without an error and Access & Features says what changed.
4. **A root manager may hide until asked.** Access & Features has **Check for Root Access**.
5. **Everything done with extra access can be undone,** and a lost connection undoes it: a grabbed controller comes back at once if the helper dies.

**Restricted settings.** Android 13 and later can block Accessibility for a sideloaded app until the user opens App info and chooses **Allow restricted settings**. Setup must show this step when it applies. Newer versions may apply the same to Display over other apps. Check (C2).

### 3.1 The root helper

- A small separate program with a fixed list of actions: grab a controller, create the virtual one, freeze or thaw a package, force close, read or write a file under an emulator's own folder, reboot or power off.
- It takes requests only from the launcher, checks each argument, and refuses anything not on the list. It has no "run this command".
- It never starts a game or an emulator.
- `thimsy-nanod`, the helper planned for Thimsy OS in `nonroot_nano_plan.md`, needs much of the same list. Design one request format for both.

## 4. Architecture

### 4.1 Overview

```
  Kotlin shell (android/app)
    HomeActivity · OverlayService (Accessibility) · Setup and permission screens
    Installer · Folder picker · Root client · Update check
        |  JNI: a few calls, plain data
  nano/platform/android (C++)            <- new, fork-only, like platform/linux
    the 14 platform classes and the 39 seams, answered for Android apps
        |
  nano/ shared core                      <- the same files Thimsy OS and Linux compile
    themes · library · scraper · menus · keyboard · settings · Quick Menu · Button Map
        |
  nano/compat + libthimsy                <- settings store, log, threads (already used on Linux)
```

`platform/android` is already reserved for this app (decision I3), and `nano/CMakeLists.txt` already names the app as a later target (I4).

### 4.2 What exists to build on

| Piece | State on `linux-next` |
|---|---|
| Shared core | 136 source files; with headers about 238,000 lines. Compiles for Linux and for the host build in CI, outside AOSP |
| Platform classes | 14 in `NanoPlatform.h`: Display, Launcher, Audio, Volumes, Power, SystemActions, InputPolicy, Network, Boot, Capabilities, Settings, Emulators, GamePause, ExternalPads |
| Seams | 39 function headers in `nano/platform/seams` |
| Capabilities | 69 `Cap` values; menus hide what a platform answers false |
| Existing platforms | firmware 7,147 lines, Linux 56,891, host 7,859 |
| Settings store | `property_get` and `property_set` already run over `libthimsy`'s file store on Linux |
| Shell commands | the shell gate refuses every command from shared code on Linux; the same gate works for the app |
| Emulator data | 18 definitions in `mods/emulators`, 16 hotkey profiles in `mods/hotkeys` |

### 4.3 What the app adds

| Part | Language | Holds |
|---|---|---|
| Kotlin shell | Kotlin | only what Android requires in Java or Kotlin: activities, services, permissions, installs |
| `platform/android` | C++ | answers to the classes and seams |
| JNI bridge | both | one file on each side; strings, numbers and file handles only |

**Rule:** no feature logic in Kotlin. If a decision could apply to Thimsy OS too, it belongs in shared C++. This is the main protection against the launcher drifting.

### 4.4 Folder layout (Proposed)

```
android/                    Gradle project
  app/src/main/kotlin/      the shell
  app/src/main/assets/      generated at build from the same sources as the image; nothing copied by hand
  helper/                   root helper
nano/platform/android/      C++ platform, with tests/
nano/build/sources.d/       the launcher's source list
```

### 4.5 Processes

On Thimsy OS the home and the overlay are two Nano processes (`main.cpp --overlay`). The app keeps that:

- **Main process:** `HomeActivity` and the home Nano.
- **`:overlay` process:** the Accessibility service and the overlay Nano.

Why: Nano holds state in statics, so two instances in one process would need a large refactor. Two processes match code that already works, share settings through the file store, and a crash in one leaves the other.

Cost: memory. The overlay must start small and load its textures only when shown. Check (C9).

## 5. The app's life cycle

This is the largest behaviour change. On Thimsy OS and Linux, **Nano exits when a game starts**. A home app must not.

| Event | Thimsy OS and Linux | Launcher |
|---|---|---|
| Start a game | write launch keys, exit | send the launch, stop drawing, free the display surface, stay alive |
| Game ends | Nano starts again | Android shows the home; Nano takes the surface back and refreshes |
| Home pressed in a game | system decides | home comes forward in "game running" state with **Resume** first |
| Low memory | not applicable | free textures; Android may end the process |
| Process ended by Android | not applicable | start again at the same place from saved state |
| Screen rotated or resized | handled by Nano | the surface changes size; Nano lays out again |

Requirements:

1. **Pause means pause.** Off screen there is no drawing, no polling loop and no wake lock, except a scrape the user started, which runs as a foreground service.
2. **Return is fast.** Target: a drawn frame within 300 ms when the process is alive *(guess, to be measured)*.
3. **A launch can fail visibly.** The launcher stays in front and says why: emulator missing, file not allowed, core missing.
4. **Never locked out.** Settings always has **Android Settings** and **Change Home App**, usable by touch and controller, with no permission.
5. **Quick Resume** becomes "start the last game when the launcher opens", off by default. No boot preview.

## 6. Display and input

### 6.1 Display

- The home draws with OpenGL ES into the activity's window. The overlay draws into the Accessibility service's window.
- Android can take a surface away at any time. Nano must release it at once and rebuild later, including after a lost graphics context.
- The frame is paced by Android's frame callback. No busy wait.
- A cover screen or second screen is later work: an activity on the second display.

### 6.2 Input

- Android gives apps key and motion events, not `/dev/input`. Kotlin turns them into the same input records Nano reads and writes them to one pipe per process.
- Shared code already accepts that form through the **MenuFeed** seam (`nano/platform/seams/MenuFeed.h`), written so Linux's overlay can take controller input from another process. It is used at a few points in `NanoMenuInput.cpp`. The launcher extends it into the full input source (R4).
- Buttons are read **by position**, then labelled by the device's print, using `mods/device-keys.json` and the shared `NanoPadStandard.h`. Devices are matched by Android's maker and model names, a new match form in that file.
- Touch arrives in screen coordinates.
- The Android keyboard is used only when the user chooses it. Nano's keyboard stays the default inside Nano.

## 7. Over a game: Quick Menu, hotkeys, actions

### 7.1 Opening the Quick Menu

| Way | Needs | Result |
|---|---|---|
| Home | nothing | leaves the game, opens the launcher with Resume first |
| Floating button | Display over other apps | opens over the game by touch; off by default |
| Function button or combo | Accessibility | opens over the game, closest to Thimsy OS |

Stock firmware may keep the function button for the maker's own panel. Then the user picks another button or a combo. Check (C3).

### 7.2 One list of actions

Every action is asked about for the current game: **can this be done, for this game, right now, and how?** Quick Menu, hotkeys, Button Map and Access & Features all read the same answer.

| Action | Ways to do it, best first |
|---|---|
| Pause while the menu is open | RetroArch command · fork command · freeze (root) · none |
| Save State, Load State | RetroArch command · fork command · key press (root) · menu tap |
| Fast Forward, Rewind | RetroArch command · fork command · key press |
| Any other game function (7.3) | RetroArch command · fork command · key press |
| Shaders | RetroArch command with RetroArch's own presets |
| Emulator menu | RetroArch command · key press · Back |
| Close Game | RetroArch command · force close (root) · go Home, and say the game may still be running |

Each answer has a state: **works**, **needs a step** (with the step), **needs access** (with the level) or **not possible**. Only "works" shows as a normal row or active hotkey. The others appear on Access & Features.

Whether a held action, such as rewind, can be done by a way must be part of the answer. A menu tap never can.

### 7.3 The Quick Menu over a game (D-18)

**Order (Proposed)**

1. Close Game, with the No / Yes question as now. In the launcher, Resume comes before it
2. Save State, Load State. The cursor starts on Save State
3. **Game**: every other function of this emulator (below)
4. Button Map
5. The other rows in today's order. In the launcher: Shaders (RetroArch), Applications, Display, Sound, Controller, Notifications, Wi-Fi, Bluetooth, Screenshot, Power

Thimsy OS keeps its own rows and gains 2 and 3.

**Game functions by emulator**

Read from each emulator's current source on 2026-12-22, except where noted. Nothing here has been tried on a device, and the shipped versions must be checked before a row is added. "Now" is what Thimsy OS hotkeys already do.

| Emulator | Now | Can be added |
|---|---|---|
| **RetroArch** 1.22.2 | save, load, fast forward, rewind, next disc | pause, reset, slow motion, frame advance, next and previous state slot, load from a slot, previous disc, eject disc, shader on or off, next and previous shader, choose a shader, cheats on or off, next and previous cheat, screenshot, mute, volume, turbo fire, run-ahead, FPS, statistics, record, replay record and play, RetroArch menu |
| **PPSSPP** | save, load, fast forward, rewind | pause, reset, next and previous slot, frame advance, two custom speeds, mute, screenshot, screen rotation, swap D-pad and stick, rapid fire, touch controls on or off, Wi-Fi on or off, record, PPSSPP menu |
| **Dolphin** (Android) | save, load, fast forward | next and previous slot, undo load, undo save, load the last state, emulation speed up and down, IR up and down, mute, volume, screenshot, Dolphin menu. Reset and Change Disc are only in its own menu |
| **Azahar** | save, load, turbo, close | pause, swap screens, next screen layout |
| **Flycast** | save, load, fast forward | pause, next and previous slot, quick state in memory, screenshot, Flycast menu |
| **M64Plus FZ** | save, load, fast forward | pause, reset, next and previous slot, speed up and down, frame advance, screenshot, GameShark button, tilt on or off, its menu |
| **ARMSX2** | save, load, fast forward, close | reset; the rest of its list still to be read |
| **WatermelonDS** | save, load, fast forward, rewind, close | not read yet. The project it comes from, melonDS for Android, also has pause, reset, swap screens and microphone |
| **SeedlessDS** | save, load, fast forward | swap screens, next screen layout, swap layouts 1 and 2, microphone noise, rapid fire, show or hide touch buttons |
| **Joey64** | save, load, fast forward, close | pause, frame advance, reset, next and previous slot, volume, mute, resolution up and down, next shader, shader on or off, GameShark button, screenshot, statistics, its menu |
| **YabaSanshiro 2** | save, load, fast forward, close | nothing without changing our build |
| **ScummVM** | save, load and fast forward in some games, close | its own menu |
| **hakuX** | close | its menu, by Back; save and load are there |
| **Vita3K, DraStic** | close | nothing found for Vita3K; DraStic not checked |

**Which rows are shown (Proposed)**
- **Every emulator that has them:** Pause, Fast Forward, Rewind, Reset, State Slot, Next Disc, Previous Disc, Swap Screens, Screen Layout, Cheats, Slow Motion, Frame Advance, Screenshot, Mute, Emulator Menu.
- **Under More:** the rest, such as run-ahead, statistics, recording, replay and resolution.
- **Left out:** debugging, network play and memory commands.
- A row appears only when the emulator can do it now. Nothing is shown greyed out.

**Behaviour**
- One-press actions close the menu and run in the game.
- Fast Forward and Slow Motion are switches and show their state only where it can be known. Of these emulators only RetroArch reports anything, and only playing or paused.
- Rewind needs a held button, so in a menu it rewinds a fixed few seconds. Whether that works by command must be tested (C15).
- Reset and Load State lose progress. Reset asks first. Load State asks too, with No / Yes (D-23). The hotkey still loads at once.
- RetroArch 1.22.2 can load from a chosen slot but can only save to the current one, so State Slot moves the current slot.

**Work this needs**
- Hotkey profiles become action lists: any number of named actions, not the six of today. This is part of R3 and R9.
- Every added function needs a key that Thimsy binds in the emulator's settings, without replacing a key the user set. F1 to F12 will not be enough, so key combinations or more virtual keys are needed.
- **Thimsy OS, both builds:** all of this can work through key presses.
- **Launcher at Standard:** RetroArch by its commands. SeedlessDS, Joey64 and YabaSanshiro 2 by their command receiver (D-22). The others need root.

### 7.4 Hotkeys

- The Accessibility service sees controller buttons and can hide the second button of a combo from the game.
- Many pads send L2 and R2 as analog values. Three ways to read them: the pad also sends a button press; on Android 14 and later the service can ask for motion events; otherwise a hidden window takes focus while the function button is held. The last two take the sticks from the game, so they run only while the function button is down.
- If a device handles this badly, fast forward and rewind move to ordinary buttons.
- The combo rules are the shared ones. No separate Kotlin version.

**Pressing a key in another app is not possible at Standard level.** Android has no permission a user can grant for it.

| Emulators | Standard | Root |
|---|---|---|
| RetroArch | all actions, once Network Commands is on | same |
| SeedlessDS, Joey64, YabaSanshiro 2 | all their game functions, through the command receiver (D-22) | same, by key press |
| PPSSPP | its own bindings, written to its controls file where reachable | by key press |
| Azahar, Dolphin, Flycast, ARMSX2, WatermelonDS, M64Plus FZ, ScummVM | what the user sets inside the emulator | by key press, once keys are bound |
| hakuX, Vita3K, DraStic | leave the game only, as on Thimsy OS | also force close |

### 7.5 Menu tapping

Accessibility can press items in another app's menu. That could give Save State in Dolphin, Azahar, M64Plus FZ, WatermelonDS and ARMSX2 without extra access. PPSSPP and Flycast draw their own menus, so it probably cannot work there.

It is slow, visible, and breaks when an emulator changes its menu or language. **Decided (D-19):** test one, Dolphin, and ship only if reliable, marked experimental. With no Shizuku level, this is the only way to save states in Dolphin from the launcher without root.

### 7.6 Pausing

- Only a game that can be paused is paused. The Quick Menu says **Game Keeps Running** for the others.
- A pause the player made themselves survives closing the menu (parity row PA-5). RetroArch's status answer tells us.
- Closing the menu, a crash of the overlay, or losing access always resumes a game the launcher paused.

## 8. RetroArch and other emulators

### 8.1 RetroArch (Decided: D-3, D-4)

- The user's installed RetroArch, any of its packages, with its own config.
- The launcher sends the game and the core. If a launch needs a config path, it names RetroArch's own default file.
- **Network Commands** must be on. If the launcher can reach the config it offers to set it; if not, the user turns it on once from a checklist. Actions stay hidden until RetroArch answers.
- **Security:** in RetroArch 1.22.2 these commands are accepted from the whole network, not only from the device itself. Anyone on the same Wi-Fi could pause or close a game, and some commands read and write the game's memory. The checklist must say this. Newer RetroArch source has a setting to accept them only from the device; use it once released.
- Shaders use RetroArch's presets. Names and options differ from Thimsy's global shaders.
- Missing cores are reported before the launch, with where to download them in RetroArch.
- Saves follow RetroArch's own settings.

What this gives up: picture, core options, folders and controls are set in RetroArch's own menus unless its config can be reached.

### 8.2 Installing emulators (Proposed)

1. Setup lists emulators by system. Installed ones are found and marked.
2. Ticked ones are downloaded from the official source, checked by hash and signing certificate, and passed to Android's installer. Android asks for each one; root can avoid that.
3. An installed emulator with a different signature is never replaced. The launcher uses it as it is.
4. Each emulator's licence is checked before we host a copy ourselves.

### 8.3 Launching

- The launch templates in Thimsy are already Android intents. The app sends them itself instead of through root `am`.
- Some emulators may refuse a launch from an ordinary app or a file they were not given. Each needs a row in a launch table with a tested result. Check (C4).
- The definitions in `mods/emulators` have only Linux launch entries today. They gain `launch.android`, tested once and used by Thimsy OS too.

### 8.4 Our own builds

SeedlessDS, Joey64 and YabaSanshiro 2 can gain a small command receiver and a settings import, accepted only from Thimsy's signing certificates. **Decided (D-22):** this is in the first release. A copy without it, such as an older version, is treated like any other emulator.

## 9. Emulator settings, saves and SD cards

Full design: `android_launcher_storage_plan.md`. Summary:

**Whose emulator is it?** Yours (already installed: change nothing), New (we installed it and it has not been opened), Managed (the user agreed), Thimsy build.

**What can we reach at Standard?**

| Emulator | Settings | Saves on the card |
|---|---|---|
| RetroArch | limited; may need root | yes, by RetroArch's own settings |
| Dolphin | yes, after the user picks its folder once | no; copy by hand |
| PPSSPP | yes, once its folder is in shared storage | yes, the user picks the folder |
| Azahar, ARMSX2, Flycast | partly | varies; Azahar stays internal |
| Vita3K | needs root | stays internal |
| ScummVM, M64Plus FZ, WatermelonDS | checklist only | varies |
| hakuX | checklist only | no |
| Our own builds | yes, with an import | where the app has a folder setting |

**The card**
- Same format as Thimsy OS. Settings per device, saves shared.
- A new card asks **"Use the files on this storage device?"**. Nothing is read or written before the answer.
- Settings from another device are never applied automatically.
- A missing card stops emulators that use it from starting, so they never open an empty folder that looks like lost saves.
- The launcher needs its own device id form, since apps cannot read the serial number: an addition to `LIBRARY-FORMAT.md` 4.24.

**Safeguards:** show each change first, back up, Undo, never delete the original, never write into an emulator that may be running, never uninstall to gain access.

## 10. Capabilities in full

### 10.1 By feature

S = Standard, A = Standard with Accessibility, R = Root, T = Thimsy OS only. "Later" means after the first release.

| Feature | Level | Note |
|---|---|---|
| **Home and library** | | |
| ES-DE theme, system and game lists, clock and status icons | S | same engine |
| XMB and DSi themes | S | in the first release with their current fonts, sounds and icons (D-15) |
| Favourites, collections, hidden games, Recently Played, search | S | same store on the card |
| Scraper and artwork | S | foreground service; same credentials as Thimsy OS (D-16) |
| Game options, rename, delete, per-game emulator | S | |
| 21 languages, on-screen keyboard inside Nano | S | |
| Applications and Android games | S | |
| File Explorer, zip browsing | S | not other apps' private files |
| Music, video, photos, manuals, radio | S, later | |
| Network shares as folders | R, later | in-app access could come sooner |
| System Information | S | |
| Kiosk Mode | S, reduced | Android's own gestures remain |
| **Over a game** | | |
| Quick Menu by leaving the game | S | |
| Quick Menu and Button Map over the game | A | |
| Live Button Map bindings | S to R | depends on where the emulator keeps them |
| Universal hotkeys | A to R | 7.4 |
| Pause under the menu | S for RetroArch and forks; R for all | |
| Shaders | S for RetroArch | RetroArch presets |
| Global shaders, pixel grid, 4:3 and 8:7 Cropped | T | |
| Close Game for any emulator | R | |
| Game functions in the Quick Menu (7.3) | S for RetroArch and our own builds; R for the others | |
| Screenshot, power menu | A | |
| **Controls** | | |
| Buttons by position inside Nano | S | |
| ABXY Swap, remaps, stick options, Merge Controllers in all games | R | port of `thimsy-padd`, later |
| Controller player lights | R, later | |
| **Emulators** | | |
| Find, install, launch | S | |
| Apply settings | S to R | section 9 |
| BIOS installer | S to R | otherwise says where each file goes |
| Settings and saves on the card | S to R | section 9 |
| **System** | | |
| Brightness, volume | S | brightness needs a permission |
| Wi-Fi and Bluetooth | S | opens Android's panel; direct switches at R |
| Restart, power off, recovery | R | |
| Performance Mode, Fan Speed | R, per device | or a shortcut to the maker's app |
| RGB, EQ, monitor modes, Dual Screen arrangement, deep sleep, 7 s power hold | T | |
| Quick Resume | S, reduced | reopens the last game |
| System Update | S | becomes the launcher's own update |

### 10.2 First answers for each `Cap`

This is the starting table. The two **No** groups become features switched off for the launcher (12.3), so they need no code there. The others are answered in `platform/android/Capabilities.cpp`.

| Answer | Capabilities |
|---|---|
| **Yes** | Applications, ArchiveBrowsing, ManualViewer, MediaPlayback *(later)*, Accelerometer *(where present)*, WebBrowser, SystemSettingsApp, ImeSelect *(opens Android's screen)*, QuickResume *(reduced)*, OtaUpdate *(the launcher's own)* |
| **Depends on access, asked at run time** | OverlayApps (A), Notifications (its own permission), KeepRunning (always true in effect: Android keeps the app), AirplaneMode, Dnd, LocationToggle, DarkTheme, AppOrientation, RebootRecovery, RebootSafeMode, ResetRadios, PadTransforms, PadActions, PerAppPadActions, PadActionLaunch, PadActionActivity, MouseMode, ScreenMap, CpuProfiles, Fan, NetworkShares, NetworkSharesFuse |
| **No: Android or the maker owns it** | BatterySaver, BluetoothAudio, MultiVolume, SpeakerEq, StayAwake, ScreenSaver, ChargingSounds, LockSounds, UsbDebugging, WirelessDebugging, Mtp, TypecRole, UsbRoleSwitch, Swap, Leds, LedFollow, DisplayColour, RefreshLock, TouchViz, SlideSwitch, AppButtonMappings, BrowserTabs |
| **No: Thimsy OS feature** | GlobalShaders, CustomShaders, ShaderStatusEveryCustomType, Bfi, MonitorModes, MirrorMode, ExternalDisplay, DualScreen, DualStack, SecondScreenApps, ControlCenter, CpuQuickMenu, FactoryReset, RebootAndroid, Syncthing |

Where a "No" setting has a page in Android Settings, the launcher may link to it instead of hiding the row.

## 11. Refactors on `linux-next`

All go into shared code in small steps. For every step:

- Thimsy OS and Linux behave exactly as before.
- No new per-frame cost.
- Each has host tests, and the ceilings in `linux-ratchets.json` stay the same or go down.
- Files the Android firmware compiles follow the existing `android-surface:` commit rule.

### 11.1 Needed for the first version

**R1. Window and graphics surface behind the platform**
- *Now:* `NanoMenu.cpp` (lines 319, 675 to 821, 1212) and `NanoMenuOverlay.cpp` (about 4342 to 4367) create EGL displays and window surfaces from SurfaceFlinger objects. 146 mentions of those types in 11 files.
- *Change:* a small seam: get window, surface lost, surface back, size changed, present. SurfaceFlinger objects move to `platform/firmware`.
- *Also helps:* finishes OA-11, which already allows this. Easier upkeep for Linux and firmware.
- *Size:* large. *Risk:* high, since it is the drawing path. Compare frames and timing before and after.

**R2. A home that survives a launch**
- *Now:* 70 `commitLaunch()` calls in 7 files, with exits after them. `Launcher::nanoExitsOnLaunch()` exists but nothing reads it.
- *Change:* one shared function runs after every launch. It reads that answer and either exits, as today, or goes to a new "game running" state: stop drawing, release the surface, wait, refresh on return.
- *Also helps:* one place for launch errors on every build.
- *Size:* medium. *Risk:* medium. Code that relied on a fresh start after each game needs an explicit reset; find it with a host test that launches and returns 100 times.

**R3. What can be done for this game**
- *Now:* `Cap` answers for the platform and never changes. Hotkey profiles, `GamePause`, the GameMenu seam and the Quick Menu each decide separately.
- *Change:* a new shared module, `NanoGameActions`, with the list in 7.2, and a seam that lists the ways this platform has. It asks on game change and access change, never per frame.
- *Also helps:* Thimsy OS and Linux show correct rows per emulator too.
- *Size:* medium. *Risk:* low.

**R4. One input source**
- *Now:* shared code opens `/dev/input` and reads devices directly: 126 mentions in 19 files, 51 in `NanoMenuInput.cpp`. MenuFeed already lets a platform supply events.
- *Change:* reading goes through one source. The firmware's and Linux's device reading becomes one version of it, the app's pipe another. Device facts (name, buttons, print) come with it.
- *Also helps:* host tests no longer need fake device nodes.
- *Size:* large. *Risk:* medium. Input timing must be measured.

**R5. File locations from the platform**
- *Now:* `"/data/` appears 344 times in 76 files. An app can use none of those paths.
- *Change:* a few functions: state folder, asset folder, cache folder, shared storage. Replace by group, with a ratchet.
- *Also helps:* the non-root plan for Thimsy OS.
- *Size:* medium, mechanical. *Risk:* low.

**R6. Changing capabilities**
- *Now:* menus may read a `Cap` once and keep it.
- *Change:* a capability version number that goes up when access changes; menus rebuild when it differs.
- *Size:* small. *Risk:* low.

### 11.2 Needed for emulator setup

**R7. Emulator files as an interface**
- *Now:* shared code opens emulator files by path, as root.
- *Change:* list, read, write safely, rename, delete, by emulator and relative path. Ways in: direct path, picked folder, root helper. A picked folder gives file handles, not paths, so shared code must not assume a path.
- *Also helps:* `thimsy-nanod` can be another way in for Thimsy OS.
- *Size:* medium.

**R8. Split decisions from file work in the settings sync**
- *Now:* `NanoEmuSync` already holds mostly pure rules. `NanoSdMove.cpp` mixes steps with root file work.
- *Change:* move the plan ("copy these, change these keys") into shared, tested code; carrying it out goes through R7.
- *Size:* medium.

**R9. Emulator definitions as the only source**
- *Now:* definitions, hotkey profiles, storage tables in code, and launch templates overlap.
- *Change:* add `launch.android`, `actions`, `files` and `storage` to the definitions, with a schema and tests. This is OA-54 and `user_emulators_plan.md`, not new scope.
- *Also helps:* adding an emulator becomes a data change for all three builds.
- *Size:* medium.

### 11.3 For the build

**R10. Build the shared core with Android's NDK**
- `CMakeLists.txt` gains `NANO_PLATFORM=android`.
- `nano/compat` has its own `android/` headers for Linux. In the app, the NDK's real ones must win. Use Android's own media and image decoding rather than Linux's FFmpeg version, where the minimum Android version allows.
- Leave out DRM, `DrasticRunner`, `DrasticGpu3d`, `LibretroRunner`, `FakeJNI`, and the rescue program.

**R11. Platform contract tests**
- One set of tests any platform must pass: a launch returns, a surface can be lost and restored, settings persist, an unsupported action does nothing and says so. Run against host, Linux and the app.

**R12. Feature switches per platform (D-12)**
- *Now:* every platform must answer every `Cap` and define every seam function, even for things it can never do. An unsupported feature is a run-time "false" plus stub functions.
- *Change:* the feature table in 12.3. Features a platform can never have are switched off there, and their stubs are deleted.
- *Also helps:* the firmware and Linux use the same table and lose their stubs too.
- *Order:* the table and generator first, then one feature at a time. The two forms can live side by side.
- *Size:* medium, in many small steps. *Risk:* low per step. The firmware's build must read the same table, so its part follows the `android-surface:` rule.

### 11.4 Not worth doing for this

- Splitting the `NanoMenu` class. It would help readability, but it touches everything and upstream merges depend on it.
- A larger libretro player inside Nano (D-3).
- Porting the Linux shader runner to third-party Android emulators.

### 11.5 Order

R10 → R12 (table and generator) → R5 → R1 → R2 → R4 give a home screen that launches a game. R3 and R6 come next with the overlay. R7 to R9 come with emulator setup. R11 starts with R10 and grows.

## 12. Keeping the launcher up to date with Thimsy OS

**Aim:** a feature added to Thimsy OS reaches the launcher with no separate port. If the launcher cannot support it, the feature is switched off there and has no code in the app.

### 12.1 One tree, no fork

The launcher must not live on a long-running branch of its own. A branch falls behind each day and every catch-up is a merge.

**Decided (D-9):** use a short `android-launcher` branch for the first proof only. Then merge `nano/platform/android` and `android/` into `linux-next`. From then on every change to Nano is built for the launcher in the same pull request. When `linux-next` is merged into `main` (D-13), the launcher goes with it.

### 12.2 What arrives by itself

| Change in Thimsy OS | Reaches the launcher |
|---|---|
| Theme, menu, library, scraper, keyboard, translation, bug fix in shared code | automatically, next build |
| New emulator definition or hotkey profile | automatically, since assets are generated from `mods/` at build. Its Android launch still needs its test row |
| New device in the device list | automatically, if it has an app-side match |
| New row bound to an existing capability or setting | automatically shown or hidden |
| New feature | one on or off entry for each platform, checked by CI. On means it is built for the launcher in the same change |
| New capability or seam of a feature that is on | needs its launcher answer; the build fails without it |
| Feature that is off for the launcher | one line in the table, no code |

### 12.3 Feature switches (D-12)

Two separate questions, answered in two places:

| Question | Answered | Where |
|---|---|---|
| Does this platform have the feature at all? | when it is built | the feature table |
| Can it be used on this device, with this access, right now? | while it runs | `Cap`, settings and the action list (R3), only for features that are on |

Example: Swap is off for the launcher, so none of its code is in the app. Notifications are on, and the run-time answer depends on whether the user gave permission.

**The feature table (Proposed form)** is one file, `nano/features.json`:

```json
{
  "id": "swap",
  "platforms": {
    "firmware": "on",
    "linux": "on",
    "android": { "off": "Android gives apps no control of swap" }
  },
  "caps": ["Swap"],
  "seams": [],
  "sources": ["..."],
  "settings": ["..."],
  "assets": []
}
```

A generator makes from it:
1. a header with one compile-time constant per feature for the platform being built
2. the list of source files for each platform
3. the settings keys and assets that are included
4. the on/off part of the parity table

**How shared code uses it**
- A feature's rows, screens and logic sit in its own files where practical. Off means those files are not compiled.
- Where shared code must mention a feature, it uses a compile-time test, `if constexpr (feature::kSwap)`. An unused branch needs no function to link against, so an off feature needs **no stub**.
- Shared code still never asks which platform it is on, only whether a feature is on.
- Menu rows belong to a feature. Off means the row does not exist, not that it is hidden.

**What catches mistakes**

| Mistake | Caught by |
|---|---|
| New feature without an entry for a platform | generator fails |
| Feature on, but a platform function is missing | link error |
| Shared code uses an off feature without the test | link error |
| `Cap` or seam that belongs to no feature | CI test |
| Off without a reason | CI test |

There is no "not yet" state on `main`. While the launcher is being built for the first time, a feature it will have but does not have yet is off with the reason "planned", and the first release needs none of those left except the items marked "later" in 10.1.

### 12.4 Checks on each pull request

| Check | When |
|---|---|
| Feature table is complete and matches the code | every pull request |
| Launcher compiles for 64-bit ARM | every pull request that touches `nano/`, `libthimsy/`, `mods/emulators`, `mods/hotkeys` or `android/` |
| `platform/android` unit tests on the PC build | same |
| Ratchets: no new shell commands, device paths or SurfaceFlinger types in shared code | same; the existing ratchets already count these |
| Definition schema and launch table | same |
| Android emulator tests | nightly and before a release |

The Host tests workflow takes about an hour today (50 to 72 minutes on recent runs), so the launcher build runs as a separate job beside it, not after it.

### 12.5 Branches (D-13)

- **Target:** `linux-next` is merged into `main`, and all work for the firmware, Linux and the launcher merges there. A shared feature then reaches every platform in one change, with no syncing.
- **Until then:** the firmware is still developed on `nano-144`, and its features reach Linux and the launcher at the sync merges. This is a temporary gap. The launcher build runs on each sync merge so problems show there.
- **Effect on order:** R12 is easiest on `linux-next` before that merge, since each new `nano-144` feature then gets its table entry at the sync.

### 12.6 Parity

**Proposed:** `docs/linux/PARITY.md` gains a **Launcher** column with the same status values. A change to behaviour updates it in the same commit, as the rule already asks for the other two builds.

### 12.7 Definition of done for a Thimsy feature

- Logic is in shared code; platform parts are behind a class or seam.
- It has an on or off entry for every platform, with a reason for each off.
- It works on every platform where it is on, in the same change or set of changes (D-14). Finishing one platform and leaving the others for later is not done.
- Run-time limits, such as a missing permission, have a capability or action answer.
- The parity row covers all builds.
- No launcher-only copy of the feature exists.

### 12.8 Emulators change too

- Launch templates, settings names and menus change with emulator updates.
- Each definition records the versions tested. A newer one still launches, with settings changes held back until its file still has the expected names.
- Later, signed definition updates could ship between launcher releases, using the index planned in `user_emulators_plan.md`. They may change data only, never code.

## 13. Releases, signing and updates

### 13.1 Versions

- **One feature set (D-14).** The firmware, Linux and the launcher are built from the same commit, with the same version number and release notes. The notes say which platforms have each feature, taken from the feature table.
- **Urgent fixes (Proposed):** one platform may ship a fix alone, as a patch number on the same version. It adds no features.
- **Two channels:** Preview, from chosen commits, and Stable.
- Releases are drafted for the owner to publish, as today.

### 13.2 Signing

- One launcher key, made once, kept with the other Thimsy keys outside git, with a second backup. **If it is lost, no installed launcher can ever be updated.**
- The key exists before the first public APK. Test builds use another key and another package id, so both can be installed.
- **ScreenScraper credentials (D-16):** `nano/gen_ss_creds.py` makes the same hidden header for the app as for the OS builds. They are added only when the owner's release is built, never committed and never in pull request builds.
- CI makes unsigned or test-signed builds. The release key does not go into pull request jobs.

### 13.3 Distribution

- **Decided (D-21):** GitHub releases, which also work with Obtainium. F-Droid later, if its build rules fit. Not Google Play: All files access and Accessibility both need Google's approval there.
- **Android developer verification.** Google now requires a verified developer for app installs on certified devices. Reports say the first phase began on 30 September 2026 in Brazil, Indonesia, Singapore and Thailand for certain stores, with a global rollout in 2027. Installs over USB, and a longer "advanced" path, stay possible. A free tier is reported to cover only 20 devices. These are press reports; confirm on Google's own pages. It probably means registering `org.thimsy.launcher` and its signing key under the owner's verified identity. The owner does this personally, after reading Google's terms, before the global rollout. The same rule may apply to SeedlessDS, Joey64 and YabaSanshiro 2 when users install them on ordinary Android.
- The Nano code includes a Japanese dictionary table under the GPL, so an APK that contains it is distributed under the GPL with complete source. The release publishes its exact source.

### 13.4 Updating on the device

- System Update becomes **Launcher Update**. It uses the existing Updater seam: check, download, verify hash and signature, hand to Android.
- Android may allow an app to update itself without a prompt in some conditions. Treat the prompt as normal. Check (C10).
- Never update during a game or a file move.
- Settings and library formats only move forward, with a version number. Android does not install an older version over a newer one, so the previous settings file is kept and a fix is released as a newer version.
- After an update, check Accessibility and other access, and say if something was turned off.

### 13.5 Setup from a computer (D-25)

The Thimsy installer gains a path for ordinary Android: **Keep my Android and add Thimsy Launcher**.

1. The user turns on USB debugging and accepts the computer on the device.
2. The installer checks the Android version (11 or newer) and shows what it will do.
3. It installs the launcher, then sets what the user agreed to: home app, file access, Accessibility, notifications.
4. It can install the chosen emulators, from the same list and with the same checks as on the device (8.2). A copy already installed is never replaced.
5. It reads each setting back, reports what did not take, and leaves that step to the setup on the device.

Rules:
- It never unlocks, roots or flashes on this path. This path must be kept apart from the ones that install Thimsy OS, so a wrong choice cannot wipe a device.
- It says that USB debugging can be turned off afterwards.
- Setup on the device still works fully by itself, since many users have no computer.
- Which permissions can be set over USB varies by maker and version. Check (C16).

The earlier plan has a first sketch of this path in `android_launcher_plan.md`.

### 13.6 Working with other Thimsy versions

- The card is shared by devices on different versions. A newer format must still be readable by the older one, or be written beside the old file. `LIBRARY-FORMAT.md` already sets these rules; the launcher joins its tests.
- Unknown data is kept, never dropped.

## 14. Testing

| Layer | Covers |
|---|---|
| Shared unit tests (exist, 131 listed test files) | rules, parsing, stores |
| Host scenarios (exist) | whole screens without a device |
| New: "stay alive" host mode | launch and return, surface lost, access changing in a menu |
| `platform/android` tests | actions list, settings table, intents, storage rules |
| Card round trip | written by the launcher, read by firmware and Linux code, and the other way |
| Android emulator images | home role, permissions, a stub emulator app that records its launch, overlay window, upgrade from the last release |
| Real devices | everything in section 16 |

**Save safety tests come before any feature that writes to an emulator:** full card, card pulled midway, unreadable file, changed on both sides, emulator running, access lost midway. In each, the original file must survive.

**Measured before and after each refactor:** frame time, start time, input delay, memory.

## 15. Order of work

Each stage ends with something to try and a go or no-go.

| Stage | Contents | Done when |
|---|---|---|
| **0. Device checks** | small test app, no Nano | section 16's first group is answered |
| **1. Proof** | R10, R12 table and generator, R5, first parts of R1, R2 and R4; ES-DE theme in an APK | home screen by controller, launches a RetroArch game, returns 50 times without a leak |
| **2. Into `linux-next`** | clean-up, CI job, feature entries for everything, contract tests | the launcher builds on every pull request |
| **3. First usable launcher** | library, scraper, setup, launch table, Applications, settings, updates, XMB and DSi themes | usable daily as home on two device models |
| **4. Over a game** | R3, R6, overlay, RetroArch actions, hotkeys, Button Map, command receiver and settings import in SeedlessDS, Joey64 and YabaSanshiro 2 | save, load and pause work in RetroArch by menu and by combo |
| **5. Emulator setup** | R7 to R9, installs, settings with Undo, cards, setup over USB from the Thimsy installer | a card moves between Thimsy OS and the launcher with nothing lost; the installer sets up a new device over USB |
| **6. Root** | helper, key presses, force close, private files, controller service, freezing | ABXY Swap works in any emulator |
| **7. More** | media, second screen | |

The first public release comes after stage 5. Setup over USB (D-25) and the emulators it installs are part of stage 5, so an earlier public release is no longer possible; private test builds are. No time estimates are given: stage 1 will show how hard R1 and R4 really are.

## 16. Checks on a device

**First group: decide the design**

| # | Check | If it fails |
|---|---|---|
| C1 | RetroArch, both builds: which config it uses, whether a launch without a config path uses it, whether we can reach it, whether Network Commands is off by default, whether it answers status, pause, save state and shader commands from another app | RetroArch actions need root |
| C2 | Accessibility and Display over other apps on a sideloaded app, Android 13 to 16 | setup text, or USB install |
| C3 | Which buttons the Accessibility service sees on each device, the function button included, and L2 and R2 | another button or combo |
| C4 | Each emulator starts a game from an ordinary app, and can read the file | its row says what the user must do |
| C5 | The overlay over a game takes controller input and gives it back; whether the emulator pauses itself | Home-only Quick Menu on that device |
| C6 | Dolphin's folder can be picked and written by another app, survives restart and update, and Dolphin keeps the change | checklist for Dolphin |

**Second group: before the stage that needs them**

| # | Check | Stage |
|---|---|---|
| C7 | Whether an app can tell that another app is closed | 5 |
| C8 | PPSSPP, Flycast, ARMSX2, ScummVM, M64Plus FZ with a card folder | 5 |
| C9 | Memory with two Nano processes on a 3 or 4 GB device | 1, 4 |
| C10 | Self-update with and without a prompt | 3 |
| C11 | Android ends the launcher during a long game; the return is clean | 1 |
| C14 | RetroArch: each Game function by command on the released version | 4 |
| C15 | A fixed-length rewind by command or key press | 4 |
| C16 | Over USB, on each test device: set the home app, file access, Accessibility and notifications, and whether they last after a restart | 5 |
| C12 | Menu tapping: Save State in Dolphin | 4 |
| C13 | Root: key presses, controller grab and virtual controller, and recovery when the helper is killed | 6 |

## 17. Open questions

All 18 questions were answered on 2026-12-22 and are D-9 to D-26 in section 2.1.

Still needed from the owner:
- the two stock devices for testing, with model and Android version (D-11)
- review of the design documents in `docs/android-launcher/`, one for each pull request (AL-01 to AL-30), before their code is written

The items in 2.3 are proposals that were discussed but not confirmed one by one.

## 18. Risks

| Risk | Effect | What limits it |
|---|---|---|
| Someone loses saves | the worst outcome | section 9 safeguards; safety tests first; nothing automatic at first |
| R1 or R4 is much larger than it looks | proof stalls | stage 1 is a go or no-go |
| A refactor slows or breaks Thimsy OS | hurts the main product | small steps, unchanged behaviour, measured |
| The launcher drifts from Thimsy OS | double work for ever | section 12: one tree, one build per pull request, no logic in Kotlin |
| Extra work on every Thimsy feature | slows the main product | one table entry when a feature is off, no stubs; shared code does most of the work when it is on |
| Google tightens Accessibility or sideloading | hotkeys or installs break | works without Accessibility; USB install; verification |
| Users do not turn on Network Commands | RetroArch actions missing | checked at setup, clear step, hidden until it answers |
| Many device and emulator versions | endless bug reports | tested list; Access & Features can be exported for a report without personal data |
| Theme assets may need to change later | rework | each theme's assets stay in their own folder, so they can be swapped without code changes; files the launcher does not use, such as boot logos, are left out |
| Signing key lost or leaked | no updates, or false ones | two backups, never in CI for pull requests |
