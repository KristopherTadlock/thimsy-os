# Universal hotkeys

Applies to Thimsy OS built from GammaOS Next 1.4.4 source for the RG Cube (branch `nano-144`).

Status: implemented. The per-emulator bindings come from each emulator's source code and are not yet tested on a device (see [Testing](#testing)).

## What it does

Hold the **Anbernic button**, or the **hotkey combo** once you have chosen one (it is off by default), in a game and press another button:

| Action | Default chord | Kind |
|---|---|---|
| Save state | Anbernic + R1, or the combo + R1 | one shot |
| Load state | Anbernic + L1, or the combo + L1 | one shot |
| Fast forward | Anbernic + R2, or the combo + R2 | toggle |
| Rewind | Anbernic + L2, or the combo + L2 | toggle |
| Quit game | Anbernic, or the combo, held on its own for 3 s | one shot |
| Next disc | Anbernic + the left face button (printed Y on the RG Cube), or the combo + it | one shot |
| D-pad as the left stick, the right stick, or both sticks | Anbernic, or the hotkey combo if one is chosen, + D-pad left, right, up; down for the D-pad again | choice, only on a device that lacks a stick |

- R is "forward" (save, fast forward) and L is "back" (load, rewind).
- **Next disc** changes a multi-disc game started from an `.m3u` playlist to its next disc; on the last disc it stays there (RetroArch shows the disc number). There is no previous-disc hotkey. It works in RetroArch; standalone emulators show it as Not available ([Disc swap](#disc-swap)).
- **D-pad Acts As** (owner, 2026-12-30; docs/linux/DECISIONS.md CU-DPAD-AXIS) is there only where the device itself lacks an analog stick, and only for its built-in controls. Left makes the D-pad the left stick, right the right stick, up the left stick with the four face buttons as the right one (by position; on the RG ARC A is down, B right, X left, Y up), down the D-pad again. A direction for a stick the device has does nothing. The mode acts in games and apps only: Nano's own screens and the hotkeys always get the real D-pad and buttons. A notice names each change; **Quick Menu > Controller > D-pad Acts As** has the same choices. Opening an emulator's own menu (L1 + R1 + Start + Select, its hotkey or the Quick Menu's row) brings the D-pad back from the modes right and up, in which that menu can't be worked; for a menu opened some other way press down first. It goes back to the D-pad whenever a game or app starts or ends, unless **Reset D-pad After Each Game** is off.
- **D-pad Default** (CU-DPAD-AXIS-10 to -13), on the same devices: what the D-pad is as a game starts, per game system and per game. Dreamcast, Xbox, PS2, GameCube, Wii and PS Vita start with Left Stick, apart from the Wii games whose layout plays on the D-pad. A hotkey changes the running game only.
- **A chord acts when the button that completes it is let go** (owner, 2026-12-27: "hotkeys are always on key release"), everywhere: over a game and in Nano's own menus, on Android and on Linux. Anbernic + R1 saves as R1 is let go, and Anbernic + the Button Map Button shows the map as that button is let go. It acts once however long the button was held, and also when the Anbernic button or the combo was let go before it. The button never reaches the game, neither its press nor its release. If the game ends, a menu opens, Universal Hotkeys is turned off or the controller goes while it is held, nothing runs. Volume with the Anbernic button (brightness) is not a hotkey and still acts on the press.
- **Start + Select + L1 + R1 opens the emulator's own menu**, pressed in any order, and is nobody's hotkey, whatever L1 and R1 are set to ([below](#an-emulators-own-menu)). With Start + Select held, L1 alone still loads and R1 alone still saves, as that button is let go. With all four down nothing else runs (not a third button's hotkey that was still held, nor the Quit Game Button's hold), the hold to quit does not start again, and no hotkey runs until Start and Select are let go. The menu opens as the first of L1 and R1 is let go. The game never has the four down together: the last one stays from it, and the others are let go in it. That holds too when one of them slipped and is pressed again last. RetroArch opens its menu itself and gets all four buttons; so does an app with no menu Thimsy can open. Where Start + Select is the hotkey combo, that app gets the four at once, as the last one goes down.
- **A button that starts chords acts on its own only when it is let go**, since until then it may still become a chord: the Anbernic button (the Quick Menu), Back, and Start + Select or the hotkey combo (the Quick Menu, in Nano's menus). Holds stay holds: 3 s to quit (or go Home; 2 s where the function button is the only one), the 1 s *Quit Game Button* hold, and the 10 s recovery.
- Quit needs a 3 s hold with nothing else pressed, so it can't happen by accident. Any other key during the hold cancels it until every button is let go and the hold starts again.
- Where the function button is Android's `HOME` key, its 3 s hold goes Home instead of quitting, with Universal Hotkeys on or off ([The function button is `HOME`](#the-function-button-is-home)). The hotkey combo's hold still quits; with Hotkey Combo Off no hold to quit is left there.
- The buttons can be changed under **Settings → Gamepad Settings → Hotkeys**. *Quit Game Button* adds a button chord for quit; it is off by default. Its 1 s hold (*Hold to Quit*) quits while it is held; with *Hold to Quit* off it quits as the button is let go.
- The Anbernic button on its own opens the Quick Menu when it is **released**, over a game and in Nano's own menus alike. Start + Select opens the Quick Menu only in Nano's own menus, never in a game. It always does there, whatever Hotkey Combo says, and the chosen combo does too.
- **In Dual Screen over a game** the Quick Menu and the Applications view are touch-only on the second screen (build 48): the game keeps running and keeps the controller, and Nano doesn't read the buttons for them. The chords still open them: the Anbernic button's release the Quick Menu, Anbernic + Start Applications. Home and Close Game are by touch there, or Back held 3 s (on the Cube the Anbernic button is F10, which has no hold to Home). Start + Select belong to the game there. A tap on the menu reaches only the menu; Back closes it and does not reach the game. A Nano pop-up the game did not ask for shows on the Cube's screen and is answered by touch; one the game asked for (its USB permission) shows on the main screen with the controller. The controller view (Anbernic + the Button Map Button) is still the pad's own screen and takes the pad (the game is not paused); it opens only when no other overlay is up: over the touch-only Quick Menu or Applications the chord does nothing (one overlay at a time, below). The chord that opened the Quick Menu or Applications closes it there too. With Touch Input Off, or on a handheld without a touchscreen, the Quick Menu is not touch-only (nothing could touch it): the pad drives it as on a single screen.
- **One overlay at a time over a game** (owner decision, 2026-12-16): while one of Nano's overlays is up over a game (the Quick Menu, Applications, the button map, the app's keyboard, a pop-up), a chord that would open a different one does nothing, and its button never reaches the game (in Dual Screen over the touch-only Quick Menu or Applications the game has the controller and still gets the button). Close the overlay that is up first (B, Back, Start where it closes, or its own chord), then press the other chord. Each overlay's own chord still closes it: the Anbernic button the Quick Menu, Anbernic + Start Applications, Anbernic + the Button Map Button the map. So the Button Map and Applications never open over the Quick Menu (its Button Map row closes the Quick Menu first and opens the map over the game alone), the Quick Menu never replaces Applications or the map, and nothing opens over the keyboard. A Close Game? prompt is part of the Quick Menu: the Anbernic button still cancels it and closes the Quick Menu. A Nano pop-up still steps aside for the Quick Menu (it waits and comes back), and a new pop-up waits while Applications or the button map is up. Holding Power over a game hides whatever overlay is up and resumes the game, as before; at Nano's own home, holding Power over the button map replaces the map with the Power menu. Back held 3 s still closes everything and goes to Nano. In Nano's own menus (no game behind them) nothing changes. Before build 53 the map opened over the Quick Menu, and the second close press then landed on the Quick Menu's Close Game row, leaving the game paused.
- Anbernic + Volume Up / Down changes the screen brightness everywhere. It is not a hotkey, and the Quick Menu does not open on that release.
- Anbernic + Select turns the display shader on or off everywhere: Nano's menus, apps and games. The selected shader is kept (CRT Simple if none was ever chosen), so a shader that makes the screen unreadable can be turned off without seeing it. It replaces Power + Select, which is plain Power again.
- Anbernic + Start opens the Applications view, and closes it again. Over a game the overlay rises on it, and closing it (Anbernic + Start, Start or B) returns to the game. With another Nano overlay up over a game (the Quick Menu, the button map, the keyboard, a pop-up) it does nothing: close that one first. One hold of the Anbernic button raises the overlay once: closing it with Anbernic + Start never raises it again behind you, and pressing Start again with the button still held does nothing; let go of the Anbernic button and press the chord again to reopen it. The same goes for the button map. While the overlay is up no hotkey (L1, R1, L2, R2 and the rest) runs behind it, even with the Anbernic button still held from the chord: those presses are the menu's. Once it has closed with the Anbernic button still held, the hold is a chord again: L1, R1, L2 and R2 run their hotkeys (save, load, rewind, fast forward), and the game never gets them as plain presses.
- Anbernic + the **Button Map Button** (Hotkeys settings; by default the bottom face button, printed B on the RG Cube) shows the **button map**: how the controller in hand maps onto the console being emulated, with the hotkeys ([README, Button map](README.md#button-map)). It works over a game or app and in Nano's own menus, in every theme. Over a game the overlay rises on the map alone; the game keeps running under it with its input held back, as under the Quick Menu, and B, Back, Start, the chord again or a tap outside it closes it. With another Nano overlay up over a game (the Quick Menu, Applications, the keyboard, a pop-up) the chord does nothing: close that one first. In Nano's own menus it still opens over them. In the map the top face button (by position: X on the RG Cube) edits the game's labels (wiibmap53, [README, Button map](README.md#button-map)): A types a label, the top button resets it, Select resets them all (asks first), B leaves edit mode; Back held 3 s closes everything. The Quick Menu has a Button Map row over a game: one overlay at a time, so the row closes the Quick Menu and opens the same map over the game alone, as the chord over the game does; closing the map returns to the game. In Nano's menus Start + Select + that button, or the hotkey combo + that button, opens it too (never over a game, where Start + Select + B is a common combination). A Button Map Button that is one of the combo's own buttons makes no such chord. That raise doesn't reload Nano's lists or rebuild the XMB's graphics, which took most of a second on the RG Cube (a raise on the Quick Menu or Applications still does), so the map shows as soon as the button is let go. The XMB is prepared only if something other than the map comes to be shown. Over Android Games (the system and its games) and most apps it does nothing; over a browser, or on a browser's entry in Applications, it shows the browser controls.
- None of these is a hotkey: they work with Universal Hotkeys off, the Quick Menu does not open on that release, and the game never sees that Start, Select or Button Map Button. Start and Select can't be hotkey buttons.
- **What a hotkey uses never reaches the game** (owner, 2026-12-30: "those inputs need to be held from the game or app until release. Executing a hotkey should not push control to the game or app."; docs/linux/DECISIONS.md CU-HOTKEY-HOLD). The combo's two buttons are kept from the game while they are held. One let go without having been part of the combo reaches it then as one short tap (100 ms, long enough for a game that reads its pad 30 times a second; two quick presses stay two, the second up to 80 ms late). If both were down together the game gets nothing of them, nor of any button, stick, D-pad direction or trigger that was pressed or moved with them, until each is let go, in any order. No time limit decides any of it. A button, stick or trigger already held before the combo stays the game's until it is let go, and runs no hotkey. A menu that opens, a game that ends, a setting that changes, a controller that goes and sleep all forget a kept button; nothing is sent for it.
- **The cost, once a combo is chosen:** a game sees a combo button as a tap at its release, never as held. With L3 + R3: holding L3 to sprint, or a stick click used as a held button (M64Plus FZ's default profile has L3 = Z). With Start + Select: a game or emulator that wants one of them held (soft resets such as A + B + Start + Select, an emulator's own Select shortcuts, the Wii Remote's Home on Select + R3 in Dolphin). Another combo, Off, or Controller Bindings Off (Quick Menu, until a restart) gives them back. With the combo on L3 + R3, Start and Select are the game's as they are pressed, together too.
- The combo is made whenever both are down on one controller, in any order and however far apart. With another pad button already held it runs hotkeys, but its 3 s hold does not quit. Two controllers make no combo; the built-in controls count as one controller. With Controller Enable off, the buttons of player 1's other controller (the built-in controls beside the merged one) and of every other player pass the chord by, whether pressed before it or during it: they run no hotkey, leave the hold to quit alone and reach the game. Sticks and the D-pad cannot be kept from the game then, because Android sends them past the hotkeys.
- **A controller without L3 or R3** as player 1, with L3 + R3 chosen: Start + Select is a hotkey combo beside it for as long as that controller is connected, on all of player 1's controls. With no combo chosen it brings none.
- **Hotkey Combo** (Settings → Gamepad Settings → Hotkeys, `persist.gammaos.hotkeys.combo`): Off (the default), L3 + R3, or Start + Select. The owner, 2026-12-30: "the binding of hotkeys to controller inputs should be default off. IT must be enabled explicitly". With it off no controller button is kept from the game or delayed, and nothing pressed on the controller alone is a hotkey. (One exception, with every setting: L1 + R1 + Start + Select together open the emulator's own menu, and where Thimsy opens it, the last of the four is kept from the emulator.) The Anbernic button (the function or Home button) is no part of this setting: its hotkeys, its hold to quit and the Quick Menu work whatever is chosen here. L3 + R3 is offered only where the built-in controller has stick clicks (`"stick_clicks": false` in `device_keys.json` says it has none); elsewhere Start + Select is the only combo to choose. On the RG ARC, Z and C are L3 and R3. A combo that was chosen in the setting stays. **Whoever used Start + Select without ever opening the setting has no combo after the update** and chooses it here to have it back; Nano shows no notice about it.
- With L3 + R3, put the hotkeys on shoulder buttons: a face button is hard to reach with both thumbs on the sticks. A hotkey or the Button Map Button can still be L3 or R3: Anbernic + L3 runs it, but the combo never makes a chord with its own buttons.
- RetroArch's own menu stays on L1 + R1 + Start + Select with every Hotkey Combo. Only where L3 + R3 was picked for it in RetroArch, and Hotkey Combo is L3 + R3 with Universal Hotkeys on, does it move to holding Start, so a chord doesn't also open that menu ([RetroArch's own menu](#retroarchs-own-menu)).
- Over a FinalBurn Neo arcade game the button map's hotkeys also show **Service menu**: FinalBurn Neo's own combo for the cabinet's service menu (its Diagnostic Input core option, Hold Start by default; arcade_controls_plan.md §7.6). It is the core's, not a Thimsy hotkey. Where Nano moved RetroArch's menu to Hold Start too, the map shows both on it; pick another Diagnostic Input (Quick Menu → Core Options) to keep them apart. MAME's service and test keys are keyboard keys and are not shown.
- RetroArch has no hotkeys of its own on the controller, on Android and Linux, apart from its menu's combination ([RetroArch's own menu](#retroarchs-own-menu)). On Android, a RetroArch config whose Select hotkeys the user had changed keeps them.
- What L3 + R3 once also did in some emulators (Z and Start in M64Plus FZ, both stick clicks in PS2 and PS1 DualShock games) it does no longer: the game gets neither.
- In WatermelonDS, Azahar and SeedlessDS, L3 swaps the screens and R3 goes to the next screen profile (dslayout53-8; SeedlessDS: its own layouts, CU-ARCD-21). They work with every Hotkey Combo: with L3 + R3 a chord never reaches the emulator, and L3 or R3 alone acts as it is let go. (Until 2026-12-30 Nano took the two binds off while the combo was L3 + R3.)
- On the touchscreen, a two-finger tap opens or closes the Quick Menu, and a three-finger tap opens or closes the Applications view, in Nano's own menus (not over a game or app).

Each emulator has its own hotkeys, or none. A per-emulator **profile** turns the six actions into whatever that emulator understands. Adding an emulator means adding a profile file, with no code change.

### RetroArch's own menu

It opens and closes with a combination of RetroArch's own (`input_menu_toggle_gamepad_combo`), which RetroArch reads on every player's port. Thimsy only leaves the buttons to it.

- **L1 + R1 + Start + Select** (3; owner, 2026-12-27), on Linux and Android. New installs have it. An existing config gets it once, while RetroArch isn't running. After that the setting is the user's, in RetroArch under Settings → Input → Hotkeys → Menu Toggle (Controller Combo), None and L3 + R3 included.
- **Linux, existing config:** changed from None (0, RetroArch's own default), L3 + R3 (2) or the Hold Start (7) Nano itself had put there (the `onceIfDefault` rule in RetroArch's profile).
- **Android, existing config:** RetroArch's own Select hotkeys (Select + L2, R2, R1, L1, the face buttons, R3 and the right stick) go in the same step, because RetroArch stops reading the pad a moment after its hotkey button goes down and the menu would not open. Thimsy's Start + Select + R1, L1, R2 and L2 do fast forward, rewind, save and load. It is all or nothing: if the user had changed the combination, the hotkey button or any of those hotkeys, or a core's or game's override has a hotkey of its own, the config stays as it is. Two of those hotkeys are set to a button no controller has (1000) instead of none, so that a controller's own RetroArch profile does not bring a menu or fast forward button back. The line `thimsy_menu_combo_set = "true"` in `retroarch.cfg` says the step was done (docs/linux/DECISIONS.md CU-ARCD-RA-MENU-3).
- **L3 + R3 while Hotkey Combo is L3 + R3** and Universal Hotkeys is on: Nano moves it to holding Start (2 → 7, in the default config and in the one Nano's launches pass) and puts 2 back when the combo changes or Universal Hotkeys goes off. It marks its own 7 in `persist.gammaos.hotkeys.ra_combo_moved`, so a 7 or anything else the user picked is never changed. It looks when the home starts, and when one of the two settings is changed while RetroArch isn't running. The once-only step above runs before it. While RetroArch's folder is on a card that is out, the mark is kept until the card is back. The button map shows whichever combo is set.
- **In the menu, on Linux,** the right button (printed A on the RG ARC-D) confirms and the bottom one goes back: `menu_swap_ok_cancel_buttons = "false"`, written once, as the combination. Android's setting is left as it is.

## Players: Thimsy's hotkeys are player 1's; emulator binds are unchanged

**Implemented on padmerge56 (PR #145, 2026-12-20), not shipped yet:**
phases 1-9 and 11 of `player_slots_plan.md` are in the branch (planner and
PadSlots core, EventHub slot numbering, gammapad's slot devices, gate,
merger, force feedback, identify/Vibrate and slots file, player-1
menu/hotkey filters, the External Controllers screen, Nano's
readers/runners/settings, provisioning including the RetroArch multitap
table, docs and release notes), host-tested; the patch applies cleanly
to BASE (`git apply --cached`). Dolphin is config-only by the
owner's decision (no Dolphin patch; build 3 stands, and Wii Remotes 2-4
stay connected while their player is absent - `player_slots_plan.md`
section 15.3). YabaSanshiro 2 patch 0012 is in its series as build 8, but
that build is not yet built, signed or mirrored, so the image still pins
thimsy7 until the owner mirrors build 8. No AOSP build or device pass has
verified this yet (phase 12, needs hardware).


With **Controller Enable** on (the default where it was never set; a stored
Off is kept), gammapad gives every controller a player number: the built-in
controls are always player 1, the first external controller joins them as
player 1 while **Merge Controllers** is on (the default), and later
controllers are players 2, 3, ... up to 16. Apps see one device per player,
"Thimsy Player N". **Quick Menu → Controller → External Controllers** shows
which controller is which player: player 1 can give a controller another
number there, press **Vibrate** (Y) on its row to buzz just that controller,
and a button pressed on any controller lights its own row (the fallback for
a controller with no motor). Only player 1 drives that screen.

- **Thimsy's own hotkeys and menus belong to player 1.** The chords above,
  the Quick Menu, Nano's and Android's menus: player 1 only. A player 2
  pressing Start + Select + R1 just sends those buttons to the game.
- **The player setup leaves each emulator's own hotkey binds and menu
  buttons exactly as shipped.** Nothing in it writes or moves them.
  (RetroArch's own Select hotkeys went on 2026-12-27, for its menu's
  sake: [RetroArch's own menu](#retroarchs-own-menu).) Who reaches
  them follows from the players: a bind an emulator reads only on player
  1's port (a hotkey the user sets in RetroArch) is player 1's; a bind it
  reads from every controller (RetroArch's menu combo, Joey64's hotkey
  button, Flycast's Select menu) still answers every player, as it answered
  every controller before; a menu on **Back or Guide** (Joey64's pause menu,
  Dolphin's, hakuX's, YabaSanshiro 2's) opens only for player 1, because
  Back and Guide are system keys players 2 and up never send.
- **How many players an app gets** is `mods/gammapad/players.txt`
  (`/system/etc/gammapad/players.txt`): RetroArch 8, Dolphin, Flycast,
  M64Plus FZ, Joey64 and hakuX 4, YabaSanshiro 2 2, ARMSX2 8 (with Multitap
  off, controllers 3-8 join player 1, as ARMSX2 itself does), and
  single-player apps (PPSSPP, Azahar, WatermelonDS, SeedlessDS, ScummVM,
  Vita3K and the rest) player 1 only. To play together on one character,
  set both controllers to Player 1 in External Controllers.
  On Linux RetroArch has 16 (`docs/linux/controls.md` 4.13).
- **ABXY Swap applies to player 1 only.** Players 2 and up are always by
  position.
- **Controller Enable off:** no players and no Merge; controllers reach
  apps as they are, and every controller moves in Nano's menus. The hotkeys,
  the Quick Menu chord, the function button and the Back hold are player 1's
  only: the handheld's own controls and, with Merge Controllers on, the first
  external controller. Another player's buttons go to the game and neither
  start nor end a hold or chord of player 1's; their Back is a plain Back,
  sent as it is let go. Where the handheld's own pad can't be told from an
  external one, every controller keeps the hotkeys. Turn it on in Settings →
  Gamepad Settings.

The design is `player_slots_plan.md`; the per-emulator player bindings are
one-time provisioning rules (below), written once and never per launch or
per connection.

## How it works

```
 pad --> PhoneWindowManager.interceptKeyBeforeQueueing
            |  chord detector (Anbernic held + button)
            v
         ThimsyHotkeyController (system_server)
            |  foreground package --> profile --> driver
            +--> inject a keyboard key (InputManager)
            +--> RetroArch network command (UDP 127.0.0.1:55355)
            +--> intent
            +--> the system exit (long-press-Back path) / force-stop

 Nano (startup and every return to the front)
            +--> profile "provision" rules: bind the keys in each emulator's settings files
```

### Chord detector (PhoneWindowManager)

It runs while a game is in front (`app_launched`, overlay down, screen on):

1. **Anbernic down:** swallowed and armed. Nothing opens yet.
2. **A gamepad button or D-pad press while armed:**
   - it is a chord: the button's hotkey waits for its key-up and runs then, once, even if the Anbernic button is released first (`mNanoFnWaits`; the waiting rule itself is `ThimsyDeviceKeys.Waits`, as Nano's `hkcombo::Waits`);
   - the button's press, repeats and key-up are swallowed;
   - a wait is forgotten, and its key-up still swallowed, when Nano's menu had the keys in between, the app is no longer in front or Universal Hotkeys was turned off (`ThimsyDeviceKeys.waitMayRun`).

   Buttons with no hotkey are swallowed too, so the game never sees half a chord. With Universal Hotkeys off there are no hotkeys: any button but Start, Select, the Button Map Button and the Switch Screen Button goes to the game, and the Anbernic button's release still opens nothing.

   A Volume key while armed is not swallowed: it changes the brightness (the volume key handler reads the Anbernic button's physical state), and the Quick Menu does not open on release.

   Select or Start pressed while the Anbernic button is physically held comes before the hotkeys; each acts at its own key-up: Select flips `persist.gammaos.shader.enable`, and Start sets `sys.gammaos.nano.qs_summon=2` with `show_overlay=1`, so Nano rises on the Applications view. The button's repeats and key-up are swallowed. Select works even with the Anbernic button given back to apps (Toolbox); Start needs it to be Nano's.

   The chords that raise Nano (Start, the Button Map Button) and the Switch Screen chord act at most once per hold of the Anbernic button (`ThimsyDeviceKeys.functionHoldOwnedByNano` and `pressChordSummons`). A summon makes the hold Nano's; so does an Anbernic press that went down under Nano's menu (`drop_input` or a touch-only menu) or with no app in front. The hold is the app's again only after the button's key-up, or a fresh press over the app. In a hold Nano owns, while `drop_input` is 1, or for a key whose event time is at or before `sys.gammaos.nano.drop_fence_ns`, the chord does nothing, but its key and key-up are still swallowed, so the game never sees half a chord. This closes a race seen on build 52 (anbernic-start): Nano answers the closing Anbernic + Start from its own evdev read, clears `show_overlay` and resumes the game, and the same Start press reaching this detector a moment later found the overlay down and raised Applications again, freezing the game behind it. A raise also ends the armed chord: the Anbernic key-up is swallowed wherever it comes (the release opens no Quick Menu), and an L1/R1/L2/R2 press with the button still held runs no hotkey behind the menu. A hotkey press while armed also checks that the game is still in front (`ThimsyDeviceKeys.armedPress`); otherwise the stale chord is dropped and the key goes on as usual.

   The Button Map Button pressed while the Anbernic button is physically held comes before the hotkeys too: at its key-up it sets `sys.gammaos.nano.qs_summon=3` with `show_overlay=1`, and writes the pressing device to `sys.gammaos.nano.bmap_dev` (`vendor:product:descriptor:name`), so Nano rises on the button map for that pad. The button is matched by position for the device that sent it (`ThimsyDeviceKeys.buttonMapKeycode`): the bottom button is `BUTTON_A` from the built-in pad and from other pads, and through gammapad's virtual pad it is what ABXY Swap and `remap_btn` make of it. Its repeats and key-up are swallowed, the hold to quit is cancelled, and the Anbernic button's release opens nothing. Like Start it needs the Anbernic button to be Nano's, and it works with Universal Hotkeys off. By position means the same button on every pad, whatever its driver sends (OA-76 Q10): an Xbox pad's X (xpad sends it as 307, the code `gamepad.rst` gives the top button) is the left button, a DualSense's Square is too, and a hotkey set to Y is the top button on both. Nano's own menus read every pad that way through `nano/NanoPadStandard.h`'s code families, and so does thimsy-padd on Linux (docs/linux/controls.md 5.1); through gammapad's virtual pad a DualSense still arrives crossed until gammapad translates each pad (TODO.md, the AOSP job).

   The Switch Screen Button (`persist.gammaos.hotkeys.screen`, `FACE_NORTH`, the top button) pressed while the Anbernic button is physically held, in Dual Screen mode, writes the uptime to `sys.gammaos.nano.screen_swap` at its key-up. The controller stays on the main screen and never has focus on the second screen (there is no Controller Focus any more), so the chord is kept for Swap Screens: for now the main screen, which has the controller, glows at its edges, and Nano's menus show "Swap Screens comes later". The screens are swapped from the menu (External Display > Main Screen). With the built-in screen as main screen the chord works the same way. Who has the controller is one framework decision, the input mode (`GammaosInputMode`: `REGULAR`, or `DUAL_SCREEN` while Dual Screen's second screen is on, which WindowManager decides and pushes to InputDispatcher). In `DUAL_SCREEN` the main screen's game owns the controller: every key and stick goes to the main screen whatever screen was touched last, and no touch, app or window on the other screen asks for it. The chord never moves the controller; a swap of the main screen (Main Screen now, Swap Screens later) changes the owner with the main screen, and a button held through it is let go in the app it went down in. It is matched by position like the Button Map Button, swallowed the same way, needs the Anbernic button to be Nano's, and works with Universal Hotkeys off. In Nano's own menus Nano reads the chord itself; in Nano's Quick Resume players it does nothing.

   The Disc Swap Button (`persist.gammaos.hotkeys.disc`, `FACE_WEST`, the left button) is matched by position like the Button Map Button, so ABXY Swap doesn't move it. Unlike the Button Map and Switch Screen chords it is a hotkey: it runs the app's `disc_next` action through ThimsyHotkeyController, with the combo too, and does nothing with Universal Hotkeys off. Anbernic + top stays Switch Screen in Dual Screen mode, and Anbernic + bottom the button map.

   Back pressed while armed is a chord too: the Anbernic button's release opens no Quick Menu, and with Universal Hotkeys on the app gets no Back. With them off the app gets its Back when Back is let go, as usual ([Back acts when it is let go](#back-acts-when-it-is-let-go)).
3. **Anbernic up:**
   - after a chord: nothing more;
   - alone, within 3 s: the overlay rises on the Quick Menu.
4. **Hold to quit:** the Anbernic button held on its own for 3 s runs quit, and its release opens nothing. Any other key pressed during the hold cancels it; one already held when the button went down does not. With Universal Hotkeys off there is no hold to quit, and a release within 10 s opens the Quick Menu as before. Where the button is Android's `HOME` key the hold goes Home instead, with hotkeys on or off, and a release opens the Quick Menu only within 3 s ([The function button is `HOME`](#the-function-button-is-home)). The 10 s emergency recovery hold (BACK, `BUTTON_MODE`, or the function button on a device with no Back) is unchanged, and checks the key is still down when it fires. It also works while Nano's overlay holds input back (`sys.gammaos.nano.drop_input`, which a crash can leave set): `BUTTON_MODE`, F10 and `HOME` get through to it then, as Back does, so it works where the recovery key is the function button. They get through only for the hold: while Nano holds input they don't reach the app, raise the Quick Menu or go Home. Injected keys (a hotkey's own, `input keyevent`) neither start nor cancel it. The D-pad reaches Android as a hat axis, so over an Android app it doesn't cancel a hold.
5. **The hotkey combo** (only where one is chosen): the second of the two pressed while the other is held, from the same controller, makes the chord. Neither key reaches the app: each is swallowed at its press. Let go without the other having been down, it is given to the app as a tap (`COMBO_TAP`, `nanoTap`: a press, and its release 100 ms later). No time window applies. With another pad button down on that controller the chord is made too, but its 3 s hold does not start. The same chord keeps the sticks, the D-pad's hat and the triggers from the app in gammapad (`TriggerGate.h`, `NanoChordAxes.h`). Their down state is tracked from the key events, and a chord whose key-ups went missing (the overlay holds them back) is dropped at the next key. The decision is `ThimsyDeviceKeys.comboStep`, held to the same cases as Nano's (`NanoHotkeyCombo.h`).
   - A hotkey button pressed while both are held is swallowed like an Anbernic chord and runs its hotkey when it is let go. Any other pad button pressed during the chord is swallowed too, up to its release. A button that was down before the chord stays the app's. A game's own combination that starts with the combo runs the hotkey instead; another combo, or Off, avoids that.
   - With L1, R1, Start and Select all down on one controller, in whatever order, the emulator's menu is meant. Whatever another button still waited for is forgotten, the Quit Game Button's 1 s included, and until Start and Select are let go no hotkey runs (`ComboState.noop`). If the profile of the app in front has a `menu` action (`ThimsyHotkeyController.hasMenu`), the press that completes the four is swallowed (`lastOfFour`), the others are let go in the app with real key-ups (`nanoLetGo`), and the action runs once, as the first of L1 and R1 is let go; with an `own_button` in the profile only if that button is the swallowed one. If it has none (RetroArch, which opens its own, and L + R + Start + Select, which resets DS games in an app with no profile), the app gets all four: those that were kept back are given to it by the press that completes them (`InputManagerService.giveBackKey`; Start and Select first), if they are still held, and that press then passes itself.
   - Where the Hotkey Combo is L3 + R3 or Off, a second chord (`mNanoMenuCombo`) does only this on Start + Select: no hotkeys, no hold to quit, and Start and Select reach the app as they are pressed.
   - A controller of player 1's without L3 or R3 (`sys.gammaos.gamepad.no_sticks` from gammapad; the input device's own keys with Controller Enable off) makes that second chord a full one, beside L3 + R3.
   - With Controller Enable off other players' keys never come here (`nanoPlayerOneKey`; who player 1 is then: `ThimsyDeviceKeys.playerOneDevices`). Player 1's built-in controls and merged controller are two pads to the game, so a key of another controller than the one the combo is held on, or whose hotkey button is still down after it, is not looked at (`nanoPassesCombo`, `ThimsyDeviceKeys.otherController`). A keyboard, a node with keys alone and the further nodes of the same controller are. A combo none of whose buttons is held any more on its controller (it disconnected) keeps nobody out. A button already held on another controller does not keep the combo from arming (`nanoOtherPadButtonHeld`).
   - Held for 3 s with nothing else pressed, it runs quit. Any other key, or one of its buttons pressed again, cancels the hold until both are let go.
   - It never opens the Quick Menu over a game.
   - The setting is read at each of its keys. A chord made with a combo that has since changed is dropped.
   - *Hotkey Combo* Off is `persist.gammaos.hotkeys.combo` = `NONE`, or nothing stored, which is the default. Nano writes nothing there at start. Before build 43 this was *Start + Select Hotkeys* (`persist.gammaos.hotkeys.startselect`): while the new property is unset, its On, where it was ever stored, still means Start + Select; its Off is no combo, as unset is.
6. **Quit button:** if *Quit Game Button* is set, that button must stay down for 1 s (*Hold to Quit*). Releasing it earlier cancels. With *Hold to Quit* off it quits as the button is let go. The 3 s holds of the Anbernic button and the combo do not depend on *Hold to Quit*.
7. **Order of presses:** only Anbernic first, then the button, is a chord. A button already held when Anbernic goes down passes through untouched. That holds for the analog triggers too (owner decision 2026-12-16): a trigger already held (pulled past 50% and not yet let back below 37.5%) when the Anbernic button or the combo goes down stays held for the game, its moves keep reaching the game, and it runs no hotkey. Once it falls below 37.5% the chord has it: a pull during the chord runs the L2/R2 hotkey and the game reads 0, and a trigger still pulled when the chord ends reaches the game only after it has been let go (gammapad `TriggerGate.h`). A trigger resting short of 50% (a part throttle) when the chord starts is not held: the game reads 0 until the chord ends. A tap of the Anbernic button with a trigger held still opens the Quick Menu (the held trigger is not a chord press).
8. **A lost key-up:** if the Anbernic button's key-up goes missing, a later chord checks that it is physically down before acting. The hotkey combo reads both buttons' physical state.
9. **A key-up left over:** when the app stops while the Anbernic button or Back is held (a hold to quit, the 10 s recovery), the chords are forgotten, and that button's key-up, if it still comes, is dropped.

Nano's own menus follow the same rule. The Quick Menu toggles on release, and a button pressed while the Anbernic button is held cancels it and is ignored. Back pressed while the Anbernic button is held is a chord too: neither the Quick Menu nor Back acts. Start and Select act when they are released, so pressing both together toggles the Quick Menu once both are up. The hotkey combo's buttons do the same when the combo is another pair (with L3 + R3, ES-DE's random game on L3 or R3 comes on the release). A key pressed while one of them is held cancels its action. Anbernic + Volume is brightness, and cancels the Quick Menu like any other chord. Anbernic + Select (shader) and Anbernic + Start (Applications) act as Select or Start is let go and are not a Start + Select chord; Select's search and Start's own action don't run. Applications closes back to where it was opened from, and Start on its own closes it too. Anbernic + the Button Map Button opens the button map (or closes it) as that button is let go; so does Start + Select (or the hotkey combo) + that button, which marks that chord used so its release opens nothing. While the map is up it takes every key but Power, Volume and the mouse's left and middle buttons (a click acts as a tap; the wheel scrolls the map), and a key that closed it has its release dropped. Where the Anbernic button is Android's `HOME` key, holding it on its own for 3 s goes Home there too, and only a shorter press toggles the Quick Menu.

### ThimsyHotkeyController (system_server)

`frameworks/base/services/core/java/com/android/server/policy/ThimsyHotkeyController.java`. It:

- finds the foreground package and its profile, falling back to the `"*"` profile;
- runs the action's driver;
- re-reads profiles when a file in either folder changes;
- keeps the toggle state for the app in front.

**Held keys never get stuck.** A `key_hold` key is released when:
- it is toggled off;
- another hold starts;
- the Quick Menu opens;
- quit runs;
- another app comes to the front;
- the game exits;
- the screen goes off.

**A tap is held for 100 ms.** The emulator acts on the key's press, which is sent the moment the chord is made. The release follows 100 ms later, not at once: an emulator that reads its keys once a frame misses a press whose down and up arrive in the same read (RetroArch 1.22.2's `android_input_poll` applies its whole input queue, setting and clearing the key, before the frame's hotkey check). 100 ms is a few frames even at 20 fps, and well short of Android's key repeat. Tapping the same key again within that time releases it first. Quit and a hotkey in another app release a tap at once; otherwise the release always comes after the 100 ms, even with the Quick Menu up (the game then gets it as a cancelled release, as Nano's overlay holds keys back). RetroArch keeps the `key` driver rather than `retroarch_cmd`: network commands need `network_cmd_enable`, which listens on UDP 55355 on every interface.

There are no on-screen messages from the hotkeys. This build skips SystemUI, so system toasts can't show over a game. The emulators show their own messages: RetroArch, PPSSPP and Flycast report saves and loads.

### Drivers

| Driver | What it does |
|---|---|
| `key` | Taps a keyboard key (virtual keyboard, `SOURCE_KEYBOARD`): down at once, up 100 ms later (`TAP_HOLD_MS`). `"mods": ["CTRL", "SHIFT", "ALT"]` puts the modifiers on the event, and also presses and releases the modifier keys around it. The virtual keyboard reports F1–F12 in `InputDevice.hasKeys`, for emulators that only map keys a device says it has. `"repeat": N` sends the key-down with repeat count N, as if the key had already been held that long (the modifier keys and the key-up keep 0). M64Plus FZ's load uses it: that app acts on its "hold for functions" commands only from a repeat count of 10, so one down with 10 loads at once, and only once |
| `key_toggle` | Taps a key the emulator treats as a toggle, as `key` does |
| `key_hold` | Key down when toggled on, key up when toggled off |
| `key_sequence` | Taps each of `"keys"` in turn, as `key` taps one, `"gap_ms"` apart (default 150, from one press to the next). `"mods"` applies to every key. A press while a sequence runs waits for it to end, one gap after its last key. A key name that isn't known sends nothing at all. A sequence is never cut in half: the Quick Menu, quit or sleep holds back the keys still to come, and they go once the app is back in front (looked at every 250 ms, then 500 ms for the app to thaw); a press of the same action in the meantime sends them at once instead of a second sequence. Another app or another launch (`sys.gammaos.nano.launch_time`) drops them. RetroArch's next disc uses it |
| `retroarch_cmd` | Sends `"command"` (e.g. `SAVE_STATE`) as a UDP datagram to `"port"` (default 55355). RetroArch needs `network_cmd_enable = "true"` |
| `intent` | `"action"`, `"package"`, `"class"`, `"extras"`. A broadcast unless `"broadcast": false`, which starts an activity instead |
| `exit` | The system exit used by a long press of Back. RetroArch gets Esc and saves before closing; standalone apps are stopped (unless *Keep Running in Background* is set) and Nano returns |
| `force_stop` | Stops the app and returns to Nano |
| `none` | Not available; logged |

Any action can add `"then": "<driver>"` with `"timeout_ms"`. If the app is still in front after the timeout, in the same launch (`sys.gammaos.nano.launch_time`), that driver runs; a game started in it from Nano since is left alone. Graceful quits use it: the emulator's own quit key, then `exit`.

### Profiles

Profiles are JSON files, one per emulator:

- **Built-in:** `/system/etc/gammaos/hotkeys/<id>.json`, from `mods/hotkeys/` (installed by `mods/55-hotkeys.sh`).
- **User or override:** `/data/system/gammaos/hotkeys/<id>.json`. A file with the same `id` replaces the built-in one; a new id adds an emulator.
- **Fallback:** the profile with `"packages": ["*"]` (`fallback.json`) covers every other app. It supports quit only.

```json
{
  "id": "ppsspp",
  "name": "PPSSPP",
  "packages": ["org.ppsspp.ppsspp", "org.ppsspp.ppssppgold"],
  "note": "Shown in Settings > Hotkeys > Emulator Support.",
  "actions": {
    "save_state":   {"driver": "key", "key": "F2"},
    "load_state":   {"driver": "key", "key": "F4"},
    "fast_forward": {"driver": "key_hold", "key": "F6"},
    "rewind":       {"driver": "key", "key": "F7"},
    "quit":         {"driver": "exit"},
    "disc_next":    {"driver": "none"}
  },
  "provision": [
    {"file": "${sdcard}/PSP/SYSTEM/controls.ini", "format": "ini", "section": "ControlMapping",
     "mode": "append", "separator": ",",
     "values": {"Save State": "1-132,0-132", "Load State": "1-134,0-134"}}
  ]
}
```

- **Key names:** Android `KeyEvent` names without `KEYCODE_` (`F2`, `SPACE`, `R`).
- **Shared keys:** the profiles use F2 save, F4 load, F6 fast forward, F7 rewind and F8 quit, except RetroArch, which keeps its own defaults. RetroArch's disc keys are Page Up (open and close the disc tray) and Page Down (next disc) ([Disc swap](#disc-swap)).
- **Actions:** `save_state`, `load_state`, `fast_forward`, `rewind`, `quit` and `disc_next`. Every shipped profile names all six; an action a profile leaves out counts as Not available.
- **`menu`** (an action too): the key that opens the emulator's own menu, sent for L1 + R1 + Start + Select. Every shipped profile but the fallback has exactly one of `menu`, `menu_elsewhere` (the emulator opens it itself; says how) and `no_menu` (says why); `test_data_lint` checks it. `"own_button": "BUTTON_SELECT"` in it names the one of Start and Select that opens and closes the menu in the emulator by itself (Flycast): the key is sent only when that button was the last of the four, the one the emulator did not get.
- **`pause`** (optional): how Nano pauses this emulator under its overlay, `{"driver": ..., "fallback": ...}` ([below](#the-game-pauses-under-the-overlay)). Without it: `appctl`, then `none`.

### The game pauses under the overlay

The game pauses while an overlay the user summons is over it: the Quick Menu, Applications, the button map (the controller view) or the power-hold menu. It resumes when the overlay closes (OA-69 Q4, OA-71; nano-144). The keyboard, a pop-up, a toast and the PSP clock shown by itself never pause it: the app must run under them. One raise is one pause: the map opened from the Quick Menu, or summoned while it is up, keeps it, and the game resumes once, when the overlay goes. **Close Game / Close App** does not resume it first: it is closed paused. Kill All, a launch over the game and a power-off do not resume it either: it is only let run for what comes next (its exit key, or Kill All's force-stop). The setting is `persist.gammaos.nano.overlay.pause` (default on; the same key on Linux). The PSP clock's *Freeze App Under Clock* holds the game too, through its own lifecycle. The Quick Menu, Applications or the map opened with the Anbernic button on the clock's layer while it retracts holds the game as well, so the clock's close leaves the game paused under it.

Nano decides when (`nano/NanoOverlayPause.h`, shared with Linux); the firmware's `nanoplat::GamePause` (`nano/platform/firmware/GamePause.cpp`) runs the profile's driver on its own thread, so the summon is not slowed. Since W35-1 (`docs/linux/DECISIONS.md`) nano-144's freeze is that driver, `appctl`:

| Driver | What it does | A game the player paused |
|---|---|---|
| `appctl` (default) | system_server's `thimsy_app_control` freezes the app as Android's cached-app freezer does: binder first, so calls into it fail fast, then the cgroup v2 freezer. Its playing audio players are paused just before and started again after the thaw. A native session, which has no package, is frozen by its cgroup (else SIGSTOP), recorded first in `/data/local/tmp/.nano_overlay_frozen`. Before an action the app must run for (its Esc save before a launch over it, a quit or any power-off, a Quick Resume save, an orientation or screen move, Kill All's force-stop) Nano thaws it and waits up to 1.5 s for the answer, as nano-144 does | Kept (nothing takes its focus) |
| `lifecycle` | Starts ShaderControl's transparent `NanoPauseActivity` in front of the game: the game gets `onPause` and loses focus, and pauses itself, audio included, while its process stays responsive. Undone by starting it again with `--ez finish true`. Its own watchdog finishes it 60 s after the last start, so Nano starts it again every 30 s while it holds. The PSP clock always pauses this way (a profile's `appctl` becomes `lifecycle` for the clock), and stands aside while the menu has the game frozen | Kept by most emulators (their pause screen survives `onResume`; a device check per emulator). Not by RetroArch: regaining focus clears its pause (`android_input.c` `APP_CMD_GAINED_FOCUS`) |
| `retroarch_cmd` | `GET_STATUS` on RetroArch's command port (UDP 127.0.0.1:55355), then `PAUSE_TOGGLE` only if it answers `PLAYING`; at the close, `PAUSE_TOGGLE` back only if Nano sent it and RetroArch is still `PAUSED`. RetroArch keeps its focus | Kept |
| `sigstop` | `SIGSTOP` of the package's processes, recorded first in `/data/local/tmp/.nano_overlay_frozen` so a dying overlay continues them. Opt-in only: a binder call into a stopped app waits, which left RetroArch deadlocked before. Continued, too, before an action the app must run for. The PSP clock uses `lifecycle` in its place | Kept (nothing runs) |
| `none` | Nothing: the game runs under the overlay, as before | — |

`fallback` is used when the driver cannot take hold: thimsy_app_control refuses, RetroArch's port does not answer, the pause activity does not start, or the package has no process. It is not used when thimsy_app_control says the app has ended or was let run meanwhile. A suspend that gets no answer in time counts as held, so its resume still goes out. A resume that gets none is sent again every second until system_server answers (for at most two minutes), so the game does not stay frozen with the menu gone; the next raise over it freezes it again. The built-in profiles (`retroarch.json`, `fallback.json`) name `appctl` then `none`, as does a profile without a `pause` object. Thimsy does not turn on RetroArch's `network_cmd_enable` (it listens on every interface, see [ThimsyHotkeyController](#thimsyhotkeycontroller-system_server)), so `retroarch_cmd` would fall back until it is turned on behind a loopback-only guard.

- **Close Game / Close App** (the Quick Menu's first row): No / Yes first, opening on No; then the app is terminated at once through thimsy_app_control while still frozen, with no Esc save and no Keep Running exemption, and force-stopped only when the service gives no answer. Linux does the same (`docs/linux/DECISIONS.md` OA-80, the owner: "Close at once"): No / Yes first, then the stage's `close now` kills the game's cgroup at once, with no `QUIT`, Esc or SIGTERM, so it does not save.
- **The other exits** (`nano/NanoOverlayPause.h` `abandonUndo`): with `appctl`, the app is thawed before its exit key (Esc through `overlay_esc`), or after a force-stop once it has gone. Kill All thaws it first (`letRun`, as nano-144 does), then force-stops it, with no Esc and no save. With `lifecycle`, before the exit key the pause activity is finished and Nano waits, up to 1.5 s, for the game to be in front again, since a key reaches only the focused window; without an exit key (force-stop, Kill All) the activity is finished after the game has gone. `retroarch_cmd` sends nothing: RetroArch quits while paused. `sigstop` continues the game before its exit key, or after the force-stop.
- **An app kept running** (Keep Running in Background, or one with a foreground service) when another is launched from the overlay is resumed, not abandoned (`GamePause::resumeKept`, `abandonUndo`'s kept-running rule): `appctl` thaws it, `retroarch_cmd` sends its `PAUSE_TOGGLE` back, so RetroArch is never left paused by Nano in the background, and with `lifecycle` the pause activity is finished and Nano waits for the app to be in front before the next one starts.
- **A microSD move that closes RetroArch** while it is paused under the overlay lets RetroArch's Esc through first, so it saves and quits rather than being force-stopped. With `appctl`, RetroArch is thawed before its Esc (the W28 rule kept in `docs/linux/DECISIONS.md` W35-1).
- **Kill Background Apps** keeps the app in front, as nano-144 does. While the pause activity is in front (`lifecycle`), it keeps the app the overlay is over.
- **Recovery:** an `appctl` freeze is resumed by system_server when the overlay that asked for it dies (its death token), and a frozen native session is thawed by the next overlay's start-up pass or the overlay's SIGTERM handler (the frozen marker). What `lifecycle`, `retroarch_cmd` and `sigstop` hold is recorded in `/data/local/tmp/.nano_overlay_paused` before Nano acts; a respawned overlay undoes it (finishes the pause activity if it is still there, toggles RetroArch back if it is still paused). A stopped overlay that leaves the activity is covered by its 60 s watchdog.

### Provisioning

Nano applies every profile's `provision` rules on a background thread when it starts and each time it comes back to the front, one run at a time. It skips emulators with a running process, which may write their settings back when they exit (so an emulator kept running in the background is bound once it has been closed), and leaves a file the emulator changed while Nano was editing it for the next run. Every launch starts from Nano, so the bindings are in place before the emulator reads them, and they come back if an emulator rewrites its file. Right before Nano starts an app it also runs that app's own rules on the app's private files (`/data/data/<package>`: WatermelonDS, SeedlessDS, ARMSX2, M64Plus FZ, hakuX, and the shader settings of YabaSanshiro 2 and Joey64; shared storage and the card are left to the background run so a slow card never holds up a launch), so a first game right after an install or a Clear Data already has its hotkeys. It runs only when the app has no process and is not kept in the background (a kept app may still be running); if a background run holds the lock it waits up to a second for it, else leaves the app to it. A launch also marks the app for 10 seconds, so a background run that began just before does not edit its files while it starts. With Universal Hotkeys off, only the rules marked `"always": true` are provisioned: settings that are not hotkeys, such as PPSSPP's External Display = Mirror for Dual Screen.

**Rules:**
- A file that exists is edited. A rule with `"template"` creates a missing file from it when its folder exists: the file as the app itself would write it (its defaults), then the rule's values on top. Apps that make their key file late or only when you change the controls use one (WatermelonDS, SeedlessDS, ARMSX2, M64Plus FZ), so their hotkeys work from the first game.
- `"mkdir": true` (with a `"template"`): the file's own folder is made too, when the folder above it exists, the way the app would make it: that folder's owner, group, mode and SELinux label. `"mkdir": 2` (or 3) makes up to that many folders, from the top down (M64Plus FZ's `files/Profiles` after a Clear Data, when `files` is missing too). Only inside the app's own folder, which must be there (the app is installed): Nano never makes `/data/data/<package>` itself or a folder above it, whatever the number says; never on shared storage. (Every file Nano makes from a template or rewrites takes its folder's SELinux label, where the folder has one and allows it; review54.) A folder that can't be given all of these is removed again, and the rule waits.
- `"requires": {"file": <path>, "line": <text>}`: the rule only applies once that file has a line that is `<text>`. M64Plus FZ's profile choice uses it, so it never names a profile that isn't there (a missing one would leave a game with no controller). `{"file": <path>, "contains": <text>}`: once a line of that file has `<text>` in it (WatermelonDS's controls wait for the update mark in its preferences, below).
- `"onceFile": true` (with a `"template"`): the file is made from the template once, recorded as `@file` under `<file>#once`, also when the file was there already (it is kept), so a file the user deletes stays deleted. RetroArch's global shader presets (`RetroArch/config/global.slangp`, `.glslp`) use it: RetroArch removes a global preset by deleting its file.
- `"unique": [<prefix>, ...]` (`xml_prefs`): a value is left out when another setting whose name starts with one of the prefixes already has it. SeedlessDS uses `["s_", "k_"]`: a key you put on another shortcut or a DS button stays yours (SeedlessDS gives a key to the first shortcut that names it).
- Limit: Dolphin, Flycast and PPSSPP keep their key files on shared storage, in folders Android and the app make at the app's first start, which Nano does not make for them. Right after an install or a Clear Data their first session may have no hotkeys; from the next launch on they do (Dolphin's and Flycast's files are made from their templates once the folder is there; PPSSPP's `controls.ini` once PPSSPP has written it).
- `${sdcard}` is `/storage/emulated/0`, which keeps file ownership right on shared storage. `${flycast}` is Flycast's home folder (its `emu.cfg` lives there; on the card after a move). `${ra_autoconfig}` is RetroArch's autoconfig folder in its app data, `/data/data/com.retroarch.aarch64/autoconfig` only (never written as `/data/user/0/...`: on Android that is a symlink to `/data/data`, and Nano opens every step of a path without following links, so a rule through it could never write). NanoRaConfig points `joypad_autoconfig_dir` at the same folder, moved config or not, so no card copy is written (padmerge56 review). `${flycast}` expands to Flycast's default home and the moved-files relocation then rewrites it to the card home. An unknown `${...}` variable makes the rule wait; Nano never writes a literal `${...}` path, and a rule it does not understand (unknown mode/format, malformed values/defaults/players/slots) is refused whole - no folder, template or record.
- Every injected key comes from Android's virtual keyboard (device id -1; `InputDispatcher` sets it whatever id the key was sent with). An app that lets only assigned controllers play must have it assigned: M64Plus FZ's `playerMap` names it (descriptor `a718a782d34bc767f4689c232d64d527998ea7fd`) for player 1 beside "Thimsy Player 1". `${azahar}` is Azahar's user folder (its `CITRA_DIRECTORY` preference, a folder picked through Android); with none set the rule waits. An edited file keeps its owner and mode; a file made from a template takes its folder's owner, mode 0660.
- A value can be a string or a number. Files are replaced through a temporary file that is synced first.
- After **Move Emulator Files to microSD** a rule's file is looked for where the emulator now keeps it: PPSSPP's `PSP` folder on its memory stick, Flycast's files in its new home, and a folder replaced by a link to the card (Dolphin's) at the link's target in `emulator_config` (a link anywhere else is left alone). A rule for RetroArch's default `retroarch.cfg` is applied to the config Nano starts RetroArch with too, the card's after a move.

**Modes, for each value:**

| Mode | Behaviour |
|---|---|
| `add` (default) | Sets a missing or empty setting |
| `append` | Like `add`, and also adds the value to a setting bound to something else, joined with `"separator"`. Use it where the emulator takes several bindings for one action |
| `ifUnset` | Only sets a missing setting. The DS emulators' display defaults use it, so an owner's choice stays |
| `set` | Always sets it |
| `onceIfDefault` | Player bindings (`player_slots_plan.md` §15): sets it once, only where the key is missing, empty or still a listed default (`"defaults": {key: [default, ...]}`), and records it either way in the same `<file>#once` sidecar, so a value the user set is never replaced and a recorded key is never written again. With Controller Enable stored Off there are no Thimsy Player slot devices, so player-binding rules (these, the section/player/slot formats, and YabaSanshiro 2's player-1 `once`) neither write nor record; turning it on provisions them then. RetroArch's menu combo on Linux uses this mode too, and is no player binding: it is written with Controller Enable off as well, and its default `<7 moved by Nano>` stands for a 7 that Nano itself put there ([RetroArch's own menu](#retroarchs-own-menu)). With `"onlyDefaults": true` (`ini`) only a value that is still a listed default is written: a missing key or section is left to the emulator, an empty value is the user's |
| `once` | Sets it whatever it holds, once (owner54-6: the emulators' sharp-bilinear shader settings). Recorded in Nano's ownership sidecar under `<file>#once` before the file is written (a setting that can't be recorded is not written), and never set again, so a pick the user makes later, or a key the app removes when the option goes off, stays. A missing file never clears the record (at boot app data and storage are not mounted yet), so after a Clear Data or a reinstall the app keeps its own default. With no sidecar nothing is set, and a write that fails puts the record back |

**Formats:**

| Format | File shape | Behaviour |
|---|---|---|
| `ini` | `[section]` then `key = value` (`"assign"` changes the ` = `) | — |
| `retroarch_cfg` | `key = "value"`, no sections | `"nul"`, RetroArch's word for an unbound key, counts as empty |
| `flycast_mapping` | Flycast's `[digital]` `bindN = keycode:action` lines | Adds each `"binds"` entry as the next number, unless its keycode is already bound |
| `xml_prefs` | Android SharedPreferences | `"type"`: `int`, `long`, `boolean`, `string`, or `set` (a one-string set, only ever added). An `int` of 0 counts as unbound. Waits while Android's own backup of the file (`<file>.bak`, an app stopped as it saved) is there: Android puts it back at the app's next start |
| `json_keys` | A JSON object (Joey64's `files/video/all.json`) | Top-level keys, `once` or `onceIfDefault`; a file that is not a JSON object is left alone, its other keys kept |
| `melonds_mapper` | melonDS for Android `controller_config.json` | `"binds"`: input name → keycode. Set only where the input has no assignment and the keycode is free (in either of its assignments, alone or in a chord) |
| `ini_section` | A whole `[section]` (Dolphin's `[GCPadN]` / `[WiimoteN]`) | `onceIfDefault` for a section: written only where the section is missing, already equals the wanted section, or is Dolphin's own default section (nothing but `Device`/`Source`/`Rumble/Motor`, Source still None or the wanted value, rumble still Dolphin's Device Sensors motor or the wanted value); anything else is the user's: recorded and left exactly as it is (migrating only its `Device` line is the slots56 migration's job). A `[GCPadN]` rule carries the template `[GCPadN]` so a fresh Dolphin's missing `GCPadNew.ini` is made once, where Dolphin's `Config` folder exists, and filled by the four rules; with no sidecar to record in, or after a failed fill, no file is left |
| `json_players` | Joey64's `files/controls/all.json` | `"players"`: descriptor, name, full button map and stick per player; fills a player still `builtin` (player 1), `none` or missing (appended players are complete entries, and a bound player gets the map/stick for whatever it does not already name), keeps a player the user set, buttons it names (cleared ones included) and every other field. No template: Nano never invents the file (the first-run hook writes the complete new-install file) |
| `json_slots` | hakuX's `files/controllers.json` | `"slots"`: fills only slots still in `auto` mode; `device` or `off` slots stay |

The user's own bindings are never replaced in `add` mode: a hotkey whose setting the user bound to something else stays theirs.

**Two more rule flags** (dslayout53-8, the DS and 3DS apps' L3 and R3):
- `"freeKey": true` (`ini`): a value whose keycode (`code:N`) another key of the section already has is left unbound, so L3 or R3 on one of the user's 3DS buttons or hotkeys stays theirs. With `"stickClicks"` it is checked at every run, also after Nano bound: a bind of Nano's whose button the user later gave to another key of the section is taken off (Azahar would keep both, and its hotkey would swallow the button). `melonds_mapper` stick binds do the same when another input gets the key (WatermelonDS takes one input per key).
- `"stickClicks": true` (`ini`, `melonds_mapper`, `xml_prefs`): binds on L3 and R3, which the hotkey combo can use. Where its `"while"` is not met the rule binds nothing, and the binds it made are taken off again (left empty, or in `xml_prefs` removed, as the emulator writes an unbound key). The combo no longer does that: since 2026-12-30 a chord never reaches the game (CU-COMBO-DEFAULT-5). Only binds Nano made are ever taken off: each one is recorded in the ownership sidecar (`/data/system/nano_pads_owned.json`, under `<file>#l3r3`, owner `l3r3-binds`), and one the user changed since is theirs. Changing Hotkey Combo or Universal Hotkeys runs provisioning at once (RetroArch's menu combo first, then the rules).
- `"while": {"file": ..., "values": {...}}` (with `"stickClicks"` only): the binds hold only while the numbers in another file of the same folder are these; a file or a number that is missing counts as met. When it is not met the rule binds nothing and takes only Nano's own binds off. SeedlessDS's rule looks for moved screens in `ctrl_layout.xml`; the screen profile, which writes that file after the rules, runs them once more when it did.

### Settings in Nano

**Settings → Gamepad Settings → Hotkeys:**

| Row | Property | Default |
|---|---|---|
| Universal Hotkeys | `persist.gammaos.hotkeys.enable` | On |
| Save State Button | `persist.gammaos.hotkeys.save` | R1 (`BUTTON_R1`) |
| Load State Button | `persist.gammaos.hotkeys.load` | L1 |
| Fast Forward Button | `persist.gammaos.hotkeys.fastforward` | R2 |
| Rewind Button | `persist.gammaos.hotkeys.rewind` | L2 |
| Hotkey Combo | `persist.gammaos.hotkeys.combo` | Off (nothing stored, or `NONE`); L3 + R3 (`BUTTON_THUMBL+BUTTON_THUMBR`), Start + Select (`BUTTON_START+BUTTON_SELECT`) |
| Quit Game Button | `persist.gammaos.hotkeys.quit` | Off |
| Hold to Quit | `persist.gammaos.hotkeys.quithold` | On |
| Button Map Button | `persist.gammaos.hotkeys.buttonmap` | Bottom (B) (`FACE_SOUTH`) |
| Switch Screen Button | `persist.gammaos.hotkeys.screen` | Top (X) (`FACE_NORTH`); acts in Dual Screen mode only |
| Disc Swap Button | `persist.gammaos.hotkeys.disc` | Left (Y) (`FACE_WEST`); the same options as Button Map Button, Off stored as `NONE` |
| Emulator Support | read-only: each profile, what works, the buttons that open its own menu where Thimsy sends them, and its note | — |

- A button can be A, B, X, Y, L1, R1, L2, R2, L3, R3, or Off. Start and Select are reserved for Anbernic + Start and Anbernic + Select, and a D-pad direction can't be one either (the D-pad reaches Android as a hat axis, which `PhoneWindowManager` never sees; on a device that lacks a stick the directions are D-pad Acts As's, which gammapad runs itself); a hotkey set to one of these earlier is turned Off.
- Button Map Button, Switch Screen Button and Disc Swap Button are stored by position (`FACE_SOUTH`, `FACE_EAST`, `FACE_WEST`, `FACE_NORTH`), not as keycodes, so ABXY Swap never moves them.
- Two hotkeys can't share a button: choosing a button another hotkey has swaps the two. Button Map Button and Disc Swap Button join the rule. Button Map Button's options (and Switch Screen Button's and Disc Swap Button's) are by position, labelled with the RG Cube's print (Bottom (B), Right (A), Top (X), Left (Y)), plus L1, R1, L2, R2, L3, R3 and Off (`NONE`); the hotkeys' A/B/X/Y are Android keycodes, so the rows are compared as the buttons they press: with gammapad off the hotkeys' A is the bottom button. When one row takes another's button, that row gets the first one's old button in its own words, and Button Map, which can't hold a D-pad direction, takes the first face button nothing holds. ABXY Swap can put a hotkey and one of the rows by position on one button; a change that takes that button, or leaves it, never gives two rows the same one.
- At start Nano moves Button Map Button off a button a universal hotkey already has (an earlier Save State on A): the hotkey keeps it, and the map takes the first free face button (bottom, right, top, left), or Off when all four are hotkeys. Switch Screen Button then moves the same way off the hotkeys' and Button Map's buttons, and Disc Swap Button, the newest, last, off all of them (the five hotkeys, Button Map and Switch Screen), so the rows a player already set keep theirs. The log says which.
- **Controller Bindings** in the Quick Menu (`sys.gammaos.bindings.enabled`, On at every boot) set to Off gives games the hotkey combo's buttons until a restart: the combo's hotkeys and its hold to quit stop, in apps and DS games, along with the other controller bindings (the browser controls, mouse mode and its combo). The Anbernic button still opens the Quick Menu, and its hotkeys stay. Its description and the toast name the combo chosen ("Games get L3 + R3"); with Hotkey Combo Off they name none, and the toast is the usual "Setting changed". The button map hides the combo's row while it is off. The *Hotkey Combo* description says what a chosen combo does and that it is off by default.
- A stick-click combo chosen where the built-in controller has no stick clicks acts as Start + Select. Nano stores a choice only when one is made. With L3 + R3 chosen here and mapped in the Button Combo Map as well, the hotkeys win on Linux and the map on Android.
- **ABXY Swap** (Gamepad Settings → Buttons, `persist.gammaos.gamepad.abxy_swap`, off by default): off, every controller reaches apps and emulators by position, the bottom button as A (as on an Xbox pad). On, A and B, and X and Y, trade places on **player 1 only**, in every app and emulator; players 2 and up are always by position. The hotkeys' A/B/X/Y follow it, since they are the keycodes the apps get. There is no per-emulator rule.
- gammapad's player devices call themselves "Thimsy Player N", `045e:0b13` on every slot, `phys` `gammapad-virtual:pN`. The identity is fixed (there is no Virtual Device Name setting): every emulator's player binding keys on that name or on the slot's fixed descriptor.

Nano's libretro player only runs during the Quick Resume preview, so it has no hotkeys.

## Emulator support

Bindings come from each emulator's source code at the shipped version.

| Emulator | Save | Load | Fast forward | Rewind | Quit | Next disc | How |
|---|---|---|---|---|---|---|---|
| RetroArch | F2 | F4 | Space (toggle) | R held | `exit` (Esc, auto-save) | Page Up, Page Down, Page Up | `retroarch.cfg` keyboard binds. Keyboard hotkeys work without the Select hotkey-enable button. Rewind needs a core that can rewind, with Rewind on in RetroArch |
| PPSSPP | F2 | F4 | F6 held | F7, one snapshot per press | `exit` | — | `PSP/SYSTEM/controls.ini` `[ControlMapping]`, keyboard device `1-` and default device `0-` appended; `PSP/SYSTEM/ppsspp.ini` `[Graphics]` `ExternalDisplay = 1` (Mirror, PPSSPP 2.0's second-display setting) only when unset. Rewind needs `RewindSnapshotInterval` set in PPSSPP |
| Flycast | F2 | F4 | F6 (toggle) | — | `exit` | — | `mappings/Android_Virtual.cfg`: the injected keys come from the "Virtual" device, which Flycast maps like a pad |
| ARMSX2 | F2 | F4 | F6 (toggle) | — | F8 (save and exit), then `exit` | — | `shared_prefs/ARMSX2.xml` `pad.*.keycode`, made with only these if ARMSX2 has not run yet (it reads a missing key as unbound, and tells a new install by its settings, not by this file): they work from the first game. Not if "Emulate USB Keyboard" is on |
| Azahar | F2 (quick slot) | F4 | F6 (turbo toggle) | — | F8 (close game), then `exit` | — | 2127.0 on: `config/config.ini` in its user folder (`${azahar}`), `[Controls]` `hotkey_quicksave`, `hotkey_quickload`, `hotkey_turbo_toggle`, `hotkey_close` = `engine:gamepad,code:<keycode>`, only while empty; nothing until Azahar's setup has picked its user folder. A per-game file (`config/custom`) that binds a hotkey wins for that game. Azahar's own hotkey Enable button must be unset. Also, not a universal hotkey (with Universal Hotkeys off too): **L3** `hotkey_swap` (Swap Screens) and **R3** `hotkey_cycle_layout` (Cycle Layout, through Thimsy's screen profiles: `layouts_to_cycle`, written at each launch), only while empty and on a button no other key of `[Controls]` has, and not while the hotkey combo is L3 + R3 (README "DS and 3DS screen layouts") |
| WatermelonDS | F2 | F4 | F6 (toggle) | F7 opens its rewind screen | F8 (exit game), then `exit` | — | `files/controller_config.json` (`QUICK_SAVE`, `QUICK_LOAD`, `FAST_FORWARD`, `REWIND`, `EXIT_GAME`), only where the input has no key and the key is free. WatermelonDS writes that file only when you change its controls, so when it is missing Nano makes it as WatermelonDS would with its own defaults (every pad button as before) plus the hotkeys: they work from the first game, also right after an install or a Clear Data. On a first start WatermelonDS runs all its old-format updates, and one of them deletes a controls file it can't read as the old format, so Nano first adds `last_version` = 34 to its preferences when they have none (made if missing): the updates from 34 on still run, the older ones have nothing to update on a new install. (A WatermelonDS from before version 34 that was updated without ever saving its controls would lose a made file once, at its first start after the update; the next launch makes it again. The Cube ships 0.8.0.rc3, so this does not happen there.) A key already on another input, as its key, its alternate or in a chord, is not given to a hotkey. Rewind needs Rewind on in its settings. Its screen layout (and Dual screen preset "off") is Nano's screen profile, written at each launch (README "DS and 3DS screen layouts"), not a hotkey rule: it comes after these rules at a launch, so after an install or a Clear Data the first game has it too (with Universal Hotkeys on: with it off these rules don't run, so Nano does not make its preferences and `files/`, and the profile waits until WatermelonDS has made them itself). Also, not a universal hotkey (with Universal Hotkeys off too): **L3** `SWAP_SCREENS` and **R3** `CYCLE_LAYOUT` (through Thimsy's five layouts: `input_cycle_layout_ids`, written at each launch), only where the input has no assignment and the key is free (alone or in a chord), and not while the hotkey combo is L3 + R3; with Universal Hotkeys off they are added only once `controller_config.json` is there (WatermelonDS writes it when you change its controls) |
| SeedlessDS 1.0.1 | F2 (quick slot) | F4 | F6 (toggle) | — | `exit` | — | `shared_prefs/keymap.xml` `s_1` (Fast Forward), `s_2` (Quick Save), `s_3` (Quick Load): its emulator shortcuts, which have no keys by default. SeedlessDS makes the file at its first game, so when it is missing Nano makes it as SeedlessDS does (`_KeyMapVer` = 2, which its update check keeps; that check only clears the DS button keys) plus the shortcuts: they work from the first game. A key you put on another shortcut or a DS button stays yours. Only its first key map profile is bound. It has no rewind and no exit shortcut (Back opens its menu). Its profile also sets Keep DS ratio, Same screen size and the screen delay in `seedless_config.xml`, if unset; its screen layout is Nano's screen profile, written at each launch (README "DS and 3DS screen layouts"). L3 is its Swap screens (`s_4`) and R3 its Swap layouts (`s_5`), which changes between Side by Side and Side by Side Big + Little, if these and the two buttons are free (CU-ARCD-21, CU-DS-SIDE-DEFAULT; Z and C on the RG ARC-D). They are bound only while the app lays its screens out itself (Single and the two side by side layouts): with moves in `ctrl_layout.xml` (Nano's Stacked and Stacked Big + Little, or the user's own) both would put the screens past the edge. Its Cycle layouts (`s_8`) stays unbound: it has a turned and a stretched stop. On Linux its touch pointer is in its menu and can have a key (`s_10`, none by default; docs/linux/controls.md 11.13). The Android app does not have the pointer; there Mouse Mode is the way to touch with a pad |
| ScummVM 2026.3.0 | Alt+9 (the game's quick save, slot 9) | Ctrl+9 (slot 9) | Ctrl+F (SCUMM games) | — | Ctrl+Q, then `exit` | — | ScummVM's own keys; nothing is written to `scummvm.ini`. ScummVM has no emulator-style save states: save and load are the game engine's quick save keys, which only some engines have. They work in LucasArts (SCUMM) games such as Monkey Island and Day of the Tentacle (not the Humongous kids' games), AGOS games (Simon the Sorcerer 1 and 2, Feeble Files, Waxworks, Elvira) and Kyrandia games. In SCUMM and AGOS games a save replaces slot 9 ("Quicksave 9" / "Quick 9") and shows in the game's own save list; Kyrandia keeps it in a hidden quick slot. Other games (Beneath a Steel Sky, Sierra games and the rest) save from their own menu or from ScummVM's menu (Start, or Ctrl+F5). There Alt+9 / Ctrl+9 is often ignored, but many engines read the digit and not the Alt or Ctrl, so it can act as a plain 9: a menu, spell or dialogue choice (Ultima 8, Might and Magic, Sherlock Holmes, keypads in some games), and in the Humongous kids' games, or a LucasArts game at a moment it can't save, the 9 goes to the game as a key press. Thimsy can't tell which engine is running when the key is sent (a per-engine table is a possible follow-up) |
| Dolphin 2609-382 (Thimsy's build, thimsy3) | F2 (selected slot) | F4 | F6 (toggle) | — | `exit` | — | `Config/Hotkeys.ini` `[Hotkeys]`, bound to `` `Android/0/Virtual:F2` `` and so on. Dolphin only maps keys a device reports in `hasKeys`, so the virtual keyboard reports F1–F12 (`EventHub.cpp`) |
| M64Plus FZ 3.0.335 | F2 (current slot, at once) | F4 (current slot; sent as a held key, so no hold delay) | F6 held while on (its fast forward speed, 250% by default) | — (the app has none) | `exit` | — | Only its controller profiles can trigger these (no intent or broadcast does), so Thimsy adds a profile named "Thimsy" to `files/Profiles/controller.cfg` (made with its folders if needed, also before M64Plus FZ's first start): the built-in "Android Gamepad" with save slot on F2, load slot on F4 and fast forward on F6 added, so the pad works as before. It is added with Universal Hotkeys off too, since players 2 to 4 use it (player 1 is then left on the app's own default). It is added once and a profile you edit is never replaced; your other profiles are left alone. Player 1's profile choice (`controllerProfile1` in its preferences, made if missing) is set to "Thimsy" only when you never picked one, and only once the profile is there; a profile you picked yourself, for all games or for one game, stays and has no hotkeys. The hotkeys do nothing while its in-game menu is open, or if you assign controllers to players yourself and leave the virtual keyboard out (Thimsy's own player map has it as player 1's). Don't delete or rename the "Thimsy" profile in the app: player 1 keeps pointing at "Thimsy", so games started before Nano next runs (it adds the profile back while M64Plus FZ is closed) have no controller. To use your own profile, copy "Thimsy" (or another) and pick the copy in its settings. While fast forward is on, Android repeats the held F6 about 20 times a second, as for any held key; M64Plus FZ handles each repeat as "fast forward on" again (a few log lines, nothing visible), and a hotkey press points its rumble at the virtual keyboard until you next press a pad button (a Cube check). No longer the default N64 emulator (Joey64 is) |
| Joey64 0.2.14 (default N64; on Linux the fork's build) | F2 | F4 | F6 (toggle) | — | F8, then `exit` after 10 s (saves, closes Joey64) | — | Joey64 matches hotkeys by key code, one key per action, Android's codes on both builds. Setup (Android) or Joey64's first start (Linux, `/usr/share/thimsy/joey64/joey64-run`) seeds F2, F4, F6 and F8 as hotkeys that need no hotkey button (`mods/joey64/seed.sh`), and moves Quit off Select + Start, which is Thimsy's combo where it is chosen or the handheld has no stick clicks, and half of L1 + R1 + Start + Select everywhere. On Linux the profile also serves a game started from Joey64's own library (`mods/hotkeys/linux/joey64.json`). The 10 s before `exit` leaves room for a quit save on a slow card (8 s measured on a Thor's card). A Joey64 you already used keeps its own hotkeys: set the four keys in its Controls > Hotkeys. Its other hotkeys (Select + D-pad slots and volume) are unchanged. Rewind stays off. Not tried on a device |
| hakuX | — | — | — | — | `exit` (force stop; hakuX has no save on exit) | — | Save and load state are not available on stock hakuX: its game screen has no key, intent, broadcast or socket for them, only its menu (Back, then Save state or Load state, all 10 slots). Thimsy does not patch hakuX for them (OWNER_DECISIONS_45.md, hakuxsave52). hakuX has no fast forward, rewind, disc swap or reset. On Linux hakuX Menu in the Quick Menu, or the guide button, opens that menu |
| YabaSanshiro 2 1.20.55 (Thimsy build 7; fast forward since build 5) | F2 (a new state, as its menu's Save State) | F4 (this game's newest state) | F6 (toggle: as fast as the CPU allows, then the game's own speed setting; it also ends by itself on a pause, a window change, the game's settings applied again and exit) | — | F8 (its menu's Exit: saves a state first when its Auto state save is on), then `exit` | — | Its game screen had no key for these (it hands every key to the pads and opens its menu), so Thimsy's build patches it to act on F2, F4, F6 and F8 from Thimsy's virtual keyboard while a game runs (not in its benchmark runs), never with its menu or a list open (`tools/yabasanshiro2/patches/0005-thimsy-hotkeys.sh`, OWNER_DECISIONS_45.md yabahot52). Fast forward (build 5, `0009-fast-forward-as-fast-as-the-cpu.sh`): the frame limiter off, a frame drawn at most once a frame time and presented without waiting for the screen (OpenGL: swap interval 0; Vulkan: the mailbox present mode, where the driver offers it); Thimsy's Quick Menu freezes the app, so fast forward stays on across it; at normal speed its frame skip (the game's own setting) only skips when the game is more than a frame behind. Load is refused in RetroAchievements hardcore mode, as in its menu. An older YabaSanshiro 2 ignores the keys; quit then ends in `exit` after 10 s. *On Linux* (CU-YABA2-LINUX-1) the same F2, F4, F6 and F8: F2 keeps the game's 10 newest states, nothing is shown on the screen (the log has it), there is no menu to be open, `auto_state_save=` in `/storage/.config/yabasanshiro2/yabasanshiro2.ini` is the Auto state save, and fast forward is OpenGL ES's, swap interval 0. |
| Vita3K | — | — | — | — | `exit` | — | No save states or fast forward |
| Any other app | — | — | — | — | `exit` | — | `fallback.json` |

Dolphin's Wii controls (wiictl53, README "Wii controls in Dolphin") leave these hotkeys alone: no
Thimsy Wii layout binds the Anbernic button, Mode, L2/R2 as keys, or the virtual F2/F4/F6 keys. The
Wii Remote's Home is **Select held, then R3**, not Start + Select, which a combo hotkey once pressed in the game too. With the hotkey
combo on L3 + R3, Home opens as R3 is let go. With it on Start + Select, Select never reaches the game as held and Home
cannot be opened this way.

### An emulator's own menu

L1 + R1 + Start + Select, in any order, opens it as the first of L1 and R1 is let go (docs/linux/DECISIONS.md CU-ARCD-RA-MENU-8). Pressed again with the menu open, the emulator gets the same key again, which closes the menu in most of them (not in ScummVM). It works with every Hotkey Combo setting, L3 + R3 and Off included. With Universal Hotkeys or Controller Bindings off nothing is sent, and only RetroArch's own combination works. A game's own use of the four (a soft reset in many GBA and DS games) does not reach an emulator with a menu while both are on.

**Android** (the profile's `menu` action). "Read" means read in the source of the shipped version; none has been tried on a device.

| Emulator | Sent | What it does | How sure |
|---|---|---|---|
| RetroArch | nothing | its own setting opens and closes its menu | – |
| Dolphin | Back | opens and closes the in-game menu | read |
| Dolphin MMJR | Back | the same; a long press would stop the game, the 100 ms tap does not | nearly sure: read in public copies |
| Azahar 2127.1.1 | Back | opens and closes the side menu | read |
| ARMSX2 2.9.2 | Back | a press under 0.7 s opens the menu, Back closes it; a hotkey the user put on Back comes first | read |
| Flycast 2.7 | Back, only if Select was the last of the four | opens and closes its menu. Flycast's own Select does too, by itself: with Select pressed earlier the menu is open already and nothing is sent. If you took Select off the menu in Flycast, press it last | read |
| hakuX | Back | opens its menu; Back closes it | read |
| Joey64 0.2.14 | Back | opens its pause menu. A Joey64 used before the update still has its own hotkeys on Select + L1 (load), R1 (save) and Start (quit), and all but the last of the four can reach it: one pressed after Select loads, saves or quits. Change them in its Controls > Hotkeys; until then open its menu with Back | read |
| M64Plus FZ 3.0.335 | Menu | opens its in-game menu. Not Back, which leaves the game when its "in-game menu is swipe gesture" setting is on | nearly sure: read in 3.0.249, the newest public source. A second press closes the menu only if the game still has the focus |
| PPSSPP 2.0 | Back | opens the pause screen, Back returns | read |
| ScummVM 2026.3.0 | Ctrl+F5 | its main menu's default key (Back means "skip" there). Start opens the same menu at its press, and the key then does nothing more, so the menu stays open. Select may show ScummVM's on-screen keyboard | read; not if the user bound another key |
| SeedlessDS 1.0.1 | Back | opens its menu, unless its setting that turns the Back button off is on | read |
| Vita3K | Back | opens and closes its menu; the game is not paused | read |
| WatermelonDS 0.8.0.rc3 | Back | opens its pause menu, or closes its rewind screen if that is open; an input the user put on Back comes first | read |
| YabaSanshiro 2 1.20.55 | Back | opens and closes its menu | nearly sure: read in a public copy and Thimsy's own patch |
| Any other app | nothing | the app gets the four buttons | – |

**Linux:**

| Emulator | Sent |
|---|---|
| RetroArch | nothing: its own setting opens its menu |
| PPSSPP | Esc |
| Flycast | Tab, only if Select was the last of the four: its own Select opens the menu too |
| ScummVM | Ctrl+F5; its own Start opens the same menu |
| Joey64 | Back |
| SeedlessDS | Esc |
| Mupen64Plus, YabaSanshiro 2, ports | nothing: they have no menu, and the game gets the four buttons |

## Rewind

Rewind works on every system whose emulator or core can rewind; performance is not a concern. The hotkey never turns rewind on in an emulator's settings. If the user enabled it there, the button works; if not, the emulator ignores the key. RetroArch's `rewind_enable` stays as the user set it (off in the shipped config).

## Disc swap

A multi-disc game is listed once, as its `.m3u` playlist (Group Multi-Disc), and starting it asks which disc to start on ([README, Multi-disc games](README.md#multi-disc-games)). In the game, **Anbernic + the left face button** (the Disc Swap Button) changes to the next disc. On the last disc it stays there: RetroArch's Disc Next stops at the last disc, and RetroArch shows the disc number.

- **RetroArch** (a core that opens `.m3u`): the hotkey taps Page Up, Page Down and Page Up, 150 ms apart (the `key_sequence` driver). Page Up is RetroArch's Disc Eject Toggle, which opens the core's virtual disc tray; Page Down is Disc Next, which RetroArch only acts on with the tray open; the second Page Up closes the tray. RetroArch shows a message for each step. The Android build has no network commands (no `DISK_NEXT`), so keys are the only way in.
- **The binding:** Nano sets `input_disk_eject_toggle = "pageup"` and `input_disk_next = "pagedown"` in `retroarch.cfg` where they are missing or unbound (`"nul"`, as RetroArch ships them). A disc key the user set stays theirs. Disc Previous is left alone: there is no previous-disc hotkey.
- **Why Page Up and Page Down:** nothing uses them. The shipped `retroarch.cfg` has F1 to F9 and F11 for its own hotkeys (F1 menu, F2 save, F3 FPS, F4 load, F5 desktop menu, F6 and F7 state slot, F8 screenshot, F9 mute, F11 mouse grab) and letters, Space, Enter, the arrows and more for others. F12 is the swivel key on devices that slide or rotate (InputDispatcher drops it while an app has focus). F9 is a real key on the RG Rotate and RG Vita, and F10 is the Anbernic button. No profile sends them, and no device's key table maps them.
- **If a swap is cut short** (the Quick Menu or sleep within its 300 ms), the keys still to come wait and go once the game is back in front, so the tray is never left open; pressing Anbernic + left again before that sends them at once (one disc change, not two). Quitting, or starting another game from the overlay, drops them with the game.
- **The starting disc:** for RetroArch, Nano keeps the `.m3u` as the content and writes RetroArch's disc index file before the launch: `<save folder>/<m3u name>.ldci`, `{"image_index": <0-based disc>, "image_path": "<disc's path>"}`. With the shipped config the save folder is the `.m3u`'s own folder (`savefiles_in_content_dir`, no sorting; with RetroArch's Sort Saves into Folders on, the folder below it that RetroArch sorts into, which Nano makes when it is missing), and RetroArch's Change to Last Used Disc (`initial_disk_change_enable`) is on, so the core starts on that disc where it supports a starting disc. RetroArch records the disc in use in the same file when the game closes, and Nano keeps its own record of every disc started from the chooser (`/data/system/nano_discs.json`, with the time); the next launch preselects whichever of the two is newer, so the disc played last whatever the emulator. From the overlay over a game, Nano writes the file again once that game has closed, since RetroArch saves its own there as it closes.
- **Standalone emulators** (Flycast, ARMSX2, Dolphin and every other app) and **RetroArch cores that can't open `.m3u`** (Opera; YabaSanshiro 2 is a standalone app, so it is in the first group): Nano launches the chosen disc's own file and remembers it for the next launch. The standalone apps' Next disc is Not available: none has a disc swap a key can reach. Change discs from the emulator's own menu where it has one (Dolphin's `Hotkeys.ini` has Eject Disc and Change Disc, but whether Dolphin for Android acts on them is unconfirmed). YabaSanshiro 2 on Linux has no menu: close the game and start the other disc from Nano. In a RetroArch core started on one disc file the keys do nothing useful: RetroArch has only that disc.
- **Linux:** the same picker and Next disc are a follow-up for the Linux build ([linux_handheld_plan.md](linux_handheld_plan.md)), where RetroArch has network commands: `DISK_EJECT_TOGGLE`, `DISK_NEXT`, `DISK_EJECT_TOGGLE`. Since SYNC144 (`linux-next`) the picker and the `.ldci` writer are shared and compiled on Linux; the launch argv with the chosen disc is LAUNCH-NANO's, RetroArch's disc keys PROVISION's, and the chord thimsy-padd's (PADD-ACTIONS). Since W40-D5b padd has the chord and the Disc Swap Button row shows on Linux (`docs/linux/controls.md` 11.12, `docs/linux/DECISIONS.md` CU-W40-D5-5).

## Power button

Holding the power button for 7 s shuts the console down, in a game or in Nano. `PhoneWindowManager` handles it. Shutdown closes the game first where it can, and Quick Resume is prepared.

## Devices

"The Anbernic button" in this document means the device's **function button**. On the RG Cube it is the Anbernic logo button. Other handhelds GammaOS supports have a Mode, Home or Menu button instead, or only a Back button. Every chord above, Anbernic + the Button Map Button included, works through the same lookup, so they work the same on every device.

Nano's prompts and settings text name the button as it is printed on the device (`devkeys::functionPrompt()`, `ThimsyDeviceKeys.functionPrompt()`; the *Prompt* column below): on the RG DS the Hotkeys page says *RG + this button saves the game's state.* and the Toolbox row is *RG Button Opens Quick Menu*. Where Back doubles as the function button they name Back's button instead (*Menu* on the TrimUI Brick and MagicX, *Back* on the RG405M, RG505 and Retroid Pocket Classic), since the chords are made with it there, and the Universal Hotkeys and Toolbox texts say that a tap is still Back. The texts are translatable formats with the name as their `%s` (`fnText` in `NanoMenuPS3Menu.cpp`), so each language keeps its own word order; `test/i18n_check.py` fails on "Anbernic" in a translation or in a Nano string outside log lines and the device table.

### How a device's buttons are found

One table, `/system/etc/gammaos/device_keys.json` (from `mods/device-keys.json`, installed by `mods/55-hotkeys.sh`), lists each device's function and Back buttons. Every reader picks the first entry whose `match` fits the device's system properties, or the table's `default` if none does:

| Reader | Code | Uses |
|---|---|---|
| PhoneWindowManager | `ThimsyDeviceKeys.java`, read once at `systemReady` | Android keycodes: the chord detector, the Anbernic + Volume / Select / Start checks, the 10 s recovery hold |
| Nano | `NanoDeviceKeys.cpp`, read on first use | evdev codes: its menus' Anbernic handling, Anbernic + Volume / Select / Start |
| gammapad | `selectBuiltInProfile` in `PadSlots.h`, read at its start | `built_in_pad`: which pad is the built-in one, always player 1 |

`ThimsyHotkeyController` doesn't change. It only injects keyboard keys, and never reads the pad.

PhoneWindowManager's and Nano's resolvers are held to the same test cases (`gammaos-nano/test/fixtures/devkeys/cases.json`), so they always pick the same keys and the same prompt name. All three pick the same device from the shipped table (`tests/fixtures/device_keys/cases.json`).

- **No table, or a broken one:** the RG Cube's keys, the ones Thimsy always used. Those are F10 from a gamepad, `BUTTON_MODE` and Back.
- **`match`:** a list of alternatives. All the properties an alternative names must match, and any one alternative is enough. A value matches case-insensitively, or as a prefix when it ends in `*`. gammapad compares it exactly, so write `match` as a list, with each value as `getprop` prints it and no `*`; otherwise the built-in pad is not player 1.
- **The properties used:**
  - `ro.gammaos.device`: only newer GammaOS vendor images set it (`anbernicrgds`, `anbernicrgrotate`, `trimuibrick`, `magicxxu20v32`, `pocketairmini`, `retroidpocketduolite`, ...). The T820, T618 RG405M/V/RG505, MediaTek, Retroid 4 Pro/Classic, KT-R1, ZPG, Pocket Micro and E6 Max images don't, so those match by model or platform.
  - `ro.product.vendor.model`, `ro.product.odm.model`, `ro.product.odm_dlkm.model`: the real strings, spaces included (`RGCUBE`, `RG 406H`, `RG 477V`, `RG VITA`, `Retroid Pocket Classic`). Anbernic shares vendor images, so the RG406V reports `RG 406H` and the RG Slide reports `RG 476H`; their keys are the same.
  - `ro.product.vendor.manufacturer`, `ro.product.odm.manufacturer` (the MediaTek Anbernics);
  - `ro.board.platform` (`ums9620` for T820, `ums512` for T618, `ceres` for A133P, `mt6897`, `mt6893`).
- **A key:**
  - `linux`, the evdev code Nano reads;
  - `android`, the keycode name PhoneWindowManager sees after the key layout. A key without one (the AYANEO codes 753 and 754, which no layout maps) is for Nano only;
  - `gamepad_only`, so a keyboard's F10 still reaches the app;
  - `prompt`, the name printed on the button, where `label` describes the key instead (`Anbernic / Home`, `Function (side)`, `Home / Back`). Prompts use the first function key's `prompt`, else its `label`, or the first Back key's where Back doubles as the function button; with no name at all, Anbernic (Back where Back doubles).
- **A function key without `gamepad_only`** counts over apps only from a built-in device or a gamepad, so a plugged-in keyboard's Home stays Home.
- **An entry without `function` or `back`:** takes the default's. `"function": []` means the device has no function button.
- **`"fallback": "back"`:** Back doubles as the function button (below).
- **`"stick_clicks": false`:** the built-in controller has no L3 and R3, so Hotkey Combo offers only Start + Select there. Unset is true. The RG Rotate, the Retroid Pocket Classic, the GKD 350H Ultra, the ZPG A1 Unicorn and the A133P handhelds (TrimUI Brick, MagicX Zero 40, Mini Zero 28, XU20 V32) set it, from published specifications or, where those disagree, as the safe side; none is confirmed (CU-COMBO-DEFAULT-2); every device needs a `getevent -lp` check (below). A built-in controller that declares no L3 or R3 key gets Start + Select beside a chosen L3 + R3 whatever the table says.
- **`"sticks": ["left", "right"]`:** the analog sticks the device itself has, `[]` for none. Unset is both. With one missing, D-pad Acts As is offered. No Android device sets it yet: each needs a look at the hardware and a `getevent -lp` first, as the pad driver may declare sticks that are not there.

The default function buttons are F10 (gamepad only), `BUTTON_MODE` and `HOME`, and the default Back is `BACK`. The Cube's own entry leaves out `HOME`, so nothing on the Cube changes.

### The function button is `HOME`

Android can't hand `HOME` to an app, so a function key whose `android` is `HOME` stays the system's. Today that is the default entry's `HOME` (evdev 172), so it applies to the devices on the default list: the KT Pocket KT-R1, the ZPG A1 Unicorn, the AYANEO Pocket Micro and any device the table doesn't know. The Retroid Pocket 4 Pro and Duo, the E6 Max and the Mangmi Air X list their Home button as `BUTTON_MODE`, so they work like the RG Cube; if one of their key layouts turns out to map it to `HOME`, changing the entry's `android` to `HOME` gives them this behaviour. The decisions are per key: on a default-list device, F10 and `BUTTON_MODE` keep the rules above.

| | The function button is `HOME` | Every other function button (RG Cube included) |
|---|---|---|
| Released on its own within 3 s | the Quick Menu | the Quick Menu (within 10 s with Universal Hotkeys off) |
| Held on its own for 3 s, over a game | **Home**, hotkeys on or off | quit with hotkeys on; nothing with them off |
| Held on its own for 3 s, in Nano's menus | **Home**: the top of the home screen | nothing (the release opens the Quick Menu) |
| + a button | that button's hotkey (with hotkeys on) | the same |
| Toolbox → *Anbernic Button Opens Quick Menu* off | no effect: the row shows a fixed **On** with the reason | the button goes to apps |

- **Home over a game** (`PhoneWindowManager`): what a Home press over an app does in Nano mode (`nanoKillAppAndRestart`), which leaves an app with *Keep Running in Background*, or one running a foreground service, running. RetroArch is the exception: it leaves through the long-press-Back exit (Esc), so it saves before closing instead of being force-stopped. Before, the hold ran quit, which also closed the game; a Home press with the button given back to apps force-stopped it with no save.
- **Home in Nano's menus:** over a running app (the Quick Menu up over a game) the app quits to the home as a Home press over it does (RetroArch saves first; an app kept running in the background stays running). That is not *Close Game* / *Close App*, which force-stops the app at once with no save, after a Yes. In Nano's own menus every level, dialog, keyboard and player closes (music keeps playing, minimised), and the home shows its top: the ES-DE home, the DSi or Minima root, or on the XMB the first row of the category the home starts on (*Startup Menu*, else Game).
- **A device with one function button and no Back button** (owner, 2026-12-26; the RG ARC-D and ARC-S, the F button) follows the same column, whatever Android calls the key, but its hold is **2 s** where the table says 3 s (the owner's wish after the second run; a tap shorter than that is the Quick Menu): Back's own 3 s hold is the way home elsewhere, and there is no Back to hold. The rules are `devkeys::functionIsHome` and `functionHoldMs`, decided from the buttons the device declares, never its name. On Linux thimsy-padd applies it over a game and in the menus over one (the game saves as it closes; an app kept in the background stays), and Nano on its home. Android's PhoneWindowManager does not have the rule yet: every device in `mods/device-keys.json` has a Back key, and a test keeps it so.
- **The decisions** are `devkeys::isHomeFunction`, `functionRelease` and `functionHold` (C++) and `ThimsyDeviceKeys.isHome`, `functionRelease` and `functionHold` (Java), held to the same cases (`function_release`, `function_hold` in `gammaos-nano/test/fixtures/devkeys/cases.json`).

Nano maps the function button's code to the Cube's F10 as it reads it, after the button pickers (which record the raw code). The rest of its menu code then needs no change. F10 and `BUTTON_MODE` keep working there on every device, as before.

**GammaPad remaps.** On many newer images (`persist.gammaos.gamepad.enable=1` in the vendor `build.prop`), GammaPad grabs the pad and re-emits it as "Xbox Wireless Controller", after its default remaps:
- RG DS and RG DS Plus: Mode 316 → 204.
- RG Vita and RG Vita Pro: F10 68 → 204.
- Pocket Air Mini: AYANEO 754 → 158, ≡ 753 → 204.

Such entries list both the raw and the remapped code, so the key matches whichever arrives. On the virtual pad 204 reaches Android as `NOTIFICATION` (`Generic.kl`, product `0b13`) or as `ALL_APPS` (the `02fd` layout), so both are listed.

On the RG DS, 204 is also the key Nano's Control Center toggles on. With the Mode button as the function button, it raises the Quick Menu and toggles the Control Center at once. That needs a product decision there: turn the remap off, or give the Control Center another key.

**The `045e:02fd` layout.** `Vendor_045e_Product_02fd.kl` (in AOSP, `frameworks/base/data/keyboards`) now maps `key 68 F10`. Without it, a GammaPad that presents as `045e:02fd` (the old vendor `gammapad`, or the `0x02fd` preset) would hand the Anbernic button to PhoneWindowManager as `KEYCODE_UNKNOWN`. The RG Cube's own pad (`484b:1101`) doesn't use it.

### Device map

Sources:
- **level 1:** the device tree or key layout inside a GammaOS release image or stock dump;
- **level 2:** driver or daemon source or binary;
- **level 3:** GammaOS vendor configuration (`GammaOSCoreVendor`);
- **level 4:** reviews and spec pages, for labels.

The research notes are `work/device-buttons-research.md`. "GP" is the code after GammaOS's default GammaPad remap.

| Device | SoC | Detected by | Function button → evdev / Android | Back button → evdev / Android | Prompt | Confidence (source) |
|---|---|---|---|---|---|---|
| RG Cube | T820 | vendor/odm model `RGCUBE` | Anbernic logo → 68 / `F10`; 316 / `BUTTON_MODE` kept | Back → 158 / `BACK` | Anbernic | verified (1: v1.2 dtbo, vendor key layout, `build.prop`) |
| RG556, RG406H, RG406V, RG476H, RG Slide | T820 | `RG556`, `RG 406H`, `RG 476H`, or `ums9620` + Anbernic | Anbernic / Home → 68 / `F10` | Back → 158 / `BACK` (Slide: right of the screen) | Anbernic | verified (1: each model's dtbo) |
| RG477M, RG477V, RG557 | Dimensity 8300 | odm model `RG477M`, `RG 477V`, `RG557` | Home → 68 / `F10` | Back → 158 / `BACK` | Home | verified (1: stock dtbo from the Unbricker dumps) |
| RG Rotate | T618 | `anbernicrgrotate` | side Function → 68 / `F10`; a second key sends 67 / `F9` | centre home/return → 158 / `BACK` | Function | codes verified (1), labels likely (4); which side key is 67 or 68 unconfirmed |
| RG Vita | **T618** | `anbernicrgvita`, `RG VITA` | Anbernic → 68 / `F10` (GP 204 / `NOTIFICATION`) | Back → 158 / `BACK` | Anbernic | verified (1, 3) |
| RG405V | T618 | odm/vendor model `RG405V` (assumed string) | side Function → 68 / `F10` | front Home → 158 / `BACK` | Function | likely (1 codes, 4 labels) |
| RG405M, RG505 | T618 | `RG405M` (verified), `RG505` (assumed), or `ums512` + Anbernic | **None** (68 is wired to no button) | Home / Back → 158 / `BACK` | Back | codes verified (1), labels likely (4). **Back doubles as function** |
| RG Vita Pro | RK3576 | `anbernicrgvitapro`, `RG VITA Pro` | Anbernic → 68 / `F10` (GP 204) | Back → 158 / `BACK` (on `adc-keys`) | Anbernic | verified (1, 3) |
| RG DS, RG DS Plus | RK3568 | `anbernicrgds`, `anbernicrgdsplus` | Mode → 316 / `BUTTON_MODE` (GP 204) | adc-keys button → 158 / `BACK` | RG | codes verified (1: v1.4.4 OTA dtb); reviews call it the RG button |
| TrimUI Brick, MagicX Zero 40, Mini Zero 28, XU20 V32 | A133P | `trimuibrick`, `magicxzero40`, `magicxminizero28`, `magicxxu20v32`, or `ceres` + `QUAD-CORE A133 aw4` | **None** | **Menu** → 158 / `BACK` | Menu | verified (1, 2). **Menu doubles as function** |
| GKD 350H Ultra | RK3576 | `gkd350hultra` | "F1" → 316 / `BUTTON_MODE` | "F" → 158 / `BACK` | F1 | codes verified (1), labels from the device tree |
| AYANEO Pocket Air Mini | MT6785 | `pocketairmini` | ≡ → 753 / none (GP 204 / `NOTIFICATION`) | AYANEO → 754 / none (GP 158 / `BACK`) | ≡ | codes verified (1, 3); the role split is GammaOS's |
| Retroid Pocket 4 Pro | Dimensity 1100 | `mt6893` + `Moorechip` | Home → 316 / `BUTTON_MODE` | Back → 158 / `BACK` | Home | verified (2: `retroidpad` binary) |
| Retroid Pocket Classic | Qualcomm `parrot` | `Retroid Pocket Classic` | **None distinct** (Home also sends 158) | Back and Home → 158 / `BACK` | Back | verified (2). **Back doubles as function** |
| Retroid Pocket Duo Lite (beta), Duo | Qualcomm | `retroidpocketduolite`, `retroidpocketduo` | Home → 316 / `BUTTON_MODE` | Back → 158 / `BACK` | Home | verified (2: `RetroidPad.c`) |
| GameMT E6 Max | A527 `saturn` | `A527 PRO` + `saturn` | Home → 316 / `BUTTON_MODE` (likely) | default (unverified) | Home | partial (1: stock dtb) |
| Mangmi Air X | SD680 | `mangmiairxmq65`, `mangmiairxmq66` | Home → 316 / `BUTTON_MODE` (likely) | default (unverified) | Home | likely (3); ROCKNIX wiki and setup guides call it Home |
| KT Pocket KT-R1 | `mt6789` | odm model `KTPocket-R1` | default list | default | Function (default) | unverified: detection only |
| ZPG A1 Unicorn | `mt6789` | odm model `ZPG A1` | default list | default | Function (default) | unverified: detection only |
| AYANEO Pocket Micro | `mt6789` | `Pocket Micro` + AYANEO | default list | default | Function (default) | unverified: detection only |

Not supported, so not in the table: AYN Thor, the GammaOS Core (Android TV) devices, and the planned AYANEO Pocket S/DMG and Air, Retroid Pocket Mini, Flip 2 and 5, and Powkiddy X28. They get the default.

**Still to check with `adb shell getevent -lp`, then `getevent -l` while pressing each system button:**
- **KT-R1:** which buttons send `KEY_MENU`, `KEY_HOMEPAGE`, `BTN_START` and `BTN_SELECT`.
- **ZPG A1 and Pocket Micro:** the Home and Back codes.
- **Mangmi Air X:** Back's code, and confirm Home is 316.
- **E6 Max (both revisions):** Back's code, and the USB "Lenovo GamePad" codes.
- **RG Rotate:** which side key sends 67 and which sends 68.
- **RG Vita:** what the 67 "RESET" key is.
- **RG405M and RG505:** that nothing is wired to 68, and the RG505's model string.
- **RG405V:** that the side button sends 68, and its model string.
- **Air Mini:** the printed label.
- **TrimUI and MagicX:** when Menu also sends 256.
- **Every device, for the hotkey combo:** whether the built-in controller sends L3 and R3 (317, 318; set `"stick_clicks": false` where it doesn't; the RG Rotate, the Retroid Pocket Classic, the GKD 350H Ultra, the ZPG A1 Unicorn and the A133P handhelds have it unconfirmed), whether a driver declares them without wiring them, and whether Start, Select, L3 and R3 all come from one input node (`dumpsys input` also shows whether the built-in pad counts as external). The combo's two buttons must come from one controller, and every built-in node counts as one.
- **Any GammaPad device on a Thimsy build:** `dumpsys input`, to see which virtual product ID (`0b13` or `02fd`) and key layout are in use.

### Back acts when it is let go

On every device, the RG Cube included, the Back button acts on its release, never on its press. A Back press that turns into a chord or a hold therefore never also goes back.

- **Over a running app (PhoneWindowManager):**
  - The press is held back.
  - Let go on its own, the app gets a normal Back press and release (injected), without the virtual-key vibration.
  - In Dual Screen that Back goes to the main screen's app only, never the second screen's (the controller never has focus there).
  - Held to the long press, it runs the long-press-Back exit as before (where a long-press action is set), and the release sends nothing. A release that comes as the long press fires does exactly one of the two, never both.
  - Pressed during the Anbernic or hotkey combo 3 s hold to quit, it cancels the hold, like any other key.
  - Pressed while the Anbernic button is held, it makes a chord: the Anbernic button's release opens no Quick Menu, and with Universal Hotkeys on the release sends nothing. With them off the app gets Back as usual.
  - If the app stops while Back is held, Back's key-up, when it comes, is dropped.
  - Any other key pressed while it is held (Volume, a RetroArch Back + button combination) means nothing is sent. A key-up cancelled by the system (a device reset mid-press) sends nothing either.
  - Held into the 10 s recovery hold, nothing is sent; the recovery hold itself still starts on the press.
  - The device's Back key is used even where its raw code isn't `KEY_BACK` (the AYANEO button, 754, on the Pocket Air Mini): Nano reads it as Back. PhoneWindowManager only sees Android keycodes, and 754 has none, so over apps it gets that button as `BACK` only through GammaPad's default remap (754 → 158).
- **Nano's menus:**
  - Back is held back like Start and Select, and acts (goes back, closes the keyboard or dialog) when let go.
  - Another key pressed meanwhile cancels it.
  - Pressed while the Anbernic button is held, neither acts: no Back, and no Quick Menu on the Anbernic button's release.
  - Holding it no longer repeats.
- **Quick Resume preview:** the same, already on release.

The decision on release is `devkeys::backRelease` (C++) and `ThimsyDeviceKeys.backRelease` (Java), held to the same test cases. With nothing else pressed:
- Back alone, released short of the 10 s recovery hold: Back.
- Where Back doubles as the function button:
  - under 1 s: Back;
  - 1 to 3 s: the Quick Menu;
  - 3 s or more: nothing (that was the hold to quit).


### Back held for 3 seconds always ends in Nano's menu

Owner rule (2026-12-08): holding Back for three seconds always returns to Nano's menu, from every state. Nano comes to the front, with only its own overlays and dialog windows on it; anything else above it is closed, and every pop-up, keyboard, dialog and menu Nano itself had open closes. Nano is never left behind another app.

- **Two stages, one Back:**
  - The long press (about 0.5 s, where Android's long-press-Back action is set) still runs the exit first: RetroArch gets ESC and saves, other apps are stopped unless they are kept running in the background, and Nano returns.
  - Held to 3 s (3 s after the press, or 1.5 s after the Anbernic-or-Back function hold's 3 s where Back doubles as the function button) the guarantee runs, whatever the first stage did or could not do. It does not depend on the long-press setting, on the overlay's input gate, or on the game answering the ESC. The release is not a Back, as with the long press, and a Back with the Anbernic button held (a chord) never starts it. Any other key pressed while Back is held (a RetroArch Back + button hotkey, Volume) cancels the 3 s stage too, as it does the long press, and the hold does not start again until Back is let go and pressed anew. The same where Back doubles as the function button. In Nano's menus Android hands system_server only Volume, Power and the function button, so only those cancel it there. The second code (`BTN_0`) the TrimUI Brick's and the MagicX handhelds' Menu button may send never does.
- **What it does (PhoneWindowManager, `nanoBackHoldGoHome`, decided by `ThimsyBackHold`):**
  1. Sorts out what is running: the app Nano launched, the top task of the main screen, and in Dual Screen the top task of the second screen too. System packages (`android`, SystemUI, the Android launcher, ShaderControl) are never stopped; a dialog or keyboard host of the system on top does not hide the game below it.
  2. Clears the launch signals first, so stopping an app can not start it again.
  3. Closes other apps' dialogs (`sendCloseSystemWindows`) and their on-screen keyboards, on both screens.
  4. Raises Nano as the launcher and sends it `sys.gammaos.nano.go_home` (a number). Nano closes its pop-ups (answered with a deny), the app keyboard request (answered with a cancel), the Close confirmation, the button map, its own keyboard, dialogs, option menus, choosers, the Wi-Fi and Bluetooth screens, the ES-DE viewers, the Quick Menu and the Applications view, thaws what its raise had frozen, and stays up as the launcher. It answers with `sys.gammaos.nano.home_ack`.
  5. RetroArch: the ESC goes after that, with the input gate opened for it alone (the gate drops even an injected ESC), so the game is thawed and saves. With another app over the game, that app is stopped first and the ESC goes 1.2 s later (0.3 s with nothing to stop), so the game is the focused window again; if the 0.5 s exit's ESC already got through in the last 12 s, no second ESC is sent. Any other app is force-stopped with its tasks removed. Apps with Keep Running in Background or a foreground service stay running.
- **Keep Running in Background means:** the process stays alive and is no longer frozen, but it is behind Nano and gets no input. Nano is a layer above every window, so the kept app being the top task does not put it in front. The 3 s hold and Home keep an app with Keep Running in Background (Per-app options) or a running foreground service (an FTP or SMB server, a download). The 0.5 s long press and the force-stop hotkey keep the per-app list only, as before. RetroArch is never kept.
- **Dual Screen:** the main screen's task and the second screen's task are both resolved, as above: the second screen's app is stopped unless it is kept running, and the keyboard on either screen is hidden. Nano comes up on its own screens as before; the controller stays the main screen's (there is no Controller Focus).
- **If Nano does not come up (the fallback):** the watch checks 1.5 s after the raise that `home_ack` reached the request. If not, the request is sent again; if still not, the input gate is opened (nothing may hold the input), what is on top of the main and second screens is stopped (not the system's, not kept apps, and not the game that was just sent the ESC, which may still be saving) and Nano is raised again as the home, with no game noted as running; init restarts a dead overlay by itself. A game left to its save is then looked at twice a second, and Nano is asked again each time. Once Nano answers, the game is noted as running again, so the next game picked closes it first; until one is picked its save is not cut, however long it takes. If Nano has still not answered 10 s after the ESC (time asleep does not count), the game may be what keeps it away (hung on the GPU): it is stopped and Nano is raised once more. Not if another game was launched meanwhile. Holding Back on to 10 s ends it too. A game that drew a window and is still running 4 s after the ESC is not force-stopped (a slow save would be cut): Nano stays in front, the request is repeated (not over a game launched since), and the 10 s recovery hold is the way out of a real hang. A game that never drew a window (Nano started it more than 20 s ago and no window came: a hung start, bad content or a broken state) has nothing to save: the hold stops it at once, without the ESC. Launching another game or app from Nano's menu never waits on a hung or leftover one either: it is stopped first (a responsive RetroArch is asked to save first), and a start that draws no window in 30 s is given up with "The game did not start". The request numbers start above any `home_ack` left in the properties, so a restart of system_server cannot make a stale answer count. The watch runs on a thread of its own, not the policy handler. The 10 s recovery hold is still there as the last resort.
- **Not covered, found by reading, needs the Cube:** a stuck system_server (neither stage runs: the only watcher that does not live there is nano-rescue, which does not yet watch Back), and an app that holds the game's process in an uninterruptible state.

### Devices without a function or Back button

- **No function button, only Back** (RG405M, RG505, and the Retroid Pocket Classic, whose Home and Back both send 158), `"fallback": "back"`. Back + a button replaces the Anbernic chord. Back works like the Anbernic button over a game, except on its own:
  - Back + a button: that button's hotkey. Back + Volume is brightness, Back + Select toggles the shader, and Back + Start opens Applications.
  - Back held on its own for 3 s quits the game.
  - Back tapped and let go within 1 s: the game gets a Back press and release, sent on the release.
  - Back held between 1 s and 3 s: the Quick Menu, as the Anbernic button's release does.
  - In Nano's menus Back goes back when let go within 1 s, and held 1 to 3 s it opens the Quick Menu. Back + Volume, Select and Start work there too.
  - Toolbox → *Anbernic Button Opens Quick Menu* off makes Back plain Back again over apps, and in Nano's menus Back's 1 to 3 s hold no longer opens the Quick Menu (Start + Select still does).
- **Only a Menu button** (TrimUI Brick and the MagicX handhelds):
  - Their Menu button sends `KEY_BACK` (158), so it is their Back button (`"function": []`, `"fallback": "back"`).
  - It doubles as the function button exactly as Back does above: Menu + a button runs the hotkeys, holding it opens the Quick Menu or quits, and a tap is Back on release.
  - Being `BACK`, it is the 10 s recovery key too.
  - B is not Back on these devices.
- **A device with a function button but no Back button** (on Linux the RG ARC-D and ARC-S; no Android device known): holding the function button for 2 s goes Home ([above](#the-function-button-is-home)), and held for 10 s it is the recovery key. PhoneWindowManager adds the recovery when a device's entry has no Back.
- **On every device:** a hotkey combo, where one is chosen (it is off by default), does every hotkey and the 3 s quit, Start + Select opens the Quick Menu in Nano's menus, and Power held raises the Quick Menu over a game (on Linux only over one that Nano's overlay reaches, [docs/linux/overlay.md](docs/linux/overlay.md) 5.2).

### The Quick Menu stays reachable

Kiosk Mode (Quick Menu, `persist.gammaos.nano.kiosk`) changes only the ES-DE home: Start opens Applications instead of the ES-DE menu, Select does nothing in a game list, and Back at the platforms list opens no root menu. That leaves the Quick Menu, which the Anbernic button opens, as the way to every setting and out of Kiosk Mode. So:

- Turning Toolbox → *Anbernic Button Opens Quick Menu* off also turns Kiosk Mode off.
- Turning Kiosk Mode on also turns *Anbernic Button Opens Quick Menu* back on, rather than refusing: Kiosk Mode is turned on from the Quick Menu, and its design relies on the button to get back there.
- Nano treats Kiosk Mode as off while the button doesn't open the Quick Menu (`devkeys::kioskInEffect`), whatever the properties say, so an `adb setprop` or an old saved state can't lock the menus away either. Where the function button is `HOME`, the button always opens the Quick Menu, so Kiosk Mode is unaffected there.

Other routes to the Quick Menu in Nano's menus, which no setting turns off: Start + Select (Universal Hotkeys, *Hotkey Combo* and Controller Bindings only affect games), and the two-finger tap on the touchscreen (unless *Touch Input* is off). Over a game, Power held raises it and a long press of Back closes the game. When the game holds the GPU, the CPU Quick Menu takes the press instead ([below](#when-a-game-locks-up-the-graphics-the-cpu-quick-menu)). Universal Hotkeys off only removes the chords and the hold to quit; the Anbernic button still opens the Quick Menu.

### An emulator's own menu, and a mouse, on Linux

Android's Back opens an emulator's own menu; handhelds on the Linux build often have no Back button. So on Linux the Quick Menu has two rows Android does not (docs/linux/DECISIONS.md CU-ARCD-PAD-MENUS):

- **"<Emulator> Menu"**, after Power and Button Map, over PPSSPP, Flycast, ScummVM, Joey64 and SeedlessDS, with a game or opened from Applications: the Quick Menu closes, the game runs on, and half a second later the emulator's menu opens (its profile's `menu` action). L1 + R1 + Start + Select does the same without the Quick Menu. RetroArch has no row: those four buttons are its own, and **Applications → RetroArch** opens it without a game. Mupen64Plus and YabaSanshiro 2 have no menu to open there.
- **Controller → Mouse Mode**, over any game or app but the browser: the D-pad or the left stick moves a mouse pointer until it is turned off or the game ends. *Select + R1 held for 2 seconds* does the same without the menu. A short message says when it turns on or off. Needs *Controller Bindings*: with it off the row is not shown.

ScummVM needs neither on a handheld without sticks: the D-pad moves its own pointer there and A clicks. Games played with directions (Grim Fandango, Little Big Adventure, Full Throttle's bike fights and others) keep the D-pad for that; Mouse Mode is there for them.

### When a game locks up the graphics: the CPU Quick Menu

The Quick Menu is drawn by Nano's overlay with the GPU. A game or emulator that wedges the GPU (a hung shader, a driver bug) would leave the overlay waiting behind it, so `nano-rescue`, a small resident process that never touches the GPU, watches the overlay ([README, CPU Quick Menu](README.md#cpu-quick-menu)):

- **A press that gets no menu:** the function button (or Power held) asks for the Quick Menu as usual. If the overlay has drawn nothing 0.8 s later, or a GPU call of its own has been stuck for 0.75 s, or the overlay is dead, the **CPU Quick Menu** appears instead: a plain list drawn by the CPU, with the game frozen under it. Nothing extra to press.
- **A monitor or dock connecting or leaving is not a lock-up:** for 15 s after the dock, its DisplayPort mode or the monitor's link changes, and while Nano moves to another screen or rebuilds its picture, a frame or a press may wait up to 5 s for the screens to settle before the CPU Quick Menu takes over. A game that really holds the GPU then is still caught, 5 s after the frame began.
- **On the screen that shows, on top:** both Quick Menus draw above everything else (the CPU one above Nano's own). The CPU Quick Menu is on the main screen: the monitor while it is the main screen (Docked, or Dual Screen with the monitor as main), the Cube's screen otherwise (in Mirror the monitor shows it too); never on a screen that is switched off. If the screens switch while it is up (a monitor plugged in, the Cube's screen switched off), it moves to the one that shows within a quarter of a second. Nano's own Quick Menu follows the main screen the same way, except in Dual Screen over a game, where it is on the Cube's screen beside the game; the two always agree: while Nano's menu is up on the Cube's screen, the CPU Quick Menu opens there too, over it.
- **The function button held 2 s, when the system itself is stuck:** if system_server doesn't answer either (so no press raises anything), holding the function button on its own for 2 s opens the CPU Quick Menu. While system_server answers, the hold is still its own (the Quick Menu on release, Home after 3 s). On a device with no Back button the hold goes Home at the same 2 s, which closes the game; there a tap that nothing answers opens the CPU Quick Menu.
- **Keys:** Up and Down move, **A** chooses, **B**, Back or the function button resume the game. *Close Game* / *Close App* (the first row, when a game or app has focus; selected), *Restart* and *Power Off* each ask first, with **No** selected: Left/Right or Up/Down pick, A answers.
- **Blind close:** if SurfaceFlinger is stuck too, the menu can't appear, but it still takes keys with the same layout: **A, Right, A** closes the game (A opens *Close Game?*, Right picks Yes, A closes). A stray A, or A A, does nothing.
- After a close the overlay normally comes back by itself; if it is still stuck 5 s later, `nano-rescue` restarts it.
- **System Settings → CPU Quick Menu** (`persist.gammaos.nano.rescue.always`) On shows the CPU Quick Menu for every Quick Menu press, for testing it. The Applications view and the button map stay on the GPU.

### Adding a device

1. Find the function and Back buttons' codes:
   - `adb shell getevent -lp` gives the input devices and the codes each sends;
   - `adb shell getevent -l` shows a press;
   - the key layout (`/vendor/usr/keylayout/Vendor_XXXX_Product_YYYY.kl`, or `Generic.kl`) gives the Android keycode.
2. Find a property that identifies the device: `adb shell getprop ro.gammaos.device`, `ro.product.vendor.model`.
3. Add an entry to `mods/device-keys.json`, before any broader entry that would also match it. Say in `verified` where the codes come from.
4. To try it without a rebuild, push it to `/system/etc/gammaos/device_keys.json` (root, remounted system) and reboot. `logcat -s NanoDeviceKeys` and `logcat | grep "device keys"` show what Nano and PhoneWindowManager picked.

## Adding an emulator

1. Find its hotkey settings in the source: which actions exist, where they are stored, the format, and whether key events from the virtual keyboard (device id -1) are accepted.
2. Write a profile:
   - `actions` sends unused keys;
   - `provision` binds those keys in the emulator's file;
   - `menu` is the key that opens the emulator's own menu, read in its source. Never send Back where it leaves the game, asks to quit or reaches the game as a key: use the emulator's menu key, or `no_menu` with the reason. If the emulator's own Start or Select opens and closes the menu, name it in `own_button`;
   - `note` says anything a user should know.
3. Copy it to `/data/system/gammaos/hotkeys/`. The framework picks it up on the next hotkey; Nano binds the keys the next time it comes to the front. Then test it.
4. Ship it in `mods/hotkeys/`.

## Testing

On the device, for each emulator:

1. **Check the bindings:** start a game, return to Nano, then check that the emulator's file gained the bindings (`adb shell cat <file>`).
2. **Check each action:** try each chord. To tell a binding problem from a chord problem, inject the key directly:
   - a tap: `adb shell input keyevent KEYCODE_F2`;
   - a hold: `adb shell input keyevent --longpress KEYCODE_R`.
3. **Watch the log:** `adb logcat -s GammaHotkeys` shows each action, the profile and the driver, and Nano logs `hotkeys: bound keys in <file>`.
4. **Check the edge cases:**
   - Anbernic alone opens the Quick Menu on release;
   - Anbernic, or the hotkey combo, held 3 s quits; a key pressed during the hold cancels it;
   - on a device whose function button is `HOME` (KT-R1, ZPG A1, Pocket Micro): a tap opens the Quick Menu, a 3 s hold goes Home over a game (RetroArch saves first) and in Nano's menus, with Universal Hotkeys on and off, and with Toolbox's switch showing a fixed On;
   - Toolbox's switch off turns Kiosk Mode off, and Kiosk Mode on turns the switch back on;
   - the combo + R1 saves, and the combo released opens nothing in a game;
   - with Hotkey Combo never set: L3, R3, Start and Select reach the game as they are pressed, held and together too; L3 + R3 + R1 and Start + Select + R1 save nothing, and neither pair held 3 s quits; Anbernic + R1 saves;
   - with Hotkey Combo on L3 + R3: L3 + R3 + R1 saves, also with R3 pressed a second after L3; the game gets no L3, R3 or R1; L3 alone reaches the game as it is let go; Start + Select + R1 saves nothing and reaches the game; RetroArch's menu still opens with L1 + R1 + Start + Select; with L3 + R3 picked in RetroArch it opens on holding Start, and `retroarch.cfg` has `input_menu_toggle_gamepad_combo = "7"` until the combo goes back;
   - every hotkey acts as its button is let go, not at its press: Anbernic + R1 held for a while saves only on the release, and so does the combo + R1; Anbernic + Select, + Start and + the Button Map Button too, over a game and in Nano's menus;
   - RetroArch's menu opens and closes with L1 + R1 + Start + Select, in whatever order they are pressed: no state is saved or loaded, the game doesn't quit, and no button stays pressed in the game;
   - in each emulator of the table L1 + R1 + Start + Select opens its menu once, in several orders of pressing, as the first shoulder button is let go, and no button stays pressed in the game after the menu is closed;
   - Anbernic + an unmapped button does nothing;
   - the 10 s emergency hold still recovers, with Nano's overlay up too;
   - Anbernic + Back over an app opens nothing and, with Universal Hotkeys on, doesn't go back;
   - Anbernic + Select turns the shader off and on again, in Nano and in a game, and Power on its own sleeps;
   - Anbernic + Start opens Applications over a game, and Start, B or Anbernic + Start returns to the game;
   - one overlay at a time: with the Quick Menu up over a game, Anbernic + the Button Map Button and Anbernic + Start do nothing, and one close returns to the game; the same with Applications or the map up (the Anbernic button does nothing there);
   - Anbernic + the bottom button opens the button map over a game (the game keeps running, gets no input, and never sees the button) and in Nano's menus; Start + Select (or the hotkey combo) + the bottom button opens it in Nano's menus only; B, Start, the chord again or a tap outside closes it; with Universal Hotkeys off it still works; on Android Games (the system and a game) and Settings it does nothing (`logcat | grep buttonmap:` shows what Nano resolved);
   - rewind released when the Quick Menu opens.
   - next disc, with a two- or three-disc PlayStation game in an `.m3u` (Beetle PSX HW): starting it asks which disc, with the last one played selected, and A starts it; after a start from Nano, `retroarch.cfg` has `input_disk_eject_toggle = "pageup"` and `input_disk_next = "pagedown"`, and the `.m3u`'s folder has `<name>.ldci` with the chosen disc's index; Anbernic + left in the game shows RetroArch's tray open, disc 2 selected and tray closed messages, and the game sees the new disc at its "insert disc 2" screen; on the last disc Anbernic + left stays on it (no change to disc 1) and RetroArch shows the disc number; to tell a binding problem from a chord problem, `adb shell input keyevent KEYCODE_PAGE_UP`, then `KEYCODE_PAGE_DOWN`, then `KEYCODE_PAGE_UP`; with ABXY Swap on, the chord is still the left button; with Disc Swap Button Off, Anbernic + left does nothing; in Dual Screen mode Anbernic + top is still Switch Screen; in Flycast (a Dreamcast `.m3u`) the chosen disc starts and Emulator Support lists Disc Swap under Not available; Quick Resume and Recently Played's text list start without asking.
   - chords act on the press: hold Anbernic, press R1 and keep it down; the save happens (and RetroArch shows its message) before R1 is let go. The same for Anbernic + the bottom button (the map shows while it is held) and the combo + R1. To time it: `adb shell getevent -lt` beside `adb logcat -v monotonic -s GammaHotkeys WindowManager GammaOSNano` (both in seconds since boot); the R1 `DOWN` and the `save_state -> ...` line should be a few ms apart, and Nano's `overlay: button map ready N ms after the raise began` within about 200 ms of the button map button's `DOWN` (`GammaOS Nano: Anbernic+South -> overlay button map`).
   - Back acts on release: in an app (Settings, a browser) a tap goes back once when let go, a long press runs the exit, and Back held while Volume is pressed never goes back. In Nano's menus Back goes back on release and never repeats while held.
