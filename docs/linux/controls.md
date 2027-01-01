# Controls on Linux: the parity spec

Date: 2026-11-30. Status: **written, not compiled.** The C++ this spec calls for in thimsy-padd and in Nano's Linux platform is written, with its tests (step W24-controls, the same day; section 11 says what was built and where it departs from this spec). Builds are paused (OA-36), so none of it has been compiled or run, and every device check in section 8 is open. Claims not checked against code or a source are marked *(guess)*, and each one names the device check that settles it (section 8).

**The requirement.** The owner, 2026-11-30, answering `docs/linux/overlay.md` question 14: "The behavior of controls need to be identical between android and linux. Make a best attempt now and we will test later." OA-69 Q14 records it: external pads go through thimsy-padd, so ABXY Swap, the hotkeys and menu blocking apply to every pad, as the controller rule requires. It names this document as the parity spec. The controller rule is the owner's **test 37**: every pad is read by position, and ABXY Swap swaps every pad, emulators included (`TODO.md`:150 on the Android tree; memory note "controller position rule").

**What it covers.** Every control behaviour Android has, with four things for each:

- what Android does;
- what Linux does today;
- the target, which is Android's behaviour unless section 9 says otherwise;
- how Linux gets there.

Section 4 is the design asked for here: external pads through padd.

**Which trees were read.**

- **Android: the build-43 tree,** `thimsy-os-43fix` (branch `test43-fixes`, commit `7dd7349`). It is newer than the nano-144 snapshot in this repository's `patches/` and `nano/`. Only it has:
  - the Hotkey Combo (`NanoHotkeyCombo.h`);
  - gammapad's `RumbleRoute.h`, `DockWake.h` and `InstanceLock.h`;
  - the source-tag test `gammapad/test/InputTransformer_test.cpp`.
- **How Android citations are written:**
  - **P43:N** is line N of that tree's `patches/thimsy/0001-thimsy.patch`.
  - **File.java:N** is line N of the patched AOSP file, as read from the patch's hunk headers.
  - **HOTKEYS.md** means that tree's copy unless a citation says otherwise.
  - **"Base"** marks a fact about GammaOS's own gammapad code. That code is in no local tree, so these facts come from `controller_layout_plan.md` §1.3 (lines 100-108).
- **Linux: `linux-next` at `aa0ba17`.** Line numbers in this document are for that commit. `overlay.md` and OA-69 are on `linux` (`80590ae`) only, so they are cited by section, not line.

---

## 1. The design in one page

```
                       ┌──────────────────────────── thimsy-padd (root, one epoll loop) ───────────────────────────┐
 built-in nodes ──grab─┤ Merger ──> swap, tag ──> "Thimsy Gamepad" (BUS_VIRTUAL 5448:0001, phys thimsy-padd/p1)   ├──> games, Nano
 (device.json)         │                                                                                             │
 external pad A ──grab─┤ (player 1 too, with Merge Controllers on: a member of the same Merger)                    │
 external pad B ──grab─┤ Merger ──> tag ──> "Thimsy Player 2" (the same identity and layout, phys thimsy-padd/p2)   ├──> games
 pads C and D ────grab─┤ Merger ──> tag ──> "Thimsy Player 3" (two pads given one number by hand)                   ├──> games
                       │   │  a player's force feedback ──> that player's own pads                                  │
                       │   └─ player 1's keys ──> Chords (the hotkey layer, overlay.md 5.2/5.3) ──> summon, router   │
                       │      intercept (menu shown): every device silent, player 1 on the tap with a pad record      │
                       └────────────────────────────────────────────────────────────────────────────────────────────┘
 left alone: keyboards, mice, touchscreens, a pad's motion-sensor and touchpad nodes, every uinput device (BUS_VIRTUAL)
```

- **Every gamepad goes through padd.** The built-in pad goes through as today: `device.json`'s sources are merged into `Thimsy Gamepad`.
- **Every player is one device (OA-85).** padd grabs an external pad (`EVIOCGRAB`), hides its node and feeds it, by position, into its player's device: `Thimsy Gamepad` for player 1, `Thimsy Player N` for the others. All have one identity and one layout, so an emulator is bound once, by name (4.2).
- **Player 1 drives the device; the others play:**
  - **ABXY Swap** is player 1's only. When it is on, padd swaps A with B and X with Y on `Thimsy Gamepad`.
  - **The face-button source tag.** `EV_MSC MSC_SERIAL` (1 for a Nintendo print, 2 for an Xbox print) goes before every face button, and every padd device has a phys starting `thimsy-padd/`. With these, Nano's `NanoAbxy` reads each pad by its print, as it does on Android.
  - **The hotkey layer** (`overlay.md` 5.2 and 5.3) and the menus read player 1's pads only, which count as one controller.
  - **Menu blocking.** Intercept silences every device. Held outputs are released and axes centred on each one, and player 1's events go to Nano on the tap.
- **Force feedback** goes to the pads of the player the game addresses (4.4).
- **Motion and touchpads are passed through untouched.** A pad's motion-sensor and touchpad nodes are left alone.
- **Players** (OA-84, OA-85, 4.7 and 4.11): up to 16. The built-in controls are always player 1; with Merge Controllers on (the default) the first external controller is too. Every other takes the lowest free number and keeps it. The **External Controllers** sub-section lists them and changes a number by hand.
- **Keyboards and mice are left alone.** padd never opens them, so they reach the game, the stage and Nano as today.

## 2. Terms

- **Print:** the letter on a button.
- **Position:** where a button sits. Bottom, right, left and top are Xbox A, B, X and Y. Test 37 is about position.
- **Nintendo print:** A on the right, B at the bottom, X at the top, Y on the left. The RG Cube has it. So does the RG ARC for those four letters: its A and B sit as Nintendo's do, and so do its X and Y (`face_layout` `saturn`, `controller_layout_plan.md`:346). Outside RetroArch the ARC's four go by their print, not by position (5.2, CU-ARCD-LABELS-1).
- **Built-in pad:** the nodes `device.json` names, which padd merges into `Thimsy Gamepad`.
- **External pad:** any other gamepad node, from USB or Bluetooth (section 4.1 gives the rule).
- **A player's device:** the uinput pad games read for one player, `Thimsy Gamepad` or `Thimsy Player N` (4.2).
- **Mirror:** until OA-85, padd's uinput copy of one external pad. Where section 3's tables, section 10's questions or section 11's build notes still say mirror, read the player's device; sections 1, 4 and 5 are current.
- **Function button:** the button that starts chords. It is called the Anbernic button on the Cube and the hotkey in `overlay.md`. Which buttons count is section 6.
- **Android "Controller Enable":** `persist.gammaos.gamepad.enable`, which turns on gammapad's virtual pad. It is off by default (`README.md`:586-587), though the owner's test logs show it on in most sessions (`dual_screen_43_plan.md`:102). The table gives Android's behaviour with it on, which is the one test 37 describes. Where it being off matters, the table says so.

---

## 3. The parity table

"Today" means Linux at `aa0ba17`. The last column says how Linux gets to the target. Rows marked **later** are behaviours the target keeps, but not in the first build of this work. Section 7 lists the changes per component.

### 3.1 Devices and identity

| # | Behaviour | Android | Linux today | Target | How Linux gets there |
|---|---|---|---|---|---|
| P-1 | The built-in pad as games see it | `Xbox Wireless Controller` 045e:0b13, phys `gammapad-virtual`, through `Generic.kl` (`README.md`:135-142; `HOTKEYS.md`:218). With gammapad off: `retrogame_joypad` 484b:1101 and its positional `.kl` | `Thimsy Gamepad`, BUS_VIRTUAL 5448:0001, version 1, no phys (`UinputSink.cpp`:27-38; DECISIONS I13). No SDL mapping or RetroArch autoconfig ships for it | One pad identity, mapped by position in every game | Keep I13. Ship its `gamecontrollerdb` line and RetroArch autoconfig file (the IMPLEMENTATION F.2 plan, not done yet). Set phys `thimsy-padd/p1` (UI_SET_PHYS). Question Q12 asked whether to copy Android's Xbox identity instead; OA-76 kept I13 |
| P-2 | An external pad as games see it | gammapad on: merged into the one virtual pad, so its identity is lost. Off: its own device with its own name, id and AOSP `.kl` | Its own kernel node, read directly; padd ignores it (`main.cpp`:152-160; trace `external-pad.golden`) | Its player's device, with one fixed identity, as gammapad's since OA-84 | `Thimsy Player N`, or `Thimsy Gamepad` for player 1 (4.2) |
| P-3 | Which devices are taken | Base gammapad: EV_ABS + EV_KEY with a stick or hat and BTN_A or BTN_GAMEPAD, plus names in `persist.gammaos.gamepad.devices` (`controller_layout_plan.md`:103) | The `device.json` sources only | The same rule as base gammapad. Never a uinput device, keyboard, mouse, motion node or touchpad | The classifier (4.1) |
| P-4 | Source nodes hidden from games | EVIOCGRAB with `hide_source=1` (base) | Built-in: grab and unlink (`main.cpp`:176-181; `EvdevSource.h`:7-11) | Every taken node grabbed and hidden | Unchanged for the built-in pad. External pads the same way, plus a guard for the hot-plug window (4.3) |
| P-5 | Hot-plug | InputReader, and gammapad's rescan | inotify rescan of `/dev/input` (`main.cpp`:346-348), for `device.json` names only | A pad plugged in or paired at any time works within one rescan. A pad that goes releases what it held | The existing inotify rescan takes external pads too (4.6) |
| P-6 | Keyboards and mice | Reach apps unchanged. A keyboard's F10 is not the function button, and an external keyboard's Home stays Home (PWM :2917-2922) | Not touched by padd. The game, or the stage through libinput, reads them | Unchanged | padd never opens them (4.1) |
| P-7 | A game reading `hidraw` behind the pad layer | Not possible for apps | Possible: games run as root with Nano's environment, and nothing sets `SDL_JOYSTICK_HIDAPI=0` (`Launcher.cpp`:130) | No game reads a pad behind padd | `SDL_JOYSTICK_HIDAPI=0` in every game's environment (`overlay.md` 4.4 already has it in the stage's spawn) |

### 3.2 Face buttons and ABXY Swap (test 37)

| # | Behaviour | Android | Linux today | Target | How Linux gets there |
|---|---|---|---|---|---|
| P-8 | Swap off: every pad by position (bottom is A) | The built-in pad (484b:1101 is the Nintendo source) is swapped to position. Other pads pass as reported (`InputTransformer.cpp`:270-272, P43:190629; `GamepadManager.cpp`:1056-1061) | Built-in: `device.json` maps the print to position (ARC: B to SOUTH, A to EAST; `anbernic-rg-arc-d.json`). External pads are whatever the kernel driver reports | Every pad by position in every game; the RG ARC's own pad by its print outside RetroArch (CU-ARCD-LABELS-1) | Built-in: unchanged, plus its SDL line and autoconfig (P-1). External: their codes are left as the driver reports them, so each game's own mapping for that pad gives positions (5.2). `SDL_GAMECONTROLLER_USE_BUTTON_LABELS=0` stops SDL moving a Nintendo pad back to its labels (P-13) |
| P-9 | ABXY Swap (`persist.gammaos.gamepad.abxy_swap`) | Swaps A with B and X with Y on every pad, in every app and emulator, with no per-emulator rule (`README.md`:128-133; `OWNER_DECISIONS_43.md`:490-494). Only with Controller Enable on | None. Settings marks the key unsupported (`settings_test.cpp`:220) | Swaps every pad, always. Section 9 notes that Android does it only with Controller Enable on | padd swaps SOUTH with EAST and NORTH with WEST on every device's output while the key is `1`. It watches the key and applies a change at the next batch, releasing first whatever a held button had pressed (5.3). Settings stops refusing the key |
| P-10 | Nano's menus read every pad by print (printed A confirms) | `NanoAbxy::unswap` undoes the swap on gammapad's pad, using the MSC_SERIAL tag and Swap (`nano/NanoAbxy.h`:71-102) | `NanoAbxy` sees no `gammapad-virtual` phys, so it reads codes raw. On the ARC that makes printed B confirm in Nano (`NanoMenuInput.cpp`:3695-3696) | Printed A confirms on every pad | padd tags each face button (1 or 2) and sets phys `thimsy-padd/...`. `isGammapadPad` also accepts that phys prefix (5.4). This is a one-line change to an Android-shared file and changes nothing on Android |
| P-11 | OK Button, Button Prompts | `persist.gammaos.nano.face_swap` relabels; `face_glyphs` chooses letters or PS glyphs | Nano-only prefs, shown (FEATURE-GAPS C-10) | Unchanged | Nothing to do |
| P-12 | The Button Map Button chosen by position | `buttonMapKeycode` (`ThimsyDeviceKeys.java`:202-234), held to `cases.json` | No chord | Matched by the physical position, through ABXY Swap, on any pad | Chords (section 6) resolve the setting to a position and match each press by position, before the swap, through Nano's `NanoPadStandard.h` (the table `standardPadSpec` builds Nano's own pad model from, OA-73), on the built-in pad and on every mirror. **By each pad's code family (OA-76 Q10, written, not compiled):** drivers send the top and left buttons on different codes (5.1), so each mirror's keys are first read as the `gamepad.rst` code of their position through its family (`NanoPadStandard.h`'s `padCodesFor`: xpad and the Xbox Bluetooth pads are XInput, 045e:02e0 its own, every other pad `gamepad.rst`). `FACE_WEST` (and a hotkey set to X) is then the left button and `FACE_NORTH` (Y) the top on every pad, an Xbox pad's included, as Android's key layouts name them. Nano's menus read every pad through the same families (5.4) |
| P-13 | SDL reading a Nintendo pad by its labels | Not applicable: apps read Android keycodes | `SDL_GAMECONTROLLER_USE_BUTTON_LABELS` is unset | Positions | Set it to `0` in every game's environment *(guess: SDL2's default and its effect on evdev mapping entries; under sdl2-compat on SDL3 the hint is gone and positions are the default. Check C-9)* |

### 3.3 Hotkeys over a game, menu hidden

These rows follow `HOTKEYS.md` and PhoneWindowManager. `overlay.md` 5.2 has the Linux chord table. This table adds what Q14 changes and the rows 5.2 does not have.

| # | Behaviour | Android | Linux today | Target | How Linux gets there |
|---|---|---|---|---|---|
| P-14 | Which buttons are the function button | The device's function keys from `device_keys.json` (the Cube's F10, gamepad-only), plus `BUTTON_MODE` from any gamepad (`ThimsyDeviceKeys.java`:82-87; PWM :7479-7486). So an external pad's guide button is a function button | Only `BTN_MODE` on Thimsy Gamepad, and only for the quit combo (`KeyMachine.h`:17-19; removed by STAGE-2, W40-D1) | `pad.hotkey.button` on the built-in pad, and `BTN_MODE` on any padd device. Never a keyboard key | Chords (6.1) |
| P-15 | Function button tapped (released within 3 s, not used in a chord) | Quick Menu (`qs_summon=1`). Within 10 s with Universal Hotkeys off | MODE reaches the game | Quick Menu; within 2 s on a device with no Back button (P-16) | Summon 1 on the tap (`overlay.md` 5.2) |
| P-16 | Function button held 3 s on its own | Quit (`ThimsyHotkeyController.QUIT`). Any other key pressed during the hold cancels it | The session's MODE + Start combo quits instead | The 3 s hold (OA-69 Q3). On a device with no Back button (`pad.hotkey.button` and no `pad.hotkey.back`: the ARC-D, the ARC-S, QEMU) it goes Home instead, as Android's HOME key does, and after 2 s: hotkeys on or off, over a game or a menu over one (owner, 2026-12-26) | Chords (`ChordConfig::holdHome` and `functionHoldMs`, from `devkeys::functionIsHome` and `functionHoldMs`): the GoHome action of P-31. The session's `KeyMachine` quit combo is gone (7.3; STAGE-2, W40-D1) |
| P-17 | The 10 s recovery hold | Back, `BUTTON_MODE` or the emergency key held 10 s brings Nano's home back. It works through `drop_input` (PWM :7458-7474; `HOTKEYS.md`:81) | None | Menu shown: `overlay.md` 5.3's overlay reset. Menu hidden: the 3 s hold has already quit; with Universal Hotkeys off (no hold to quit), and after a hold that goes Home (P-16), the same reset, so a crashed overlay can always be recovered | padd's own timer (`overlay.md` 5.3), on the function button of any pad |
| P-18 | Function + Button Map Button | `qs_summon=3`, with `bmap_dev` set to the device's `vid:pid:descriptor:name` (PWM :3015-3027). Works with Universal Hotkeys off | None | The same, with `bmap_dev` naming the pad that pressed the button | Summon 3 plus a store key naming `Thimsy Gamepad`: only player 1 can press it (OA-85) |
| P-19 | Function + R1 / L1 | Save / load state, through the router | None | The same | Router (`overlay.md` 5.2). *Written, uncompiled (PADD-ROUTER, 11.10)* |
| P-20 | Function + R2 / L2 | Fast forward / rewind | None | The same | Router: held keys on `Thimsy Keys`. *Written, uncompiled (PADD-ROUTER, 11.10)* |
| P-21 | Function + Start | Applications (`qs_summon=2`) | None | Applications (OA-69 Q2) | Summon 2 |
| P-22 | Function + Select | Toggles the global shader | None | Toggles the global shader, as on Android (OA-70; FEATURE-GAPS C-9) | padd flips `persist.gammaos.shader.enable` on Select's press, also while the menu is shown; Nano's own chord on the home; Back + Select on Back-fallback devices (`global-shaders.md` 8). *Written, uncompiled (PADD-CHORDS, 11.9)* |
| P-23 | Function + Volume | Brightness | Volume belongs to the session | Brightness (C-9) | **In v1** (OA-69 Q14; FEATURE-GAPS C-9). padd publishes the function button's state, and the session reads it (`overlay.md` 5.2). *padd's half written, uncompiled (PADD-CHORDS, 11.9): `sys.thimsy.padd.fn`, and `sys.thimsy.padd.fn_used` back from the session; the session's half is SESSION-POWER* |
| P-24 | Function + Switch Screen Button | Dual Screen only | n/a | n/a: no dual-screen device in Linux v1 | Nothing |
| P-25 | Hotkey Combo (`persist.gammaos.hotkeys.combo`: off by default; L3 + R3, or Start + Select, the only one on a handheld without stick clicks) | The chord arms only when both buttons come from one controller (all built-in nodes count as one) and Controller Bindings is not 0, however far apart the two presses are. The game gets neither button, nor anything pressed or moved with them; one let go alone is a tap (6.2). Combo + a hotkey button runs the hotkey when that button is let go; Start + Select + L1 + R1 runs no hotkey and opens the emulator's own menu (6.1); holding the combo 3 s quits; it never opens the Quick Menu over a game (`ThimsyDeviceKeys.java`:262, 279-285, 352, 395-444; PWM :2868, 2884) | None | The same, on every pad | Chords, keyed by controller (6.1) |
| P-26 | The function button kept from games | PWM swallows it over apps | It reaches games as `BTN_MODE` | Never reaches a game while a stage runs, from any pad. It reaches Nano's home as today | Chords withhold it on every padd device while `sys.thimsy.stage.pid` is set (`overlay.md` 5.1), or with no stage while `sys.thimsy.game.pid` is (PADD-CHORDS, C-7a). Toolbox's "%s Button Opens Quick Menu" off gives it to games, as on Android (S-9, 11.9) |
| P-27 | The keys of a chord kept from the game | `mNanoChordKeys`: their repeats and key-ups are swallowed (PWM :7568-7588) | n/a | The same | Chords withhold a chord key's press and its release |
| P-28 | Universal Hotkeys off (`persist.gammaos.hotkeys.enable`) | Function + Start (Applications), function + Select and function + the Button Map Button still work (HOTKEYS.md, build 43). The save, load, fast-forward and rewind hotkeys, the Quit Game Button, the hotkey combo and the 3 s hold to quit are off. The tap opens the Quick Menu within 10 s | The key is refused on Linux (`settings_test.cpp`) | Function + Start, function + Select (toggles the global shader, OA-70; `global-shaders.md` 8; written in PADD-CHORDS) and the Button Map Button still work; the save, load, fast-forward and rewind hotkeys, the Quit Game Button, the hotkey combo and the 3 s hold to quit are off, and their buttons pressed with the function button reach the game; the tap opens the Quick Menu within 10 s | Settings accepts the key, and Chords reads it |
| P-29 | Controller Bindings off (`sys.gammaos.bindings.enabled`) | Turns off mouse mode, the browser controls and the Hotkey Combo's hotkeys. The function-button hotkeys stay | n/a | The same for the rows Linux has (the Hotkey Combo) | Chords reads the key |
| P-30 | How hotkey actions reach the emulator | `ThimsyHotkeyController`: key taps held 100 ms, `key_hold` and `key_toggle`, `retroarch_cmd`, intent, exit and force-stop. A `key_hold` is released when the Quick Menu opens, on quit, when the app changes and when the screen goes off (`HOTKEYS.md`:104-111) | None | The same drivers | Router (`overlay.md` 5.2), with the same profiles in `mods/hotkeys/*.json` and Linux targets. *Written, uncompiled (PADD-ROUTER, 11.10): `core/HotkeyRouter.h`; the Linux profiles are PROVISION's* |
| P-31 | Back over a game | Back acts on release: a tap sends Back, and a long press exits (PWM :7508-7567); held 3 s it always ends in Nano's menu (backhold48, `ThimsyBackHold`) | The ARC has no Back button | No device in Linux v1 has one: their function button held 2 s has Back's hold (P-16). A later device with Back follows `HOTKEYS.md`'s Back rules | device.json `pad.hotkey.back` and `fallback: "back"`; Chords' Back rules. *Written, uncompiled (PADD-CHORDS, 11.9; Q8 answered)*. The 3 s stage runs in padd from `nano/NanoBackHold.h` (W40-C4, CU-W40-C4-2); where Back doubles as the function button it waits 4.5 s at every Back press, whichever path the press takes (CU-REVIEW-13) |
| P-32 | Power held | 7 s shuts down. Holding it over a game opens the Quick Menu (base GammaOS gesture) | The session's long-press time and OA-17's rules | As `overlay.md` 5.2 | Not changed by this spec |
| P-33 | Key-ups lost when a game stops | `nanoChordReset` clears the chord and combo state when an app stops, and a stray key-up is dropped (PWM :3109-3114, :7494-7507) | n/a | The same | Chords resets at every launch and every game exit |

### 3.4 With the menu shown (menu blocking)

| # | Behaviour | Android | Linux today | Target | How Linux gets there |
|---|---|---|---|---|---|
| P-34 | The game gets no pad input | `drop_input`: InputDispatcher drops every pad key and motion, except BACK, MODE, F10, HOME, power and volume, which go to the recovery hold (`InputDispatcher.cpp`:4678-4686, 4793-4819) | Intercept exists for Thimsy Gamepad only, and nothing turns it on (FEATURE-GAPS Q-5) | Every pad silent to the game | Intercept on every padd device (4.8) |
| P-35 | Buttons held at the summon | Not released explicitly; a button held at the summon may stay held in the app *(unverified on the Cube; audit)* | `Merger::setIntercept` releases held outputs and centres axes (`Merger.h`:10-15) | Released and centred on every pad within one batch (Q4's pass rule, `overlay.md` 5.6) | Each mirror does what Merger does (4.8). This replaces `overlay.md` 5.4's guessed release-then-grab for external pads. Section 9 notes that Android does not release them |
| P-36 | Inputs held across the open or close | `drop_fence_ns` drops events up to the close | Merger suppresses held inputs until they are released | The same on every pad | Mirror |
| P-37 | The menu reads every pad | Nano reads raw evdev, through `NanoAbxy` | The tap carries Thimsy Gamepad only. `pollInput` does not read it (G7-input) | Every pad, by print | Tap batches start with a pad record. Nano keeps `NanoAbxy` state per pad (5.4, 7.2) |
| P-38 | Rumble while the menu is open | Not stopped *(guess: nothing in the B43 patch stops it)* | Not stopped (`main.cpp`:349-358); `Rumble.h`:56 intends to stop it | Not stopped, as nano-144 (Q3, answered by D17; DECISIONS.md CU-W40-D17-1) | None: padd's stop at intercept on was removed (W40-D17). The Cube check stands, since Android's column is a guess |
| P-39 | The game paused under the Quick Menu and the button map | Paused by default (OA-69 Q4, OA-71, OA-72: written in Nano, W28-android-pause, uncompiled) | n/a | Paused under both overlays (OA-71 replaces "the button map does not pause") | The stage's `pause` and the hook's gate, through `nanoplat::GamePause` and the shared hold (`overlay.md` 2A.5, 2A.8). No input change |

### 3.5 Rumble

| # | Behaviour | Android | Linux today | Target | How Linux gets there |
|---|---|---|---|---|---|
| P-40 | A game rumbling the built-in pad | The virtual pad always has FF_RUMBLE. The route goes to the Vibration Device if one is set, else to the last pad pressed, else to the handheld motor (`RumbleRoute.h`:75-109) | FF_RUMBLE on Thimsy Gamepad goes to `pwm-vibrator` (`Rumble.cpp`; `main.cpp`:266-274) | The built-in motor | Unchanged |
| P-41 | A game rumbling an external pad | gammapad on: the route above sends it to the last pad pressed if that pad has FF_RUMBLE. Off: straight to the pad | Straight to the pad's kernel node | The player's own pads | padd plays the effect on every pad of that player (4.4) |
| P-42 | Vibration rows (PWM Enable, Intensity, Vibration Device) | Built-in motor; with pads merged, gammapad routes the virtual pad's rumble: the Vibration Device if set, else the pad pressed last (`RumbleRoute.h`) | Vibration Device written, uncompiled (OA-76 Q1); PWM Enable and Intensity on the motor's path, written, uncompiled (PADD-XFORM, 11.8) | The same rows; with a pad merged into player 1, the same route | **Vibration Device in v1 (OA-76 Q1; written, not compiled):** with a pad merged (4.11), `Thimsy Gamepad`'s rumble follows gammapad's rule, shared as `nano/NanoRumbleRoute.h`: the Vibration Device if it names the merged pad or another device padd has open (the motor's node, an unmerged pad), else player 1's pad pressed last (the built-in pad means the motor; the merged pad its own `FF_RUMBLE`, or nothing). Settings supports the key. PWM Enable and Intensity: **written, uncompiled** (PADD-XFORM, 11.8): they act on the built-in motor's path (the motor, or the device the Vibration Device names), on top of the game's `FF_GAIN`, as gammapad's do; a merged pad's own rumble is not changed. An unmerged pad still rumbles itself through its mirror (P-41) |

### 3.6 Motion, touchpads, LEDs and battery

| # | Behaviour | Android | Linux today | Target | How Linux gets there |
|---|---|---|---|---|---|
| P-43 | A pad's motion sensors (DualShock 4, DualSense, Switch Pro) | No Thimsy handling. gammapad does not capture them (base, inferred) | Read by games directly | Games get them unchanged | Left alone: not grabbed, hidden or mirrored (4.5) *(guess: SDL pairs the sensor node with the mirror; check C-4)* |
| P-44 | A pad's touchpad (DualShock 4, DualSense) | A pointer device to Android | Read directly | Unchanged | Left alone, like a mouse (4.5) |
| P-45 | Player LEDs and lightbars | The kernel driver's own choice: AOSP 14 sets none from its controller numbers (4.12) | padd shows each pad's player | **OA-76 Q7:** each pad shows its player number on both builds, merged or not | **In v1 (written, not compiled):** section 4.12. `nano/NanoPadLights.h` holds the drivers' patterns and the lightbar colours; padd writes them through sysfs on Linux, gammapad is to on Android (an AOSP job item) |
| P-46 | Pad battery | `power_supply` | `power_supply` sysfs | Unchanged | Not touched (the mirror has no `power_supply`; 4.2) |

### 3.7 Sticks, d-pad and transforms

| # | Behaviour | Android | Linux today | Target | How Linux gets there |
|---|---|---|---|---|---|
| P-47 | Built-in stick range and dead zone | gammapad calibration (`cal_axis*`, wizard `NanoMenuPS3Menu.cpp`:3411-3490), or Android's `flat 4096` | `device.json` calibration, rescaled to ±32767 inside padd (`Calibrate.cpp`) | Calibration from `device.json` plus the user's | **Written, uncompiled** (PADD-XFORM, 11.8): the wizard's `cal_axis0`, 1, 3 and 4 rescale the built-in sticks after `device.json`'s calibration, and are left out while `sys.gammaos.gamepad.calibrating` is 1. External pads keep their driver's ranges, as with gammapad off |
| P-48 | Invert, DPAD/Analog Swap, sensitivity, d-pad threshold | gammapad applies them to the merged pad, so to every pad | padd's output stage on every pad (11.8), written, uncompiled (PADD-XFORM; C-2) | Applied to every pad | **Written, uncompiled** (PADD-XFORM, 11.8): one output stage in Merger and in Mirror, after ABXY Swap, on Nano's shared `nano/NanoPadTransform.h` |
| P-49 | Mouse mode, remaps, combos, axis to button, per-app profiles | gammapad (C-4, C-6) | Remaps, combos, axis to button, button to trigger and the blacklist: padd's output stage (11.8), written, uncompiled (PADD-XFORM). Mouse mode: padd's pointer (PADD-MOUSE, built and tested in the cloud; DECISIONS.md CU-PADD-MOUSE-1 to 6). Custom Button Actions: padd (11.11, W40-D5a); per-emulator sets: the engine reads them and Per-App Actions lists the definitions (W40-D5b); Launch App through the home and Run Shell Command through the session (W40-D5c) | As Android | Remaps, combos, axis to button, button to trigger and the blacklist: **written, uncompiled** (PADD-XFORM, 11.8), in the same stage, on `nano/NanoPadRemap.h`. Mouse mode: PADD-MOUSE, with gammapad's controls (left stick and d-pad point, right stick scrolls; by position: bottom button clicks, top right-clicks, right is Back, left held is Boost, and on the RG ARC A, Y, B and X as printed; nothing else reaches the game). Custom Button Actions and per-emulator action sets: PADD-ACTIONS, 11.11 |
| P-50 | Nano's own navigation | Hat, or the left stick at 90 %; L1/R1/L2/R2 page and jump | The same code | Unchanged | Every device has Thimsy Gamepad's ranges, so the 90 % rule holds |

### 3.8 Players

| # | Behaviour | Android | Linux today | Target | How Linux gets there |
|---|---|---|---|---|---|
| P-51 | Player numbers | gammapad on: one merged pad, so player 1 only. Off: InputReader numbers controllers, the lowest free number to each device as it is added, so the built-in pad present at boot is 1 *(AOSP InputReader `mControllerNumbers`; not in the patch)* | Nothing assigns them; enumeration order decides *(not checked on a device)* | OA-76 Q1, OA-77: built-in 1; with Merge Controllers on, one external controller is player 1 with it; every other pad its own number, the lowest free when it connects, kept until it disconnects; reassigned in External Controllers | padd numbers its devices by `nano/NanoPadMerge.h`'s `PlayerPlan` and publishes them. The emulators are bound to them once, by name (4.7, 4.11). Android: gammapad follows the shared plan since padmerge56. *Since OA-84 and OA-85: up to 16 players and shared numbers.* |
| P-52 | Merge Controllers | Read and logged only; gammapad always merges every pad it captures (base) | n/a | **OA-76 Q1, OA-77:** merged by default in every display mode; one toggle, in the External Controllers sub-section that Quick Menu > Controller and Gamepad Settings > Controllers both open, and in the legacy Settings tree's Gamepad > External Controllers page (the owner's 2026-12-06 answer) | Section 4.11. Written, not compiled: the sub-section and the legacy Settings tree's page on both builds, padd's merge into `Thimsy Gamepad` and its list and reassignment; gammapad's side is in padmerge56 (OA-84) |
| P-53 | Nano's DS player and Quick Resume players | Raw evdev through `NanoAbxy`, so an external pad with gammapad off is read by label (`TODO.md`:157) | Out of Linux v1 (A75) | By position | Mirrors carry tags, so `gameCode` is right on every pad |

### 3.9 Nano's home and what emulators see

| # | Behaviour | Android | Linux today | Target | How Linux gets there |
|---|---|---|---|---|---|
| P-54 | Nano's home reads every pad | Every `/dev/input/event*`, raw, without a grab | The same (`NanoMenuInput.cpp`:76-88; `InputPolicy.h`:15-21) | The same | Nano now finds mirrors where the originals were. No change, apart from P-10 |
| P-55 | Nano's own chords on the home (Start + Select, function + Select, function + Start, the button map) | `NanoMenuInput.cpp`:3107-3130, 4048-4056 | The same code | Unchanged | padd withholds nothing on the home (P-26), except a button with a Custom Button Actions rule: those act on the home and in games (11.11; the owner, 2026-12-22) |
| P-56 | RetroArch's pads | Android pads, with input_player1 binds swapped to positions (`mods/10-update-emulators.sh`:186-208) | udev joypad driver; no autoconfig ships and no binds are set. *Since LAUNCH-NANO (written, uncompiled): the append config names Thimsy Gamepad's profile and the shipped udev set, and pins the ports (11.3 items 1 and 2)* | Thimsy Gamepad and every mirror mapped by position | Autoconfig for Thimsy Gamepad and Thimsy Player 2 to 16, which padd writes (OA-85). Every port is reserved by name, once (4.7, OA-86) |
| P-57 | SDL standalones (SeedlessDS, PPSSPP, ScummVM, ports) | Android apps with provisioned controls | SDL's evdev joystick with its built-in mapping list; nothing for Thimsy Gamepad | Mapped by position | `SDL_GAMECONTROLLERCONFIG_FILE` points at a file with the Thimsy Gamepad line. The other players' devices have the same ids, so the same line maps them (C-1) |
| P-58 | Hotkey binds provisioned in each emulator | NanoHotkeys at launch and when the overlay is raised | None | The same | NanoHotkeys with Linux paths (`overlay.md` 5.2) |
| P-59 | A docked device asleep wakes on any pad's button or hat | `DockWake.h` (P43:189814) | Built (W40-D7d, CU-W40-D7-4, CU-SESSION-ROWS-2): docked on outside power a sleep is the session's doze; padd asks `wake` under a game, and at the home too except while Nano's own sleep loop holds the screen off (`sys.gammaos.nano.screenoff` is `1`), which wakes on the button itself | Q9 answered | Not run on a device. A suspended device (undocked or on battery) is not woken by a pad: nano-144 does nothing there either |

---

## 4. External pads through padd

### 4.1 What padd takes

The rule is base gammapad's, so the same pads are taken on both platforms. It is checked from sysfs before padd opens anything. The session's `Evdev` already reads capability bitmaps the same way (`capabilityHas`, `linux/src/thimsy-session/src/io/Evdev.h`:4-7), so keyboards and power keys are never opened.

A node is taken as an external pad when all of these hold:

1. **No `device.json` source names it.** Sources are matched first, as today (`main.cpp`:152-160).
2. **It is real hardware.** It is not a uinput device (its real sysfs path does not run through `/devices/virtual/input/`), its bus is not `BUS_VIRTUAL`, and its phys does not start with `thimsy-padd/`. This leaves out:
   - padd's own devices, by the bus, the path and the phys;
   - `Thimsy Keys`;
   - every uinput device a port makes, for example gptokeyb's keyboard or a port's virtual Xbox pad (OA-45 gives ports `uinput`).

   A Bluetooth LE pad is real hardware. BlueZ makes it through uhid (HID over GATT), under `/devices/virtual/misc/uhid/<bus:vid:pid.n>/input/inputN`, with bus `BUS_BLUETOOTH`: the Xbox Wireless Controller (Series X|S, and One S on current firmware) and many 8BitDo BLE modes. So only `/devices/virtual/input/` counts as virtual, not all of `/devices/virtual` (`isUinputPath`, `PadClass.h`).
3. **It is not a sensor or a pointer.** It does not have `INPUT_PROP_ACCELEROMETER`, `INPUT_PROP_POINTER` or `INPUT_PROP_BUTTONPAD`. Motion nodes and touchpads are left alone (4.5).
4. **It is a gamepad.** It has `EV_KEY` with `BTN_GAMEPAD` (`BTN_SOUTH`), and `EV_ABS` with `ABS_X` and `ABS_Y` or `ABS_HAT0X` and `ABS_HAT0Y`. **Or** its name is in `persist.gammaos.gamepad.devices` (Devices to Capture), as on Android. One taken by its name alone is let go again when the name is taken off the list.

What this leaves alone:

- keyboards, mice and touchscreens;
- generic HID joysticks that have only `BTN_TRIGGER`-range buttons. Android does not capture these either; question Q4 asks about them.

A pure function, `classifyNode(sysfs bitmaps, props, bus, phys, uinput) -> {Source i | External | Ignore(reason)}`, is tested on the host. Ignored nodes are reported once, as `rejected_` does today.

### 4.2 The players' devices

*(OA-85, 2026-12-22. Until then each external pad had a mirror of its own, with its own name, ids and codes. The code is `core/Router.*` and `core/Merger.*`; `Mirror` is gone.)*

**A player is a device, not a pad.** Player 1 is `Thimsy Gamepad`. Players 2 to 16 are `Thimsy Player 2` to `Thimsy Player 16`. An emulator is bound to each once, by its name, and never again, whichever pads come and go behind it.

- **Identity:** bus `BUS_VIRTUAL`, vendor 5448, product 0001 for all. The version is the player number (CU-PLAYERS57-2), and the name and the phys (`thimsy-padd/p<N>`) differ too. RetroArch matches the profile by name (`Thimsy Player N.cfg`, which padd writes for all 15); SDL gets a mapping line for each.
- **Buttons and axes:** `Thimsy Gamepad`'s own layout, so one button map fits every player. On a handheld whose `device.json` gives no trigger axes, players 2 to 16 have digital L2 and R2 too, pressed past half travel.
- **By position:** every pad's buttons go through its code family (5.1) to `gamepad.rst`'s codes, d-pad buttons to the hat, a right stick on `ABS_Z`/`ABS_RZ` to the right stick, analog triggers as in 4.11. A `DirectInput` pad with `ABS_RX` and `ABS_RY` as well (a HORIPAD 4 or a fight stick in PS4 mode) has a DualShock 4's report: those two are its triggers, `ABS_Z`/`ABS_RZ` its right stick; with only one of them (a Saitek Cyborg) the right stick is there too. A pad with no `BTN_SOUTH`, whose buttons are joystick codes (`BTN_TRIGGER` up), is read in the order of its codes *(guess at the usual order; check C-14)*.
- **Several pads on one player** are one pad, by `Merger`'s rules: a button is down while any of them holds it and is let go by the last; a stick, a trigger or the d-pad (across and down each by itself) follows the pad that moved it last, among those off their rest. A stick or trigger has moved once it is more than 1/16 of its travel from where it last counted, so a pad lying on the table, its stick a little off the middle or trembling, takes nothing (`axisWins`, the same code in gammapad: CU-PLAYERS57-13).
- **Players 2 to 16 play games only.** Their devices are silent on the home, while Nano's menu has the pad, and past the number of players the app takes (4.13). They never send Back, Guide, Home, volume or power.
- **A pad that has not reported yet has its sticks at rest.** The kernel's value for an axis nothing was reported on is 0, the far end of a HID pad's stick (0 to 255). Such a pad may report only when it is touched. padd leaves out those zeros until the pad's first event.

**When a device stands.** One is made when its player gets a pad. While a game runs it stays, idle, when the pad drops out, so the game never loses a joystick and the pad finds it again. On the home it goes at once. A game's session is Nano's `sys.gammaos.gamepad.session` when it writes one, else the package in front; it ends 5 s after the launch is gone, so switching or parking an app takes nothing away. A parked app keeps the devices its session had, idle, while another is played, until it is closed (CU-PLAYERS57-14). An app that needs its players from the start (Joey64: 4) gets standby devices.

**A pad that changes player, joins or leaves with a button held** has it let go where it was, and suppressed where it goes until it is released. A whole change is applied in one step: pads let go, missing devices are made, pads join, and only then does a device nobody needs go.

**What a player's device does not carry:** the pad's own name, ids, serial and extra keys, and its LEDs, battery and `hidraw` (they sit under the original node). `MSC_SCAN` is dropped.

### 4.3 Hiding the original node

**The order of steps** for a node padd takes:

1. open it read-write (`EvdevSource::open`; force feedback needs write);
2. `EVIOCGRAB` it;
3. unlink `/dev/input/eventN`. This is the same hide as for the built-in sources;
4. attach it to its player's device, which is made if it is missing.

A restart re-opens unlinked nodes through the private `mknod` path (`EvdevSource.h`:7-11), in `/dev/.thimsy-padd`: `/run` is mounted `nodev`, where no device node opens (CU-FIRST-BOOT-14).

**The hot-plug window.** The image has devtmpfs and libudev-zero, and no udev daemon (`linux/configs/fragments/common.fragment`). So a node is in `/dev/input` from the moment the kernel adds it until padd unlinks it. A game that is running and watching for hot-plug may open it in that window.

- The grab keeps every event from it. But the game may still count the dead node as a joystick, and that dead joystick can take a player slot.
- Since CU-ARCD-PAD-MENUS-4 the session tells the running programs of new keyboards, mice and touch screens (`linux/docs/session.md`), never of a joystick, so this window is no wider for a program that asks libudev.
- Guard 1: the window is one inotify wake of padd *(guess: a few ms)*.
- A scan can also see the device in sysfs just before the kernel makes its node. padd then opens it through a node of its own, and hides the kernel's when that turns up: every scan hides the nodes of the devices padd still has open (`Daemon::hideAgain`).
- Guard 2, if check C-2 shows games counting the node: padd lists the nodes it has hidden in `/run/thimsy/padd/hidden`, and a small libudev-zero patch skips them. This is the fallback DECISIONS already names for the built-in pad (Q4, line 673).

### 4.4 Force feedback

*(OA-85. A mirror passed every effect type through; a player's device takes rumble.)*

- Every player's device declares `FF_RUMBLE`. padd plays a game's effects itself (`core/Rumble`, one per player) and sends the level to the pads.
- **Player 1:** the Vibration Device, else player 1's pad pressed last, the built-in motor when that is the handheld (4.11).
- **Players 2 to 16:** every one of that player's pads that has a motor, never the handheld's.
- A pad that moves to another player stops what it was playing. Rumble plays on under the menu, as on nano-144 (P-38, W40-D17).

### 4.5 Motion-sensor and touchpad nodes

Player 1's pads' extra nodes are left alone: not grabbed or hidden. Games read them as they do today. **Another player's pad's keyboard and touchpad nodes are grabbed** (never hidden) while it is that player's, because their keys and touches would act as player 1's keyboard and mouse (`companionOf`; OA-85, as gammapad). They are let go when the pad becomes player 1's.

- **Motion pairing.** SDL pairs a motion node with its pad *(guess: by name, or by name and uniq, not by sysfs parent)*. A player's device has neither, so SDL is not expected to pair them; check C-4 records what a game does.
- **Menu blocking does not cover them.** Android's `drop_input` does not cover sensors either *(guess)*. The game is paused under the Quick Menu (OA-69 Q4), so a touchpad click there is the only leak (question Q4).

### 4.6 Hot-plug and removal

- **Arrival:** the existing inotify rescan (`main.cpp`:346-348) runs the classifier on new nodes.
- **Removal:** a read that returns `ENODEV` lets go of everything the pad held on its player's device. The number is free again, and remembered for the pad (4.11). In a game the device stays (4.2).
- **Bluetooth after sleep:** a pad that reconnects is a new arrival, as on Android.
- **Unplugged and back under the same number** while padd was not running (a dock's pads after sleep): the new node's scan still finds the number taken by the old one, so padd scans once more after it closes a node that went (`ScanPlan.h`).

### 4.7 Player numbers

- **The rule** is one planner for both builds, `nano/NanoPadMerge.h`'s `PlayerPlan` (4.11): the lowest free number when a controller comes, kept until it goes; the 17th waits.
- **What padd publishes** (all names in `libthimsy/include/thimsy/padd_protocol.h`):
  - `sys.thimsy.padd.player.<N>`, N 1 to 16: `<event node> 5448:0001 <device name>`, empty while the player has no device. The name is the device's, not the pad's.
  - `/run/thimsy/padd-slots`: the whole list, in gammapad's format (`nano/NanoExtPads.h` reads both). `sys.thimsy.padd.slots_gen` changes after each new file.
- **What the launch does with it.** `SDL_JOYSTICK_DEVICE` names the players' nodes, player 1 first, so a program that numbers controllers by SDL's list has padd's order (CU-PLAYERS57-4). Nothing is bound at a launch.
- **What each emulator is told, once** (OA-86; `mods/hotkeys/linux/*.json`, only where the setting is still its default): RetroArch's 16 ports by device name, Mupen64Plus' controllers 1 to 4 by name, Joey64's players 1 to 4 by descriptor, Flycast's ports 2 to 4 plugged in. PPSSPP, ScummVM and SeedlessDS are player 1 only (4.13).
- **YabaSanshiro 2's frontend** is Thimsy's own and reads each device's number from its phys, `thimsy-padd/p<N>` (CU-YABA8-LINUX-1), so its players 1 and 2 are padd's with nothing stored.
- **The LEDs** show each pad's number (4.12).

### 4.8 Menu blocking on every pad

**Intercept on.** When `sys.thimsy.padd.intercept` goes on, every player's `Merger` (`Merger.h`):

- releases every held output and centres every axis on its device, in one batch;
- then sends player 1's events only to the tap, and the other players' nowhere (OA-85: only player 1 drives the menus);
- suppresses inputs held at either switch until they are released.

This replaces `overlay.md` 5.4's external-pad plan, which wrote a release into the device node and then grabbed it, with check S6 to see whether the release reached the game. A uinput release reaches the game for certain, and the original node is grabbed all the time.

**The tap protocol.**

- Each tap batch starts with a pad record: `TapRecord` type `0xF6`, code = the player number. Since OA-85 it is always 1.
- `overlay.md` 4.2 already uses type `0xF5` for the summon record.
- Nano's `readTap` keeps one `NanoAbxy` state per player, using a pseudo descriptor per player, so the tags are read per pad (7.2).

### 4.9 When padd is not running

- **What breaks.** The grabs end with padd. Every player's device vanishes, so games see the pads go.
  - **A clean exit** (SIGTERM, SIGINT, SIGHUP) puts each external pad's node back in `/dev/input` with the mode and owner it had, once the players' devices are gone, so games keep the pad while padd is down. A node padd hid before the session's node policy reached it (every pad plugged in later: the kernel makes it `root:root 0600`) gets the policy's `root:input 0640` (to read: writing to a node presses its buttons), since a node made with `mknod` sends no uevent for the policy to run on (`NodeAccess.h`). A start that cannot make player 1's device gives the nodes back in the same way before it exits. The built-in sources stay hidden, as before this step.
  - **A crash, or a start that fails** (for example `loadPadSpec` refusing `device.json`, which exits before any scan), leaves every node an earlier padd hid unlinked, external pads too, so games see none of those pads until a padd runs again. A later step can keep the hide list in `/run/thimsy/padd` so a recovery step can restore it.
  - **A pad that fails a read** (an error other than `ENODEV`, so the pad is still there) is let go, its node is put back at once, and padd takes it again after one second. A player's device that cannot be made leaves its pads grabbed and silent; it is tried again at the next change.
- **What brings padd back.** The session already restarts padd (`Session.cpp`:509-517, 610-617). padd re-opens hidden nodes through `mknod`. Every controller found in its first scan gets its number and its id back from the slots file, when the file is of this boot and this Merge setting.

### 4.10 What it costs

- **Per event batch:** one `read` and one `write` per pad, in a root process that is already awake for the built-in pad.
- **No GPU, and no copies** beyond the events themselves.
- **Latency:** padd adds one hop on the path from the pad to the game *(guess: well under 1 ms; check C-6)*.

### 4.11 Merge Controllers and External Controllers (OA-76 Q1, OA-77)

OA-76 Q1, the owner: "If docked we need to merge. Put a toggle in the controller section of the menu and quick menu", and "only the first controller is player 1 along with the built in controls. The rest are players 2 - N." OA-77, the owner: "1. The numbers should be assigned once. List the attached controller and their player number in the controller section of the quick menu, in a sub section external controllers where the number can be reassigned. 2. Merging happens any time a controller is attached. As outlined in 1 the first controller can be reassigned in a menu. 3. Move to an external controllers sub menu." OA-76's version was written 2026-11-30 on `step/w30-controls-answers`; OA-77's changes 2026-12-06 on `step/w31-external-controllers`. Not compiled (OA-36).

> **Changed by OA-84 and OA-85.** Both builds run one plan now, `nano/NanoPadMerge.h`'s `PlayerPlan`: up to 16 players, a number set by hand may be shared (nobody is swapped), remembered numbers, a 17th controller waits.

**The rule** (`player_slots_plan.md` 5):

- **The built-in controls are always player 1.** They cannot be moved.
- **Merge Controllers on** (the default): the first external controller is player 1 too. **Off:** external controllers start at 2. In every display mode (OA-77 F2).
- **A new controller takes the lowest free number** and keeps it until it goes. Nobody is renumbered or promoted when one comes or goes.
- **By hand** (the External Controllers sub-section): any number from 1 to 16, player 1 also with Merge off. A number another controller has is shared: both play that player. Automatic takes the lowest free number again.
- **A controller that comes back** (known by its serial or address, else its USB port, name and ids): a number set by hand is its own again, shared if need be, until the handheld restarts; an automatic one if nobody has taken it, else the lowest free one.
- **The 17th controller waits:** grabbed, silent, listed as waiting. The first to have waited takes the first number that comes free.
- **Merge turned off:** the merged controller takes the lowest free number from 2; one set to player 1 by hand stays. **Turned on:** the last merged controller, else the earliest automatic one, joins player 1. Nobody else moves.
- **One controller, one number:** the nodes of one pad count as one; two pads behind one USB receiver as two.
- **At boot** the pads found in the first 3 s are numbered together, USB before Bluetooth, then by port *(guess that 3 s is enough; check C-15)*.
- The cases are the shared table `nano/test/fixtures/players/cases.json`. padd's `shared_cases_test` plays 39 of the 48 through its Router in four display modes; the other 9 call the planner directly and run in Nano's `NanoPadMerge_test`.

**The setting: one key** (OA-77 F3):

| Key | Unset means |
|---|---|
| `persist.gammaos.gamepad.merge_external` *(name proposed)* | On |

- OA-76's two keys, `persist.gammaos.gamepad.merge.docked` and `.handheld`, were never shipped and are gone. `persist.gammaos.gamepad.merge` was retired too; since padmerge56 it is read while `merge_external` is unset, so an Off stored there stays off (`padmerge::mergeStored`, both builds). Nothing writes it.
- The toggle lives only in External Controllers (OA-77 F3): the PS3 menus' sub-section and, since the owner's 2026-12-06 answer, the legacy Settings tree's page of the same name (below). Both are rows on the one key; there is no other Merge Controllers row.

**The External Controllers sub-section** (OA-77 F1 and F3). The PS3 menus' view, `buildExtPadsSubmenu` in `NanoMenuPS3Menu.cpp`, opened from **Quick Menu > Controller** and from **Gamepad Settings > Controllers**, where the Merge Controllers rows were:

- **First, the Merge Controllers toggle** (the one key).
- **Then each attached external controller** by name, with "Player N" on the right, lowest player first. "No external controllers connected" when there are none. Where the platform lists nothing (Android until the AOSP job), "Controller list not available yet".
- **A controller's row opens Player Number:** the numbers it can take, each with the controller that has it now ("This controller" for its own). Choosing one asks the platform for it, shows the answer the shared rule gives at once (`reassigned`), and returns to the list with the cursor on that controller.
- **The list stays current:** while either level is shown, it is read again every half second (`extPadsTick`, wherever `appInfoTick` runs, so in every theme), so a controller plugged in or out, a swap carried out or the toggle changed shows. A Player Number level whose controller went closes: its id is gone, or listed with another name.
- **Where the list comes from** (OA-73): `nanoplat::ExternalPads` in `NanoPlatform.h` (`available`, `list`, `assign`, `vibrate`, `identify`). On Linux it reads padd's slots file (OA-86). Nano only shows the list and asks; the platform's controller service owns the numbers and applies the shared rule.
- **One copy for every view** (OA-73): the list, the rows' texts, the request and the checks are shared `NanoMenu` helpers in `NanoMenuPS3Menu.cpp` (`extPadsListRows`, `extPadPickerRows`, `extPadOpen`, `extPadListed`, `extPadRequest`, `extPadsDue`). The PS3 levels (`buildExtPadsSubmenu`, `buildExtPadPicker`, `extPadAssign`, `extPadsTick`) and the Settings tree's page (below) only lay them out.

**The legacy Settings tree's External Controllers** (OA-77; the owner, 2026-12-06, asked "Should the old Settings tree get the External Controllers sub-menu too?": "Yes, add it"). The tree shown from the carousel home with the PS3 XMB turned off (`persist.gammaos.nano.ps3xmb=0`, `openSettingsTree`) cannot open a PS3 level, so it has the same page in its own form (`NanoMenuSettingsTree.cpp`), under **Gamepad > External Controllers**, on both builds (OA-72):

- **First, the Merge Controllers toggle** (`gp_merge`, a builder row on the one key, on when unset).
- **Then the same rows** (`extPadsListRows`): each attached controller by name with "Player N", or "No external controllers connected", or on Android until the AOSP job "Controller list not available yet". The page shows on every platform, as in the PS3 menus.
- **A controller's row** (A, or Right as for a category) opens its **Player Number page**, a tree level over that row, so the breadcrumb ends with the controller's name (a trail wider than the screen drops its leading levels for "... > ", so the name always shows). Its rows are `extPadPickerRows`'s, the cursor on the controller's own number. Choosing one asks for it (`extPadRequest`), shows the rule's answer at once and returns to the list with the cursor on that controller; Back returns there too.
- **The list stays current** in the same way: `settingsExtPadsTick`, run by `renderSettingsTree`, reads it every half second while either page is shown (`extPadsDue`), makes the rows again with the cursor kept on its controller, and closes a Player Number page whose controller went (`extPadListed`).
- **How the tree holds them:** the tree is built once (`buildSettingsTree`); these rows are nodes made after the builder's (`mSettingsBuiltNodes`, `SettingNodeType::kExtPad` and `kExtPadSet`, `SettingNode::ownValue`, `value` and `arg`), made again on each change and dropped when the page is left. The tree shows no description lines, for these rows as for its others.

**Linux (thimsy-padd).** *Decision: a merged pad feeds `Thimsy Gamepad`*, not a second device: games must see one player-1 pad, which keeps a stable identity and its mapping files (I13, Q12).

- **`Router`** keeps the `PlayerPlan` and applies each change of it as a whole (`reconcile`, 4.2). It asks the daemon through `RouterHost` to make or take away a player's device (`createPlayer`, `destroyPlayer`) and tells it which player each pad is (`padMoved`).
- **Nano's requests and padd's answers** (`thimsy/padd_protocol.h` has the exact words; each request starts with a number one higher than the last, and padd acts once on each new one):

  | Key | Written by | Value |
  |---|---|---|
  | `sys.thimsy.padd.slots_gen` | padd | A new number after each new `/run/thimsy/padd-slots` |
  | `sys.thimsy.padd.pads` | padd | `<id>:<player>` pairs, lowest player first; about nine fit, the file has them all. An id stays while the controller is connected, over a restart of padd too, and is never given to another |
  | `sys.thimsy.padd.merged` | padd | The pad Merge Controllers put on player 1, `- <vid>:<pid> <name>` |
  | `sys.thimsy.padd.assign` | Nano | `<seq> <id> <player>`, 1 to 16, 0 Automatic |
  | `sys.thimsy.padd.identify` | Nano | `<seq> on` while the sub-section is open, then `<seq> off` |
  | `sys.thimsy.padd.pressed` | padd | `<seq> <id> [<id> ...]` while identify is on and Nano has the pad: who pressed, at most one report per controller in 250 ms |
  | `sys.thimsy.padd.vibrate` | Nano | `<seq> <id>`: a 400 ms buzz, at most once a second per controller, while identify is on |
  | `sys.thimsy.padd.vibrated` | padd | `<seq>` and `ok`, `busy`, `nomotor`, `gone` or `fail` |
  | `sys.gammaos.gamepad.session` | Nano (`nano/NanoSlots.h`) | `<seq>;<package or runner:...>`; the file's `session <seq>` line answers it |

- **`Merger`** takes any number of pads as members of one device. `mergedRoutes` sends their buttons by position. Face buttons carry the external tag (2) and the built-in pad's their own.
- **Merge room.** uinput cannot add capabilities once a device stands, so `Thimsy Gamepad` always declares every standard button (`BTN_SOUTH` to `BTN_THUMBR`), both sticks, the hat and `FF_RUMBLE`, whatever the device has. Its SDL line and RetroArch autoconfig name them. *Not checked:* whether a game minds an idle right stick on a stickless handheld, and whether analog triggers should become `ABS_Z`/`ABS_RZ` rather than keys at half travel (keys lose travel for racing games); both are the owner's to weigh with check C-13. (OA-77 follow-up 4, as recommended: the built-in pad always declares them, and triggers are L2/R2 at half travel on devices without trigger axes.)
- **The hotkey layer** reads player 1 only, all its pads as one controller (`Chords::kBuiltIn`), as Android reads gammapad's one device. No other player reaches it, the menus, Back's hold, Mouse Mode or Thimsy Keys (OA-85). So Start on one and Select on the other arm the Hotkey Combo while merged (check C-11 is restated for this), and a summon from the merged pad is player 1's (`bmap_dev` names `Thimsy Gamepad`, and whether an external pad or the built-in controls pressed).
- **Rumble** (P-42): `Router::rumbleTarget` applies `nano/NanoRumbleRoute.h`, and the daemon sends `Rumble`'s commands to the motor's node, that pad's node (one `FF_RUMBLE` effect, `EvdevSource::rumble`) or the device the Vibration Device names, stopping the last one when the route moves. Rumble is left playing when the menu opens, as on nano-144 (P-38, W40-D17). Other players' rumble: 4.4.
- **No monitor input any more** (OA-77 F2): the daemon's uevent socket, its 2 s poll and its `/sys/class/drm` reads are gone, and the display mode is no longer a watched key. `nano/NanoMonitor.h` stays for Nano's own display targeting (`NanoDisplayTargetSf.h`).
- The goldens `merge`, `players`, `external-pad`, `xbox-faces`, `xbox-triggers`, `chords` and `chords-unplug` play these rules through the Router, and `player_slots_test` has a test for each case.

**Android, before padmerge56** (kept for the history; gammapad now numbers the pads, serves the list from `/data/misc/gammapad/slots` and takes the requests, PR #145). The sub-section, the rows and the shared headers are android-surface changes on both builds now, flagged for cherry-pick to nano-144. The firmware's `ExternalPads` lists nothing yet (`available()` false): build 44's gammapad neither numbers pads by the shared rule nor says which pad has which number, and Nano's own input devices are gammapad's sources, not its players. So on Android the sub-section shows its Merge Controllers row and "Controller list not available yet" until the AOSP job. gammapad's side lives outside `nano/` and the fork carries it only as diffs, so it is a list of precise items in `TODO.md` (Controllers, Merge Controllers and External Controllers): read the one key through the header, in every display mode; capture and merge only the built-in pad and the plan's merged pad, and leave the others uncaptured so EventHub numbers them lowest-free; keep every number until its pad goes (no promotion, no renumbering); serve the same list and take the same request, under the keys padd uses, through `PlayerPlan::assign`; take `NanoRumbleRoute.h` in place of its own `RumbleRoute.h`; stop logging the old key. Until then Android still merges every captured pad, and with Controller Enable off (the default) nothing merges (section 9).

### 4.12 Player LEDs and lightbars (OA-76 Q7)

The owner: "7 do that now", with Merge Controllers' numbering ("only the first controller is player 1 along with the built in controls. The rest are players 2 - N"). Written 2026-11-30 on `step/w30-controls-answers`, not compiled (OA-36).

**The rule** (`nano/NanoPadLights.h`, header only, plain C++ with POSIX file reads and writes; the same on both builds, OA-72 and OA-73):

- **Each external pad shows its player number,** the one `NanoPadMerge.h`'s `PlayerPlan` gives it (4.7, 4.11): the merged pad shows 1, every other its own number. The built-in controls have no player LEDs.
- **Each kind of light shows the number as its own console does,** with the driver's own table, so a pad looks as it would on that console. Beyond a table's end the number wraps, as the driver's does.
- **The lights are written whenever a pad's player changes:** it arrives, it is reassigned in External Controllers, Merge Controllers is turned, or a waiting pad gets a number. They are not written when a pad leaves, and no other pad's change when one leaves (OA-77: no promotion).

**What the drivers expose** (from the drivers' sources, `torvalds/linux` master, read 2026-11-30; `nano/test/fixtures/padlights/cases.json` has a row each):

| Driver and pads | LED class devices | Where | Player n |
|---|---|---|---|
| xpad, Xbox 360 wired and wireless (`CONFIG_JOYSTICK_XPAD_LEDS`) | `xpad<N>`, one per pad; its brightness is a ring command | The USB device, two levels above the input device | `6 + (n-1) % 4`: quadrant 1 to 4 lit steadily (`xpad_send_led_command`) |
| xpad, Xbox One and Series; hid-microsoft, Xbox over Bluetooth | None | | Nothing |
| hid-playstation, DualSense | `<input dev>:white:player-1` to `-5` (0 or 1), and the lightbar `<input dev>:rgb:indicator` (multicolor: `multi_intensity` "r g b", `brightness` 0-255) | The HID device | Player LEDs centred like the PS5's (`player_ids`): 1 is the middle one, 2 the two beside it, then three, four, five (`(n-1) % 5`). Lightbar: the PS4 colours below |
| hid-playstation, DualShock 4 (and hid-sony's before kernel 5.12, the Cube's 5.4; hid-sony's Move without `global`) | `<dev>:red`, `:green`, `:blue` (0-255) and `:global` (the bar on or off) | The HID device | The PS4's colours (`player_colors`, `(n-1) % 4`): blue `0 0 64`, red `64 0 0`, green `0 64 0`, pink `32 0 32` |
| hid-nintendo, Switch Pro, Joy-Con, the Online pads (Switch 2 pads: on the input device) | `<dev>:green:player-1` to `-4` (0 or 1). A Pro Controller's or right Joy-Con's home LED is `<dev>:blue:player-5`: not a player LED | The HID device (Switch 2: the input device) | Nintendo's table (`joycon_player_led_patterns`, `(n-1) % 8`): 1000, 1100, 1110, 1111, 1001, 1010, 1011, 0110 |
| hid-sony, DualShock 3 | `<dev>::sony1` to `4` (0 or 1) | The HID device | The PS3's table (`sixaxis_leds`, `(n-1) % 10`): 1000, 0100, 0010, 0001, 1001, 0101, 0011, 1011, 0111, 1111 |

Each driver sets its LEDs itself when the pad is probed, from its own counter (an `ida`, 0 upwards in probe order), which knows nothing of Android's or Thimsy's numbers.

**Where a pad's LEDs are** (`ledSearchDirs`, `findLeds`): from the event node's real sysfs path (`/sys/devices/.../inputN/eventM`), each parent upwards, up to and including the pad's own HID device (`0005:054C:0CE6.0003`) or USB device (`1-1.4`), never past `/sys/devices` and never more than six. The first `leds/` holding names the header knows is the pad's; anything else in a `leds/` (an input device's own `::capslock`, another driver's) is left out. This is how AOSP's EventHub looks for a device's lights (`findSysfsNodes`: the first `leds/` going up), bounded so a hub's or another device's LEDs are never reached.

**Linux (thimsy-padd).**

- **`Router`** asks the daemon to light a pad (`RouterHost::lights(id, player)`) whenever its player is not the one its LEDs last showed, once the change is applied (`reconcile`). A pad that waits for a number keeps showing the last one it had: no driver has a pattern for "none". The goldens print it as `led LABEL -> pN: ...` for a node with a `leds` line.
- **The daemon** keeps each pad's real sysfs path (`listNodes`' `realpath`, `NodeEntry::sysPath`) and calls `showPlayer`. It writes once more a second later (`kLedAgainNs`), because hid-playstation and hid-nintendo register their LEDs after the input device padd sees appear, and the driver's own probe-time pattern could otherwise land after padd's *(guess: 1 s is enough; check C-12)*. A failed write is logged once per pad; a pad with no LEDs the header knows, or whose ring on a shared receiver is not certain (limit 1), is left alone. padd stopping leaves the LEDs as they are. A write can wait for the pad's output report (hid-playstation and hid-nintendo set LEDs with `brightness_set_blocking`), so the loop pauses that long, only when a number changes *(guess: a few milliseconds over Bluetooth; check C-12)*.
- **The kernel options** for each family (7.4) need `CONFIG_LEDS_CLASS` and `CONFIG_JOYSTICK_XPAD_LEDS`, and `CONFIG_LEDS_CLASS_MULTICOLOR` for the DualSense's lightbar (hid-playstation selects it) *(to list per family)*.

**Android: what AOSP 14 does, and what Thimsy's AOSP side must do.** Read from `frameworks/native` at `android14-release`:

- **EventHub** gives each gamepad the lowest free controller number when it is added (`getNextControllerNumberLocked`) and then sets `EV_LED` `ALED_CONTROLLER_1` to `4` through the key layout's `led` lines (`setLedForControllerLocked`, `mapLed`). These pads' player LEDs are LED class devices, not `EV_LED` codes, and no shipped `.kl` has controller `led` lines, so nothing lights.
- **InputDevice lights** (Android 12's `LightsManager`): `readLightsConfiguration` reads the first `leds/` going up, and keeps a name's last field only when it matches `([a-zA-Z0-9_.:]*:)?([a-zA-Z0-9_.]*):([a-zA-Z0-9_.]*)`. `PeripheralController` then composes a `Light.LIGHT_TYPE_PLAYER_ID` light from names matching `([a-z]+)([0-9]+)`. hid-sony's `sony1` to `4` compose one; hid-playstation's and hid-nintendo's `player-1` never do (the `-` fails both patterns), and a lone `xpad0` is one light, not a player-id light. `red`, `green`, `blue` and a multicolor LED compose an RGB light.
- **Nothing in the framework sets a player id.** Only an app's `LightsManager` request (`LightsRequest` with `Light.LIGHT_TYPE_PLAYER_ID`) does, and only for the pads above whose names compose *(frameworks/base from memory: InputManagerService only passes on an app session's requests; to confirm in the AOSP job)*. So on Android 14 every pad shows its driver's own count, which matches neither EventHub's controller numbers nor Thimsy's.
- **Decision (recommended, built on Linux; for the owner to confirm):** the owner of the numbers writes the LEDs, with the same header. On Android that is gammapad (root; after the AOSP job it keeps the `PlayerPlan`): it runs `padlights::showPlayer(eventSysPath("/sys", eventN), player)` on every gamepad node, captured or not, on every plan change and a second later. Nano writes no LEDs, so each build has one writer. With gammapad not running (Controller Enable off, the default), nothing sets them, as with Merge Controllers (section 9; Q2's catch-up recommends gammapad on by default). *Not chosen:* patching EventHub to light pads from its controller numbers, which is a `frameworks/native` change and numbers a merged pair as two players. The items are in `TODO.md` (Controllers, Player LEDs).
- An app's own `LightsManager` request still wins until the next number change; that is Android's behaviour and Linux has no such API.

**Limits, as written.**

1. **An Xbox 360 wireless receiver with two or more pads on:** xpad puts every pad's `xpad<N>` on the receiver's one USB device, numbered by its own counter, and sysfs does not say which is which. The order of arrival does: xpad registers a pad's LED just before its input device and takes it away just before it (`xpad_init_input`, `xpad_deinit_input`, kernel 7.3.5). So padd notes each pad's own ring as the pad comes, the one ring no other pad that is still there has (`pickRing`), and lights it through that ring from then on; pads switched on one after the other each show their number. Where it is not certain (two pads that came on together, or were on before padd started), padd writes nothing and those pads keep what their rings show, normally the driver's own quadrant. From the driver's source, not seen on a receiver yet (check C-12).
2. **Pads whose drivers expose no LEDs** (Xbox One and Series, most third-party pads through hid-generic or xpad's XInput mode, 8BitDo pads) show nothing; nothing can be done from user space.
3. **Older kernels name LEDs differently** (hid-sony handled the DualShock 4 before 5.12 with the same colour names, which the header takes; hid-nintendo came in 5.16). Check C-12 confirms the names on each family's kernel and on the Cube's 5.4.

The shared cases, `nano/test/fixtures/padlights/cases.json` (one row per driver, with its source; the search cases), are run by Nano's `NanoPadLights_test` (with the walk and the writes on a fake sysfs tree), and by `tools/nano-tree/tests/test_padlights.py` against the drivers' tables written once more in the drivers' own form (so the table is checked before any build). padd's `shared_cases_test` checks, over every players case, that each pad's LEDs were last asked to show its player and that only the pads whose player changed were asked; `replay_test` and the `merge` and `external-pad` goldens show the writes.

### 4.13 How many players a program gets (OA-85, OA-86)

padd reads `/usr/share/thimsy/padd/players.txt`: Android's table (`mods/gammapad/players.txt`) with Linux's rows after it (`linux/package/thimsy-padd/players-linux.txt`), where a later row replaces an earlier one. The players past the number are silent.

| Program | Players | Where the rest is decided |
|---|---|---|
| RetroArch | 16 | The core and the multitap table |
| Flycast, Joey64 | 4 | All four devices stand from the start |
| Mupen64Plus | 4 | Those there at the launch |
| YabaSanshiro 2 | 2 | |
| PPSSPP, ScummVM, SeedlessDS | 1 | |
| PortMaster's list, the browser | 1 | A menu: player 1 only |
| A port, any program with no row | 16 | |

### 4.14 Who may write to a device (ROOT-ORDERS-5)

A write to an event node is a press for every reader. Group `input` reads every node and writes only to padd's gamepads (Thimsy Gamepad and the players' devices), whose force feedback is a write; the overlay's Nano does not open those and has the pads from the tap (4.8). padd lists the devices it made in `/run/thimsy/input/devices` (`thimsy/input_devices.h`), rewritten when one is made or goes, and thimsy-session sets the nodes by it (`linux/docs/session.md`, "Input devices"). A keyboard or pad that a port makes through `/dev/uinput` is not on the list: only the port's own programs read it, never Nano or the session. padd does not take one either: a virtual node is a candidate for a `device.json` source only until the pad first stands, and is never an external pad (4.1). A pad padd leaves to games (4.2) is readable and has no rumble.

---

## 5. Face buttons and ABXY Swap: the contract

### 5.1 Codes on padd's devices

- **Thimsy Gamepad** keeps I13's layout, the kernel's `gamepad.rst`: `BTN_SOUTH` bottom, `BTN_EAST` right, `BTN_NORTH` top, `BTN_WEST` left.
  - `device.json` maps each device's print to it. The ARC's map is positional for all four: B to SOUTH, A to EAST, X to NORTH, Y to WEST, as a Nintendo print sits.
  - Its SDL line maps `NORTH` to `y` and `WEST` to `x`. Without that line, SDL's automatic mapping takes `BTN_X` (the same code as `BTN_NORTH`) as `x`, and the X/Y pair would cross *(the audit's reading of SDL2; check C-9)*.
- **Thimsy Player 2 to 16** have the same codes, whatever pads are behind them (OA-85).
- **Drivers do not agree on the top and left buttons** (read from the drivers' source, `torvalds/linux` master, and AOSP 14's key layouts, 2026-12-01; OA-76 Q10). `nano/NanoPadStandard.h` keeps one table per code family, and every place that reads a pad's buttons by position reads them through its family: padd's hotkey layer (6), a pad's routes into its player's device (4.2), Nano's menus (5.4). The table, with its sources, is `nano/test/fixtures/padcodes/drivers.json`:

  | Family | Drivers | Left (X, Square, Nintendo Y) | Top (Y, Triangle, Nintendo X) | Other buttons | AOSP 14 layout |
  |---|---|---|---|---|---|
  | `Standard` (`gamepad.rst`) | hid-playstation (DualSense, DualShock 4), hid-nintendo (Switch Pro, Joy-Con), hid-sony (DualShock 3), padd's `Thimsy Gamepad`, and every pad not below | 308 `BTN_WEST` | 307 `BTN_NORTH` | L1 310 to R3 318 | `Vendor_054c_Product_0ce6.kl`, `_05c4_Version_8111.kl`, `Vendor_057e_Product_2009.kl`: 308 `BUTTON_X`, 307 `BUTTON_Y` |
  | `XInput` | xpad (every Xbox and Xbox 360 pad over USB, and third-party XInput pads: the driver decides, not the vendor); the Xbox pads over Bluetooth (hid-microsoft, which gives them `MS_QUIRK_FF` only and remaps no button, or hid-generic through uhid); every other pad hid-generic drives, but for the two rows below, Sony's, Nintendo's and the 8BitDo pads nobody has read (hid-input.c gives button n the code 303 + n, and most makers number the left button 4 and the top 5: the Razer Raiju Mobile, the 8BitDo Ultimate 2C over Bluetooth) | 307 `BTN_X` | 308 `BTN_Y` | as Standard; some Bluetooth firmware sends View as `KEY_BACK` (158) and Xbox as `KEY_HOMEPAGE` (172) | `Generic.kl`, `Vendor_045e_Product_028e.kl`, `_02fd.kl`: 307 `BUTTON_X`, 308 `BUTTON_Y` |
  | `XboxBtLegacy` | the Xbox One S pad's first Bluetooth firmware, 045e:02e0, through hid-generic | 306 `BTN_C` | 307 | LB 308, RB 309, View 310, Menu 311, the stick clicks 312 and 313, Xbox `KEY_MENU` (139) | `Vendor_045e_Product_02e0.kl` |
  | `NintendoPrint` | the 8BitDo SN30 Pro in Android (D-input) mode, 2dc8:6101, through hid-generic: numbered by its Nintendo print | 308 | 307 | bottom 305, right 304, Home 306; the rest as Standard | `Vendor_2dc8_Product_6101.kl` |
  | `DirectInput` | the 101 pads of `kDirectInputPads`, through hid-generic: most wired PlayStation and Switch pads and fight sticks of other makers (HORI, PowerA, PDP, Mad Catz, Qanba, Razer, Brook), the Scuf Vantage; and the Logitech F710 with its switch on D (046d:c219, driver `logitech`) | 304 | 307 | bottom 305, right 306, L1 308, R1 309, L2 310, R2 311, Select 312, Start 313, the stick clicks 314 and 315, Home 316 | `Vendor_0f0d_Product_00c1.kl`, `Vendor_1532_Product_1009.kl`, `Vendor_2e95_Product_7725.kl`, `Vendor_046d_Product_c219.kl`; none for most |

  - The rule (`padCodesFor`): a phys that names a family first (`thimsy-padd/p<N>/x/...` XInput, `/l/` the legacy pad, none for `gamepad.rst`, which is all padd makes since OA-85; gammapad's `gammapad-virtual` is XInput, as `Generic.kl` reads it); then the driver `xpad`; then 045e:02e0; then any Microsoft pad (vendor 0x045e, or the driver `microsoft`); then the driver `hid-generic`, by the ids (`hidGenericCodes`): the pads of `kDirectInputPads` `DirectInput`, the 8BitDo SN30 Pro by AOSP's layout, the 8BitDo Ultimate 2C (2dc8:301b, taken as XInput from its Xbox print, and the Cube reads it through `Generic.kl`) and every other maker's XInput, but Sony (054c), Nintendo (057e) and 8BitDo's other pads (2dc8), which number by their print and carry both prints, `Standard` until one is read; three pads whose own driver leaves the buttons as hid-input.c numbers them go by their ids too (`numberedByItsMaker`: the F710 on D, 20bc:5500 with driver `betop`, which is the GameSir G3w and Betop pads, and Samsung's GamePad 04e8:a000); otherwise `Standard`. padd reads the driver from sysfs (`<input device>/device/driver`); Nano does the same for every device it opens (root on Android).
  - `kDirectInputPads` was made with `tools/nano-tree/directinput_pads.py` (2026-12-28, not by the build) from SDL_GameControllerDB's Linux lines and AOSP's layouts, without the ids a driver our image builds claims; each id's own line is in `nano/test/fixtures/padcodes/directinput.txt`. The lines give the order. That the codes start at 304 is AOSP's word for eight of the pads, the maker's descriptor's (quoted in hid-bigbenff.c, which our image does not build) for Bigben's PS3 pad 146b:0902, and likeness for the rest: check C-5. Not covered, no evidence for them or an order no family has: 046d:c218, 044f:b323, pads with Select, Start or a shoulder button elsewhere (0010:0082, 047d:4006, 06a3:040b, 06a3:040c, 0738:3285, 0e8f:3013, 14d8:6208), and pads that number top, right, bottom, left from 304 (12bd:d015) or left, top, bottom, right (056e:2010).
  - SDL agrees: its Linux lines for these pads (`030000005e0400008e02000014010000` x:b2, `050000005e040000200b000013050000` x:b3, `030000004c050000c405000011810000` x:b3) resolve, through SDL's button numbering, to the codes above (`tools/nano-tree/tests/test_padcodes.py`).
  - `controller_layout_plan.md` section 1 item 3 says AOSP's Switch Pro layout maps by label. AOSP 14's `Vendor_057e_Product_2009.kl` maps by position ("labeled as B but should really produce keycode A"); the plan's note is out of date.
  - Older kernels may differ (a 2022 patch tried label-based Joy-Con faces; master is positional), and Bluetooth firmware varies: check C-5 confirms the codes on each family's kernel.

### 5.2 By position with Swap off

- **Built-in pad:** `device.json` gives positions.
- **The RG ARC's built-in pad (CU-ARCD-LABELS-1):** under every program but RetroArch, and in Mouse Mode over any, padd exchanges its A with B and its X with Y first, so printed A is Xbox A (`a`), B is B, X is X and Y is Y. The rule is `padd::facesByPrint`: `face_layout` `saturn` and `sys.thimsy.game.kind`. For Joey64 only A and B are exchanged: it has the ARC's X and Y by their print already (`padd::xyCrossed`). It comes before a merged controller's buttons, ABXY Swap and Button Remap, and after the hotkey layer; the tap has none of it.
- **External pads:** the game's mapping gives positions.
- **Nintendo-print pads, such as the Switch Pro:** what a game gets depends on the kernel driver and SDL.
  - `SDL_GAMECONTROLLER_USE_BUTTON_LABELS=0` makes SDL report the bottom button as `a` *(check C-9)*.
  - RetroArch's udev autoconfig profiles are positional (RetroPad) *(check C-1)*.

### 5.3 ABXY Swap

- **What padd does.** While Swap is on, padd exchanges `BTN_SOUTH` with `BTN_EAST`, and `BTN_NORTH` with `BTN_WEST`, on every device's output. That is `nanoabxy::swapped` and gammapad's step 1b.
- **Why it works on every driver.** The swap exchanges codes within the bottom/right pair and within the top/left pair. xpad and the `gamepad.rst` drivers put bottom and right on `SOUTH`/`EAST`, and top and left on `NORTH`/`WEST`, in one order or the other. So the swap gives "A where B was, X where Y was" whatever order a driver uses within a pair, and the game's own mapping does the rest.
- **Player 1 only** (OA-85, replacing OA-69 Q14's every pad): `Thimsy Gamepad`, whichever of player 1's pads is pressed.
- **By the pad's code family** (5.1, OA-76 Q10). *Until OA-85, when each pad had a device in its own codes:* A mirror swaps the codes of the positions in its pad's own family. That is the same exchange on `gamepad.rst` and XInput pads, but the Xbox One S pad's first Bluetooth firmware (045e:02e0) has X on 306 and LB on 308: its 306 and 307 swap and its LB is left alone (a fixed 307/308 exchange would have swapped its Y with its LB). Only face buttons of the family carry the tag.
- **When Swap changes during play.** A face button held at the moment is released on its old code and pressed on its new one in the same batch. A button pressed before the change and released after it is never released on the wrong code.

### 5.4 The tag and Nano

- **The tag.** Before every face-button event on every padd device, padd sends `EV_MSC MSC_SERIAL`:
  - **1** for a Nintendo print: the built-in pad when `face_layout` is `nintendo` or `saturn`;
  - **2** for every external pad, a Switch Pro (vendor `0x057e`) too, as gammapad tags every pad but its built-in one (`kSourceXbox`), so a pad behaves the same in Nano's menus on both builds (OA-72). Whether a Nintendo-print pad should be 1 is question Q5 (check C-5).
- **The values are gammapad's** (`VirtualGamepad::writeEvent`, P43:190975). Games ignore `EV_MSC`.
- **Nano's change.** `nanoabxy::isGammapadPad` accepts a phys starting `thimsy-padd/` as well as `gammapad-virtual`. With that change, `unswap`, `modelCode` and `gameCode` work unchanged on Linux:
  - Tag 1 with Swap off: Nano swaps back to the print. On the tap the ARC's printed A arrives as `EAST` and Nano reads it as `SOUTH`, so printed A confirms.
  - Tag 2 with Swap off: nothing changes. Xbox A is the bottom button, and it confirms.
  - Swap on: padd has swapped the codes, and `unswap`'s `gameSwap` undoes it. Nano still reads the print.
- **The top and left buttons by position, on both builds (OA-76 Q10; written, not compiled).** Nano's menus, prompts and pad model name the left button `BTN_WEST` and the top `BTN_NORTH` (`NanoMenuInput.cpp`:1421: the prompt `x` is `BTN_WEST`; the menus' Square is `BTN_WEST`). xpad's left button arrived as `BTN_NORTH`, so an Xbox pad's X and Y were crossed in Nano's menus, on Android as on Linux. Now `NanoAbxy::unswap` first turns every key into the `gamepad.rst` code of its position through the device's code family (5.1): read once per open device from its phys, ids and driver (`codesOf`), and on Linux's tap from the family padd sends in each batch's pad record (`TapServer::send`'s value; `readTap` gives it to `setCodes`). Then:
  - bottom and right as before: a Nintendo print (tag 1) exchanged back to its print, ABXY Swap undone;
  - top and left: ABXY Swap undone only; they stay at their positions (before, tag 1 also exchanged them, which matched gammapad's virtual pad but crossed Linux's `Thimsy Gamepad`, whose codes are `gamepad.rst`'s: the ARC's printed X read as Y in Nano on Linux);
  - `modelCode` exchanges only the bottom and right buttons for an Xbox print: its top and left buttons are already where the built-in pad's model has them.
- **On Android, through gammapad.** The virtual pad's family is XInput, so the built-in pad reads exactly as before. An external pad gammapad passes through with its driver's codes is read with the virtual pad's family: an Xbox pad is now right, and a DualSense's Square and Triangle read crossed, as Android apps read them through `Generic.kl` today. gammapad translating every captured pad into its virtual pad's family is an AOSP-job item (section 9, `TODO.md`). With gammapad off, each pad is read through its own driver's family, so every pad is right.

### 5.5 Walk-through

| Pad and button pressed | Swap off: code out → game | Swap on: code out → game | Nano's menus read |
|---|---|---|---|
| ARC, printed A (right; the kernel's `BTN_EAST`, CU-ARCD-2), in RetroArch | `EAST` → right (RetroPad A) | `SOUTH` → bottom (RetroPad B) | A (confirm) |
| ARC, printed B (bottom; the kernel's `BTN_SOUTH`), in RetroArch | `SOUTH` → bottom (RetroPad B) | `EAST` → right (RetroPad A) | B (back) |
| ARC, printed A, in every other program (CU-ARCD-LABELS-1) | `SOUTH` → Xbox A | `EAST` → Xbox B | A (confirm) |
| ARC, printed B, in every other program | `EAST` → Xbox B | `SOUTH` → Xbox A | B (back) |
| ARC, printed X (top), in every other program | `WEST` → Xbox X | `NORTH` → Xbox Y | the top (`BTN_NORTH`) |
| ARC, printed Y (left), in every other program | `NORTH` → Xbox Y | `WEST` → Xbox X | the left (`BTN_WEST`) |
| Xbox pad, A (bottom) | `SOUTH` → bottom | `EAST` → right | A (confirm) |
| DualShock 4, Cross (bottom) | `SOUTH` → bottom | `EAST` → right | A (confirm) |
| DualShock 4, Square (left) | `WEST` → left (Xbox X) | `NORTH` → top (Xbox Y) | the left (`BTN_WEST`; the prompt `x`) |
| Xbox pad, X (left; xpad sends 307, `BTN_X`) | 307 → left (the game's mapping for xpad) | 308 → top | the left (`BTN_WEST`), read through XInput (OA-76 Q10) |
| Xbox One S on its first Bluetooth firmware, X (left, 306) | 306 → left | 307 → top (its LB, 308, never swaps) | the left (`BTN_WEST`) |
| Switch Pro, B (bottom) *(codes per C-5)* | → bottom | → right | A (confirm), as on Android today (Q5) |

---

## 6. The hotkey layer on every pad

The layer is `overlay.md` 5.2 and 5.3, with the same timings and the same router. It is a pure core, `Chords`, with time passed in as `Rumble` has it, and its own timerfd in padd's loop. What Q14 changes is where its input comes from.

### 6.1 Its input

Chords reads every padd device's key events before the swap and before withholding. Each event comes with its controller:

- `-1` for every built-in source, so the built-in pad counts as one, as `nanoComboController` does (PWM :2884);
- the player number for each mirror.

The rules:

- **The rules are Nano's own, not copies** (OA-73). Chords includes the headers both builds compile:
  - the function button's tap and hold: `nano/NanoDeviceKeysRules.h` (`devkeys::functionRelease`, `functionHold`, `kFunctionHoldMs`, `kRecoveryHoldMs`);
  - the Hotkey Combo: `nano/NanoHotkeyCombo.h` (`hkcombo::resolve`, `boolValue`, `step`), build 43's header;
  - which button a hotkey or Button Map setting names: `nano/NanoPadStandard.h`, by position (BUTTON_Y is the top button, as Android's keycode is), with each controller's keys read through its pad's code family first (`Chords::setControllerCodes`, 5.1): an Xbox pad's X (307) is the left button, its Xbox button (`KEY_HOMEPAGE` or `KEY_MENU` on some Bluetooth firmware) its function button.

  What stays padd's: which device a key came from, withholding through the devices' key hooks, the deadlines, and the rules Android keeps in `ThimsyHotkeyController` (function + Start, the Button Map Button, the Quit Game Button's 1 s, or its release with Hold to Quit off), which both are held to through `cases.json`'s `chords` section.
- **Function button:**
  - `pad.hotkey.button` on the built-in pad;
  - `BTN_MODE` from any padd device, so an external pad's guide button counts, as `BUTTON_MODE` from a gamepad does on Android (P-14).
- **"Physically held"** is the union over all pads, as `getKeyCodeState(-1, SOURCE_ANY)` is (PWM :2906-2915). Function on the built-in pad plus R1 on an external pad is a chord.
- **The Hotkey Combo** needs both of its buttons from one controller. Its 3 s hold to quit also needs no other pad button held when the combo is made. The pad buttons are Android's `comboOtherButtons`: A, B, X, Y, L1, R1, L2, R2, L3, R3, Start, Select and the d-pad's keys, less the combo's own two. A capture button, a paddle, Home or the function button held does not stop it. No time window applies (`DECISIONS.md` CU-HOTKEY-HOLD-2). Controller Bindings must not be 0 (P-25). There is no combo until the user chooses one (CU-COMBO-DEFAULT); every pad button then reaches the game as it is pressed. A chosen L3 + R3 is Start + Select where the device's own pad lacks one of them (`Router::stickClicks`; Nano reads `ro.thimsy.device.stick_clicks`), and has Start + Select beside it while a controller without them is part of player 1 (`hkcombo::startSelectToo`; CU-COMBO-DEFAULT-2 and -3).
- **Every hotkey runs as its button is let go** (owner, 2026-12-27; `DECISIONS.md` CU-ARCD-RA-MENU), once, the function button or the combo still held or let go before it: `hkcombo::Waits`, in the same header, keeps what each held button was pressed for, and Android's `ThimsyDeviceKeys.Waits` is the same rule. No timer runs for it. The menu opening or closing, the game ending or changing, Universal Hotkeys turned off and the pad going forget the wait; the button's release still stays from the game. Only the holds act while held: quit, home, the recovery and the Quit Game Button's 1 s.
- **Start + Select + L1 + R1 opens the emulator's own menu** (`DECISIONS.md` CU-ARCD-RA-MENU-8), pressed in any order, and runs no hotkey. `hkcombo::step` sees the press that makes all four down on one pad, drops whatever another button waited for (the Quit Game Button's 1 s too), and lets no hotkey run until Start and Select are up. Over a game whose profile has a `menu` key (`HotkeyRouter::opensMenu`, `Chords::setOwnMenu`) that press stays from the game, the others are let go in it (`Chords::takeLetGo`, `Merger::letGo`), and the action runs once as the first of L1 and R1 is let go; with an `own_button` in the profile (Flycast's Select, `HotkeyRouter::menuButton`) only if that button was the last. Over RetroArch, which opens its own menu (6.4), and a program with none, the game gets all four: with Start + Select as the Hotkey Combo those kept back are given back by the press that completes them (`kGiveBack`, `Chords::takeGiven`; the Merger sends them before it), with any other they were the game's all along. With the Hotkey Combo on L3 + R3 or off, `menuCombo_` does only this on Start + Select. The hold to quit was cancelled by the first shoulder button already. Mouse Mode's Select + R1 held 2 s does not count with Start held.
- **The Button Map Button** is matched by the physical position of the press, which is the code before the swap, through ABXY Swap as `buttonMapKeycode` resolves it. **The Disc Swap Button** (`persist.gammaos.hotkeys.disc`, `FACE_WEST` by default) is matched the same way, before the swap, but is a hotkey: function or the combo + it runs the profile's `disc_next`, checked ahead of the other hotkey buttons, and nothing with Universal Hotkeys off (W40-D5b, 11.12). **The hotkey buttons** are matched by the position games see, after the swap. Chords' decisions are held to the shared `nano/test/fixtures/devkeys/cases.json` cases (`shared_cases_test`: `function_release`, `function_hold`, `function_is_home`, `hotkey_combo`, `combo_step`, `combo_other_buttons`, `chords`).
- **Settings it reads from the store:**
  - `persist.gammaos.hotkeys.{enable, save, load, fastforward, rewind, quit, quithold, combo, startselect, buttonmap}`;
  - `persist.gammaos.gamepad.abxy_swap`;
  - `sys.gammaos.bindings.enabled`;
  - `persist.gammaos.nano.mode_quick_settings` (Toolbox's "%s Button Opens Quick Menu", PADD-CHORDS);
  - and, not settings, `sys.thimsy.game.pid`, `sys.thimsy.overlay.path` and `sys.thimsy.padd.fn_used` (PADD-CHORDS, 11.9).

- **Start+Select LED** (RGB-LED, `DECISIONS.md` CU-RGB-LED-12): while `persist.gammaos.startselectled` is `1`, the Router's `core/StartSelect` writes `sys.thimsy.padd.startselect` `1` when Start and Select are held together on one pad and `0` when that ends, on a change only; thimsy-session's `Leds` module flashes the LEDs on it. It only watches the key hooks' edges, so it flashes whether or not the game gets the two. Its keys are in `padd_settings.d/leds.inc`, the setting watched but not in `kPaddSettings` (Nano's row is `settings.d/rgb.inc`'s, behind `Cap::Leds`).

  Defaults are as `NanoMenuPS3Menu.cpp`:9832-9842. The key names are libthimsy's `thimsy/padd_protocol.h`, whose `kPaddSettings` table is also the list Nano's Linux Settings accepts, so padd reads no key a Settings row cannot write. A package adds its keys in its own `libthimsy/include/thimsy/padd_settings.d/<name>.inc` (`THIMSY_PADD_KEY`, `THIMSY_PADD_SETTING`, `THIMSY_PADD_WATCH` lines), never in the header: the header takes the seven fragments in by `__has_include`, so `kPaddSettings` and `kWatchedKeys` are the base lists plus the packages' entries in no particular order, looked up with `isPaddSetting()` and `isWatched()`, and its `static_assert`s refuse a key listed twice or a setting padd would not hear change (CU-REG-BUILD-6).

### 6.2 What it withholds from the game

While a stage runs (`sys.thimsy.stage.pid` is set), or with no stage while the session's game runs (`sys.thimsy.game.pid`, PADD-CHORDS), Chords withholds, on the device the press came from:

- the function button's press and release (unless Toolbox's "%s Button Opens Quick Menu" is off: then the button is the game's; not where the device has no Back button, whose only way to the menus it is: the row is a fixed On there);
- a declared Back key's press and release, sent to the game when it is let go if it was a tap (11.9);
- every key used in a chord, its press and its release (but the four of Start + Select + L1 + R1 over RetroArch or a program with no menu: the game gets them all). With Universal Hotkeys off only Start, Select and the Button Map Button make one with the function button; any other key is the game's, as on Android.

The Hotkey Combo's two buttons are withheld too (owner, 2026-12-30; `DECISIONS.md` CU-HOTKEY-HOLD-1): each from its press on. Let go without the other one having been down, the game gets it then as a tap, a press and its release 100 ms later (`Chords`' tap action, `Router::comboTap`, `Merger::setTapped`). If the two were a chord, neither is sent, nor any other button pressed meanwhile, until each is let go. The sticks and the d-pad go through `nano/NanoChordAxes.h` in the Merger: at rest as the chord begins they read at rest for the game until it is over and they were let go; moved already, they stay the game's until let go. A menu opening, the game ending, a changed setting and the pad going forget a kept button and send nothing. The emulator's menu: the last of the four stays from the game, and those it has are let go early. On the home, only a button with a Custom Button Actions rule is withheld (11.11), so Nano's own chords work as today (P-55).

**Analog triggers in a chord** (`core/TriggerGate.h`, parity-10; HOTKEYS.md item 7, the owner's decision of 2026-12-16, as gammapad has it on Android): while a trigger chord is on -- over a game with the menu hidden, Universal Hotkeys on, and a function button held and the system's, or the Hotkey Combo armed with Controller Bindings on (`Chords::triggerChord`, Android's `triggerChordAllowed`; a function button that went down with the menu shown is the menu's, so held on after the menu closed it is no chord, for the triggers or the keys) -- a trigger axis the chord took reads at rest for the game, on Thimsy Gamepad's `ABS_Z`/`ABS_RZ` where the layout has them (player 1's pads alone make chords, OA-85; the other players' triggers always reach the game). A trigger already held past half travel when the chord started stays the game's until it falls below three eighths; one resting short of half travel is taken and given back at its value; one still pulled when the chord ends stays held back until let go. A trigger with no key of its own (an xpad pad's `ABS_Z`/`ABS_RZ`) sends the hotkey layer a synthetic `BTN_TL2`/`BTN_TR2` edge at half travel, let go below three eighths (128 and 96 of 255, `Merger.h`'s constants, on each axis's own range), so function + L2/R2 fires from any pad of player 1's; the synthetic key is the hook's only and is never declared or emitted, so each game's mapping for the pad still fits. On the ARCs Thimsy Gamepad has no trigger axes (merge room adds the buttons, the right stick and the hat, not trigger axes), so a merged pad's triggers are the `BTN_TL2`/`BTN_TR2` keys the layer already withholds, and the gate's Merger side is for a future device whose `device.json` gives the pad trigger axes. A trigger axis also reads at rest while the layer keeps its side's L2/R2 key, real or synthetic, until that key is let go: a chord press that came in the same report as the function button, and a Custom Button Action's rule on L2/R2 (11.11), which on an axis-only pad acts at half travel and holds the axis at rest until it falls below three eighths. A trigger whose key the layer keeps as a chord comes on is the chord's, not held from before: on a pad with the key and the axis both, the rest of that pull after the key is let go stays held back until the chord ends and the trigger falls below three eighths.

### 6.3 What it replaces

- ~~The session's `KeyMachine` quit combo (`KeyMachine.h`:17-19; `Evdev.h`:4-7, the Thimsy Gamepad reader) goes once the 3 s hold lands (OA-69 Q3).~~ *Gone (STAGE-2, W40-D1, CU-W40-D1-3).*
- The hold's quit runs the profile's quit through the router (PADD-ROUTER, 11.10): `exit`, the stage's `close`; the session's `quit-game` only without a stage.

### 6.4 RetroArch's own menu combo

L1 + R1 + Start + Select (`input_menu_toggle_gamepad_combo = "3"`; `HOTKEYS.md`, "RetroArch's own menu"). Android's is the same since 2026-12-27 (`DECISIONS.md` CU-ARCD-RA-MENU-3). RetroArch has no hotkey button on either, on Linux neither in its settings file nor in padd's autoconfig, so the pad's buttons are read with Select held. The first-boot `retroarch.cfg` has it. A file that is there already gets it once, from None (0, RetroArch's default), L3 + R3 (2) or the 7 Nano moved, by the `onceIfDefault` rule in `mods/hotkeys/linux/retroarch.json`; what the user picks after that stays, None included. `raComboSync` runs after that rule and still moves an L3 + R3 the user picks off an L3 + R3 Hotkey Combo. The same rule sets `menu_swap_ok_cancel_buttons` to `false` once: RetroPad A, which padd's autoconfig puts on the right button, then confirms in the menu.

---

## 7. Changes per component

### 7.1 thimsy-padd (`linux/src/thimsy-padd`)

| Where | Change |
|---|---|
| `src/core/PadClass.*` (new, pure) | `classifyNode` (4.1) from sysfs bitmaps, properties, bus and the virtual flag |
| `src/core/Mirror.*` (new, pure) | One external pad: pass-through, swap, tag, withholding hooks, intercept with suppression, release on drop, resync (4.2, 4.8) |
| `src/core/Chords.*` (new, pure) | The hotkey layer (section 6, `overlay.md` 5.2-5.3) |
| `src/core/Players.*` (new, pure) | The lowest-free numbering (4.7) |
| `src/core/Merger.*` | Swap and tag on Thimsy Gamepad's output. The layout declares `EV_MSC`/`MSC_SERIAL`. A withholding hook for Chords |
| `src/io/UinputSink.*` | `DeviceSetup` gains phys, properties, the MSC bit, a set of FF bits and a source `ff_effects_max`. A pass-through FF handler that takes the whole `ff_effect` (4.4) |
| `src/io/EvdevSource.*` | Opening a node found by the classifier. FF pass-through (`EVIOCSFF`, `EVIOCRMFF`, `EV_FF` writes) |
| `src/io/Control.*` | Watches the swap and hotkey keys. Publishes `sys.thimsy.padd.players`. Sends the tap's pad record |
| `src/main.cpp` | `scan()` classifies the nodes that are not sources. New epoll kinds for mirror sources and mirror uinput fds. The chord timer. ~~Stopping rumble at intercept~~ (removed, Q3, W40-D17) |
| `tests/` | Traces for an external pad mirrored (`external-pad.golden` changes from "ignore" to a mirror), Swap on and off and a change while held, tags, intercept on a mirror, a pad removed while held, player numbering, FF pass-through, and Chords cases ported from `HOTKEYS.md` |
| `README.md` | The new responsibilities |

### 7.2 Nano

- `nano/NanoAbxy.h`: `isGammapadPad` also accepts the phys prefix `thimsy-padd/`. This is an Android-shared file. The change does nothing on Android, where no device has that phys, and it is flagged for cherry-pick to nano-144.
- `nano/NanoAbxy.h` and `nano/NanoPadStandard.h` (OA-76 Q10, android-surface): every device's keys read through its code family before the print and the swap (5.4), on both builds; flagged for cherry-pick to nano-144, **held** until gammapad translates each captured pad to XInput codes and check C-5A confirms the `gammapad-virtual` row (`TODO.md`, Xbox pads' X and Y): cherry-picked alone, it crosses a DualSense's, Switch Pro's or DualShock 3's top and left buttons in Nano's menus on Android with gammapad on.
- `nano/platform/linux/InputPolicy.*`: `readTap` handles the pad record and keeps `NanoAbxy` state per player. The `pollInput` wiring is already planned (G7-input, FEATURE-GAPS Q-5).
- Environment: `SDL_JOYSTICK_HIDAPI=0`, `SDL_JOYSTICK_DISABLE_UDEV=1` (pads that join mid-game, CU-SEEDLESS-PIN-5) and `SDL_GAMECONTROLLER_USE_BUTTON_LABELS=0` for every game. The stage's spawn already has the first two. `Launcher.cpp` writes all three, with `SDL_GAMECONTROLLERCONFIG_FILE`, into launch.json's `env` for every launch (LAUNCH-NANO, CU-LAUNCH-NANO-5), and into the child's environment under the test switch.
- Settings: accept `persist.gammaos.gamepad.abxy_swap` and the hotkey keys on Linux, and show their rows (`tools/nano-tree/prefs.json`).
- Launch provisioning: hotkey binds and, once, the emulators' players (4.7, OA-86; NanoHotkeys with Linux paths), and `SDL_GAMECONTROLLERCONFIG_FILE`.

### 7.3 thimsy-session

~~Drop `KeyMachine`'s quit combo and the Thimsy Gamepad reader once Chords quits.~~ *Done (STAGE-2, W40-D1, CU-W40-D1-3): the session reads no gamepad and no `pad.hotkey.quit_combo`.* Power, volume and the lid stay the session's.

### 7.4 The root and the kernel

- `/usr/share/thimsy/input/`:
  - `gamecontrollerdb.txt` with the Thimsy Gamepad line;
  - RetroArch's autoconfig for Thimsy Gamepad;
  - the udev autoconfig profiles for common pads (F.2's directory, not created yet).
- Kernel options for common pads: xpad, hid-playstation, hid-nintendo, hid-microsoft, `uhid`/`hidp` for Bluetooth, and `INPUT_FF_MEMLESS`; for the player LEDs (4.12), `LEDS_CLASS`, `LEDS_CLASS_MULTICOLOR`, `JOYSTICK_XPAD_LEDS` and hid-sony. Only `CONFIG_INPUT_UINPUT` is set by Thimsy today (`linux/board/rk3566/linux.d/00-base.fragment`:22); the rest come from ROCKNIX's base config *(to list per family)*.

---

## 8. Tests and device checks

**Host (when builds resume, behind the memory guard):** padd's `make check`. `shared_cases_test` runs Nano's `cases.json` through Chords (the sections Android's Java and C++ tests run, and the `chords` section ThimsyHotkeyController's test should run too); `padclass_test` runs the shared `nano/test/fixtures/padclass/nodes.json`; the goldens drive the daemon's own Router and print its store writes; `mappings_test` holds the SDL index rule to SDL's and RetroArch's own lines for an xpad pad. Nano's host tests gain `NanoAbxy_test`, `NanoHotkeyCombo_test` and the `NanoPadStandard.h` check in `NanoButtonMap_test`, and `NanoPadLights_test` runs the shared `nano/test/fixtures/padlights/cases.json` (4.12). The code families (5.1): `NanoPadStandard_test` and padd's `shared_cases_test` run `nano/test/fixtures/padcodes/drivers.json` (padd's through the hotkey layer and the mirror's swap), `NanoAbxy_test` reads each family's top and left buttons, the `xbox-faces` golden drives an xpad pad, a DualSense and the legacy Xbox One S pad through Swap and the Button Map Button, and `tools/nano-tree/tests/test_padcodes.py` holds the rows to the drivers', AOSP's and SDL's own lines now.

**Device checks.** Each one has a pass rule:

| Check | What | Pass |
|---|---|---|
| C-1 | Identity: an Xbox pad, a DualShock 4 and an 8BitDo pad, each as player 2 in turn | Each time the node is `Thimsy Player 2`, 5448:0001, version 0002, with one SDL GUID (`sdl2-jstest --list`). RetroArch loads `Thimsy Player 2.cfg`. Every button lands by position |
| C-2 | Hiding: plug and unplug each pad 20 times, half of them while RetroArch and an SDL game run | Each player seen exactly once, as its device, by RetroArch, SDL and `evtest`; in a game the device stays through every unplug. No dead joystick. Otherwise apply 4.3's libudev-zero guard |
| C-3 | Force feedback: RetroArch and an SDL game rumble each pad | Felt on the pad played. Stops at the summon. No effect is left running after the pad is unplugged |
| C-4 | Motion: DualShock 4 or DualSense gyro in an SDL game that reads sensors | Recorded: whether the game still finds the sensor node (4.5) |
| C-5 | Codes (`evtest` on each family's kernel): what an Xbox 360 pad (xpad), an Xbox One or Series pad over USB and over Bluetooth (both firmware generations: 02e0 and 0b13/0b20), a DualSense, a DualShock 4, a Switch Pro, a DualShock 3, an 8BitDo Ultimate 2C over Bluetooth and any 8BitDo pad with a Nintendo print in D-input mode (hid-generic), a wired PowerA, PDP or HORI pad for the Switch or PS4 (hid-generic), a Logitech F710 with its switch on D (`logitech`) and a GameSir G3w over USB (`betop`) send for each button; the driver sysfs names (`readlink /sys/class/input/eventN/device/device/driver`) | Each matches its row in `nano/test/fixtures/padcodes/drivers.json` (5.1); a row that does not is corrected there and in `NanoPadStandard.h`. In Nano's menus, with the Button Map Button set to `FACE_WEST` and a hotkey to Y, every pad's left button opens the map and its top button runs the hotkey, Swap off and on. hid-nintendo's answer still sets question Q5 |
| C-5A | gammapad's virtual pad on Android (`getevent -l` on the Cube, Controller Enable on): the codes for the built-in pad's left and top buttons, and for an Xbox pad's and a DualSense's | The built-in pad's left button is 307 (`BTN_X`) and its top 308, as `drivers.json`'s `gammapad-virtual` row says (`Generic.kl`'s convention, NanoAbxy's tag 1). If not, the row and `padCodesFor`'s phys rule change. Before gammapad's AOSP item, a DualSense's Square arrives as 308 (crossed for apps and Nano alike) |
| C-6 | Latency: from a button press to the game, through padd and straight from the node | Within 1 ms added |
| C-7 | Players: built-in pad plus two external pads, plugged in different orders, then a RetroArch two-player game; the same in Flycast, Mupen64Plus, Joey64 and YabaSanshiro 2; one more controller joining during each game | Ports match padd's numbers. Record, per emulator, whether the late one plays at once or from the next launch |
| C-8 | Ports' own devices: gptokeyb, and a port that makes a virtual pad | Not taken by padd. The port works |
| C-9 | SDL face mapping: Thimsy Gamepad and a Switch Pro in an SDL game, with the shipped SDL2 (or sdl2-compat) | Bottom is `a` on both. ABXY Swap swaps both |
| C-10 | Blocking: hold A and the left stick on an external pad, summon, release under the menu, then close | The game sees A released and the stick centred within one frame of the summon. Nothing is pressed after the close |
| C-11 | Chords across pads: function on the built-in pad + R1 on an external pad; Start + Select split over two pads | The first saves. The second does not arm the combo while the pads are separate players; with the external pad merged into player 1 (4.11) it does, as on Android, where gammapad's virtual pad is one device |
| C-12 | Player LEDs (4.12): an Xbox 360 pad, a DualSense, a DualShock 4, a Switch Pro and a DualShock 3, plugged in different orders; unplug the merged pad; swap two pads in External Controllers; turn Merge Controllers both ways; an Xbox One pad; two pads on an Xbox 360 wireless receiver, switched on one after the other, then both on before the handheld starts. On each family's kernel and on Android after the AOSP job | Each pad shows `sys.thimsy.padd.player.<N>`'s number, the merged one 1, within a second of every change, and keeps it (the driver's own probe-time pattern never wins). Unplugging a pad changes no other pad's LEDs. The names are the ones `cases.json` lists (`ls /sys/class/leds`). The Xbox One pad shows nothing and logs nothing. The receiver pads switched on one after the other show their own numbers, also after a swap; of those on before the start, note which keep the driver's quadrant |
| C-13 | Merge Controllers and External Controllers (4.11): the ARC handheld, then docked on HDMI, with an Xbox pad and a DualSense; the sub-section from Quick Menu > Controller and from Gamepad Settings > Controllers, and the legacy Settings tree's Gamepad > External Controllers (`persist.gammaos.nano.ps3xmb=0`); a RetroArch two-player game and an SDL single-player game | In both modes the Xbox pad (connected first) and the built-in controls both move player 1, and the DualSense is player 2 (`sys.thimsy.padd.player.2`, RetroArch's port 2). Docking changes nothing. Unplugging the Xbox pad leaves the DualSense player 2 and player 1 the built-in controls; plugging it back makes it player 1 again. Both menus open the same list, which shows each pad's number and follows a hot-plug within a second; the Settings tree's page shows the same list, takes the same reassignment and closes its Player Number page the same way; giving the DualSense player 1 swaps the two pads in the list, in RetroArch's ports and on their LEDs. With the DualSense's Player Number level open, unplugging it and plugging in another pad closes the level; the new pad's row gets another id in `sys.thimsy.padd.pads`. With Merge Controllers off, player 1 cannot be chosen. The toggle lasts across a restart, and the numbers are as assigned at connection after one. The merged pad's right stick and triggers work in the SDL game, and a stickless device's idle right stick upsets no game tried. Rumble reaches the pad pressed last |
| C-14 | A generic pad with joystick codes only (no `BTN_SOUTH`), named in Devices to Capture | Its buttons land by position. If not, its order goes into `Merger::mergedRoutes` *(the order is a guess)* |
| C-15 | Boot with four controllers attached (two USB, two Bluetooth that wake during boot), five times | The numbers are the same each time. A Bluetooth pad later than 3 s is numbered after the others. If a USB pad is late, `kBootSettleNs` grows |
| C-16 | Player slots (OA-85): four controllers in a four-player RetroArch game; one drops out and comes back; two share a number; each presses its guide button and Start + Select in a game; a 17th controller if there are enough | Every pad plays its player. The game keeps its joysticks through the drop-out. Only player 1 opens the menu, quits or moves in it, and only player 1 follows ABXY Swap. The 17th is silent |
| C-17 | `kill` padd in a game with three controllers | The session starts it again; every pad has its number back. Record whether RetroArch and an SDL game find the devices again |

---

## 9. Where Android is not the target

The owner's rule (test 37) is the target. Where Android today misses it, Linux follows the rule, and the gap is listed so that Android can be brought to it. Those Android changes are not made here (question Q2).

| Android today | Linux | Android change for identical behaviour |
|---|---|---|
| With Controller Enable off (the default), ABXY Swap does nothing and each pad uses its own `.kl` | Swap applies to every pad, always | Apply Swap with gammapad off too, or turn gammapad on by default |
| With gammapad on, only 484b:1101 counts as a Nintendo pad. A Switch Pro is read by its labels, and a DS4 is scrambled because the `_Version_` `.kl` is not looked up (`controller_layout_plan.md`:105-106) | Every pad by position (5.2) | gammapad's `KeyLayoutParser` and its Nintendo list (`TODO.md`:151, 163) |
| A button held at the summon is not explicitly released (`drop_input` drops it before it is queued) | Released and centred (P-35) | Release and centre on raise |
| No player 2 while gammapad runs: every captured pad merges | Merge Controllers (OA-76 Q1, OA-77, 4.11): on by default in every display mode, one external controller merges and the rest are their own players, each keeping its number until it disconnects; the External Controllers sub-section lists and reassigns them | gammapad merges only the plan's merged controller, keeps the numbers, and serves the list and the request, by the same header and key (`TODO.md`, after the AOSP job) |
| ~~Rumble keeps running under the Quick Menu *(guess)*~~ | ~~Stopped at the summon (P-38)~~ | *No gap: Q3 answered, Linux follows nano-144 and leaves rumble playing (W40-D17)* |
| The DS and Quick Resume players read an external pad by its labels with gammapad off | Mirrors are tagged, so `gameCode` gives positions | Follows the first row's fix |
| gammapad passes each captured external pad's codes through as its driver sends them, and Android reads its virtual pad through `Generic.kl` (307 `BUTTON_X`): a DualSense's or Switch Pro's Square/Y (308) arrives as `BUTTON_Y`, crossed; an Xbox pad is right | Every pad by position through its code family (5.1, OA-76 Q10) | gammapad turns each captured pad's keys into its virtual pad's family with `NanoPadStandard.h` (`TODO.md`, after the AOSP job); with gammapad off, each pad's own vendor layout already gives positions |
| Pads' LEDs show their drivers' own counts: AOSP 14 sets no player LEDs, and its player-id lights never form for `player-N` names (4.12) | Each pad shows its player, the merged one 1 (OA-76 Q7) | gammapad lights every gamepad with `NanoPadLights.h` and the plan's numbers (`TODO.md`, after the AOSP job); with gammapad off, nothing does |

---

## 10. Open questions, with recommendations

1. **Q1. Player 1 when the user plays only on an external pad.** *Answered by OA-76 (2026-11-30): docked, the pads merge (the first external controller is player 1 with the built-in controls, the rest 2 to N); handheld, each pad is its own player; a Merge Controllers toggle in Settings and the Quick Menu. Revised by OA-77 (2026-12-06): merged whenever a controller is attached, in every display mode; numbers assigned once and reassigned in an External Controllers sub-section, which holds the one toggle. Built as section 4.11 describes.*
   - The problem: per-pad devices make it player 2 behind the built-in pad. On Android with gammapad on, every pad is player 1.
   - The options:
     - (a) per-pad, built-in pad first. This is the brief's design and Android with gammapad off;
     - (b) a **Merge Controllers** switch. When it is on, external pads are merged into Thimsy Gamepad as gammapad merges them, with no mirror. They lose their identity, and padd's swap gives positions;
     - (c) an external pad that connects becomes player 1, and the built-in pad moves to the next free number.
   - *Recommended: (a) by default, with (b) behind the existing Merge Controllers row for docked and single-player use.* The owner picks the default. With (b), the Vibration Device row (P-42) becomes meaningful again.
2. **Q2. Android's gaps (section 9).** Change Android so both platforms follow the rule, or have Linux copy Android's gaps?
   - *Recommended: Linux follows the rule now. The Android changes go in Android's `TODO.md` and are made after the AOSP job.*
   - **Answered 2026-12-11 (W40-D17, CU-W40-D17-2):** nano-144's gammapad is the target for Q1 to Q12. Where nano-144 and Linux differ on player 2 (Merge Controllers), the pad lights and the release of held buttons at the summon, Linux keeps its OA-76 and OA-77 choices.
3. **Q3. Stop rumble when the Quick Menu opens, on both platforms?**
   - *Recommended: yes.* The game is paused under the menu (OA-69 Q4), so its rumble would otherwise run on unattended.
   - **Answered 2026-12-11: no, as nano-144** (W40-D17, CU-W40-D17-1). nano-144's gammapad stops nothing when the Quick Menu opens, so padd's stop at intercept on is removed. Android's behavior is still a guess, so check C-3 on the Cube confirms it.
4. **Q4. Generic HID pads without `BTN_SOUTH`, and the touchpad leak.** Old USB pads that report only `BTN_TRIGGER`-range buttons are not taken on Android either. A DualShock 4's touchpad click reaches the paused game under the menu.
   - *Recommended: leave both as Android has them in v1.* Devices to Capture can still name such a pad: padd mirrors it with no swap, because padd cannot know its positions.
   - **Answered 2026-12-11: as Android** (W40-D17, CU-W40-D17-2). Such pads are not taken, and the touchpad click reaches the paused game. Nothing changes from what is built.
5. **Q5. Tag Nintendo-print external pads (vendor `0x057e`) as 1, so printed A confirms in Nano's menus?**
   - *Recommended: yes,* if check C-5 shows hid-nintendo reports positions. If it reports labels, padd swaps that pad's A/B and X/Y to positions first, as gammapad does for the Cube.
   - *As built:* every external pad is 2, as gammapad tags it on Android, so both builds behave the same until this is answered. A yes takes the tag from Nano's pad model (`standardPadSpec`'s print for the vendor) on both builds, gammapad included.
   - **Answered 2026-12-11: no tag, as built** (W40-D17, CU-W40-D17-2). nano-144 counts only the built-in 484b:1101 pad as Nintendo print, so every external pad keeps the default face order.
6. **Q6. Motion nodes, if SDL stops pairing them with the mirror (C-4).**
   - *Recommended: mirror the motion node too.* Keeping the originals visible is the simplest path only while pairing works.
   - **Answered 2026-12-11: not mirrored** (W40-D17, CU-W40-D17-2). The game reads the original motion node, as Android games read the sensor themselves.
7. **Q7. Player LEDs and lightbars matched to padd's player numbers.**
   - **Answered by OA-76 Q7: now, on both builds,** and with Merge Controllers' numbering the merged pad shows 1. Built on Linux and specified for gammapad in 4.12 (written, not compiled).
8. **Q8. Back on a device that has one.** No Linux v1 device has a Back button.
   - *Recommended: when one comes, follow `HOTKEYS.md`'s Back rules, with Back sent to the game as its own key.*
   - **Built that way by PADD-CHORDS (2026-12-08; DECISIONS.md CU-PADD-CHORDS-5, -6), as the catch-up plan asked:** device.json `pad.hotkey.back` names the key, `fallback: "back"` makes it the function button on a device with none, and Back is sent to the game on Thimsy Gamepad when let go (11.9).
9. **Q9. Waking a docked, sleeping device from any pad (`DockWake.h`).**
   - *Recommended: decide it with the ARC's HDMI docked mode (OA-69 Q10).* padd can publish pad activity; a wake from suspend needs USB remote wakeup, which is a kernel and family check.
   - **Answered 2026-12-11: yes, as nano-144's `DockWake`** (W40-D17, CU-W40-D17-2). It is built with the docked monitor modes (task D7), not here.
   - **Built 2026-12-11 (W40-D7d, DECISIONS.md CU-W40-D7-4):** no USB remote wakeup is needed, because the device never suspends while it is docked on outside power: the session's `Doze` module turns that sleep into a doze, as nano-144's `nano_dock` wakelock keeps the SoC up. Under a game padd asks the session's `wake` for a button or the d-pad (gammapad's press and 2 s gap, shared in `nano/NanoDockWake.h`), and the game gets none of that press; at the home padd does the same (since CU-SESSION-ROWS-2: a Power-key sleep there has no Nano loop reading the buttons), except while Nano's own sleep loop holds the screen off (`sys.gammaos.nano.screenoff` is `1`): that loop wakes on the button itself (its `Dock` seam) and its `dowake` is the same `wake`. Sticks never wake it; on battery or undocked nothing changes.
10. **Q10. The X/Y pair of xpad pads in Nano's menus** (5.4). It is the same on Android.
    - **Answered by OA-76 Q10 (2026-11-30): fix it now,** in the shared button table per driver, for the Button Map Button, the X and Y hotkeys and Nano's menus, on both builds. Built as 5.1, 5.4 and 11.6 describe: code families in `NanoPadStandard.h` (read from the drivers' source and AOSP 14's layouts, not from `gamecontrollerdb` at run time), used by padd's hotkey layer, mirrors and merged pad and by `NanoAbxy` on both builds; gammapad's part is an AOSP-job item.
    - *Before:* Chords matched by position through `gamepad.rst` alone, so on an xpad pad `FACE_NORTH` (and Y) picked the left button and `FACE_WEST` (X) the top; Nano's menus crossed the Xbox pad's X and Y on both builds.
11. **Q11. The libudev-zero hide-list patch: now, or only if check C-2 fails?**
    - *Recommended: only if C-2 fails,* as DECISIONS Q4 already provides for the built-in pad.
    - **Answered 2026-12-11: only if C-2 fails** (W40-D17, CU-W40-D17-2). Android has no equivalent.
12. **Q12. Thimsy Gamepad's identity.** Android shows the built-in pad as `Xbox Wireless Controller` 045e:0b13 (settable), and Linux as `Thimsy Gamepad` 5448:0001 (I13).
    - **Answered by OA-76 (2026-11-30): keep I13.** The built-in pad stays `Thimsy Gamepad` 5448:0001 on Linux, an exception between the builds (`PARITY.md` section 3); its SDL line and RetroArch autoconfig remain the plan (IMPLEMENTATION F.2, not done yet).
    - *Recommended before the answer: keep I13 and ship its SDL line and RetroArch autoconfig.* An Xbox identity would make RetroArch and SDL profiles match without files. But it claims another vendor's id on a device that is not one, and I13 chose against that.

**To record once the owner answers.** This document does not edit DECISIONS. The owner's answers go there, and FEATURE-GAPS rows C-1 (ABXY Swap, In v1 by OA-69 Q14), C-7 and Q-5 then point at this document.

---

## 11. What is built (step W24-controls)

> The mirrors in this section are gone since OA-85: `Mirror.*`, `mirrorSetup`, `mirrorPhys`, the effect-for-effect pass-through and `Chords::setControllerCodes`. Section 4 says what took their place.

Written on 2026-11-30 on branch `step/w24-controls`, not compiled (OA-36). The owner's instruction: "Make a best attempt now and we will test later." Line numbers in sections 1 to 10 and 12 are for `aa0ba17`, before this step.

### 11.1 thimsy-padd (`linux/src/thimsy-padd`)

| Piece | What it does | Rows |
|---|---|---|
| `src/core/PadClass.*` | `classifyNode` (4.1, from sysfs: bus, phys (a mirror's `thimsy-padd/`), uinput by `isUinputPath` (`/devices/virtual/input/` only, so uhid's Bluetooth LE pads are taken), `capabilities/{ev,key,abs}`, `properties`), `parseSysfsBitmap`, `parseDeviceList` (Devices to Capture, `;`-separated as Nano writes it), the tags (`faceTagFor`: `nintendo` and `saturn` are 1, anything else 2; `faceTagForExternal`: 2 for every pad, gammapad's rule, Q5), `mirrorPhys`. The node cases are the shared `nano/test/fixtures/padclass/nodes.json` | P-3, P-10, P-53 |
| `src/core/Mirror.*` | One external pad: its own codes and ranges, swap, tag, withholding, intercept with suppression, release on removal, resync after `SYN_DROPPED`, and each axis's rest value (`restValue`) | P-2, P-8, P-9, P-34 to P-36, P-41, P-50 |
| `src/core/Chords.*` | The hotkey layer of section 6 on Nano's shared headers (`NanoDeviceKeysRules.h`, `NanoHotkeyCombo.h`, `NanoPadStandard.h`; the include path is `THIMSY_NANO_DIR`, and Buildroot's recipe unpacks those headers from the nano tarball), and `chordConfigFrom` for the settings | P-14 to P-30, P-33 |
| `src/core/Router.*` | The daemon's hardware-free half: the merger and the mirrors, the hotkey layer, the settings applied in order, and the store writes (summons, `bmap_dev`, the quit request, intercept cleared by the emergency, the players). `main.cpp` and the replay both drive it | P-26 to P-30, 4.7 |
| `src/core/Players.*` | Lowest-free numbering, the built-in pad 1; `playerValue` | P-51 |
| `src/core/Mappings.*` | Thimsy Gamepad's SDL line and RetroArch udev autoconfig, from the pad's layout | P-1, P-56, P-57 |
| `src/core/Merger.*` | `setSwap`, `setFaceTag` (and `Layout::msc`), `setKeyHook` (the hook sees device.json's targets, before the swap; the d-pad is the hat and never a key, as PhoneWindowManager never sees it) | P-8 to P-10, P-26, P-27 |
| `src/io/UinputSink.*` | `DeviceSetup` gains phys, properties, the MSC bit, a set of FF bits and each axis's start value; `mirrorSetup`; `FfPassHandler` (every effect type, `FF_AUTOCENTER` too); `sysName` | P-41, 4.2 |
| `src/io/EvdevSource.*` | `listNodes` reads the classifier's inputs; `queryNode` reads `EVIOCGPROP` and `EVIOCGEFFECTS`; `ffUpload`, `ffErase`, `ffPlay`, `ffWrite`, `ffEraseAll` with the mirror-to-pad id map (`ffStopAll` went with Q3's answer, W40-D17) | 4.3, 4.4 |
| `src/io/Control.*` | Watches the intercept key and the `persist.gammaos.gamepad.`, `persist.gammaos.hotkeys.`, `sys.gammaos.bindings.` and `sys.thimsy.stage.` prefixes; `get`, `set`; every tap batch starts with the pad record (`0xF6`, code the player); `sendSummon` (`0xF5`) | 4.8 |
| `src/main.cpp` | epoll, evdev, uinput, sysfs and the timers around the Router: sources first, then the classifier for every other node; a mirror per external pad (grab, create the mirror, add it to epoll, then hide); a mirror that fails a read gives its node back and is retried after 1 s (the rescan timer); a clean exit puts every external pad's node back (4.9); the chord timer; mappings written (rumble is no longer stopped at intercept on: Q3, W40-D17) | all of section 4 |
| `src/core/Replay.*` | Drives the Router from a trace, with the store as a map. Traces gain `swap`, `game`, `set`, `version=`, `virtual=1`, `path=` (a real sysfs path, judged by `isUinputPath`), `caps ... props`; mirrors print as `p<N>`, chords as `chord` lines, store writes as `set KEY="VALUE"` and the tap's summons as `tap summon` lines | — |

Tests, in padd's own style: `padclass_test` (the shared node table), `mirror_test`, `chords_test` (what only padd has: several pads, withholding, a pad going away), `shared_cases_test` (Nano's `cases.json`), `mappings_test` (SDL's and RetroArch's own xpad lines as the oracle), new cases in `merger_test`, `io_test` and `replay_test`; the goldens `arc-d`, `qemu-virt` and `rocknix-joypad` gain the tag, phys and player lines, `external-pad` now mirrors (a USB pad and a Bluetooth LE pad through uhid, with a motion node, a port's uinput pad by flag and by path, padd's own mirror by its phys and a non-pad left alone), `chords` prints the Router's store writes, and `chords-unplug` unplugs a pad holding the function button. The goldens were worked out by hand: at the first build, run `make golden` and review the diff against them.

### 11.2 Nano

- `nano/NanoAbxy.h` (Android-shared, android-surface): `isGammapadPad` also accepts a phys starting `thimsy-padd/`; `unswap` becomes `unswapAs` with the pad check as a parameter, unchanged on Android, and `unswapTagged(tapKey(player), ev)` decodes the tap's events per pad. Flagged for cherry-pick to nano-144.
- `nano/platform/linux/InputPolicy.*`: `readTap(out, players)` consumes pad records, reads each packet's face buttons by their print with that player's own state, undoing ABXY Swap for player 1 alone (OA-86), and passes summon records through. A packet without a pad record (an older padd) is passed as read.
- `nano/platform/linux/Launcher.*`: `gameEnvironment` adds `SDL_JOYSTICK_HIDAPI=0`, `SDL_JOYSTICK_DISABLE_UDEV=1`, `SDL_GAMECONTROLLER_USE_BUTTON_LABELS=0` and `SDL_GAMECONTROLLERCONFIG_FILE=/run/thimsy/input/gamecontrollerdb.txt` to every game's environment.
- `nano/platform/linux/Settings.*`: `kPaddSettings`, the keys padd acts on (ABXY Swap, Devices to Capture, the hotkey keys, Controller Bindings), are supported, so their rows show. The pad transforms stay hidden (C-2).
- Python: `tools/nano-tree/tests/test_controls_linux.py` holds padd and Nano to the same tap records, phys prefix, mapping path and watched keys; `test_nano_ratchets.py` holds `kPaddSettings` to keys padd's source reads; `prefs.json` has a row for `persist.gammaos.hotkeys.combo`.

### 11.3 Where this departs from sections 1 to 10

1. **Mappings are made at run time, not shipped.** A mapping names buttons and axes by index, and the indexes depend on the keys and axes `device.json` gives the pad (the ARC has no sticks, an H700 has two), so one shipped file cannot serve every device. padd writes `/run/thimsy/input/gamecontrollerdb.txt` and `/run/thimsy/input/autoconfig/udev/Thimsy Gamepad.cfg` from the layout it created (7.4 named `/usr/share/thimsy/input/`). ~~Still to do: point RetroArch's `joypad_autoconfig_dir` there (plan 6.4's append config) and package the udev autoconfig set for common pads (P-56).~~ *Done, written, uncompiled (LAUNCH-NANO, 2026-12-08; DECISIONS.md CU-LAUNCH-NANO-8 to 10):* RetroArch reads one autoconfig folder, so the launcher keeps `/run/thimsy/ra-autoconfig/udev` with links to padd's `Thimsy Gamepad.cfg` and to the `retroarch-joypad-autoconfig` package's udev profiles (`/usr/share/retroarch/autoconfig/udev`), and the append config's `joypad_autoconfig_dir` names it. Check C-1.
2. **Players are published one key each**, `sys.thimsy.padd.player.<N>` = `<event node> <vid>:<pid> <name>`, because the store holds 91 bytes a value (4.7 named one multi-line `sys.thimsy.padd.players`). ~~RetroArch's per-port reservations from them are not written yet (check C-7 first).~~ *Written, uncompiled (LAUNCH-NANO, CU-LAUNCH-NANO-8):* each RetroArch launch writes `input_player<N>_joypad_index` (the player's event node's rank, a guess at RetroArch's udev order) and a preferred device reservation (`<vid>:<pid> <name>`) for players 1 to 8. Check C-7 confirms the key names and the order. *Replaced by OA-86: the ports are reserved by name, once (4.7).*
3. **A mirror's batch is in code order** (keys, then axes), as Merger's is, not "in the order read" (4.2). The batch is still one `SYN_REPORT`.
4. **The hotkey layer acts only while a game runs** (P-26, 6.2): while `sys.thimsy.stage.pid` is set, and, since PADD-CHORDS (11.9, C-7a), with no stage while the session's `sys.thimsy.game.pid` is. So today's session-launched games get the chords: padd withholds the function button, the session never sees MODE + Start, and padd's 3 s hold sends the same `quit-game`. The session's combo (7.3) is gone (STAGE-2, W40-D1). *Since PADD-ROUTER (11.10) the router runs the hotkey actions and, with no Nano menu over the game, the profile's `menu` action; OVERLAY-NANO's `sys.thimsy.overlay.path` is written, uncompiled (CU-OVERLAY-NANO-7), and the interim below lasts until PROVISION ships the Linux profiles with their `menu` actions.* Before PADD-ROUTER, a session-launched game got neither Nano's Quick Menu nor its own menu from the function button: the button (`BTN_MODE`) is withheld, and its tap is a `<seq>:menu` request nothing reads yet. Function + Start and the button map open nothing, and the hotkeys (save, load, fast-forward, rewind and the rest) are withheld and only logged ("no router yet"). Only the 3 s hold (`quit-game`) and function + Select (the shader switch) work. Before PADD-CHORDS the button and its chords reached such a game as plain keys, so a game or emulator that reads the guide button itself loses it in this interim. RetroArch's own menu was never on it through padd: padd's autoconfig (`Mappings.cpp`) maps no `input_menu_toggle_btn`. (CU-PADD-CHORDS-7, 8.)
5. ~~**A summon does not turn intercept on.**~~ *Since PADD-ROUTER (11.10) intercept is a lease: a summon gives one to every connected tap client before the summon record; with no client connected it stays off, so the game keeps its pad when nothing could give it back.*
6. ~~**No router.**~~ *Built (PADD-ROUTER, 11.10): the hotkeys run the profile's drivers, the 3 s hold the profile's quit (the stage's `close`), and the 10 s emergency drops every intercept lease and sends the stage `overlay-reset`.*
7. ~~**Rumble stops at intercept on** ahead of the owner's answer to Q3, as P-38's target says.~~ *Removed (W40-D17): Q3 is answered no, as nano-144, so rumble plays on under the menu (CU-W40-D17-1).*
8. **The Hotkey Combo key** (`persist.gammaos.hotkeys.combo`) is read with Nano's own rules (`hkcombo::resolve`). *(Updated 2026-12-07, W37-arcade-6.)* Nano's Hotkey Combo row came with the nano-144 merge (W34), so the key is now set from the menu as on Android. RetroArch's own menu combo moves off L3 + R3 in Linux's `retroarch.cfg` while the Hotkey Combo is L3 + R3 (D6, `raComboSync` through `Launcher::retroarchFiles`).
9. *(Fixed by OA-76 Q10, 11.6.)* A mirror's positions followed `gamepad.rst` alone, so `FACE_NORTH` and `FACE_WEST`, and hotkeys set to X or Y, were crossed on xpad pads. Each pad's code family now decides (5.1).
10. **The 10 s emergency hold also works with the menu shown and no game** (intercept left on after the stage ended, an overlay crash), as Android's recovery hold works whenever `drop_input` is set (HOTKEYS.md step 4). With the menu shown and no game, the function button follows section 6's "menu shown" rules; with the menu hidden and no game, nothing is withheld.
11. **Not built** (LEDs and the dock wake, once listed here, are built: 11.5, Q9): the libudev-zero hide list (Q11: only if C-2 fails), the kernel options per family (7.4), motion-node mirroring (Q6: not done, as nano-144, W40-D17), `SDL_JOYSTICK_HIDAPI=0` in the stage's spawn (no stage yet; the launcher sets it), and the Android follow-ups of section 9.

### 11.4 Merge Controllers (step W30-controls, OA-76 Q1)

Written 2026-11-30 on `step/w30-controls-answers`, not compiled (OA-36); section 4.11 is the design. *Revised by OA-77 (11.7): the docked state, the two keys, `NanoMonitor.h` in padd, the promotion and the renumbering below are gone.*

- **Shared (`nano/`, android-surface):** `NanoPadMerge.h` (the keys, `docked`, `mergeKeyFor`, `mergeOn`, `PlayerPlan`), `NanoMonitor.h` (the connector test, which `NanoDisplayTargetSf.h`'s `monitorConnected` now uses), `NanoRumbleRoute.h` (gammapad's rumble rule on pad ids); the Merge Controllers row in Gamepad Settings > Controllers, Quick Menu > Controller and the Settings tree, over the two keys; its new description; `GamepadState::merge` dropped. Tests: `NanoPadMerge_test` (with the monitor reader on a fake `/sys/class/drm`), `NanoRumbleRoute_test`, and the shared fixture `test/fixtures/players/cases.json`.
- **libthimsy:** `padd_protocol.h` gains `kMergeDockedKey`, `kMergeHandheldKey`, `kVibrationDeviceKey` (all three in `kPaddSettings`, so Linux supports the rows), `kDisplayModeKey` (watched) and `kMergedKey`.
- **thimsy-padd:** `Merger` (merge room, `mergedRoutes`, `attachMerged`, `detachMerged`, per-source tags, trigger keys); `Router` (the plan, the RouterHost calls, `setMonitorConnected`, `rumbleTarget`; `Players` keeps only `kBuiltIn` and `playerValue`); `main.cpp` (a pad slot with or without a mirror, the uevent socket, rumble routing); `Replay` (`monitor`, `plug`, `late=1`). Tests: `merger_test`'s merge room cases, `replay_test`'s merge cases, `shared_cases_test` running the players fixture through the Router, the `merge-docked` golden, and the other goldens' setup lines.
- **Where it departs or stops short:**
  1. *(Fixed by OA-76 Q10, 11.6.)* The merged pad's face buttons followed the kernel's codes, so an xpad pad's X and Y crossed on `Thimsy Gamepad`; `mergedRoutes` now reads them through the pad's code family.
  2. The merged pad's function button held when it is unplugged reaches the hotkey layer as a release of the built-in controller's, which can count as a tap (a mirror's removal is forgotten first; the built-in controller cannot be). Rare; noted for check C-13.
  3. The Settings and Quick Menu descriptions are English only; the translations still carry the old text's key.
  4. Android merges as before until gammapad's items in `TODO.md` are done.

### 11.5 Player LEDs and lightbars (step W30-controls, OA-76 Q7)

Written 2026-11-30 on `step/w30-controls-answers`, not compiled (OA-36); section 4.12 is the design.

- **Shared (`nano/`, android-surface):** `NanoPadLights.h` (the drivers' tables, `classifyLeds`, `ledWrites`, `ledSearchDirs`, `findLeds`, `writeLeds`, `showPlayer`, `eventSysPath`); the fixture `test/fixtures/padlights/cases.json`; `test/unit/NanoPadLights_test.cpp`. Nano itself writes no LEDs.
- **thimsy-padd:** `RouterHost::lights` and `Router::showPlayers`; `NodeEntry::sysPath`; the daemon's `lights`, `showLights` and its once-more timer (`kLedTimer`); the replay's `leds` statement and `led` lines; the header in CMake, the Makefile and the Buildroot recipe. Tests: `shared_cases_test` (LEDs follow the players over every players case), `replay_test`'s `LedsFollowThePlayer`, the `merge-docked` and `external-pad` goldens.
- **Python:** `tools/nano-tree/tests/test_padlights.py`.
- **Where it stops short:** the limits in 4.12; Android lights nothing until gammapad's items in `TODO.md` are done.

### 11.6 Code families: Xbox pads' X and Y by position (step W30-controls, OA-76 Q10)

Written 2026-12-01 on `step/w30-controls-answers`, not compiled (OA-36); sections 5.1 and 5.4 are the design.

- **Shared (`nano/`, android-surface):** `NanoPadStandard.h` gains the code families (`PadCodes`: `Standard`, `XInput`, `XboxBtLegacy`, `NintendoPrint`, `DirectInput`, numbered for the tap), one table per family, `padCodesFor`, `padCodesFromPhys`, `padCodesToken`, `physOf`, `evdevOf`, `isFaceCode`, `swappedCode` and `toStandard`; the old `gamepad.rst` names stay. `NanoAbxy.h` reads every device's family (`codesOf`: phys, ids and the sysfs driver, once per open fd; `setCodes` for the tap) and turns its keys into `gamepad.rst` codes before the print and the swap; the top and left buttons are no longer exchanged for a Nintendo print, and `modelCode` exchanges only the bottom and right. Tests: `NanoPadStandard_test` on the new fixture `test/fixtures/padcodes/drivers.json`, `NanoAbxy_test`'s family cases.
- **libthimsy:** the tap's pad record carries the pad's family as its value (`padd_protocol.h`).
- **Nano on Linux:** `InputPolicy::readTap` sets each player's family from the pad record; `inputpolicy_test` covers it.
- **thimsy-padd:** `NodeInfo::driver` (from `/sys/dev/char/<maj>:<min>/device/device/driver`), `padCodesOf`, the family token in a mirror's phys (`mirrorPhys`), `Mirror` swapping and tagging in the pad's own codes, `Chords::setControllerCodes` (each controller's keys read as `gamepad.rst` codes, withheld in the device's own), `mergedRoutes` and `attachMerged` by family, `Router` passing the family to all three, the daemon sending it on the tap, and the replay's `driver=`. Tests: `padclass_test`, `mirror_test`, `chords_test`, `merger_test` and `io_test` cases, `shared_cases_test` running `drivers.json`, the new `xbox-faces` golden, and the `external-pad` golden's phys tokens (its Bluetooth LE pad now lists the keys BLE firmware declares, `BTN_C` and `BTN_Z` among them).
- **Python:** `tools/nano-tree/tests/test_padcodes.py`.
- **Where it stops short:**
  1. Android with gammapad on reads an external gamepad.rst pad (a DualSense) crossed until gammapad translates each pad into its virtual pad's family (`TODO.md`); an Xbox pad is now right there.
  2. The button-map overlay's `bmap_dev` (`vid:pid:<ext or builtin>:name`) names no driver, so its drawing of a third-party XInput pad (not vendor 0x045e) uses the `gamepad.rst` model's labels; the codes it reads are already by position.
  3. The families are from the drivers' current source; older kernels on some families may differ (check C-5).
  4. `NanoAbxy_test` now links `NanoButtonMap.cpp` through `NanoPadStandard.h` (the census's closure), so it leaves `check-unit-0`.

---

### 11.7 External Controllers: numbers assigned once, merging in every display mode (step W31-external-controllers, OA-77)

Written 2026-12-06 on `step/w31-external-controllers`, not compiled (OA-36); section 4.11 is the design.

- **Shared (`nano/`, android-surface):** `NanoPadMerge.h`: one key, `kMergeKey` (`persist.gammaos.gamepad.merge_external`, unset on, *name proposed*); `docked`, `mergeKeyFor` and the two OA-76 keys gone; `PlayerPlan` with no promotion and no renumbering, `assign`, and the pure `reassigned`; `kMaxPlayers` (8). `NanoPlatform.h`: `nanoplat::ExternalPads` (`available`, `list`, `assign`) and `Platform::pads`. `platform/firmware/ExternalPads.cpp`: the documented stub (nothing listed until the AOSP job). The External Controllers sub-section and Player Number level (`NanoMenuPS3Menu.cpp`, `NanoMenu.h`, `NanoMenuRender.cpp`); the Merge Controllers rows on the one key, and the legacy Settings tree's row removed (the toggle is only in the sub-section; step W32-settings-tree-extpads, below, gave the tree its own External Controllers page with it); `NanoMonitor.h` kept for `NanoDisplayTargetSf.h`, its tests moved to `NanoMonitor_test.cpp`. Tests: `NanoPadMerge_test` on the rewritten `test/fixtures/players/cases.json` (19 cases, 106 steps, each checked against a scratch model of the rule).
- **libthimsy:** `padd_protocol.h`: `kMergeKey` in `kPaddSettings` in place of the two keys; `kDisplayModeKey` gone; `kPadsKey`, `kAssignKey` (watched), `kValueMax`, `PadPlace`, `padsValue`, `parsePads`, `assignValue`, `parseAssign`, `nameOfPlayerValue`.
- **thimsy-padd:** `Router::begin`, `assign`, `applyAssign`, `sys.thimsy.padd.pads` in `publishPlayers`; `handleOf`, a handle per pad that is never reused while padd runs (the daemon reuses its mirror slots); `setMonitorConnected` and `docked` gone; `main.cpp` without the uevent socket, the dock timer and `NanoMonitor.h`; `NanoMonitor.h` out of CMake, the Makefile and the Buildroot recipe; `Replay`'s header `set` and timed `assign`, its `monitor` gone. Tests: `shared_cases_test` (every players case in four display modes, the assign step through the store, the pads key; `TheMergeKey`; `AHandleIsNeverReused`), `replay_test` (`MergeIsOnInEveryDisplayModeAndFollowsItsKey`, `TheExternalControllersSubSectionReassigns`), the `merge` golden, the pads lines in four other goldens.
- **Nano on Linux and the host:** `platform/linux/ExternalPads.cpp` (the store keys; `externalpads_test`), `platform/host/FakeExternalPads.cpp` (nothing listed, requests recorded).
- **Python:** `tools/nano-tree/tests/test_controls_linux.py` (the keys, the watched request, no display mode in padd or the rule, both menus opening the one view, the fixture's properties under the new rule).
- **The legacy Settings tree (step W32-settings-tree-extpads, 2026-12-06; the owner's answer "Yes, add it"):** the PS3 view's list, rows, request and checks factored into shared helpers (`extPadsListRows`, `extPadPickerRows`, `extPadOpen`, `extPadListed`, `extPadRequest`, `extPadsDue`), which the PS3 levels now lay out unchanged; the tree's Gamepad > External Controllers page with the one toggle, the controllers' rows and their Player Number pages over them (`NanoMenuSettingsTree.cpp`, `NanoMenuSettingsTree.h`, `NanoMenuSettingsRender.cpp`, `NanoMenu.h`; android-surface, flagged for cherry-pick to nano-144). `test_controls_linux.py` checks the page, its toggle on the one key, its use of the shared helpers and that it neither asks the platform nor copies the rule. Not compiled (OA-36).
- **Where it stops short:**
  1. Android lists no controllers until gammapad serves the list and request (`TODO.md`); its Merge Controllers row is there.
  2. Turning Merge Controllers on with controllers attached merges one at once (the one that was player 1 when it went off, else the earliest connected); this is the recommendation, not the owner's words.
  3. The sub-section's strings are English only.
  4. ~~The legacy Settings tree has no Merge Controllers row and no list.~~ It has its own External Controllers page since step W32-settings-tree-extpads (the owner's 2026-12-06 answer). It shows no descriptions, as for all its rows, and its Player Number page is titled by the controller's name in the breadcrumb rather than "Player Number".

### 11.8 The pad settings: transforms, remaps, combos, user calibration, PWM (catch-up PADD-XFORM)

Written 2026-12-08 on `step/cu-padd-xform`, not compiled (OA-36). It brings gammapad's InputTransformer behaviours to padd (P-42, P-47 to P-49; FEATURE-GAPS C-2, C-4a to C-4d, C-5a's padd half, C-5c; PARITY PA-35). Decisions: `DECISIONS.md` CU-PADD-XFORM-1 to 11.

- **Shared rules (`nano/`, android-surface, dual-licensed Apache-2.0 OR MIT so the MIT padd may compile them, I5):** `NanoPadRemap.h` parses and writes the strings Nano's editors store: `remap_btn` and `remap_axis` (written from the format, with the same results as Nano's old `gpParseRemap`, which MENU-A replaced with it; CU-PADD-XFORM-11, CU-MENU-A-5), `combo_map`, `axis_btn`, `btn_axis` and `blacklist_pass`. `NanoPadTransform.h` names the keys, reads them all into one `Config` (as gammapad's `GetIntProperty` reads a switch), holds the user calibration's rule (`applyUserCal`) and the `Pipeline`: a pad's state (buttons held, axes normalised) in, what games get out. Both builds are held to `nano/test/fixtures/padtransform/cases.json` (Nano's `NanoPadTransform_test`, padd's `xform_cases_test`).
- **D-pad defaults** (CU-DPAD-AXIS-10 to -12): Nano writes `sys.gammaos.gamepad.dpad_axis_default` (`mode;source;package`) with each launch, and padd applies it at the start of the launch or of a switched game, only on a device with no left stick.
- **The order:** D-pad Acts As (CU-DPAD-AXIS-5) before all of it; Invert Left and Right Stick; Global Sensitivity; Analog to D-Pad and D-Pad to Analog (DPAD/Analog Swap sets both); Axis Remap and Button Remap; Button to Trigger Axis; Axis to Button (it reads what the step before set; gammapad's reads the pad's own axes only); Button Combo Map; the Passthrough Blacklist; then each target onto the device's own inputs. While Mouse Mode has player 1's pad, Global Sensitivity, Analog to D-Pad, D-Pad to Analog and Axis to Button wait, as gammapad's InputTransformer leaves them out (`Router::builtInXform`). While Browser Mode has it, D-Pad to Analog waits on a device that lacks a stick (the RG ARC has none), as the d-pad has work of its own there, and Analog to D-Pad where the left stick is the pointer (CU-BROWSER-PADS-8). The rules' codes are gammapad's virtual pad's (its face buttons the XInput family's: 307 is the left button), so a value means the same button on both builds, and axes 3 and 4 the right stick on both (gammapad's pad has it on ABS_Z and ABS_RZ, so there 2 and 5 are the right stick too, and the triggers on Linux); padd converts its `gamepad.rst` codes (`ruleFromStandard`) and each mirror's family (`toStandard`).
- **In padd:** `core/Xform.h` is the stage. Merger (Thimsy Gamepad, and so the merged pad) and Mirror (each external pad) run one each, after `device.json`'s calibration, the user calibration (Merger, built-in sources only), ABXY Swap and the hotkey layer's withholding. The hotkey layer has seen every code before a remap, a combo or the blacklist changes it. The tap gets the same transformed state (Nano's menu on Android reads gammapad's virtual pad, which is transformed too).
- **Nothing is declared later.** Merge room already gives Thimsy Gamepad every button and stick Nano's pickers offer. A trigger axis target it lacks (`ABS_Z`, `ABS_RZ`, `ABS_GAS`, `ABS_BRAKE`) becomes the trigger's other name where the device has it, else its `BTN_TL2` or `BTN_TR2` key past half travel; the d-pad goes to the hat, or to `BTN_DPAD_*` keys on a pad without one. A rule that starts from a trigger (Axis Remap, Axis to Button) reads it the same way: by either name, and where the pad has no trigger axis from the key, held for full travel (the percentages then do nothing: padd presses the key at half travel). A button that Button Remap makes L2 or R2 is not that trigger. A mirror keeps exactly its pad's inputs, so each game's own SDL or RetroArch mapping for the pad still fits; a target the pad lacks goes nowhere. The layout games see does not change.
- **A change with a key held** shows in one batch: the old target let go, the new one pressed (as ABXY Swap). A new configuration forgets the stage's own state (combos, the hysteresis). Intercept suppresses every held input, so a combo ends cleanly when the menu opens.
- **User calibration:** `cal_axis0`, `cal_axis1`, `cal_axis3` and `cal_axis4` (Nano's wizard writes "centre,min,max,deadzone,sensitivity,0" in Thimsy Gamepad's -32768..32767 range) rescale the built-in sticks right after `device.json`'s calibration. A merged pad's stick keeps its own range (P-47). While `sys.gammaos.gamepad.calibrating` is 1 (Nano writes it while its wizard is open, and 0 when it closes by any way out: CU-MENU-A-6) padd leaves out the user calibration and the stage, so the wizard measures the sticks as they are.
- **PWM Enable and PWM Intensity** (`pwm_enable`, 1 by default; `pwm_intensity`, 0..255, 255 by default) scale the built-in motor's commands on top of `FF_GAIN` (`core/Rumble.h`'s `motorCommand`), on the motor's path only (the motor, or the Vibration Device's device by name), as gammapad's README says of its own. A change during a rumble sends what plays now again at the new level (the daemon; the replay does not).
- **Settings:** every key is in `libthimsy/include/thimsy/padd_settings.d/xform.inc`, so Nano's Gamepad Settings rows (Sticks & D-Pad, Calibrate & Test's results, Vibration, Button Mapping's editors) write them on Linux and show. `persist.gammaos.gamepad.` was already watched; the calibrating key is watched on its own. The settings are read on a change, never per event; with every setting at its default the stage is skipped (no added cost).
- **Tests:** `xform_cases_test` (the shared cases through the headers and through padd's stage), `xform_stage_test` (Merger and Mirror), `xform_pwm_test`; the goldens `xform-buttons` (the ARC-D: remap, combo, blacklist with Swap, D-Pad to Analog, PWM) and `xform-sticks` (the RG40XX H: invert, user calibration and the wizard, Analog to D-Pad, sensitivity, Axis to Button, a face-button remap in the menu).
- **Guesses, each to check against gammapad's base `InputTransformer.cpp` at the AOSP job (TODO.md):** Invert inverts both axes of the stick (`kInvertsBothAxes`); Global Sensitivity is a straight percentage; Analog to D-Pad lets go at four fifths of the threshold; the converted input rests for games; the combo window is 200 ms, its first button is not held back, and a button left held after a combo stays kept from games; Axis to Button's thresholds default to 50 and 40 (its mode is `b` without one and a negative `on` reads the other direction, as in gammapad); `btn_axis`'s 32767 is full travel; the blacklist reads what games would get (after ABXY Swap and the remaps).
- **Where it stops short:** Nano's Button Remap and Axis Remap pickers parse and write through `NanoPadRemap.h` (MENU-A); its Combo, Axis to Button and Blacklist editors still add and remove whole entries as written, without the header (CU-MENU-A-5). Mouse mode is its own stage after the output stage (PADD-MOUSE, `core/MouseMode`), and the per-emulator action sets are PADD-ACTIONS (11.11).

### 11.9 The function button given to games, the shader chord, its state, Back, and a game without a stage (catch-up PADD-CHORDS, 2026-12-08)

Written on `step/cu-padd-chords`, not compiled (OA-36); DECISIONS.md CU-PADD-CHORDS-1 to 10.

- **`libthimsy/include/thimsy/padd_settings.d/chords.inc`:** `persist.gammaos.nano.mode_quick_settings` as a padd setting (watched; Nano's Linux Settings supports it); the names padd writes or watches: `persist.gammaos.shader.enable`, `sys.thimsy.padd.fn`, `sys.thimsy.padd.fn_used` (watched), `sys.thimsy.padd.fn_hold` (the clean hold thimsy-rescue times, CU-W40-D13-4), `sys.thimsy.game.pid` (watched), `sys.thimsy.overlay.path` (watched), `sys.thimsy.padd.action`.
- **`core/Chords.*`:** the Toolbox switch (S-9); function + Select's Shader action, hidden or shown, the button given to games or not (C-9a); a Function action on each change of "a function button held while padd acts", and `fn_used` counting as a chord (C-9b); Back on its own path (tap Back on release, long press 500 ms a Quit, 10 s with the menu shown the emergency) and Back as the function button on Back-only devices (P-31, Q8); a game without a stage, and a Menu action in place of summon 1 when no Nano menu reaches the game (C-7a). `backRelease` and `functionToSystem` written again from HOTKEYS.md (CU-PADD-CHORDS-2). The header no longer says function + Select does nothing.
- **`core/PadSpec.*` and `linux/schema/device.d/pad.schema.json`:** `pad.hotkey.back` and `pad.hotkey.fallback: "back"` (then `button` may be left out); the button mapped to Back is a pad key, even as KEY_BACK.
- **`core/Router.*`, `core/Replay.*` (small):** the new actions become a worker-thread flip (`RouterHost::toggleShader`), a Back press and release on Thimsy Gamepad, `sys.thimsy.padd.fn` and `sys.thimsy.padd.action` writes; each `runActions` first moves the hotkey layer to the call's time.
- **`main.cpp`:** the shader worker thread; `sys.thimsy.padd.fn` cleared at start and exit; the new chords logged.
- **Tests:** `chords_test` (the shader chord, the switch, no Nano menu, a game without a stage, the state, `fn_used`, Back and Back as the function button), `shared_cases_test` (`cases.json`'s `back_release` against the rule and through the layer; the shared chord cases with an overlay path), `padspec_test` (Back's keys and errors), `replay_test`; the goldens `chords-back`, `chords-fallback` (two test devices) and `chords-nostage`, and the `sys.thimsy.padd.fn` lines in `chords`, `chords-unplug`, `xbox-faces` and `merge`.
- **Left to others:** the session's Volume as brightness (SESSION-POWER) and its `fn_used` writes (added at the wave-2 merge, `Session::stepBrightnessKey`, CU-PADD-CHORDS-4); ~~running the `<seq>:menu` request and the long Back through the stage (PADD-ROUTER, STAGE-2)~~ *Done by PADD-ROUTER (11.10): the router runs the profile's menu action and the long Back's quit (the stage's close); padd no longer writes `sys.thimsy.padd.action`.*; publishing `sys.thimsy.overlay.path` (OVERLAY-NANO, written since, uncompiled: CU-OVERLAY-NANO-7, -8). Until it is built, every tap over a game runs the profile's `menu` action.


### 11.10 The hotkey router, intercept as a lease and keyboards for the menu (catch-up PADD-ROUTER, 2026-12-08)

Written on `step/cu-padd-router`, not compiled (OA-36); DECISIONS.md CU-PADD-ROUTER-1 to 15. It is `overlay.md` 5.2's router and section 8's guard 3 (phase O3's padd half), P-19, P-20 and P-30.

- **`core/HotkeyRouter.*` (new, pure, fake clock):** ThimsyHotkeyController's drivers. The profiles are `mods/hotkeys/*.json`'s files, read with libthimsy's `json.h` from `/storage/.config/thimsy/hotkeys` then `/usr/share/thimsy/hotkeys` (the image's only in safe mode), once per launch, and picked by the running definition's id (`sys.thimsy.game.definition`), else the `"*"` profile, else a built-in fallback (quit: exit). An action's `"linux"` object replaces it on Linux. `key` and `key_toggle` tap a key on Thimsy Keys for 100 ms, `key_hold` holds it until toggled off, another hold, the menu, quit, another launch or sleep, `key_sequence` taps each key `gap_ms` apart and waits through the menu, quit and sleep (500 ms after the menu closes or the device wakes), `retroarch_cmd` goes to the stage (`ra <COMMAND>`, RetroArch's stdin), `exit` is the stage's `close`, `force_stop` its `close now` (both the session's `quit-game` without a stage), `intent` and `none` send nothing, and `then` runs after `timeout_ms` while the same game of the same launch runs (an `exit` not while that game is closing already).
- **`core/Router.*`:** the hotkeys, quit (the 3 s holds, the Quit Game Button, the long Back) and the menu action with no Nano menu go to the router; its keys reach Thimsy Keys (`Dev::Keys`), its verbs `RouterHost::stage` (a stage that takes nothing for a close gives the session's `quit-game`). Intercept is a lease: `tapConnected`, `tapGone` and `tapRequest` (`intercept on`, `intercept off`, `key <code>`); a summon gives every tap client one before the summon record; the emergency drops them all and sends `overlay-reset`; `sys.thimsy.padd.intercept` is written as a mirror. `sys.thimsy.padd.action` is no longer written. The router's notes reach the log through `RouterHost::route`; the profiles come from `RouterHost::hotkeyProfiles`.
- **`io/`:** `TapServer` reads each client's requests (`readRequests`), tells of a client a send found gone (`takeGone`) and closes it only then; `sendStageVerb` (one `SOCK_SEQPACKET` packet per verb, the answer not waited for); `isKeyboardNode` (udev's keyboard: Esc to S, real hardware, never padd's own or uinput's), `EvdevSource::releaseHeld` (a held key's release written into the node before the grab); `thimsyKeysSetup` (Thimsy Keys with every key the router sends, plus device.json's).
- **`main.cpp`:** the tap's clients in epoll (their requests, their close), intercept "0" at start and at exit, keyboards grabbed while intercept is on (and at a scan while it is) with their keys passed to the tap as player 0, Thimsy Keys always made, stage verbs on `stage.sock` (`$THIMSY_STAGE_SOCK`, `--stage-sock`), the profiles read at each launch.
- **`libthimsy/include/thimsy/padd_settings.d/router.inc`:** `sys.thimsy.game.definition` and `sys.thimsy.power.state` (watched), `sys.thimsy.safe_mode`, and the tap's request words.
- **Tests:** `hotkey_router_test` (key names, profiles, every driver's timing, sequences held back and resumed, `then`, the stage and the session), `router_lease_test` (the lease through the Router with a fake host: summon before record, no client no intercept, the last close, Q4's one batch, the emergency, key requests, quit through the stage or the session, the profiles once per launch), `io_test` (the tap's requests and gone clients, `sendStageVerb`, keyboards, Thimsy Keys), `replay_test` and `protocol_tables_test` cases; the new `router` golden (with test profiles in `tests/traces/profiles/`), and the mirror key's, `route` and `stage` lines in `chords`, `chords-back`, `chords-fallback`, `chords-nostage`, `xbox-faces`, `arc-d`, `external-pad`, `rocknix-joypad` and `xform-sticks`.
- **Left to others:** the Linux profiles with their `menu` actions and Linux targets, the emulators' binds, and the same folders for Nano's HotkeyPaths seam (PROVISION); Nano asking for its lease on its tap connection and reading player 0's keyboard batches in `readTap` (OVERLAY-QM); the session's MODE + Start combo (STAGE-2). The Disc Swap chord's `disc_next` came with W40-D5b (11.12). Until OVERLAY-QM, Nano's `silenceGamePad` writes the store key, which no longer turns intercept on; no shared Nano code calls it yet.

### 11.11 Custom Button Actions (W40-D5a, PADD-ACTIONS, 2026-12-11)

Built and tested in the cloud on `step/w40-d5-padd-actions`; not run on a device. FEATURE-GAPS C-4e and C-4f; DECISIONS.md CU-W40-D5-1 to 4; OQ-ACTIONS.

- **Shared (`nano/NanoPadActions.h`):** the keys Nano's Gamepad Settings > Button Mapping > Custom Button Actions editor writes (Android's: `act_count`, `act<i>_code`, `act<i>_hold`, `act<i>_s`, `act<i>_l` under `persist.gammaos.gamepad.` or a Per-App scope's `pa<N>_`), the rules that act for an app (the global ones, each replaced by the app's own rule for that button), the action specs and the firing rule (`Presses`). Nano's editor loads through it; padd compiles it. Held by `NanoPadActions_test`.
- **The editor's code space (review fix, DECISIONS.md CU-REVIEW-13):** a rule's `act<i>_code`, and the gamepad button a Key action taps, are stored in gammapad's code space, the space padd reads them in (`ButtonActions::ruleCode`): 307 is the left button and 308 the top. The editor's "press a button" capture read the raw evdev code, and on Linux Nano reads thimsy-padd's devices, which send gamepad.rst codes (307 the top, 308 the left), so a rule captured on the left button acted on the top one and the editor named it "Y (North)". The capture now stores `nanoabxy::ruleCode(fd, code)`: for a pad of gammapad's or padd's, the gamepad.rst code of its position (`bmap::toStandard` with the device's family) with 307 and 308 crossed; any other device as read. The menu feed's keys are gamepad.rst codes already, so they only cross; the pickers' lists were in gammapad's space already. On Android the same call gives every code back unchanged. Held by `NanoAbxy_test` (`ACapturedKeyIsStoredInGammapadsCodeSpace`).
- **Which button a rule is for (review round 2, M8):** the capture stores the code the pad sends, and a padd device sends a button after ABXY Swap and Button Remap, while padd's rules see each edge before both. So padd looks an edge up by the code it comes out as (`ButtonActions::seenCode`): the code of the position ABXY Swap gives it, as `Chords::seenAs` reads the hotkeys, then Button Remap's target for that code. With Swap on, a rule captured on the bottom button (stored 305) is the bottom button's; before, it acted on the right one. With R1 remapped to L1, pressing R1 in the editor stores 310 and R1 has that rule. A press keeps the code it was taken as until its release, whatever the settings do meanwhile (a rule that turns Swap over at its own press). A tapped gamepad button goes out as stored, past the swap and the remap, so the game gets the button the editor read. Android's side is a reading, not a fact: gammapad's rule reader is not in the tree, and this takes it to match the code its virtual pad sends, which is what Nano's capture stores there. If gammapad matches before its own swap and remap instead, a rule captured on Android with either on means another button there than here. With Nano's menu over a game the editor reads the menu feed, whose face buttons were already turned to their print (`LinuxInputPolicy::readTap`); the feed also gives, beside each key, the code as padd sent it, turned into gammapad's numbering, and the capture stores that, so a rule captured over a game is the one a capture at the home makes (review round 2's I1, DECISIONS.md CU-REVIEW-45; before, it named another button for a Nintendo-print pad's bottom or right button with Swap off, its top or left button with Swap on, and any face button of an Xbox-print pad with Swap on). Held by `button_actions_test` (`WithAbxySwapARuleIsForTheButtonThePadSendsItsCodeFor`, `ARemappedButtonHasTheRuleOfTheCodeItIsSentAs`, `APressKeepsItsCodeWhenTheSettingsChangeUnderIt`) and `router_lease_test` (`ARuleIsLookedUpByTheCodeThePadSends`).
- **What the "press a button" screen takes (review round 2):** where padd carries out the rules (`nanoseam::menuFeedPresent`), `NanoPadActions.h`'s `captureSource` and `captureTarget` decide. The button to map must be a gamepad button: a volume button, a keyboard's key or a mouse's button is refused with a short message and the screen goes on waiting, and the function button, Power, Back and Escape close it, as Select does. An action's target must be a gamepad button or a key padd can tap (`isTapKey`, held to `ButtonActions::tapKeys` by `button_actions_test`). Rules stored before stay, and can be removed in the editor. The firmware takes any press, as before.
- **In padd (`core/ButtonActions.*`, pure):** the Router hands it each controller's key edges before Start+Select and the hotkey layer. A button with a rule is withheld from the game, press and release, on Thimsy Gamepad and on every mirror, by the button's place (gammapad's code space, so a rule on "X (West)" is the left button on every pad). The function button is never taken; while the menu holds the pad nothing is taken, and a press under way is forgotten. Rules are read again at every settings change, for the running definition (`sys.thimsy.game.definition`).
- **What an action does:** a keyboard key is tapped on Thimsy Keys (any of the editor's Keys & Media list, `NanoPadActions.h`'s `kActionKeys`, which Thimsy Keys carries; CU-W40-D5-7: the session reads Thimsy Keys as it reads the device's own keys, so Volume steps the volume, Power and Sleep sleep, Brightness steps the brightness, and the program in front gets the rest, Back and Home among them); a gamepad button is tapped on the pad it came from, and stays down for a tap's length, `HotkeyRouter::kTapNs` (Android's `TAP_HOLD_MS`, 100 ms), as a key's tap on Thimsy Keys does: the press and the release in one batch were never seen by a game that reads the pad once a frame. A second tap of the same button while it is down lets it go first, and the menu taking the pad or a mirror going lets it go at once (CU-REVIEW-13). A tap's release is not sent while the player holds that button themselves (the pad's merger or mirror shows it down): the device has one state per key, and the release let the held button go for the game until it was pressed again (review round 2, I2; `router_lease_test` `ATapsReleaseLeavesAButtonThePlayerHolds`). The button then goes up when the player lets go. In Mouse Mode the tap goes past it to the game (`Router::tapPad`), as gammapad's `executeAction` writes it: a tapped bottom button is that button, not a click; a tap under way ends as the mode turns on or off; DPAD/Analog Swap turns both transform keys on or off together; Set Property writes a `persist.gammaos.` or `sys.gammaos.` key only (CU-W40-D5-4). Each fired action is logged (`button action <code> short|long: <spec>`).
- **Launch App (W40-D5c, CU-W40-D5-9):** the editor's list is Per-App Actions' (the emulator definitions on Linux, the installed packages on the firmware). padd writes `sys.thimsy.padd.open` (`"<ms> <id>"`); over a game it first closes the game with the stage's `close` (its save ladder) or the session's `quit-game`. The home Nano takes the request through the `PadOpen` seam when it can launch, at most 60 s after the press, and starts it as its Apps grid does (`launchInstalledApp`). An id that is not a definition's form is logged and does nothing.
- **Run Shell Command (W40-D5c, CU-W40-D5-10):** padd writes the command to `sys.thimsy.padd.shell.<0-7>` and asks the session's `pad-shell` in `sys.thimsy.padd.request` (`linux/docs/session.md`, "padd's requests"); the session's PadShell module runs `thimsy-pad-shell` as an ordinary user, one command at a time, killed after 30 s, under Nano's shell gate (`setprop`, `getprop` and `powerctl` routed, the gate's allow-list passed, anything else refused with 127). Output in `/run/thimsy/log/pad-shell.log` (`linux/docs/session.md`).
- **Not yet:** a Home that leaves a game for Nano's home, Mute (keys only, nothing acts on them; CU-W40-D5-7); Launch Activity (hidden on Linux, `Cap::PadActionActivity`); device.json's `slide` block. (The Disc Swap chord is 11.12.)
- **Per-App Actions (W40-D5b, CU-W40-D5-6):** the picker lists the emulator definitions that run on the device (`nanoplat::Emulators::padActionApps`: installed, shown there, by name); the scope keeps the definition's id, which padd matches `sys.thimsy.game.definition` against. The firmware's picker still lists the installed Android packages.
- **The marker:** `thimsy-padd.mk` installs `pad-actions`, so `Cap::PadActions` shows the editor, `Cap::PerAppPadActions` Per-App Actions and, since W40-D5c, `Cap::PadActionLaunch` the App and Shell action types.
- **Tests:** `button_actions_test` (firing, withholding, the menu, controllers, code spaces, each action's steps, the property allow-list, the rules from the store, Launch App's value) and the `button-actions` golden (the ARC-D: F2 at the press, a pad tap with its release 100 ms later, the swap at the hold, the refused property, a per-definition rule, the menu); the `button-actions-launch` golden (Launch App with nothing running and over a game, a refused id, a shell command); the session's `pad_shell_test`; Nano's platform `padopen_test` and `padshell_test`.

### 11.12 The Disc Swap Button (W40-D5b, PADD-ACTIONS, 2026-12-11)

Built and tested in the cloud on `step/w40-d5b-padd-actions`; not run on a device. DECISIONS.md CU-W40-D5-5 and CU-SYNC144-4; FEATURE-GAPS C-7; nano-144's HOTKEYS.md, Disc swap.

- **The rule (nano-144's `nanoIsDiscButton` and `nanoHotkey`):** Gamepad Settings > Hotkeys > Disc Swap Button (`persist.gammaos.hotkeys.disc`, `FACE_WEST`, the left button, Off stored as `NONE`) is matched by position before ABXY Swap, like the Button Map Button, but it is a hotkey: function + it, or the hotkey combo + it, runs the running definition's `disc_next` through the router (RetroArch's: Page Up, Page Down, Page Up, which PROVISION binds to its disc keys; every other shipped profile's is `none`). It is checked ahead of the other hotkey buttons, and does nothing with Universal Hotkeys off.
- **In padd:** `ChordConfig::disc` (`chordConfigFrom` reads the key as `standardSettingButton` names it), `Chords::isDiscButton`, and `runHotkey`'s first test; the combo counts it as a hotkey button, so the press is kept from the game. `kHotkeyDiscKey` joins `kPaddSettings`, so Linux's Settings supports the key and the row shows.
- **Shared with Nano:** the row, its options and the start-up move off the other hotkeys' buttons (`NanoMenuButtonMap.cpp`), and the button map's legend row, were already shared; `cases.json`'s `chords` section gains the Disc Swap cases and a `disc` setting.
- **Tests:** `chords_test` (by position through the swap, Off, Universal Hotkeys off, through the combo, the store key) and `shared_cases_test` (the new `cases.json` cases); `settings_test` now pins the key as supported.

### 11.13 The DS's touch screen without a touch screen (SeedlessDS)

SeedlessDS's Linux program draws a pointer on the DS's touch screen, so a DS game's menus work with a pad alone, D-pad included. The code is in the program's repository (`linux/src/input.c`, `linux/play/pen.cpp`, `linux/ui/README.md` "The touch pointer").

| What | On any pad | On the RG ARC-D |
| --- | --- | --- |
| Turn it on or off, in the menu | Quick Menu → SeedlessDS Menu → **Touch pointer**, the second entry | F, then the same |
| Move it | The D-pad: one press is one dot, held it gets faster. Also the right stick | The D-pad |
| Touch, hold, drag | The bottom face button (`BTN_SOUTH`), held for a drag | **B**, the lower button |
| Put it on a button (it has none by default, CU-ARCD-21) | SeedlessDS Menu → Settings → Controller → Map gamepad buttons → Touch pointer | The same |

- **What the game keeps:** the left stick and every other button. While the pointer is on, the D-pad and the bottom face button are not the game's. With it off nothing is taken.
- **L3 and R3 are for the screens** (CU-ARCD-21, CU-DS-SIDE-DEFAULT; **Z** and **C** on the RG ARC-D): L3 swaps the two, R3 changes between Side by Side and Side by Side Big + Little, each as it is let go of. Over Nano's Stacked layouts, or screens you moved yourself, they do nothing. Held together they are the hotkey combo, and with the function button part of a hotkey: SeedlessDS gets nothing of them then. With Select held they do nothing here.
- **Layouts:** the pointer cannot leave the touch screen, in every layout, swapped and turned. When only the DS's top screen is shown, the touch screen takes its place for as long as the pointer is there; the setting stays.
- **A real touch screen** works beside it, and a finger goes first.
- **It is off when a game starts,** and stays as it is through the program's menus until the game is closed.
- **Mouse Mode** (the Control Center's Mouse tile, or Select + R1 held 2 s) moves the same pointer and presses it with its left button, in the game and in SeedlessDS's own menus. That is the way on Android, where SeedlessDS has no pointer of its own.
- **SeedlessDS's menus** need the D-pad and two buttons: an Xbox pad's A confirms and B goes back (on the RG ARC the printed A and B, CU-ARCD-LABELS-1). Without the Dual Screen plane's keyboard a text is typed on a keyboard in the dialog: the D-pad and the right button type, the top button deletes, the left one is Shift, Start is OK.

## 12. Sources

- **Android, the build-43 tree** (`thimsy-os-43fix`, `7dd7349`):
  - `patches/thimsy/0001-thimsy.patch`:
    - PhoneWindowManager.java 2618-3149 and 7458-7750;
    - `ThimsyDeviceKeys.java` 82-98, 151-285, 352-503;
    - `ThimsyHotkeyController.java` 64-302;
    - InputDispatcher.cpp 102-139, 1197-1326, 4631-4819;
    - gammapad `InputTransformer.cpp` 270-272, `GamepadManager.cpp` 1056-1089, `VirtualGamepad` (P43:190956-190975), `RumbleRoute.h` 45-109, `DockWake.h` (P43:189814), `InstanceLock.h` (P43:190682), and `gammapad/test/InputTransformer_test.cpp` (P43:191220);
  - `HOTKEYS.md` (21-36, 81-111, 206-241, 257-295, 379-420);
  - `README.md` (110-152, 583-599);
  - `OWNER_DECISIONS_43.md` (490-524);
  - `TODO.md` (150-167, 697-698);
  - `dual_screen_43_plan.md`:102;
  - `mods/device-keys.json`;
  - `mods/10-update-emulators.sh`:186-208.
- **This repository, `linux-next` at `aa0ba17`:**
  - `linux/src/thimsy-padd/`:
    - `src/main.cpp` (152-233, 259-274, 346-393);
    - `src/core/Merger.h` (10-15, 50-58);
    - `src/core/Merger.cpp` (133, 223);
    - `src/core/PadSpec.h` (27-34, 126-135);
    - `src/core/Rumble.h` (56);
    - `src/io/EvdevSource.h` (7-11);
    - `src/io/UinputSink.h`;
    - `src/io/UinputSink.cpp` (27-38, 99-113, 160-169);
    - `src/io/Control.h` (1-85);
    - `README.md`;
    - `tests/traces/external-pad.*`;
  - `linux/src/thimsy-session/src/io/Evdev.h` (4-7);
  - `linux/src/thimsy-session/src/core/KeyMachine.h` (17-19, 54);
  - `linux/src/thimsy-session/src/Session.cpp` (509-517, 610-617);
  - `linux/board/rk3566/devices/anbernic-rg-arc-d.json` (pad section);
  - `linux/board/rk3566/linux.d/00-base.fragment`:22;
  - `linux/schema/device.d/pad.schema.json` (the pad block, CU-REG-BUILD-5);
  - `nano/NanoAbxy.h` (1-117);
  - `nano/NanoMenuInput.cpp` (76-88, 1421, 3107-3130, 3695-3696, 4048-4104);
  - `nano/platform/linux/InputPolicy.h` (15-38);
  - `nano/platform/linux/Launcher.cpp`:130;
  - `nano/platform/linux/tests/settings_test.cpp` (213-233);
  - `docs/linux/DECISIONS.md`: D23 (158-163), I13 (304), G3a-13 (528), the external-pad note (661), Q4 (673);
  - `docs/linux/IMPLEMENTATION.md` F.2 (954-975);
  - `docs/linux/FEATURE-GAPS.md` (rows Q-5, Q-12, C-1 to C-10);
  - `controller_layout_plan.md` (100-108, 346, 655).
- **The `linux` branch (`80590ae`):**
  - `docs/linux/overlay.md` (sections 1, 4.2, 4.4, 5.1-5.6, 14 Q7 and Q12);
  - `docs/linux/DECISIONS.md` OA-69.
- **Kernel:**
  - `Documentation/input/gamepad.rst`, the face-button layout;
  - `include/uapi/linux/uinput.h`: `UI_SET_PHYS`, `UI_SET_PROPBIT`, `UI_SET_FFBIT`, and the FF upload and erase requests;
  - the code families (5.1, OA-76 Q10), `torvalds/linux` master read 2026-12-01: `drivers/input/joystick/xpad.c` (`xpad_common_btn`, `xpad360_process_packet`, `xpadone_process_packet`), `drivers/hid/hid-microsoft.c` (`ms_devices`, `ms_input_mapping`), `drivers/hid/hid-playstation.c` (`ps_gamepad_buttons`), `drivers/hid/hid-nintendo.c` (`procon_button_mappings`), `drivers/hid/hid-sony.c` (`sixaxis_keymap`);
  - the player LEDs (4.12), `torvalds/linux` master read 2026-11-30: `drivers/input/joystick/xpad.c` (`xpad_led_probe`, `xpad_send_led_command`, `xpad_identify_controller`), `drivers/hid/hid-playstation.c` (`ps_led_register`, `ps_lightbar_register`, `dualsense_set_player_leds`, `dualshock4_set_default_lightbar_colors`, `lightbar_leds_info`), `drivers/hid/hid-nintendo.c` (`joycon_leds_create`, `joycon_player_led_patterns`, the Switch 2 LEDs), `drivers/hid/hid-sony.c` (`sony_leds_init`, `sixaxis_set_leds_from_id`).
- **AOSP 14 key layouts** (`platform/frameworks/base`, `android14-release`, `data/keyboards`): `Generic.kl`, `Vendor_045e_Product_028e.kl`, `_02e0.kl`, `_02fd.kl`, `Vendor_054c_Product_0ce6.kl`, `Vendor_054c_Product_05c4_Version_8111.kl`, `Vendor_057e_Product_2009.kl` (5.1).
- **SDL_GameControllerDB** (`gamecontrollerdb.txt`, read 2026-12-01): the Linux lines `030000005e0400008e02000014010000`, `050000005e040000200b000013050000`, `050000005e040000fd02000003090000`, `050000005e040000e002000003090000`, `030000004c050000e60c000011810000`, `030000004c050000c405000011810000`, `030000007e0500000920000011810000` (5.1).
- **AOSP 14** (`platform/frameworks/native`, `android14-release`): `services/inputflinger/reader/EventHub.cpp` (`findSysfsNodes`, `readLightsConfiguration`, `setLedForControllerLocked`, `getNextControllerNumberLocked`) and `services/inputflinger/reader/controller/PeripheralController.cpp` (the player-id light's pattern, `setLightPlayerId`).
