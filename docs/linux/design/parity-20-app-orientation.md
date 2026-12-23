# Linux: per-app Screen Orientation
> Implemented in #141 (DECISIONS.md ORIENT-APP-1 and on); device checks pending. Part of the Linux parity plan of 2026-12-20 (plan item 20 of 21).

> **Owner decisions, 2026-12-20.** Build per-app Screen Orientation (item 7). Round 2: the Quick Menu's orientation row over a ROM game must rotate ROM games, on both Android and Linux; the Android side is a separate nano-144 change, described here (Q8). Programs that only rotate at launch are turned live in the display layer (the plane hook), accepting per-frame GPU work for those programs only, measured on the device and listed as a risk (Q9).

## Problem

On Android, an app's options have Screen Orientation (Default, Auto, Landscape, Landscape (reverse), Portrait, Portrait (reverse)), and the Quick Menu over an app has the same list under Display. The system turns the screen to that orientation whenever the app is in front, and the app lays itself out for it. Settings > Display also has Force Orientation, which forces every app. On Linux the rows show (until plan item 6 hides them) and nothing reads what they write: every game and app is drawn upright in landscape, turned for the panel by the rotation contract (`docs/linux/overlay.md` 3.3).

Android's behaviour, read from the shared code on linux-next 6355ac24 and from nano-144's patch:

- **Storage.** `appOrientSet` (`nano/NanoMenuOverlay.cpp:3446`) writes `{"version":1,"apps":{<package>:<token>}}` to `/data/system/nano_app_orient.json` (`appOrientSave`, `:3411`); "Default" erases the entry. `appOrientGet` (`:3437`) reloads when the file's mtime changes.
- **The token.** `orientationTick` (`:4444`) runs about every 0.5 s in the home and in the parked overlay and publishes one token to `sys.gammaos.nano.force_orientation`, only when it changes (`:4543-4547`):
  1. the home or the overlay in front: Nano's own Screen Orientation, `persist.gammaos.nano.orientation` (default `landscape`) (`:4524`);
  2. else Force Orientation (`persist.gammaos.nano.orient_mode`: `force_landscape`, `force_portrait`, `force_rev_landscape`, `force_rev_portrait`) (`:4514-4520`, `:4526`);
  3. else the per-app entry of `sys.gammaos.nano.launched_pkg`, or `none` (follow the app's own request) when it has none (`:4533-4539`);
  4. with `launched_pkg` empty, Nano's own Screen Orientation again (`:4536`).
  A token of `auto` also turns `accelerometer_rotation` on.
- **Enforcement.** WindowManagerService's `nanoScreenOrientation` maps a token to `SCREEN_ORIENTATION_LANDSCAPE` and the other fixed values, and `none`, `auto` or unset to `UNSPECIFIED` (patch `patches/thimsy/0001-thimsy.patch:282791`). The app gets a configuration change and lays out for the new shape; nothing is restarted.
- **When.** Live: a change in the Quick Menu (`QA_APP_ORIENT_SET`, `NanoMenuPS3Menu.cpp:7485-7496`) clears the last token, and the app turns once the overlay hides.
- **ROM games are left out.** `launched_pkg` is written only by app launches (`launchInstalledApp`, `nano/NanoMenuXmb.cpp:3989-3993`), not by ROM launches, which write `launch_app` only (`:4693-4696`, `com.retroarch.aarch64` for a RetroArch game; the emulator's package for a standalone). So a ROM game runs in Nano's own Screen Orientation (rule 4). The Quick Menu's row over a ROM game shows (`quickAppBehind`, `NanoMenuPS3Menu.cpp:2086-2097`), preselects nothing (`buildAppOrientSubmenu`, `:3006`) and does nothing (`if (lp[0])` at `:7495`). The owner wants it to work (Q8).

Linux on linux-next 6355ac24:

- Nothing reads `nano_app_orient.json`, `force_orientation` or `orient_mode`. `settings.d/orientation-home.inc` keeps Force Orientation unsupported; `Settings.cpp:57` leaves `orient_mode` out.
- CU-W40-D4-2 made Screen Orientation turn Nano's home only (`nano/platform/linux/display/DisplayKms.cpp:195-207`; `canvasturn::homeTurnFor`, `nano/NanoCanvasTurn.h:69`). CU-W40-D2-7 decided games turn by their own settings; the owner reversed that (item 7).
- The launch's turn has one source: `launchRotation` (`nano/platform/linux/Launcher.cpp:1119-1123`: 0 on a monitor, else the panel's), used for RetroArch's `video_rotation` (`:1108-1115`), launch.json's `rotation` (passed on as `THIMSY_PANEL_ROTATION`) and a config rotation (`applyRotationSettings`, `:632`). launch.json also carries the definition's `package` (`:1212`).
- Rotation modes in `mods/emulators/*.json`: `none` (RetroArch, turned by `video_rotation`), `sdl` (DraStic, Flycast, Mupen64Plus, PPSSPP, PortMaster), `config` (ScummVM, read at start), and `hook` for ports whose SDL cannot be replaced (the plane hook's turned copy, `linux/src/libthimsy-plane/src/core/turn.h`, called at each flip from `src/shell/hook.c:350`). The `config` and `hook` programs only take their turn at launch.
- OA-69 Q12: the owner finds per-frame GPU rotation inefficient and wants a display path with no GPU work per frame.
- The ARC-D and the ARC-S share the portrait 480x640 panel, `rotation: 90` (`linux/board/rk3566/devices/anbernic-rg-arc-{d,s}.json`).

## Goal

Both builds resolve the same token, for apps and for ROM games, from the same files and keys. Linux shows each game and app turned by it, with no GPU work per frame wherever the program turns in its own last pass, and turns every program live from the Quick Menu, at the cost of one GPU copy a frame only for the programs that cannot turn themselves while running.

## Scope

- A shared, pure token resolver taken out of `orientationTick`, with the ROM-game rule, used by both builds.
- The nano-144 change that makes the Quick Menu row work over ROM games on Android (a separate PR on nano-144, described in section 2).
- The Linux launch turn: panel rotation plus the token's turn, into every reader of `launchRotation`.
- Force Orientation shown on Linux.
- The overlay's Quick Menu at Nano's own Screen Orientation, as on Android.
- Live changes over a running program: RetroArch, Thimsy's SDL programs, and the plane hook's live turn for the rest.
- `Cap::AppOrientation` true on Linux; docs.

## Not in scope

- Auto (the accelerometer): the ARC has none (item 2). *As built:* Auto takes the accelerometer's turn at the launch and at a Quick Menu change (IIO-ACCEL); following the sensor while a program runs stays out (PA-246).
- A monitor: never turned, as Android forces nothing on a TV.
- A per-game (per-ROM) orientation: the setting is per package on both builds (section 2).
- Dual-Stack and Dual Screen leases (their own turns).

## Proposed fix

### 1. Shared resolver: `nano/NanoOrientToken.h` (new, pure)

`std::string orienttoken::resolve(const Inputs& in, const Lookup& appEntry)` where `Inputs` holds `nanoInFront`, `orientMode`, `nanoSetting`, `launchedPkg`, `appLaunched` (`sys.gammaos.nano.app_launched`) and `launchApp` (`sys.gammaos.nano.launch_app`), and `appEntry(pkg)` returns the stored token or empty. Rules 1 to 3 stay as today. Rule 4 becomes: with `launched_pkg` empty and a ROM game in front (`appLaunched` and `launchApp` set), that package's entry if it has one, else Nano's own Screen Orientation; with no game in front, Nano's own setting. A ROM game with no entry therefore behaves exactly as today. `orienttoken::targetPackage(in)` returns `launchedPkg`, else `launchApp` when `appLaunched`, else empty. `orienttoken::turnFor(token)`: `landscape`, `none`, `auto` and unknown give 0; the others give `canvasturn::homeTurnFor`'s turn. The file loader moves out of `appOrientLoad` into the same header, so the Linux Launcher does not need `NanoMenu`.

### 2. The Android change (a separate nano-144 PR)

All in shared `nano/` files, so it reaches linux-next through the next nano-144 sync; this item's Linux PR carries the identical commit if it lands first, and the sync then brings nothing new.

- `orientationTick` (`NanoMenuOverlay.cpp:4522-4541`): the token comes from `orienttoken::resolve`. For an app, and for the home, it is byte for byte today's; for a ROM game with an entry it is that entry.
- `buildAppOrientSubmenu` (`NanoMenuPS3Menu.cpp:3006`) and `QA_APP_ORIENT_SET` (`:7493-7495`): read `orienttoken::targetPackage` instead of `launched_pkg` alone, so over a ROM game the row preselects and writes the emulator's entry (`com.retroarch.aarch64` for a RetroArch game, `org.ppsspp.ppsspp` for a PPSSPP game). "Default" erases it, which gives the game Nano's own setting again.
- WindowManagerService's `nanoScreenOrientation` and the force path are unchanged: the token is the same kind of value, and RetroArch and the standalone emulators take a configuration change as any app does *(guess: each shipped emulator is checked turning live on an Android device, Android check A1 below)*.
- The key is the emulator's package, the option the owner approved: one entry per emulator, shared by its Applications entry and all its games. Setting Portrait over one RetroArch game turns every RetroArch game until the user picks Default.
- Android tests: `nano/test/unit/NanoOrientToken_test.cpp` runs in nano-144's `check-unit` too.

### 3. The Linux launch turn (`nano/platform/linux/Launcher.cpp`)

- `GameFacts` gains `orientToken`, resolved in `gameFactsNow` with `nanoInFront = false`, `launchedPkg` the app's package for an app launch (empty for a ROM launch), `appLaunched` true, and `launchApp` the plan's package (launch.json's `package`, `:1212`, the same value Android's `launch_app` holds).
- `launchRotation(facts)` becomes `(panelRotation + turnFor(orientToken)) % 360` on the panel, 0 on a monitor. Everything that reads it follows with no new code: RetroArch's `video_rotation`, `THIMSY_PANEL_ROTATION` for Thimsy's SDL and the plane hook, and a config rotation's values.
- The game sees the screen's shape as Android's app does: a turn of 90 or 270 shows a landscape screen; 0 or 180 the panel's own portrait 480x640.

### 4. What it costs per frame at launch

- Turn 0 (one of the two Portrait choices on the ARC): nothing for any program.
- RetroArch, `SDL_Renderer` programs, PPSSPP, ScummVM: the turn is in the last pass they already do: nothing extra.
- Raw-GL windows through Thimsy's SDL: 90 and 270 on Cluster0 with AFBC (check Z5), no GPU pass; 180 on a plane only if VOP2 offers it *(guess: Z0's plane dump)*, else copy (i).
- A `hook` port: the hook's turned copy at 90, 180 and 270 (CU-W40-D4-3), as today.

### 5. The Quick Menu over a game

The Linux overlay's canvas turn becomes the panel's rotation plus `homeTurnFor(nanoSetting)`, independent of the game's turn, so the menu is upright for the user whatever the program's orientation, as Android's rule 1 shows the overlay at Nano's own orientation. `NanoCanvasTurn_test.cpp` gains the combined cases.

### 6. Live changes over a running program

After `appOrientSet`, the overlay works out the new launch turn with the same resolver and, when it changes, sends it as it hides:

- **RetroArch:** a new stdin command from `linux/gpl/patches/retroarch/0006-command-THIMSY_ROTATION.patch` (`THIMSY_ROTATION <0-3>` sets `video_rotation` through `video_driver_set_rotation`), sent through the stage's `ra` verb *(guess: RetroArch 1.22.2 has no such command; the patch's author checks `command.c`)*. No per-frame cost.
- **Thimsy's SDL programs** (`sdl` mode): a `rotation <deg>` message on the hook's `overlay.sock` link; Thimsy's SDL reads it at its next swap (CU-SDL-PATCH-6) and sends `SDL_WINDOWEVENT_SIZE_CHANGED` when the shape changes. No per-frame cost beyond the launch case.
- **Programs that turn only at launch** (`config` mode, today ScummVM; `hook` ports; and Cog, plan item 18, which takes its turn in argv): the plane hook turns their output live (Q9). The overlay sends `turn <delta>` on `overlay.sock`, the delta being the new turn minus the launch turn.
  - `src/core/turn.c` gains a live mode: the program's modes are not swapped again (it keeps the shape it set up at launch); each frame is drawn turned by the delta into the hook's panel-sized scanout buffers and scaled to fit, with black bars, when the turned frame's shape differs from the panel's (a delta of 90 or 270). New pure functions `tp_turn_fit` (the fitted box) and `tp_turn_uv_fit` (the sampling transform with scale), beside `tp_turn_rect` and `tp_turn_uv`.
  - `src/shell/shade_pass.c`'s `tp_turn_frame_locked`, called at each flip (`hook.c:350`), runs whenever the live delta is not 0. For a program that has no turned copy yet, the hook makes the copy's GL context on the game's display at the first turned flip, as the global shader's path does. For a `hook` port the copy's angle becomes its launch turn plus the delta, at no added cost.
  - A delta of 0 (the user picks the launch orientation again, or Default when that equals it) turns the copy off for a `config` program.
  - The next launch passes the new turn at start (section 3), so the copy is gone from then on. The per-frame GPU work is therefore limited to these programs, and to the rest of the session in which the user changed their orientation.
- A change in an app's options at the home applies at its next start, as on Android.

### 7. Rows and settings

- `Cap::AppOrientation` (added by plan item 6): Linux rule `marker("app-orientation")`, installed by thimsy-nano. The Auto choice in each per-app list is shown only with `Cap::Accelerometer`; a stored `auto` takes the session Accel module's turn (`sys.thimsy.accel.turn`) at the launch and at a Quick Menu change, and Landscape (0) while none is published.
- Force Orientation: a `THIMSY_SETTING(Prop, "persist.gammaos.nano.orient_mode", "", AsIs)` row in `settings.d/orientation-home.inc`, shown with `Cap::AppOrientation`.
- `nano_app_orient.json` keeps its path and format, as on Android.

### 8. Touch in a turned game

The ARC-S has no touchscreen. The ARC-D's Goodix reaches a game through SDL, which is told the turn by `THIMSY_PANEL_ROTATION` *(guess: device check 7 confirms Thimsy's SDL turns touch by it)*. Under the hook's live turn, touch keeps the launch turn's mapping until the next launch; recorded in PARITY.

## Dependencies

- Plan item 6 (Hide rows that have no Linux backend): adds `Cap::AppOrientation`.
- The nano-144 PR of section 2 (Android's half of Q8).
- Plan item 4 (Launch from the Quick Menu over a game): its launches use the same `Launcher`.
- Plan item 18 (Web browser): Cog is turned live by the hook.
- Plan item 19 (Keep Running in Background): a resumed game keeps the turn it was launched with, plus any live delta.
- Open PRs: #110-#113 (SYNC54) touch `NanoMenuPS3Menu.cpp` and `NanoMenuOverlay.cpp`; rebase after them. #119 (YabaSanshiro 2) adds a definition that lists its rotation mode.

## Risks

- **Per-frame GPU work for the live turn (Q9).** One GPU copy a frame on the Mali-G52 for a `config` program after a live change, and the turned copy that `hook` ports already pay. OA-69 Q12 records the owner's dislike of per-frame GPU work; the owner accepted it here for these programs only. Device check 6 measures GPU time and frame time with the live turn on ScummVM and on a `hook` port; the result goes in Game Settings' cost line (CU-W40-D4-4) and in PARITY.
- **The letterboxed picture** during a live turn of 90 or 270 on a `config` program: smaller until the next launch.
- **The per-emulator key** turns every game of an emulator; a user who wants one game turned has no per-game choice (not in scope).
- Portrait and Portrait (reverse) may be swapped on the device (CU-W40-D4-2's guess); one fix in `homeTurnFor` covers home and games.
- Rule 4 changes what a ROM game looks like only once its emulator has an entry; with none, both builds behave as today.

## Testing

### Host

- `nano/test/unit/NanoOrientToken_test.cpp` (new, `check-unit`, on both branches): every rule and precedence; a ROM game with and without an entry; `targetPackage`; the loader with bad JSON; `turnFor`; for apps and the home, the same token as the old code for every input combination.
- `nano/platform/linux/tests/launcher_test.cpp`: `launchRotation` for each token on a 90-degree panel and a monitor; a ROM launch uses its package's entry, else Nano's setting; an app launch its own entry.
- `nano/test/unit/NanoCanvasTurn_test.cpp`: the overlay's combined turn.
- `nano/platform/linux/tests/settings_test.cpp` and `capabilities_test.cpp`: the `orient_mode` row; `AppOrientation` true.
- `libthimsy-plane` `make check` (the core, `tests/core_test.c`): `tp_turn_fit` and `tp_turn_uv_fit` for each delta and shape; `make check-shell`: the `turn` and `rotation` messages, the copy on and off with the delta.
- `linux/tests/test_sdl_patch.py`: the size-changed event.
- All through `tests/run.sh cxx` and `tests/run.sh linux`.

### Device (RG ARC-D / ARC-S)

1. PortMaster's GUI, options > Screen Orientation > Portrait: it opens on the panel unturned; `THIMSY_PANEL_ROTATION=0` in its environment.
2. Over a running SNES game, Quick Menu > Display > Screen Orientation > Portrait: the game turns when the menu closes, without restarting; the next SNES game starts portrait; Default returns it to Nano's setting.
3. Nano's Screen Orientation Portrait, then a SNES game with no entry: the game is portrait; the Quick Menu over it is upright.
4. Force Orientation > Force Landscape with the app set to Portrait: landscape.
5. Over ScummVM, Quick Menu > Screen Orientation > Portrait: it turns at once, letterboxed; the next launch is full-screen portrait with no copy.
6. GPU time per frame (`/sys/kernel/debug` Panfrost job times, or the hook's own frame log) and frame time with and without the live turn on ScummVM and on a `hook` port, recorded for the risk above.
7. ARC-D: touch lands where the finger is in a turned SDL program.

Android check A1 (on a nano-144 device, part of the nano-144 PR): over a RetroArch game and a PPSSPP game, the Quick Menu row turns the game when the menu closes, and the next game of that emulator starts turned.

## Acceptance criteria

- [ ] `NanoOrientToken.h` exists with the ROM rule; `orientationTick` uses it with Android's output unchanged for apps and the home (unit test).
- [ ] The nano-144 PR for section 2 is open or merged, with check A1 recorded.
- [ ] `launchRotation` adds the token's turn; all readers follow; tests cover each token and ROM launches.
- [ ] The overlay's turn includes Nano's setting.
- [ ] RetroArch patch 0006, the SDL `rotation` message and the hook's live `turn` exist with tests.
- [ ] `Cap::AppOrientation` is `marker("app-orientation")` on Linux, installed by thimsy-nano; Force Orientation row present; DECISIONS (reversal of CU-W40-D2-7 for orientation, the live turn's per-frame cost), PARITY and FEATURE-GAPS D-6 updated.
- [ ] Device checks 1-7 recorded in TODO.md, check 6 with numbers.

## Success criteria

On an ARC, the user picks Portrait for an app or over a ROM game and it runs portrait, on Android and Linux alike. Changing it from the Quick Menu turns any program at once; only programs that cannot turn themselves while running pay a GPU copy, and only until their next launch.

## Open questions

None. Q8 and Q9 are answered (Round 2).

### The whole plan (Linux parity, 2026-12-20, with the owner's answers)
| Item | PR | Design |
|---|---|---|
| 1 | #122 | Linux: first-boot setup finishes |
| 2 | #123 | Linux: ship the full systems list |
| 3 | #124 | Linux: build the light profile's emulator set in release images, and default only to installed emulators |
| 4 | #125 | Linux: launch games and apps from the Quick Menu over a game |
| 5 | #126 | Linux: power-hold menu at home and over a game |
| 6 | #127 | Linux: rows show only where their backend is in the image |
| 7 | #128 | Linux: Quick Resume for RetroArch games |
| 8 | #129 | Linux: volume and brightness bar over a game |
| 9 | #130 | Linux: the Control Center Screenshot tile |
| 10 | #131 | padd: block analog triggers during hotkey chords, and L2/R2 keys for unmerged axis-only pads |
| 11 | #132 | Linux: Button Map for the Flycast and Mupen64Plus standalones |
| 12 | #133 | Linux: turn on monitor modes and charging sounds; no screen lock sounds, as on Android |
| 13 | #134 | Linux: developer options (Stay Awake While Charging, Show Touches, Pointer Location) |
| 14 | #135 | Linux: USB debugging and the Type-C role switch |
| 15 | #136 | Linux: Black Frame Insertion |
| 16 | #137 | Linux: sharp bilinear set once (owner54), after SYNC54 |
| 17 | #138 | Linux: SeedlessDS as the DS emulator |
| 18 | #139 | Linux: a web browser (WPE WebKit with Cog, with tabs) |
| 19 | #140 | Linux: Keep Running in Background |
| 20 | #141 | Linux: per-app Screen Orientation |
| 21 | #142 | SeedlessDS: port the app's own screens to Linux |

Build order: #122, then #127; #123 with #124; #125; #126; #128; #131 and #132; #129, #133 and #130; #138 (SeedlessDS replaces the interim melonDS DS default), then #142; #139; #140 and #141; #134, #135 and #136; #137 once SYNC54 (#110 to #113) has merged. SeedlessDS's Linux code (#138, #142) lands in the owner's SeedlessDS forks; thimsy-os only packages it.

Low-memory devices (Android's cutoff, MemTotal of 1.3 GB or less; the ARC-S): no browser tabs and no Keep Running; going home closes the app.

Left to open PRs, with no new PR:
- Right-stick calibration after the SYNC54 merge: one added commit in the #110 to #113 stack, in which Linux reports the right-stick axes to the shared code (owner's choice, 2026-12-20). Planned, not pushed yet.
- Saturn (#119), the Linux installer (#115 to #118, #120), the CPU Quick Menu hold and text (#97, #100), auto-rotate (#96).
