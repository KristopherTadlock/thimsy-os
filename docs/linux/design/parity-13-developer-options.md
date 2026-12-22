# Linux: developer options (Stay Awake While Charging, Show Touches, Pointer Location)
> Design only. Part of the Linux parity plan of 2026-12-20 (plan item 13 of 20). No code in this PR yet.

## Problem

On Android, System > Developer Options has three rows a player uses: Stay Awake While Charging, Show Touches and Pointer Location. On Linux the whole Developer Options category is empty, so the category itself does not show. With a charger in, the ARC-D and ARC-S still sleep at the menu's Screen timeout, and touches on the ARC-D's panel leave no mark, at the home or over a game.

Evidence on linux-next 6355ac24:

- The rows are shared Nano code. `nano/NanoMenuSettingsTree.cpp:747-753` (`sys_dev_options`): `stay_awake` (global `stay_on_while_plugged_in`, default `0`), `show_touches` (system `show_touches`), `pointer_location` (system `pointer_location`). The XMB copies are `nano/NanoMenuPS3Menu.cpp:10240-10242`, where Stay Awake writes `0:Off,7:On`, while the Settings tree's toggle writes `1` (`nano/NanoSettingRows.h:44-48`, `toggleValues`) and reads only `1` or `true` as on (`:52-55`, `toggleIsOn`).
- No Linux fragment supports the keys. `nano/platform/linux/Settings.cpp:239-240` and `:281-282` include `settings.d/idle.inc` and `settings.d/touchviz.inc` by `__has_include`, and neither file exists. A key with no row reads as unsupported and the row hides (`settingsNodeShown` and `ps3BindingSupported`).
- The caps exist but gate nothing and are always false. `nano/platform/linux/Capabilities.cpp:161` `Cap::StayAwake` is `marker("stay-awake")`; `:159` `Cap::TouchViz` is `deviceFlag("touch")` and `marker("touch-viz")`. No package installs either marker. No Nano code reads either cap.
- The idle timer on Linux is Nano's own. `nano/NanoMenuInput.cpp:1005` `NanoMenu::idleSleepTick` runs the Screen timeout through `nano/NanoIdlePolicy.h` (`pauseTimer`). Nothing in `idleSleepTick` reads `stay_on_while_plugged_in`. Over a game the screen never times out on Linux (DECISIONS OA-82 Q1, W37-screen-1 at `docs/linux/DECISIONS.md:1624`).
- `nano/platform/linux/tests/settings_sys_test.cpp:218-237` (`AndroidOnlyRowsStayHidden`) installs the `touch-viz`, `usb-debugging` and `stay-awake` markers and asserts that these rows stay hidden. That test pins CU-W40-C9-2 (`DECISIONS.md:1737`), which recorded Developer Options as Android-only. FEATURE-GAPS S-21 says "Not planned".

What Android does (nano-144 614ef51b, `patches/thimsy/0001-thimsy.patch`):

- Stay Awake. The row is AOSP's own setting. PowerManagerService honours it wherever it runs the timeout: the resident overlay and an app in front. Nano's own-timer home does not read it: Android's `NanoIdlePolicy.h` (patch lines 46054-46190) has no such input, and Android's `idleSleepTick` reads only `screen_off_timeout`. The only reads of the key in the patch are the two row definitions (lines 77274 and 91544). That home publishes `sys.gammaos.nano.own_timeout`, and PowerManagerService pins the panel for it (`GammaosNanoScreenPin`), so the framework's stay-on rule cannot act there either.
- Show Touches and Pointer Location. The framework's input pointer controller draws both above every window, games and apps included, on the display being touched. nano-144 changes nothing about that: the patch only adds the rows (lines 77275-77276). Pointer Location's top bar stays on screen for as long as the setting is on, and its trails stay until the next touch.

Owner decision (2026-12-20): "Show all three". This reverses CU-W40-C9-2 for these three rows; the DECISIONS entry this PR adds records the reversal. Every other question below follows the rule "same as Android" (`DECISIONS-2026-12-20.md`).

## Goal

Stay Awake While Charging, Show Touches and Pointer Location show on Linux where they can work and do what they do on Android, including touches drawn over a running game.

## Scope

- Stay Awake While Charging on both builds, in the shared idle policy (OA-83 OQ-IDLE).
- Show Touches and Pointer Location on Linux, drawn by Nano at the home, in Nano's menus and over a running game.
- `settings.d/idle.inc`, `settings.d/touchviz.inc`, the `stay-awake` and `touch-viz` markers, and their tests.
- One shared fix: the Settings tree's Stay Awake toggle stores `7` for on, as the XMB row does.
- Docs: FEATURE-GAPS S-21, PARITY rows, a DECISIONS entry recording the reversal of CU-W40-C9-2 for these three rows.

## Not in scope

- The three animation scales (`transition_animation_scale` and the others). Nano draws its own animations; they stay hidden as CU-W40-C9-2 says.
- USB Debugging and Wireless Debugging: plan item 14.
- Screen Saver (`Cap::ScreenSaver`, OQ-IDLE's Cube check).

## Proposed fix

### 1. Stay Awake While Charging (shared, both builds)

OA-83 OQ-IDLE (owner, 2026-12-07) already decided that "Stay Awake While Charging works in the shared idle policy on both builds". That makes Nano's own timer do what PowerManagerService already does for the resident overlay on Android, so both builds and both kinds of home answer the same way.

- `nano/NanoIdlePolicy.h`: `MenuState` gains `bool stayAwakeOnPower` with the comment "Stay Awake While Charging is on and outside power is in". `pauseTimer` returns true when it is set, so the timer waits and counts again from the moment the charger goes, the same way a finished game restarts it. `holdScreen` does not change: the overlay case is PowerManagerService's on Android, which already honours the setting, and over a game the screen never times out on Linux (OA-82 Q1).
- A new pure helper in the same header: `inline bool stayAwakeSettingOn(const std::string& v)` returns true for any value other than empty and `0`. That covers Android's bit mask (`1`, `2`, `4`, `7`) and Linux's stored value.
- `nano/NanoMenuInput.cpp` `idleSleepTick`: the 15 s worker that reads `screen_off_timeout` (lines 1035-1044) also reads `readSettingValue(SettingSource::kGlobal, "stay_on_while_plugged_in", "0")` into a new atomic `mStayAwakeSetting`. Outside power is `nanoplat::get().power->externalPower()` (`nano/NanoPlatform.h:327`), read at most once a second and cached, since it is a sysfs read. `st.stayAwakeOnPower = mStayAwakeSetting && externalPowerCached`.
- A change from Nano's own row applies at once: the toggle's write path also stores the new value in `mStayAwakeSetting`.
- `nano/NanoSettingRows.h` `toggleValues`: `stay_on_while_plugged_in` stores `{"7", "0"}`, as the XMB row does. Today the tree stores `1`, which Android reads as "AC only". `toggleIsOn` reads any value but `0` and empty as on for this key.
- Linux keeps the setting in a property. New file `nano/platform/linux/settings.d/idle.inc`:
  `THIMSY_SETTING_IF(StayAwake, Global, "stay_on_while_plugged_in", "persist.thimsy.power.stay_awake", AsIs)`.
- No thimsy-session module. On Linux the only idle timer is Nano's home (OA-82 Q1, W37-screen-1), so a session module would add a second owner of the same rule.
- Marker: `linux/package/thimsy-nano/thimsy-nano.mk` installs `/usr/share/thimsy/features/stay-awake`, next to `led-follow` (line 103), since the code that acts is Nano's.
- The change to `NanoIdlePolicy.h`, `NanoMenuInput.cpp` and `NanoSettingRows.h` is shared code, so the commit carries the `android-surface:` line and is flagged for a nano-144 pull request after merge (OA-72, OA-73).

### 2. Show Touches and Pointer Location (Linux)

- Linux keys. New file `settings.d/touchviz.inc`:
  `THIMSY_SETTING_IF(TouchViz, System, "show_touches", "persist.thimsy.touch.show", AsIs)` and
  `THIMSY_SETTING_IF(TouchViz, System, "pointer_location", "persist.thimsy.touch.pointer", AsIs)`.
- Who draws. On Android the framework draws both, so Nano must never draw them there. A new seam, `nano/platform/seams/TouchViz.h`, with one function `bool nanoseam::touchviz::nanoDraws()`: firmware `false`, Linux `true`, host settable for tests. Shared code calls it; no platform `#ifdef` in Nano. Register it in `platform/seams/README.md` and the nano-tree source lists.
- A new pure model, `nano/NanoTouchViz.h`: per contact slot, the last position in panel pixels, down or up, the down time and a short trail. Pointer Location keeps the last 64 points per slot and keeps them after lift until the next touch-down, as Android does; Show Touches keeps only the current point, with a 250 ms fade after lift. The model also formats Pointer Location's bar text: `P: n / m`, `X`, `Y`, `Xv`, `Yv`, `Prs` and `Size`. Velocity is computed from the last 100 ms of points. No GL, so the unit test links it alone.
- Input at the home and in menus. Nano already reads the touchscreen's `ABS_MT_*` events (`NanoMenuInput.cpp:3552-3630`, `touchResync` at `:1929`). Those reads feed the model too, in panel coordinates after the existing touch mounting, so the dots land under the finger in every rotation.
- Drawing at the home and in menus. One function, `NanoMenu::touchVizFrame()`, called last in the frame on the home and in the overlay instance while its menu is shown, so the dots sit above every menu. Show Touches draws a 24 dp white disc at 60% opacity per contact. Pointer Location draws a 1 px crosshair through each contact, the trail as a polyline, and the text bar across the top in the theme's small font. Both use the existing quad and text helpers.
- Over a running game (Android draws there, so Linux does too). The parked overlay already presents frames over a running game without pausing it or taking its input: `bannerParkedTick` (`nano/NanoMenuRender.cpp:5922-5946`) draws into the overlay layer and the plane hook shows it on the game's spare plane (CU-W40-D3-4). This PR adds `NanoMenu::touchVizParkedTick()`, called next to `bannerParkedTick` (`nano/NanoMenu.cpp:4159`), only in overlay mode while not shown, and only when either setting is on:
  - The parked overlay opens the touchscreen's event node read-only, without `EVIOCGRAB`, so the game still gets every event (an evdev node delivers each event to every reader that has not grabbed it). padd grabs only the pad sources its spec picks (`linux/src/thimsy-padd/src/main.cpp:507-510`); device check 7 confirms the touchscreen is not one of them.
  - The parked wait adds that fd to what it waits on, so a touch wakes it at once instead of at the 250 ms tick.
  - Show Touches: the layer is shown while a contact is down and through the 250 ms fade, then released. Pointer Location: the layer stays shown for as long as the setting is on, because Android's bar stays on screen too.
  - Draws are capped at 30 per second over a game, overlay.md 7.3's cap for a running game, the same cap plan item 8 uses for its bar.
  - The banner and the touch layer share one parked frame: `touchVizParkedTick` draws the banner (when up) and then the dots into the same buffer, so neither hides the other.
- Values reach Nano at start and on change: `touchVizFrame` reads two atomics, refreshed by the same 15 s worker as Stay Awake and set at once by the toggle's write.
- Gate. `Cap::TouchViz` already needs `ro.thimsy.device.touch`, which `libthimsy/tools/thimsy-prop.cpp:295` sets only when `touch.present` is true. The ARC-S's `device.json` has `"present": false`, so both rows hide there.
- Marker: `thimsy-nano.mk` installs `/usr/share/thimsy/features/touch-viz`.

### 3. The test that pins the old decision

`settings_sys_test.cpp`'s `AndroidOnlyRowsStayHidden` is split. The animation scales, `low_power`, `zen_mode`, `location_mode` and Deep Sleep stay in it; `adb_enabled` and `adb_wifi_enabled` stay until plan item 14 moves them. `stay_on_while_plugged_in`, `show_touches` and `pointer_location` move to a new test that expects them supported only with their markers (and, for the touch rows, the device flag).

## Dependencies

- Plan item 6 (Hide rows that have no Linux backend): no overlap in rows, but both edit `settings_sys_test.cpp`, so whichever lands second rebases.
- Plan item 8 (Volume and brightness bar over a game) changes the parked wait to wake on store changes. This PR adds the touchscreen fd to the same wait; whichever lands second merges the two.
- Plan item 14 (USB debugging) shares the Developer Options category and edits the same test. A debug shell over a computer's cable lasts longer with Stay Awake on.
- Plan item 17 (SeedlessDS on Linux): DS games are touch games, so they are the main case for dots over a game on the ARC-D.
- Plan item 18 (Web browser): the browser runs as an app over which the parked overlay draws, like a game.
- Plan item 19 (Keep Running in Background): a game kept in the background has no plane in front; the parked touch layer follows the overlay instance of the game in front only.
- Plan item 20 (Per-app Screen Orientation): the dots over a game must follow the rotated output. The parked frame uses the same rotation the overlay layer gets for that app.
- Open PRs: none carry these files. #110-#113 (SYNC54) touch `NanoMenuInput.cpp` and `NanoMenuSettingsTree.cpp`; this PR rebases on whatever of SYNC54 has merged.

## Risks

- A device left on a charger at the home never sleeps. That is the setting's purpose.
- `externalPower()` also reads true at a charge limit (`NanoPlatform.h:325`). That matches "plugged in" on Android and is intended.
- Pointer Location over a game keeps the plane shown for the whole game. On the ARC that turns a legacy-flip game's flips into atomic commits carrying the plane and vsyncs a game with vsync off (overlay.md 2A.4). That cost is the setting's, as Android's pointer layer costs a composite; it is off by default. Measure frame times on the ARC-D with it on.
- A second reader of the touchscreen during a game. Reading without a grab takes nothing from the game; a game that grabs the touchscreen itself would starve the dots, which is acceptable and logged once.
- The Android change is a behaviour change at nano-144's own-timer home (Stay Awake starts holding Nano's timer). It is what OQ-IDLE decided; it needs a Cube check.
- Touch mounting on the ARC-D is still a guess (`device.json` notes `/touch`). If the dots land in the wrong place, the bug is in the mounting, which this item makes visible rather than causes.

## Testing

### Host

- `nano/test/unit/NanoIdlePolicy_test.cpp`: `pauseTimer` is true with `stayAwakeOnPower` and false without; `stayAwakeSettingOn` for `""`, `0`, `1`, `2`, `7`, `true`.
- `nano/test/unit/NanoSettingRows_test.cpp`: `toggleValues("stay_on_while_plugged_in", "0")` is `{"7", "0"}`; `toggleIsOn` reads `1` and `7` as on.
- New `nano/test/unit/NanoTouchViz_test.cpp` (registered with the other unit tests): contacts down and up, the fade, trails kept after lift until the next down, trail length capped at 64, velocity from timed points, the bar text for one and two contacts, the layer-shown rule (Show Touches only while down or fading; Pointer Location always).
- `nano/platform/linux/tests/settings_sys_test.cpp`: the split described in section 3.
- New `nano/platform/linux/tests/settings_idle_test.cpp` and `settings_touchviz_test.cpp`, registered by `tests/mk.d/idle.mk` and `tests/mk.d/touchviz.mk`: each key maps to its property, is unsupported without the marker, and the touch rows are unsupported without `ro.thimsy.device.touch` even with the marker.
- The headless runner's parked-overlay test (the one that covers `bannerParkedTick`) gains a case: with Show Touches on and a fake touch, one parked frame is presented and the layer is released after the fade.
- `settings_reg_nano_test` stays green; `tools/nano-tree/tests/test_registries.py` passes with the new seam registered.
- `linux/tests/test_packages.py`: thimsy-nano installs both markers.

### Device (RG ARC-D / ARC-S)

1. ARC-D, home, Screen timeout 30 s, Stay Awake off, charger in: the screen dims and sleeps at 30 s.
2. Turn Stay Awake on: with the charger in, the home stays lit for 5 minutes. Pull the charger: it sleeps 30 s later, not at once.
3. Same with a computer's USB cable instead of a charger.
4. ARC-D: Show Touches on; touch the panel at the home in each Screen Orientation choice; the disc is under the finger and fades after lift.
5. Pointer Location on; drag two fingers; two trails and the bar's `P: 2 / 2` and coordinates update; the trails stay after lift until the next touch.
6. Start a DS game (melonDS DS until plan item 17 lands) with Show Touches on: discs show over the game while touching, the game still takes the touches, and its frame time stays within overlay.md 7.1's targets.
7. Same game with Pointer Location on: the bar stays at the top for the whole game; record the frame time. `cat /proc/bus/input/devices` and padd's log show the touchscreen is not grabbed.
8. Open the Quick Menu over a game and touch: dots show over the menu.
9. ARC-S: Developer Options shows Stay Awake only; Show Touches and Pointer Location are absent.
10. Reboot: all three values are kept.

## Acceptance criteria

- [ ] `settings.d/idle.inc` and `settings.d/touchviz.inc` exist with the rows above, gated by `StayAwake` and `TouchViz`.
- [ ] `NanoIdlePolicy.h` has `stayAwakeOnPower` in `pauseTimer`, and `idleSleepTick` sets it from the setting and `externalPower()`.
- [ ] The Settings tree's Stay Awake toggle stores `7` and `0`.
- [ ] `nanoseam::touchviz::nanoDraws()` exists with firmware `false` and Linux `true`; no Nano drawing of touches on the firmware build.
- [ ] `touchVizParkedTick` draws over a running game without a grab, wakes on touch, and caps at 30 draws a second.
- [ ] thimsy-nano installs the `stay-awake` and `touch-viz` markers.
- [ ] `AndroidOnlyRowsStayHidden` no longer lists the three keys; new tests cover them.
- [ ] DECISIONS records the owner's "Show all three" (2026-12-20) and its reversal of CU-W40-C9-2 for these rows; FEATURE-GAPS S-21 and PARITY updated.
- [ ] The shared commit carries the `android-surface:` line and a nano-144 follow-up is listed in TODO.md.
- [ ] Host suites pass (`tests/run.sh cxx`, `tests/run.sh linux`, `tests/run.sh nano`); device checks 1-10 recorded.

## Success criteria

- On the ARC-D and ARC-S, a player who turns on Stay Awake While Charging keeps the home lit while charging, as on Android.
- On the ARC-D, Show Touches and Pointer Location show touches at the home, in Nano's menus and over a running game, as on Android.
- On the ARC-S, no touch row appears.
- On Android, Stay Awake now also holds the own-timer home's timer.

## Open questions

- Settled (owner, 2026-12-20): "Show all three". All three rows show on Linux; this reverses CU-W40-C9-2 for them, and the DECISIONS entry records the reversal.
- Settled (owner, 2026-12-20): same as Android. Touches show over a running game, as the framework draws them on Android; on Linux the parked overlay draws them (section 2).
- Settled (owner, 2026-12-07, OA-83 OQ-IDLE): Stay Awake holds Nano's own timer on both builds, so the nano-144 half ships too, after a Cube check.

None open.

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

---
Draft for review: this PR holds only the design doc at `docs/linux/design/parity-13-developer-options.md`. Implementation follows once the design is agreed.

---
_Generated by [Claude Code](https://claude.ai/code)_