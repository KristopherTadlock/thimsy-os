# thimsy-padd

Merges a device's input nodes into one virtual pad, `Thimsy Gamepad` (bus virtual, vendor
0x5448, product 0x0001), from the `pad` section of `device.json`
(`linux/schema/device.schema.json`), and passes every external pad through its own uinput device,
its mirror, so the controls behave as on Android for every pad (`docs/linux/controls.md`, OA-69
Q14). Design: `docs/linux/IMPLEMENTATION.md` F.2, decisions D23, I12, I13. Installed as
`/usr/bin/thimsy-padd`; `S02padd` starts it at boot.

What it does for every pad, the built-in one and each mirror alike:

- **ABXY Swap** (`persist.gammaos.gamepad.abxy_swap`): bottom <-> right and top <-> left on the
  output, live (test 37), in each pad's own codes (`BTN_SOUTH` <-> `BTN_EAST` and `BTN_NORTH` <->
  `BTN_WEST` on most pads).
- **Code families** (OA-76 Q10, `nano/NanoPadStandard.h`): drivers send the top and left buttons on
  different codes (xpad's X, the left button, is 307, `gamepad.rst`'s top). Each pad's family comes
  from its driver (sysfs), ids or phys, and the swap, the tag, the hotkey layer and a merged pad's
  routes read its buttons through it. A mirror's phys carries its family (`thimsy-padd/p2/x/...`) and
  the tap's pad record its number, so Nano reads it the same way.
- **The face-button source tag**: `EV_MSC MSC_SERIAL` (1 Nintendo print, 2 Xbox) before every face
  button, and a phys starting `thimsy-padd/`, so Nano's `NanoAbxy` reads each pad by its print.
- **The hotkey layer** while a game runs (the stage's `sys.thimsy.stage.pid`, or with no stage the
  session's `sys.thimsy.game.pid`) or the menu is shown: the function button (`pad.hotkey.button`,
  or `BTN_MODE` on any pad), chords across pads, the hotkey combo, the 3 s hold to quit and the 10 s
  emergency. Summons are written to Android's `sys.gammaos.nano.qs_summon`, `show_overlay` and
  `bmap_dev` and sent on the tap; with no Nano menu over the game (`sys.thimsy.overlay.path` unset
  or `none`) the tap runs the profile's `menu` action instead. Function + Select flips the global shader
  (`persist.gammaos.shader.enable`, on a worker thread). The function button's state goes to
  `sys.thimsy.padd.fn` for the session's function + Volume, and a clean hold of it (on its own
  over a game with a Nano menu over it) to `sys.thimsy.padd.fn_hold`, its CLOCK_MONOTONIC start,
  for thimsy-rescue's 2 s no-summon take-over (CU-W40-D13-4). Toolbox's "%s Button Opens Quick Menu"
  off gives the button to games. Back (`pad.hotkey.back`) acts on release, and doubles as the
  function button on devices with none (`pad.hotkey.fallback`). PADD-CHORDS
  (`docs/linux/DECISIONS.md`).
- **The two-finger tap over a game** (W40-D3d, `docs/linux/DECISIONS.md` CU-W40-D3-7): while
  `persist.gammaos.nano.two_finger_quickmenu` is on (off by default, as nano-144), padd opens every
  direct-touch panel (`core/TouchTap.h`'s `isTouchscreenNode`), never grabbing or hiding it, and a
  two-finger tap over a game opens the Quick Menu as the function button does, with nano-144's rule
  (`nano/NanoTwoFingerTap.h`). With the switch off nothing reads the touchscreen.
- **Mouse Mode** (PADD-MOUSE, `docs/linux/DECISIONS.md` CU-PADD-MOUSE-1 to 6): while
  `sys.gammaos.gamepad.mouse_active` is on and a game is in front, `core/MouseMode` takes the sticks,
  the d-pad, R2, L2 and the bottom and left face buttons from player 1 and drives "Thimsy Virtual
  Mouse", made on demand, at Nano's Mouse Mode speeds (`persist.gammaos.gamepad.mouse_*`). Select +
  R1 held 2 s toggles it; Controller Bindings off and padd's start turn it off.
- **The hotkey router** (`overlay.md` 5.2, PADD-ROUTER): Android's ThimsyHotkeyController ported.
  Save, load, fast forward, rewind, quit and the menu action run the running definition's hotkey
  profile (`sys.thimsy.game.definition`; `mods/hotkeys/*.json`'s format, from
  `/storage/.config/thimsy/hotkeys` then `/usr/share/thimsy/hotkeys`, read once per launch). Keys are
  tapped for 100 ms (or held, or sent in a sequence) on Thimsy Keys, which always stands; held keys
  are let go when the menu opens, at quit, at another launch and at sleep. `exit` is the stage's
  `close`, `force_stop` its `close now`, `retroarch_cmd` goes to RetroArch's stdin through the stage
  (`stage.sock`'s `ra`); without a stage the session's `quit-game`. The 3 s hold runs the profile's
  quit.
- **Menu blocking**, intercept as a lease (`overlay.md` section 8, guard 3): a summon gives a lease to
  every tap client, a client asks for one or gives it back on its connection (`intercept on`,
  `intercept off`), and its connection closing gives it back at once; intercept is on while any
  client holds one. padd starts with it off; `sys.thimsy.padd.intercept` is only its mirror. On a
  change every device releases what it holds and centres its axes in one batch; the events go to the
  tap, each batch led by a pad record naming the player. Keyboards are grabbed while it is on (their
  held keys let go for the game first) and their keys go to the tap too. The 10 s emergency drops
  every lease and sends the stage `overlay-reset`. A tap client's `key <code>` is tapped on Thimsy
  Keys for the game, intercept on or off.
- **Force feedback**: the built-in pad's goes to the vibrator node; a mirror's goes, whole, to its
  own pad. Rumble is left playing when intercept goes on, as on nano-144 (DECISIONS.md CU-W40-D17-1).
- **Players**: Thimsy Gamepad is 1, each external pad the lowest free number when it comes, kept
  until it goes (`sys.thimsy.padd.player.<N>`; OA-77: assigned once, nobody promoted or renumbered).
  Every pad's id (a handle never given to another pad while padd runs) and number is in
  `sys.thimsy.padd.pads`; Nano's External Controllers sub-section
  asks for a new number through `sys.thimsy.padd.assign` (a number another pad holds is swapped).
- **Merge Controllers** (`docs/linux/controls.md` 4.11, OA-76 Q1, OA-77): on by default, in every
  display mode, one external controller is fed into Thimsy Gamepad by position instead of a mirror,
  so it and the built-in controls are player 1; the rest keep their mirrors and numbers. Nano's
  `NanoPadMerge.h` says whether it is on; which pad gets which number is still
  `src/core/PadPlanV1.h`, the plan before the player slots. Android's gammapad has the owner's
  owner56-1 plan (16 players, one device per player, overlap, remembered numbers); padd follows it
  (`docs/linux/DECISIONS.md` CU-SYNC57-6). The key is
  `persist.gammaos.gamepad.merge_external` (while it is unset, the older `.merge`). Thimsy Gamepad always declares the standard buttons,
  both sticks and FF_RUMBLE, so a merged pad fits; its rumble goes where `NanoRumbleRoute.h` says
  (the Vibration Device, else player 1's pad pressed last).
- **Player LEDs** (`docs/linux/controls.md` 4.12, OA-76 Q7): whenever an external pad's player
  changes, padd writes its number to the pad's own LEDs through sysfs (an Xbox 360 pad's ring, a
  DualSense's player LEDs and lightbar, a DualShock 4's lightbar, a Switch pad's and a DualShock 3's
  player LEDs), and once more a second later. The merged pad shows 1. Nano's `NanoPadLights.h` has the
  patterns, the search and the writes (gammapad is to use the same on Android); a pad with none is
  left alone.
- **The pad settings** (`docs/linux/controls.md` 11.8): Gamepad Settings' stick transforms (Invert
  Left and Right Stick, Global Sensitivity, Analog to D-Pad, D-Pad to Analog), Button and Axis Remap,
  Button Combo Map, Axis to Button, Button to Trigger Axis and the Passthrough Blacklist on every pad's
  output, after ABXY Swap, by Nano's shared `NanoPadTransform.h` and `NanoPadRemap.h` (gammapad's
  rules); the Calibrate Analog Sticks wizard's results on the built-in sticks (left out while
  `sys.gammaos.gamepad.calibrating` is 1); PWM Enable and Intensity on the built-in motor. With every
  setting at its default the stage is skipped.
- **Mappings**: `/run/thimsy/input/gamecontrollerdb.txt` (SDL) and
  `/run/thimsy/input/autoconfig/udev/Thimsy Gamepad.cfg` (RetroArch), made from the pad's layout.

Source layout:

- `src/core/` is pure (no I/O, no clock) and tested on the host: `PadSpec` (device.json),
  `Merger` (remaps, the hat, intercept, swap, tag, withholding), `Calibrate` (axis ranges), `Rumble`
  (force feedback to the vibrator node), `PadClass` (which nodes are external pads, the tags),
  `Mirror` (one external pad), `Xform` (the pad settings' output stage, which Merger and Mirror run),
  `Chords` (the hotkey layer, on Nano's shared rule headers), `MouseMode` (the pointer from the pad), `HotkeyRouter` (the profiles and the
  drivers, with a fake clock in its tests), `Router`
  (what the daemon does with each pad, key and setting, and its store writes), `Players`,
  `Mappings`, `Replay` (the trace runner, which drives the Router), `InputCodes` (names, generated
  by `tools/gen-input-codes.py` from `linux/input-event-codes.h`).
- The hotkey rules are Nano's own (OA-73): `NanoHotkeyCombo.h`, `NanoDeviceKeysRules.h` and
  `NanoPadStandard.h`, Merge Controllers' `NanoPadMerge.h` and `NanoRumbleRoute.h`, the player
  LEDs' `NanoPadLights.h`, and the pad settings' `NanoPadTransform.h` and `NanoPadRemap.h` (these two
  dual-licensed Apache-2.0 OR MIT), from `../../../nano` (`NANO` in the Makefile, `THIMSY_NANO_DIR` in
  CMake), header only. The names and numbers padd shares with Nano on Linux are libthimsy's
  `thimsy/padd_protocol.h`.
- `src/io/` is the Linux side: `EvdevSource` (sysfs scan with the classifier's inputs, open,
  `EVIOCGRAB`, unlink to hide, force-feedback pass-through), `UinputSink` (`UI_DEV_SETUP`,
  `UI_ABS_SETUP`, phys, properties, FF upload and erase), `Control` (the settings the controls
  follow, `sys.thimsy.padd.ready`, the intercept tap with its pad and summon records and its clients'
  requests, and `stage.sock`'s verbs).
- `src/main.cpp`: one epoll loop around the Router: epoll, evdev, uinput, sysfs and the timers.

Host check (WSL, behind the memory guard):

    nice -n 19 make -C linux/src/thimsy-padd -j1 check

`tests/traces/*.trace` run through `padd-replay` must print their `.golden` file.
`shared_cases_test` runs Nano's `nano/test/fixtures/devkeys/cases.json` (the cases Android is held
to) through the hotkey layer and `tests/traces/players/plan_v1_cases.json` through the Router, `padclass_test` the shared `nano/test/fixtures/padclass/nodes.json`, and
`xform_cases_test` the pad settings' `nano/test/fixtures/padtransform/cases.json`. After a
deliberate change of behaviour, `make golden` rewrites the goldens; review the diff before
committing. The trace format is described in `src/core/Replay.h`.

Not testable on the host: grabbing, hiding by unlink, real uinput and force feedback on a
vibrator or a pad (Phase 0 (c), open question 4; controls.md device checks C-1 to C-11).
