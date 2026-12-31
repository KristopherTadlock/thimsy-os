# thimsy-padd

Merges a device's input nodes into one virtual pad, `Thimsy Gamepad` (bus virtual, vendor
0x5448, product 0x0001), from the `pad` section of `device.json`
(`linux/schema/device.schema.json`), and feeds every external pad into its player's device: that one
for player 1, `Thimsy Player 2` to `Thimsy Player 16` for the others (`docs/linux/controls.md` 4,
OA-85). Design: `docs/linux/IMPLEMENTATION.md` F.2, decisions D23, I12, I13. Installed as
`/usr/bin/thimsy-padd`; `S01padd` starts it at boot.

What it does (the menus, the hotkeys, ABXY Swap, Mouse Mode and Thimsy Keys are player 1's only):

- **ABXY Swap** (`persist.gammaos.gamepad.abxy_swap`): bottom <-> right and top <-> left on the
  output of Thimsy Gamepad, live (test 37).
- **The RG ARC's A, B, X and Y by their print** (CU-ARCD-LABELS-1): outside RetroArch and in Mouse Mode the
  built-in pad gives them as an Xbox pad's of those names (`facesByPrint`, `Merger::setPrinted`). Every other pad,
  and the ARC's in RetroArch, goes by position.
- **Code families** (OA-76 Q10, `nano/NanoPadStandard.h`): drivers send the top and left buttons on
  different codes (xpad's X, the left button, is 307, `gamepad.rst`'s top). Each pad's family comes
  from its driver (sysfs) or ids, and its routes into its player's device read its buttons through
  it. Every device padd makes has `gamepad.rst`'s codes.
- **The face-button source tag**: `EV_MSC MSC_SERIAL` (1 Nintendo print, 2 Xbox) before every face
  button, and a phys starting `thimsy-padd/`, so Nano's `NanoAbxy` reads each pad by its print.
- **The hotkey layer** while a game runs (the stage's `sys.thimsy.stage.pid`, or with no stage the
  session's `sys.thimsy.game.pid`) or the menu is shown: the function button (`pad.hotkey.button`,
  or `BTN_MODE` on any of player 1's pads), chords across them, the hotkey combo (off by default; once chosen its buttons, and whatever is pressed or moved with
  them, never reach the game, and one alone is a tap as it is let go: CU-HOTKEY-HOLD), the 3 s hold to quit (on a
  device with no Back button a 2 s hold goes Home instead, as Back's 3 s does: `go_home`, the overlay up, the
  game's quit) and the 10 s emergency. Summons are written to Android's `sys.gammaos.nano.qs_summon`, `show_overlay` and
  `bmap_dev` and sent on the tap; with no Nano menu over the game (`sys.thimsy.overlay.path` unset
  or `none`) the tap runs the profile's `menu` action instead. Function + Select flips the global shader
  (`persist.gammaos.shader.enable`, on a worker thread). The function button's state goes to
  `sys.thimsy.padd.fn` for the session's function + Volume, and a clean hold of it (on its own
  over a game with a Nano menu over it) to `sys.thimsy.padd.fn_hold`, its CLOCK_MONOTONIC start,
  for thimsy-rescue's 2 s no-summon take-over (CU-W40-D13-4). Toolbox's "%s Button Opens Quick Menu"
  off gives the button to games, except where there is no Back button. Back (`pad.hotkey.back`) acts on release, and doubles as the
  function button on devices with none (`pad.hotkey.fallback`). PADD-CHORDS
  (`docs/linux/DECISIONS.md`).
- **The two-finger tap over a game** (W40-D3d, `docs/linux/DECISIONS.md` CU-W40-D3-7): while
  `persist.gammaos.nano.two_finger_quickmenu` is on (off by default, as nano-144), padd opens every
  direct-touch panel (`core/TouchTap.h`'s `isTouchscreenNode`), never grabbing or hiding it, and a
  two-finger tap over a game opens the Quick Menu as the function button does, with nano-144's rule
  (`nano/NanoTwoFingerTap.h`). With the switch off nothing reads the touchscreen.
- **Mouse Mode** (PADD-MOUSE, `docs/linux/DECISIONS.md` CU-PADD-MOUSE-1 to 6): while
  `sys.gammaos.gamepad.mouse_active` is on and a game is in front, `core/MouseMode` takes player 1's
  whole pad and drives "Thimsy Virtual Mouse", made on demand, with Android's controls: the left stick
  and the d-pad point, the right stick scrolls (without one nothing does), the bottom face button
  clicks, the top one right-clicks, the right one is Back (`KEY_BACK` on Thimsy Keys, as in Browser
  Mode) and the left one held is Boost. Nothing else reaches the game but L1, R1, Start and Select
  once all four are held (RetroArch's menu); the function button, the
  device's own Back button, the hotkeys, Custom Button Actions (a gamepad button one taps is the
  game's, not a click), volume, the menu and the keyboard work as ever. The speeds are Nano's Mouse
  Mode rows (`persist.gammaos.gamepad.mouse_*`), and Global Sensitivity, Analog to D-Pad, D-Pad to
  Analog and Axis to Button wait meanwhile, as in gammapad. Select + R1 held 2 s toggles
  it, not while Nano's menu or keyboard has the pad; Controller Bindings off and padd's start turn it
  off. A change over a game goes to `sys.thimsy.padd.mouse_mode` (`on`, `off`), for which the session shows
  Nano's banner, once the Quick Menu has closed; the game's end, the browser and Controller Bindings off say nothing.
- **The hotkey router** (`overlay.md` 5.2, PADD-ROUTER): Android's ThimsyHotkeyController ported.
  Save, load, fast forward, rewind, quit and the menu action run the running definition's hotkey
  profile (`sys.thimsy.game.definition`; `mods/hotkeys/*.json`'s format, from
  `/storage/.config/thimsy/hotkeys` then `/usr/share/thimsy/hotkeys`, read once per launch). Keys are
  tapped for 100 ms (or held, or sent in a sequence) on Thimsy Keys, which always stands; held keys
  are let go when the menu opens, at quit, at another launch, at a switch's next game and at sleep.
  `exit` is the stage's `close`, `force_stop` its `close now`, `retroarch_cmd` goes to RetroArch's stdin through the stage
  (`stage.sock`'s `ra`); without a stage the session's `quit-game`. The 3 s hold runs the profile's
  quit.
- **Menu blocking**, intercept as a lease (`overlay.md` section 8, guard 3): a summon gives a lease to
  every tap client, a client asks for one or gives it back on its connection (`intercept on`,
  `intercept off`), and its connection closing gives it back at once; intercept is on while any
  client holds one. padd starts with it off; `sys.thimsy.padd.intercept` is only its mirror. On a
  change every device releases what it holds and centres its axes in one batch; player 1's events go
  to the tap, each batch led by a pad record. Keyboards are grabbed while it is on (their
  held keys let go for the game first) and their keys go to the tap too. The 10 s emergency drops
  every lease, clears the summon keys and sends the stage `overlay-reset`. A tap client's `key <code>` is tapped on Thimsy
  Keys for the game, intercept on or off.
- **Force feedback**: player 1's goes to the vibrator node, the pad pressed last or the Vibration
  Device; another player's rumble to every pad of that player. The kernel gives each such command back
  on the pad's node; padd drops it as it comes in (`outputEcho`, gammapad's own rule). Rumble is left playing when intercept goes on, as on nano-144 (DECISIONS.md CU-W40-D17-1).
- **Players** (`nano/NanoPadMerge.h`'s `PlayerPlan`, as Android's gammapad; `docs/linux/controls.md`
  4.2, 4.7, 4.11; OA-84, OA-85): the built-in controls are always player 1, and with Merge Controllers
  on (`persist.gammaos.gamepad.merge_external`, the default) the first external controller is too.
  Every other takes the lowest free number and keeps it; a number set by hand may be shared; the 17th
  controller waits, silent. A player's device is made when it gets a pad and stays, idle, while a game
  runs. All have one layout, and one identity but for the version, the player's number (CU-PLAYERS57-2).
  Players 2 to 16 are silent on the home, under the menu and
  past the number of players the app takes (`/usr/share/thimsy/padd/players.txt`: `mods/gammapad/players.txt`
  and `linux/package/thimsy-padd/players-linux.txt`).
- **What Nano reads and asks** (`thimsy/padd_protocol.h`): `sys.thimsy.padd.player.<N>`,
  `/run/thimsy/padd-slots` with `sys.thimsy.padd.slots_gen`, `sys.thimsy.padd.pads` and `merged`;
  `assign`, `identify`, `vibrate` and their answers `pressed` and `vibrated`.
- **Player LEDs** (`docs/linux/controls.md` 4.12, OA-76 Q7): whenever an external pad's player
  changes, padd writes its number to the pad's own LEDs through sysfs (an Xbox 360 pad's ring, a
  DualSense's player LEDs and lightbar, a DualShock 4's lightbar, a Switch pad's and a DualShock 3's
  player LEDs), and once more a second later. Nano's `NanoPadLights.h` has the
  patterns, the search and the writes (gammapad is to use the same on Android); a pad with none is
  left alone. The pads of one Xbox 360 wireless receiver have their rings in one directory: padd notes
  each pad's own as it comes, and writes nothing when it is not certain whose is whose.
- **D-pad Acts As** (`nano/NanoDpadAxis.h`, CU-DPAD-AXIS) where `pad.sticks` lacks a stick: the built-in D-pad
  as the left or right stick, or with the four buttons as both, over a game or app. The hotkey combo or the
  function button with a direction chooses (Chords), the Quick Menu writes `sys.gammaos.gamepad.dpad_axis`, and
  every start and end of a game puts the D-pad back unless `persist.gammaos.gamepad.dpad_axis_reset` is 0. So does
  opening an emulator's own menu from a mode it could not be worked in; a launch Keep Running parked has its mode back.
- **The browser's layouts** (`nano/NanoBrowserPad.h`, CU-BROWSER-PADS) by the same `pad.sticks`: with one stick it
  points and the D-pad scrolls; with none the D-pad points and L2/R2 scroll. Both begin in cursor mode at each
  launch. Player 1's external controller has the layout for two sticks; the pad used last decides (BrowserMode).
- **The pad settings** (`docs/linux/controls.md` 11.8): Gamepad Settings' stick transforms (Invert
  Left and Right Stick, Global Sensitivity, Analog to D-Pad, D-Pad to Analog), Button and Axis Remap,
  Button Combo Map, Axis to Button, Button to Trigger Axis and the Passthrough Blacklist on every pad's
  output, after ABXY Swap, by Nano's shared `NanoPadTransform.h` and `NanoPadRemap.h` (gammapad's
  rules); the Calibrate Analog Sticks wizard's results on the built-in sticks (left out while
  `sys.gammaos.gamepad.calibrating` is 1); PWM Enable and Intensity on the built-in motor. With every
  setting at its default the stage is skipped.
- **Mappings**: `/run/thimsy/input/gamecontrollerdb.txt` (SDL, one line for all players) and, in
  `/run/thimsy/input/autoconfig/udev`, `Thimsy Gamepad.cfg` and `Thimsy Player 2.cfg` to `16`
  (RetroArch), made from the pad's layout.

Source layout:

- `src/core/` is pure (no I/O, no clock) and tested on the host: `PadSpec` (device.json),
  `Merger` (remaps, the hat, intercept, swap, tag, withholding), `Calibrate` (axis ranges), `Rumble`
  (force feedback to the vibrator node), `PadClass` (which nodes are external pads, the tags),
  `PadSlots` (gammapad's slot rules, copied; `tests/unit/test_padd_slots_parity.py`), `PressWatch` (whose
  button was pressed, for identify), `Xform` (the pad settings' output stage, which Merger runs),
  `Chords` (the hotkey layer, on Nano's shared rule headers), `MouseMode` (the pointer from the pad), `HotkeyRouter` (the profiles and the
  drivers, with a fake clock in its tests), `Router`
  (what the daemon does with each pad, key and setting, and its store writes), `Players`,
  `Mappings`, `Replay` (the trace runner, which drives the Router), `InputCodes` (names, generated
  by `tools/gen-input-codes.py` from `linux/input-event-codes.h`), and three small rules of the daemon's:
  `ScanPlan` (when it looks for nodes again), `NodeAccess` (the rights a hidden node is given back
  with) and `HeldKeys` (a grabbed keyboard's keys the menu must be told are up).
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
to) through the hotkey layer and `nano/test/fixtures/players/cases.json` through the Router, `padclass_test` the shared `nano/test/fixtures/padclass/nodes.json`, and
`xform_cases_test` the pad settings' `nano/test/fixtures/padtransform/cases.json`. After a
deliberate change of behaviour, `make golden` rewrites the goldens; review the diff before
committing. The trace format is described in `src/core/Replay.h`.

`tests/daemon_e2e.py` runs the daemon as root on a kernel's own uinput and uhid devices: grabbing,
hiding, 16 players, a pad that drops out in a game, a restart, a keyboard as the menu opens and closes.
CI runs it; `make check` does not.

Not testable without the hardware: force feedback on a vibrator or a pad, LEDs, Bluetooth, and what
emulators make of the devices (controls.md device checks C-1 to C-17).
