# Player slots: design

Status: implementation in progress on PR #145 (not merged into nano-144), 2026-12-20, after three adversarial review rounds. Landed in this branch: phase 1 planner core + shared cases and the PadSlots core (identity/gate/merger/strict players.txt parsing) in the AOSP patch, host-tested (planner, PadSlots, and the shipped players.txt fed through the C++ parser); the per-emulator provisioning rules (mods/hotkeys/*.json, players.txt, RetroArch autoconfig, Joey64 first-run hook) and NanoHotkeys' engine for them in the patch (onceIfDefault, ini_section, json_players, json_slots, ${flycast}, ${ra_autoconfig} as the single app-data autoconfig folder, fail-closed unknown rules; host-fixture tested where NanoJson is available, not device-verified); M64Plus FZ inject_device (injected keys addressed to Thimsy Player 1) in ThimsyHotkeyController. Phase 2 EventHub numbering and phase 3 gammapad wiring are now implemented in the AOSP patch (slot devices, players.txt, merger/gate, per-slot FF, identify/Vibrate, slots file/commands, property-wait thread, lifecycle/standby, restart seen lines, companion grabs, SELinux §7.8.1, built-in detection §5.10 with built_in_pad in mods/device-keys.json, assign refused for the built-in), host-tested for the pure logic (PadSlots, ThimsySlot T-E1..T-E4, profile selection) but NOT AOSP-build- or device-verified: no AOSP tree was available, so BASE-file hunks (EventHub, GamepadManager and friends) are context-anchored from the patch/design and may need fixups at first build; known wiring gaps are listed in the phase 2-3 commit. NOT landed, honestly: phase 4 player-1 menu/hotkey filters (only inject_device above), phase 5 External Controllers screen, phase 6 Nano readers/runners/settings/defaults and the merge-key copy-over migration (the planner's mergeOn already falls back to the old key while the new one is unset, section 14) - including Q1/Q2: Controller Enable on-by-default-where-unset and keeping a stored Off are decided but deferred to phase 6, with the section 24 check whether any image/settings screen stored enable=0/false by writing its own default still owed. Phase 7 is partial: provisioning only; Q12's per-game RetroArch multitap table (core adapter device ids/options and libretro-database users coverage, section 24) and Nano's multitap writer are deferred (the generator is deterministic; shipped adapters are unfilled and it refuses them). Phase 8 is partial/deferred: Dolphin provisioning only; profiles/GameSettings invariant, slots56 Device-line migration, and patch 0004 are deferred - 0004 is out of tools/dolphin/patches/series, the shipped pin stays thimsy3, and it was not verified against the pinned source (its guessed APIs do not match it). Phase 9 likewise: YabaSanshiro 2 prefs provisioning only; patch 0012 deferred out of series, shipped pin stays thimsy7, unverified against the pinned source. Phase 10 Linux padd, phase 11 final docs, and phase 12 device pass are owed; no AOSP, Dolphin or YabaSanshiro 2 build is verified. Original status: design only, 2026-12-20, branch `padmerge56` (from `nano-144` 1db06f9f). Owner item owner56-1 (`OWNER_DECISIONS_45.md`). **Every question the design raised before review is decided:** the owner answered all 19 on 2026-12-20 with "Go with the recommended for all 19 questions." (section 23 records each decision; Q1/Q2/Q12 above are decided-but-deferred implementation, not open questions.) The single review round the owner asked for has run (section 25); its fixes are applied throughout, and the three things it raised for the owner were decided on 2026-12-20 (section 23.1 req 13, section 23.3). **Nothing is open.**
Status: implementation in progress on PR #145 (not merged into nano-144), 2026-12-20, after three adversarial review rounds. Landed in this branch: phase 1 planner core + shared cases and the PadSlots core (identity/gate/merger/strict players.txt parsing) in the AOSP patch, host-tested (planner, PadSlots, and the shipped players.txt fed through the C++ parser); the per-emulator provisioning rules (mods/hotkeys/*.json, players.txt, RetroArch autoconfig, Joey64 first-run hook) and NanoHotkeys' engine for them in the patch (onceIfDefault, ini_section, json_players, json_slots, ${flycast}, ${ra_autoconfig} as the single app-data autoconfig folder, fail-closed unknown rules; host-fixture tested where NanoJson is available, not device-verified); M64Plus FZ inject_device (injected keys addressed to Thimsy Player 1) in ThimsyHotkeyController; phase 5 External Controllers screen on Android (EXT_PADS/EXT_PAD_PICK, Merge Controllers, built-in row, Player Number picker, Left/Right settle, Y Vibrate via menuYAction/BTN_WEST, row lights in XMB/DSi/Minima including built-in/player 1, XMB pill touch target, identify mode, frame-tick rule; shared rule in NanoExtPads.h host-tested, Android ExternalPads over the section 7.8 slots file/properties, strings via trDyn with identity catalogue entries in all 21 locales - not yet translated; the Settings-tree/Gamepad Settings entry into the same screen is not wired, the Quick Menu entry is); phase 11 docs (README/HOTKEYS controller sections and status notes, controller_layout_plan.md cleanup, release notes completed, ARMSX2 request drafted in docs/armsx2-ignore-extra-controllers.md, not posted). NOT landed, honestly: phase 2 EventHub numbering, phase 3 gammapad wiring (it does not create slot devices, publish the slots file, answer identify/vibrate, or read players.txt yet, so the phase 5 screen cannot list controllers end-to-end), phase 4 player-1 menu/hotkey filters (only inject_device above), phase 6 Nano readers/runners/settings/defaults and the merge-key copy-over migration (the planner's mergeOn already falls back to the old key while the new one is unset, section 14) - including Q1/Q2: Controller Enable on-by-default-where-unset and keeping a stored Off are decided but deferred to phase 6, with the section 24 check whether any image/settings screen stored enable=0/false by writing its own default still owed. Phase 7 is partial: provisioning only; Q12's per-game RetroArch multitap table (core adapter device ids/options and libretro-database users coverage, section 24) and Nano's multitap writer are deferred (the generator is deterministic; shipped adapters are unfilled and it refuses them). Phase 8 is partial/deferred: Dolphin provisioning only; profiles/GameSettings invariant, slots56 Device-line migration, and patch 0004 are deferred - 0004 is out of tools/dolphin/patches/series, the shipped pin stays thimsy3, and it was not verified against the pinned source (its guessed APIs do not match it). Phase 9 likewise: YabaSanshiro 2 prefs provisioning only; patch 0012 deferred out of series, shipped pin stays thimsy7, unverified against the pinned source. Phase 10 Linux padd and phase 12 device pass are owed; no AOSP, Dolphin or YabaSanshiro 2 build is verified. Original status: design only, 2026-12-20, branch `padmerge56` (from `nano-144` 1db06f9f). Owner item owner56-1 (`OWNER_DECISIONS_45.md`). **Every question the design raised before review is decided:** the owner answered all 19 on 2026-12-20 with "Go with the recommended for all 19 questions." (section 23 records each decision; Q1/Q2/Q12 above are decided-but-deferred implementation, not open questions.) The single review round the owner asked for has run (section 25); its fixes are applied throughout, and the three things it raised for the owner were decided on 2026-12-20 (section 23.1 req 13, section 23.3). **Nothing is open.**

This doc replaces `controller_layout_plan.md` §17 (now a pointer here). Where they disagree it also overrides that plan's Merge On/Off meanings (§0, §2.2, §3.1, §6.6, §8, §9), §16's "ABXY Swap controls menus only", and the earlier rule "ABXY Swap swaps every pad". On the Linux branch it replaces OA-77's "a number another controller holds is swapped" and OA-69 Q14's ABXY Swap on every pad (§19).

---

## 0. Overview in plain words

Today Thimsy's gamepad service, **gammapad**, takes every controller (the handheld's own buttons and any USB or Bluetooth pad) and feeds them all into **one** virtual Xbox controller. Every game sees one controller, so everybody is player 1.

After this change gammapad shows games **one virtual controller per player**, named "Thimsy Player 1", "Thimsy Player 2" … up to "Thimsy Player 16". Each real controller is plugged, inside gammapad, into one of those players:

- **Merge Controllers On (the default):** the first controller you connect plays as player 1 together with the handheld's own buttons. The next is player 2, then 3, and so on.
- **Merge Controllers Off:** the handheld's own buttons are player 1 alone. The first controller you connect is player 2, the next player 3, and so on.
- **The handheld's own buttons are always player 1** (owner, 2026-12-20: "The built-in controller is always player 1."), in both Merge modes, whatever else happens: they cannot be given another number, and no setting, reconnection or restart moves them. So there is always a player 1 who can open the Quick Menu, and every handheld Thimsy supports has built-in controls (§5.10).
- **A new controller always takes the lowest free number.** If player 2 leaves and a new controller arrives, it becomes player 2. Nobody else is ever renumbered on their own.
- **A controller that drops and comes back** (a Bluetooth hiccup, the handheld waking from sleep) gets its **old number back if that number is still free**, so after sleep everyone is where they were, whatever order the pads wake up in. If someone took the number meanwhile, it takes the lowest free one. A number you set **by hand** is kept until the handheld restarts: it survives a disconnect and sleep, and the controller returns to it even if another controller has it (they then share it). A restart starts every number fresh.
- **A 17th controller waits**, silent, until a number frees up; player 1 can give it a number by hand.
- **Quick Menu > Controller > External Controllers** lists every connected controller with its player number. To find out which controller is which, player 1 moves to a controller's row and presses the screen's dedicated **Vibrate** button (Nano's Y button, shown as "Vibrate" in the screen's button prompt); that controller, and only that one, buzzes. **A button pressed on any controller lights that controller's own row for a second** (owner: "The controller can press a button and that row will light up, letting you know which controller it is."), whoever holds it: player 1's controllers (the handheld's own buttons light the "Built-in controls" row), players 2 to 16 and a waiting 17th pad alike. This is the fallback for a controller without a vibration motor. Player 1 drives this screen alone: player 1's press lights its row **and** moves the menu as usual; a press on a player 2, 3 … controller only lights its row, never moves the menu and never makes anything vibrate. A controller without a motor shows no Vibrate prompt on its row and says "No vibration motor". You can give any external controller any number from 1 to 16, and two controllers may share a number (both then play as that player). The "Built-in controls" row only shows that they are player 1: it has no number picker.

Because "Thimsy Player 2" is always the same virtual device with the same name and the same Android identity, **each emulator is told once** "port 2 is Thimsy Player 2", in its own settings file, and never again. Dolphin's INI, RetroArch's config and the rest stop changing when controllers come and go; only gammapad decides who is player 2 right now.

**Player 1 owns the system.** Only player 1 (the handheld's own buttons, the merged controller, and any controller you set to player 1 by hand) can move through Thimsy's menus, the Quick Menu, ES-DE and Android's screens, and only player 1 can use **Thimsy's** hotkeys: the Quick Menu chord, the 3 s Back hold, the Universal Hotkeys (save, load, fast forward…), and every other Thimsy chord. **ABXY Swap applies to player 1 only**; players 2 to 16 always get their buttons by position.

**The emulators' own hotkey setup does not change** (owner, 2026-12-20: "Don't change the hotkey setup for emulators."). Every emulator-side hotkey bind and menu button stays exactly as Thimsy ships it today: RetroArch's menu combo (L3 + R3, or hold Start), its Select hotkeys, Joey64's hotkey button, Flycast's Select for its menu, M64Plus FZ's "Thimsy" profile binds, Dolphin's `Hotkeys.ini`. Thimsy only binds each emulator's **players** to the player devices. Which controllers can reach an emulator's own hotkeys then follows from how that emulator reads them: some read only player 1's port (RetroArch's Select hotkeys), some answer every controller as they do today (RetroArch's menu combo, Joey64's hotkey button, Flycast's Select). One side effect is stated plainly: Back and Guide (PS, Home) are system keys and come only from player 1 (§7.5), so a player 2 cannot open an emulator menu that sits on Back or Guide (Joey64's pause menu, hakuX's and YabaSanshiro 2's menus, Dolphin's). That includes the Back that Android itself makes out of a B or Select an app leaves unhandled (Android's fallback key, §11): from players 2 to 16 it is dropped too, so player 2's B can never close an Android game. The owner confirmed it: "Yes, keep blocking them." (§23, settled: Back/Guide).

**What the owner decided on the design's 19 questions** (all as recommended, 2026-12-20; §23 has each one in full):

- **Controller Enable is on by default** (players, Merge and External Controllers need it): on a new install, and on any install where nobody ever stored a value. Someone who turned it off keeps it off: Thimsy does not switch it back on for them. With it off there are no player numbers, and **every controller** can use the menus and Thimsy's hotkeys, exactly as today, so nobody can be locked out.
- **The virtual controller's identity is fixed:** "Thimsy Player N", 045e:0b13. The "Virtual Device Name" row, the VID/PID fields and the Xbox 360 preset are removed (a preset user's stick calibration is carried over). An **Android input patch** (EventHub) gives "Thimsy Player N" controller number N and a fixed Android id, so every emulator binds its players once, for good.
- **Dolphin Wii:** no Dolphin patch (owner, 2026-12-20, superseding Q5): Wii Remotes 2-4 are bound to their slots and stay connected, sending nothing, while their controller is absent; GameCube ports do come and go with their controllers. Section 15.3 states the limit plainly.
- **Joey64** (the default N64 emulator): players 1-4 are bound to Thimsy Players 1-4, and four players stay connected (idle when nobody holds them) while Joey64 runs, so it never pauses with "controller isn't connected".
- **M64Plus FZ:** players 2-4 are plugged in when the game launches, for the controllers present then; a controller that joins mid-game plays from the next launch.
- **ARMSX2:** with its Multitap off (its default) controllers 3-8 play as player 1; that is ARMSX2's own rule and it is accepted. For 3 or more players you turn Multitap on for that game in ARMSX2. Thimsy also asks ARMSX2 upstream for an "ignore extra controllers" option.
- **RetroArch systems that need a multitap** for 3+ players (SNES, PlayStation, Saturn, Genesis, NES, PC Engine): Thimsy ships a per-game table built from libretro's database and writes each 3+ player game's multitap setting once, never touching your own per-game files.
- **YabaSanshiro 2** is patched so player 2 can join mid-game and any other controller does nothing in it.
- **Flycast:** its ports 2-4 always look plugged in (Flycast has no presence rule and Thimsy does not build it); Dreamcast games ignore idle controllers, so this is accepted.
- **ES-DE launches** do not go through Nano, so Thimsy learns of them as the app starts; accepted (only Joey64's idle players depend on the timing, and ES-DE's N64 default is M64Plus FZ).
- **Single-player emulators** (PPSSPP, Azahar, the DS emulators, ScummVM, Shattered Pixel Dungeon) and **Vita3K** take **player 1 only**. To play together on one character, set both controllers to Player 1. Vita3K's PSTV-mode multiplayer is given up for this.
- **While player 1 has the Quick Menu open over a game,** the game gets nobody's input, as today (the game keeps running).

Nothing here costs anything per frame: the routing is one array index per button press, done when the press happens.

---

## 1. The owner's requirements

### 1.1 owner56-1, verbatim (2026-12-20)

1. "With merge control enabled, the first connected controller merges with the internal control for player 1. Every controller connected after that is players 2 through N. With merge controller off, the first connected controller is player 2, and every controller after is players 3 through N, with the internal controller being player 1. Merge controls should be enabled by default."
2. "For an emulator like Dolphin, I want to be able to configure controllers for players 1 through 4, the button mappings once, and I don't want the order of the controllers to matter after that. So if there is 2 controllers enabled, I want players 1 and player 2 to automatically work with a static Dolphin configuration. And then 3 controllers enabled, players 1 through 3. I don't want to have to reassign the button maps every time or configure the Dolphin menu. And I don't want the Dolphin INI to change. I want Thimsy to handle the assignment."
3. "I want this setup to work for all of the emulators you support. I want every emulator to see the same pads when 1, 2, 3, 4, or any number of controllers are connected."
4. "Let's write a design doc and review it several times and go over any open questions on a new branch for the Nano 144 branch." Then: "Finish implementing the design document and commit it to the new branch that you created, but don't start any implementation." "Only a single round of reviews on the design doc is necessary." "Perform the review after answering all of the open questions, not before."
5. "The ABXY swap only applies to player 1."
6. "Allow up to 16 virtual controllers."
7. "In the controller section of the quick menu, there will be an external controller subsection. It will list all of the connected controllers and what their player position is, 1, 2, 3, 4, 5. In that menu, you can hit a button on a controller, which will cause the controller to vibrate, so you know which controller it is. And you can also reassign that controller's number. It's possible for the reassigned controllers to overlap. So you could have 2 controllers as player 3, for example. But by default, they will pick the next available open position with a preference for the lowest number. So for example, if player 2 disconnects and a new controller is connected, it will prefer player 2 rather than a lower number."
8. "Only player 1 can control any of the menus. So that includes the quick menu, the nano menu. If the merge setting is checked, then the merged controller can also control the menus, as can any player that is manually assigned to player 1. But players 2 through N cannot control the menus."
9. "All of the hotkeys also belong to player 1."
10. "Don't change the hotkey setup for emulators." (2026-12-20, after the first draft of this doc had turned some emulator binds off.)
11. "The external pad menu should have a dedicated button for vibrating the controller. It should be controlled by player 1." (2026-12-20, recorded at the end of `OWNER_DECISIONS_45.md`.)
12. "If a controller has a button pressed in the external controllers menu, that button will light up. This can be used as a fallback if no vibration is supported for the controller. The controller can press a button and that row will light up, letting you know which controller it is." (2026-12-20, recorded at the end of `OWNER_DECISIONS_45.md`.)
13. "The built-in controller is always player 1." (2026-12-20, the answer to the review's question on a device with no built-in pad, §23.3's old item 2; recorded at the end of `OWNER_DECISIONS_45.md`.)

### 1.2 How this doc reads them

| Req | Reading used in this doc | Where |
|---|---|---|
| 1 | Merge On: built-in + first external = player 1; later externals 2..N. Merge Off: built-in alone = player 1; externals 2..N. Default On. All of this needs Controller Enable, which is on by default wherever no value is stored, so on every new install (owner decision Q1); a stored Off is the user's and is kept (Q2). | §5.2, §14 |
| 2 | Each emulator binds port N to "Thimsy Player N" once, statically; the binding never changes. Who is player N is gammapad's job. The binding holds for good because the slot identity is fixed (Q3) and the EventHub patch gives slot N controller number N and a fixed descriptor (Q4). "2 controllers → players 1 and 2" holds for controllers connected fresh; after a departure a gap can remain (req 7 forbids renumbering), and the user closes it by reassigning. | §5, §6, §15, §16 |
| 3 | The same 16 player devices reach every emulator; each emulator's own maximum and what happens above it is stated per emulator, with the owner's decisions for each (Dolphin Wii patch Q5, Joey64 standby Q9, M64Plus FZ at launch Q10, ARMSX2's fold accepted Q11, the RetroArch multitap table Q12, the YabaSanshiro 2 patch Q13, Flycast's always-plugged ports accepted Q14, ES-DE's best-effort session start Q15, single-player apps at player 1 only Q16, Vita3K at 1 player Q17). | §15 |
| 5 | ABXY Swap acts on the pads routed to player 1 only. Players 2-16 always by position. Replaces "ABXY Swap swaps every pad" (test 37). | §7.3 |
| 6 | 16 player slots ("Thimsy Player 1".."16"). A 17th controller waits, silent, until a number frees up (owner decision Q8). Per emulator: slots above its own maximum do nothing in it. | §5.7, §6, §15 |
| 7 | A new controller takes the **lowest free** number; nobody else is renumbered (replaces the earlier "reserve, then compact at the next launch"). A controller that **comes back** in the same boot (Bluetooth drop, sleep) takes its old number if it is still free, else the lowest free (owner decision Q7); a number set **by hand** is kept until the handheld restarts, and the returning controller takes it even if taken, sharing it (Q6). Manual reassignment may put several controllers on one number; they merge into that player. "That controller" is an external controller: the built-in controls are never reassigned (req 13). Any number 1..16 may be chosen by hand for an external controller in both Merge modes, Player 1 included: with Merge Off the controller then shares player 1 with the built-in controls (req 7 allows any number and overlap; req 8 names "any player that is manually assigned to player 1"). The part "you can hit a button on a controller, which will cause the controller to vibrate" is replaced by req 11: the controller vibrates when player 1 presses the screen's Vibrate button on its row, not when a button on the controller itself is pressed. | §5, §10 |
| 8 | Menus = Nano (every theme, Settings tree), Quick Menu (GPU and CPU), the overlay, the OSK, Button Map, setup wizard, ES-DE home, Android's own screens (Settings, launcher, system UI, the permission prompts, the file picker, the package installer). Player 1 = every controller routed to slot 1. A game Nano itself runs (Quick Resume's LibretroRunner, DrasticRunner) is a game, not a menu (§8.1). An emulator's **own** menu inside its app (Dolphin's, Joey64's pause menu, M64Plus FZ's) is the one place this design cannot keep players 2..N out once player 1 has opened it; it is put to the owner (§23.3 item 1). With Controller Enable off there are no players, and every controller uses the menus and Thimsy's hotkeys, as today (owner decision Q18). While player 1 has the Quick Menu open over a game, the game gets nobody's input, as today (Q19). On the External Controllers screen a press on a player 2..N (or waiting) controller only **lights that controller's row** for 1 s (req 12): it never navigates, never moves the cursor and never vibrates anything (req 11). A press on one of player 1's controllers lights its row too and navigates as usual. | §8, §10 |
| 9 | Read together with req 10: **Thimsy's own** hotkeys and chords work only from player 1: the Universal Hotkeys (PhoneWindowManager's chord detector and `ThimsyHotkeyController`'s injected keys), the Quick Menu chord, the 3 s Back hold, the 10 s recovery hold, every Thimsy chord (shader, Applications, button map, Switch Screen, disc), Nano's and drastic-nano's chord trackers, and gammapad's trigger chords, combos, press actions and mode toggles. Req 9 does **not** reach into the emulators' own binds (req 10). | §9.1, §11, §12 |
| 10 | Every emulator-side hotkey bind and menu shortcut stays exactly as Thimsy ships it today: RetroArch's `input_menu_toggle_gamepad_combo` and Nano's existing 2 ↔ 7 move of it, RetroArch's Select hotkeys and the autoconfig's menu/hotkey binds the virtual pad has today, Joey64's hotkey button, Flycast's Select = menu, M64Plus FZ's "Thimsy" profile with its function binds, Dolphin's `Hotkeys.ini`, ARMSX2's, Azahar's, WatermelonDS's and every other app's binds. Thimsy writes only **player** bindings (which device is port N) and the few non-hotkey settings they need (§15: device types, reservations, Joey64's new-controller card). Who can reach an emulator's own binds follows from that emulator's own rules (some read player 1's port only, some read every controller, as today). Back and Guide are system keys under req 8 and come only from player 1 (§7.5 rule 1), so emulator menus on Back or Guide open only for player 1: a side effect the owner confirmed ("Yes, keep blocking them.", §23, settled: Back/Guide). | §0, §9.2, §15 |
| 11 | "The external pad menu" = Quick Menu > Controller > External Controllers (the same screen from Gamepad Settings and the Settings tree). "A dedicated button" = the screen's **Vibrate** action on **Nano's Y button** (`BTN_WEST`), Nano's existing per-screen contextual button with its own prompt in every theme (`menuYAction`, `nano/NanoMenuPS3Folder.cpp:193-212`; §10.4). It works on every external controller's row (the merged pad, a hand-set player 1, players 2..16 and waiting pads) and in that controller's Player Number picker. "Controlled by player 1" = only a press from player 1 (slot 1's devices, touch on the touch screen) triggers it; players 2..16 cannot vibrate any controller, their own included. A controller with no motor shows no Vibrate prompt and the note "No vibration motor". Nano asks gammapad to buzz one physical controller through a new command property, `sys.gammaos.gamepad.vibrate` (§7.7, §7.8). Replaces the earlier vibrate-on-press: a press on a controller no longer buzzes it (it lights its row instead, req 12). | §0, §7.7, §7.8, §10 |
| 12 | "The external controllers menu" = the same External Controllers screen (the list and its Player Number picker). "A controller" = **every** controller the screen shows, whoever plays it: player 1's (the built-in pad, the merged pad, a controller set to Player 1 by hand), players 2..16 and waiting pads. "That button will light up … that row will light up" = the pressed controller's **own row** lights for 1 s (the **row light**: a light dot before the name and a half-strength tint, §10.2); "that button" is read as "that controller's entry on the screen", since the screen shows rows, not buttons. **The built-in pad is included:** the screen has a "Built-in controls" row (§10.2's mockup), so a press on the handheld's own buttons lights that row; the row stays information only (the cursor can rest on it to show its description, but A, Y and Left/Right do nothing there; no Vibrate). "A button" = one rule for every controller: a face button, a shoulder, a trigger, Start, Select, a stick click, Guide (PS, Home) **or a D-pad direction** lights the row; stick movement never does (an analog stick drifts and sweeps through many values on one push, so a resting or brushed stick must never light a row); the handheld's key-only keys (the function button, volume, power) do not count (they are system keys, not pad buttons). "Fallback if no vibration is supported" = it works on every controller, with or without a motor, and is the way to find one without (the row description says so, §10.3). For **player 1's** controllers the same press **also** drives the screen as usual (Up/Down move, A opens, B goes back, Y = Vibrate, req 11); for **players 2..16 and waiting pads** it only lights the row (req 8, req 11). The row light is separate from the cursor highlight: when player 1 presses Y on another controller's row, player 1's own row lights (the press) and the target row lights too on `ok` (the buzz); this is expected (§10.4). gammapad reports presses of every external member and the built-in pad while the screen is open (`sys.gammaos.gamepad.pressed`, rate limit 250 ms per member, §7.8). Resolves the earlier gap "two motorless controllers on player 1 cannot be told apart": each one's press lights its own row. | §0, §7.8, §10.2, §10.4, §10.5 |
| 13 | "The built-in controller" = the handheld's own controls: the device profile's built-in pad and its key-only companions (the function button, gpio-keys), one member (§2, §5.9). "Always player 1" = the built-in controls are **always in slot 1, in Merge On and Merge Off, and can never be given another number**. Nothing moves them: not a manual reassignment (the External Controllers "Built-in controls" row stays information only, with no Player Number picker and no Left/Right; gammapad and `PlayerPlan` refuse an `assign` naming the built-in member), not the Merge toggle (it moves only external controllers), not Automatic (offered only in an external controller's picker), not a remembered number (the built-in member is never remembered and never waits; whenever it arrives, at boot, after a gammapad restart or a reload, it joins slot 1 directly), not Controller Enable off and on (off: there are no players at all, Q18; on: the first plan puts the built-in controls in slot 1 before any external controller). So **slot 1 always exists and always has a member** while gammapad runs, and player 1 can always open the Quick Menu and hold Back (the standing rules, §1.3). **Every device Thimsy supports has built-in controls:** every profile in `mods/device-keys.json` and every in-scope device of `multi_device_plan.md` §2 is a handheld with its own pad; none is a TV box or a dock-only device (§5.10). So the design has no rule for "slot 1 is empty": the review's empty-slot-1 rule (`p1_open`) is removed, and only a short defensive note remains, for a profile whose built-in pad is not found (§5.10). Answers §23.3's old item 2 (§23.1). | §0, §2, §5.1-§5.6, §5.10, §10.2, §10.5, §19 |

Beyond requirements 1-13, the design raised 19 questions. The owner answered all of them on 2026-12-20: "Go with the recommended for all 19 questions." §23 records each one as an **owner decision** (Q1-Q19, numbers kept), and every section states the decided behaviour as the design, not as an option. Where a section says "(Q n)" it points to that decision in §23.

### 1.3 Standing owner rules this design keeps

- The Quick Menu is always reachable (by player 1).
- A 3 s Back hold always returns to Nano (by player 1).
- (New with req 13.) The built-in controls are always player 1, so the two rules above always have someone to hold them.
- All pads by position; ABXY Swap on player 1 only (req 5); controls identical on Android and Linux.
- No performance regressions: no added per-frame cost; must suit the H700.
- Never overwrite user choices.
- The Dual Screen overlay never pauses the game, and the pad never has focus on the secondary screen.
- A unit test for each concrete case.
- Android and Linux behave the same.

### 1.4 Earlier owner decisions this builds on (Linux branch, both builds)

These are recorded in `docs/linux/DECISIONS.md` on branch `linux-next` (worktree `C:/Users/krist/code/thimsy-os-linux-wt/linux-next`, 6355ac24) and apply to both builds (OA-72):

- **OA-76 Q1:** "only the first controller is player 1 along with the built in controls. The rest are players 2 - N."
- **OA-77 (2026-12-06, `DECISIONS.md:1479`):** numbers assigned once, kept until the controller disconnects, nobody renumbered; an External Controllers sub-section of Quick Menu > Controller lists the controllers and reassigns numbers; Merge Controllers applies in every display mode (handheld, Docked, Dual Screen, Mirror); the Merge toggle lives in that sub-section and in Settings; the Merge toggle's own moves (below, §5.6).
- Linux already implements this as `nano/NanoPadMerge.h` (`padmerge::PlayerPlan`, header-only, shared with gammapad by design, `NanoPadMerge.h:1-38`, `:98-160`) and the External Controllers screen in `nano/NanoMenuPS3Menu.cpp:2131-2340` (linux-next). Android's nano-144 has neither file yet; the Android screen shows "Controller list not available yet" until gammapad lists its pads (`NanoMenuPS3Menu.cpp:2203`, linux-next).

**What owner56-1 changes in OA-77:** a number another controller holds is **shared** (overlap), not swapped; the maximum is 16, not 8 (`NanoPadMerge.h` `kMaxPlayers = 8`); ABXY Swap is player 1's only; menus and Thimsy's hotkeys are player 1's only (the emulators' own hotkey binds stay as shipped, req 10). Everything else in OA-77 stands.

---

## 2. Glossary

| Term | Meaning |
|---|---|
| **Built-in pad** (built-in controls) | The handheld's own controls: on the RG Cube the `retrogame_joypad` node (484b:1101) and its key-only companions (gpio-keys, the function button), tracked as one member. Decided by the device profile, not by bus (§5.9). **Always player 1, in both Merge modes; never given another number** (req 13): it is in slot 1 from the first plan, is never remembered, never waits and cannot be reassigned. Every supported device has one (§5.10). |
| **External pad** (external controller) | Any other gamepad gammapad grabs: USB, Bluetooth, a 2.4 GHz dongle. |
| **Controller key** | How gammapad recognises the same physical controller again: its `uniq` (the Bluetooth address) when not empty, otherwise vid:pid:name plus the USB path prefix (§5.4). |
| **Member** | A physical controller (one or more evdev nodes with one controller key) as gammapad tracks it. Each member gets a **member id**, a number never reused while gammapad runs. |
| **Companion node** | An evdev node of an external member that is not its pad node and that gammapad's grab test does not take: the Xbox pad's "Consumer Control" node (Share as KEY_RECORD, sometimes AC Back / AC Home), the DualSense's touchpad and motion nodes. Same controller key as the member. Left to Android while its member is player 1; grabbed and silenced while its member is player 2..16 or waiting (§5.9). |
| **Slot** / **player slot** | One virtual controller gammapad creates, "Thimsy Player N", N = 1..16. Player N in every game is slot N. |
| **Player N** | Slot N, and every member routed into it. "Player 1" = slot 1 = the built-in pad (always, req 13) + the merged external + any external set to player 1 by hand. |
| **Merge** (Merge Controllers) | The setting that decides whether the first external joins slot 1 (On, default) or starts at slot 2 (Off). It never moves the built-in pad, which is player 1 either way. |
| **Merged pad** | Under Merge On, the external that joined slot 1 automatically. |
| **Manual** (hand-set) | An external member whose number was chosen in External Controllers. It keeps that number until the handheld restarts, across disconnects and sleep (Q6), and can share it (overlap). Automatic in the picker drops the mark. The built-in pad is never manual: it cannot be reassigned (req 13). |
| **Remembered number** | The number an external controller key last had in this boot, kept by `PlayerPlan` after the controller leaves, with its manual mark (§5.4). A returning controller takes it back: an automatic one only if it is free (Q7), a hand-set one even if taken, sharing it (Q6). A new boot forgets every remembered number. The built-in pad has none: it always rejoins slot 1 (req 13). |
| **Overlap** / **shared player** | Two or more members in one slot. Their buttons are OR-ed, their sticks last-mover-wins, as the built-in pad and the merged pad already are today. |
| **Free number** | For an external controller: a slot 2..16 with no member (an idle or standby slot counts as free), or slot 1 under Merge On while slot 1 has no external member (the built-in pad is always there, so slot 1 never counts as having no member). Under Merge Off slot 1 is never free for an automatic external. (The one exception, a profile whose built-in pad is not found, is §5.10's defensive note.) |
| **Waiting** pad | A 17th (or later) controller while all 16 numbers are taken (Q8). Grabbed, silent, listed in External Controllers as "Waiting"; takes the first number that frees up. |
| **Vibrate** (the Vibrate button) | External Controllers' dedicated action (req 11): player 1 presses Nano's Y button (`BTN_WEST`) on a controller's row, or in its Player Number picker, and that one physical controller buzzes once. Prompted as "Vibrate" with the Y glyph in each theme's button prompt. Only player 1 can trigger it (§10.4). |
| **Identify mode** | gammapad's state while External Controllers (the list or its picker) is open (`sys.gammaos.gamepad.identify` on): gammapad accepts Vibrate requests and reports a button press from **every** member, player 1's (the built-in pad included) and every other, so that controller's row lights up (§7.7, §7.8, §10.4). Off everywhere else. |
| **Row light** | A 1 s mark on a controller's row in External Controllers (req 12): a light dot before the controller's name and the row tinted at half the theme's focus strength (§10.2). It comes on when a button is pressed on that controller, whoever plays it (player 1's controllers, the built-in row included, players 2..16, waiting pads), and when a Vibrate buzz plays on it (`vibrated ok`). It is **not** the cursor: it never moves the cursor and is drawn differently from the cursor highlight, and several rows can be lit at once. |
| **Idle slot** | A slot device that exists with no member: kept open during a game after its last member left, so emulators keep their binding (§7.9). |
| **Standby slot** | An idle slot created for a whole session because the app needs every bound player present (Joey64, §15.7). |
| **Source stage** | Per member, gammapad's first transform: positional normalisation, ABXY Swap (player 1 only), calibration (built-in only), the user's remaps. |
| **Slot stage** (merger) | Per slot, combines its members: OR of buttons, last mover for axes, the source tag. |
| **Session** | From a game coming to the front (or a Nano runner starting) until no game is in front and none is suspended, or until a session starts for another package (§7.9). Idle slots are removed and standby slots created at session edges. |
| **Menu context** | Nothing but Thimsy's or Android's menus has the pad: Nano's home, ES-DE, Settings, a Nano overlay taking the pad over a game. Players 2..16 are silent there (§8). A Nano runner session (Quick Resume) is a game, not menu context (§8.1). |
| **App player limit** | The number of players an app can use (1 for single-player apps, 4 for Dolphin…). Slots above it are silent while that app is in front (§7.5). |
| **Descriptor** | Android's stable device id (`InputDevice.getDescriptor()`), a sha1 of vid:pid:uniqueId. Fixed per slot by the EventHub patch (§6.4). |
| **Controller number** | `InputDevice.getControllerNumber()`. Slot N gets N (EventHub patch). |
| **Trigger Keys** | "Thimsy Trigger Keys", gammapad's existing keyboard-only device for the trigger chord keys (`gammapad/TriggerGate.h:1-43`). One device, player 1's, with today's name and phys `gammapad-triggers` (§7.6). |

---

## 3. Conventions

- **Line numbers** are for the patched tree of this branch: BASE 0bc531e2 in `/aosp/gammaos` plus `patches/thimsy/0001-thimsy.patch`, extracted (scratchpad `padmerge56`). Base-only files are read with `git -c safe.directory=* show 0bc531e2:<path>`.
- **Path prefixes:**
  - `nano/` = `frameworks/base/cmds/gammaos-nano/`
  - `drastic-nano/` = `frameworks/base/cmds/drastic-nano/`
  - `pwm/` = `frameworks/base/services/core/java/com/android/server/policy/`
  - `gammapad/` = `frameworks/native/services/gammapad/`
  - `EventHub.cpp` = `frameworks/native/services/inputflinger/reader/EventHub.cpp`; `EventHub.h` = `…/reader/include/EventHub.h`
  - `InputDispatcher.cpp` = `frameworks/native/services/inputflinger/dispatcher/InputDispatcher.cpp`
  - `mods/`, `tools/`, `patches/`, `HOTKEYS.md` = this repository
  - `linux-next:` = the Linux branch worktree `C:/Users/krist/code/thimsy-os-linux-wt/linux-next`; `padd/` = `linux-next:linux/src/thimsy-padd/src/`. **Every `linux-next:` line number is at commit 6355ac24** (read with `git show 6355ac24:<path>`). The worktree has since moved on (HEAD f679d80e on 2026-12-20, with about 500 changed lines in `nano/NanoMenuPS3Menu.cpp` and `nano/NanoPlatform.h`), so a reader of the current tree will find these functions at other lines; phase 5 re-reads them at whatever commit it takes the screen from.
- **Emulator sources** at the versions Thimsy ships (`mods/added-apps.txt`, `mods/10-update-emulators.sh:19-23`, `mods/15-update-apps.sh:1-12`):
  - RetroArch 1.22.2 (paths under its tree: `input/…`, `tasks/…`, `runloop.c`, `configuration.c`, `config.def.h`);
  - Dolphin a33da0457 (`tools/dolphin`, Thimsy build), paths under `Source/`;
  - Flycast 2.7, PPSSPP 2.0, ARMSX2 2.9.2, Azahar 2127.1.1, Joey64 0.2.14, WatermelonDS 0.8.0.rc3, SeedlessDS 1.0.1, Vita3K build 4277 (a mirror of upstream 2f68c1bf, not built by Thimsy), ScummVM 2026.3.0, Shattered Pixel Dungeon 4.0.2;
  - M64Plus FZ 3.0.335 (in the base image, kept as is, `mods/15-update-apps.sh:9-10`);
  - hakuX a7cdb5a (`tools/hakux`, Thimsy build), YabaSanshiro 2 1.20.55 build 7 (`tools/yabasanshiro2`, Thimsy build).
  - DraStic itself is **not shipped**: `mods/15-update-apps.sh:1-7`, `:44-48` remove it; the DS players are drastic-nano (Thimsy's, running DraStic's library), WatermelonDS and SeedlessDS.
- **Emulators Thimsy may patch** (built from source under `tools/`): Dolphin (`tools/dolphin/patches`, 0001-0003 plus `series`; this design adds no Dolphin patch, owner 2026-12-20), hakuX (`tools/hakux/patches`, 0001-0005), YabaSanshiro 2 (`tools/yabasanshiro2/patches`, 0001-0012), plus Thimsy's own code (gammapad, Nano, drastic-nano, the Android Games launcher `tools/android-games`, `org.thimsy.androidgames`). `tools/arcade-core-wrap` and `tools/arcade-inputs` are not shipped emulators. Everything else is changed **only by config**.
- **UNVERIFIED** marks anything not read in source or not checked on a device. §24 collects them.
- **"Hotkeys"** on its own means **Thimsy's** hotkeys and chords (Universal Hotkeys, the Quick Menu chord, the Back hold, Nano's, drastic-nano's and gammapad's chords): these are player 1's (req 9). An emulator's own binds are called **emulator-side hotkey binds** or **emulator menu buttons**; this design does not change them (req 10).

---

## 4. The design at a glance

```
 physical nodes                    gammapad (one process, one epoll loop)                          Android / apps
 ─────────────                     ─────────────────────────────────────────                       ──────────────
 retrogame_joypad ─┐
 gpio-keys (fn) ───┼─ member #1 ─► source stage ─┐                                                  "Thimsy Player 1"  (controller no. 1, D1)
                   │  (built-in)  (position, ABXY │                                                  "Thimsy Trigger Keys" (player 1's only)
 Xbox BT pad ──────┼─ member #7 ─► source stage ─┼─► slot 1 merger ─► gate ─► uinput slot 1 ───────►
                   │              (ABXY: slot 1)  │                      │
 DualSense ────────┼─ member #9 ─► source stage ─┼─► slot 2 merger ─► gate ─► uinput slot 2 ───────► "Thimsy Player 2"  (controller no. 2, D2)
 Pro Controller ───┼─ member #12 ► source stage ─┐│
 8BitDo ───────────┼─ member #13 ► source stage ─┴┴► slot 3 merger ─► gate ─► uinput slot 3 ───────► "Thimsy Player 3"  (shared by #12, #13)
 17th pad ─────────┘─ member #14   (waiting: grabbed, silent, listed; can be vibrated; a press lights its row)
                                         ▲                         ▲
                   PlayerPlan (who is in which slot)     gate: player-1-only keys; app player limit;
                   lowest free, overlap, waiting         menu context = slots 2..16 silent
                         ▲   │
     External Controllers │   └─► /data/misc/gammapad/slots + sys.gammaos.gamepad.slots_gen  ──► Nano, PWM, drastic-nano, Settings
     (assign, vibrate) ───┘
```

Every emulator binds "port N = Thimsy Player N" once (§15). Nano, PhoneWindowManager, nano-rescue and drastic-nano take menu and hotkey input only from slot 1 (§8, §9). While External Controllers is open, gammapad also reports each member's button presses (every member, slot 1's included) to Nano through `sys.gammaos.gamepad.pressed`, taken from the raw presses before the slots and the gate, so that controller's row lights (§7.8, §10.4); this report is not input and moves nothing.

---

## 5. Player numbers: the rule

### 5.1 One shared planner: `padmerge::PlayerPlan`

**Today on Android:** there is no planner. gammapad merges every grabbed pad into one `VirtualGamepad` (`gammapad/GamepadManager.h:176-179`; the event loop feeds all of them in `gammapad/GamepadManager.cpp:1274-1406`). `persist.gammaos.gamepad.merge` is read (`GamepadManager.cpp:237`) but there is only one output either way.

**Today on Linux:** `linux-next:nano/NanoPadMerge.h` holds `padmerge::PlayerPlan` (`:98-160`): `arrive(id)` gives the lowest free number (1 while Merge is on and nobody is merged), `leave(id)` frees it with nobody moving, `reassigned()` swaps, Merge toggles per OA-77. It is header-only plain C++, held to the cases in `linux-next:nano/test/fixtures/players/cases.json` (`NanoPadMerge.h:6`).

**Change:** gammapad and padd use **one** planner, `PlayerPlan`, moved into nano-144's `nano/NanoPadMerge.h` (the OA-73 shared-code route) and extended for owner56-1. gammapad includes the header directly (it is header-only and has no Android dependency); whether gammapad's `Android.bp` can take an include path into `gammaos-nano` is UNVERIFIED, and if not the header is copied into `gammapad/` with a host test that the two copies are byte-identical.

Data structures (extended):

```cpp
namespace android::padmerge {
inline constexpr int kMaxPlayers = 16;          // was 8 (owner56-1 req 6)

struct Member {
    int id;                 // never reused while the service runs
    std::string key;        // controller key (uniq, else vid:pid:name:usb-path)
    bool builtIn;           // the device profile's built-in pad or a key-only companion
    int64_t arrivedMs;      // monotonic; boot-time pads are ordered by (bus, phys, uniq) instead
    int player = 0;         // 1..16; 0 = waiting
    bool manual = false;    // set in External Controllers
};

struct Remembered {         // one per controller key that left during this boot (§5.4)
    int player;             // its number when it left (1..16)
    bool manual;            // hand-set: taken back even if taken (Q6); automatic: only if free (Q7)
};

class PlayerPlan {
  public:
    std::vector<Change> arrive(Member m);           // built-in: slot 1, always (req 13); external: a remembered
                                                    // number (§5.4), else lowest free (§5.2)
    std::vector<Change> leave(int id);              // frees its number; nobody else moves; remembers an external's
    void newBoot();                                 // forgets every remembered number (§5.8)
    std::vector<Change> assign(int id, int player); // externals only: 1..16 (overlap allowed); 0 = Automatic;
                                                    // no change for the built-in member (req 13)
    std::vector<Change> setMerge(bool on);          // OA-77's toggle moves; externals only
    int playerOf(int id) const;                     // 0 = waiting; always 1 for the built-in member
    std::vector<int> membersOf(int player) const;   // several = shared
    bool isFree(int player) const;                  // for an arriving external (§5.2)
    // Change: {Kind::Join, id, player} / {Kind::Part, id, player} / {Kind::Wait, id}
  private:
    std::map<std::string, Remembered> mRemembered;  // keyed by controller key; cleared by newBoot()
};
}
```

`Change` replaces OA-77's Mirror/Unmirror/Merge/Unmerge with **Join** and **Part** of a player, because a slot is now a per-player device that any number of members can feed (on both builds, §19).

**The built-in member in the planner (req 13).** `Member::builtIn` decides everything about it: `arrive` puts it in slot 1 at once, in both Merge modes, before and regardless of any external (it never consults a remembered number and never waits, even with 16 externals connected, since slot 1 always takes it); `leave` (its nodes vanishing in a gammapad reload, a driver reset) remembers nothing for it; `assign` naming it returns no change (gammapad logs and ignores such a command; Nano never sends one, §10.5); `setMerge` moves only externals. So `playerOf(builtIn)` is 1 at every moment the built-in member exists, and on every supported device it exists from gammapad's first plan (§5.10).

### 5.2 A controller connects: the lowest free number

**The built-in controls** join slot 1, always (req 13; above). Everything below is about an **external** member, when gammapad grabs one (any time: at home, mid-game, during sleep wake-up):

1. **Remembered number** (§5.4): if this controller key left earlier in this boot, it gets its number back: a **hand-set** number always, even if another controller has it now (it then shares that player, as the user set it; Q6), and still marked manual; an **automatic** number only if it is free (`isFree`, below; Q7), else it goes on to step 2. The entry is consumed either way.
2. **Slot 1, if `isFree(1)`**: under Merge On, while slot 1 has no external member, it joins slot 1, plays together with the built-in controls and is the merged pad. Under Merge Off this step never applies: the built-in controls are player 1 alone.
3. Otherwise it takes the **lowest** N in 2..16 with `isFree(N)`. Idle and standby slots count as free.
4. If no number is free it **waits** (§5.7).

Adding a controller never moves anyone else, and never the built-in controls.

`isFree(n)`, for an arriving external: `n == 1` → Merge On and no external member in slot 1 (the built-in controls are always there and do not make slot 1 "taken"); `n >= 2` → no member. Steps 1-3 all go through this one test. (§5.10's defensive note is the only place it reads otherwise.)

**Worked example (Merge On):** built-in only → slot 1 = {built-in}. Pad A connects → slot 1 = {built-in, A}. Pad B → slot 2. Pad C → slot 3. B disconnects → slot 2 free (C stays 3). Pad D connects → lowest free is 2 → D is player 2. A disconnects → slot 1 = {built-in}; slot 1 is free for an external. Pad E connects → E joins slot 1 (lowest free = 1).

**Worked example (Merge Off):** built-in only → slot 1 = {built-in}. A → 2, B → 3, C → 4. B leaves → 3 free. D → 3.

### 5.3 A controller disconnects: nobody moves

- Its number becomes free at once. Nobody else is renumbered, mid-game or not (req 7, OA-77 F1). This replaces the earlier design's reservation and compaction.
- Its number (and manual mark) is **remembered** under its controller key until the handheld restarts, so it can take that number back when it returns (§5.4). Remembering reserves nothing: the freed number is free for any other arrival meanwhile.
- If that slot has other members (shared, or slot 1 with the built-in pad), it carries on with them.
- If the slot is left with no member: during a session it stays as an **idle** device (all buttons released, axes centred) until the session ends, so the emulator keeps its binding and a returning or new controller drops into the same device (§7.9). Outside a session it is removed at once. Slot 1 is never left with no member: the built-in controls are always in it (req 13).
- Any button the leaving controller held is released in its slot (the per-member held set leaves the OR, §7.4).

### 5.4 A controller reconnects

The controller key: `uniq` if not empty (Bluetooth pads: the BT address, which hidp fills), else vid:pid:name plus the USB path prefix before `/input`. uniq for xpad and other USB pads is UNVERIFIED, hence the fallback. A USB pad moved to another port with an empty uniq counts as a new controller.

**Rule (owner decisions Q6 and Q7, "Go with the recommended for all 19 questions.", 2026-12-20):** `PlayerPlan` remembers, per controller key, the number a controller had when it left, and whether it was set by hand. The memory lasts **until the handheld restarts**.

- **An automatically numbered controller that comes back** (a Bluetooth drop, sleep, a cable pulled and pushed back into the same port) gets its **old number if that number is still free**; if another controller took it meanwhile, it takes the lowest free number like any new arrival (Q7). Under Merge On an old number 1 counts as free when slot 1 has no external member (`isFree(1)`); under Merge Off an automatic old number 1 is never free for an external, so it takes the lowest free from 2. This matters when several controllers drop at once, as at sleep: they wake in any order, and each still lands on its old number, so a game in progress keeps its players.
- **A number set by hand** in External Controllers is kept **until the handheld restarts** (Q6): it survives a disconnect, a Bluetooth drop and sleep. The returning controller takes it back **even if another controller has it now**, and then shares that player with it (overlap, §5.5), because the user put it there on purpose. It stays marked manual.
- **A restart forgets everything:** a new boot starts every controller fresh (§5.8). A gammapad restart within the same boot does **not** forget: remembered numbers are published in the slots file as `seen` lines (§7.8) and read back with the `boot` line check (§5.8).
- **Automatic** chosen in the picker drops the manual mark at once (§5.5); the controller is automatic from then on, so if it later leaves and comes back it follows the automatic rule.
- **A remembered entry is used once:** taking the number back (or failing to, for an automatic one) consumes it; the controller's new number is remembered afresh when it next leaves.
- **The built-in controls are not remembered** (req 13): they have no number to come back to but 1. If their nodes vanish and come back within one boot (a gammapad reload, a driver reset), they rejoin slot 1 at once, whatever slot 1 holds then.
- **Which controller is "the same":** the controller key (above). A USB pad with an empty uniq that comes back in another USB port has another key, so it is a new controller and takes the lowest free number.

Considered and not chosen: hand-set numbers that last only while the controller is connected (Linux's OA-77 rule today; a game in progress would lose its players at a Bluetooth drop or sleep), and hand-set numbers saved for good per controller (a controller set to player 3 for one evening would come back on player 3 weeks later); for automatic numbers, strictly the lowest free number on return (two pads waking in the other order would swap players).

### 5.5 Reassignment by hand, overlap and "Automatic"

From External Controllers (§10) player 1 picks, for one **external** controller, **Player 1 … Player 16** or **Automatic**. The built-in controls are not offered: their row has no picker and no Left/Right, and an `assign` naming them changes nothing (req 13, §5.1).

- **Player K:** the controller leaves its slot and joins slot K, which is created if it does not exist. Anyone already in K stays: the controller **shares** player K with them (overlap). It is marked manual.
- **Player 1** puts the controller in slot 1 with the built-in pad: it then controls the menus and hotkeys (req 8) and gets ABXY Swap (req 5). Offered in both Merge modes (req 7, req 8); with Merge Off the controller shares player 1 with the built-in pad. This replaces OA-77's `firstChoice`, which offers only 2..N with Merge Off (`NanoPadMerge.h` linux-next).
- **Automatic:** the manual mark is dropped and the controller takes the lowest free number now (which may be the one it has). From then on it is an automatic controller: if it leaves and returns in this boot, it gets its number back only if free (§5.4).
- **How long a hand-set number lasts:** until the handheld restarts, across disconnects, Bluetooth drops and sleep (Q6, §5.4).
- The slot it left: if empty, idle during a session, removed otherwise.
- A waiting controller (§5.7) can be given any number by hand; it then shares that player.
- **The built-in controls cannot be moved** (req 13): they are always player 1, in both Merge modes. Moving every external controller off player 1 (or onto it) never changes that.
- Applied as soon as the choice is made, in a game too (it is the user's deliberate action). A choice made with A in the picker is made at once; one made by stepping with Left/Right on the list is made when the stepping **settles** (the cursor leaves the row, the screen closes, or 700 ms pass without another Left/Right, §10.5). So stepping from 2 to 7 sends one reassignment to 7: slots 3..6 are never created on the way, and stepping across 16 → 1 never puts the controller on player 1 for a moment. A button the controller holds at that moment is released where it was and is ignored in its new slot until let go (padd's rule, `padd/core/Router.h:26-29`).
- **What a move takes with it and what it leaves:** the member's ABXY Swap flag and View/Select rule follow its new slot (§7.3, §7.5 rule 1); its force-feedback uploads from the old slot are stopped and erased (§7.7); its companion nodes are grabbed or released to match the new slot (§5.9).

### 5.6 Merge Controllers toggled

OA-77 (owner-accepted follow-up, `NanoPadMerge.h:28-31` linux-next) already fixes this, and it stands:

- **On → Off:** the merged pad (the automatic external in slot 1) takes the lowest free number from 2. Externals set to player 1 by hand stay in slot 1 (they were put there on purpose). Nobody else moves.
- **Off → On:** the controller that was the merged pad when Merge went off, if still connected, else the earliest connected automatic external, joins slot 1; its own number is freed. Nobody else moves.
- Applied at once, in a game too. Today a Merge change needs a full reload (`gammapad/GamepadManager.cpp:1558-1581`); it becomes a plan change.
- **The built-in controls never move** with the toggle (req 13): they are player 1 under On and under Off; the toggle moves only the merged pad. (With no built-in pad found, §5.10's defensive note, the toggle moves nobody.)

### 5.7 More than 16 controllers

- A controller that arrives while all 16 numbers are taken **waits**: gammapad grabs it (so no app sees it raw), sends nothing from it, lists it in External Controllers as "Waiting", and Nano shows a toast once: "All 16 players are taken. This controller waits for a free player."
- When a number frees up, the earliest waiting controller takes it at once (the lowest free number, as any arrival).
- A waiting controller can be given a number by hand (it shares that player). Player 1 can make it buzz with Vibrate on its row, and a press on it lights its row, as a press on any controller does (req 12, §10.4).
- A waiting controller cannot open the Quick Menu or use hotkeys (it is not player 1).
- **Owner decision Q8:** a 17th controller waits, as above. Considered and not chosen: joining player 16 (a stranger's pad would silently share player 16), and leaving it ungrabbed (apps would see it raw, so it would drive single-player games and could take a RetroArch player).
- Hardware: one Bluetooth radio keeps at most 7 active links (UNVERIFIED for the Cube's radio); 16 needs USB pads on a hub or 2.4 GHz dongles as well.

### 5.8 Boot, gammapad restart and reboot

- **Boot:** `scanDevices` grabs in readdir order in one pass (`gammapad/GamepadManager.cpp:419-435`). The built-in controls are planned first, into slot 1 (req 13). External pads already present when gammapad starts are sorted by (bus: USB before Bluetooth, phys, uniq) and then arrive in that order, so the plan is the same on every boot. Pads that hotplug later arrive in grab order.
- **gammapad restart** (a crash, `gammapad_restore`, a full reload): gammapad re-reads its last published `/data/misc/gammapad/slots` (§7.8) if its `boot_id` line matches `/proc/sys/kernel/random/boot_id`, so external controllers still present keep their numbers and manual marks, and controllers that left earlier in this boot keep their remembered numbers (the `seen` lines, §5.4). The built-in controls take slot 1 again whatever the file says (req 13). A file from an earlier boot is ignored (`newBoot()`).
- **Reboot:** every number starts fresh, hand-set ones included: a hand-set number lasts until the handheld restarts (Q6), and remembered numbers are forgotten (Q7). Nothing about player numbers is stored across a restart.

### 5.9 Which nodes are one controller, and which are built in

- All nodes with the same controller key are one member (user-selected companions of an external pad). gammapad's grab test takes only nodes with ABS_X or a hat **and** BTN_A/BTN_GAMEPAD unless the user selected them (`gammapad/GamepadManager.cpp:488-527`), so today the DualSense motion/touchpad nodes and the Xbox "Consumer Control" node are never grabbed.
- **Companion nodes** (those nodes, glossary §2): they would otherwise let a player 2 past every player-1 filter, because they reach Android, Nano, nano-rescue and drastic-nano directly and are not gamepads. An Xbox pad's Share arrives there as KEY_RECORD, some pads send AC Back (KEY_BACK) or AC Home (KEY_HOMEPAGE) there, and a DualSense touchpad is an Android pointer that can click in ES-DE or Settings. So:
  - gammapad finds them by the controller key: every node, other than a pad node it grabbed, whose uniq (or USB path prefix, when uniq is empty) and vid:pid equal a grabbed external member's, found at that member's grab and at each later hotplug.
  - **While the member is player 1** (slot 1): its companion nodes are left exactly as today, ungrabbed. Player 1's Share, touchpad and motion keep working in Android as now.
  - **While the member is in slots 2..16 or waiting:** gammapad holds each companion node with `EVIOCGRAB` (not unlinked: the node stays registered, so nothing is renumbered) and reads and discards what it sends. Grabbed, the node reaches no other reader: not Android, not Nano, not nano-rescue, not drastic-nano. So a player 2's Share, AC Back, AC Home and touchpad do nothing anywhere, which is what rule 1 of the gate (§7.5) does for the pad node's own system keys.
  - **On a move** into or out of slot 1 (a reassignment, the Merge toggle, a waiting pad taking a number) the grab follows the new slot. A grab is applied when no key on that node is down (else at its next release), so Android never keeps a key down.
  - Cost: one `EVIOCGRAB` per companion node per move; nothing per event (a grabbed companion's events are read and dropped in the epoll loop like a waiting pad's).
- **Unrecognised raw controllers:** a node that looks like a controller (EV_ABS with ABS_X or a hat, and a key in BTN_JOYSTICK..BTN_THUMBR) but fails the grab test and is not a companion (some HID joysticks report BTN_JOYSTICK instead of BTN_GAMEPAD) stays raw, as today. Thimsy's own readers count it as **not player 1** while gammapad runs (Nano's per-fd value −1, §8.2; PhoneWindowManager's check order, §11), so it never drives Thimsy's menus or hotkeys. Apps that read it directly (ES-DE through SDL, an Android Settings list through Android's D-pad handling) still see it, as today; gammapad cannot silence a node it does not own. The user can add such a controller in Gamepad Settings' device list, which makes gammapad grab it and give it a number. This gap against req 8 is put to the owner (§23.3 item 2).
- **Built-in** comes from the device profile: vid:pid in the handheld's built-in list (`isBuiltInPad`, `gammapad/RumbleRoute.h:25-27`, 484b:1101 only today), extended per device from `mods/device-keys.json` (the TrimUI Brick's `simplepad` 045e:02fd, `:178`, and every other profile's pad, §5.10), or a user-selected key-only node (gpio-keys, volume, PMIC keys). A bus test alone would misfile a built-in pad that reports USB (the GameMT E6 Max's; UNVERIFIED for simplepad). Getting this right is what keeps req 13 true on each device (§5.10). A name in `persist.gammaos.gamepad.devices` does not make a pad built in: that list holds user-picked patterns (`GamepadManager.cpp:437-446`, `:488-492`), and SetupWizard writes external pads into it too (`packages/apps/LineageParts/…/LineageSettingsActivity.java:175-195`).
- **Pads gammapad does not grab** (fail the test, not user-selected, not a companion) stay raw, in no slot, with controller number 17+ (§6.4). They are not player 1: they cannot use Thimsy's menus or hotkeys (§8, §9; the limit for apps that read them directly is above).

### 5.10 Every supported device has built-in controls (and a defensive note)

**Req 13 holds on every device Thimsy supports.** "The built-in controller is always player 1." needs a built-in controller, and every device Thimsy supports has one. Checked on 2026-12-20:

- **`mods/device-keys.json`:** all 20 profiles are handhelds with their own pad: the RG Cube and the other Unisoc and MediaTek Anbernic models (`retrogame_joypad` 484b:1101), the RG Rotate, RG Vita, RG405V, RG405M/RG505, RG Vita Pro and RG DS / DS Plus (`retrogame_joypad`), the TrimUI Brick and the MagicX A133P models (`simplepad`, 045e:02fd), the GKD 350H Ultra (`gkd_atom_joypad`, 0001:2103), the AYANEO Pocket Air Mini ("AYANEO Controller"), the Retroid Pocket 4 Pro, Classic and Duo (`retroidpad`, "Retroid Pocket Controller"), the GameMT E6 Max (a USB "STMicroelectronics Lenovo GamePad" inside the case), the Mangmi Air X ("AIR X Controller"), the KT Pocket KT-R1 ("KT Controller"), the ZPG A1 Unicorn (gpio-keys and mtk-kpd; pad node not named yet) and the AYANEO Pocket Micro (an internal "Microsoft X-Box 360 pad").
- **`multi_device_plan.md` §2:** every one of its 47 in-scope entries is a handheld; the GammaOS Core entries marked "13 TV" are Android TV builds running on RK3566 handhelds (RG353, RG ARC, Powkiddy, GameMT, Miyoo Flip and the rest), not TV boxes. No TV box, set-top box or dock-only device is supported or planned; a docked handheld keeps its own controls.

So on every supported device the built-in controls are a member of slot 1 from gammapad's first plan to its last, in both Merge modes, and slot 1 is never empty. **The design has no rule for "slot 1 is empty"**: the review round's empty-slot-1 rule (the `p1_open` property, the slots file's `p1` line, "every controller may use the menus while slot 1 is empty", the `isFree(1, true)` branch for devices without a built-in pad, and the tests T-M20, T-M21, T-G29, T-N20 (f) and T-P3's `p1_open` step) is removed (§25).

**What req 13 needs from the device profiles.** gammapad must recognise each profile's built-in pad as built in (§5.9); a built-in pad it misfiled as external would be handled like any external (under Merge Off it would become player 2, and the picker would offer it other numbers), which is exactly what req 13 forbids. So every profile names its built-in pad, read by gammapad at start from the device's profile (phase 3): by its vid:pid and node name, both fixed by the handheld's own driver (484b:1101 `retrogame_joypad`; 0001:2103 `gkd_atom_joypad`; 0001:0001 "Retroid Pocket Controller"), and **also by its fixed phys or USB path** where an external pad could report the same vid:pid and name: the A133P `simplepad` reports 045e:02fd "Xbox Wireless Controller", an Xbox pad's own identity; the AYANEO Pocket Micro's internal "Microsoft X-Box 360 pad" has an Xbox 360 pad's; the GameMT E6 Max's built-in pad sits on an internal USB port. The KT-R1, ZPG A1 Unicorn and Pocket Micro profiles are marked "unverified" in `device-keys.json` and the E6 Max's is "partial", so their built-in pad's identity is checked when each device is brought up (§24); the Cube's (484b:1101) is verified.

**Defensive note: no built-in pad found.** If gammapad finds no node matching the profile's built-in pad (a device brought up before its profile names the pad, or a pad driver that failed to load), it logs one error ("no built-in pad for profile <id>") and plans without one: `isFree(1)` then counts slot 1 as free while it has **no member at all**, in both Merge modes, so the first controller to arrive (in boot order, USB before Bluetooth, §5.8; an unnamed built-in pad present at boot is normally that controller) takes slot 1 alone and is player 1, and the Merge toggle moves nobody into or out of slot 1. Nothing else is added: no other controller is let into the menus. If the controller in slot 1 then leaves, the next controller to connect takes slot 1. This is a fault state that is fixed in the device profile, not a supported configuration, so it gets no menu rule of its own; T-M5 holds it.

---

## 6. Slot identity

### 6.1 Fields

| Field | Slot N (1 ≤ N ≤ 16) | Why |
|---|---|---|
| Name (`UI_DEV_SETUP.name`) | `Thimsy Player N` | Dolphin keys on the name (`InputCommon/ControllerInterface/Android/Android.cpp:628-631`, `CoreDevice.cpp:190-199`). RetroArch reserves by name (`tasks/task_autodetect.c:500-510`) and recovers a reconnected device by name with `android_input_disconnect_workaround` on (`input/drivers/android_input.c:970-999`, `:990`; default off, `configuration.c:2260`; §15.1 turns it on). The name must not contain "Android Gamepad", "NVIDIA", "MOGA" or "iControlPad-" (RetroArch device hacks, `android_input.c:1181-1231`) or "uinput" (hakuX rejects it, `data/Controllers.kt:215-223`). |
| Vendor:product | `045e:0b13` on every slot | Keeps the Xbox identity several places rely on: RetroArch autoconfig scoring, Android's generic layout, `nano/NanoButtonMap.cpp:1421-1437` (`virtualPadTriggerKeys`), `pwm/ThimsyDeviceKeys.java:271-306` (`buttonMapKeycode`), `pwm/PhoneWindowManager.java:3165-3175` (`nanoIsPositionButton`). Distinct PIDs per slot and VID=PID=0 were rejected for this reason. |
| Bus, version | `BUS_BLUETOOTH`, `0x0100` (as today, `gammapad/VirtualGamepad.cpp:119-124`) | Bluetooth makes the device EXTERNAL (`EventHub.cpp:722`), so PhoneWindowManager's combo rule counts each slot as its own controller (`pwm/PhoneWindowManager.java:2917-2921`). |
| Phys | `gammapad-virtual:pN` (today `gammapad-virtual`, `gammapad/VirtualGamepad.cpp:15`, `:128`) | Keeps the `gammapad-` prefix gammapad (`GamepadManager.cpp:466-474`) and the overlay (`nano/NanoMenuOverlay.cpp:779-782`) use to skip Thimsy's own devices. `:pN` carries the slot number to EventHub, Nano, nano-rescue and drastic-nano. |
| uniq | none: uinput cannot set one (no `UI_SET_UNIQ`, `bionic/libc/kernel/uapi/linux/uinput.h:25-54`) | EventHub supplies it (next row). |
| Android `uniqueId` (EventHub patch) | `thimsy-player-N` | Descriptor = sha1(`":045e:0b13:uniqueId:thimsy-player-N"`) (`EventHub.cpp:1549-1575`). Independent of open order, so it can be shipped in config (§6.2). |
| Android controller number (EventHub patch) | `N` | Dolphin uses `getControllerNumber()` as the device id (`Android.cpp:625`, `:658-661`), so its string is `Android/N/Thimsy Player N` every time. Android games reading `getControllerNumber()` see the player number. |
| Capabilities | One fixed set on every slot, independent of remaps: `BTN_GAMEPAD`..`BTN_THUMBR`, `BTN_DPAD_*`; the system keys the built-in nodes send (KEY_BACK, KEY_HOME, KEY_F10 …; only slot 1 ever sends them, §7.5); every key in gammapad's pad-side remap table; the identity's axes (`gammapad/PadAxes.h` `identityAxes`). Keyboard-routed targets stay on the companion keyboard (`refreshVirtualKeyboard`, `GamepadManager.cpp:1590`), which is player 1's (§7.5). | Today the button set is the union over connected pads (`GamepadManager.cpp:983-1002`), so it changes on hotplug. Fixed, a slot is re-created only by a trigger-mode change (§7.9). Nano's "first virtual node" probes (`nano/NanoMenuButtonMap.cpp:108-124`, `nano/NanoHotkeys.cpp:950-963`) stay correct. |
| FF | `FF_RUMBLE`, `ff_effects_max` 16 per slot (as today, `VirtualGamepad.cpp:125`) | §7.7. |
| Source tag | `EV_MSC/MSC_SERIAL` before each face button (as today, `VirtualGamepad.cpp:166-177`) | Nano's `nanoabxy` decodes the face print per fd (`nano/NanoAbxy.h:74-108`). |

### 6.2 Descriptors

Shipped in config. Each is sha1 of `":045e:0b13:uniqueId:thimsy-player-N"` (format `EventHub.cpp:1549-1557`), computed 2026-12-20. Host test T-E2 checks them against EventHub's `generateDescriptor`.

| Slot | Descriptor (`D1`..`D16`) | Slot | Descriptor |
|---|---|---|---|
| 1 | `13295b2d080291d8e751f037f844c0226cd17f35` | 9 | `5d7de25a1edacc66d9dce7def04aa2d2791e7954` |
| 2 | `63a73400230e9f5a500c46059b938258c80a3140` | 10 | `451ac7d44f2341a9760d7beec231d86f3ab38374` |
| 3 | `ebaf89b91a42c95a85e2ae083dfe15080a16ed49` | 11 | `912b995a688c1aff7a6a168c0b27438b639d52ec` |
| 4 | `70f9eb3877ee4ad33378289473a93ebe27780933` | 12 | `c95066383fc7d40b21dd318dcab1ac587d680fec` |
| 5 | `88882a4173241e5d01a4c24d05e68d94a8ed0d76` | 13 | `a97885464dc99a4c1ed6aa1ddfdfedc82ad3eaff` |
| 6 | `f3eb4ca48921c091cbd8a982f766884e4050b445` | 14 | `e96e086b49d297a9c3f55ea04f1daccfe6fde3a0` |
| 7 | `8476319db368efedb66818de40440dd68ded1d15` | 15 | `69df08d33687b3b5ae8bc14548641f6390f9d6ce` |
| 8 | `8bde232fb1da0b8b9c087033d36f4f1ec246196a` | 16 | `5ce6775943e63058ab871d3e36db917ec0aad75c` |

### 6.3 The identity is fixed

The descriptors depend on vid:pid, so a user-changeable identity would silently break every descriptor-keyed binding (§15). gammapad stops reading `persist.gammaos.gamepad.device_name`, `device_vid`, `device_pid` (`gammapad/GamepadManager.cpp:809-812`, `:1042-1043`, `:1149`, `:1867`) while slots are on. **Owner decision Q3:** the identity is fixed and its settings are removed. Considered and not chosen: keeping them (changing the name or VID/PID would silently break every emulator's player binding). Removed or changed:

- **Rows and presets:** "Virtual Device Name" in Nano (`nano/NanoMenuPS3Menu.cpp:10173`, `nano/NanoMenuSettingsTree.cpp:571-572`); the identity presets and name/VID/PID fields in LineageParts (`GamepadSettings.java:189-191`, `:669-775`, `:2896`; `GamepadRemapDialogFragment.java:1001-1002`) and TvSettings (`GamepadSettingsFragment.java:140-142`); the Toolbox default (`GammaOSToolboxFragment.java:223`); `nano/NanoButtonMap.h:113`; the README line "gammapad merges the controllers…".
- **SetupWizard** skips the daemon's pad by `device_name` (`LineageSettingsActivity.java:176-188`); it becomes a prefix match on "Thimsy Player ".
- **The Xbox 360 identity (`device_pid` 0x02fd)** goes away (`gammapad/PadAxes.h:42-46`, `gammapad/KeyLayoutParser.cpp:416`, `gammapad/BrowserMode.cpp:139`, `nano/NanoPadAxes.h:21-30`, `nano/NanoMenuPS3Menu.cpp:3605-3608`). Its users' stick calibration under ABS_RX/RY is moved once to the 0b13 output codes (migration `slots56`, §18).
- **Other handhelds:** `mods/device-keys.json:90`, `:140`, `:160`, `:205` describe "02fd layout" remaps; the TrimUI Brick's own pad is `simplepad 'Xbox Wireless Controller' 045e:02fd` (`:178`). Whether any vendor image ships `device_pid=0x02fd` is UNVERIFIED. If one must keep 02fd, ship a second descriptor table computed the same way, chosen by device profile.
- **Name-keyed user mappings** made on the old name stop applying (hakuX profiles `m:vid:pid:name`, `data/Controllers.kt:233`; Flycast `mappings/Android_<name>.cfg`). Defaults are positional; a release note, no migration.

### 6.4 The EventHub patch

**Today:** a gamepad gets the lowest free controller number from a 32-bit mask (`EventHub.cpp:2546-2549`, `getNextControllerNumberLocked` `:2703-2712`, `mControllerNumbers` is a `BitSet32`, `EventHub.h:776`; full → 0). Release is by number (`releaseControllerNumberLocked`, `:2714-2718`). The descriptor is sha1(vid:pid[:uniqueId][:nonce]) with a nonce added while the same descriptor is still registered (`:1588-1599`, `hasDeviceWithDescriptorLocked` `:1723-1736`). `EventHub.cpp` is already in the Thimsy patch (`hasKeycodeLocked`).

**Change, in `openDeviceLocked`,** only when phys matches `gammapad-virtual:p<N>` with 1 ≤ N ≤ 16 **and** vid:pid is 045e:0b13 (no other device can claim a slot by name):

1. **Unique id:** before `assignDescriptorLocked` (`:2341`), `identifier.uniqueId = "thimsy-player-N"`.
2. **Controller number:** `controllerNumber = N`; mark bit N-1 in a new `mSlotNumbers` mask; set a new per-`Device` field `thimsySlot = N`. On close, release goes by that field, not by number (`:2773` today calls `releaseControllerNumberLocked` with the number).
3. **Numbers 1-16 reserved while Controller Enable is on:** when `persist.gammaos.gamepad.enable` is `1`, every other gamepad takes the lowest free number **at or above 17** (17-32 in the 32-bit mask; full → 0 as stock). The property is read once per device open; "1" counts as on, anything else (unset, "0", "false") as off, the same test gammapad.rc's `=1` trigger makes. So the raw built-in pad, opened at boot before gammapad starts, gets 17, not 1; with Hide Source Off raw pads keep 17+. With Controller Enable off, numbering is stock.
   **Known limit: Controller Enable turned on while the handheld runs, with Hide Source Off.** Pads opened while it was off keep the stock numbers they got then (1..k). With Hide Source On (the default) this does not matter: gammapad unlinks their nodes as it grabs them, EventHub closes them (their numbers are released) and they never come back as raw devices. With Hide Source Off their nodes stay registered, so slot 1 and a raw pad can both report controller number 1 until that pad is re-plugged or the handheld restarts. The raw node is grabbed and sends nothing, so only an app that lists devices by controller number sees the clash (Dolphin's device list would show both under `Android/1/`, with different names, so its bindings still resolve by name). Re-numbering an open device would need it closed and reopened, which EventHub does not do; this is accepted and written in the Hide Source Device row's help text ("…restart after turning Controller Enable on"). T-E3 has the case.
4. **A stale device for the same slot:** gammapad always destroys a slot's uinput device before creating it again (§7.9), and on opening slot N the patch first closes any device still registered with `thimsySlot == N` and logs it, so the nonce can never be applied; if one still would be, it logs an error.
5. **Not done:** filtering physical nodes gammapad is about to grab. gammapad unlinks them within `HOTPLUG_SETTLE_MS` = 100 ms (`GamepadManager.cpp:43`, `:1466`; hide `:598-600`); while grabbed they send nothing (`EVIOCGRAB`, `:553`). The short registration takes a number (17+) for about 100 ms (UNVERIFIED on device: `dumpsys input` during a connect).

Cost: two string compares and one property read per device open, a scan of open devices when a slot opens. Nothing per event.

**Why EventHub and not a Dolphin patch.** A Dolphin-only patch (`GetPreferredId`, `Android.cpp:658-661`, returning nullopt for "Thimsy Player *") fixes Dolphin alone. The EventHub patch also gives a fixed descriptor to every descriptor-keyed emulator (Flycast, ARMSX2, M64Plus FZ, hakuX, Joey64, YabaSanshiro 2) and keeps Dolphin's `Android/1/` prefix that Thimsy's Wii profiles already use (`mods/dolphin-wii/profiles/*.ini:3`). **Owner decision Q4:** the EventHub patch is approved and is the design. The Dolphin-only patch was considered and not chosen: it would leave Flycast, ARMSX2, M64Plus FZ, hakuX, Joey64 and YabaSanshiro 2 breaking whenever pads connect in a different order. **uhid** (which can set uniq) was rejected: HID report descriptors, kernel HID binding and FF through output reports, UNVERIFIED on this 5.4 kernel.

---

## 7. gammapad

### 7.1 What it does today

- One `VirtualGamepad`, one `InputTransformer`, one `ForceFeedback` (`gammapad/GamepadManager.h:176-179`). Every grabbed pad feeds them (`gammapad/GamepadManager.cpp:1274-1406`); one uinput fd sits in epoll under one tag (`:47-48`).
- Per-pad state (remaps, combos, trigger detection, d-pad held) lives in that one transformer (`gammapad/InputTransformer.h:228-292`), so merged pads share it. ABXY Swap is `mSourceNintendo != mAbxySwap` on every pad (`gammapad/InputTransformer.cpp:273-280`, read at `:194`).
- The button set is the union over connected pads (`GamepadManager.cpp:983-1002`); hotplug destroys and re-creates the pad (`:1464-1469`, `:1505-1518`, `:353-373`); init creates it twice (`:118-119`, `:220-223`).
- Properties are polled once a second (`CONFIG_CHECK_INTERVAL_MS = 1000`, `:42`, `:305-317`, `:376-381`), except the cached ones read at a chord key (`triggerChordAllowed`, `:1180-1202`).
- It already knows whether a game or app is in front: `appHasFocus` (`gammapad/TriggerGate.h:87-97`) with Nano's overlay, drop-input, touch-only and rescue properties (`GamepadManager.h:225-239`, used at `GamepadManager.cpp:1186-1191`).
- It can play rumble on one physical pad (`ForceFeedback::playOnPad`, `gammapad/ForceFeedback.cpp:293`) and show a toast (`ForceFeedback::sendToast`, `:660`).

### 7.2 New structure

```cpp
struct Slot {                       // std::array<Slot, 16> mSlots
    int n;                          // 1..16
    VirtualGamepad pad;             // closed when the slot does not exist
    SlotMerger merge;               // OR of members' held buttons, last-mover axes, source tag
    FfTable ff;                     // this slot's uploaded effects
    TriggerGateState gate;          // only slot 1's chords matter (§7.6)
    std::vector<int> members;       // member ids
    enum class Life { Gone, Live, Idle, Standby } life;
    uint8_t heldMask[KEY_CNT / 8];  // what this slot last sent (for releases on gate changes)
};
// The one "Thimsy Trigger Keys" device stays on GamepadManager, as today, and is player 1's (§7.6).

struct MemberState {                // new, one per member (std::unordered_map<int, MemberState> by member id)
    int memberId;                   // PlayerPlan member id
    std::string controllerKey;      // §5.4
    std::vector<int> nodeFds;       // its grabbed pad node(s); several for a user-selected companion
    std::vector<int> companionFds;  // its companion nodes (§5.9): grabbed only while slot != 1
    int64_t grabMs;
    InputTransformer source;        // the source stage (§7.3)
    int slot;                       // routing index: 1..16; 0 = waiting
    bool rumble;                    // any of its nodes has FF_RUMBLE (published as rumble|norumble, §7.8)
    int64_t lastVibrateMs;          // the Vibrate button's rate limit (§7.7)
    int64_t lastPressedMs;          // the row-light report's rate limit (250 ms) (§7.8, §10.4)
    uint8_t hatDir;                 // last D-pad hat direction seen, so a new direction counts as a press (§10.4)
};

struct PhysicalDevice {             // existing, one per evdev node, gammapad/GamepadManager.h:26-60; new fields:
    int memberId;                   // the member this node belongs to
    std::string uniq;               // EVIOCGUNIQ, for the controller key
};
```

`PhysicalDevice` is per **node** and already has `builtIn`, `motor` and `pad` (`GamepadManager.h:36-38`); those stay as they are. Its existing `motor` means "a vibrator motor that shows up as an input device, never a pad" (`isVibratorMotor`, `gammapad/RumbleRoute.h:30-34`), which is a different thing, so the member's flag is called **`rumble`**: "any of the member's nodes has `FF_RUMBLE`" (the existing per-node `hasFF`, `GamepadManager.h:33`). It is published in the slots file (§7.8) so Nano can show or hide the Vibrate prompt (§10.4). Per-member state (the source stage, slot, rate limits) lives in `MemberState`, not on a node, because one member can have several nodes.

- Each slot's uinput fd is in epoll with tag `TAG_UINPUT + n`, so FF uploads arrive per slot.
- `padmerge::PlayerPlan` (§5.1) decides membership; gammapad applies its `Change`s: Join creates the slot if needed and adds the member; Part removes it and releases what it held.
- **A property-wait thread** wakes the epoll loop (through an eventfd) when a watched property changes, so commands and context changes act within milliseconds instead of at the 1 s poll:
  - **How it waits.** bionic's `__system_property_wait(pi, old_serial, &new_serial, timeout)` waits either on one `prop_info` or, with `pi == nullptr`, on the **global** serial, which moves on every property set in the system. One thread cannot wait on several `prop_info`s, and a property that does not exist yet has no `prop_info` (`vibrate` and `identify` are new and are first set by Nano). So the thread waits on the global serial, and on each wake compares the cached `__system_property_serial()` of each watched property with its last value; a property not found yet is looked up again by name (`__system_property_find`) on each wake until it exists. A change to a watched property posts the eventfd; any other wake goes back to waiting. gammapad's own writes (`slots_gen`, `pressed`, `vibrated`) are not in the watched set.
  - **The watched set:** the commands `assign`, `identify`, `vibrate`, `session`; the Merge key `persist.gammaos.gamepad.merge_external`; and every input to the gate's menu context and the identify safety rule (§7.5, §8.1, §10.4): `fg_pkg`, `sys.gammaos.nano.show_overlay`, `drop_input`, `rescue_active`, `touch_only`, `app_launched`, `sys.gammaos.drastic_nano.session`. So when player 1 closes the Quick Menu over a game, slots 2..16 play again within milliseconds (and stop as quickly when it opens), not up to 1 s later.
  - **Cost:** it blocks in the kernel between wakes. Each wake (one per property set anywhere in the system) costs about a dozen serial compares, well under a microsecond. Property sets are events, not frames; whether any process on the Cube sets a property every frame (which would make this one wake per frame, still under a microsecond) is checked on the device (§24). The rest of the existing 1 s poll stays for everything not in the set.

### 7.3 Source stage, and ABXY Swap on player 1 only

The single `InputTransformer` becomes one per member:

- **Positional normalisation** by the layout table (`controller_layout_plan.md` §5, §6.6), then **ABXY Swap only if the member is in slot 1**: today's `mSourceNintendo != mAbxySwap` (`InputTransformer.cpp:275`) becomes `nintendo(source) != (abxySwap && member.slot == 1)`. Players 2-16 always get A at the bottom, as on an Xbox pad (req 5).
- When a member moves into or out of slot 1 (Merge toggle, manual reassignment), its swap flag changes with it; a face button held across the move is released first (§5.5), so a press and its release never get different codes.
- **Calibration** (`cal_axisN`) applies to the built-in source only; the stored keys keep their meaning, the output axis code (`InputTransformer.h:225-226`; the wizard saves by output code, `nano/NanoPadAxes.h`).
- **Per-member state:** the user's `remap_btn` (`InputTransformer.cpp:282-286`), combos and press actions (`GamepadManager.cpp:1120-1130`), trigger detection, d-pad held state. Per-app profiles and reloads (`checkForegroundApp`, `:1598-1621`; lightweight reload `:1584-1590`) iterate over all members. The long-press timeout (`:312-315`, `:348`) is the minimum over members, computed per loop wake.

**Worked example.** ABXY Swap On, Merge On. The Cube (Nintendo layout) and an Xbox pad A are in slot 1, a DualSense B in slot 2, a Pro Controller C in slot 3.
- The Cube's right button: normalised to BTN_B (right is B by position), swapped → BTN_A in slot 1.
- A's bottom button: BTN_A, swapped → BTN_B in slot 1.
- B's Cross (bottom): BTN_A in slot 2, not swapped.
- C's bottom button (printed B on a Nintendo pad): normalised to BTN_A in slot 3, not swapped.
- C set to Player 1 by hand: its bottom button now gives BTN_B in slot 1.

### 7.4 Slot stage (the merger)

- **Buttons:** the output is the OR of the members' held sets, so releasing A on one member never releases an A held on another. Today's shared `mPhysicalHeld`/`mVirtualHeld` loses it (`InputTransformer.h:274-277`). A write happens only when the OR changes.
- **Axes:** last mover wins, as today.
- **Source tag:** MSC_SERIAL for the member that sent the event (`VirtualGamepad.cpp:166-177`), so Nano's per-fd `nanoabxy` keeps working per slot.
- **Shared players (overlap)** use exactly this path: two pads on player 3 merge as the built-in and merged pads merge on player 1.

### 7.5 The gate: player-1-only keys, app player limits and menu context

After the merger and before the uinput write, each event passes one gate with three rules:

1. **Player-1-only keys.** Slots 2..16 never send the system and function keys: KEY_BACK, KEY_HOME, KEY_MENU, BTN_MODE (an external pad's Guide, PS or Home button), KEY_F10, KEY_DASHBOARD, KEY_HOMEPAGE, KEY_F9 on the RG Rotate (`kFunctionKeys`, `gammapad/TriggerGate.h:67`), KEY_POWER, the volume keys, KEY_RECORD (Xbox Share), and every keyboard-routed remap target (the companion keyboard is player 1's). While External Controllers is open, a press of Guide (PS, Home) still lights that controller's row, as any button of any controller does (the report is taken from the raw press before this gate, §10.4); it never vibrates anything.
   **View sent as KEY_BACK.** Some pads send their View/Select as KEY_BACK from the driver (the Xbox One S on Bluetooth: `Vendor_045e_Product_02fd.kl` maps key 158 to BACK; other Xbox firmwares, OA-77 item 10). For a member in **slots 2..16 or waiting**, the source stage turns that KEY_BACK into BTN_SELECT before the slot, so player 2's Select (the arcade coin) still works instead of being dropped by this rule. For a member in **slot 1** nothing changes: it keeps sending KEY_BACK as today, so player 1's View still does the 3 s Back hold, Android Back, and Joey64's, hakuX's and Dolphin's Back menus (req 10: nothing about player 1's buttons changes). The choice follows the member's slot like ABXY Swap (§7.3): a member moving into or out of slot 1 has a View held across the move released first. For the row light (§10.4) that button counts as Select for every member, whatever it is sent as. Which pads send View as KEY_BACK is UNVERIFIED (device test).
   **Back that Android makes from other buttons.** Rule 1 stops the KEY_BACK, KEY_HOME and KEY_MENU a slot 2..16 would send. Android can still make a BACK of its own from a player 2 button: `Generic.kcm` (BASE 0bc531e2, `frameworks/base/data/keyboards/Generic.kcm:517-519`, `:565-567`) gives BUTTON_B and BUTTON_SELECT `fallback BACK` (and BUTTON_A and BUTTON_START `fallback DPAD_CENTER`, `:513-515`, `:561-563`). Every slot uses `Generic.kcm` (no 045e:0b13 kcm overrides it, and all slots share 045e:0b13, so a per-slot kcm is impossible). When the app in front leaves a B or Select unhandled, `PhoneWindowManager.dispatchUnhandledKey` (`pwm/PhoneWindowManager.java:6520-6575`) builds a BACK with the same device id and hands it on to the app through `interceptFallback` (`:6685-6696`): an Android game that ignores B, an emulator's Android-view menu, or Joey64 (an unhandled BUTTON_B becomes BACK and opens its pause menu) would then close or leave for everyone. So PhoneWindowManager gives **no BACK, HOME or MENU fallback** for a key that is not player 1's (§11), which completes this rule. DPAD_CENTER fallbacks are left alone: they confirm a focused item, which is what players 2..N do in a game's own screens.
   **Why Back and Guide are here, and what it costs.** Back, Home and Guide drive Android itself: Back closes or leaves the app in front (an Android game, an emulator activity), Home leaves it, and both are what PhoneWindowManager's Back hold and Nano's menus act on. They are menu keys under req 8. The filter does not change any emulator's binds (req 10), but it has one visible side effect: **an emulator menu bound to Back or Guide opens only for player 1** (Joey64's pause menu, hakuX's and YabaSanshiro 2's menus, Dolphin's, a RetroArch autoconfig menu bind on Guide if the stock profile has one). Today every controller feeds the one virtual pad, so any controller could open them. The owner confirmed keeping the filter ("Yes, keep blocking them.", §23, settled: Back/Guide).
2. **App player limit.** While an app is in front, slots above its limit send nothing. The limit comes from a shipped table, `/system/etc/gammapad/players.txt` (`<package> <limit> [standby=<n>] [menu]`); Nano's runners and drastic-nano are named by Nano's `session` property (§7.8). Unknown packages: 16. The shipped rows are in §15.0; single-player emulators and Vita3K are at limit 1 (owner decisions Q16, Q17), so only player 1 reaches them.
3. **Menu context.** When no game or app has the pad (§8.1), slots 2..16 send nothing. Slot 1 always passes. A **Nano runner session** (Quick Resume's LibretroRunner, DrasticRunner: Nano's `session` property names `runner:libretro` or `runner:drastic`, or `sys.gammaos.drastic_nano.session` is 1) is a game, not menu context, unless a Nano overlay takes the pad over it (`show_overlay` 1 and not touch-only, or `drop_input` 1): the runner's own limit (8, or 1) applies instead. Without this, slots 2..8 would be silenced in the runner, because Nano is in front and no app has focus (`appHasFocus` false), and the same game would see one player in the runner and up to eight after the hand-off to RetroArch.

When a slot becomes gated, gammapad writes a release for everything it holds and centres its axes (from `heldMask`), so no game keeps a stuck button. When it is ungated, a button still held is ignored until let go.

Cost: rule 1 is one bit test on slots ≥ 2; rules 2 and 3 compare the slot number with one cached limit that the property-wait thread updates. Nothing per frame.

### 7.6 Modes and chords inside gammapad

- **BrowserMode, MouseMode, ScreenMapMode** (`GamepadManager.h:184-187`): toggled only by player 1 (they are actions and hotkeys), and while on they take **slot 1's** input only. Their passthrough and flush writes (`GamepadManager.cpp:1306-1316`, `:1408-1438`) go to slot 1. `inputLost` on release (`:1254-1257`) is per member.
- **Combos and press actions** (`combo_map`, `act*`, `pa*`, `GamepadManager.cpp:1120-1130`, `:1633-1636`) fire only for members in slot 1: they are Thimsy's (gammapad's) user hotkeys (req 9), not an emulator's binds.
- **TriggerGate and Trigger Keys.** Gate state is per slot, so a player 2 trigger is never held back by player 1's chord. Only slot 1's chords can arm: `triggerChordAllowed` (`:1180-1202`) gains `slot == 1`. The trigger release on pad loss (`:1248-1261`) is per slot. **One Trigger Keys device, player 1's, unchanged:** "Thimsy Trigger Keys" (045e:0f02, phys `gammapad-triggers`) exists only so PhoneWindowManager sees L2/R2 in Thimsy's chords (`gammapad/TriggerGate.h:1-43`), and only player 1's chords count, so only slot 1's trigger crossings are sent on it; slots 2..16 get none. Its name, phys and the exact-name checks on it (`ThimsyDeviceKeys`, test_trigger_policy_keys.py, the Settings skips in §13) stay as they are. Every slot still has its triggers as axes (and BTN_TL2/BTN_TR2) on its own pad device.
- **DockWake** (`gammapad/DockWake.h:16-29`): any press on any slot wakes a docked screen, unchanged. Waking is not control; it opens nothing.

### 7.7 Force feedback per slot, and the Vibrate button's rumble

- Each slot's uinput fd takes its own FF uploads and erases (today one fd: `GamepadManager.cpp:126-133`, `:1522-1546`). Play goes to that slot's members only.
- **Slot 1:** today's Auto rule (`gammapad/RumbleRoute.h:72-109`): the last-pressed member with a motor, else the built-in motor, else a named Vibration Device.
- **Slots 2-16:** every member with `FF_RUMBLE`, so two pads sharing a player both rumble. A member without a motor gets nothing; the Cube never buzzes for player 2.
- A slot's FF reaches Android and Dolphin: EventHub gives a device with `FF_RUMBLE` the VIBRATOR class (`EventHub.cpp:2460-2461`), and Dolphin adds motors from the device's vibrator manager (`Android.cpp:777-806`), so each slot has its own "Motor 0" (device test).
- **A member that moves to another slot leaves its old slot's effects behind.** Today each node's `ffEffects` maps a virtual effect id to the physical id it was uploaded as, filled lazily by `playOnPad` (`ForceFeedback.cpp:293-317`, `GamepadManager.h:39-40`), and there was only one virtual device, so a virtual id meant one effect. With a uinput device per slot, virtual id 0 in slot 2 and virtual id 0 in slot 3 are different effects. So on every **Part** (a reassignment, the Merge toggle, a waiting pad taking a number, a departure), gammapad stops every effect playing on the member's nodes from the old slot, erases each physical effect in their `ffEffects` with `EVIOCRMFF`, and clears the map, except the `kVibrateEffectKey` (-2) entry of a Vibrate buzz still playing (it is erased by its own timer, below). The next play from the new slot uploads that slot's effect afresh. Without this, a pad moved from slot 2 to slot 3 would play slot 2's effect 0 when slot 3's game plays its effect 0. Cost: a few ioctls per move; nothing per play. T-G27.

**The Vibrate button's rumble (req 11).** One short buzz on one physical controller, asked for by Nano when player 1 presses Vibrate in External Controllers (§10.4). A press on the controller itself never starts it (that was the earlier design, now replaced).

- **Who asks:** only Nano, and Nano only on a Y press from player 1 (slot 1's devices, or a tap on the prompt on the touch screen) while External Controllers or its picker is on top (§10.4, §10.5). Players 2..16 never reach Nano's menu input (§8.2), so they cannot ask.
- **The channel:** a new command property, `sys.gammaos.gamepad.vibrate` = `<seq> <member id>` (§7.8), written by Nano, in the same shape and with the same seq rule as `assign` (the Linux format, `linux-next:libthimsy/include/thimsy/padd_protocol.h:79-84`): gammapad acts on each new seq once; a value already there when gammapad starts is an earlier run's and is never acted on; an unknown or departed member id is answered `gone`. The property-wait thread (§7.2) wakes the epoll loop, so the buzz starts within milliseconds instead of at the 1 s property poll (`GamepadManager.cpp:42`). A property, not the slots file, because the slots file flows only gammapad → readers (§7.8), and every Nano → gammapad command is already a property (`assign`, `identify`, `session`), so the seq handling and the SELinux rule are shared.
- **Only while the screen is open:** gammapad accepts `vibrate` only while identify mode is on (`identify` on, §10.4), so a stray or stale value at any other time buzzes nothing.
- **The effect:** `FF_RUMBLE`, `strong_magnitude` = `weak_magnitude` = 0xB333 (70 %), `replay.length` = 400 ms. Long and strong enough to feel in a hand or hear on a table; the slot's game effects are not touched.
- **How it plays on one physical controller:** on every node of member M that has `FF_RUMBLE` (`hasFF`, `GamepadManager.h:33`), gammapad uploads the effect with `EVIOCSFF` (id -1, the kernel picks the physical id) and plays it with an `EV_FF` write of value 1. These are exactly the calls of `ForceFeedback::playOnPad` (`gammapad/ForceFeedback.cpp:293-317`); they are factored into one helper, `ForceFeedback::playOnce(PhysicalDevice&, const ff_effect&, int key)`, that both `playOnPad` and Vibrate call, so there is one upload-and-play path. The physical id is kept in that node's `ffEffects` map (`GamepadManager.h:39-40`) under a reserved key, `kVibrateEffectKey = -2` (virtual effect ids from the slots' uinput devices are ≥ 0, so it never collides with a game's effect), and erased with `EVIOCRMFF` 100 ms after the buzz ends, by a timerfd in the epoll loop. So Vibrate never keeps one of the controller's effect slots for a game.
- **Only that controller:** the buzz bypasses the slots. It goes to M alone: not to the other members of M's player, not to the slot's virtual device (no app ever sees it), and never to the handheld's own motor (the PWM bridge, `ForceFeedback::playBuiltIn`, `ForceFeedback.cpp:341-361`). The built-in controls have no Vibrate (§10.2).
- **Rate limit:** per member, a request that arrives less than 1 s after M's last accepted buzz began (`lastVibrateMs`, §7.2) is dropped and answered `busy`; a held Y does not repeat (Nano acts on the press only). Across different members there is no limit: only player 1 can ask, one press at a time, so at most a few buzzes per second ever play. The 400 ms buzz inside a 1 s window also keeps a Bluetooth pad's link from being flooded.
- **No motor:** a member with no `FF_RUMBLE` node is answered `nomotor` and nothing is played. Nano hides the prompt for such a row anyway (§10.4), so this answer only covers a slots file that was a moment out of date.
- **Failure:** an `EVIOCSFF` or `EV_FF` write that fails (the controller's effect table full, a Bluetooth link dropping) is logged and answered `fail`.
- **The answer:** `sys.gammaos.gamepad.vibrated` = `<seq> <ok|busy|nomotor|gone|fail>` (§7.8), written once per request, so Nano can show a note under the row (§10.4).
- **Waiting controllers** (§5.7) can be vibrated: gammapad has grabbed them, so it holds their fds.
- **Linux:** padd plays the same effect through its `Rumble` core on the same request, on its own key `sys.thimsy.padd.vibrate` (§19).

### 7.8 What gammapad publishes and reads

**The slots file** `/data/misc/gammapad/slots`, written to a temporary name and renamed on every change:

```
boot 6f1c0b2e-...                      (boot_id, §5.8)
session 41                             (the last `session` seq gammapad has applied)
merge 1
slot 1 live
slot 2 live
slot 3 live
slot 4 idle
pad 1 1 builtin auto norumble 484b:1101:0100 - retrogame_joypad
pad 7 1 ext auto rumble 045e:0b13:0517 aa:bb:cc:dd:ee:ff Xbox Wireless Controller
pad 9 2 ext auto rumble 054c:0ce6:8111 11:22:33:44:55:66 DualSense Wireless Controller
pad 12 3 ext manual rumble 057e:2009:0111 77:88:99:aa:bb:cc Pro Controller
pad 13 3 ext manual norumble 2dc8:6101:0100 - 8BitDo SN30 Pro
pad 14 0 ext waiting rumble 045e:0b13:0517 dd:ee:ff:00:11:22 Xbox Wireless Controller
seen 2 auto 12:34:56:78:9a:bc
seen 5 manual 2dc8:3106:8BitDo Ultimate 2.4G:usb-xhci-hcd.0.auto-1.2
```

`pad <member id> <player, 0 = waiting> <builtin|ext> <auto|manual|waiting> <rumble|norumble> <vid:pid:version> <uniq> <name>`: every field up to and including `<uniq>` is a single space-free token; `<uniq>` is the device's uniq with every byte outside `[0-9A-Za-z:._-]` percent-encoded (`%20` for a space, `%25` for `%`), or `-` when empty; `<name>` is the rest of the line after that space and is taken as it is, colons and spaces included. (An earlier draft joined uniq and name with colons; a Bluetooth uniq contains colons itself and a USB serial has no fixed length, so the two could not be told apart.) `seen <player> <auto|manual> <controller key>` = a remembered number (§5.4): a controller that left earlier in this boot, with the number it had and whether it was set by hand; the key (the uniq, else vid:pid:name:USB path, as `Member::key`, §5.1) is read to the end of the line, since it can contain colons and spaces. Nano does not list `seen` lines (only connected controllers appear in External Controllers); they exist so a gammapad restart within the same boot keeps them (§5.8). At most one `seen` line per controller key; at most 64 are kept (the oldest dropped first), so the file stays small. `rumble` = the member has a motor (any node with `FF_RUMBLE`, §7.2): Nano shows the Vibrate prompt only on such rows (§10.4). The built-in pad's line always says player `1` and `auto` (it is never hand-set or waiting, req 13), and there is never a `seen` line for it; a re-read after a gammapad restart puts the built-in controls in slot 1 whatever the line says. It says `norumble` because its own node has no `FF_RUMBLE`; the handheld's motor is reached through the PWM bridge, and the built-in row has no Vibrate anyway. `slot <n> <live|idle|standby>`. A property alone cannot hold this: values are capped at 91 bytes, which is why `pwm/PhoneWindowManager.java:3074-3076` trims `bmap_dev`.

**Properties:**

| Property | Writer → reader | Value | When |
|---|---|---|---|
| `sys.gammaos.gamepad.slots_gen` | gammapad → all | counter | after every rename of the slots file |
| `sys.gammaos.gamepad.assign` | Nano → gammapad | `<seq> <member id> <player 1..16, 0 = Automatic>`, the Linux format (`linux-next:libthimsy/include/thimsy/padd_protocol.h:79-84`, `:124`) | a reassignment |
| `sys.gammaos.gamepad.identify` | Nano → gammapad | `<seq> on` or `<seq> off` | External Controllers (or its picker) opened or closed: identify mode, which allows `vibrate` and turns on `pressed` |
| `sys.gammaos.gamepad.vibrate` | Nano → gammapad | `<seq> <member id>` (the `assign` shape) | player 1 pressed Vibrate on that controller's row or picker (§7.7, §10.4); acted on only in identify mode |
| `sys.gammaos.gamepad.vibrated` | gammapad → Nano | `<seq> <ok\|busy\|nomotor\|gone\|fail>`, the seq of the request it answers | once per `vibrate` request |
| `sys.gammaos.gamepad.pressed` | gammapad → Nano | `<seq> <member id> [<member id> …]`: the member whose press caused this write first, then every other member reported in the last 250 ms, newest first, as many as fit in the 91-byte value | in identify mode, a button press (§10.4: face, shoulder, trigger, Start, Select, stick click, Guide, a D-pad direction) on **any** member: player 1's (the built-in pad, the merged pad, a hand-set player 1), players 2..16 and waiting pads, for its row light (req 12); at most one write per 250 ms per member. For a slot 1 member the press also goes on to slot 1 as normal input; the report is a side channel, not input. The list keeps a second controller's report that lands before Nano's next check from being overwritten (Nano reads the value once per loop pass, §10.5) |
| `sys.gammaos.gamepad.session` | Nano → gammapad | `<seq>;<package or runner>`; `<seq>;` (empty) when a Nano runner ends | before a launch, and when a runner stops. **gammapad acknowledges every new seq**, whether or not any slot changes: it applies the session (limit, standby slots, the end of the previous session, §7.9), rewrites the slots file with `session <seq>`, and bumps `slots_gen`. Nano waits up to 300 ms for the slots file's `session` line to reach **its** seq (not just for any `slots_gen` move), then launches anyway and logs it. So a launch that changes no slot (PPSSPP, RetroArch with one pad) is acknowledged within milliseconds and never waits the full 300 ms |
| `sys.gammaos.gamepad.fg_pkg` | system_server → gammapad (exists: `GammapadVibrationBridge.java:226-248`) | package | focus changes; ES-DE and other launches are seen here |
| the Merge key `persist.gammaos.gamepad.merge_external` (§14) | Nano, Settings, LineageParts, TvSettings, the Toolbox → gammapad | 0 / 1 | a toggle |

#### 7.8.1 SELinux

**Today (read in the patched tree and BASE):** the whole `sys.gammaos.` prefix is `persist_gammaos_prop` (`system/sepolicy/private/property_contexts:1693`). That type is set by Nano and drastic-nano (both run as `bootanim`: `file_contexts:273`, `:275`; `bootanim.te:58`), `system_app` (`system_app.te:206`), `system_server` (`system_server.te:1643`) and gammapad (BASE `system/sepolicy/private/gammapad.te:9`), and read by every app (`app.te:564`). gammapad runs in its own domain `gammapad` (BASE `gammapad.rc`: `seclabel u:r:gammapad:s0`, user `system`; `gammapad.te:1-5`), which is **permissive** today, as `bootanim` is (`bootanim.te:3`). `/data/misc/gammapad` is made `0777 system system` by `gammapad.rc` (`on post-fs-data`) and has no context of its own, so it and its files are `system_data_file`; gammapad already writes there (`gammapad.te:25-26`) and `bootanim` reads and writes `system_data_file` (`bootanim.te:138-139`).

So with no change, `assign`, `identify`, `vibrate` and `session` could be written by any system app, which contradicts "only Nano may set `vibrate`". New entries (phase 3):

```
# property_contexts (after the sys.gammaos. prefix line, so these win)
sys.gammaos.gamepad.assign     u:object_r:gammaos_gamepad_cmd_prop:s0    exact
sys.gammaos.gamepad.identify   u:object_r:gammaos_gamepad_cmd_prop:s0    exact
sys.gammaos.gamepad.vibrate    u:object_r:gammaos_gamepad_cmd_prop:s0    exact
sys.gammaos.gamepad.session    u:object_r:gammaos_gamepad_cmd_prop:s0    exact
sys.gammaos.gamepad.slots_gen  u:object_r:gammaos_gamepad_state_prop:s0  exact
sys.gammaos.gamepad.pressed    u:object_r:gammaos_gamepad_state_prop:s0  exact
sys.gammaos.gamepad.vibrated   u:object_r:gammaos_gamepad_state_prop:s0  exact

# property.te
type gammaos_gamepad_cmd_prop, property_type;     # Nano -> gammapad commands: Nano only
type gammaos_gamepad_state_prop, property_type;   # gammapad -> readers: gammapad only

# bootanim.te (Nano, drastic-nano)
set_prop(bootanim, gammaos_gamepad_cmd_prop)
get_prop(bootanim, gammaos_gamepad_state_prop)
# gammapad.te
get_prop(gammapad, gammaos_gamepad_cmd_prop)
set_prop(gammapad, gammaos_gamepad_state_prop)
# system_server.te (PhoneWindowManager reads slots_gen)
get_prop(system_server, gammaos_gamepad_state_prop)
```

`fg_pkg` stays `persist_gammaos_prop` (system_server already sets it). The Merge key and `persist.gammaos.gamepad.enable` stay under `persist.gammaos.` (`persist_gammaos_prop`), which every writer listed above already may set and gammapad and system_server (inputflinger runs inside it, for §6.4 step 3) already may read (`gammapad.te:8`, `system_server.te:1644`). drastic-nano needs `get_prop` on the state type too; it is in `bootanim`, so the `bootanim` line covers it.

**The slots file:** it stays in `/data/misc/gammapad` as `system_data_file`, written by gammapad as mode 0644 (temp name, then rename). Readers: Nano and drastic-nano (`bootanim`, already allowed, `bootanim.te:138-139`) and system_server (already allowed to read `system_data_file` files by stock policy; UNVERIFIED for this exact path, device check). No new file type is needed; one could be added later if gammapad's domain is made enforcing.

What remains to check on the device is only that no denial is logged with the domains made enforcing for a test (§24).

### 7.9 Slot lifecycle

- **Slot 1 always exists** while gammapad runs, and always has the built-in controls as a member (req 13, §5.10). YabaSanshiro 2 gives P1 no input when P1's device is missing (`PadManagerV16.kt:619-631`), and Joey64 pauses for a missing bound pad.
- **Slots 2..16 exist while** they have a member, or are idle during a session (§5.3), or are standby for the session's app (Joey64, §15.7). So with 2 controllers apps see 2 players, not 4. Emulators that plug ports by presence see exactly the players present: Dolphin GC (§15.3), hakuX (`data/Controllers.kt:315-319`), M64Plus FZ at launch (`GamePrefs.java:609-625`), ARMSX2 at boot (`MainActivityRuntime.kt:1141-1144`).
- **Session edges.** Start: Nano's `session` property (with the package, so standby slots and the limit are in place before the app reads its pads), or an `fg_pkg` change from home or Nano to a package that is not a resumed one (ES-DE launches: the session starts as the app comes to the front, best effort, accepted by the owner, Q15; §15.12). End: home or Nano in front with no game suspended, **or a session start for a package (or runner) other than the current session's**, even while the earlier game is still suspended: that start first ends the old session, then begins the new one. At the end, idle and standby slots are removed (the new session then creates its own standby slots). So game B, started while game A sits suspended with a departed player 2's slot still idle, sees exactly the controllers connected, as it would if launched fresh (req 2, req 3); if game A is resumed later, its player 2 port reads unplugged, which is true (that player left). A `session` for the **same** package (Nano relaunching or resuming the suspended game) continues the session and keeps its idle slots. A runner's end (`<seq>;`) ends the runner's session the same way.
- **Re-creating slots** happens only for a trigger-mode change (the capability set is fixed, §6.1), a gammapad restart and `gammapad_restore`: all slots in order 1..N, each destroyed before it is created again (§6.4 step 4). Hotplug never re-creates a slot. Init plans first, then creates slot 1 once.

### 7.10 Hide source

`hide_source` stays on by default (`GamepadManager.cpp:239`), and slots need it: M64Plus FZ ignores unmapped devices once a map exists (`PlayerMap.java:82-86`); ARMSX2 and Flycast give unpinned devices ports in press order; Dolphin would list grabbed raw pads. With Hide Source Device Off, raw pads stay visible but silent with controller numbers 17+ (§6.4); the row's help text says so.

---

## 8. Menus belong to player 1

### 8.1 What counts as a menu, and how players 2..16 are kept out

"Player 1" is every member in slot 1: always the built-in controls (req 13), plus the merged pad and any external set to Player 1 by hand. Because the built-in controls are always player 1 on every supported device (§5.10), there is always someone who can use the menus and Thimsy's hotkeys; no rule opens the menus to other players while gammapad runs.

**With Controller Enable off** (gammapad not running) there are no players, and **every controller** drives the menus and Thimsy's hotkeys, exactly as today (owner decision Q18), so a docked user who turned Controller Enable off can never be locked out. This needs no extra code: both layers below key on gammapad's slot devices, and none exist. Nano's per-fd filter drops raw gamepad nodes (value −1, §8.2) only while a slot node exists, so with none every raw pad passes; PhoneWindowManager's `nanoPlayerOneKey` returns true while gammapad is not running (§11); gammapad's gate does not exist. Considered and not chosen: only the built-in controls when Controller Enable is off (a docked user with the handheld out of reach would have no way into the menus).

**While player 1 has the Quick Menu (or another Nano overlay that takes the pad) open over a game,** the game gets nobody's input, player 1's included, as today; the game keeps running (owner decision Q19). Two things already do this and stay: the dispatcher drops all app input while `drop_input` is 1 (`InputDispatcher.cpp:4741-4757`), and gammapad's menu context (below) silences slots 2..16. Considered and not chosen: letting players 2..16 keep playing while player 1 is in the menu (it would need a per-device change to Android's input dispatch, and the game would run on with player 1 idle).

Two layers, so that a reader that bypasses one is still covered:

1. **At the source (gammapad, §7.5 rule 3).** In menu context slots 2..16 write nothing. Menu context is gammapad's existing "over an app" test inverted, plus the menu packages:
   - no app has focus by `appHasFocus` (`TriggerGate.h:91-97`: no `app_launched`, Nano's own home, or `android`, `systemui`, `launcher3` or `shadercontrol` in front) **and no Nano runner session is live** (below); **or**
   - a Nano overlay takes the pad over a game or a runner: `show_overlay` 1 and not touch-only, or `drop_input` 1, or `rescue_active` 1 (properties already cached in `GamepadManager.h:225-239`); **or**
   - the package in front is a menu app in `players.txt` (marked `menu`, limit 1, §15.0): ES-DE `org.es_de.frontend` and `org.es_de.frontend.galaxy`, Trebuchet `com.android.launcher3`, `com.android.settings`, TvSettings `com.android.tv.settings`, `org.lineageos.lineageparts`, the setup wizard `org.lineageos.setupwizard`, `com.android.systemui`, `android`, the permission prompts `com.android.permissioncontroller` (and `com.google.android.permissioncontroller` where an image ships that one), the file picker emulators open `com.android.documentsui`, the package installer `com.android.packageinstaller`, the Android Games launcher `org.thimsy.androidgames`, `com.gammaos.shadercontrol`.
   - **Not** menu context: a **Nano runner session** (Quick Resume's LibretroRunner and DrasticRunner run inside Nano with no app in front, so `appHasFocus` is false there; gammapad's existing test even says it never holds triggers back "while Nano, drastic-nano or the overlay reads the virtual pad", `GamepadManager.cpp:1181-1191`). gammapad knows the runner is live from Nano's `session` property (`runner:libretro`, `runner:drastic`, until Nano writes the empty session at the runner's end) and from `sys.gammaos.drastic_nano.session`. There the runner's limit applies (§7.5 rule 2: 8, or 1), so players 2..8 reach the runner's ports (§15.2). A Quick Menu opened over the runner (`show_overlay` 1, not touch-only) is menu context again.
   - **Not** menu context: Dual Screen's touch-only Quick Menu and Applications over a game. The game keeps the controller there (HOTKEYS.md, "In Dual Screen over a game"), so every player keeps playing. That includes External Controllers opened there (§10.6).
2. **At each reader.** Every program that reads evdev nodes for menus takes navigation only from slot 1's nodes (phys `gammapad-virtual:p1`) and Thimsy's own key devices (the Trigger Keys `gammapad-triggers`, the companion keyboard), and from non-gamepad nodes (touch, power, volume, keyboards, a slot-1 member's companion nodes). It drops slot 2..16 nodes, and, while any slot node exists, raw gamepad nodes that are not slot devices (−1, §8.2). The slot number is read once per fd at open with `EVIOCGPHYS` (and the node's key and axis bits for the raw-pad class) and kept in a per-fd array, so the check per event is one array load. A companion node of a player 2..16 member needs no reader rule: gammapad holds it with `EVIOCGRAB`, so no reader gets its events (§5.9).

### 8.2 Every input path

| Path | Today | Change | Who |
|---|---|---|---|
| Nano's home menus in every theme, the Settings tree, the OSK, Button Map, setup wizard, prompts | `pollInput` reads every opened fd (`nano/NanoMenuInput.cpp:3162-3163`), opened in `openInputDevices` (`:78-121`) and on hotplug (`:123-258`) | `mFdPlayer[fd]` set at open: N for phys `gammapad-virtual:p<N>`; **−1** for a raw gamepad node, that is a node with EV_ABS (ABS_X or a hat) and a key in BTN_JOYSTICK..BTN_THUMBR (BTN_GAMEPAD, BTN_SOUTH or BTN_JOYSTICK) that is not a slot device; 0 for every other node (touch, power, volume, keyboards, gpio-keys, Thimsy's own key devices). In `pollInput`, right after `nextInputEvent` (`:1632-1646`), an event is dropped before any handling when `mFdPlayer[fd] >= 2`, or when `mFdPlayer[fd] == -1` while any slot node is open (so with Controller Enable off, Q18, every raw pad still drives the menus). The same filter in `anbernicPhysicallyDown` (`:2807-2817`), which reads key state from every fd. | Nano |
| Nano's runners (Quick Resume) | the runner's own evdev loop reads every fd in `mInputFds`, not `pollInput` (`nano/NanoMenu.cpp:3655-3700`: the 3 s Back hold, the Back short press that pauses the hand-off, and every game button to port 0) | game buttons go to the fd's port (slot N → port N-1, §15.2); the Back press and hold and Nano's chords there are taken only from slot 1's fds and non-gamepad fds (the same `mFdPlayer` test). Slots ≥ 2 never send Back anyway (§7.5 rule 1); the test also keeps a raw pad's Back out | Nano |
| The Quick Menu overlay (GPU, over a game or as the launcher) | the same `pollInput` in overlay mode; the dispatcher drops all app input while `drop_input` is 1 (`InputDispatcher.cpp:4741-4757`, `:1274-1287`, motion `:4878-4881`) | the same per-fd filter; gammapad's menu context also silences slots 2..16 | Nano, gammapad |
| The CPU Quick Menu (nano-rescue) | opens every `/dev/input/event*` (`nano/rescue/nano_rescue.cpp:797-805`) | the same phys and raw-pad check when a node is opened (the same −1 class); slot ≥ 2 nodes and, while a slot exists, raw pad nodes are read and discarded | nano-rescue |
| drastic-nano's own menu | opens every node (`drastic-nano/InputMap.cpp:124-138`) | the same phys and raw-pad check for its menu and chords; its DS game input already comes only from slot 1 (limit 1, §15.0) | drastic-nano |
| Control Center | finds its key device by name, `persist.gammaos.nano.cc.keydev` (default "Xbox Wireless Controller", `nano/NanoControlCenter.cpp:1349-1353`) | default "Thimsy Player 1"; a stored old name is migrated (`slots56`) | Nano |
| ES-DE home, Android Settings, TvSettings, LineageParts, the setup wizard, the launcher, system UI, the Android Games launcher | Android dispatch from every device | gammapad's menu context (menu packages) silences slots 2..16 | gammapad |
| Android system screens over a game (permission prompts, the file picker an emulator opens for a folder, the package installer) | dispatch from every device | covered when `fg_pkg` changes to one of the `menu` packages (`android`, `com.android.systemui`, `com.android.permissioncontroller`, `com.android.documentsui`, `com.android.packageinstaller`; §15.0). That `fg_pkg` changes for each such screen (a dialog in another app's task may not move it) is UNVERIFIED (device test); a screen it misses is added to `players.txt` | gammapad |
| Back made by Android from a B or Select an app leaves unhandled (`Generic.kcm` fallback) | `PhoneWindowManager.dispatchUnhandledKey` sends BACK from any device | no BACK, HOME or MENU fallback for a key that is not player 1's (§7.5 rule 1, §11) | PhoneWindowManager |
| A raw gamepad gammapad does not grab (§5.9) | every reader | Nano, nano-rescue, drastic-nano and PhoneWindowManager: not player 1 while gammapad runs. Apps that read it themselves (ES-DE, Android D-pad navigation) still see it: §23.3 item 2 | Nano, PhoneWindowManager |
| A companion node of a player 2..16 or waiting member (Share, AC Back/Home, a touchpad) | every reader | grabbed by gammapad (`EVIOCGRAB`), so no reader gets it (§5.9) | gammapad |
| The External Controllers screen | (new) | player 1 alone drives it, the Vibrate button (Y) included (req 11); every controller's press is also reported by gammapad (`pressed`, from its raw presses) and lights that controller's row (req 12). A press from players 2..16 or a waiting pad reaches Nano **only** as that report: it never navigates, never moves the cursor and never vibrates anything. A press from player 1 reaches Nano twice, by design: as slot 1 input through the per-fd filter (it navigates) and as the report (it lights player 1's own row) (§10.4) | gammapad, Nano |

Every row has a unit test (§20).

---

## 9. Thimsy's hotkeys belong to player 1; emulator binds stay as shipped

### 9.1 Thimsy's own chords

| Hotkey | Detected in | Change |
|---|---|---|
| Anbernic chords (save, load, fast forward, rewind, disc, quit hold), the hotkey combo, the Quit Game Button, Back held 3 s, the 10 s recovery hold, Anbernic + Start (Applications), + Select (shader), + Button Map Button, + Switch Screen | PhoneWindowManager's chord detector, all gated by `nanoChordKey = (policyFlags & FLAG_INJECTED) == 0` (`pwm/PhoneWindowManager.java:8001`, used through `:8272`); the Back hold `nanoBackHoldKey` (`:3325-3340`) | `nanoChordKey` also requires `nanoPlayerOneKey(event)` (§11). A key from slots 2..16, a waiting pad, a player 2..16 companion node (grabbed anyway, §5.9) or an ungrabbed raw pad is then never a chord key: it neither arms, completes nor cancels player 1's chord or hold. |
| The same chords in Nano's own menus (the Quick Menu on the Anbernic release, Start + Select, the button map chord) and in Nano's runners | Nano's evdev chord trackers (`pairsRefresh`, `nano/NanoMenuInput.cpp:1650-1667`; `quickMenuButtonReleased`, `:2083`; `functionHomeTick`, `:2098`) | the per-fd filter of §8.2: slots ≥ 2 and raw pads never reach them; in a runner, the runner loop's same test (§8.2) |
| drastic-nano's chords | drastic-nano's evdev reader | its phys check (§8.2) |
| gammapad's trigger chords, combos, press actions and mode toggles | `triggerChordAllowed` (`GamepadManager.cpp:1180-1202`), combos (`:1120-1130`) | slot 1 only (§7.6) |
| Guide/PS/Home and Back on an external pad | reach PhoneWindowManager as BUTTON_MODE or BACK from any pad (BTN_MODE is a function key, `kFunctionKeys`, `TriggerGate.h:67`) | never sent from slots 2..16 (§7.5 rule 1), and Android's own BACK/HOME/MENU fallback is not given for a key that is not player 1's (§11). Side effect on emulator menus bound to them: §9.2, §23 settled: Back/Guide |

### 9.2 Emulator-side hotkey binds: unchanged (req 10)

**Rule.** No emulator's hotkey binds or menu buttons are changed, turned off, moved or migrated by this design (owner, 2026-12-20: "Don't change the hotkey setup for emulators."). Every file and key below stays as Thimsy ships it today, and Nano's existing provisioning of them (`mods/hotkeys/*.json`, RetroArch's 2 ↔ 7 menu-combo move in HOTKEYS.md) keeps working exactly as now. Requirement 9 applies to **Thimsy's** hotkeys (§9.1), not to these.

**Thimsy's Universal Hotkeys inside emulators** reach them as **injected keyboard keys** (F2, F4, F6, F7, F8: keycodes 132-138) from `KeyCharacterMap.VIRTUAL_KEYBOARD` (`pwm/ThimsyHotkeyController.java:482-485`), or as RetroArch network commands. They are Thimsy's: PhoneWindowManager starts them only from player 1 (§9.1), and the emulator's bind for the injected key is unchanged.

**What changes is only who can reach an emulator's own binds,** as a consequence of each controller now being its own player device instead of one shared virtual pad:
- binds an emulator reads only on player 1's port: now player 1's (as they were for everyone today, because everyone was player 1);
- binds an emulator reads from every controller: still every controller, as today;
- binds on **Back or Guide**: player 1 only, because those are system keys that slots 2..16 never send (§7.5 rule 1). This is the one side effect of the design on emulator menus; the owner confirmed it ("Yes, keep blocking them.", §23, settled: Back/Guide), because Back and Guide also drive Android's own screens;
- binds in apps with a player limit below the player's number (single-player apps, limit 1): the app gets nothing from that player at all (§7.5 rule 2; single-player apps and Vita3K are at limit 1 by owner decisions Q16 and Q17).

| Emulator | Its own pad hotkeys and menu buttons (as shipped, unchanged) | Who reaches them after this change |
|---|---|---|
| RetroArch | Hotkey binds (Select + L2 / R2 / R1 / A, HOTKEYS.md "Select stays RetroArch's own hotkey button") read only for the hotkey port, player 1 (`input/input_driver.c:5812-5814`). The menu combo `input_menu_toggle_gamepad_combo` (Thimsy ships 2 = L3 + R3; Nano moves it to 7 = hold Start when Thimsy's combo is L3 + R3, HOTKEYS.md) is checked on the bits of **all** ports (`runloop.c:5643-5653`; every port's RetroPad bits are gathered at `input_driver.c:6895-6921`). A menu toggle bound in the pad's autoconfig works on **any** port (`:5726-5774`); `Thimsy Player.cfg` carries exactly the menu and hotkey binds of the stock Xbox profile the virtual pad uses today (§15.1.2). `all_users_control_menu` stays false, its default and what Thimsy ships (`config.def.h:974-976`), so only port 0 navigates RetroArch's menu once it is open (`input_driver.c:6916-6921`). | Select hotkeys: player 1. Menu combo: every player 1-8, as today (a player 2 holding Start, or pressing L3 + R3, opens RetroArch's menu; player 1 then navigates it). An autoconfig menu bind on Guide (if the stock profile has one): player 1 only (Guide never comes from slots ≥ 2; §23 settled: Back/Guide). |
| Flycast | `EMU_BTN_MENU` on BUTTON_SELECT in Flycast's default Android gamepad mapping (`android_gamepad.h:358`), used for every device without its own mapping file; the menu opens whatever the port (`gamepad_device.cpp:100-104`; only bitmapped buttons check the port, `:85-90`). Player 1's injected F-keys on `mappings/Android_Virtual.cfg` (`mods/hotkeys/flycast.json`). | Select = menu: every player 1-4, as today (Thimsy writes no per-slot mapping file, §15.4). The F-keys: player 1 (Thimsy's injection). |
| M64Plus FZ | the "Thimsy" profile's function binds (map entries 21, 22, 26 = keys 132, 134, 136; 32 = 97, 100, 111; `mods/hotkeys/mupen64plus-fz.json`) | Players 2-4 use the **same** "Thimsy" profile as player 1 (§15.6), so every player has today's binds. The injected F-keys come only from player 1's device (`inject_device`, below); entry 32's pad keys (UNVERIFIED meaning) answer whichever player presses them, as they answered every controller today. |
| Joey64 | its hotkey button + another button from **any** device (`MainActivity.kt:4646-4652`, `:4664-4667`); single hotkey keys from any device (`:4677`); the pause menu on Back (`:4640-4643`) | Hotkey button and single hotkey keys: every player 1-4, as today. Thimsy's F-key hotkeys: player 1. Pause menu on Back: player 1 only (§23 settled: Back/Guide). |
| Azahar, WatermelonDS | L3 swaps screens and R3 cycles layouts, bound for any gamepad (`mods/hotkeys/azahar.json`, `watermelonds.json`), and Nano's existing L3/R3 take-off while Thimsy's combo is L3 + R3 (HOTKEYS.md) | single-player apps at limit 1 (§15.0): only player 1 reaches anything in them, binds included (Q16: single-player apps take player 1 only) |
| PPSSPP, SeedlessDS, ScummVM, Vita3K, drastic-nano, Shattered Pixel Dungeon | their own pad binds, any device | limit 1 (§15.0; Q16, and Q17 for Vita3K): player 1 only |
| Dolphin | `Config/Hotkeys.ini` binds on `` `Android/0/Virtual:F2` `` etc., the injected keyboard (`mods/hotkeys/dolphin.json`), fully qualified, so they never read the file's `Device` line; Back opens its menu (which devices: UNVERIFIED) | `Hotkeys.ini` is not written or migrated (§15.3). The F-keys: player 1. Back: player 1 only (§23 settled: Back/Guide). |
| ARMSX2 | `pad.*.keycode` hotkeys on injected keys (`mods/hotkeys/armsx2.json`); its own pad menu chord UNVERIFIED | the injected keys: player 1. Its own pad chord, if any: whoever ARMSX2 reads it from (device test); on Back or Guide, player 1 only (§23 settled: Back/Guide). |
| hakuX, YabaSanshiro 2 | the menu on Back; Yaba's F-key handling is Thimsy's patch | Back: player 1 only (§23 settled: Back/Guide). The F-keys: player 1. |

**Once an emulator's own menu is open (who can navigate it).** The rows above are about who can **open** an emulator's menu. Once it is open, it is still that app in front, not one of Thimsy's or Android's menus, so it is not menu context (§8.1): slots 2..limit keep sending. In an emulator whose menu is an Android view (Dolphin's, Joey64's pause menu, hakuX's, YabaSanshiro 2's, M64Plus FZ's in-game menu, Flycast's), player 2's D-pad moves Android's focus (the app turns hat movement into D-pad keys itself) and player 2's A or Start confirms (the app's own handling, or Android's `fallback DPAD_CENTER`), exactly as any controller can today. Only RetroArch keeps its menu to player 1 by its own setting (`all_users_control_menu` false, shipped). Req 8 says "Only player 1 can control **any** of the menus"; this design reads it as Thimsy's and Android's menus, because keeping players 2..N out of an emulator's own menu would need either a change in each emulator (req 10 keeps their setup as shipped, and most are upstream APKs) or a per-device filter inside the app's own view handling, which Android does not offer to system_server. What the design does block there: Back, Home, Guide and Android's BACK fallback from players 2..N (§7.5 rule 1, §11), so player 2 can never close the game or leave the menu by Back. This reading goes to the owner (§23.3 item 1).

**Injected hotkeys and device filters (Thimsy's injection, not an emulator setting).** With a player map, M64Plus FZ drives a player only from a device mapped to it (`PlayerMap.testHardware`, `PlayerMap.java:82-86`), so a key from VIRTUAL_KEYBOARD (id -1) may reach nobody once `playerMap` is written (how M64's provider treats id -1 is UNVERIFIED). Without a fix, Thimsy's own F-key hotkeys would silently stop in M64Plus FZ, although its binds are unchanged. `ThimsyHotkeyController` therefore gains a per-profile option `"inject_device": "player1"`: the key is injected with the device id of "Thimsy Player 1" instead of -1, so it arrives on player 1's mapped device and the shipped "Thimsy" profile binds (keys 132, 134, 136) fire as today. This changes how Thimsy delivers its own keys, not M64Plus FZ's hotkey setup; it is set in `mupen64plus-fz.json` only. Joey64, ARMSX2 and YabaSanshiro 2 are device-tested with the player bindings written and get it only if their F-keys stop reaching them. Dolphin keeps -1 (its binds name `Android/0/Virtual`).

---

## 10. Quick Menu > Controller > External Controllers

### 10.1 Where it sits

- **Today (nano-144):** Quick Menu > Controller (`nano/NanoMenuPS3Menu.cpp:1947`) opens `buildQuickControllerSubmenu` (`:2060-2071`): Controller Bindings, ABXY Swap, DPAD/Analog Swap, Global Sensitivity, Invert Left and Right Stick. Merge Controllers is a row in Gamepad Settings > Controllers (`:2923-2925`, setting `:10091`; Settings tree `nano/NanoMenuSettingsTree.cpp:538-539`).
- **Linux (linux-next):** the same submenu has an **External Controllers** row (`linux-next:nano/NanoMenuPS3Menu.cpp:2147-2149`) opening `buildExtPadsSubmenu` (`:2276-2291`): Merge Controllers, then one row per controller with its number. A row opens a "Player Number" picker (`buildExtPadPicker`, `:2294-2305`); the list is re-read every half second (`extPadsTick`, `:2325-2345`); the Settings tree has the same page (`linux-next:nano/NanoMenuSettingsTree.cpp:553-558`). It reads controllers through `nanoplat::ExternalPads` (`linux-next:nano/NanoPlatform.h:975-991`: `struct ExternalPad` from `:975`, `class ExternalPads` from `:981`; the section runs `:960-992`). All at 6355ac24 (§3).
- **Change:** nano-144 takes the shared screen and `NanoPadMerge.h` from linux-next with the owner56-1 changes below, and gets an Android `nanoplat::ExternalPads` that reads gammapad's slots file and writes `sys.gammaos.gamepad.assign` and `sys.gammaos.gamepad.vibrate`. The shared interface (`linux-next:nano/NanoPlatform.h:975-991`, at 6355ac24) grows by two members on both builds: `ExternalPad::canVibrate` (from the slots file's `rumble` field on Android, from padd's list on Linux) and `virtual bool ExternalPads::vibrate(int id)` (false when the request could not be sent), next to `assign`. One screen on both builds and in both menu styles (PS3 XMB and the Settings tree). Gamepad Settings > Controllers opens the same screen.

### 10.2 Row by row

```
 Quick Menu > Controller > External Controllers            (XMB theme shown; the other themes below)
 +------------------------------------------------------------------+
 | External Controllers                                             |
 |                                                                  |
 |     Merge Controllers                                 On         |  <- toggle; no Vibrate; never lit
 |     Built-in controls                                 Player 1   |  <- always Player 1 (req 13); information only: the cursor can rest here (its description shows) but A, Y and Left/Right do nothing (no picker); no Vibrate; lit when the handheld's own buttons are pressed
 | > ● Xbox Wireless Controller                          Player 1   |  <- the merged pad, shares player 1; the CURSOR row, and also LIT: player 1 just pressed Down on this pad to get here
 |   ● DualSense Wireless Controller                     Player 2   |  <- LIT for 1 s: player 2 just pressed a button on it; the cursor stays where it is
 |     Pro Controller                                    Player 3 * |  <- * = set by hand
 |     8BitDo SN30 Pro                                   Player 3 * |  <- shares player 3; no motor: no Vibrate prompt; a press on it lights it
 |     Xbox Wireless Controller (2)                      Player 4   |  <- same name: numbered
 |     Wireless Gamepad                                  Waiting    |  <- a 17th controller; can be vibrated; a press on it lights it
 |                                                                  |
 |  Choose this controller's player with A, or change it with       |  <- the focused row's description
 |  Left and Right. Two controllers can share a player. Vibrate     |
 |  makes this controller buzz, so you can tell which one it is.    |
 |  A button pressed on any controller lights its row.              |
 |                                                                  |
 |                        ( Y  Vibrate )                            |  <- the Y prompt, only on a row with a motor
 +------------------------------------------------------------------+

 ">" = the cursor (the theme's full focus highlight, moved only by player 1).
 "●" = the row light (a light dot before the name plus a half-strength tint, 1 s; see "Row light" below).
 "*" = a number set by hand.
```

- **The built-in row is information only.** The built-in controls are always player 1 and can never be given another number (req 13), so the row has no Player Number picker and no Left/Right stepping; its value is always "Player 1". The cursor can move onto it with Up/Down, so its description can be read ("The handheld's own controls. They are always player 1 and can't be given another player. Pressing them lights this row."), but A, Y and Left/Right do nothing there and it shows no Y prompt. (An earlier draft called it "not selectable" here while §10.5 let Up/Down move onto it; this is the one rule.)
- **Order:** Merge Controllers; the built-in row (on every supported device; it is missing only in §5.10's defensive case, a profile whose built-in pad was not found); then the controllers by player number, a shared player's controllers together in connection order, waiting ones last.
- **Same names** get " (2)", " (3)" in connection order.
- **A shared row** shows its number like any other, and its description adds "Shares player 3 with 8BitDo SN30 Pro."
- **With no external controller:** one note row, "No external controllers connected" (the Linux text, `linux-next:NanoMenuPS3Menu.cpp:2203`), and no Vibrate prompt.
- **Only connected controllers are listed.** A controller that left keeps its remembered number until the handheld restarts (§5.4: a hand-set one always comes back to it, an automatic one if it is still free), but it has no row while it is away; its row comes back, on that number, when it reconnects. A hand-set row's description says how long the number lasts (§10.3).
- **With Controller Enable off:** the controller list is replaced by the "Needs Controller Enable (Settings > Gamepad Settings)." note; there are no players, and every controller drives the menus as today (Q18, §8.1).
- **The picker** ("Player Number"): **Automatic**, then Player 1..16 (Player 1 in both Merge modes, §5.5). Each row's value is who has that number now ("This controller", a name, or "2 controllers"). The cursor starts on the controller's current number, or on **Automatic** for a waiting controller (it has no number). The picker belongs to one controller, so **Vibrate works in the picker too**, on whichever row the cursor is: it buzzes the controller being assigned, so player 1 can check it is the right one before choosing a number.
- **Which rows offer Vibrate:** every external controller row whose controller has a motor (`rumble` in the slots file, §7.8): the merged pad, a controller set to Player 1 by hand, players 2..16 and waiting controllers alike. Not the Merge Controllers row, not the built-in row (the handheld is in player 1's hands; its motor sits behind the PWM bridge, §7.7), not the "No external controllers connected" note.
- **A controller with no motor:** its row shows **no Vibrate prompt** (Nano draws a button prompt only where the button acts: "Each is shown ONLY where its button actually does that", `nano/NanoMenuRender.cpp:4244-4246`, and `menuYAction` returns null where Y does nothing, `nano/NanoMenuPS3Folder.cpp:191-192`). Its description begins "No vibration motor." and says how to find it instead: a button press on it lights its row, whichever player it is (req 12's fallback). A Y press on that row still answers, so a press is never silently ignored: Nano's short confirmation banner (`photoShowBanner`, `nano/NanoMenuPhotos.cpp:999-1002`, drawn per theme by `drawPhotoBanner`, `:1004-1011`) shows "No vibration motor". Greying the prompt was considered and not chosen: no theme draws a disabled button prompt today, and a hidden prompt matches every other screen.
- **Row light (req 12):** a lit row gets a **light dot** (a filled circle in the theme's accent colour) in a fixed column before the controller's name, and its background is tinted at **half** the theme's focus-highlight strength; both fade out over the last 250 ms of the 1 s. Every row keeps that column empty when unlit, so names never shift. The dot is what makes the light visible on the cursor row too: the cursor row keeps its own full highlight, so there the tint is hidden and the dot alone shows the light. Several rows can be lit at once.
  - **When a row lights:** (a) a button is pressed on that controller (§10.4 lists which inputs count: a face button, shoulder, trigger, Start, Select, stick click, Guide or a D-pad direction; never stick movement), **whoever plays it**: the built-in pad (its "Built-in controls" row), the merged pad, a controller set to Player 1 by hand, players 2..16 and waiting controllers; (b) a Vibrate buzz plays on it (`vibrated ok`, 400 ms, held to 1 s). Both reasons look the same: "this controller just answered". A new report while lit starts the 1 s again.
  - **Never lit:** the Merge Controllers row and the "No external controllers connected" note (they are not controllers). The built-in row lights but stays information only (the cursor can rest on it; nothing acts there; no Vibrate).
  - **Cursor highlight vs row light:** the cursor (">", the full focus highlight) is where player 1 is; only player 1's Up/Down moves it. A light ("●" and the half tint) is where a controller just was pressed or buzzed; it never moves the cursor. So when player 1 moves with the merged Xbox pad, the cursor row moves and the Xbox pad's own row stays lit, wherever the cursor is; when player 1 uses the handheld's buttons, the "Built-in controls" row lights.
  - **Player 1 vibrating another controller lights two rows, as expected:** player 1, holding the Xbox pad A, moves to C's row and presses Y. A's row lights at once (A was pressed: the press light, req 12), and on `ok` C's row lights too (the buzz light; C is the cursor row, so its dot shows). The cursor is on C; the dot on A only says "the pad in player 1's hands is this one". If player 1 vibrates their own pad, the press light and the buzz light land on the same row (one row, lit for both reasons). Nothing about this needs suppressing: each light names the controller it belongs to.
- **Lights in the picker** ("Player Number", one controller's): the picker's rows are numbers, not controllers, so a press lights the **number row whose value names that controller** (its current player: "This controller" for the picker's own controller, its name or "N controllers" for another); a press on a waiting controller has no number row there and lights nothing in the picker; the picker's controller's buzz (`ok`) lights its "This controller" row. The same dot and tint, the same 1 s.

**The button prompt in each theme.** The Vibrate prompt is Nano's existing Y prompt, which each theme already draws from `menuYAction()` (`nano/NanoMenuPS3Folder.cpp:191-212`), so no new prompt code is needed, only a new case there:

| Theme | Where the prompt is | What it shows on a controller row with a motor | Source |
|---|---|---|---|
| PS3 XMB (Nano home, Quick Menu overlay, Settings tree) | a dark pill centred at the foot of the frame, over the rows. Not a touch target on other screens today; on `EXT_PADS` and `EXT_PAD_PICK` it becomes one (a tap on the pill = Y), so Vibrate can be reached by touch where the pad does not drive the screen (Dual Screen, §10.6) | the Y glyph + "Vibrate" | `drawXmbYPrompt`, `nano/NanoMenuPS3Folder.cpp:214-235`, called from `renderPs3Xmb` (`nano/NanoMenuPS3Menu.cpp:8781`) |
| DSi | the bottom hint bar: "Back" left, "OK" right, the Y prompt centred between them; a touch zone that presses Y | "Back   (Y) Vibrate   OK" | `nano/NanoMenuRender.cpp:1656-1673`; touch `nano/NanoMenuInput.cpp:2413-2419` |
| Minima | the legend pills: B Back left, A Open right, Y centred; a touch zone | "(B) Back   (Y) Vibrate   (A) Open" | `nano/NanoMenuMinima.cpp:601-627` |

The glyph follows the user's prompt preference (Nintendo letters, Xbox letters or PlayStation shapes, `refreshFaceButtonPrefs` / `drawFaceGlyph`), as every other Y prompt does; the label is always "Vibrate". On a row without Vibrate (Merge, built-in, a controller with no motor, the note) the Y prompt is absent; the B/Back and A/OK/Open legends stay as each theme draws them today. Left/Right (change number) has no prompt in any theme; the row description says it.

### 10.3 Strings (all through `trDyn()`; new or changed)

| Id | Text |
|---|---|
| title | External Controllers |
| Merge description | On: the first controller you connect plays as player 1 together with the built-in controls, and later ones are players 2 and up. Off: the built-in controls are player 1 alone and the first controller you connect is player 2. |
| built-in row | Built-in controls |
| built-in row description | The handheld's own controls. They are always player 1 and can't be given another player. Pressing them lights this row. |
| row value | Player %d |
| waiting value | Waiting |
| row description, start (with a motor) | Choose this controller's player with A, or change it with Left and Right. Two controllers can share a player. |
| row description, start (no motor) | No vibration motor. Choose this controller's player with A, or change it with Left and Right. Two controllers can share a player. |
| automatic description | A new controller takes the lowest free player; a controller that reconnects gets its old player back if it is free. |
| hand-set description | You chose this player. It is kept until the handheld restarts, even if this controller disconnects or the handheld sleeps, and it comes back to it even if another controller has it then. |
| waiting description | Waiting for a free player. You can give it a player now. |
| row description, end (with a motor) | Vibrate makes this controller buzz, so you can tell which one it is. A button pressed on any controller lights its row. |
| row description, end (no motor) | To find it, press a button on it: its row lights up. |
| shared description | Shares player %1$d with %2$s. |
| Vibrate prompt label (`menuYAction`) | Vibrate |
| banner: no motor | No vibration motor |
| banner: failed | This controller didn't vibrate. |
| banner: gone | This controller is no longer connected. |
| picker title | Player Number |
| picker Automatic | Automatic |
| picker Automatic description | The lowest free player now. If this controller disconnects and comes back, it gets its old player back only if that player is free. |
| picker value, self | This controller |
| picker value, several | %d controllers |
| picker Player 1 description | Plays together with the built-in controls, and can use the menus and hotkeys. |
| waiting toast | All 16 players are taken. This controller waits for a free player. |
| none | No external controllers connected |
| Controller Enable off | Needs Controller Enable (Settings > Gamepad Settings). |
| ABXY Swap description (replaces `kAbxySwapDesc`, `NanoMenuPS3Menu.cpp:2056-2057`) | With Controller Enable on, games get every controller's face buttons by position: the bottom button is A, as on an Xbox controller. ABXY Swap swaps A with B and X with Y for player 1 only: the built-in controls and any controller playing as player 1. The menus still take the printed A to confirm. |

**How a controller row's description is composed:** the start (with or without a motor), then **one** of: the automatic description (an automatic row), the hand-set description (a `manual` row), or the waiting description (a waiting row), then the end (with or without a motor), then the shared description if the player is shared. So a hand-set row never says "gets its old player back if it is free", which would contradict "kept … even if another controller has it" (§5.4). The mockup in §10.2 shows an automatic row with a motor. T-N37 checks each composition.

The earlier "header" string ("Press any button on a controller to find it.") and "no motor" string ("This controller can't vibrate.") are dropped: the first described the replaced vibrate-on-press, and the second is now the row description and the "No vibration motor" banner. A `busy` answer (a second Y within 1 s) shows nothing: the buzz from the first press is still going. The Linux strings `kExtPadDesc` ("A number another controller has is swapped…", `linux-next:NanoMenuPS3Menu.cpp:2160-2161`) and `kMergeControllersDesc` (`:2133-2134`) are replaced by these on both builds. Every string gets a catalog entry like the rest of Nano's (T-N28).

### 10.4 The Vibrate button (player 1), and rows that light up (every controller)

**Screen kinds.** The list gets its own screen kind, `EXT_PADS` (34), and the picker `EXT_PAD_PICK` (35), added after `EXT_DISPLAY` = 33 in `GsScreenKind` (`nano/NanoMenu.h:1905-1915`). That is how Nano routes X, Y, L1 and R1 per screen today ("Used to route the X / L1 / R1 / Y buttons contextually", `NanoMenu.h:1903-1904`): Game Systems' Y = Remove, Scan Folders' Y = Remove/Restore, the music, photo and video folder lists' Y = Remove (`menuYAction`, `NanoMenuPS3Folder.cpp:191-212`; the `BTN_WEST` handler's per-kind branches, `nano/NanoMenuInput.cpp:4106-4225`). Linux's screen uses `screenKind = 0` today (`linux-next:nano/NanoMenuPS3Menu.cpp:2277` for the list, `:2295` for the picker, at 6355ac24); the shared screen takes the new kinds on both builds. Controller rows stay `PS3_QUICK` items with action `QA_EXT_PAD` and the member id in `it.b`, as on Linux (`:2285-2286`). Both kinds are added to `ndsCurLevelIsList`'s list kinds (`nano/NanoMenuRender.cpp:1271-1287`), so the DSi and Minima themes draw them as lists with their bottom bars.

**Y on a controller row (player 1):**
1. The `BTN_WEST` handler (`nano/NanoMenuInput.cpp:4106`) gets an `EXT_PADS` / `EXT_PAD_PICK` branch next to the `GS_LIST` and `GS_FOLDER` ones, with the same guards (`mPs3Xmb && !ndsInModal()`). On the list it takes the focused row's member id (`it.b`); in the picker, the picker's controller (`mExtPadId`, set by `extPadOpen`, `linux-next:NanoMenuPS3Menu.cpp:2244-2251` at 6355ac24). Any other row: nothing.
2. If that controller has a motor (`rumble`), Nano calls the new `nanoplat::ExternalPads::vibrate(id)`, which on Android writes `sys.gammaos.gamepad.vibrate=<seq> <id>` (seq = the last seq found there + 1, as `assign`) and on Linux `sys.thimsy.padd.vibrate`. If it has none, Nano writes nothing and shows the "No vibration motor" banner.
3. gammapad plays the 400 ms buzz on that one controller (§7.7) and answers on `vibrated`.
4. Nano reads `vibrated` with the same once-per-frame serial check as `pressed` (below): `ok` → that controller's row lights for 1 s (in the picker, its "This controller" row); `nomotor` → the "No vibration motor" banner; `gone` → the "This controller is no longer connected." banner and the list is re-read; `fail` → "This controller didn't vibrate."; `busy` → nothing.
- **A held Y** does not repeat: Nano acts on the press (value 1) only, never on autorepeat (value 2).
- **Only player 1:** the Y press reaches this handler only from player 1's devices (slot 1's nodes, after the per-fd filter of §8.2) or from a tap on the prompt's touch zone in the DSi and Minima themes, or on the XMB pill, which is a touch target on these two screens (§10.2) (touch is not a gamepad node, so it passes, §8.1). Players 2..16 never reach Nano's menu input at all, so no player 2..16 button, Y included, can vibrate any controller, their own included. That is req 11's "controlled by player 1" (and req 8).
- **The prompt** comes from `menuYAction()` (`nano/NanoMenuPS3Folder.cpp:191-212`), which gets: `case EXT_PADS:` "Vibrate" when the focused row is a controller row with a motor, else null; `case EXT_PAD_PICK:` "Vibrate" when the picker's controller has a motor, else null. Every theme then draws it as in §10.2.

**Identify mode and row lights from every controller (req 12):**
- **On open** of the list or the picker, Nano sets `sys.gammaos.gamepad.identify=<seq> on`; on close (B, Back, the overlay hiding, leaving the level) `<seq> off`. gammapad treats it as off whenever `show_overlay` is 0 and Nano is not in front, so a crash cannot leave it on. **After a gammapad restart** (a crash, `gammapad_restore`) while the screen is open: `identify` is state, not a one-time command, so at start gammapad reads its current value and, if it is `on` while Nano is in front or `show_overlay` is 1, turns identify mode on at once (unlike `vibrate`, whose leftover value is never acted on, §7.7). So lights and Vibrate keep working without reopening the screen. T-G11 (k).
- **While it is on,** gammapad looks at **every** member's presses in the member's source stage, right after positional normalisation and before ABXY Swap, the user's remaps, the slot merger and the gate. It looks there because players 2..16 and waiting pads send nothing to the menu, and because the normalised code is the same whatever the swap or a remap does, so one rule holds for every controller:
  - **What counts as a press (one rule for every controller, player 1's included):** a face button, a shoulder, a trigger (an analog trigger when it crosses the press threshold gammapad's trigger detection already uses), Start, Select, a stick click, Guide (PS, Home; `BTN_MODE`), and **a D-pad direction**: a `BTN_DPAD_*` press, or a D-pad hat (`ABS_HAT0X`/`ABS_HAT0Y`) moving from centre to a direction or to a new direction (`hatDir`, §7.2). The press only (value 1), never its release or autorepeat. A pad whose View arrives as KEY_BACK counts as Select for every member: for slots 2..16 and waiting pads it is the BTN_SELECT it is turned into, and for a slot 1 member, which keeps sending KEY_BACK (§7.5 rule 1), the classifier still counts that pad's KEY_BACK as its View button.
  - **What never counts:** stick movement (an analog stick drifts and sweeps many values on one push, so a resting or brushed stick must never light a row; its click counts), and the handheld's key-only keys (the function button, volume, power: system keys, not pad buttons).
  - **The report:** a counted press on member M writes `sys.gammaos.gamepad.pressed=<seq> <M> [<other ids>]` (§7.8), at most once per 250 ms per member (`lastPressedMs`, §7.2), so a mashing player or player 1 scrolling does not flood the property. The other ids are the members reported in the last 250 ms, so two controllers pressed in the same frame both light.
  - **It applies to every member:** slot 1's (the built-in pad, the merged pad, a controller set to Player 1 by hand), slots 2..16 and waiting pads (player 0). The report is a side channel: it never changes the event. A slot 1 member's press goes on to slot 1 exactly as without identify mode, so player 1 still navigates with it; a slot 2..16 member's press goes on to its slot, where menu context (§7.5 rule 3) silences it as always; a waiting pad's press goes nowhere else.
  - **Nothing vibrates:** a press never starts a buzz (req 11 replaced vibrate-on-press).
- **Nano** checks the `pressed` and `vibrated` properties' serials at each pass of its loop, only while this screen is open (the cheap pointer check Nano already uses for the test-nav property, `nano/NanoMenuInput.cpp:50-53`; how often that pass runs, and that it does not redraw every frame over a game, is in §10.5), and on a new `pressed` value **lights the row of every member it names for 1 s** (the row light of §10.2; a row already lit starts its 1 s again; an id not on the screen is ignored). The built-in pad's member id lights the "Built-in controls" row. In the picker the light goes on the number row that names the controller (§10.2, "Lights in the picker").
- **The report never navigates.** Lighting a row does not move the cursor, open anything or change any number, for any controller. Navigation is a separate path: only slot 1's input events, through the per-fd filter (§8.2), move the cursor. So:
  - **Player 1's controllers:** one press does two things at once: it drives the screen as usual (Up/Down move, A opens, B goes back, Y = Vibrate) **and** lights that controller's own row. While player 1 scrolls with the merged pad, that pad's row stays lit (re-lit at most every 250 ms) wherever the cursor is; while player 1 scrolls with the handheld's buttons, the "Built-in controls" row stays lit.
  - **Players 2..16 and waiting pads:** a press only lights the row (req 8, req 11). Player 1 sees which row lit and moves there with Up/Down.
  - **Two rows lit by one Y press is expected:** player 1 pressing Y on another controller's row with the merged pad lights the merged pad's row (the press) and, on `ok`, the target row (the buzz). The cursor highlight shows which row Y acted on; the light dot on player 1's own row only says "this is the controller you are holding" (§10.2, "Cursor highlight vs row light").
- **Why light without moving the cursor** (a design choice, not an open question): it lets anyone find a controller, with or without a motor, without letting player 2 take player 1's cursor away mid-choice. The earlier design moved the cursor to the pressed controller's row; that was a press from another player steering player 1's menu, which req 11 ("controlled by player 1") rules out. Player 1's own presses already move the cursor by navigating; moving it again to their own row would fight the navigation.
- **Two controllers without a motor on player 1** (for example two motorless pads both set to Player 1, sharing it with the built-in pad): each one's press lights its own row (req 12), so they are told apart like any others; nothing needs moving to another number. (The previous draft did not report slot 1's presses and asked the user to move one away for a moment; req 12 removes that gap.)

### 10.5 Input handling (player 1)

| Input | On a controller row | On Merge Controllers | On the built-in row or the note | In the picker |
|---|---|---|---|---|
| Up / Down | move | move | move (the cursor can rest on these rows; nothing acts there) | move |
| A | open the picker | toggle | — (the built-in row has no picker: always player 1, req 13) | choose: `assign`, then back to the list with the cursor on that controller |
| **Y (Vibrate)** | **buzz this controller** (§10.4); no motor: the "No vibration motor" banner | — (no prompt) | — (no prompt) | **buzz the picker's controller**, whichever number row the cursor is on |
| Left / Right | the **shown** number −1 / +1 (wraps 1↔16 in both Merge modes); the `assign` is sent once it **settles**: when the cursor leaves the row, the screen closes, or 700 ms pass without another Left/Right (§5.5). On a **Waiting** row (no number) Right shows 1 and Left shows 16. Stepping back to the number the controller already has sends nothing. Automatic only in the picker. | toggle | — (information only; the built-in controls never change number, req 13) | — |
| X, L1, R1 | — | — | — | — |
| B / Back | back to Controller | back | back | back to the list, nothing changed |
| Touch: tap the Y prompt (DSi, Minima; the XMB pill on these two screens, §10.2) | as Y | — | — | as Y |
| Touch: tap a row | as moving there and pressing A (the theme's existing touch rule) | toggle | — | choose that number |
| **Every press above** (any counted input of §10.4, D-pad directions included; not stick movement or touch) | **also** lights the row of the player 1 controller that made it (req 12), wherever the cursor is | the same | the same (the handheld's buttons light the "Built-in controls" row) | the same: the number row that names that controller (§10.2) |

Player 1's press does both: the action in its column and the row light. Player 1 navigating with the left stick (if the theme takes stick navigation) moves the cursor but lights nothing (sticks never count, one rule for every controller). A tap on the touch screen lights nothing (touch is not a controller).

| Input from players 2..16 or a waiting controller | Effect |
|---|---|
| any button (face, shoulder, trigger, Start, Select, stick click, Guide) **or a D-pad direction** | its row lights for 1 s (§10.4, req 12); nothing else: no navigation, no cursor move, no vibration |
| stick movement | nothing (the same rule as for player 1) |
| Back, Home | nothing (not pad buttons; Back and Home are never sent from slots 2..16, §7.5 rule 1). An external pad's Guide (`BTN_MODE`) lights its row like any other button |

A choice is sent as `sys.gammaos.gamepad.assign`, and only ever for an external controller: no path on this screen (A, Left/Right, a tap, the picker) can send one for the built-in member, and gammapad ignores one that names it (req 13, T-G19). Nano shows the rule's answer at once (as `extPadRequest` does, `linux-next:NanoMenuPS3Menu.cpp:2261-2273`) and the next `slots_gen` confirms it. If the picker's controller disconnects, the picker closes (`extPadListed`, `:2253-2257`). **What the open screen costs per frame.** `frameTicksPending` (`nano/NanoMenu.cpp:6514-6526`) makes Nano poll and redraw each frame while it returns true (`NanoMenu.cpp:5424`). Over a running game (Q19: the game keeps running under the Quick Menu) a redraw every frame would take GPU time from the game, so `EXT_PADS`/`EXT_PAD_PICK` do **not** simply return true as `EXT_DISPLAY` does (`:6521`). They return true only while something moves on screen: a row light is on or fading (at most 1 s after the last report), or a `vibrated` answer is awaited (at most 1 s). Otherwise the screen is still and Nano idles as it does on any still screen, with its loop's wait capped at **100 ms** while the screen is open (the same kind of cap the DSi ambiance loop uses at 50 ms, `NanoMenu.cpp:5432-5436`). Each pass checks the `pressed` and `vibrated` serials (two pointer compares) and runs the half-second list refresh (`extPadsTick`) when it is due, and redraws only when one of them changed something. So an open, still External Controllers screen costs at most ten serial checks a second and no redraws; a lit row costs redraws for about a second. T-N39 holds this.

### 10.6 Dual Screen (the touch-only Quick Menu on the second screen)

In Dual Screen over a game the Quick Menu and Applications are touch-only on the second screen: the game keeps the controller, Nano does not read the buttons for them, and the pad never has focus on the second screen (HOTKEYS.md, "In Dual Screen over a game"; standing rule). It is not menu context (§8.1), so every player keeps playing. External Controllers opened from there follows the same rules:

- **It is driven by touch only.** Tap a controller row to open its Player Number picker; tap a number to choose it (sent at once, as A). Left/Right stepping is pad-only, so it does not exist here; the picker covers it.
- **Vibrate is a touch target in every theme here:** the DSi and Minima Y zones as today, and the XMB pill, which becomes a touch target on `EXT_PADS`/`EXT_PAD_PICK` (§10.2). The tap acts on the row the cursor is on; in touch-only mode a tap on a row moves the cursor there first, then a tap on the pill vibrates it. No pad button vibrates anything there (the pad belongs to the game).
- **Identify mode runs during live play.** Every player's presses go to the game as usual **and** are reported (`pressed`), so the rows light while people play. That is the point of the screen (req 12: "press a button and that row will light up"), and its cost is already bounded (at most one write per 250 ms per controller, §7.8). Nothing is held back from the game; the report is a side channel.
- **Player 1's presses light player 1's rows too** but navigate nothing (the pad is the game's). The light-dot, tint and fade are the same.
- On the main screen (no Dual Screen, or Touch Input Off, where the Quick Menu is not touch-only), the screen works as in §10.5.

S17 walks through it; T-N38 and a device test cover it.

---

## 11. PhoneWindowManager

| Where | Today | Change |
|---|---|---|
| `pwm/PhoneWindowManager.java:8001` `nanoChordKey` | not injected | `&& nanoPlayerOneKey(event)`. Cached per device id in a `SparseIntArray` filled from `InputManager.InputDeviceListener` (and cleared when `slots_gen` changes): one lookup per key. PhoneWindowManager cannot read a device's phys (Java `InputDevice` has no phys or location accessor), so it decides **by name, controller number and source, in this order**, the first match winning: (1) gammapad not running (Controller Enable off) → **true** for every device (Q18); (2) the name is "Thimsy Player N" with vid:pid 045e:0b13 → **true only for N = 1** (the controller number, N by the EventHub patch, must agree); (3) the name is exactly "Thimsy Trigger Keys" (045e:0f02) or gammapad's companion keyboard → **true** (both are player 1's devices; they are keyboard-only, so this check must come before (5)); (4) the device has SOURCE_GAMEPAD or SOURCE_JOYSTICK → **false** (a raw pad gammapad does not grab, §5.9); (5) anything else (power, volume, gpio-keys, a keyboard, a slot-1 member's companion node) → **true**. A slot 2..16 member's companion node never sends (gammapad grabs it, §5.9). |
| `:6520-6575` `dispatchUnhandledKey` (and `interceptFallback`, `:6685-6696`) | for a key the app left unhandled, builds the `Generic.kcm` fallback with the same device id and dispatches it (BUTTON_B and BUTTON_SELECT → BACK, BUTTON_A and BUTTON_START → DPAD_CENTER) | when the fallback keycode would be **BACK, HOME or MENU** and `nanoPlayerOneKey(event)` is false, return no fallback (the unhandled key is simply dropped, as it would be with no fallback mapping). Player 1's keys and every other fallback (DPAD_CENTER included) unchanged. This completes §7.5 rule 1: a player 2's B or Select can never become Back. It cannot be done in a kcm, because all slots share 045e:0b13 and so one key character map. |
| `:3136-3147` `nanoPadDeviceFor` | the first device with `device_vid`/`device_pid` and SOURCE_GAMEPAD (it matches by vid:pid today, `:3138-3146`) | the device named "Thimsy Player 1" (controller number 1). Its only caller maps a chord's trigger key from the Trigger Keys device to the pad, and only player 1's chords count |
| `:2974-2994` `nanoKeyPhysicallyHeld`, `nanoOtherPadButtonHeld` | `getKeyCodeState(-1, SOURCE_ANY, …)`, so player 2's held button blocks player 1's combo | ask "Thimsy Player 1" and the Trigger Keys device only (found by name, as above) |
| `:3325-3340` the Back hold | any Back | only through `nanoChordKey` (slot 1). Player 2 cannot start, keep or cancel it; slots ≥ 2 never send Back anyway (§7.5) |
| `:3165-3175` `nanoIsPositionButton` | reads `abxy_swap` and `device_vid`/`pid` | the same meaning (only slot 1 reaches it); vid:pid are now fixed at 045e:0b13 |
| `:3069-3080` `bmap_dev` | the pressing device | unchanged; it is now a fixed slot name, which Nano maps to the slot's members |
| `:2917-2921` `nanoComboController` | an external device is its own controller | unchanged (only slot 1 reaches it) |

---

## 12. Nano, nano-rescue and drastic-nano

| Where | Today | Change |
|---|---|---|
| `nano/NanoAbxy.h:33-36` `isGammapadPad` | `strcmp(phys, "gammapad-virtual")` | a prefix match, plus `slotOf(fd)` from `:p<N>` |
| `nano/NanoAbxy.h:94` `gameSwap = swapOn()` | every gammapad pad | `swapOn() && slotOf(fd) == 1` (req 5) |
| `nano/NanoMenuInput.cpp` | every fd drives the menus | `mFdPlayer` per fd; slots ≥ 2 dropped, and raw gamepad nodes (−1) dropped while a slot exists (§8.2) |
| `nano/NanoMenu.cpp:3655-3700`, the Quick Resume runner's evdev loop | every fd's buttons to port 0; any fd's Back for the hold and the hand-off pause | slot fds to their ports (§15.2); Back and Nano's chords only from slot 1 and non-gamepad fds (§8.2) |
| `nano/NanoButtonMap.cpp:1463-1477` `padModelFor`; `drastic-nano/InputMap.cpp:542-552` `padOf` | any virtual pad → `specs[0]`, the Cube | slot N → its members from the slots file; slot 1 with two members uses the MSC_SERIAL tag of the last event |
| `nano/NanoButtonMap.cpp:1617-1624` `playersFrom` | the merge flag | the number of slots with a member (standby and idle slots do not count); the arcade "each pad is its own player" note (`:1281-1299`, `:1787`) follows |
| `nano/NanoButtonMap.cpp:1440-1460` `gamepadStateFrom` | reads `device_name`, vid, pid and `abxy_swap` (`:1450`), and Merge from `persist.gammaos.gamepad.merge` (`:1457`) | reads the slots file and Merge from `persist.gammaos.gamepad.merge_external` (with the old-key fallback of §14); the swap only for a slot 1 pad |
| `nano/NanoMenuButtonMap.cpp:88-104` `connectedGamepads` | BTN_SOUTH nodes | slots with a member |
| `nano/NanoMenuPS3Menu.cpp:2056-2071` | the ABXY text; the Controller submenu | the new text (§10.3); the External Controllers row |
| `nano/NanoMenu.h:1905-1915` `GsScreenKind` | ends at `EXT_DISPLAY = 33` | `EXT_PADS = 34`, `EXT_PAD_PICK = 35` (§10.4) |
| `nano/NanoMenuPS3Folder.cpp:191-212` `menuYAction` | Y = Remove / Restore on folder and system rows | `EXT_PADS`, `EXT_PAD_PICK`: "Vibrate" for a controller with a motor, else null (§10.4); every theme's Y prompt follows |
| `nano/NanoMenuInput.cpp:4106-4225` `BTN_WEST` | per-screen Y actions | an `EXT_PADS` / `EXT_PAD_PICK` branch: `ExternalPads::vibrate(id)`, or the "No vibration motor" banner (§10.4) |
| `nano/NanoMenuRender.cpp:1271-1287` `ndsCurLevelIsList` | list screen kinds | adds `EXT_PADS`, `EXT_PAD_PICK` |
| The XMB, DSi and Minima row drawers for `EXT_PADS` / `EXT_PAD_PICK` | — | the row light (req 12): the fixed light-dot column before the name, the half-strength tint, the 250 ms fade, drawn on top of (not instead of) the cursor highlight (§10.2); per-row light deadlines kept by member id |
| `nano/NanoMenu.cpp:6514-6526` `frameTicksPending` | ticks every frame while `EXT_DISPLAY` is open (`:6521`) | for `EXT_PADS`/`EXT_PAD_PICK` only while a row light is on or fading or a `vibrated` answer is awaited; otherwise a 100 ms capped idle wait runs the serial checks and the list refresh without redrawing (§10.5) |
| `nano/NanoMenuPS3Menu.cpp:2923-2925`, `:10091`; `nano/NanoMenuSettingsTree.cpp:537-539` | Merge in Gamepad Settings, on `persist.gammaos.gamepad.merge` (`:10091`, `NanoMenuSettingsTree.cpp:539`) | the same toggle, also in External Controllers (OA-77 F3), on the shared key `persist.gammaos.gamepad.merge_external` (§14) |
| `nano/NanoMenuPS3Menu.cpp:10090`, `nano/NanoMenuSettingsTree.cpp:537` | Controller Enable default "0" | "1" (Q1) |
| `nano/NanoControlCenter.cpp:1349-1353` | key device "Xbox Wireless Controller" | "Thimsy Player 1"; migration |
| Waiting toast | — | Nano, on a new `waiting` line in the slots file (so it is translated) |
| `nano/rescue/nano_rescue.cpp:797-805` | every node | the phys and raw-pad check (§8.2) |
| drastic-nano `InputMap.cpp:124-138`, `:634-640`, `:744-790` | every node | the phys and raw-pad check for its menu and chords; game input unchanged (only slot 1 sends: limit 1) |
| `nano/LibretroRunner.cpp`, Quick Resume | 2 ports; never calls `retro_set_controller_port_device` | §15.2: 8 ports, device types from the remap chain, the `session` property set at the runner's start and cleared at its end |
| `nano/NanoHotkeys.cpp` provisioning | rules in `mods/hotkeys/*.json`, written once per key with the `#once` sidecar (`:271-330`), `onceFile` + template (`:1541-1562`), `json_keys` for top-level strings only (`:686-709`) | new: mode `onceIfDefault` (write only if missing, empty or equal to a listed default; record either way), formats `ini_section`, `json_slots`, `json_players` (§15). No rule touches an emulator hotkey or menu key (req 10); the existing hotkey rules run unchanged |
| `nano/NanoHotkeys.cpp:989-994`, `:1021-1024`; `nano/NanoTriggerPins.cpp:375-380`, `.h:88-90`, `:125`; `nano/NanoDolphinWii.h:148`; `nano/NanoButtonMapReaders.cpp:1847`, `:2011` | know one pad name | learn `Android/N/Thimsy Player N` (§15.3) |

---

## 13. Settings (LineageParts, TvSettings, SetupWizard, Toolbox)

| Where | Change |
|---|---|
| LineageParts and TvSettings `GamepadTriggerTargets.java:141`, `:163` (`PAD_PHYS.equals(...)`, exact) | a prefix match on `gammapad-virtual`, or slot 1 only (`gammapad-virtual:p1`); an exact match fails on `:pN` |
| LineageParts `GamepadSettings.java:1508`, TvSettings `GamepadSettingsFragment.java:741` (skip "Thimsy Trigger Keys", exact) | a prefix match, and skip "Thimsy Player " too, or 16 slot devices appear in those lists |
| SetupWizard `LineageSettingsActivity.java:176-188` | skip by the prefix "Thimsy Player " |
| The identity rows and presets (§6.3) | removed (owner decision Q3): "Virtual Device Name", the name/VID/PID fields and the Xbox 360 preset |
| `PROP_ENABLE` defaults (LineageParts `GamepadSettings.java:117`, read with default 0 at `:321`, `:619`, `:1544`; TvSettings `GamepadSettingsFragment.java:117`) | default "1" wherever nothing is stored (Q1); a stored Off is kept (Q2); written as "1"/"0" only |
| The Toolbox's Controller Enable default (`GammaOSToolboxFragment.java:210`: `DEFAULTS.put("persist.gammaos.gamepad.enable", "false")`) | "1". The Toolbox stores this property as "true"/"false" today, which `gammapad.rc`'s `=1` trigger never matches and `GetIntProperty` cannot read (the problem `NanoMenuPS3Menu.cpp:10084-10089` notes); it now writes "1"/"0" only. A stored "false" (or any other off value) is the user's Off and is kept, §14 |
| Merge: the Toolbox (`GammaOSToolboxFragment.java:211`), LineageParts (`GamepadSettings.java:118` `PROP_MERGE`, read `:323`, written `:1645`) and TvSettings (`GamepadSettingsFragment.java:118` `PROP_MERGE`, read `:301`, written `:1041`) | `PROP_MERGE` (and the Toolbox key) become `persist.gammaos.gamepad.merge_external`, the shared key (§14), read with the old-key fallback; the new Merge description. Without this, toggling Merge there would write a key nothing reads |
| The ABXY Swap string (`packages/apps/Settings/res/values*/gammaos_toolbox_strings.xml`, LineageParts) | the "player 1 only" wording, translated like the other Toolbox strings |

---

## 14. Controller Enable and Merge defaults

- **Controller Enable must be on** for players, Merge and positional buttons. With gammapad off, Android numbers raw pads in registration order (the built-in pad 1 at boot, externals 2+).
- **On by default (owner decision Q1),** as a product default (`PRODUCT_PRODUCT_PROPERTIES` `persist.gammaos.gamepad.enable=1`; `gammapad/gammapad.rc:13-19` starts the service only on 1). UI defaults to change: `nano/NanoMenuPS3Menu.cpp:10090` ("0"), `nano/NanoMenuSettingsTree.cpp:537` ("0"), `GammaOSToolboxFragment.java:210`, LineageParts and TvSettings `PROP_ENABLE` (`:117`). SetupWizard already sets 1 on entry (`LineageSettingsActivity.java:95-96`); whether it runs on Thimsy images is UNVERIFIED. A stored `0` is the user's and is kept: Thimsy does **not** switch Controller Enable on once for users who turned it off (owner decision Q2; the "never overwrite user choices" rule). Those users get no player numbers, no Merge and no External Controllers list until they turn it on themselves; External Controllers tells them how ("Needs Controller Enable (Settings > Gamepad Settings).", §10.3). Considered and not chosen: a one-time switch-on for everyone (someone who turned it off on purpose would find it on). Where nothing is stored this also does what Linux parity row PA-28 proposes for Android ("turn Controller Enable on by default", `linux-next:docs/linux/PARITY.md:66`); an existing install with it stored off still has PA-28's gap until the user turns it on.
- **Off stays as an escape hatch.** Help text: "Off: controllers are passed to apps as they are. No players and no Merge; apps number controllers in the order they see them." With it off, descriptor-bound emulators do not find their slot devices (Joey64 shows "controller isn't connected" with "Use built-in controls"; the others fall back to press order), and the menu and hotkey filters are off: **every controller** uses the menus and Thimsy's hotkeys, exactly as today (owner decision Q18, §8.1).
- **What counts as a stored Off.** Any stored value other than "1" ("0", "false", …) is Off: that is what gammapad.rc's `=1` trigger and the EventHub patch (§6.4 step 3) already treat as off. Q2 keeps every such value as the user's Off; Thimsy never rewrites a stored "false" to "1". (Whether some image or settings screen stored "false" or "0" by writing its own default rather than by the user's choice is checked in §24.)
- **Merge Controllers** defaults to 1 everywhere today. Every place that reads or writes it, all on `persist.gammaos.gamepad.merge` today: gammapad (`gammapad/GamepadManager.cpp:237`), Nano's Gamepad Settings row (`nano/NanoMenuPS3Menu.cpp:10091`), the Settings tree (`nano/NanoMenuSettingsTree.cpp:538-539`), Nano's button map (`nano/NanoButtonMap.cpp:1457`), the Toolbox (`GammaOSToolboxFragment.java:211`), LineageParts (`GamepadSettings.java:118`, `:323`, `:1645`) and TvSettings (`GamepadSettingsFragment.java:118`, `:301`, `:1041`).
- **One key on both builds.** Linux uses `persist.gammaos.gamepad.merge_external` and has retired `persist.gammaos.gamepad.merge` (`linux-next:nano/NanoPadMerge.h:34-37`, `:53-56`; DECISIONS CU-W40-A2-1). Android adopts the shared key with the shared header, in **every** place listed above (§12, §13). The user's stored `merge=0` carries over twice over: gammapad copies it into `merge_external=0` itself at start, before its first plan (migration `slots56`, §18), and until `merge_external` is stored every reader falls back to the old key (one more property read, only while the new key is unset). So no reader ever sees Merge On for a user who chose Off, even on the first boot after the update and before Nano has run.

---

## 15. Emulators: one-time static config

### 15.0 Every shipped app at a glance, and `players.txt`

**How the writers work (every emulator below).**
- **Who writes:** a new image's shipped payload already has the keys where Thimsy ships the file (`mods/10-update-emulators.sh` for RetroArch's cfg, `mods/56-dolphin-wii.sh`, `mods/49-joey64-first-run.sh` …). On existing installs Nano's provisioning rules (`mods/hotkeys/*.json`, run by `nano/NanoHotkeys.cpp`) write them **once**, while the emulator is not in front (the skip rule).
- **How a write counts:** each key is recorded in the `"<file>#once"` sidecar (owner54-6, `nano/NanoHotkeys.cpp:271-330`). A recorded key is never written again.
- **`onceIfDefault`** (new mode): write only if the key is missing, empty or equal to a listed default (the emulator's own default or a value Thimsy shipped before), and record it either way. **A value the user set is never replaced** (the "never overwrite user choices" rule).
- **Whole files** an emulator does not create itself: `onceFile` + `template` (`:1541-1562`), only when missing.
- **Nothing is written per launch or per connection.** No rule depends on which pads are connected.

**`/system/etc/gammapad/players.txt`** (new, shipped; §7.5 rule 2). Slots above an app's limit are silent while it is in front:

```
# package or runner                          limit  options
com.retroarch.aarch64                        8
com.retroarch                                8                 # variants mods/hotkeys/retroarch.json covers
com.retroarch.ra32                           8
org.dolphinemu.dolphinemu                    4
org.dolphinemu.mmjr                          4                 # variant mods/hotkeys/dolphin.json covers
com.flycast.emulator                         4
com.armsx2                                   8                 # Multitap off folds 3-8 into P1 (accepted, Q11)
org.mupen64plusae.v3.fzurita                 4
com.joeysretro.joey64                        4      standby=4  # players 1-4 always present while it runs (Q9)
com.rfandango.haku_x                         4
org.devmiyax.yabasanshioro2                  2
org.ppsspp.ppsspp                            1
org.ppsspp.ppssppgold                        1                 # variant mods/hotkeys/ppsspp.json covers
org.azahar_emu.azahar                        1
me.magnum.melondualds                        1
com.seedlessds.app                           1
org.scummvm.scummvm                          1
org.vita3k.emulator                          1                 # 1 player; PSTV multiplayer given up (Q17)
com.shatteredpixel.shatteredpixeldungeon     1
com.dsemu.drastic                            1                 # not shipped; for a user's own install
runner:libretro                              8                 # Nano's LibretroRunner
runner:drastic                               1                 # DrasticRunner, drastic-nano
org.es_de.frontend                           1      menu
org.es_de.frontend.galaxy                    1      menu       # mods/37-esde.sh:47 accepts it
com.android.launcher3                        1      menu
com.android.settings                         1      menu
com.android.tv.settings                      1      menu       # TvSettings (§13 changes it, so it ships)
org.lineageos.lineageparts                   1      menu
org.lineageos.setupwizard                    1      menu
com.android.systemui                         1      menu
android                                      1      menu
com.android.permissioncontroller             1      menu       # permission prompts
com.google.android.permissioncontroller      1      menu       # the same, where an image ships Google's
com.android.documentsui                      1      menu       # the file/folder picker emulators open
com.android.packageinstaller                 1      menu
org.thimsy.androidgames                      1      menu
com.gammaos.shadercontrol                    1      menu
# anything else: 16
# Every package name above is checked against the image (pm list packages) in phase 7 (§24).
```

| App | Max players | Slot N → port | Slots above its max | Bound by | Remaining limit |
|---|---|---|---|---|---|
| **RetroArch 1.22.2**, every core (§15.1) | 8 on Android (`input/input_driver.h:63-65`); each core its own (§15.1.3) | slot N → player N (reservation, type Preferred) | 9-16: silent (limit 8); RetroArch would not read them anyway (`android_joypad.c:68-69`, `:110-111`: raw port ≥ 8 reads nothing). Above a core's count: RetroArch keeps the port, the core never reads it. | name | none: 3+ player games get their multitap device type from Thimsy's per-game table (Q12, §15.1.3); hotkeys and the menu combo as shipped: the combo answers players 1-8, as today (§15.1.4) |
| **Nano LibretroRunner** (Quick Resume, §15.2) | 8 (raised from 2) | slot N → port N-1 | 9-16 silent; above the core's count unread | `EVIOCGPHYS` `:pN` | none |
| **Dolphin GameCube** (§15.3) | 4 | slot N → GC port N | 5-16 silent; no port names them | name + controller number | none |
| **Dolphin Wii** (§15.3) | 4 remotes | slot N → Wii Remote N | 5-16 silent | name + controller number | remotes 2-4 stay connected while their slot is absent (no Dolphin patch, owner 2026-12-20; §15.3) |
| **Flycast 2.7** (§15.4) | 4 | `maple_<DN> = N-1` | 5-16 silent and pinned to -1 | descriptor | ports 2-4 always look plugged in; accepted, Dreamcast games ignore idle controllers (Q14) |
| **ARMSX2 2.9.2** (§15.5) | 2 with Multitap off (default); 8 with it on | slot N → unified slot N-1 | Multitap off: 3-8 fold into P1 (ARMSX2's rule, `PadRouter.kt:423`); 9-16 silent | descriptor | with Multitap off, controllers 3-8 play as P1 (ARMSX2's rule, accepted; for 3+ players turn Multitap on for that game; an upstream request asks for "ignore extra controllers", Q11) |
| **M64Plus FZ 3.0.335** (§15.6) | 4 | `playerMap` N$DN | 5-16 silent and unmapped | descriptor | players 2-4 plugged at launch: a pad joining mid-game plays from the next launch (Q10) |
| **Joey64 0.2.14** (§15.7) | 4 | `players[N-1]` = DN | 5-16 silent | descriptor | none: standby slots keep players 1-4 present while it runs (Q9); its hotkey button as shipped, answering players 1-4 as today; its pause menu on Back is player 1's (§23 settled: Back/Guide, §15.7) |
| **hakuX** (Thimsy build, §15.8) | 4 | `controllers.json` slot N = `u:DN` | 5-16 silent, unassigned | descriptor | none |
| **YabaSanshiro 2** (Thimsy build 7, §15.9) | 2 | `pref_playerN_inputdevice` = DN | 3-16 silent; patch 0012 ignores them too | descriptor | P2 joins mid-game (upstream hotplug + stored descriptors); patch 0012 (build 8) keeps extra pads out and releases held keys (Q13) |
| **PPSSPP 2.0, Azahar, WatermelonDS, SeedlessDS, ScummVM, Shattered PD** (§15.10) | 1 | slot 1 drives the game | 2-16 silent | none | player 1 only (Q16); several pads on one player = set them all to Player 1 |
| **drastic-nano, DrasticRunner** (§15.10) | 1 | slot 1 | 2-16 silent | `EVIOCGPHYS` | as above |
| **Vita3K** (§15.10) | 1 in Thimsy (Vita3K itself: 4 in PSTV mode) | slot 1 | 2-16 silent at limit 1 | SDL order | PSTV-mode multiplayer is given up (Q17) |
| **Android games** (§15.11) | the game's own | controller number N = slot N | the game's rule | `getControllerNumber()`, order | none |
| **ES-DE launches** (§15.12) | as the app | as the app | as the app | as the app | the session starts when gammapad sees the app in front, best effort; accepted (Q15) |

**In every row the app's own hotkey binds and menu buttons are left exactly as shipped** (req 10, §9.2). No writer below touches a hotkey or menu key. The only cross-cutting effect on them is that Back and Guide come from player 1 alone, so an emulator menu on Back or Guide (Dolphin, hakuX, YabaSanshiro 2, Joey64's pause menu, possibly ARMSX2) opens only for player 1 (§23 settled: Back/Guide).

### 15.1 RetroArch 1.22.2

#### 15.1.1 How RetroArch picks players

- The raw port is the order in which devices first send input (`input/drivers/android_input.c:1350-1368`).
- Reservations remap players to devices whatever that order is (`tasks/task_autodetect.c:439-597`, run for Android at `:669-672`), over `MAX_USERS` = 16 (`input/input_defines.h:25`), bounded by `input_max_users` (`task_autodetect.c:473`). A plain-name value is compared with the device name (`:500-510`); `"vvvv:pppp Name"` matches by VID/PID only (`:511-513`), so Thimsy writes the plain name.
- Android caps pads at 8: `DEFAULT_MAX_PADS 8`, the keyboard on port 8 (`input/input_driver.h:63-65`); a device on raw port 8 or more is never read as a joypad (`input/drivers_joypad/android_joypad.c:68-69`, `:110-111`). `input_max_users` defaults to 8 (`config.def.h:1643-1646`). So players 1-8 are reserved, and slots 9-16 are silent in RetroArch (limit 8). RetroArch is an upstream APK; this cap stays.
- **Type 1 (Preferred), not 2 (Reserved):** with type 2 and gammapad off the built-in pad would move to player 5 (`:576-591`); type 1 leaves it on player 1 (`:581-583`) and repairs a stale `joypad_index` in a saved cfg.

#### 15.1.2 What is written

| What | Where | Value | Writer, and how a user choice is kept |
|---|---|---|---|
| `input_playerN_reserved_device`, N = 1..8 | `retroarch.cfg`: the card's (`${sdcard}/Android/data/com.retroarch.aarch64/files/retroarch.cfg`) and the default one Nano also launches with | `"Thimsy Player N"` | shipped cfg + rule `retroarch_cfg` `onceIfDefault` (default `""`) |
| `input_playerN_device_reservation_type`, N = 1..8 | same | `"1"` | same (default `"0"`) |
| `input_max_users` | same | `"8"` | `onceIfDefault` (defaults `"8"` and Thimsy's earlier `"5"`); a user's own count stays |
| `input_playerN_joypad_index` | not written | | RetroArch's exit save rewrites it (`configuration.c:5596-5606`); the reservations fix it at the next connect |
| `input_playerN_analog_dpad_mode`, N = 2..8 | same | `"1"`, as player 1 has | `onceIfDefault` (default `"0"`); the shipped values are UNVERIFIED |
| `android_input_disconnect_workaround` | same | `"true"` | `onceIfDefault` (default `"false"`, `configuration.c:2260`). A slot device re-created while RetroArch runs in the background is then recovered by name onto its old port (`android_input.c:983-999`, `:1468-1473`), and `pads_connected` stops growing on every reconnect (`:1361-1368` has no bound against `pad_states[MAX_USERS]`, `:148`; an upstream bug). |
| `input_menu_toggle_gamepad_combo` | not written | as shipped (2 = L3 + R3) | **Unchanged** (req 10). Nano's existing combo logic keeps doing exactly what it does today (HOTKEYS.md: 2 → 7 = hold Start while Thimsy's combo is L3 + R3 with Universal Hotkeys on, back to 2 otherwise, marker `persist.gammaos.hotkeys.ra_combo_moved`; any other value is the user's). This design adds no rule for it. |
| `input_enable_hotkey_btn`, the Select + … hotkey binds, every other `input_*` hotkey key | not written | as shipped | **Unchanged** (req 10). They are global keys read on the hotkey port, player 1 (§15.1.4). |
| `all_users_control_menu` | not written | as shipped (false, RetroArch's default, `config.def.h:974-976`) | **Unchanged.** With it false only port 0, player 1, navigates RetroArch's menu once it is open (`input_driver.c:6916-6921`); a user who turned it on keeps it. |
| Autoconfig `Thimsy Player.cfg` | `autoconfig/android/` in the card's `joypad_autoconfig_dir` and `/data/user/0/com.retroarch.aarch64/autoconfig/android/` | below | shipped file + `onceFile` template |

`Thimsy Player.cfg`:
- `input_driver = "android"`; `input_vendor_id = "1118"`, `input_product_id = "2835"`.
- `input_device = "Thimsy Player 1"`, `_alt1`..`_alt7` = Players 2-8. RetroArch reads only the main entry and nine alternatives (`task_autodetect.c:121-123`: "One main entry and up to 9 alternatives", `for (i = 0; i < 10; i++)`; the alternative's index is stored as the score's last digit, `:201-203`), so an `_alt10` or higher would never be read. Players 9-16 need no entry on Android: RetroArch there reads at most 8 pads (§15.1.1) and the limit keeps slots 9-16 silent. (Linux, where `DEFAULT_MAX_PADS` is 16, binds by udev name and needs its own files anyway, §19; past player 10 it would need a second autoconfig file.)
- **Each alt has its own `input_vendor_id_altN = "1118"` and `input_product_id_altN = "2835"`.** Scoring is per entry (`task_autodetect.c:114-207`): a VID/PID match adds 30, a name match 20, so an entry matching both scores 50, plus the entry's index. The main entry's VID/PID alone already gives every slot 30, which **ties** the stock `Xbox Wireless Controller 2020.cfg` (VID/PID 1118/2835, 30; its name "Xbox Wireless Controller 4416" matches nothing), and a tie leaves the winner to file order. With the `_altN` VID/PID, slot N+1's own entry scores 50+N and wins outright; slot 1 scores 50 on the main entry.
- **Button binds** (per player, by position): a=97 b=96 x=100 y=99, l=102 r=103, `l2_axis` +6, `r2_axis` +7, l3 106, r3 107, start 108, **select 109**, hat D-pad, sticks ±0/±1/±2/±3. These are the stock profile's binds with the one Select fix below.
- **Menu and hotkey binds: exactly today's.** The virtual pad (045e:0b13, "Xbox Wireless Controller") matches RetroArch's stock `android/Xbox Wireless Controller 2020.cfg` today (VID/PID 1118/2835, score 30; `button_map_overlay_plan.md:240`, `xbox_triggers_plan.md:533`). Every menu or hotkey key that file has (`input_menu_toggle_btn`, `input_enable_hotkey_btn` or any other `input_*` hotkey key) is copied into `Thimsy Player.cfg` **unchanged**, and none is added (req 10). **Upstream's copy has none:** `libretro/retroarch-joypad-autoconfig` `android/Xbox Wireless Controller 2020.cfg` (read 2026-12-20) holds only `input_device = "Xbox Wireless Controller 4416"`, the display name, VID/PID 1118/2835, the button and axis binds (with `input_select_btn = "4"`) and their labels; no `input_menu_toggle_btn`, no `input_enable_hotkey_btn`, no other hotkey key. So `Thimsy Player.cfg` as specified carries no menu or hotkey bind either, unless the copy on the device differs (RetroArch's "Update Controller Profiles" can bring a newer file). The template is still made from the on-device copy (phase 7), and T-N14 compares the two files' menu and hotkey keys. Consequence, stated plainly: an autoconfig menu bind works on any port (`input_driver.c:5726-5774`); if it is on Guide (BUTTON_MODE), it still reaches only player 1, because Guide never comes from slots ≥ 2 (§7.5 rule 1, §23 settled: Back/Guide).

Notes:
- **Select for players 2+ was dead.** The stock `Xbox Wireless Controller 2020.cfg` has `input_select_btn = "4"` (KEYCODE_BACK) while the pad sends BUTTON_SELECT 109 (an existing bug, so the arcade coin did nothing for player 2). The new profile fixes it. **Player 1 is not changed by this:** Thimsy's `retroarch.cfg` pins `input_player1_select_btn = "109"`, which overrides the autoconfig's Select for port 0 (`xbox_triggers_plan.md:533`: "select = 4 (KEYCODE_BACK), which the player pin 109 hides"), so player 1's Select, and with it RetroArch's Select hotkeys on the hotkey port, behave exactly as today. A device test confirms player 1's Select + R1 still fast-forwards (§20.8).
- **No `.rmp` port remap:** merging happens in gammapad, so the default `input_remap_ports[i] = i` (`input/input_driver.c:6751-6752`) is right in both modes. This supersedes `controller_layout_plan.md` §9.3.
- **The exit save** marks the file changed only when a value differs (`libretro-common/file/config_file.c:1255-1259`), so the written keys survive. Known risk: `config_save_overrides` writes the reserved device under `_device_reservation_type` (`configuration.c:5962-5970`); a user who saves an override with a changed reservation breaks reservations for that core (device test).
- **Model hacks:** `android_input.c:1181-1231` changes behaviour when `ro.product.model` contains "Play", "R800", "XD", "SHIELD", "SO-01D" or "AFT". The Cube's "Thimsy" is safe (patch:138); other devices UNVERIFIED.
- **Device names left after an input-driver reinit** (`input/input_driver.c:4731-4749`) can make a press from P2 drive player 1 briefly, until P1 presses. Whether normal use triggers a reinit is UNVERIFIED (device test).

#### 15.1.3 Cores: players per core and multitap

A core reads only the ports its console has; a slot above that count reaches a port the core never reads. Consoles that need an adapter for 3+ players need a **device type per port** (`input_libretro_device_pN`) or a core option; without it players 3+ do nothing. Each core's support is UNVERIFIED unless cited (device test per core).

| System (shipped cores; D = default) | Max with adapter | Adapter in libretro |
|---|---|---|
| NES, FDS (D mesen; fceumm) | 4 | Four Score / Hori 4-player: port device type |
| SNES (D snes9x; bsnes) | 5 (8 with two multitaps) | Super Multitap: device type on port 2 (and 1) |
| Game Boy, GBC, GBA (D sameboy, D mgba; gpsp, DoubleCherryGB) | 1 locally | link play is netplay; SameBoy's dual-GB mode uses port 2 (UNVERIFIED) |
| Genesis, Sega CD (D genesis_plus_gx) | 8 | Team Player ×2 or EA 4-Way Play: port device type |
| Master System (D genesis_plus_gx) | 2 | none |
| Game Gear (D genesis_plus_gx) | 1 | none |
| 32X (D picodrive) | 4 | Team Player: core option `picodrive_input1 = "team player"` (read in picodrive's libretro.c, 2026-12-20) |
| PlayStation (D mednafen_psx_hw; pcsx_rearmed, swanstation) | 8 | Multitap on port 1 and/or 2: core option |
| Saturn (D mednafen_saturn) | 12 on the console, **8 in RetroArch on Android** | 6-player multitap: core options `beetle_saturn_multitap_port1/2` |
| Dreamcast (flycast core, not the default) | 4 | none |
| PC Engine, PCE CD (D mednafen_pce_fast) | 5 | multitap **always on** in the core (no option; `pce_fast.input.multitap` returns 1), so no per-game file is written |
| Neo Geo, FinalBurn Neo, Arcade (D fbneo, D mamearcade; mame2003_plus) | the set's count (most 2-4; MAME core maximum UNVERIFIED) | none |
| Atari 2600 (D stella) | 2 (4 with paddles) | paddles: port device type |
| Atari 5200 (D a5200) | 4 (UNVERIFIED) | none |
| Atari 7800 (D prosystem), ColecoVision (D gearcoleco), MSX (D bluemsx) | 2 | none |
| 3DO (D opera) | 8 (daisy chain; UNVERIFIED) | none |
| Lynx, Neo Geo Pocket, WonderSwan, Virtual Boy (D mednafen_*) | 1 | none |
| PICO-8 (D fake08) | up to 8 (fake08 count UNVERIFIED) | none |

**Multitap per game (owner decision Q12: a per-game table from libretro's database).** A multitap plugged in for every game breaks some that do not expect one (ARMSX2 documents it for the PS2, `MainActivityRuntime.kt:1174-1180`; the SNES has the same), so Thimsy plugs it in only for the games that use it:
- **The table:** generated at build time from libretro-database's `users` field (the number of players each game supports) for the systems above that need an adapter for 3+ players: NES/FDS, SNES, Genesis/Sega CD, 32X, PlayStation, Saturn and PC Engine/PCE CD. A game with `users` of 3 or more gets a row; a 1- or 2-player game gets nothing. It ships in the image with Nano's provisioning rules and changes only when the table is regenerated.
- **What a row writes:** for that game, a RetroArch **game remap** (`config/remaps/<core>/<game>.rmp`) holding only the `input_libretro_device_pN` keys the adapter needs (for example the SNES Super Multitap on port 2), plus, where the core sets the adapter by core option (PlayStation, PC Engine), the matching option in a **game options file**. Both are written with `onceFile`: only if the file does not exist, so a user's own remap or options file for that game is **never** touched or merged into.
- **Static, written once:** like every other rule here (§15.0), nothing is written per launch or per connection; a written file is recorded in the `#once` sidecar and never rewritten.
- **Quick Resume agrees:** Nano's LibretroRunner reads the same remap chain and calls `retro_set_controller_port_device` from it (§15.2), so Quick Resume and RetroArch see the same adapter.
- **Adapter values, read per core 2026-12-20** (`tools/retroarch-multitap/adapters.json` has each with its source note): Mesen NES p3/p4 = 257 (Four Score implicit), FDS adds p5 = 768; FCEUmm p3/p4 = 513; Snes9x multitap 257 on port 2 (5 players), both ports for 6+ (8); bsnes 257 on port 2 only (5, so 6-8 player games need Snes9x); Genesis Plus GX Teamplayer 6-button 1793 on port 2, both ports for 6+; PicoDrive by option (above); Beetle PSX HW / PCSX-ReARMed / SwanStation by their multitap options (one port up to 4 players, both from 5); Beetle Saturn by option (one port to 6, both from 7). Alt cores get their own rows. The `users` field cannot distinguish EA 4-Way-Play-only or Team-Player-in-port-1-only Genesis games, or port-2-only PlayStation multitap games: the written file can be edited or deleted and is not rewritten.
- **Coverage, counted 2026-12-20:** 3,671 rows (NES/FCEUmm 204 each, FDS 10, SNES/bsnes 444 each, Genesis 332, 32X 41, PlayStation 664 per core). **Saturn and Sega CD emit zero rows**: libretro-database carries essentially no `users` data for them (Saturn dat: 5 entries, none 3+; Sega CD redump dat: 534 games, no users fields), and no hand list is invented in Q12's place - a 3+ player Saturn or Sega CD game needs its multitap option/device set by hand in RetroArch until upstream data exists. The generated table's `coverage` object records this per system. `users` includes hotseat maxima (golf at 8, FDS Tennis at 16); the adapter variant caps at the system's maximum.
- **The writer** is Nano's provisioning step `writeMultitapOnce` (`NanoRaConfig.cpp`), not a `#once` rule: one migration per table hash and config folder in the ownership sidecar, files only where none exists, never while RetroArch runs, and not while `auto_remaps_enable`/`game_specific_options` is false (the user's setting wins and is retried, not recorded).

Considered and not chosen: a multitap plugged in for every game (breaks the games that do not expect one), and leaving it to the user per game in RetroArch's menu (players 3+ would do nothing until set by hand).

#### 15.1.4 Hotkeys in RetroArch (unchanged, req 10)

Nothing about RetroArch's hotkeys or menu buttons is written or changed by this design. What each player can reach afterwards:

- **Thimsy's hotkeys** (save, load, fast forward, rewind, disc, quit) are injected keys and network commands (`mods/hotkeys/retroarch.json`). PhoneWindowManager starts them only from player 1 (§9.1); RetroArch's side is unchanged.
- **RetroArch's own hotkey binds** (Select + L2 / R2 / R1 / A; HOTKEYS.md "Select stays RetroArch's own hotkey button") are unchanged and are read only on the hotkey port, player 1 (`input_driver.c:5812-5814`). A player 2 pressing Select + R1 just sends Select and R1 to the game, as RetroArch does for any non-hotkey port.
- **The menu combo** (`input_menu_toggle_gamepad_combo`) stays as shipped: 2 = L3 + R3, or 7 = hold Start while Nano has moved it (Thimsy's combo on L3 + R3 with Universal Hotkeys on, HOTKEYS.md). RetroArch checks it on the RetroPad bits of **every** port (`runloop.c:5643-5653`, `input_driver.c:6895-6921`), so any of players 1-8 can open RetroArch's menu with it, as any controller can today. Once it is open only player 1 navigates it (`all_users_control_menu` false, shipped). The button map keeps showing "Hold Start" (or L3 + R3) for that menu, as today.
- **An autoconfig menu bind** in `Thimsy Player.cfg` is whatever the stock Xbox profile has today (§15.1.2). If it is on Guide, only player 1 reaches it (Guide never comes from slots ≥ 2; §23 settled: Back/Guide).
- This design adds **no** Quick Menu row for RetroArch's menu. (An earlier draft did, to replace a turned-off combo; with the combo unchanged it is not needed. A "RetroArch Menu" row could still be offered later as an extra, but it is not part of this design.)

### 15.2 Nano's own runners (Quick Resume)

- **LibretroRunner** (`nano/LibretroRunner.cpp:553-569`, `:667-685`, `.h:141-143`) has 2 ports today (`port > 1` returns).
  - It goes to **8 ports**, as RetroArch on Android, so a Quick Resume handoff keeps the same port layout.
  - An fd whose phys is `gammapad-virtual:pN` (N ≤ 8) goes to port N-1. The fd → port map is built at open and hotplug (names cached in `mInputFdNames`, `nano/NanoMenuInput.cpp:107`, `:199`, `:281`), so nothing is looked up per event. The state arrays grow from 2 to 8 entries.
  - Non-slot fds are still read for Back and system keys (`nano/NanoMenu.cpp:3667-3688`) but send no game input while any slot exists. With no slot (gammapad off), today's "every fd to port 0" stays. The Back press, the 3 s Back hold and Nano's chords in this loop come only from slot 1's fds and non-gamepad fds (`mFdPlayer`, §8.2).
  - **Players 2..8 reach the runner.** A runner session is a game, not menu context: Nano sets `sys.gammaos.gamepad.session` to `<seq>;runner:libretro` (or `runner:drastic`) when the runner starts and to `<seq>;` when it ends, and gammapad's gate lets slots up to the runner's limit through while it is live (§7.5 rule 3, §8.1). Without that rule gammapad would see Nano in front with no app focused and silence slots 2..16, so the runner would get player 1 only.
  - Only fds that poll reports ready are read, so one slot adds no syscalls. Benchmark T-N15.
  - **Device types:** the runner calls `retro_set_controller_port_device` for each port from the same remap chain RetroArch uses (game remap, content-directory remap, core remap; `input_libretro_device_pN`), so the game sees the same multitap in the runner and after the handoff, and the save state matches. **Today's runner never calls it** (no `retro_set_controller_port_device` anywhere under `nano/`, read 2026-12-20), so every core gets its default device per port; the call is new.
  - Nano's own chords in a runner session come only from slot 1 (§9.1).
- **DrasticRunner** (`nano/NanoMenu.cpp:1903-1946`, `:2494-2533`): single-player, limit 1.
- **The Quick Resume hotplug check** (`nano/NanoMenu.cpp:2365`) assumes one virtual node. It rescans when `slots_gen` changes, so slot fds that come and go during a session are picked up.

### 15.3 Dolphin (Thimsy build a33da0457)

With the EventHub patch, Dolphin's device string for slot N is `Android/N/Thimsy Player N` on every boot. Matching is exact on source, id and name (`InputCommon/ControllerInterface/CoreDevice.cpp:233-241`); hotplug updates references at once (`InputCommon/InputConfig.cpp:166-173`, `InputCommon/ControllerEmu/ControllerEmu.cpp:43-45`). Four GameCube ports and four Wii Remotes; slots 5-16 are named by no port, and are silent anyway (limit 4).

| File | Section / key | Value | Notes |
|---|---|---|---|
| `Config/GCPadNew.ini` | `[GCPadN] Device`, N = 1..4 | `Android/N/Thimsy Player N` | the file must exist: without it Dolphin defaults pad 1 to the first device and clears the others (`InputConfig.cpp:102-117`) |
| | `[GCPadN]` binds | the same unqualified positional binds in every section (GameCube A at the bottom) | unqualified binds resolve against the section's Device (`ControllerEmu.cpp:45`) |
| | `[GCPadN] Options/Always Connected` | left out (default False, `Core/HW/GCPadEmu.cpp:89-97`) | what makes "plugged in" follow the slot |
| | `[GCPadN] Rumble/Motor` | P1 as today; P2-4 `Motor 0` (unqualified: the slot's own vibrator, §7.7) | upstream's `Android/0/Device Sensors:Motor 0` (`GCPadEmu.cpp:196`) would buzz the Cube for every player |
| `Config/Dolphin.ini` | `[Core] SIDevice0..3` | `6` (GC controller) | only where still Dolphin's default (`0` for 1-3, `Core/Config/MainSettings.cpp:178-191`); GBA, keyboard or adapter choices stay |
| `Config/WiimoteNew.ini` | `[WiimoteN] Source`, N = 2..4 | `1` (Emulated) | only where still `0`/None (`Core/Config/WiimoteSettings.cpp:10-19`); a Real Wii Remote choice stays |
| | `[WiimoteN] Device` | `Android/N/Thimsy Player N` | |
| | `[WiimoteN]` binds | the Nunchuk body with `[Wiimote1]`'s fill rules (`nano/NanoDolphinWii.cpp:353-410`, `:691-759`) | **no `Device Sensors` IMU lines for 2-4**, or tilting the Cube would move every remote |
| `Config/Hotkeys.ini` | nothing | **not written, not migrated** (req 10) | stays exactly as shipped and as Nano's existing `mods/hotkeys/dolphin.json` rules keep it; see "Hotkeys.ini" below |
| `Profiles/Wiimote/Thimsy *.ini` | `Device` | P1 files: `Android/1/Thimsy Player 1`; new copies `Thimsy * P2..P4` with `Android/N/Thimsy Player N` | a profile brings its own Device (`InputConfig.cpp:78-90`, `ControllerEmu.cpp:113-121`); leaving Device out keeps the old value (`:118-119`) |
| `GameSettings/<ID3>.ini` | `WiimoteProfile1..4` | `Thimsy X`, `Thimsy X P2`, `P3`, `P4` | below |

Rules for `GameSettings/<ID3>.ini`:
- **Static files,** written per game table (`nano/NanoDolphinWii.cpp:261-265`); they change only when the table changes. Classic-controller games get `SIDevice0..3 = 0` (today only `SIDevice0`).
- **Hard invariant: `WiimoteProfile1` present ⇒ `WiimoteProfile2..4` present.** `InputConfig::LoadConfig` loads a profile into the same `inifile` it reads `WiimoteNew.ini` from (`InputConfig.cpp:83`), and `IniFile::Load` clears every section first (`Common/IniFile.cpp:239-242`, from the earlier review, not re-read), so every remote after a profiled one would read an empty `[WiimoteN]` (`InputConfig.cpp:87`). Today only `WiimoteProfile1` is written (`nano/NanoDolphinWii.cpp:262`, `:455`), harmless only while remotes 2-4 are None.
- **Profile files are written before the game-INI keys** (a missing profile raises a PanicAlert, `InputConfig.cpp:54-58`).
- **A user's own GameSettings file with only `WiimoteProfile1`** is completed by `slots56`: a Thimsy profile → the matching `Thimsy … PN` copies; a user profile → a `PN` copy of it with the Device changed.

**Plugged in or not** (the owner: "2 controllers = players 1 and 2", "never change the INI"):
- **GameCube, by stock Dolphin:** with `SIDevice = 6` and Always Connected False, `GCPad::GetInput` reports not connected while the Device is absent (`GCPadEmu.cpp:144-149`); the SI device answers no-response (`Core/HW/SI/SI_DeviceGCController.cpp:44-46`, `:172-173`; `SI.cpp:538-540`). The game sees an empty port until slot N appears, then a controller, mid-game too. During a session a slot whose pad left stays idle (§5.3), so the port stays plugged with an idle pad until the game ends. One exception: the touch overlay's input override forces its port connected (`GCPadEmu.cpp:144-145`), port 0 = P1, which always exists.
- **Wii, no Dolphin patch (owner, 2026-12-20: "We can implement the Yaba Sanshiro patch but not the dolphin patch"; Q5 superseded, the earlier guessed patch 0004 deleted).** The limit, plainly: an emulated Wii Remote 2-4 (Source = Emulated in `WiimoteNew.ini`) stays "connected" from boot whether or not its Thimsy Player device is present. It sends nothing while absent, but a game may count the idle remote or show an extra player, and the remote does not disconnect/reconnect with its controller. Config mitigations, all landed: provisioning binds Wiimote2-4 to `Android/N/Thimsy Player N` with no Device Sensors IMU lines and the slot's own unqualified `Motor 0` rumble; per-game profiles exist for P2-P4; a user whose game misbehaves can set that remote's Source to None in Dolphin and Thimsy will not undo it. Slots 5-16 are silent (limit 4).
- **GC ports in Wii games:** a Wii game that also reads GC pads gets both, as for P1 today (`SIDevice0 = 6`, `nano/NanoButtonMapReaders.cpp:2037-2039`).

**Hotkeys.ini stays as shipped (req 10).** Thimsy's three Dolphin hotkeys (save to the selected slot, load from it, the speed-limit toggle) are bound as `` `Android/0/Virtual:F2` ``, `` `…:F4` ``, `` `…:F6` `` (`mods/hotkeys/dolphin.json`, both Config folders). A **fully qualified** bind names its own device and never reads the section's `Device` line (only unqualified binds resolve against it, `ControllerEmu.cpp:45`), and `Android/0/Virtual` is the injected keyboard, which the slot change does not touch. So the shipped hotkeys keep working with `Hotkeys.ini` unchanged, and the earlier draft's `Device` migration of that file is dropped: there is no reason for it. They are reached only through Thimsy's injected keys, which PhoneWindowManager starts only from player 1 (§9.1). Dolphin's own menu on Back opens only for player 1 (§23 settled: Back/Guide). One thing is not verified (§24): whether Dolphin itself puts any **unqualified** pad binds into `Hotkeys.ini` on Android. If the device test finds such binds, they would resolve against a `Device` line naming the old device name and stop working after the rename; that would then go to the owner as a question (migrate only that `Device` line, or leave it), not be changed silently.

**Migration `slots56`** (the `kFillId` pattern, `nano/NanoDolphinWii.h:64`):
- **Scope:** every Dolphin file containing `Android/<n>/<old name>`, user files included: `Config/` GCPadNew.ini and WiimoteNew.ini; `Config/Profiles/GCPad/*`, `Config/Profiles/Wiimote/*`; `GameSettings/*`. **Not** `Config/Hotkeys.ini` (req 10, above).
- **The old name** is the stored `persist.gammaos.gamepad.device_name` (default "Xbox Wireless Controller"), read before §6.3 stops reading it.
- **The rewrite:** `Android/1/<old name>` (the owner's file, `nano/test/fixtures/dolphinwii/owner/WiimoteNew.ini`) → `Android/1/Thimsy Player 1`; tokens qualified with the old name are rewritten the same way, as trigger pins do (`nano/NanoTriggerPins.h:29-30`). Binds stay.
- **Default sections:** Dolphin creates GCPadNew.ini itself, so `onceFile` does not cover `[GCPad2-4]` and `[Wiimote2-4]` on existing installs. A new rule `ini_section` (`onceIfDefault`) counts a section as default when it is missing, has no bind keys, or equals Dolphin's own `LoadDefaults` output byte for byte (a fixture captured from Dolphin a33da0457). Written sections are recorded in the sidecar; anything else is the user's and only its `Device` line is migrated.
- **Profile hashes change:** `normalized()` keeps digits (`nano/NanoDolphinWii.cpp:267-280`), so `games.json` history gets the new hashes and old Thimsy profiles are still recognised.

**Code that knows one pad name:** `nano/NanoHotkeys.cpp:989-994`, `:1021-1024`; `nano/NanoTriggerPins.cpp:375-380` (`dolphinPins`: any `Android/N/Thimsy Player N`), `nano/NanoTriggerPins.h:88-90`, `:125`; `nano/NanoDolphinWii.h:148` (`@PAD@` per slot); `nano/NanoButtonMapReaders.cpp:1847`, `:2011`.

**Considered and not chosen (Q4):** a Dolphin-only patch making `GetPreferredId` (`Android.cpp:658-661`) return nullopt for "Thimsy Player *" (every string above would have been `Android/0/Thimsy Player N`). The owner approved the EventHub patch instead (§6.4), which fixes every descriptor-keyed emulator, not only Dolphin, and keeps the `Android/N/` strings above.

### 15.4 Flycast 2.7

- **File:** `<flycast home>/emu.cfg` (`Android.cpp:382`; the home is `kFlycastDefHome`, `nano/NanoAppFiles.h:41`), section `[input]`; rule `ini`, `section: input`, `onceIfDefault`. A user's port or device type stays.
- **Ports:** `maple_<D1> = 0` … `maple_<D4> = 3` (`core/input/gamepad_device.cpp:32`, `:790-795`). Slots 5-16: `maple_<D5..D16> = -1`, so even if gating were bypassed they would not take the next port (without an entry Flycast gives the next port by first appearance, capped at 3, `InputDeviceManager.java:203-206`). A negative port drops game buttons (`gamepad_device.cpp:85-90`) and axes (`:361`).
- **Device types:** `device2 = 0`, `device3 = 0`, `device4 = 0` (Sega Controller; the default is `MDT_None`, `core/cfg/option.cpp:201-206`).
- **Ports 2-4 are plugged whether or not a pad is there** (owner decision Q14: accepted). Flycast has no presence rule, and Thimsy ships the upstream APK without building it. Dreamcast games ignore a controller that sends nothing, so an idle port 2-4 does no harm. Considered and not chosen: building Flycast from source with a presence patch (a new build to maintain).
- **Button mapping and hotkeys: unchanged (req 10), no per-slot mapping file.** Flycast gives every Android gamepad without its own `mappings/Android_<name>.cfg` its built-in default mapping (`AndroidGamepadDevice::getDefaultMapping`, `android_gamepad.h:82-87`: the default for every name but "SHIELD Remote"; the mapping itself `:249-366`). That default is what the one virtual pad uses today, Select = `EMU_BTN_MENU` included (`:358`). Each "Thimsy Player N" gets the same default, so every player has today's buttons and today's Select = menu. Thimsy writes **no** mapping file for the player devices: a file that equals the default would change nothing and only add risk (a per-name file replaces the default for that device, so one missing key would kill a button; the file's exact keys are UNVERIFIED). An earlier draft wrote per-slot files without `btn_menu`; that is dropped.
- **Who reaches Flycast's menu:** Select opens it whatever the port (`gamepad_device.cpp:100-104`; only bitmapped game buttons check the port, `:85-90`), so any of players 1-4 can open it with Select, as any controller can today. Thimsy's own hotkeys stay on the injected "Virtual" device (`mappings/Android_Virtual.cfg`, `mods/hotkeys/flycast.json`), started only by player 1.
- **Name-keyed user files:** a user's own `Android_Xbox Wireless Controller.cfg` stops applying after the rename (§6.3; a release note). That is the user's file, not Thimsy's shipped setup, and it is not migrated.
- Applies after Flycast restarts. The flycast **RetroArch core** follows §15.1 instead.

### 15.5 ARMSX2 2.9.2

- **File:** `/data/data/com.armsx2/shared_prefs/ARMSX2.xml`; rule `xml_prefs`, `onceIfDefault` (default: missing or `{}`). An existing pin map stays.
- **Pins:** `pad_router_pinned` = `{"<D1>":0,"<D2>":1,"<D3>":2,"<D4>":3,"<D5>":4,"<D6>":5,"<D7>":6,"<D8>":7}` (pins take any port in `0 until MAX_PADS` = 8, `input/PadRouter.kt:27-28`, `:92-107`); `pad_router_all_p1` = `false` (`:81-89`). ARMSX2 has no port 9: slots 9-16 are silent (limit 8).
- **Port order** is ARMSX2's "unified slot" order: 0 = P1, 1 = P2, 2-4 = port-1 taps 1B-1D, 5-7 = port-2 taps 2B-2D (`PadRouter.kt:10-13`).
- **Multitap off (default):** 2 ports armed, pins above 1 inert (`:38-41`, `:403-411`). Slots 1-2 play; **slots 3-8 fold into P1** (`:423`): an unpinned or inert pad with no free port plays as player 1. No key changes that, and Thimsy ships the upstream APK. **Owner decision Q11:** this is accepted. For a game with 3 or more players, the user turns Multitap on **for that game** in ARMSX2 (its per-game setting, below); Thimsy never turns it on. In addition, Thimsy asks ARMSX2 upstream for an "ignore extra controllers" option (a feature request drafted in phase 11 and posted on the owner's go-ahead); if ARMSX2 adds one, a later provisioning rule can set it. The `players.txt` limit stays 8 so Multitap games keep players 3-8. Considered and not chosen: Multitap on for every game (games that do not expect one break), building ARMSX2 from source with a patch (a large new build to maintain), and limiting ARMSX2 to 2 players in `players.txt` (controllers 3+ would do nothing instead of joining player 1, but Multitap games would lose players 3-8).
- **Multitap on** (global `pad.multitap.enabled` or per game `game.<serial>.pad.multitap.enabled`, `ControllerMappings.kt:461-493`): all 8 pins apply. Thimsy never turns Multitap on by itself (`MainActivityRuntime.kt:1174-1180`). In games that take player 2 from 1B (Sonic Riders), slot 2 sits on port 2, as ARMSX2's unified order puts it (part of the accepted behaviour, Q11).
- **Port 2 plugged at boot** when two pads are present (`MainActivityRuntime.kt:1141-1144`); Nano's `session` wait makes slot 2 exist first. A slot 2 joining mid-game goes through `onPlayer2Joined` (`PadRouter.kt:408`, `:419`); safe on 2.9.2 is UNVERIFIED.
- **Button maps:** only P1 and P2 have their own; taps share P1's (`input/ControllerMappings.kt:84-95`). Every slot has the same identity.
- **Hotkeys: unchanged (req 10).** Thimsy's are injected keycodes (`pad.savestate.keycode` 132 …, `mods/hotkeys/armsx2.json`), started only by player 1; their binds are not touched. ARMSX2's own pad menu chord is UNVERIFIED and not touched either; if it sits on Back or Guide, only player 1 reaches it (§23 settled: Back/Guide), otherwise whoever ARMSX2 reads it from (device test).

### 15.6 M64Plus FZ 3.0.335

- **File:** `/data/data/org.mupen64plusae.v3.fzurita/shared_prefs/org.mupen64plusae.v3.fzurita_preferences.xml`; the rule extends `mods/hotkeys/mupen64plus-fz.json` (which writes `controllerProfile1` `ifUnset` today) with `onceIfDefault`. A user's map stays.
- **Keys:** `playerMap` = `1$<D1>,2$<D2>,3$<D3>,4$<D4>,` (`GlobalPrefs.java:414`; `PlayerMap.java:303-360`); `controllerProfile2..4` = `Thimsy`, the **same** shipped profile player 1 already has (`controllerProfile1`, written `ifUnset` by `mods/hotkeys/mupen64plus-fz.json` today); `inputShareController` = `false` (`GlobalPrefs.java:774`). All `onceIfDefault`: a user's own map or profile choice stays.
- **Hotkeys: unchanged (req 10).** The "Thimsy" profile in `files/Profiles/controller.cfg` is not edited, and no new profile is added (an earlier draft added a hotkey-less "Thimsy Players" profile for players 2-4; dropped). Today every controller feeds the one virtual pad and drives player 1 through that profile, function binds included (entries 21, 22, 26 = save, load, fast forward on keys 132, 134, 136; entry 32 = keys 97, 100, 111, meaning UNVERIFIED). After the change players 2-4 use the same profile, so every player has exactly today's buttons and binds:
  - entries 21, 22, 26 listen for keys 132, 134, 136, which only Thimsy's injection sends, on player 1's device (below); a player 2's pad never sends them;
  - entry 32's pad keys answer whichever player presses them, as they answered every controller today.
- **Thimsy's injected hotkeys keep working (`inject_device`, Thimsy's side, not M64Plus FZ's).** Once `playerMap` exists, a device not mapped drives nobody (`testHardware`, `PlayerMap.java:82-86`; with no map, as today, every device drives player 1, `:84`). Thimsy's F-keys come from `VIRTUAL_KEYBOARD` (id -1), which is in no map, so without a change Thimsy's save, load and fast forward would silently stop in M64Plus FZ although its binds are unchanged (how M64's provider treats id -1 is UNVERIFIED). `mupen64plus-fz.json` therefore gets `"inject_device": "player1"` (§9.2): Thimsy injects those keys with the device id of "Thimsy Player 1", which `playerMap` maps to player 1, so the shipped "Thimsy" profile binds fire for player 1 as today. This is needed only because of the player map, and only for M64Plus FZ by default.
- **Slots 5-16:** unmapped, ignored (`:82-86`) and silent.
- **`playerMap` has no `#id`,** so it resolves by descriptor only while `autoPlayerMapping` is false (`GlobalPrefs.java:769`); Thimsy leaves it at the default. A user who turns it on opts out.
- **When players 2-4 are plugged:** once, at launch, in the `GamePrefs` constructor: player N is plugged if its mapped device is present (`GamePrefs.java:618-625`). A pad joining mid-game plays from the next launch; one that leaves stays plugged (its slot stays idle, §5.3). **Owner decision Q10: at launch.** Thimsy does not write `allEmulatedControllersPlugged` (`GlobalPrefs.java:771`, used at `GamePrefs.java:623-625`), so N64 games see exactly the controllers present when they start; a user who turns that setting on in M64Plus FZ gets all four plugged, by their own choice. Considered and not chosen: writing it on, so mid-game joins work (every game would then see four controllers, and Smash Bros. and Mario Party would show empty human players).

### 15.7 Joey64 0.2.14 (the default N64 emulator)

How Joey64 assigns players (read at v0.2.14):
- A pad bound to a player by descriptor plays as that player (`MainActivity.kt` `playerFor`, `:4193-4211`; `PadDevices.matches`, `PadDevices.kt:117-121`).
- An unbound pad seen for the first time takes the first player set to None and is **saved** to "All games" under its descriptor (`claimFreePlayer`, `:4218-4245`): press order decides once, for good.
- With no built-in pad present, a pad first plays as the Built-in player (`:4219-4221`): that is how today's single virtual pad becomes P1 (the slot device is external, not in `PadDevices.kt:18-34`).
- A bound pad missing when a game starts pauses on "<name> isn't connected" (`connectAtStart`, `:4391-4402`; `showNextCard`, `:4406-4421`). Ports 2-4 are plugged from config, not presence (`:4148`, `:4263`).

What is written:
- **`files/controls/all.json`** (`ControlsStore.kt:25`): `players[0..3].device` = `{"kind":"pad","descriptor":"<DN>","name":"Thimsy Player N"}`. New installs: the first-run hook `mods/joey64-first-run.hook:143-196` (it writes P1 = `builtin` today). Existing installs: a new `json_players` rule, `onceIfDefault`; defaults `builtin` for P1 (Thimsy's) and `none` for P2-P4. A player the user set to anything else stays.
- **`connecting.json`:** `{"ask":"Never"}`, `onceIfDefault` (default `Every`, `Connecting.kt:25`): no new-controller card; slots 5-16 then play as no one (and are silent).
- **Standby slots:** `com.joeysretro.joey64 4 standby=4` in `players.txt`: slots 1-4 exist while Joey64 is the session's app, so a bound player is never missing and the pause never fires for a slot. **Owner decision Q9:** players 1-4 are bound to Thimsy Players 1-4 (above) and kept present as standby slots while Joey64 runs; an empty player is an idle device that sends nothing. Considered and not chosen: binding player 1 only (Joey64 would hand out players 2-4 by who presses first, save that for good, and later pause for whichever pad is missing).
- **Hotkeys: unchanged (req 10).** Joey64's hotkey button and its chords (stats, slow motion, GameShark and the rest) stay exactly as shipped; nothing in `hotkeys.json` or Joey64's controls is written for hotkeys. Who reaches them afterwards:
  - the hotkey button + another button works from **any** device (`:4646-4652`, `:4664-4667`), and single hotkey keys from any device (`:4677`): every player 1-4 can use them, as every controller can today;
  - Thimsy's F-key hotkeys, which Joey64 reads "on their own" from the injected keyboard: started only by player 1 (§9.1); the device test checks they still arrive with the player bindings written (if not, `inject_device` as for M64Plus FZ, §9.2);
  - the pause menu is on Back (`:4640-4643`), and Back never comes from slots ≥ 2: only player 1 opens it (§23 settled: Back/Guide).
- **Joey64 updates itself,** so its source can drift from 0.2.14; the device test re-checks every release.

### 15.8 hakuX (Thimsy build)

- **File:** `/data/data/com.rfandango.haku_x/files/controllers.json`: `{"slots":[{"mode":"device","key":"u:<D1>","name":"Thimsy Player 1"}, …]}` for players 1-4 (`data/Controllers.kt:98-102`, `:235-236`, `:326-378`).
- **Writer:** `onceFile` + `template` when missing; existing files need a new `json_slots` format (`json_keys` handles only top-level strings, `nano/NanoHotkeys.cpp:686-709`), which fills only slots still in `auto` mode; `device` or `off` slots stay.
- **Ports plug while assigned** (`data/Controllers.kt:315-319`), so player N appears with slot N. Slots 5-16 match no slot (`assign`, `:326-341`) and are silent.
- Default maps are positional Xbox (`:248-294`). The Xbox has 4 ports: no patch can add players.
- **Hotkeys and menu: unchanged (req 10).** Thimsy's hotkeys reach hakuX as today (`mods/hotkeys/hakux.json`), started only by player 1. Its menu is on Back, which slots ≥ 2 never send, so only player 1 opens it (§23 settled: Back/Guide).

### 15.9 YabaSanshiro 2 (Thimsy build 8; added-apps pins build 7 until mirrored)

- **File:** `/data/data/org.devmiyax.yabasanshioro2/shared_prefs/org.devmiyax.yabasanshioro2_preferences.xml`, keys `pref_player1_inputdevice` = `<D1>`, `pref_player2_inputdevice` = `<D2>` (`Yabause.kt:2613-2668`).
- **Writer:** `xml_prefs`, `set` for P1 (Yaba fills P1 itself with an arbitrary device on first run, `:2617-2626`) and `onceIfDefault` for P2. A user's P2 stays.
- **2 players** (`PadManagerV16.kt:540`); the Saturn 6-player multitap is not in this build, and adding it is out of scope (Beetle Saturn, the default Saturn core, covers 3+ players, §15.1.3). Slots 3-16 are silent (limit 2).
- **Patch `tools/yabasanshiro2/patches/0012-players-follow-their-device.sh`** (owner decision Q13, confirmed 2026-12-20; in series, build 8). Checked against the pinned 1.20.55 source: the game screen already registers an `InputDeviceListener` and re-runs `updateInputDevice()` on add/remove, so **player 2 joining mid-game already works upstream** once the descriptors are stored. What 0012 adds: input from any other **gamepad or joystick** device is consumed before the pads, the menu and waiting dialogs (upstream, an extra pad could navigate the menu); and a removed player's held keys are released (synthetic ACTION_UP through `padManager.onKeyUp` while the old pad is still selected) so no Saturn button sticks. Keyboard-source input is **not** filtered by descriptor: Thimsy's injected F2-F8 from `VIRTUAL_KEYBOARD` (§9.2) and patch 0005 keep working exactly as today. With neither descriptor stored, nothing is filtered. Verified host-side 2026-12-20: applies after 0005/0007/0009/0010 on the pinned source; the helper compiles against android.jar. A full Gradle build and a device test are still owed (§20.6).
- **Hotkeys and menu: unchanged (req 10).** Thimsy's F2-F8 handling is its own existing patch (`mods/hotkeys/yabasanshiro2.json` note), started only by player 1; patch 0012 does not touch it and, by its own rule, leaves keyboard-source input (the injected F-keys) unfiltered; the device test still checks they arrive. The menu is on Back, never sent by slots ≥ 2, so only player 1 opens it (§23 settled: Back/Guide).
- Line numbers above were re-checked against the pinned 1.20.55 source on 2026-12-20 (`updateInputDevice` at Yabause.kt:2438, `dispatchKeyEvent` :1959, `onGenericMotionEvent` :1948 - there is no `dispatchGenericMotionEvent` override).

### 15.10 Single-player apps

PPSSPP 2.0, Azahar, WatermelonDS, SeedlessDS, ScummVM, Shattered Pixel Dungeon, drastic-nano and DrasticRunner, and Vita3K outside PSTV mode read every pad (for example PPSSPP `InputDeviceState.java:112-127`, Azahar `native.cpp:893-931`, Vita3K `ctrl.cpp:350-356`; PPSSPP and Vita3K citations not re-verified).

- **Limit 1:** only player 1 drives them, so a second person's pad does not steer the one character. Their own pad hotkeys are not changed (req 10): Azahar's and WatermelonDS's L3/R3 screen binds, Nano's existing take-off of those binds while Thimsy's combo is L3 + R3 (HOTKEYS.md), PPSSPP's pad binds all stay as shipped. With limit 1 only player 1's presses reach these apps at all, so only player 1 reaches those binds too; that follows from the limit, not from a change to the binds. **Owner decision Q16:** limit 1, player 1 only. Considered and not chosen: every controller steering the one character, as today (a second person's pad could then take over the game, and every controller would reach those binds).
- **To play together** on one character (a parent helping a child), set both controllers to Player 1 in External Controllers: they share player 1.
- **Today** every pad drives these apps (one virtual pad); after this change only player 1 does (Q16). The release note says so, with the "set both to Player 1" tip.
- **Vita3K in PSTV mode** has 4 ports filled in SDL's open order; names beginning `uinput-` are skipped (`ctrl.cpp:156-161`) and a second device with the same SDL GUID is never opened (`:163`); distinct names should keep slots apart if the SDL3 GUID hashes the name (UNVERIFIED). **Owner decision Q17: Vita3K is 1 player** (`players.txt` limit 1) in every game; PSTV-mode multiplayer is given up. With limit 1, slots 2-16 send nothing to Vita3K, so its SDL port order no longer matters. Considered and not chosen: limit 4 (PSTV-mode games would get players 2-4, but outside PSTV mode every controller up to 4 would drive the one player).
- **DraStic** itself is not shipped (§3); `mods/hotkeys/drastic.json` remains for a user who installs it, so `players.txt` names it with limit 1 (`com.dsemu.drastic 1`), or it would get 16 as an unknown package.

### 15.11 Android games

- Android games and apps see slots 1..k with controller numbers 1..k, so player LEDs and `getControllerNumber()` match the player. Thimsy's Android Games launcher (`tools/android-games`, `org.thimsy.androidgames`) passes games through unchanged; the launcher itself is a menu (limit 1).
- Nothing is written. Unknown packages get limit 16: slots above the game's own count do whatever the game does with extra controllers. Back and Guide come only from player 1 (§7.5 rule 1), and Android's own BACK fallback is not given for player 2's B or Select (§11), so player 2 cannot leave the game, even in a game that leaves B unhandled (S23).

### 15.12 ES-DE launches

- ES-DE launches the same apps (`mods/esde-emulators.txt`: RetroArch cores, Flycast, M64Plus FZ, WatermelonDS, Azahar, Dolphin, hakuX, ScummVM, PPSSPP, ARMSX2), so the same config applies and each behaves as in its row above.
- ES-DE itself is a menu (limit 1, §8.1).
- The difference is the session start: ES-DE does not go through Nano's launch path, so gammapad sees the launch on `fg_pkg`. For limits that is immediate; for Joey64's standby slots it is before Joey64's `connectAtStart` in practice (UNVERIFIED timing); ES-DE's default N64 emulator is M64Plus FZ anyway. **Owner decision Q15:** accepted as best effort. Considered and not chosen: a system hook that holds every app launch until gammapad is ready (a change to Android's app start on every launch, for one emulator's timing).

---

## 16. Scenarios, step by step

All on an RG Cube (the same on every supported handheld: each has built-in controls, §5.10), Controller Enable On, Merge On unless stated, Dolphin GameCube as the example game where one is running. "P1" = player 1 = slot 1.

**S1. One controller.**
1. At home, built-in only: slot 1 = {built-in}. Apps see one pad, "Thimsy Player 1".
2. An Xbox pad A connects: A joins slot 1 (merged). Still one pad in every app. A and the Cube both drive P1, both use menus and hotkeys, ABXY Swap applies to both.
3. Launch a GameCube game: Dolphin's port 1 is `Android/1/Thimsy Player 1`, ports 2-4 name absent devices, so they read "not connected".

**S2. Two controllers.** A (P1, merged) and a DualSense B connects → slot 2 is created. Dolphin port 2 connects at once, mid-game too. B presses Start: Dolphin's P2 pauses as the game decides; B pressing Guide or Back does nothing (§7.5), so B cannot open Dolphin's own menu either (§23 settled: Back/Guide); B cannot open the Quick Menu or use Thimsy's hotkeys.

**S3. Three and four controllers.** C → 3, D → 4. Dolphin ports 1-4 answer. RetroArch players 1-4 follow the reservations, whatever order the pads were pressed in.

**S4. Five controllers in Dolphin.** E → slot 5. Dolphin has 4 ports and the limit is 4, so E sends nothing while Dolphin is in front. In RetroArch (limit 8) E is player 5: a 5-player SNES game gives E player 5, because Thimsy's per-game multitap table (Q12, §15.1.3) has already plugged the Super Multitap in for that game; a 2-player SNES game has no multitap, and E does nothing in it.

**S5. Sixteen controllers.** Slots 1-16 exist (with the built-in pad and 16 externals under Merge On: built-in + ext1 on slot 1, ext2..ext16 on 2..16). RetroArch hears 1-8; Dolphin 1-4; PPSSPP only 1.

**S6. A 17th controller.** All numbers taken: it waits. Nano shows "All 16 players are taken. This controller waits for a free player." In External Controllers it reads "Waiting"; pressing its buttons or D-pad lights its row (nothing buzzes, the cursor stays); player 1 can move to its row and press Vibrate to make it buzz, and can give it a number (it then shares that player). When anyone disconnects, the waiting pad takes the freed number at once.

**S7. Merge Off.** Built-in = P1 alone. A → 2, B → 3. In a single-player app (PPSSPP, limit 1) A and B do nothing; to let A play PPSSPP, set A to Player 1 (it then shares player 1 with the built-in controls) or turn Merge On.

**S8. Disconnect mid-game, then a new pad.** P1 (built-in + A), P2 = B, P3 = C in Dolphin. B's battery dies: slot 2 stays as an idle device until the game ends (Dolphin port 2 stays plugged, idle); C stays P3. D connects: lowest free is 2, D joins the idle slot 2 device and plays as P2 at once. This is req 7's example.

**S9. Disconnect and reconnect.** B (P2, automatic) drops and comes back: `PlayerPlan` remembered 2 for B's controller key, and 2 is still free, so B is P2 again (Q7), even if a lower number had come free meanwhile. If D took 2 meanwhile, B gets the lowest free (4, if 3 is C). If B had been **set to 2 by hand**, it would return to 2 even with D on it, and share player 2 with D (Q6); player 1 can then move one of them.

**S10. A gap remains.** P2 left, P3 stayed, the game ends, a new game starts with two controllers: P1 and P3. Nobody is renumbered (req 7). Player 1 opens External Controllers and sets C to Player 2 (Left once on C's row). Dolphin's port 2 is C from then on, port 3 empty.

**S11. Manual reassignment and overlap.** Player 1 sets C to Player 3 where D already is: C and D share P3; both drive Dolphin's port 3; both rumble. Their rows show "Player 3 *" and "Shares player 3 with …". Setting C to Automatic gives it the lowest free number.

**S12. Someone else on player 1.** Player 1 sets B to Player 1: slot 1 = {built-in, A, B}. B can now open the Quick Menu, use hotkeys, navigate ES-DE; B's face buttons get ABXY Swap. Slot 2 becomes idle (in a game) or is removed.

**S13. The merged pad leaves.** A disconnects: slot 1 = {built-in}. B stays P2. E connects: slot 1 is free for an external, so E joins P1.

**S14. Merge toggled while playing.** Merge On → Off from the Quick Menu with A merged: A takes the lowest free number from 2 (say 4), at once. Off → On: A (last merged, still connected) rejoins slot 1, its 4 freed.

**S15. Sleep and wake.** P1 = built-in + A (merged), P2 = B, P3 = C (C set to 3 by hand), all Bluetooth, in a RetroArch game. The handheld sleeps: the Bluetooth pads drop (USB ones stay). gammapad keeps running and remembers A → 1, B → 2 (automatic) and C → 3 (manual). On wake they reconnect in any order, say C, then B, then A:
1. C comes back first: its hand-set 3 is taken back (Q6).
2. B: its old 2 is free, so B is P2 again (Q7), although the lowest free number would also be 2 here.
3. A: slot 1 has no external member, so A rejoins slot 1 as the merged pad.
Everyone is where they were, whatever the wake order (without the remembered numbers C would have taken 2 and B 3). The idle slots kept during the game (§5.3) mean RetroArch never lost its ports. After a **restart** of the handheld none of this is remembered: the pads take numbers fresh, and C's hand-set 3 is gone.

**S16. Docked to a monitor.** Nothing special (OA-77 F2: Merge applies in every display mode). With Merge Off and the Cube in the dock, the built-in pad is P1 and owns the menus (always, req 13: it can never be moved off player 1, so an external pad joins it on player 1 rather than replacing it); the person holding the external pad (P2) cannot navigate until they set it to Player 1 or turn Merge On (recommended for docked play; the default).

**S17. Dual Screen.** The controller never has focus on the second screen. The Quick Menu and Applications over a game are touch-only on the second screen: not menu context, so every player keeps playing the game. The button map over a game takes the pad: menu context, players 2..16 silent until it closes. External Controllers opened from the touch-only Quick Menu (§10.6): player 1 taps a controller's row and taps the Vibrate pill (XMB) or the Y zone (DSi, Minima); that controller buzzes. Meanwhile every player keeps playing, and each player's presses also light their own row. A tap on a row opens its picker; a tap on a number sets it.

**S18. Controller Enable Off.** (A new install has it on, Q1; this is a user who turned it off, which Thimsy keeps, Q2.) No slots, no Merge, no External Controllers list ("Needs Controller Enable"). Android numbers raw pads; emulators bound to "Thimsy Player N" find nothing and fall back to press order. **Every controller** drives Nano, the Quick Menu, ES-DE and Android's screens and can use Thimsy's hotkeys, exactly as today (Q18): there is no player 1 to limit them to. ABXY Swap does nothing (each pad uses its own key layout, as today; `linux-next:docs/linux/PARITY.md:66`, PA-28).

**S19. At home vs in a game.** At home (Nano, ES-DE, Settings): menu context, only player 1 navigates; players 2..16's presses do nothing (in External Controllers they only light their own row, as player 1's presses light theirs while navigating). Launch a game: the limit of that app applies; everyone up to the limit plays. Open the Quick Menu over the game: menu context again. The game keeps running but gets **nobody's** input while the menu is up, player 1's included, as today (Q19): the dispatcher drops all game input while `drop_input` is 1, and gammapad silences slots 2..16. Players 2..16 wait; when player 1 closes the menu, everyone plays again (for players 2..16, a button held through the menu is ignored until let go, §7.5).

**S20. Quick Resume.** A 2-player RetroArch game handed to Nano's LibretroRunner: Nano sets `session` to `runner:libretro`; gammapad treats the runner as a game (not menu context), so P1 and P2 both reach it; the runner maps slot fds to ports 0-7 with the same device types RetroArch will use; Nano's chords come from slot 1 only; the 3 s Back hold from P1 returns to Nano. P1 opens the Quick Menu over the runner: menu context, P2 is silent until it closes. After the hand-off to RetroArch, P1 and P2 are on ports 1 and 2 there too.

**S21. Emulator hotkeys with two players (req 10: nothing about them changed).** A (P1, merged) and B (P2).
1. RetroArch, Thimsy's combo Start + Select (RetroArch's menu combo stays 2 = L3 + R3): player 1 holds the Cube's Anbernic button + R1, or on A (an Xbox pad, which has no Anbernic button) holds Thimsy's combo Start + Select and presses R1 → Thimsy saves a state. B tries Thimsy's chord with its own Start + Select + R1, or its Guide → nothing (PhoneWindowManager's `nanoPlayerOneKey` ignores slot 2's keys, and Guide never comes from slot 2): the game just gets Start, Select and R1. A presses Select + R1 → RetroArch's own fast-forward hotkey (hotkey port). B presses Select + R1 → the game gets Select and R1. B presses L3 + R3 → RetroArch's menu opens, as it would today; A navigates it, B cannot (`all_users_control_menu` false).
2. Thimsy's combo set to L3 + R3: Nano has moved RetroArch's menu to hold Start (7), exactly as today. B holding Start opens RetroArch's menu, as any controller can today.
3. Joey64: B presses Joey64's hotkey button + a button → Joey64 runs that hotkey, as today. B presses Back → nothing, and B's B, which Joey64 leaves unhandled, no longer turns into Back (§11); A's Back opens the pause menu (§23 settled: Back/Guide). Player 1's Anbernic + R1 on the Cube (or Start + Select + R1 on A) → Thimsy's F2 save, read by Joey64 from the injected keyboard.
4. Flycast: B presses Select → Flycast's menu opens, as today.
5. M64Plus FZ: player 1's Anbernic + R1 (or Start + Select + R1 on A) → Thimsy injects F2 on "Thimsy Player 1" (`inject_device`), the "Thimsy" profile saves. B's controls come from the same "Thimsy" profile.

**S22. Which controller is which (req 11, req 12).** Merge On; A (Xbox, merged, P1), B (DualSense, P2), C (Pro Controller, P3), D (8BitDo SN30 Pro without a motor, P4). Four people hold four controllers and nobody knows which one is player 3.
1. Player 1, holding A, opens Quick Menu > Controller > External Controllers. Nano sets identify on; gammapad now reports a press on any of them: the Cube's buttons, A, B, C and D.
2. Player 1 presses Down on A three times to reach "Pro Controller  Player 3". The cursor moves each time, and A's row lights from the first press and stays lit while player 1 scrolls (a light dot before "Xbox Wireless Controller"; re-lit at most every 250 ms): the screen shows player 1 that the pad in their hands is A. The prompt at the foot reads "(Y) Vibrate" (XMB), or "Back (Y) Vibrate OK" in the DSi bar, or the centre pill in Minima. Player 1 presses Y on A.
3. Nano writes `vibrate=<seq> 12` (C's member id). gammapad plays one 400 ms buzz on C only: not on A, B or D, not on the Cube's motor, and no app sees it. It answers `vibrated <seq> ok`; C's row lights for 1 s. Two rows are lit now, as expected: A's (player 1's Y press on A) and C's (the buzz; C is the cursor row, so its light dot shows on top of the cursor highlight). The person holding the buzzing controller knows they are player 3.
4. Player 1 presses Y again at once: gammapad answers `busy` (within 1 s), nothing more happens (A's row lights again for the press); a second later Y buzzes C again.
5. Player 1 moves to "8BitDo SN30 Pro  Player 4": no Vibrate prompt; the description begins "No vibration motor." Pressing Y there shows the banner "No vibration motor" and sends nothing. The person holding D presses any button or the D-pad on it: D's row lights for 1 s; player 1's cursor does not move.
6. The person holding B presses Y, A, Start and the D-pad on B, hoping to buzz it: B's row lights on each of them (at most every 250 ms), nothing vibrates and player 1's cursor stays where it is. Waggling B's stick lights nothing (sticks never count, for any controller). Only player 1 can make a controller buzz.
7. Someone presses a button on the Cube while A is in player 1's hands: the "Built-in controls" row lights and the cursor moves if it was a navigation button (the Cube is player 1 too).
8. Player 1 sets D to Player 1 by hand: D now shares player 1 with the Cube and A. D has no motor and the built-in row has no Vibrate, so Vibrate cannot tell D from the Cube. The person holding D presses a button: D's row lights, and the press also navigates (D is player 1 now). The Cube, A and D are each told apart by their own row light. (A second motorless pad on Player 1 would be told apart the same way; an earlier draft could not, §25.)
9. Player 1 presses A on C's row, opens Player Number, presses Y there: C buzzes again (the picker's controller, whichever number row the cursor is on) and the "Player 3 — This controller" row lights; then player 1 chooses Player 5 for C (C's number 3 is freed; nobody else moves). Player 1 presses B: back to the list; Nano sets identify off when the screen closes, and gammapad stops reporting presses and refuses `vibrate`.

**S23. Player 2's B in an Android game that ignores B.** A (P1) and B (P2) play an Android game (limit 16) that handles only A, X and the sticks. B presses its B button: the game leaves it unhandled; Android's `Generic.kcm` would turn it into BACK and close the game, but PhoneWindowManager gives no BACK fallback for a key from slot 2 (§11), so nothing happens. B's Select: the same. A presses B: the BACK fallback is given as today (player 1), so the game goes back as it does now. B's A in a menu of the game: its DPAD_CENTER fallback is given (players 2..N confirm in a game's own screens as today).

**S24. Player 2's Share button and touchpad.** A (P1, an Xbox Series pad on Bluetooth) and B (P2, also an Xbox Series pad), with C (P3, a DualSense). A's Share (KEY_RECORD on its Consumer Control node) works as it does today (A is player 1; its companion node is left to Android). B's Share does nothing: gammapad holds B's Consumer Control node grabbed (§5.9). C's touchpad moves no pointer, in ES-DE or anywhere. Player 1 sets C to Player 1: gammapad releases C's touchpad and motion nodes, and C's touchpad works as an Android touchpad again.

**S25. Stepping a number with Left/Right during a game.** B is P2 in a Dolphin game. Player 1 opens External Controllers and presses Right five times on B's row: the value shows 3, 4, 5, 6, 7; 700 ms after the last press (or as soon as the cursor leaves the row) Nano sends one `assign` to 7. B joins slot 7; slot 2 is idle until the game ends; slots 3..6 were never created, so Dolphin's ports 3 and 4 stay unplugged. B on Waiting: Right shows Player 1, Left Player 16.

**S26. The built-in controls stay player 1 (req 13).** An RG Cube, Merge On; A (Xbox, merged, P1), B (DualSense, P2).
1. Player 1 opens External Controllers and moves the cursor onto "Built-in controls  Player 1". The description reads "The handheld's own controls. They are always player 1 and can't be given another player. Pressing them lights this row." A, Left, Right and Y do nothing there; no picker opens.
2. Player 1 sets A to Player 2 (Right once on A's row, or the picker): A now shares player 2 with B. Slot 1 = {built-in}: the Cube still opens the Quick Menu and holds Back; nobody is left without a player 1.
3. Player 1 turns Merge Off: there is no merged pad to move (A is hand-set on 2), so nothing moves; the built-in controls stay on 1. Merge On again: nobody was the merged pad when Merge went off, so the earliest connected automatic external, B, joins slot 1 together with the Cube, and B's place in player 2 is freed (A stays on 2) (§5.6). The Cube never moved.
4. Player 1 sets A to Automatic: A drops its hand-set mark and keeps 2, the lowest number free for it. The Cube is not involved; Automatic is never offered for it.
5. The handheld sleeps and wakes: A and B come back on their remembered numbers (Q6, Q7); the Cube's controls were never away from slot 1, and even if their nodes re-registered they would rejoin slot 1 at once, with no remembered number.
6. Player 1 turns Controller Enable off: no players at all (every controller drives the menus, Q18). On again: gammapad starts and its first plan puts the Cube's controls in slot 1 before anything else; A and B are then planned as after any gammapad restart in the same boot (§5.8). Whatever they get, the Cube is player 1.
7. Something sends `sys.gammaos.gamepad.assign=<seq> 1 3` (member 1 = the built-in pad; only Nano may set it, §7.8.1, and Nano never sends this): gammapad logs and ignores it; the Cube stays player 1 (T-G19).

---

## 17. Per-frame cost (no-performance-regressions rule)

| Path | Added work | When |
|---|---|---|
| gammapad, per input event | one array index (member → slot), the OR of a few held masks, one bit test (player-1-only keys, slots ≥ 2), one compare with the cached limit | per event, not per frame |
| gammapad, rumble | per FF play, a loop over the slot's members (≤ 17) | per play |
| gammapad, remembered numbers (Q6, Q7) | one map lookup by controller key on arrival, one insert on departure, the `seen` lines in the slots file rewrite | per connect or disconnect |
| gammapad, properties | one thread blocked in `__system_property_wait` on the global serial; per wake about a dozen `__system_property_serial` compares, well under a microsecond (§7.2) | once per property set anywhere in the system; property sets are events, not frames (a per-frame setter, if the Cube has one, is checked in §24) |
| gammapad, companion nodes (§5.9) | one `EVIOCGRAB` per companion node when its member moves into or out of slot 1; a grabbed companion's events are read and dropped | per move; per event of a silenced companion |
| gammapad, member moves | stop and erase the member's uploaded effects (`EVIOCRMFF`, a few per node, §7.7) | per Part |
| gammapad, identify mode | per press from **any** member (slot 1's included, req 12): one code-class test (counted button, D-pad direction), one timestamp compare (250 ms), at most one property write (at most 4 a second per controller, so a few a second while player 1 scrolls); outside identify mode one flag test | per press, only while External Controllers is open; nothing per frame |
| gammapad, Vibrate | per request: one seq parse, one timestamp compare, one `EVIOCSFF` + one `EV_FF` write per motor node, one `EVIOCRMFF` from a timerfd 500 ms later (the 400 ms buzz plus 100 ms) | only on player 1's Y press, at most once a second per controller |
| EventHub | two string compares, one property read, a scan of open devices | per device open |
| InputDispatcher | nothing | — |
| PhoneWindowManager | one `SparseIntArray` lookup per key; in `dispatchUnhandledKey`, the same lookup only when the fallback would be BACK, HOME or MENU | per key |
| Nano `pollInput`, the runner loop, nano-rescue, drastic-nano | one array load per event (`mFdPlayer[fd]`) | per event |
| Nano External Controllers | two property serial pointer compares per loop pass, at most every 100 ms while the screen is still (§10.5); redraws only while a row light is on or fading (about 1 s after a report) or a `vibrated` answer is awaited, so over a running game a still screen adds no per-frame redraw | only while the list or the picker is open |
| Nano LibretroRunner | the fd → port map built at open; ready fds only | at open/hotplug |
| Devices | up to 16 uinput pads, which exist only while used; one Trigger Keys device, as today (§7.6) | at create |

A single-pad user runs today's path plus one index and one compare per event. Host benchmarks T-G12 (gammapad events/s, 1 and 4 pads, against build 56's transformer) and T-N15 (the runner loop) guard it. Nothing new runs per frame on the H700.

---

## 18. Migration of existing users (`slots56`, one time)

| What | Old | New | How the user's choice is kept |
|---|---|---|---|
| Merge key | `persist.gammaos.gamepad.merge` (gammapad, Nano's row, the Settings tree, Nano's button map, the Toolbox, LineageParts, TvSettings) | `persist.gammaos.gamepad.merge_external` (§14) in all of them | a stored `0` is copied once, by gammapad before its first plan; every reader falls back to the old key until the new one is stored |
| Merge meaning | On: every pad P1; Off: primary P1 (`controller_layout_plan.md` §9) | owner56-1 | release note |
| ABXY Swap | swaps every pad | player 1 only | the same key; release note ("players 2 and up are always by position") |
| Identity | `device_name`/`vid`/`pid`, 02fd preset | fixed "Thimsy Player N" 045e:0b13; the rows and presets removed (Q3) | release note; 02fd RX/RY calibration moved to output codes; the old `device_name` is read once for the Dolphin rename, then never again |
| Dolphin | `Android/1/<old name>` in GCPadNew.ini, WiimoteNew.ini, Profiles, GameSettings | `Android/N/Thimsy Player N`; GCPad2-4, Wiimote2-4 (Emulated; remotes stay connected while absent, no Dolphin patch), Profile2..4 | §15.3: only default sections written; user binds kept, Device lines migrated. `Hotkeys.ini` is not migrated (req 10) |
| RetroArch | no reservations, `input_max_users` 5 (earlier plans) | reservations 1-8, 8 users, workaround on, `Thimsy Player.cfg` (today's menu and hotkey binds copied unchanged) | `onceIfDefault`; the menu combo, hotkey binds and `all_users_control_menu` are not touched (req 10) |
| RetroArch multitap games (Q12) | none | per-game remap and options files for 3+ player games, from the libretro-database table (§15.1.3) | `onceFile`: a game that already has a user remap or options file is skipped |
| Flycast | none | `maple_*`, `device2-4` (ports 2-4 always plugged, accepted, Q14) | `onceIfDefault`; no mapping file written, Select = menu stays (req 10) |
| ARMSX2 | none | 8 pins; Multitap left as the user has it (Q11) | `onceIfDefault` (missing or `{}`) |
| M64Plus FZ | `controllerProfile1` = Thimsy only | `playerMap`; `controllerProfile2..4` = the same "Thimsy" profile; `allEmulatedControllersPlugged` not written (plugged at launch, Q10) | `onceIfDefault`; the profile file is not edited (req 10) |
| Joey64 | P1 `builtin` | P1-4 descriptors, `ask Never`, standby slots 1-4 (Q9) | `json_players` keeps a user's own player; the hotkey button and `hotkeys.json` are not touched (req 10) |
| hakuX | none | `controllers.json` slots | only `auto` slots filled |
| YabaSanshiro 2 | Yaba's own P1 | P1 D1 (`set`), P2 D2; patch 0012 in the next Yaba build (Q13) | P2 `onceIfDefault` |
| Single-player apps, Vita3K | every controller drives them | player 1 only (`players.txt` limit 1, Q16, Q17) | nothing written in the apps; release note ("to play together on one character, set both controllers to Player 1") |
| Control Center key device | "Xbox Wireless Controller" | "Thimsy Player 1" | only the old default is migrated |
| Controller Enable | default 0 (the Toolbox's default "false") | default 1 wherever nothing is stored (Q1); written as "1"/"0" only | any stored off value ("0", "false") is kept; no one-time switch-on (Q2) |
| Hand-set numbers (Linux OA-77) | swap rule; kept while connected | overlap rule; kept until the handheld restarts (Q6); automatic numbers come back if free (Q7) | nothing to migrate: numbers are never stored across a restart, before or after |
| Emulator hotkey binds and menu buttons (every emulator) | as shipped | **as shipped** | nothing migrated, nothing written (req 10, §9.2) |

**Who runs which step, and in what order.** The steps belong to two programs, and gammapad starts before Nano at boot (`gammapad.rc` starts it with SurfaceFlinger in Nano mode), so gammapad must do the steps it reads itself:
- **gammapad**, at start, before it plans any player, guarded by its own marker `persist.gammaos.migrate.slots56_pad` (set to 1 when both steps are done): (1) if `persist.gammaos.gamepad.merge_external` is unset and `persist.gammaos.gamepad.merge` is stored, copy it (only `0` changes anything, as `1` is the default); (2) if the stored `device_pid` is 0x02fd, move the RX/RY calibration keys to the 0b13 output codes (T-G6). Until (1) is stored, gammapad and every other reader fall back to the old key (§14), so even a gammapad that cannot write the property (a denial) plans with the user's Merge.
- **Nano**, at its first start after the update, with the `kFillId` pattern (`nano/NanoDolphinWii.h:64`) and its own marker `persist.gammaos.migrate.slots56`: the Dolphin rename and default sections (§15.3), the GameSettings Profile2..4 completion, the Control Center key device, and the provisioning rules (RetroArch, Flycast, ARMSX2, M64Plus FZ, Joey64, hakuX, YabaSanshiro 2, the multitap table), which run through the `#once` sidecar as every rule does. Nano reads the old `device_name` for the Dolphin rename before anything else; §6.3 stops every other reader of it.
- Each step is idempotent and records itself; a step that fails is retried at the next start, never forced over a user's later choice. T-N27 and T-G6 hold the gammapad steps (a first boot with a stored `merge=0` and no new key plans Merge Off from the very first plan); T-N8 and T-N17 the Nano ones.

---

## 19. Linux parity

**Today on Linux (linux-next):** `thimsy-padd` merges the built-in sources into "Thimsy Gamepad" and passes every other external pad through its own **mirror** device with the pad's own codes and identity (`padd/main.cpp:4-11`, `padd/core/Mirror.h:4-30`); ABXY Swap applies to every mirror (`Mirror.h:13-15`, OA-69 Q14); numbers follow `PlayerPlan` with swap on reassignment (`padd/core/Router.h:16-35`); padd publishes `sys.thimsy.padd.player.<N>` for players 1-8 and the launch pins RetroArch's ports from them per launch (`padd/core/Players.h:11-13`, `padd_protocol.h:60-62`).

**Changes on Linux, for the same behaviour:**
- **The same planner:** `NanoPadMerge.h`'s extended `PlayerPlan` (§5.1), the same `cases.json`.
- **Per-player devices:** players 2..16 become per-player uinput devices "Thimsy Player N" with Thimsy Gamepad's fixed identity and capabilities and positional codes (as gammapad's slots), not per-pad mirrors; shared players merge into one device with `Merger`'s rules. Player 1 stays "Thimsy Gamepad" (decision I13 keeps its identity and mapping files) — the behaviour, not the name, is what parity needs. Phys `thimsy-padd/p<N>/…` stays.
- **Static emulator config:** RetroArch udev reservations by name for players 1-16 (Linux `DEFAULT_MAX_PADS` is 16, `input/input_driver.h:105-106`) replace the per-launch pinning; SDL GUIDs differ by name; Dolphin's evdev backend gives `evdev/0/Thimsy Player N` (no preferred id there: UNVERIFIED). The files differ from Android's; who is player N does not.
- **The built-in controls always player 1 (req 13), on Linux too.** padd's built-in sources merged into "Thimsy Gamepad" are the built-in member of the shared `PlayerPlan`, so they are in player 1 from padd's first plan in both Merge modes, are never remembered or waiting, and an `assign` naming them changes nothing (`sys.thimsy.padd.assign` is refused for them, as gammapad refuses `assign`); the shared screen's "Built-in controls" row is information only on both builds. Linux's own planner already fixes the built-in controls at player 1 (`kBuiltIn = 1`, `linux-next:nano/NanoPadMerge.h:100` at 6355ac24); the extended planner keeps that. Every device the Linux port targets is a handheld with built-in controls too (`linux_handheld_plan.md`), so §5.10's defensive note is the only no-built-in handling there as well.
- **ABXY Swap player 1 only** (replaces OA-69 Q14 for players 2+).
- **Menus:** padd's intercept (the overlay's lease) takes only player 1's devices; players 2..16 are silent in menu context. **Hotkeys:** padd's chord layer (`padd/core/Chords.h`) takes only player 1. **Emulator hotkey binds** on Linux stay as shipped too (req 10, both builds); the same Back/Guide rule and §23 settled: Back/Guide answer apply.
- **External Controllers:** the shared screen with the overlap rule, the Vibrate button (req 11) and the row lights (req 12), on both builds. Nano's `ExternalPads::vibrate(id)` writes a new key, `sys.thimsy.padd.vibrate` = `<seq> <id>` (the `kAssignKey` shape, `padd_protocol.h:79-84`), declared in `libthimsy/include/thimsy/padd_protocol.h` next to `kAssignKey`; padd plays the same 400 ms effect on that one pad through its `Rumble` core, with the same 1 s per-pad limit, and answers on `sys.thimsy.padd.vibrated`. padd's pad list gains a motor flag so Nano can hide the prompt. Identify mode (`sys.thimsy.padd.identify`) and press reports (`sys.thimsy.padd.pressed`, the same `<seq> <id> [<id> …]` value) work as on Android: padd reports a counted press (§10.4: buttons and D-pad directions, never stick movement, never the key-only keys) from **every** pad, player 1's built-in sources and mirrors included, at most once per 250 ms per pad, taken from each pad's own events before padd's router and the overlay's intercept (the exact hook in padd is UNVERIFIED, §24). Player 1's press lights its row and also reaches the menu through the overlay's lease as usual; a press from players 2..16 or a waiting pad only lights its row. The built-in sources merged into "Thimsy Gamepad" report as one pad, the "Built-in controls" row. `sys.thimsy.padd.assign` keeps its format.
- **Limits:** the same `players.txt` idea keyed by Linux emulator ids, read by padd from the session's launch definition.
- **The owner's 19 decisions (§23) on Linux.** They are decisions for both builds (Android/Linux parity), applied wherever Linux has the same thing:
  - **Q6, Q7 (remembered numbers):** in the shared `PlayerPlan` (§5.1, `mRemembered`, `newBoot()`), so they hold on Linux with no padd-specific rule: a hand-set number lasts until the handheld restarts, an automatic one comes back if free. padd keeps its remembered numbers across its own restart the way gammapad does, keyed by the boot id (padd's state file; its exact place is decided in phase 10).
  - **Q8 (a 17th controller waits):** in `PlayerPlan`; padd grabs it and sends nothing from it, as gammapad does.
  - **Q16, Q17 (player 1 only in single-player emulators and Vita3K):** the Linux limits table gives the same apps limit 1 (Linux emulator ids, above).
  - **Q12 (RetroArch multitap table):** the same per-game table and the same `onceFile` remap and options files, written into the Linux RetroArch config tree.
  - **Q5 (Dolphin, no patch):** Dolphin on Linux is "Later" (`linux-next:docs/linux/FEATURE-GAPS.md` row Q-21); when Linux ships it, the same config-only limit applies there (idle remotes 2-4 stay connected).
  - **Q19 (nobody's input while the Quick Menu is over a game):** padd's intercept already takes the pad from the game while the overlay holds its lease, and players 2..16 are silent in menu context, so the game gets nobody's input, as on Android.
  - **Q1, Q2, Q18 (Controller Enable):** on Linux Controller Enable is store-only (`linux-next:docs/linux/FEATURE-GAPS.md` row C-3): padd always runs, so there are always players. These three have no Linux counterpart and need none; the Android default (on, Q1) brings a new Android install to the state Linux is always in.
  - **Q3, Q4 (fixed identity, EventHub patch):** Android only. Linux gets fixed names from padd's own devices ("Thimsy Player N", above) and needs no EventHub change.
  - **Q9, Q10, Q11, Q13, Q14, Q15 (Joey64, M64Plus FZ, ARMSX2, YabaSanshiro 2, Flycast, ES-DE):** these are about Android apps. Joey64, ARMSX2 and YabaSanshiro 2 have no Linux build; Linux's stand-ins (Flycast 2.7's SDL2 standalone, Mupen64Plus 2.6.0 standing for M64Plus FZ, `linux-next:docs/linux/FEATURE-GAPS.md` row Q-14) bind players by name through their own config, and phase 10 records for each whether the decided behaviour (Flycast's always-plugged ports, N64 players plugged at launch) matches, in a PARITY row, or differs, in a FEATURE-GAPS row.
- **The review round's fixes on Linux** (§25): the shared screen brings the Left/Right settle rule, the built-in row rule, the Waiting-row rule, the composed row descriptions, the touch Vibrate pill and the frame-tick rule to Linux unchanged. A Nano runner session is a game, not menu context, on Linux too (padd's intercept is the overlay's lease, so a runner with no overlay up already passes every player; phase 10 checks it). Companion nodes: padd applies the same rule (left alone while their pad is player 1, grabbed and silenced otherwise). The review's empty-slot-1 rule is gone on both builds (req 13, §5.10): slot 1 always holds the built-in controls, and the shared `PlayerPlan` carries only §5.10's defensive note. Android's `Generic.kcm` BACK fallback has no Linux counterpart (no fallback keys there); Linux needs no change for it. The slots-file `uniq` field and SELinux are Android only.
- **Record:** a new OA entry in `docs/linux/DECISIONS.md` ("owner56-1: per-player devices, overlap, 16 players, the built-in controls always player 1, ABXY Swap and menus and Thimsy's hotkeys player 1's; emulator hotkey binds unchanged; hand-set numbers kept until restart and returning controllers get their old number if free; a 17th waits; single-player emulators player 1 only; replaces OA-77's swap and OA-69 Q14"), PARITY rows, and FEATURE-GAPS rows for any Linux emulator that cannot bind by name.

---

## 20. Unit tests (owner rule: one per concrete case)

### 20.1 Shared planner (`nano/test/unit/NanoPadMerge_test.cpp` + `nano/test/fixtures/players/cases.json`, run by Nano's host tests on both builds and by gammapad's and padd's suites)

- **T-M1** Merge On arrivals: A → 1 (merged), B → 2, C → 3.
- **T-M2** Merge Off arrivals: A → 2, B → 3; slot 1 = {built-in}.
- **T-M3** Lowest free after a departure: B (2) leaves, C stays 3, D → 2.
- **T-M4** The merged pad leaves: slot 1 keeps the built-in; the next arrival joins slot 1.
- **T-M5** Defensive: no built-in pad found (§5.10): the first external → 1 in both Merge modes; the second → 2 in both modes (`isFree(1)` is false while slot 1 has a member); Merge toggled either way → nobody moves into or out of slot 1; slot 1's controller leaves → nobody moves, the next arrival takes 1.
- **T-M6** Overlap: C assigned to 2 where D is → both in 2, C manual, 3 free, no swap.
- **T-M7** Assign Player 1 under Merge On → slot 1 = {built-in, A, C}.
- **T-M8** Assign Player 1 under Merge Off → slot 1 = {built-in, A}, A manual, A's old number freed, nobody else moves.
- **T-M9** Automatic drops the manual mark and gives the lowest free number (same number kept when it is the lowest).
- **T-M10** Merge On → Off: the merged pad → lowest free from 2; a manual P1 pad stays in 1; nobody else moves.
- **T-M11** Merge Off → On: the last merged pad if connected, else the earliest automatic pad, joins 1; its number freed.
- **T-M12** 17th arrival waits; a departure from 5 → the earliest waiting takes 5; an 18th waits behind it.
- **T-M13** A waiting pad assigned by hand shares that number.
- **T-M14** Reconnect of an automatic controller (Q7): B (2) leaves and returns with 2 free → 2; B was 3, 2 came free meanwhile and 3 stayed free → B returns to 3, not 2 (its old number wins over the lowest free); B leaves, D takes 2, B returns → lowest free; under Merge Off a remembered automatic 1 (B left as the merged pad, then Merge was turned Off) → lowest free from 2; the remembered entry is consumed (B leaves again from its new number → that number is remembered).
- **T-M15** Boot order: shuffled readdir → the same plan (sorted by bus, phys, uniq).
- **T-M16** Hand-set number lifetime (Q6): C set to 3 by hand leaves and returns → 3, still manual; with D on 3 meanwhile → C shares 3 with D, D unmoved; C set to 1 by hand under Merge Off returns → shares slot 1 with the built-in pad; after `newBoot()` → C is a new controller (lowest free, automatic); after Automatic in the picker, then leave and return → the automatic rule (T-M14).
- **T-M17** Every OA-77 swap case in `cases.json` rewritten as an overlap case; numbers 9-16 accepted, 17 refused.
- **T-M18** Sleep and wake (S15): A (merged), B (2, auto), C (3, manual) all leave; they return C, B, A → C 3, B 2, A joins 1; they return A, C, B → the same plan; a fourth pad E arriving between them → the lowest number not taken at that moment, and a remembered automatic number E took is not given back (its owner takes the lowest free).
- **T-M22** The built-in controls always player 1 (req 13): under Merge On and Merge Off, `arrive(builtIn)` → slot 1, also when it arrives last (after 16 externals: it still joins slot 1, nobody waits because of it) and after a `leave` in the same boot (no remembered entry is made or used for it); `assign(builtIn, 3)` and `assign(builtIn, 0)` → no change; `setMerge` both ways with the merged pad, hand-set player 1 pads and no external at all → the built-in member stays in 1; every external moved off player 1 → slot 1 = {built-in}; `newBoot()` → built-in in 1 from the first plan; `playerOf(builtIn)` is 1 after every step of T-M1..T-M19.
- **T-M19** Remembered memory bounds: the merged pad's remembered 1 under Merge On with another external merged meanwhile → lowest free from 2; a waiting pad's departure remembers nothing (player 0); more than 64 departed keys → the oldest forgotten first; a USB pad with an empty uniq on another port → a new key, lowest free.

### 20.2 gammapad host tests (`gammapad/test/PadSlots_test.cpp` unless noted)

- **T-G1** Lifecycle: only slot 1 at start; slot N created at its first member; idle during a session after its last member leaves; removed at session end; removed at once outside a session. **Across sessions:** game A in a session with slot 2 idle, A suspended, a `session` for game B (another package) → slot 2 removed before B's limit and standby apply (B sees only the connected controllers); a `session` for A again (resume) while A's session is current → slot 2 kept.
- **T-G2** Standby: a `session` for `com.joeysretro.joey64` → slots 1-4 exist before `slots_gen` moves; removed at the next session for another package (with any idle slot, T-G1); a pad joining goes to the lowest free slot; standby slots are not players (`playersFrom`).
- **T-G3** Merger OR (`InputTransformer_test.cpp`): A held on the built-in pad, A pressed and released on the external → A stays held.
- **T-G4** Shared player: two externals on slot 3 → OR of buttons, last-mover axes, source tag per member.
- **T-G5** ABXY per slot: the four cases of §7.3's worked example; a member moving into slot 1 with a face button held → released first, its next press swapped.
- **T-G6** Calibration built-in only (output-code keys); a 0x02fd user's RX/RY keys moved once.
- **T-G7** Player-1-only keys, the **whole** set, iterated from one table shared with the gate: every `kFunctionKeys` entry (KEY_F10, BTN_MODE, KEY_DASHBOARD, KEY_HOMEPAGE, and KEY_F9 with `rotateF9IsFunction` true; with it false KEY_F9 passes from slot 2), KEY_BACK, KEY_HOME, KEY_MENU, KEY_POWER, KEY_VOLUMEUP, KEY_VOLUMEDOWN, KEY_MUTE, KEY_RECORD and a keyboard-routed remap target: each from slot 2 and slot 16 → nothing; each from slot 1 → sent. A View-as-KEY_BACK pad: on slot 2 → BTN_SELECT; on slot 1 → KEY_BACK, as today; the same pad moved from slot 2 to slot 1 with View held → a BTN_SELECT release on slot 2 first, then its next press is KEY_BACK on slot 1; and back from 1 to 2 the other way.
- **T-G8** App limits: `players.txt` parsing (comments, options, bad lines); RetroArch in front → slot 9 silent, 8 sends; each variant row behaves as its main package (`com.retroarch` and `com.retroarch.ra32` 8, `org.dolphinemu.mmjr` 4, `org.ppsspp.ppssppgold` 1, `org.es_de.frontend.galaxy` a menu); PPSSPP, Azahar, WatermelonDS, SeedlessDS, ScummVM, Shattered Pixel Dungeon and Vita3K → slot 2 silent (limit 1, Q16, Q17); Joey64 → `standby=4` parsed; ARMSX2 → 8; an unknown package → all 16; `runner:libretro` → 8.
- **T-G9** Menu context: home → slot 2 silent; overlay over a game (`show_overlay` 1) → silent; touch-only Dual Screen menu → sends; ES-DE in front → silent; `drop_input` 1 → silent. **Runner sessions:** Nano in front, no app, `session` = `runner:libretro` → slot 2 sends, slot 9 silent (limit 8); the same with `show_overlay` 1 (Quick Menu over the runner) → slot 2 silent; `session` = `runner:drastic` → slot 2 silent (limit 1); `drastic_nano.session` 1 → treated as a runner; the runner's end (`<seq>;`) → Nano home is menu context again. **Menu packages:** one case per added row (`com.android.tv.settings`, `org.lineageos.setupwizard`, `com.android.permissioncontroller`, `com.google.android.permissioncontroller`, `com.android.documentsui`, `com.android.packageinstaller`, `org.es_de.frontend.galaxy`) → slot 2 silent.
- **T-G10** Gate edges: slot 2 holding A when gated → a release is written; A still held when ungated → ignored until released.
- **T-G11** Identify mode and presses (req 12), one rule for every member: identify on. (a) A on member 9 (slot 2) → `pressed <seq> 9` written, and slot 2's output gets the press as it would without identify mode (menu context then silences it, T-G9), **no** rumble on any device (a fake FF sink records none). (b) A on the merged pad (member 7, slot 1) → `pressed <seq> 7` written **and** slot 1's uinput device gets BTN_A exactly as with identify off (the event is not changed, delayed or dropped). (c) A D-pad press on the built-in pad (member 1) → `pressed <seq> 1` **and** slot 1 gets the D-pad press. (d) Again on member 9 within 250 ms → no second write; at +250 ms → written. (e) Member 9 then member 7 within 10 ms → the second write is `pressed <seq+1> 7 9` (the recent list). (f) A waiting pad's button → `pressed`, and nothing reaches any slot. (g) What counts, the same for slot 1, slot 2 and a waiting pad: face, shoulder, Start, Select, stick click, Guide (`BTN_MODE`, which slot 2 still never sends on, T-G7), a `BTN_DPAD_*` press, a hat going centre → left and left → up-left → counted; an analog trigger counted when crossing the press threshold, once; a hat back to centre, a release (value 0), autorepeat (value 2), stick movement (full sweeps and noise around centre), the built-in function key, volume and power → not counted. (h) A View-as-KEY_BACK pad on slot 2 → counted as Select; the same pad on slot 1 (which still sends KEY_BACK) → counted as Select too. (i) ABXY Swap on, or a user remap on member 7 → the same counted set (classified before the swap and remaps). (j) Identify off → nothing written for any member; `show_overlay` 0 with Nano not in front → identify treated as off. (k) gammapad restarted with `identify` already `<seq> on` and Nano in front (or `show_overlay` 1) → identify mode on at once, presses reported and `vibrate` accepted without a new `identify`; the same with Nano not in front and `show_overlay` 0 → off.
- **T-G22** Vibrate, player 1's request: identify on, `vibrate <seq> 9` (member 9 has `FF_RUMBLE`) → one `EVIOCSFF` (FF_RUMBLE, 0xB333/0xB333, 400 ms) and one `EV_FF` play on member 9's motor node only; no write to members 7, 12, 13, to any slot's uinput device or to the PWM bridge; `vibrated <seq> ok`; the effect kept under `kVibrateEffectKey` (-2) and erased (`EVIOCRMFF`) 100 ms after it ends; a game effect with virtual id 0 on the same node untouched.
- **T-G23** Vibrate rate limit: a second `vibrate` for member 9 at +400 ms → `busy`, no upload; at +1000 ms → played; a request for member 12 at +100 ms → played (the limit is per member); a repeated seq → ignored, no second answer.
- **T-G24** Vibrate refused: member 13 without `FF_RUMBLE` → `nomotor`, no ioctl; an unknown or departed member id → `gone`; identify off → ignored, no answer; a value already present when gammapad starts → ignored; an `EVIOCSFF` failing with `ENOSPC` (a fake device with a full table) → `fail`, logged.
- **T-G25** Vibrate on a waiting pad (player 0) → played; on a member with two nodes, one with `FF_RUMBLE` → played on that node only.
- **T-G26** Only player 1 can trigger it (gammapad side): no input from any member, any slot, ever writes `vibrate` or starts the Vibrate effect (a fuzz of 1,000 random presses on slots 1..16 with identify on → zero Vibrate uploads).
- **T-G27** FF on a move (§7.7): member 9 in slot 2 has slot 2's effect id 0 uploaded (physical id 3); member 9 moves to slot 3 → effect 3 stopped and erased, the map cleared; slot 3 uploads its own effect id 0 with other magnitudes and plays it → a fresh `EVIOCSFF` with slot 3's magnitudes, not a play of physical id 3. A Vibrate buzz (`kVibrateEffectKey`) playing during the move → kept, erased by its own timer.
- **T-G28** Companion nodes (§5.9): a member in slot 2 with a Consumer Control node (same uniq) → that node `EVIOCGRAB`bed, its KEY_RECORD, KEY_BACK and KEY_HOMEPAGE read and dropped; the member set to Player 1 → the grab released (Android gets its keys again); a grab requested while a key on the node is down → applied at that key's release; a DualSense touchpad node of a slot 3 member → grabbed; a USB pad with an empty uniq → companions found by USB path prefix and vid:pid; a node with another uniq → untouched.
- **T-G12** Benchmark: events/s against build 56's transformer, 1 and 4 pads (no regression).
- **T-G13** Slots file: format; the `pad` line's separate `<uniq>` token: a Bluetooth uniq with colons plus a name with colons and spaces (`aa:bb:cc:dd:ee:ff` + `Pad: Pro 2`) round-trips; an empty uniq → `-`; a USB serial with a space and a `%` → percent-encoded and decoded back; a name that is only spaces; the `session <seq>` line; the built-in pad's `pad` line always player 1 and never a `seen` line for it (a file edited to give it 3 → re-read puts it in slot 1); `idle`, `standby`, `waiting`, the `boot` line, `seen` lines (keys with colons and spaces read to the end of the line); a restart re-reads it with the same boot id (present controllers keep numbers and manual marks; `seen` entries restored, so a controller that left before the restart still gets its number back, T-M14/T-M16) and ignores it with another (`newBoot()`: no `seen` entry survives).
- **T-G14** Fixed capability set: identical for 0, 1 and 3 grabbed pads of different families; unchanged by any remap target.
- **T-G15** Rumble: slot 1 Auto rule (`RumbleRoute_test.cpp`); slot 2 without a motor → none; slot 3 shared → both members.
- **T-G16** TriggerGate per slot (`TriggerGate_test.cpp`): a slot 2 trigger is never held back; only slot 1's chord arms.
- **T-G17** Combos, press actions and mode toggles fire only from slot 1; BrowserMode takes slot 1's input only.
- **T-G18** Grouping and built-in detection: same controller key → one member; gpio-keys companion → built-in; TrimUI-style 045e:02fd `simplepad` built-in by profile (by vid:pid, name and phys), while a real Xbox pad with 045e:02fd on Bluetooth → external; a Pocket-Micro-style internal "Microsoft X-Box 360 pad" on its profile's internal USB path → built-in, the same pad identity on another USB port → external; a USB built-in pad (E6 Max style) → built-in by path; a pad named in `persist.gammaos.gamepad.devices` → normal routing; a pad failing the grab test → in no slot; a profile whose built-in pad is absent → one logged error and §5.10's defensive planning (T-M5).
- **T-G19** Commands: `assign` with a new seq applied once; a repeated seq ignored; an unknown member ignored; `0` = Automatic; `assign` naming the built-in member (any player, and `0`) → ignored and logged, the built-in controls stay in slot 1 (req 13).
- **T-G20** Merge toggled in a game → applied at once.
- **T-G21** Session edges: `session` property and an `fg_pkg` change both start a session; home with nothing suspended ends it; the property-wait thread wakes the loop without the 1 s tick. **Acknowledgement:** a `session` for PPSSPP (no slot changes) → the slots file carries `session <that seq>` and `slots_gen` moves within a few ms; a repeated seq → no second write. **Watched set:** `show_overlay` 1 → 0 ungates slots 2..16 without the 1 s tick (and 0 → 1 gates them, releasing held buttons); `drop_input`, `rescue_active`, `touch_only`, `app_launched` and `drastic_nano.session` likewise; a property created after the thread started (`vibrate` set for the first time) is found by name on the next wake; gammapad's own `pressed` writes are not in the set (no self-wake loop). (A fake property area stands in for bionic's.)

### 20.3 EventHub (a pure helper `thimsySlotFromPhys` + an `inputflinger/tests`-style test)

- **T-E1** `gammapad-virtual:p3` + 045e:0b13 → slot 3; `:p16` → 16; wrong vid:pid, `gammapad-virtual`, `:p0`, `:p17` → none.
- **T-E2** The descriptors for slots 1-16 equal §6.2.
- **T-E3** Numbers: slots get N; with `enable=1` other pads get 17+ (the raw built-in pad at boot included); with `enable=0`, `false` or unset → stock; releasing a raw pad never clears a slot bit; Hide Source Off raw pads keep 17+; the 32-bit mask full → 0. **Runtime switch-on (the known limit, §6.4):** a raw pad opened with `enable=0` keeps number 1; `enable` set to 1, slot 1 opened → slot 1 also gets 1 (both reported, the limit documented); the raw pad closed (Hide Source On unlinks it) → its number freed, slot bits untouched.
- **T-E4** Destroy then create the same slot: no nonce; a stale device closed first and logged; both masks consistent.

### 20.4 Nano (`nano/test/unit/`), nano-rescue, drastic-nano

- **T-N1** `isGammapadPad` prefix; `slotOf(fd)` from `:pN`.
- **T-N2** `padModelFor`/`padOf` from a slots file: a slot 2 Xbox member → the Xbox model; slot 1 with two members + tag.
- **T-N3** `playersFrom` = slots with a member (Merge On with 0, 1, 2 externals; standby present).
- **T-N4** Runner ports (`NanoRunnerPorts_test.cpp`): slots 1..8 → ports 0..7; slot 9 → none; a non-slot fd → no game input, Back handled; no slots → every fd to port 0. The runner loop's Back press and 3 s hold: from slot 1 → handled; from a raw pad fd (−1) while slots exist → ignored. Nano writes `session` `<seq>;runner:libretro` before the first frame and `<seq>;` at the runner's end.
- **T-N5** `onceIfDefault`: missing → written and recorded; default → written; user value → kept and recorded; second run → nothing.
- **T-N6** RetroArch rules on fixture cfgs (fresh; after an exit save; with a user reservation): players 1-8 reserved; `input_max_users` 5 → 8, a user 2 kept. **Hotkeys untouched (req 10):** for each fixture (menu combo 2, 7 with the `ra_combo_moved` marker, a user's 4; `all_users_control_menu` false and a user's true; the Select hotkey binds), every hotkey and menu key is byte-identical before and after the player rules run. Nano's existing 2 ↔ 7 test keeps passing unchanged.
- **T-N7** Dolphin (`NanoDolphinWii_test.cpp`): GCPadNew.ini fresh; `[GCPad2]` user binds kept; SIDevice1 = 12 kept; Wiimote2 Source = 2 kept; P2-4 without IMU lines.
- **T-N8** Dolphin migration on the owner fixture: Device renamed, binds kept, runs once. A `Hotkeys.ini` fixture (Thimsy's three `Android/0/Virtual` binds plus a `Device` line on the old name) is byte-identical after the migration and after the player rules (req 10).
- **T-N9** Wii game files: WiimoteProfile1..4; Classic → SIDevice0..3 = 0; profiles before keys; a user Profile1-only file completed; a fixture showing Profile1-only empties `[Wiimote2]`.
- **T-N10** Trigger pins for `Android/N/Thimsy Player N`, N = 1..4.
- **T-N11** Flycast `emu.cfg` (`maple_<D1..D4>` = 0..3, `maple_<D5..D16> = -1`, `device2-4`) and **no** file created under `mappings/` (only `Android_Virtual.cfg`, from the existing rule); ARMSX2 8 pins; M64Plus `playerMap` + `controllerProfile2..4` = `Thimsy`, a user's profile choice kept, and `files/Profiles/controller.cfg` byte-identical (no new section, `[Thimsy]` unchanged); Yaba prefs: fresh, user-set, second run.
- **T-N12** hakuX `json_slots` (auto filled, device/off kept); Joey64 hook (P1-P4 + `ask Never`), `json_players` (replaces `builtin`/`none`, keeps a user's P3); Joey64's `hotkeys.json` byte-identical after the hook and the rule (req 10).
- **T-N13** `connectedGamepads` = slots with a member.
- **T-N14** RetroArch autoconfig scoring (RetroArch 1.22.2's `input_autoconfigure_get_config_file_affinity`, `task_autodetect.c:114-207`, run on fixtures): "Thimsy Player 1..8" with 045e:0b13 score 50..57 against the stock Xbox file's 30, so they win; without the `_altN` VID/PID players 2..8 score 30 (the main entry's VID/PID), a tie with the stock file; `Thimsy Player.cfg` has no key past `_alt7` (and the test shows an `_alt10` key is never read). **Same menu and hotkey binds as today (req 10):** the set of `input_*` menu and hotkey keys in `Thimsy Player.cfg` (`input_menu_toggle_btn`, `input_enable_hotkey_btn` and every other hotkey key, with their values) equals the stock `Xbox Wireless Controller 2020.cfg`'s exactly, nothing added or removed; only the button binds differ (the Select fix). With upstream's stock file as the fixture, that set is empty on both sides. Player 1's pinned `input_player1_select_btn = "109"` in the shipped `retroarch.cfg` fixture is untouched by every rule.
- **T-N15** Benchmark: runner loop with 1 and 4 slots against build 56; one slot adds no syscalls.
- **T-N16** Control Center key device default and migration; SetupWizard and Settings skips by prefix.
- **T-N17** Dolphin migration scope: one fixture per file type; a stored non-default `device_name`; `[GCPad2]` default detection (missing, empty, `LoadDefaults` fixture → written; user binds → kept, Device migrated).
- **T-N18** Runner device types: a game remap's `input_libretro_device_p2` → `retro_set_controller_port_device(1, …)` before `retro_load_game` (fake core).
- **T-N19** Multitap table (Q12): a SNES game with `users` 4 → its game remap with only the `input_libretro_device_pN` keys written once and recorded; a PlayStation game with `users` 4 → the remap plus the core option in a game options file; a game with a user remap or options file already there → untouched, nothing merged into it; a 2-player game → nothing; a second run → nothing; the generator turns a libretro-database fixture's `users` field into the expected rows.
- **T-N20** `pollInput`: (a) drops events from a slot ≥ 2 fd and keeps slot 1, touch and power fds; (b) a raw gamepad fd (EV_ABS + BTN_GAMEPAD, and one with BTN_JOYSTICK only) is −1 and dropped while a slot fd is open; (c) the same raw fd with no slot fd open (Controller Enable off, Q18) → kept; (d) the Trigger Keys and the companion keyboard → 0, kept; (e) a keyboard and gpio-keys → 0, kept.
- **T-N21** `anbernicPhysicallyDown` ignores slot ≥ 2 fds.
- **T-N22** `NanoAbxy` `gameSwap` true only for slot 1 fds.
- **T-N23** External Controllers rows: order (Merge, built-in, by number, shared together, waiting last), same-name suffixes, the shared description, the built-in row always "Player 1" in both Merge modes with its description, "Waiting", "No external controllers connected", "Needs Controller Enable".
- **T-N24** Picker and Left/Right: Automatic then 1..16 in both Merge modes; values "This controller", a name, "N controllers"; the picker on a waiting controller opens on Automatic. Left/Right on the list: Right ×5 from 2 → the shown value 7, no `assign` until 700 ms after the last press, then exactly one `assign … 7`; the cursor leaving the row at once sends it at once; the screen closing sends it; stepping back to the current number sends nothing; 16 → Right → shows 1 (no `assign` for 1 on the way past); a Waiting row: Right shows 1, Left shows 16; the built-in row: Left/Right and A do nothing, no picker opens and no `assign` is ever written for the built-in member (req 13), in both Merge modes.
- **T-N25** Row lights (req 12): a `pressed` change naming member 9 (slot 2) → its row lit for 1 s, the cursor (`sel`) unchanged, no level pushed or popped, no `assign` or `vibrate` written. A slot 1 member's press is reported **and** navigates: with the cursor on row 2, Down on the merged pad's fd (slot 1) plus a `pressed` change naming member 7 → the cursor on row 3 **and** member 7's row lit (its row, not the cursor row); a `pressed` naming member 1 (the built-in pad) → the "Built-in controls" row lit, the Merge row and the note never lit. A slot 2 press is reported only: the same Down on a slot 2 fd → dropped by the per-fd filter (T-N20), the cursor unchanged, only the `pressed` change lights member 9's row. A `pressed` value naming 7 and 9 → both rows lit; a second change naming 9 at +600 ms → 9's light runs to +1600 ms; two changes for different members within 1 s → both rows lit; an id not in the list → nothing. Y on member 12's row from the slot 1 fd with `pressed` naming 7, then `vibrated ok` → rows 7 and 12 both lit, the cursor on 12 (two lights, as designed). In `EXT_PAD_PICK` for member 12: `pressed` naming 12 → the number row whose value is "This controller" lit; naming 9 → the row of 9's number lit; naming a waiting pad → nothing lit. The light is drawn on the cursor row too (its dot), and every row keeps the empty dot column when unlit (render test per theme: XMB, DSi, Minima).
- **T-N26** Android `ExternalPads`: list from a slots file, `canVibrate` from the `rumble` field; `assign` writes `<seq> <id> <player>`; `vibrate` writes `<seq> <id>` to `sys.gammaos.gamepad.vibrate`.
- **T-N27** Merge key, everywhere: Android `merge=0` → `merge_external=0` once, by gammapad before its first plan (a first boot with `merge=0` stored and no new key → Merge Off in the very first plan); unset → nothing; with `merge_external` unset every reader (gammapad, Nano's Gamepad Settings row, the Settings tree, `NanoButtonMap` `gamepadStateFrom`, the Toolbox, LineageParts, TvSettings) reads the old key; once it is set, each reads and **writes** `merge_external` (a toggle in each surface → the new key changes, the old one does not).
- **T-N28** Every new string has a catalog entry (`trDyn`).
- **T-N29** Vibrate from player 1 (Y = `BTN_WEST` on a slot 1 fd, `EXT_PADS`, cursor on member 9's row, `rumble`) → `vibrate <seq> 9` written once, seq = last + 1; Y autorepeat (value 2) → nothing more; in `EXT_PAD_PICK` for member 9 with the cursor on any number → `vibrate <seq> 9`; on the Merge row, the built-in row and the note → nothing written.
- **T-N30** Player 2 cannot: the same Y from a slot 2 fd (or slot 16's) → dropped by the per-fd filter (§8.2): no `vibrate`, no cursor move; a tap on the DSi or Minima Y prompt's touch zone, or on the XMB pill on these screens, → `vibrate` (touch is player 1's). (A waiting pad sends Nano nothing at all: gammapad holds it, §5.7.)
- **T-N31** No motor: member 13 (`norumble`) → `menuYAction()` null on its row (no prompt in the XMB, DSi and Minima themes), its description starts "No vibration motor."; Y on it → no `vibrate` written, the "No vibration motor" banner (`photoShowBanner`) shown.
- **T-N32** Answers: `vibrated ok` → the row lit; `busy` → nothing shown; `nomotor` → the banner; `gone` → "This controller is no longer connected." and the list re-read; `fail` → "This controller didn't vibrate."; an answer with another seq → ignored.
- **T-N33** `menuYAction()` per case: `EXT_PADS` controller row with motor → "Vibrate"; `EXT_PAD_PICK` with a motor → "Vibrate"; every existing case (`GS_LIST`, `GS_FOLDER`, the folder lists) unchanged.
- **T-N34** Controller Enable default (Q1, Q2): a fresh settings store → Nano's Gamepad Settings row, the Settings tree row, the Toolbox, LineageParts and TvSettings read "1"; a stored "0" → still "0" after `slots56` and after every provisioning run (no one-time switch-on); a stored "false" (the Toolbox's old form) → still "false", shown as Off everywhere, gammapad not started; a toggle in the Toolbox writes "1"/"0", never "true"/"false"; the product property file sets `persist.gammaos.gamepad.enable=1`.
- **T-N35** Controller Enable off (Q18): no slot fds → `pollInput` takes navigation from every raw pad fd (`mFdPlayer` 0 for all); `anbernicPhysicallyDown` reads every fd; External Controllers shows only the "Needs Controller Enable" note; nano-rescue and drastic-nano take menu input from every node.
- **T-N36** Identity rows gone (Q3): Nano's Gamepad Settings and Settings tree have no "Virtual Device Name" row; `NanoPadAxes` has no 0x02fd case; a stored `device_name` is read only by `slots56` (Dolphin rename, Control Center), never by a menu.
- **T-N37** External Controllers lists connected controllers only: a slots file with `seen` lines → no rows for them. **Composed descriptions (§10.3):** an automatic row with a motor → start + automatic + end; a `manual` row → start + hand-set + end, and **not** the "gets its old player back if it is free" sentence; a waiting row → start + waiting + end; a shared manual row → … + the shared sentence; the no-motor variants likewise.
- **T-N38** Dual Screen touch-only (§10.6): with `touch_only` 1, a tap on a controller row moves the cursor and opens the picker; a tap on the XMB pill → `vibrate <seq> <id>`; in the DSi and Minima themes the Y zones likewise; pad input from slot 1 does not move the cursor (it is the game's); `identify` on and `pressed` changes light rows while the game runs.
- **T-N39** Frame ticks (§10.5): `EXT_PADS` on top, nothing lit, no answer awaited → `frameTicksPending` false and the idle wait capped at 100 ms; a `pressed` change → true until the light's fade ends (≈1 s); a `vibrate` sent → true until its answer or 1 s; `EXT_DISPLAY` unchanged (true).
- **T-R1** nano-rescue opens slot ≥ 2 nodes but takes no menu input from them, nor from a raw pad node while a slot node exists; with no slot node it takes it.
- **T-D1** drastic-nano's menu and chords ignore slot ≥ 2 nodes and, while a slot exists, raw pad nodes.

### 20.5 PhoneWindowManager and system_server

- **T-P1** `nanoPadDeviceFor`: a chord key from "Thimsy Trigger Keys" → the device named "Thimsy Player 1" (found by name and controller number, with "Thimsy Player 2" registered first so order cannot decide).
- **T-P2** `nanoOtherPadButtonHeld`/`nanoKeyPhysicallyHeld` ignore other slots; P1's own trigger (on the Trigger Keys device) still blocks P1's combo.
- **T-P3** `nanoPlayerOneKey`, each step of §11's order: gammapad not running → true for every device, a raw pad included; "Thimsy Player 1" → true, "Thimsy Player 2" and "…16" → false; "Thimsy Trigger Keys" (keyboard-only) → true, and still true if the SOURCE check were run first (the test fails if the order is swapped); the companion keyboard → true; a raw ungrabbed pad (SOURCE_GAMEPAD, and one with SOURCE_JOYSTICK only) → false; gpio-keys, a Bluetooth keyboard, a slot 1 member's Consumer Control node → true.
- **T-P4** Back hold: a slot 2 Back neither starts nor cancels slot 1's 3 s hold.
- **T-P5** Chords: a slot 2 key during P1's Anbernic hold neither completes nor cancels it; the hold to quit survives it.
- **T-P6** Fallback keys (`dispatchUnhandledKey`): slot 2's BUTTON_B left unhandled → no fallback event, no BACK reaches the app; slot 2's BUTTON_SELECT → the same; slot 2's BUTTON_A → DPAD_CENTER fallback as today; slot 1's BUTTON_B → BACK fallback as today; a raw ungrabbed pad's BUTTON_B → no BACK; gammapad not running → every device's fallback as today.
- **T-H1** `ThimsyHotkeyController` with `"inject_device": "player1"` injects with slot 1's device id; without it, `VIRTUAL_KEYBOARD` (every profile but `mupen64plus-fz.json`, unchanged); with the option but no "Thimsy Player 1" device (Controller Enable off) → `VIRTUAL_KEYBOARD`.

### 20.6 Emulator patches

- **Dolphin: no patch** (owner, 2026-12-20; Q5 superseded). Config behaviour is covered by Nano's host tests (profiles P2-P4, the GameSettings invariant and its completion of a user's file, Classic SIDevice0-3, the slots56 Device-line migration) and the device pass.
- **YabaSanshiro 2 patch 0012:** host-verified 2026-12-20 as far as possible without a build (applies in series order on the pinned source; helper compiles against android.jar). Still owed: a full build and a device test - P2's descriptor added mid-game drives P2; removed, P2 releases; a third gamepad drives nobody, menu included; a keyboard-source key from `VIRTUAL_KEYBOARD` (id -1), F2 to F8, still reaches Yaba's hotkey path unchanged.

### 20.7 Linux (`linux-next:linux/src/thimsy-padd/tests`)

- **T-L1** Per-player devices "Thimsy Player N" with the fixed identity; a shared player merges into one device.
- **T-L2** ABXY Swap only on player 1's devices.
- **T-L3** Intercept and the chord layer take only player 1.
- **T-L6** The built-in sources ("Thimsy Gamepad") are player 1 in both Merge modes from padd's first plan; `sys.thimsy.padd.assign` naming them → ignored (req 13).
- **T-L4** The replay goldens regenerated for the new devices.
- **T-L5** Vibrate on Linux: `sys.thimsy.padd.vibrate <seq> <id>` → the effect on that pad only through the `Rumble` core, the 1 s limit, the answers as T-G22..T-G24; presses from players 2+ never start it. Press reports on Linux (req 12): with `sys.thimsy.padd.identify` on, a counted press on a player 1 source (built-in or a mirror set to player 1) → `sys.thimsy.padd.pressed` written **and** the press reaches the overlay's lease; on a player 2 pad → written, nothing else; the counted set and the 250 ms limit as T-G11.

### 20.8 Device tests (hardware, not unit)

- P3 pressed first, then P1, then P2: RetroArch Port Controls show players 1-3 on "Thimsy Player 1-3".
- Five pads in a 5-player SNES game with the multitap remap: players 1-5; a 6th does nothing in the game and cannot open the Quick Menu.
- RetroArch: P2 Select works (the arcade coin); P1's Select and its Select + R1 fast-forward work exactly as today (the `input_player1_select_btn` pin); P2's Guide and Back do nothing; RetroArch's menu combo as shipped (L3 + R3, or hold Start with Thimsy's combo on L3 + R3) opens RetroArch's menu from P1 **and** from P2, as today, and only P1 navigates it; P1's Select hotkeys work, P2's Select + R1 does not fast-forward; the button map shows the combo as today.
- Dolphin GC with 2, 3, 5 pads: 2, 3, 4 ports answer.
- A Bluetooth drop mid-game: the pad back on the same number when free; in RetroArch P2 stays P2.
- Dolphin Wii without a patch: remotes 2-4 stay connected while absent (idle); check games that count remotes, and the Source=None escape.
- `dumpsys input`: slot numbers 1..k, the table descriptors, raw pads at 17+.
- Joey64 with standby: 1 pad → no "isn't connected"; 2 pads → P1, P2; a 5th plays as no one.
- YabaSanshiro 2 with 0012: P2 joins mid-game.
- ARMSX2: 3 pads, Multitap off (slot 3 folds into P1); Multitap on → P1, P2, 1B.
- Flycast: every player 2 button reaches the game; player 2's Select opens Flycast's menu, as today; player 1's F-key hotkeys work.
- M64Plus FZ: player 1's F-key hotkeys work with `playerMap` written (`inject_device`); players 2-4 have the "Thimsy" profile's buttons.
- Joey64: the hotkey button and its chords work from P1 and P2, as today; Thimsy's F-key hotkeys work from P1; P2's Back does not open the pause menu (§23 settled: Back/Guide).
- Dolphin: Thimsy's save, load and speed toggle work from P1 with `Hotkeys.ini` unchanged; P2's Back opens nothing (§23 settled: Back/Guide).
- YabaSanshiro 2 with 0012, hakuX, ARMSX2: Thimsy's F-key hotkeys still arrive from P1 (else `inject_device`, §9.2).
- A 17th pad: waits, with the toast; player 1's Vibrate buzzes it; a press or D-pad direction on it lights its row; can be assigned.
- The built-in controls always player 1 (req 13), on the Cube and on each other device as it is brought up: in both Merge modes, with every external set to other numbers, after Merge toggles, sleep and wake, and Controller Enable off and on, the handheld's own buttons open the Quick Menu and hold Back; External Controllers shows "Built-in controls  Player 1" with no picker; `dumpsys input` shows the built-in pad grabbed and the device's profile names it (§5.10).
- External Controllers (req 11): player 1's Y on each row buzzes exactly that controller (Xbox BT, DualSense, Pro Controller, an 8BitDo, a USB pad), felt and not on the others or the Cube; the Y prompt shows "Vibrate" in the XMB, DSi and Minima themes and in the Quick Menu overlay; a pad with no motor has no prompt and shows the banner; Y twice within 1 s buzzes once; player 2's Y, A, Start and D-pad on its own pad never buzz anything and never move the cursor, only light its row, and its stick lights nothing; player 1's presses on the Cube light "Built-in controls" and on the merged pad light that pad's row while navigating as usual; two motorless pads set to Player 1 are told apart by their own lights (req 12); the lit dot is visible on the cursor row in every theme; the effect is gone from the pad afterwards (a game's rumble on it still works); reassignment and overlap live in a game.
- ES-DE, Settings and Nano at home ignore player 2; Dual Screen touch-only Quick Menu lets every player keep playing.
- Android's BACK fallback: an Android game that ignores B (and Joey64): P2's B and Select never close it or open Joey64's pause menu; P1's B behaves as today.
- Companion nodes: an Xbox Series pad on Bluetooth as P2: its Share does nothing anywhere; as P1, Share works as today. A DualSense as P2: its touchpad moves no pointer in ES-DE or Settings; set to Player 1, it does again. A pad that sends AC Back on a Consumer Control node, if one is at hand.
- Quick Resume with two players: a 2-player RetroArch game started from Nano with Quick Resume on; P2 plays in the runner and after the hand-off; the Quick Menu over the runner silences P2.
- Dual Screen: External Controllers from the touch-only Quick Menu in each theme: tap a row, tap Vibrate, that pad buzzes; rows light while the game keeps running.
- Permission prompts, the file picker and the package installer over a game: P2 cannot navigate them (records `fg_pkg` for each; a screen it misses goes into `players.txt`).
- External Controllers open over a running game: no frame-rate loss in the game while the screen is still (frame times against the menu closed).

---

## 21. Phases

| # | Work | Effort (rough) |
|---|---|---|
| 1 | Shared planner: `NanoPadMerge.h` extended (16, overlap, waiting, Automatic, Player 1 by hand in both modes, remembered numbers until restart: hand-set kept and shared on return (Q6), automatic back if free (Q7), `newBoot()`; the built-in member fixed in slot 1 (req 13); §5.10's defensive note), brought to nano-144, `cases.json` updated (T-M1..T-M19, T-M22; T-M20 and T-M21 were removed with the empty-slot-1 rule) | 2-3 days |
| 2 | EventHub patch: 1-16, uniqueId, release flag, stale close (T-E1..T-E4) | 1-2 days |
| 3 | gammapad: slots, source stage (ABXY slot 1 only), merger, gate (keys, limits, menu context), per-slot FF, identify mode (press reports from every member, slot 1's included (req 12): the counted set with D-pad hats, the 250 ms limit, the recent-id list; no rumble), the Vibrate request (`vibrate`/`vibrated`, the shared `ForceFeedback::playOnce`, `kVibrateEffectKey`, the timerfd erase, the 1 s per-member limit), the `rumble` field in the slots file, Trigger Keys per slot, slots file and commands, property-wait thread, lifecycle and standby, restart re-read with the `seen` lines; review round: companion-node grabs (§5.9), the View rule by slot, the runner-session rule, sessions ending on another package, the `session` acknowledgement, FF effects cleared on a move, the slots file's separate `uniq` token, the global-serial property thread with the full watched set, identify restored after a restart, the SELinux entries of §7.8.1; req 13: built-in detection per device profile (vid:pid, name, and phys or USB path where an external could match, §5.10) and `assign` refused for the built-in member (T-G1..T-G28) | 8-10 days |
| 4 | Player-1 filters for Thimsy's menus and hotkeys: PhoneWindowManager `nanoPlayerOneKey` and held helpers, Nano `mFdPlayer`, nano-rescue, drastic-nano; `ThimsyHotkeyController` `inject_device` (Thimsy's injection, for M64Plus FZ) ; `dispatchUnhandledKey` without BACK/HOME/MENU fallback for players 2+, `nanoPlayerOneKey` by name in §11's order, `nanoPadDeviceFor` by name; the runner loop's player-1 test; the raw-pad class (−1) in every reader (T-P1..T-P6, T-H1, T-N20..T-N22, T-R1, T-D1) | 3-4 days |
| 5 | External Controllers on Android: the shared screen from linux-next with owner56-1's changes; the Vibrate button (screen kinds `EXT_PADS`/`EXT_PAD_PICK`, the `menuYAction` cases and so every theme's Y prompt, the `BTN_WEST` branch, the answer banners); row lights for every controller (req 12), player 1's own and the built-in row included, without cursor moves: the light-dot column and tint in each theme, picker lights; Android `ExternalPads` with `canVibrate` and `vibrate`; strings ; review round: Left/Right settles before sending, the built-in and Waiting row rules, composed row descriptions, the XMB pill as a touch target and Dual Screen touch use (§10.6), the still-screen frame-tick rule (T-N23..T-N33, T-N37..T-N39) | 5-6 days |
| 6 | Nano readers and runners: LibretroRunner 8 ports with device types (a new `retro_set_controller_port_device` call) and its `session` start and end, Quick Resume rescan, button map readers, Control Center, Settings/SetupWizard/Toolbox (the Merge key in every writer and reader, §13/§14; the Toolbox's "1"/"0" form), Controller Enable on by default wherever nothing is stored, with a stored Off kept (Q1, Q2), the menus open to every controller with Controller Enable off (Q18), §6.3 removals (Q3) (T-N1..T-N4, T-N13, T-N15, T-N16, T-N18, T-N34..T-N37) | 4-5 days |
| 7 | Provisioning of player bindings only (no hotkey or menu key, req 10): `onceIfDefault`, `json_slots`, `json_players`, `ini_section`; RetroArch (reservations, users, workaround, `Thimsy Player.cfg` (main entry plus `_alt1`..`_alt7`) with the stock profile's menu and hotkey binds copied from the on-device file); Flycast (`maple_*`, `device2-4`); ARMSX2; M64Plus (`playerMap`, profiles 2-4 = "Thimsy"); Joey64 (hook, rule, standby); hakuX; Yaba prefs; `players.txt` (with the package variants and system menu packages, each name checked on the image); the per-game multitap table generated from libretro-database's `users` field with its `onceFile` remap and options files (Q12; each core's device id and option read here) (T-N5, T-N6, T-N11, T-N12, T-N14, T-N19) | 3-4 days |
| 8 | Dolphin, config-only (no patch, owner 2026-12-20): GCPad/Wiimote/SIDevice with section defaults (Hotkeys.ini untouched), per-slot profiles and the Profile1 → 2..4 invariant, migration `slots56`, pins and readers (T-N7..T-N10, T-N17). Landed 2026-12-20 except device verification | 4 days |
| 9 | YabaSanshiro 2 patch 0012 (Q13) + test, a build with its key. Landed 2026-12-20: re-derived against the pinned source, in series as build 8; the build/sign/mirror and device test are the owner's | 1-2 days |
| 10 | Linux: padd per-player devices, ABXY, intercept and chords player 1 only, the Vibrate request (`sys.thimsy.padd.vibrate`, the `Rumble` core) and press reports from every pad (req 12), static RetroArch reservations, shared Nano screen, the owner's decisions where Linux has the same thing (§19: Q6-Q8 through the shared planner, Q12, Q16, Q17 limits, Q19), the built-in sources always player 1 (req 13) (T-L1..T-L6) | 6-9 days |
| 11 | Docs: README controller sections, HOTKEYS.md (Thimsy's hotkeys are player 1's; emulator binds unchanged; who reaches each emulator's own binds, §9.2; Back and Guide player 1's, §23 settled: Back/Guide; External Controllers' Vibrate button is player 1's; any controller's press lights its row there), `controller_layout_plan.md` §1.3/§6.6/§8/§9/§16 cleanup (including its two stale pointers into this doc: `:265` says "§6" for the Merge text, which is §10.3 here, and `:511` says "§8" and "§7-§8" for the per-emulator config, which is §15 here), Linux DECISIONS/PARITY; release notes for the decided changes users will notice (Controller Enable on wherever the user never set it, the removed identity settings, single-player apps and Vita3K at player 1 only, hand-set numbers kept until restart); the ARMSX2 upstream feature request for "ignore extra controllers" drafted (Q11), posted on the owner's go-ahead | 1-2 days |
| 12 | Device test pass (§20.8) | 2-3 days on hardware |

Order: 1 and 2 in parallel; 3 after 1; 4-9 after 3 (5-9 can run alongside 4); 10 after 1 and alongside 3-9. No AOSP, Dolphin or YabaSanshiro 2 build until the owner asks. Total about 40-54 days (the review round added about 3).

---

## 22. Risks

| Risk | Effect | Mitigation |
|---|---|---|
| RetroArch's `pads_connected` has no bound (`android_input.c:1361-1368`) | memory overwrite after 16 distinct devices in one run | the disconnect workaround reuses entries; the limit keeps slots 9-16 silent so RetroArch never registers them |
| RetroArch's menu combo answers every port | player 2 can open RetroArch's menu (only player 1 navigates it) | accepted: the owner keeps emulator hotkeys as shipped (req 10), and it is today's behaviour (every controller could) |
| Joey64's hotkey button and Flycast's Select menu answer every controller | player 2 can run Joey64's hotkey chords or open Flycast's menu | accepted, as above (req 10); today's behaviour |
| Back and Guide blocked from players 2+ | player 2 can no longer open an emulator menu on Back or Guide (Joey64's pause menu, Dolphin, hakuX, YabaSanshiro 2), which any controller could today | stated in §0, §7.5, §9.2, §15; accepted by the owner ("Yes, keep blocking them.", §23, settled: Back/Guide); a later change would be a gate change only (§7.5 rule 1), no emulator change |
| The stock Xbox autoconfig's menu and hotkey binds unknown | `Thimsy Player.cfg` differs from today | the template is copied from the on-device stock file; T-N14 compares them |
| Thimsy's injected F-keys and per-device filters (M64Plus FZ, possibly Joey64, ARMSX2, YabaSanshiro 2 with 0012) | Thimsy's hotkeys silently stop in that emulator although its binds are unchanged | `inject_device: player1` for M64Plus FZ; device test for the others |
| The EventHub patch touches inputflinger | a regression for other devices | strict phys + vid:pid match; 1-16 reserved only with Controller Enable on; T-E1..T-E4 |
| SELinux denials for the new file and properties | gammapad or Nano cannot publish/read | the entries of §7.8.1, written in phase 3; both domains are permissive today, so the device pass checks for logged denials |
| Joey64 updates itself | assignment logic drifts | re-check per release |
| `fg_pkg` not covering some system screens (a dialog in another app's task) | player 2 could press a dialog button | the known system packages are `menu` rows (§15.0); device test; a missed one is added to `players.txt` |
| An emulator's own menu, once open, takes players 2..N's D-pad and A (§9.2) | player 2 can move and confirm in Dolphin's, Joey64's, M64Plus FZ's … menus that player 1 opened, as today | Back/Home/Guide and the BACK fallback are blocked for them; the reading of req 8 is put to the owner (§23.3 item 1) |
| A controller gammapad does not recognise (no BTN_GAMEPAD) stays raw (§5.9) | it cannot use Thimsy's menus or hotkeys, but apps that read it themselves (ES-DE) still see it | the user adds it in Gamepad Settings' device list; put to the owner (§23.3 item 2) |
| A device profile that does not recognise its built-in pad (§5.10: the KT-R1, ZPG A1 and Pocket Micro profiles are unverified, the E6 Max's partial; the A133P `simplepad` and the Pocket Micro's pad have an Xbox pad's identity) | the built-in pad is handled as an external (under Merge Off player 2, reassignable), against req 13; or a real Xbox pad is taken for the built-in pad | each profile names its built-in pad by vid:pid and node name, and by phys or USB path where an external could match; checked when each device is brought up (§24); if none is found gammapad logs it and the first controller takes slot 1 alone (§5.10's defensive note); T-G18 |
| Companion nodes grabbed for players 2..16 (§5.9) | a player 2's DualSense touchpad and motion, and an Xbox pad's Share, do nothing in Android (a game reading a player 2 pad's motion through Android sensors loses it) | intended (they let player 2 into menus and system keys); they work again the moment the pad is set to Player 1 |
| No BACK fallback for players 2..N (§11) | an Android game that relied on player 2's unhandled B to go back in its own screens no longer does | intended (req 8, "keep blocking them"); the game's own B handling is untouched; DPAD_CENTER fallbacks stay |
| The property-wait thread wakes on every property set in the system (§7.2) | if some process sets a property every frame, one wake (a dozen compares) per frame | under a microsecond per wake; measured on the Cube (§24); the setter would be the thing to fix |
| Controller Enable turned on at runtime with Hide Source Off (§6.4) | slot 1 and a raw pad can both report controller number 1 until a re-plug or restart | the raw pad is silent; documented in the row's help text; T-E3 |
| Synthetic releases at gate changes | a game sees a release the pad did not make | only for slots that are being silenced; a press then is ignored until released |
| Users relied on ABXY Swap for every pad | player 2's buttons change | release note; External Controllers lets them put a pad on player 1 |
| Removing the identity settings (decided, Q3) | a user's custom name/VID/PID is lost; name-keyed user mappings made on the old name (hakuX, Flycast) stop applying | release note; the old name is read once for the Dolphin rename (§15.3, §18) |
| A remembered number surprises the user (Q6, Q7) | a controller set to player 3 by hand in one game comes back on 3, sharing it, in a later game the same day; a returning automatic pad takes its old 3 although 2 is free | by design (the owner chose "until restart" and "old number if free"); the hand-set description says how long it lasts (§10.3); Automatic in the picker drops it at once; a restart clears everything |
| Users who turned Controller Enable off stay off (Q2) | they get no players, no Merge, no External Controllers list, and emulators bound to "Thimsy Player N" fall back to press order | their choice, kept by rule; External Controllers says "Needs Controller Enable"; the release note explains what turning it on gives |
| Single-player apps and Vita3K take player 1 only (Q16, Q17) | a second pad that steered PPSSPP, Azahar or a DS emulator today does nothing; Vita3K's PSTV-mode multiplayer is gone | release note with the "set both to Player 1" tip (S7); a per-app limit can be raised later in `players.txt` alone, no other change |
| ARMSX2 folds controllers 3-8 into player 1 with Multitap off (accepted, Q11) | a third person's pad also drives player 1 in a 2-player PS2 game | the user turns Multitap on for that game when 3+ play; the upstream request for "ignore extra controllers"; limit 2 was considered and not chosen (Multitap games would lose players 3-8) |
| Flycast ports 2-4 always plugged (accepted, Q14) | a game may count idle controllers | Dreamcast games ignore controllers that send nothing; device test with a 4-player game |
| ES-DE launches start the session late (accepted, Q15) | Joey64 from ES-DE could see a missing player for a moment | ES-DE's N64 default is M64Plus FZ; device test of Joey64 from ES-DE (§24) |
| The game gets nobody's input while the Quick Menu is up (Q19) | players 2..16 wait while player 1 is in the menu | today's behaviour; the game keeps running and everyone plays again when it closes |
| The multitap table misses or mislabels a game (Q12) | players 3+ do nothing in that game, or a game gets an adapter it does not expect | the table comes from libretro-database's `users` field; the user can still set the device type in RetroArch's menu; a user remap is never overwritten |
| Linux mirrors → per-player devices | larger padd change than Android's | its own phase and goldens |
| A controller's FF effect table is full when Vibrate uploads (a game over which the Quick Menu is open has filled it) | that controller does not buzz | answered `fail` and shown ("This controller didn't vibrate."); the effect is erased after every buzz, so Vibrate itself never fills a table; device test with a game running |
| A pad reports `FF_RUMBLE` but its driver plays nothing (some pads in some modes) | the prompt says Vibrate, nothing buzzes | the row still lights on `ok`; a press on the pad lights its row, whichever player it is (req 12's fallback); device test across the pads in §20.8 |
| Vibrate while the game's own rumble plays on the same pad | the two effects mix for 400 ms | only while player 1 is in the Quick Menu, by choice; harmless |
| Players 2+ lose the cursor jump of the earlier design | finding a controller takes one more step (player 1 moves to the lit row) | deliberate (req 11: player 1 controls the screen); the lit row shows where to go |
| Player 1's own row lights on every navigation press (req 12) | while player 1 scrolls, the row of the controller in their hands stays lit next to the moving cursor; a first-time user may read the light as a second cursor | by design (the owner's wording covers every controller); the light is a dot plus a half tint, drawn unlike the full cursor highlight (§10.2); the description says "A button pressed on any controller lights its row."; checked in the device pass in all three themes |
| Two controllers pressed within one Nano frame | one report would overwrite the other in the single `pressed` value, so one row would not light | each write lists every member reported in the last 250 ms (§7.8); T-G11 (e) |
| A noisy D-pad hat or a pad that sends its D-pad as stick axes | a hat bouncing between directions keeps re-lighting a row; a D-pad sent as stick axes lights nothing | the 250 ms per-member limit bounds the writes; such a pad still lights its row on any button press; device test across the pads in §20.8 |
| `vibrate` written by another process | an app buzzes controllers | SELinux: only Nano may set it (§7.8); gammapad acts only in identify mode |

---

## 23. Owner decisions

**Every question raised before the review is decided.** The review round found three places where two decided rules meet and the design cannot keep both. The owner has answered one (a device with no built-in pad: "The built-in controller is always player 1.", req 13, now in §23.1); the other two are in §23.3, each with a recommendation, and nothing else is open. The design raised 19 questions (Q1-Q19), each with a recommendation. The owner answered all of them on 2026-12-20:

> "Go with the recommended for all 19 questions."

(recorded verbatim at the end of `OWNER_DECISIONS_45.md`). So every decision below is the option this doc recommended. Each keeps its number, so every "(Q n)" elsewhere in this doc points here; each says what was asked, what was decided, what it means for users and where the design carries it out. Alternatives appear only as a short "considered and not chosen" note. Requirements 1-12 (§1.1) were never questions; requirement 13 is the owner's answer to one of the review's questions.

### 23.1 Settled outside Q1-Q19 (before Q1-Q19 were answered, and one after the review)

- **A controller may be set to Player 1 by hand with Merge Off too** (req 7 allows any number and overlap; req 8 names "any player that is manually assigned to player 1"). It then shares player 1 with the built-in controls and can use the menus and Thimsy's hotkeys.
- **Emulator buttons that open a menu or run a hotkey from every controller stay as shipped** (req 10, which replaces the earlier reading of req 9 that turned them off): RetroArch's menu combo (L3 + R3, or hold Start), Joey64's hotkey button and Flycast's Select menu keep answering every controller, as today. No Quick Menu row for RetroArch's menu is added. Req 9 covers Thimsy's own hotkeys and chords only.
- **Back/Guide: Back and Guide (PS, Home) come only from player 1** (owner 2026-12-20: "Yes, keep blocking them."; cited elsewhere as "§23 settled: Back/Guide"). Players 2 and up cannot open an emulator menu that is on Back or Guide (Joey64, Dolphin, hakuX, YabaSanshiro 2, possibly ARMSX2 and a RetroArch Guide bind); player 1 opens them. Why: Back, Home and Guide are system keys (§7.5 rule 1); a player 2 Back would otherwise leave or close the app for everyone.
- **External Controllers: how a controller is made to vibrate** (req 11, owner 2026-12-20: "The external pad menu should have a dedicated button for vibrating the controller. It should be controlled by player 1."). Player 1 presses the screen's Vibrate button (Y) on a controller's row or in its picker, and only that controller buzzes once (400 ms, at most once a second per controller). A press on a controller itself never makes it vibrate; a press on a player 2..16 or waiting controller only lights its row for 1 s and never moves player 1's cursor (a design choice, §10.4). A controller without a motor has no Vibrate prompt and shows "No vibration motor" (§10.2).
- **External Controllers: a pressed controller's row lights up** (req 12, owner 2026-12-20: "If a controller has a button pressed in the external controllers menu, that button will light up. This can be used as a fallback if no vibration is supported for the controller. The controller can press a button and that row will light up, letting you know which controller it is."). A button press on **any** controller lights that controller's own row for 1 s: player 1's (the built-in pad lights the "Built-in controls" row; the merged pad and hand-set player 1 controllers their own rows), players 2..16 and waiting pads. Buttons and D-pad directions count; stick movement and the handheld's key-only keys do not. Player 1's press also drives the screen as usual; a player 2..16 or waiting press only lights the row (§10.2, §10.4).

- **The built-in controls are always player 1** (req 13; owner 2026-12-20, answering the review's question "a device with no built-in controls can lose its player 1", which was §23.3 item 2: "The built-in controller is always player 1."). The handheld's own controls are in slot 1 in Merge On and Merge Off and can never be given another number: the External Controllers "Built-in controls" row stays information only (no picker, no Left/Right), `PlayerPlan` and gammapad refuse an `assign` naming them, the Merge toggle and Automatic move only external controllers, they are never remembered or waiting, and every plan (boot, gammapad restart, Controller Enable turned on) puts them in slot 1 first (§1.2 row 13, §5.1-§5.6, §5.8, §10.2, §10.5, S26). Every device Thimsy supports is a handheld with built-in controls (every profile in `mods/device-keys.json`, every in-scope device of `multi_device_plan.md` §2; no TV box or dock-only device), so slot 1 is never empty and the review's interim rule for an empty slot 1 (`p1_open`: every controller may use the menus while slot 1 has no member) is removed. What stays is a short defensive note for a profile whose built-in pad is not found: the first controller takes slot 1 alone, and the profile is fixed (§5.10). The alternative the review had set out, moving the lowest-numbered player into an empty slot 1, is not needed either.

### 23.2 Q1-Q19 (owner, 2026-12-20: "Go with the recommended for all 19 questions.")

**Q1. Turn Controller Enable on by default?**
- **Decision: yes.** Owner: "Go with the recommended for all 19 questions." (2026-12-20).
- **What it means:** a new install, and any install where no value was ever stored, has Controller Enable on from the first boot after the update (`persist.gammaos.gamepad.enable=1` as a product property, which a stored `persist` value overrides; every UI default changed from "0" to "1"), so players, Merge, positional buttons and the External Controllers list work out of the box. It is what every other part of this design needs.
- **Where:** §13, §14, §18, T-N34; Linux has no such switch (§19).
- Considered and not chosen: leaving it off (until someone turned it on, there would be no players and every app would number pads itself).

**Q2. Users who turned Controller Enable off: switch it on once for them?**
- **Decision: no.** Owner: "Go with the recommended for all 19 questions." (2026-12-20).
- **What it means:** a stored "0" is the user's choice and is kept (the "never overwrite user choices" rule). Those users have no players until they turn it on; External Controllers tells them where ("Needs Controller Enable (Settings > Gamepad Settings).").
- **Where:** §14, §18, S18, T-N34, §22.
- Considered and not chosen: a one-time switch-on for everyone (someone who turned it off on purpose would find it on).

**Q3. Fix the virtual controller's identity (remove "Virtual Device Name", the VID/PID fields and the Xbox 360 preset)?**
- **Decision: remove them.** Owner: "Go with the recommended for all 19 questions." (2026-12-20).
- **What it means:** every slot is "Thimsy Player N", 045e:0b13, always, so every emulator's player binding (by name or by descriptor) stays valid for good. The rows and presets go from Nano, LineageParts, TvSettings and the Toolbox; Xbox 360 preset users lose its stick layout, and their calibration is moved to the new codes once (`slots56`). Name-keyed user mappings made on the old name stop applying (release note).
- **Where:** §6.1, §6.3, §13, §18, T-G6, T-N36, §22.
- Considered and not chosen: keeping the settings (changing them would silently break every emulator's player binding).

**Q4. Approve the Android input patch that gives "Thimsy Player N" controller number N and a fixed id?**
- **Decision: approve.** Owner: "Go with the recommended for all 19 questions." (2026-12-20).
- **What it means:** the EventHub patch (§6.4) gives slot N controller number N and the fixed descriptor DN (§6.2), and reserves numbers 1-16 for the slots while Controller Enable is on (other pads get 17+). Every emulator then binds players once, for good: Dolphin by `Android/N/Thimsy Player N`, Flycast, ARMSX2, M64Plus FZ, hakuX, Joey64 and YabaSanshiro 2 by descriptor, Android games by controller number.
- **Where:** §6.2, §6.4, §15, phase 2, T-E1..T-E4, §22.
- Considered and not chosen: a Dolphin-only patch (Flycast, ARMSX2, M64Plus FZ, hakuX, Joey64 and YabaSanshiro 2 would break whenever pads connect in a different order).

**Q5. Dolphin Wii: patch Dolphin so Wii Remotes 2-4 come and go with their controllers?**
- **Decision: yes, then superseded the same day.** Owner first: "Go with the recommended for all 19 questions." (2026-12-20); later that evening: "Do not patch emulators the design should not rely on changes to upstream emulators", then "We can implement the Yaba Sanshiro patch but not the dolphin patch." So: no Dolphin patch, config-only, the idle-remote limit documented in §15.3; Q13 (YabaSanshiro 2) stands.
- **What it means now:** config only. Wii Remotes 2-4 are bound to their slots and stay connected (idle, sending nothing) while their controller is absent; a game may count them. GameCube ports follow presence as before. The earlier patch plan is dropped.
- **Where:** §15.0, §15.3, §18, phase 8, §20.6, device tests.
- Considered and not chosen: no patch (remotes 2-4 would always look connected but idle).

**Q6. A player number you set by hand: how long is it kept?**
- **Decision: (b) until the handheld restarts.** Owner: "Go with the recommended for all 19 questions." (2026-12-20).
- **What it means:** a hand-set number survives a disconnect, a Bluetooth drop and sleep, so a game in progress keeps its players. When the controller comes back in the same boot it takes that number back, even if another controller has it now (they share it), and stays marked hand-set. A restart forgets it. Automatic in the picker drops it at once. `PlayerPlan` keeps it per controller key (`mRemembered`), and the slots file's `seen` lines keep it across a gammapad restart.
- **Where:** §0, §2, §5.1, §5.2, §5.4, §5.5, §5.8, §7.8, §10.3, S9, S15, §18, §19, T-M16, T-M18, T-G13, T-N37, §22.
- Considered and not chosen: (a) only while the controller stays connected (today's Linux rule, OA-77), and (c) saved for good per controller (it would come back on that number every time, even weeks later).

**Q7. A controller that drops and comes back (Bluetooth, sleep): its old number, if still free?**
- **Decision: yes, until restart.** Owner: "Go with the recommended for all 19 questions." (2026-12-20).
- **What it means:** an automatically numbered controller that comes back in the same boot takes its old number if that number is free (even when a lower one is free too), else the lowest free number. After sleep everyone is back where they were, whatever order the pads wake in. Under Merge Off an old number 1 is never free for an external. A restart forgets it.
- **Where:** §0, §2, §5.2, §5.4, §5.8, S9, S15, §17, §18, §19, T-M14, T-M18, T-M19, §22.
- Considered and not chosen: strictly the lowest free number (two pads waking in the other order would swap players).

**Q8. A 17th controller?**
- **Decision: it waits,** silent, until a number frees up; player 1 can give it a number by hand. Owner: "Go with the recommended for all 19 questions." (2026-12-20).
- **What it means:** gammapad grabs it (no app sees it raw), sends nothing from it, lists it as "Waiting" and shows a toast once. Player 1 can vibrate it; a press on it lights its row. When a number frees up, the earliest waiting controller takes it.
- **Where:** §0, §2, §5.7, §7.8, §10.2, S6, T-M12, T-M13, T-G25.
- Considered and not chosen: joining player 16; leaving it ungrabbed (apps would see it raw, so it would drive single-player games and could take a RetroArch player).

**Q9. Joey64: bind players 1-4 to Thimsy Players 1-4, and keep 4 players connected (idle when empty) while Joey64 runs?**
- **Decision: yes.** Owner: "Go with the recommended for all 19 questions." (2026-12-20).
- **What it means:** Joey64's `all.json` binds players 1-4 to D1-D4 (a user's own player choice is kept); `players.txt` gives Joey64 `standby=4`, so slots 1-4 exist while it runs and it never pauses with "controller isn't connected" for an empty player; press order never decides players; the new-controller card is off (`ask Never`).
- **Where:** §15.0, §15.7, §7.9, §18, T-G2, T-N12, device tests.
- Considered and not chosen: player 1 only (Joey64 would hand out players 2-4 by who presses first, save that for good, and later pause for whichever pad is missing).

**Q10. M64Plus FZ: plug players 2-4 in always, or only those present at launch?**
- **Decision: at launch.** Owner: "Go with the recommended for all 19 questions." (2026-12-20).
- **What it means:** Thimsy does not write `allEmulatedControllersPlugged`; N64 games see exactly the controllers present when they start. A controller joining mid-game plays from the next launch; one that leaves stays plugged (its slot idles until the game ends).
- **Where:** §0, §15.0, §15.6, §18.
- Considered and not chosen: always plugged (mid-game joins would work, but every game would see four controllers, and Smash Bros. and Mario Party would show empty human players).

**Q11. ARMSX2 with Multitap off (its default): controllers 3-8 play as player 1. No setting changes that.**
- **Decision: (a) accept, and turn Multitap on per game when you want 3+ players, plus (d) ask ARMSX2 upstream for "ignore extra controllers".** Owner: "Go with the recommended for all 19 questions." (2026-12-20).
- **What it means:** Thimsy writes the 8 pins and never turns Multitap on; with Multitap off, controllers 3-8 also drive player 1, by ARMSX2's own rule. For a 3+ player game the user turns Multitap on for that game in ARMSX2, and players 3-8 then get their own ports. The `players.txt` limit stays 8. A feature request for an "ignore extra controllers" option is drafted in phase 11 and posted to ARMSX2 upstream on the owner's go-ahead; if ARMSX2 adds it, a later rule can set it.
- **Where:** §0, §15.0, §15.5, §18, phase 11, §22, device tests.
- Considered and not chosen: (b) Multitap on for every game (games that do not expect one break); (c) building ARMSX2 from source with a patch (a large new build to maintain); (e) limit 2 in `players.txt` (controllers 3+ would do nothing, but Multitap games would lose players 3-8).

**Q12. RetroArch systems that need a multitap for 3+ players (SNES, PlayStation, Saturn, Genesis, NES, PC Engine)?**
- **Decision: (a) a per-game table from libretro's database**, written once, never touching the user's own per-game files. Owner: "Go with the recommended for all 19 questions." (2026-12-20).
- **What it means:** a table generated from libretro-database's `users` field lists the 3+ player games of those systems; for each, Thimsy writes a game remap with only the port device types and, where the core needs it, the core option in a game options file, with `onceFile` (never over a user's file). Nano's runner reads the same files, so Quick Resume agrees. 1- and 2-player games get nothing.
- **Where:** §0, §15.0, §15.1.3, §15.2, S4, §18, §19, phase 7, T-N19, §22.
- Considered and not chosen: (b) multitap on for every game (breaks some); (c) leaving it to the user per game in RetroArch's menu (players 3+ do nothing until set).

**Q13. YabaSanshiro 2: patch it so player 2 can join mid-game and extra controllers do nothing?**
- **Decision: yes.** Owner: "Go with the recommended for all 19 questions." (2026-12-20).
- **What it means:** patch `0012-players-follow-their-device` in `tools/yabasanshiro2/patches`: a device with P1's or P2's stored descriptor attaches to that player when it appears (mid-game too) and releases its buttons when it goes; any other device drives no player. Built with Yaba's key, with a test.
- **Where:** §0, §15.0, §15.9, §18, phase 9, §20.6, device tests.
- Considered and not chosen: no patch (player 2 would have to be connected before the game starts).

**Q14. Flycast: ports 2-4 always look plugged in, and Thimsy doesn't build Flycast.**
- **Decision: accept.** Owner: "Go with the recommended for all 19 questions." (2026-12-20).
- **What it means:** Flycast's ports 2-4 are plugged whether or not a controller is there; Dreamcast games ignore idle controllers. Thimsy writes only the port pins and device types.
- **Where:** §0, §15.0, §15.4, §18, §22.
- Considered and not chosen: building Flycast from source with a presence patch.

**Q15. Launches from ES-DE don't go through Nano, so Thimsy learns of them as the app starts.**
- **Decision: accept.** Owner: "Go with the recommended for all 19 questions." (2026-12-20).
- **What it means:** for ES-DE launches gammapad starts the session from `fg_pkg` as the app comes to the front (best effort). Player limits apply at once; only Joey64's standby slots depend on the timing, and ES-DE's N64 default is M64Plus FZ.
- **Where:** §0, §7.9, §15.0, §15.12, §22, §24.
- Considered and not chosen: a system hook that holds every app launch until Thimsy is ready (a change to Android's app start on every launch).

**Q16. Single-player emulators (PPSSPP, Azahar, the DS emulators, ScummVM, Shattered Pixel Dungeon): only player 1 controls them.**
- **Decision: yes.** Owner: "Go with the recommended for all 19 questions." (2026-12-20).
- **What it means:** `players.txt` gives these apps (and drastic-nano, DrasticRunner, DraStic for a user's own install) limit 1: only player 1's controllers reach them, so a second person's pad cannot steer the one character. To play together on one character, set both controllers to Player 1. The apps' own pad binds are not changed (req 10); with the limit, only player 1's presses reach them (Azahar's and WatermelonDS's L3/R3 screen binds included).
- **Where:** §0, §7.5, §9.2, §15.0, §15.10, S7, §18, T-G8, §22.
- Considered and not chosen: every controller steering the one character, as today (and every controller reaching those apps' own binds).

**Q17. Vita3K: 1 player, or 4?**
- **Decision: 1.** Owner: "Go with the recommended for all 19 questions." (2026-12-20).
- **What it means:** Vita3K is limit 1 in every game; only player 1 drives it. PSTV-mode multiplayer is given up.
- **Where:** §0, §9.2, §15.0, §15.10, §18, T-G8, §22.
- Considered and not chosen: 4 (PSTV-mode games would get players 2-4, but outside PSTV mode every controller up to 4 would drive the one player).

**Q18. With Controller Enable off there are no player numbers. Who may use the menus and hotkeys?**
- **Decision: every controller, as today.** Owner: "Go with the recommended for all 19 questions." (2026-12-20).
- **What it means:** with gammapad not running, Nano, nano-rescue, drastic-nano and PhoneWindowManager take menu input and Thimsy's hotkeys from every controller, exactly as today, so a docked user with Controller Enable off is never locked out. No extra code: the filters key on slot devices, and there are none (§8.1).
- **Where:** §0, §1.2, §8.1, §10.2, §11, §14, S18, T-P3, T-N35.
- Considered and not chosen: only the built-in controls.

**Q19. While player 1 has the Quick Menu open over a game, should players 2..N keep playing?**
- **Decision: no, as today.** Owner: "Go with the recommended for all 19 questions." (2026-12-20).
- **What it means:** while the Quick Menu (or another Nano overlay that takes the pad) is open over a game, the game keeps running but gets nobody's input: the dispatcher drops all app input while `drop_input` is 1, and gammapad's menu context silences slots 2..16. Everyone plays again when player 1 closes it. The Dual Screen touch-only Quick Menu is not menu context, so there every player keeps playing (§8.1).
- **Where:** §0, §1.2, §8.1, §8.2, S17, S19, §19, T-G9, §22.
- Considered and not chosen: players 2..N keep playing while player 1 is in the menu (a per-device change to Android's input dispatch).

### 23.3 Decided after review

The single review round (§25) checked the design against the source. Most findings were fixed in place. Three were different: the owner answered the one about a device with no built-in controls (req 13, §23.1) and, on 2026-12-20, these two with "Go with recommended." They were different because each shows a place where a decided rule cannot hold everywhere as written, because another decided rule (or what Android allows) stands in the way. Each item says what the problem was and what the owner decided.

**1. Emulators' own menus, once open, can be navigated by players 2..N.**
- **The rule:** req 8, "Only player 1 can control any of the menus." Also req 10, "Don't change the hotkey setup for emulators."
- **The problem:** when player 1 opens an emulator's own menu (Dolphin's, Joey64's pause menu, hakuX's, YabaSanshiro 2's, M64Plus FZ's or Flycast's in-game menu), that menu is part of the app in front, not one of Thimsy's or Android's screens. gammapad cannot tell it is open, and Android offers no per-device filter inside an app's own view handling (the app turns the D-pad hat into focus moves itself). So player 2's D-pad and A move and confirm in it, as any controller can today. Only RetroArch keeps its menu to player 1, by its own shipped setting (`all_users_control_menu` false). Keeping players 2..N out everywhere would need a change in each emulator, most of which are upstream APKs whose setup req 10 keeps as shipped.
- **What the design does (§9.2):** reads req 8 as Thimsy's and Android's menus. Players 2..N still cannot open those menus through Back or Guide, cannot leave them by Back (rule 1 and the BACK fallback block, §7.5, §11), and cannot touch any Thimsy or Android menu.
- **Decided (owner, 2026-12-20: "Go with recommended."):** req 8 covers Thimsy's and Android's menus. Optionally, for the three emulators Thimsy builds itself (Dolphin, hakuX, YabaSanshiro 2), a later patch could ignore players 2..N while their own menu is open; that would be a separate owner item.

**2. Controllers gammapad does not recognise stay raw.** (It was item 3 until the owner answered the old item 2 on 2026-12-20.)
- **The rule:** req 8, players 2..N cannot control the menus (here: a controller that is no player at all).
- **The problem:** gammapad takes only nodes with a stick or hat **and** BTN_A/BTN_GAMEPAD (`GamepadManager.cpp:488-527`). A HID joystick that reports BTN_JOYSTICK instead stays a raw device. Thimsy's own readers now treat it as not player 1 (§5.9, §8.2, §11), but apps that read it themselves (ES-DE through SDL, Android's D-pad navigation in Settings) still see it, as today. gammapad cannot silence a node it does not own, and grabbing every joystick-like device would take away flight sticks, wheels and other odd devices from the apps that use them.
- **What the design does:** the user can add such a controller in Gamepad Settings' device list, which makes gammapad grab it and give it a player number like any pad.
- **Decided (owner, 2026-12-20: "Go with recommended."):** a known limit with that remedy, stated in the release note.

---

## 24. Not verified (needs the Cube or more reading)

- Android: the short raw registration of a pad before gammapad hides it; uniq for xpad and other USB pads; the built-in pad's bus, `simplepad`'s bus, any vendor image with `device_pid=0x02fd`; whether ueventd's remove/add order already avoids the nonce; that no SELinux denial is logged for the entries of §7.8.1 (the policy itself is now specified; both domains are permissive today), that system_server may read `/data/misc/gammapad/slots` as `system_data_file`, and nano-rescue's domain (if it is not `bootanim`, it needs the same `get_prop` on the state type); whether any process on the Cube sets a property every frame (the property-wait thread would then wake once per frame, §7.2; count global-serial changes per second in a game); which Android packages actually ship for each `menu` row in `players.txt` (`pm list packages`: the permission controller's name, DocumentsUI, the package installer, the setup wizard); whether SetupWizard's `LineageSettingsActivity` runs on Thimsy images; whether `fg_pkg` changes for each system dialog over a game; which external pads send View as KEY_BACK; the Cube radio's Bluetooth link limit; whether gammapad's `Android.bp` can include `nano/NanoPadMerge.h`.
- RetroArch: shipped `android_input_disconnect_workaround`, `input_max_users`, `analog_dpad_mode` values; input-driver reinit in normal use; whether the **on-device** copy of the stock Xbox profile differs from upstream's (upstream's `android/Xbox Wireless Controller 2020.cfg` has no menu or hotkey key at all and `input_select_btn = "4"`, read 2026-12-20, §15.1.2), since `Thimsy Player.cfg` copies its menu and hotkey keys unchanged (T-N14); whether "Update Controller Profiles" removes Thimsy's profile; other devices' `ro.product.model`; each core's player count and multitap device ids (§15.1.3); `config_save_overrides` with reservations.
- LibretroRunner: settled. It does not call `retro_set_controller_port_device` today (no call under `nano/`, read 2026-12-20); §15.2 adds the call.
- Dolphin: which devices' Back opens its menu; whether Dolphin itself writes any **unqualified** pad binds into `Config/Hotkeys.ini` on Android (they would resolve against a `Device` line naming the old device name and stop working after the rename; if found, the owner is asked whether to migrate only that line, §15.3); `IniFile::Load` clearing sections (`Common/IniFile.cpp:239-242`, from the earlier review); how games handle the always-connected idle remotes 2-4 (no patch, Q5 superseded; device test).
- Flycast: that its default mapping is chosen the same way for "Thimsy Player N" as for "Xbox Wireless Controller" (read in `android_gamepad.h:82-87`: only "SHIELD Remote" differs; device test).
- ARMSX2: the safety of a mid-game P2 join (`onPlayer2Joined`); its own pad menu chord (and whether it is on Back or Guide, §23 settled: Back/Guide); whether it filters injected keys by device.
- M64Plus FZ: how its provider treats VIRTUAL_KEYBOARD (id -1) once `playerMap` exists; what map index 32 is; that the "Thimsy" profile works as `controllerProfile2..4` exactly as for player 1; its default for `controllerProfile2..4` (the listed default for `onceIfDefault`); that `allEmulatedControllersPlugged` is off by default, so "plugged at launch" (Q10) holds without Thimsy writing it.
- Joey64: whether Thimsy's injected F-keys still reach it once players are bound by descriptor; ES-DE launch timing against `connectAtStart` (accepted as best effort, Q15; the device test measures how often, if ever, a standby player is missing at start); drift from self-updates.
- YabaSanshiro 2: lines re-checked against pinned 1.20.55 and patch 0012 host-verified 2026-12-20 (§15.9); still owed a full build 8 (build/sign/mirror, then added-apps pin) and the device test (P2 join/release, extra pad in menu, F2-F8).
- PPSSPP and Vita3K line citations (§15.10). (Which single-player apps bind hotkeys on pad buttons other than Back and Guide, and Vita3K's SDL3 GUID and PSTV port order, no longer need checking: with limit 1 (Q16, Q17) only player 1 reaches those apps, so the answers change nothing.)
- Linux: Dolphin evdev ids; RetroArch udev port order; padd's Rumble core for identify; where padd can see every pad's raw presses (player 1's built-in sources and mirrors included) before its router and the overlay's intercept, for the row-light reports (req 12).
- Controller Enable (Q1, Q2): whether any shipped image, SetupWizard or settings screen has ever **stored** `persist.gammaos.gamepad.enable=0` or `=false` on its own (by writing its default: the Toolbox's default is `"false"`, `GammaOSToolboxFragment.java:210`, so a Toolbox "reset to defaults", if it writes them, would store it) rather than by the user's choice; such a stored 0 would be kept as a user choice. Read the writers (`GamepadSettings*`, `GammaOSToolboxFragment`, Nano's rows) in phase 6 and check `getprop` on the owner's Cube.
- Companion nodes (§5.9): which nodes each shipped pad family creates beside its pad node on this kernel (the Xbox Series' Consumer Control and what it sends: KEY_RECORD only, or AC Back/Home too; the DualSense's touchpad and motion nodes; the Switch Pro's IMU node), and that their uniq or USB path matches the pad node's.
- External Controllers in Dual Screen (§10.6): that the touch-only Quick Menu's touch handling reaches the `EXT_PADS` rows and the XMB pill the same way it reaches the other Quick Menu rows.
- Built-in pads per device profile (req 13, §5.10): the vid:pid, node name and phys or USB path of each profile's built-in pad, so gammapad never takes it for an external pad and never takes an external pad for it. Verified only for the RG Cube (484b:1101 `retrogame_joypad`); read from each device's dtb or vendor for the others when it is brought up, first for the profiles `device-keys.json` marks unverified or partial (KT-R1 "KT Controller", ZPG A1 Unicorn, AYANEO Pocket Micro's internal "Microsoft X-Box 360 pad", GameMT E6 Max's USB "STMicroelectronics Lenovo GamePad") and for those whose identity an external pad shares (the A133P `simplepad`, 045e:02fd).
- Calibration key names for 0x02fd users (moved once by `slots56` when the Xbox 360 preset goes, Q3).
- RetroArch multitap table (Q12): adapter ids/options read per core and coverage counted 2026-12-20 (§15.1.3); still unverified on device that each written remap/options file plugs the adapter in as the core sources say, and Saturn/Sega CD have no upstream `users` data to generate from.
- External Controllers' Vibrate (req 11): that the Quick Menu overlay draws the XMB Y prompt (`drawXmbYPrompt` is called from `renderPs3Xmb`, `nano/NanoMenuPS3Menu.cpp:8781`; the overlay's use of that path is not re-read) and that the overlay's `BTN_WEST` reaches the same handler (`nano/NanoMenuInput.cpp:4106`); that the Settings tree's External Controllers page opens the same `EXT_PADS` level; which pads report `FF_RUMBLE` but play nothing (8BitDo modes, some 2.4 GHz dongles); whether a Bluetooth pad's driver accepts `EVIOCRMFF` while the effect has just stopped; the effect-table size of the shipped pads' drivers (xpad, hid-playstation, hid-nintendo) with a game's effects loaded; that 400 ms at 70 % is felt on every shipped pad and not too strong on the DualSense; padd's `Rumble` core playing on one chosen pad (Linux).
- External Controllers' row lights (req 12): how each shipped pad and the Cube's `retrogame_joypad` send the D-pad (`BTN_DPAD_*`, a hat, or stick axes; only the first two light a row) and whether any hat bounces between directions; which of the Cube's keys are on the joypad node and which on gpio-keys (only the joypad node's buttons light the built-in row); the press threshold gammapad's trigger detection uses for each pad's analog triggers; that the DSi and Minima list rows have room for the light-dot column without truncating long controller names; whether Nano's menus navigate with the left stick in each theme (the stick moves the cursor but never lights a row).

---

## 25. History

- **2026-12-20, first draft** as `controller_layout_plan.md` §17, with one review round applied there (ABXY per source, RetroArch's disconnect workaround and per-alt VID/PID, the property-wait thread, the EventHub release flag and stale close, the Dolphin Profile1 → 2..4 invariant, missing readers, built-in detection by profile, per-slot held-key checks, boot ordering).
- **2026-12-20, moved here** and made self-contained; requirement 3 applied to every shipped app.
- **2026-12-20, owner56-1 requirements 5-9 applied** (this version):
  - 16 slots (was 8); descriptors D9-D16; EventHub reserves 1-16, raw pads 17+.
  - A new controller takes the lowest free number and nobody is renumbered: the reservation-and-compaction design is gone; a slot whose last pad leaves stays idle during the game only.
  - Overlap: several controllers may share a player; manual reassignment and Automatic; a 17th controller waits.
  - ABXY Swap on player 1 only (replaces "every pad").
  - Menus and hotkeys belong to player 1: gammapad's gate (player-1-only keys, menu context, app player limits, `players.txt`), and filters in PhoneWindowManager, Nano, nano-rescue and drastic-nano; per-emulator hotkey limits (RetroArch autoconfig without menu binds, Flycast per-slot mappings, M64Plus "Thimsy Players", `inject_device`).
  - Quick Menu > Controller > External Controllers designed (rows, strings, identify by press, picker), built on linux-next's OA-77 screen and shared `PlayerPlan`.
  - Built on OA-76/OA-77 (Linux decisions for both builds): the Merge toggle moves and "Merge in every display mode" are taken from there, so the old "docked with Merge Off" and "8 slots" questions are gone; the shared Merge key adopted.
  - DraStic corrected to "not shipped"; open questions rewritten as Q1-Q22.
- **2026-12-20, open questions checked against requirements 1-9** (before the review round, which waits for the owner's answers): the earlier Q8 (Player 1 by hand under Merge Off) is settled by req 7 and req 8, and the earlier question on emulator menu and hotkey buttons that answer every controller by req 9 (a later find-and-replace had put the Back/Guide label where that question's number stood; restored in the review round); both are recorded as decided (§1.2, §5.5, §9.2, §15.1.4, §15.7, §23). The earlier Q19's alternative (now Q17) reworded so it keeps hotkeys player 1's. DraStic named in `players.txt`. Questions renumbered Q1-Q18.
- **2026-12-20, owner decision "Don't change the hotkey setup for emulators." applied** (recorded as req 10 in §1.1, and at the end of `OWNER_DECISIONS_45.md`). Req 9 now reads as Thimsy's own hotkeys and chords only (§1.2, §3, §9). Every change this doc had made to an emulator's hotkey setup is withdrawn:
  - RetroArch: `input_menu_toggle_gamepad_combo` is no longer set to 0; Nano's existing 2 ↔ 7 move stays as it is; the "RetroArch Menu" Quick Menu row and the button map's change from "Hold Start" are dropped; `all_users_control_menu` is no longer written (it stays at the shipped false); `Thimsy Player.cfg` now copies the stock Xbox profile's menu and hotkey binds unchanged instead of leaving them out (§15.1.2, §15.1.4, T-N6, T-N14).
  - Joey64: its hotkey button stays on (stats, slow motion, GameShark kept) (§15.7).
  - Flycast: no per-slot mapping files; every player gets Flycast's default mapping, Select = menu included, as the one virtual pad has today; the `flycast_mapping` per-slot rule is dropped (§15.4, T-N11).
  - M64Plus FZ: no "Thimsy Players" profile; players 2-4 use the shipped "Thimsy" profile, the same as player 1; `inject_device: player1` kept, as Thimsy's own delivery fix so its F-key hotkeys still reach M64Plus FZ once `playerMap` exists (§9.2, §15.6).
  - Dolphin: `Hotkeys.ini` is neither written nor migrated (Thimsy's binds are fully qualified on `Android/0/Virtual`, so the rename does not affect them); Dolphin's own unqualified binds, if any, moved to §24 as a conditional owner question (§15.3, §18, T-N8).
  - Back and Guide from slots 2..16 stay blocked (req 8), and the side effect is now stated in §0, §7.5, §9.2 and each emulator section: players 2+ cannot open an emulator menu on Back or Guide. A new question asked the owner to confirm (recommended: keep blocking); Q17's alternative reworded (no longer "hotkeys are player 1's").
  - §15.0 note, §16 S2 and new S21 (emulator hotkeys with two players), §18 rows, §20 tests (T-N6, T-N8, T-N11, T-N12, T-N14, T-H1, device tests), §21 phases 4, 7, 8, 11 (total 36-50 days), §22 risks (the accepted every-controller binds, the Back/Guide side effect, the stock profile, injected keys) and §24 updated to match.
- **2026-12-20, Back/Guide answered:** owner: "Yes, keep blocking them." The Back/Guide question moved to §23's settled list; the open questions are Q1-Q20 again (Q18 Vita3K, Q19 Controller Enable off, Q20 players 2+ during the Quick Menu), matching the list given to the owner.
- **2026-12-20, owner decision "The external pad menu should have a dedicated button for vibrating the controller. It should be controlled by player 1." applied** (req 11 in §1.1 and §1.2; recorded at the end of `OWNER_DECISIONS_45.md`). It replaces the earlier vibrate-on-press, where any button pressed on a controller made it buzz while External Controllers was open.
  - The dedicated button is Nano's Y (`BTN_WEST`), the per-screen contextual button with its own prompt in every theme (`menuYAction`), labelled "Vibrate"; it works on every external controller's row and in its Player Number picker; new screen kinds `EXT_PADS` and `EXT_PAD_PICK` (§10.2, §10.4, §10.5, §12).
  - Only player 1 triggers it (slot 1's devices, or a tap on the prompt); players 2..16 cannot vibrate any controller. Their button presses now only light their own row for 1 s: no buzz, and no cursor jump any more (a design choice; the earlier design moved the cursor to the pressed controller's row). Presses on slot 1's controllers are no longer reported.
  - No motor: no Vibrate prompt, the description begins "No vibration motor.", and a Y press shows the "No vibration motor" banner (`photoShowBanner`).
  - gammapad: a new command property `sys.gammaos.gamepad.vibrate` (`<seq> <member id>`, the `assign` shape) and its answer `sys.gammaos.gamepad.vibrated`; acted on only in identify mode; one 400 ms, 70 % `FF_RUMBLE` on that one physical controller through a `ForceFeedback::playOnce` helper shared with `playOnPad`, kept under `kVibrateEffectKey` and erased after it ends; 1 s per-controller rate limit; the slots file's `pad` lines gain a `rumble|norumble` field; `nanoplat::ExternalPads` gains `canVibrate` and `vibrate(id)`; Linux gets `sys.thimsy.padd.vibrate` (§7.2, §7.5, §7.7, §7.8, §10.1, §19).
  - Strings (§10.3): the header "Press any button on a controller to find it." and "This controller can't vibrate." dropped; "Vibrate", two row descriptions, a waiting description and three banners added.
  - §0, §2 (Vibrate, identify mode, row light), §4, §5.7, §8.2, §16 (S6, S19, new S22), §17, §20 (T-G11 and T-N25 rewritten; new T-G22..T-G26, T-N29..T-N33, T-L5; T-N26 and device tests updated), §21 (phases 3, 5, 10, 11; total 37-51 days), §22 (six risks) and §24 updated.
  - §23: the earlier Q8 ("which presses make a controller vibrate?") is settled by this decision and moved to the settled list; the Back/Guide answer moved there too (it had been left under Q17). The open questions are Q1-Q19: Q8 17th controller, Q9 Joey64, Q10 M64Plus FZ, Q11 ARMSX2, Q12 multitap, Q13 YabaSanshiro 2, Q14 Flycast, Q15 ES-DE launches, Q16 single-player apps, Q17 Vita3K, Q18 Controller Enable off, Q19 players 2+ during the Quick Menu; every cross-reference renumbered. Stale "§23 … asks the owner" wording about Back/Guide in §0, §1.2, §7.5, §9.2 and §22 now says the owner confirmed it.
- **2026-12-20, owner decision "If a controller has a button pressed in the external controllers menu, that button will light up. This can be used as a fallback if no vibration is supported for the controller. The controller can press a button and that row will light up, letting you know which controller it is." applied** (req 12 in §1.1 and §1.2; recorded at the end of `OWNER_DECISIONS_45.md`). It replaces this doc's "presses on slot 1's members are not reported": a press on **any** controller now lights its own row.
  - Who: every controller the screen shows: player 1's (the built-in pad lights the "Built-in controls" row, which stays information only; the merged pad; a hand-set player 1), players 2..16 and waiting pads. Decided: the built-in pad is included, because §10.2's mockup gives it a row.
  - What counts, one rule for every controller: face buttons, shoulders, triggers (at the press threshold), Start, Select, stick clicks, Guide **and D-pad directions** (new: the D-pad used to count for nobody; a hat counts when it moves to a direction); stick movement never counts (drift); the handheld's key-only keys (function button, volume, power) do not. Classified after positional normalisation and before ABXY Swap and remaps (`hatDir`, `lastPressedMs` added to §7.2's `PhysicalDevice`).
  - Player 1's press lights its row **and** drives the screen as usual (navigate, A, B, Y = Vibrate); a player 2..16 or waiting press only lights the row. The row light is drawn unlike the cursor: a light dot in a fixed column before the name plus a half-strength tint with a 250 ms fade, so it shows on the cursor row too; player 1 pressing Y on another row lights player 1's own row (the press) and the target row on `ok` (the buzz), which is expected. In the picker the light goes on the number row naming the controller.
  - gammapad: `sys.gammaos.gamepad.pressed` is written for every member in identify mode (rate limit 250 ms per member unchanged); its value now lists the members reported in the last 250 ms (`<seq> <id> [<id> …]`) so two controllers pressed in one frame both light. The report is a side channel: a slot 1 press still goes to slot 1 unchanged.
  - The risk "a slot 1 controller without a motor (two such on player 1) cannot be told apart" is gone (each one's press lights its own row); three risks added (player 1's row lit while scrolling, two reports in one frame, noisy or axis D-pads).
  - Updated: §0, §1.1 (req 12), §1.2 (rows 8, 11, new 12), §2 (identify mode, row light), §4, §5.7, §7.2, §7.5, §7.8 (`pressed`), §8.2, §10.2 (mockup with the cursor and light markers, row light, cursor vs light, picker lights), §10.3 (row descriptions, new built-in row description), §10.4 (identify mode rewritten for every controller), §10.5 (player 1's presses also light; players 2+ D-pad lights), §12 (row drawers), §16 (S6, S19, S22 rewritten with steps 7-8), §17 (identify mode and Nano rows), §19 (Linux press reports from every pad), §20 (T-G11, T-N25 and T-L5 rewritten; device tests), §21 (phases 3, 5, 10, 11; effort unchanged), §22, §23 (settled: row lights), §24. No question renumbered: Q1-Q19 stay.
- **2026-12-20, all 19 questions answered: "Go with the recommended for all 19 questions."** (owner; recorded at the end of `OWNER_DECISIONS_45.md`). Every question is decided as this doc recommended; no open question remains, so the single review round can run.
  - §23 rewritten from "Open questions for the owner" to **"Owner decisions"**: §23.1 keeps the five earlier settled items (Player 1 by hand under Merge Off, emulator buttons as shipped, Back/Guide, the Vibrate button, row lights); §23.2 keeps Q1-Q19 with their numbers, each with the decision, the owner's answer quoted with its date, what it means, where the design carries it out, and a short "considered and not chosen" note for the rejected options.
  - The decisions: Controller Enable on by default wherever nothing is stored (Q1), a stored Off kept, no one-time switch-on (Q2); the virtual identity fixed and its settings removed (Q3); the EventHub patch approved, the Dolphin-only patch not chosen (Q4); Dolphin patch 0005 for Wii Remotes 2-4 (Q5); hand-set numbers kept until the handheld restarts (Q6); a returning automatic controller gets its old number if free, until restart (Q7); a 17th controller waits (Q8); Joey64 players 1-4 bound with standby slots (Q9); M64Plus FZ players plugged at launch (Q10); ARMSX2's fold accepted, Multitap per game by the user, an upstream "ignore extra controllers" request (Q11); a per-game RetroArch multitap table from libretro-database (Q12); YabaSanshiro 2 patch 0012 (Q13); Flycast's always-plugged ports accepted (Q14); ES-DE's best-effort session start accepted (Q15); single-player emulators player 1 only (Q16); Vita3K 1 player (Q17); every controller uses menus and hotkeys with Controller Enable off (Q18); nobody's input reaches the game while the Quick Menu is over it (Q19).
  - New design detail for Q6/Q7 (it was "pending the owner" before): `PlayerPlan` gains `Remembered`, `mRemembered` (per controller key) and `newBoot()`; §5.2 step 1 and §5.4 state the rule (hand-set: taken back even if taken, shared; automatic: only if free; consumed on use; forgotten at restart); §5.3 remembers on departure; §5.5 Automatic and hand-set lifetime; §5.8 restart vs reboot; the slots file gains `seen <player> <auto|manual> <controller key>` lines (at most 64) so a gammapad restart within one boot keeps them (§7.8); glossary rows "Manual" and new "Remembered number".
  - Status line, §0 (returning controllers, a 17th waits, and a new "What the owner decided" list in plain words), §1.2 (rows 1, 2, 3, 6, 7, 8 and a note on the decisions), §2, §5.1-§5.8, §6.3 (Q3), §6.4 (Q4: the Dolphin fallback is now "considered and not chosen"), §7.5 rule 2, §7.8, §7.9 (Q15), §8.1 (new paragraphs for Q18 and Q19), §9.2 (Q16, Q17), §10.2 (only connected controllers listed; Controller Enable off), §10.3 (hand-set description "kept until the handheld restarts", row descriptions and the picker's Automatic description mention the returning rule), §11 (Q18), §13 (Q1, Q2, Q3), §14 (Q1, Q2 with PA-28, Q18), §15.0 (`players.txt` comments and the "Remaining limit" column state each decision), §15.1.3 (the multitap table described in full: generator, what a row writes, `onceFile`, the runner; alternatives as "not chosen"), §15.3 (Q5; the Q4 fallback paragraph now "considered and not chosen"), §15.4 (Q14), §15.5 (Q11 in full), §15.6 (Q10: `allEmulatedControllersPlugged` not written), §15.7 (Q9), §15.9 (Q13), §15.10 (Q16, Q17; "Q16 asks the owner" removed), §15.12 (Q15), §16 (S4 multitap table, S9 and S15 rewritten with remembered numbers step by step, S18 Q1/Q2/Q18, S19 Q19), §17 (remembered-number cost row), §18 (rows for the identity, Dolphin Wii, the multitap table, Flycast, ARMSX2, M64Plus FZ, Joey64, YabaSanshiro 2, single-player apps and Vita3K, Controller Enable, hand-set numbers), §19 (a new bullet mapping each decision to Linux: Q6-Q8 through the shared planner, Q12, Q16, Q17, Q19 apply; Q1/Q2/Q18 have no Linux counterpart since Controller Enable is store-only there, FEATURE-GAPS C-3; Q5 when Linux ships Dolphin, FEATURE-GAPS Q-21; the Android-app decisions get PARITY or FEATURE-GAPS rows; the Linux OA entry text extended).
  - §20: T-M14 and T-M16 rewritten for the decided rules (no more "per Q6 (b) or (c)"); new T-M18 (sleep and wake) and T-M19 (memory bounds); T-G8 covers every limit-1 app and `standby=4`; T-G13 covers `seen` lines; T-N19 no longer conditional ("if Q12 (a)"); new T-N34 (Controller Enable default, Q1/Q2), T-N35 (Controller Enable off, Q18), T-N36 (identity rows gone, Q3), T-N37 (only connected controllers listed; the hand-set description).
  - §21: phase 1 (remembered numbers, T-M1..T-M19), phase 3 (restart re-read with `seen`), phase 6 (Q1, Q2, Q18, Q3; T-N34..T-N37), phase 7 (the multitap table in full), phase 9 (Q13), phase 10 (the decisions on Linux), phase 11 (release notes for the decided changes; the ARMSX2 upstream request drafted, posted on the owner's go-ahead). Total effort unchanged (37-51 days).
  - §22: the identity row reworded as decided; risks added for remembered numbers, users who keep Controller Enable off, single-player apps and Vita3K at player 1, ARMSX2's fold, Flycast's plugged ports, ES-DE timing, nobody's input during the Quick Menu, and the multitap table.
  - §24: "if Q5 is declined" replaced by the patch 0005 checks; the single-player binds and Vita3K PSTV items dropped (limit 1 makes them moot) with a note saying so; ES-DE timing and `allEmulatedControllersPlugged`'s default noted against Q15 and Q10; a multitap-table item (core device ids, option names, the `users` field) added.
  - `controller_layout_plan.md` §17 pointer updated (Vibrate button and row lights instead of "identify by press"; "owner decisions" instead of "open questions").
- **2026-12-20, review round (the single round the owner asked for, run after all 19 questions were answered).** Three review lenses (sources, owner requirements, clarity) gave 45 findings (14, 13 and 18, several overlapping); each was checked against the patched tree, BASE 0bc531e2, linux-next at 6355ac24, RetroArch 1.22.2 and upstream's autoconfig repository before acting. Fixed in the doc:
  - **Android's BACK fallback** (`Generic.kcm`: BUTTON_B and BUTTON_SELECT `fallback BACK`; `PhoneWindowManager.dispatchUnhandledKey`): a player 2's unhandled B or Select could still close a game. PhoneWindowManager now gives no BACK, HOME or MENU fallback for a key that is not player 1's (§7.5 rule 1, §11, §15.11, S23, T-P6).
  - **Nano's runner sessions** were menu context (`appHasFocus` false with Nano in front), silencing players 2..8 in Quick Resume: a live `runner:libretro`/`runner:drastic` session is now a game; Nano writes the session at the runner's start and end; the runner loop's Back and chords are player 1's (§7.5 rule 3, §8.1, §8.2, §12, §15.2, S20, T-G9, T-N4).
  - **Companion nodes and raw pads:** a player 2's Consumer Control (Share, AC Back/Home) and DualSense touchpad passed every filter. Companion nodes are now grabbed while their member is not player 1; raw gamepad nodes are a −1 class in Nano, nano-rescue and drastic-nano and false in `nanoPlayerOneKey` while gammapad runs (§2, §5.9, §8.1, §8.2, §11, S24, T-G28, T-N20, T-P3, T-R1, T-D1).
  - **The Merge key move** listed only gammapad, Nano's rows and the Toolbox: LineageParts and TvSettings `PROP_MERGE` and `NanoButtonMap.cpp:1457` added; every reader falls back to the old key until the new one is stored; gammapad copies the key itself before its first plan (§12, §13, §14, §18, T-N27).
  - **The `slots56` runner:** which program runs which step, the markers, the order (§18).
  - **RetroArch autoconfig:** only `_alt1`..`_alt9` are ever read, so the file holds the main entry plus `_alt1`..`_alt7`; the scoring sentence corrected (without the alt VID/PID it is a tie at 30, not a loss); upstream's stock Xbox 2020 profile has no menu or hotkey key; player 1's Select is pinned to 109 in `retroarch.cfg`, so the Select fix does not touch player 1 (§15.1.2, T-N14, §24, device tests).
  - **Settled from source:** LibretroRunner never calls `retro_set_controller_port_device` (§15.2, §24).
  - **View sent as KEY_BACK** is turned into Select for slots 2..16 and waiting pads only; slot 1 keeps KEY_BACK as today (§7.5 rule 1, §10.4, T-G7, T-G11).
  - **Sessions:** a session for another package ends the previous one (idle and standby slots removed), even with a game suspended (§7.9, T-G1, T-G2); gammapad acknowledges every `session` seq with a `session` line, so a launch never waits 300 ms for nothing (§7.8, T-G21).
  - **The property-wait thread** waits on the global serial and compares the watched properties' serials, with the menu-context and identify properties added, so the Quick Menu closing ungates players 2..16 at once; its cost stated (§7.2, §17, T-G21).
  - **The slots file's `pad` line:** `uniq` is its own percent-encoded token before the name (a Bluetooth uniq has colons); `session` and `p1` lines added (§7.8, T-G13).
  - **SELinux** specified (§7.8.1): two new property types so only Nano sets the commands and only gammapad the state; the slots file stays `system_data_file`.
  - **FF on a move:** a member's uploaded effects are stopped, erased and cleared on Part (§7.7, T-G27).
  - **One Trigger Keys device**, player 1's, unchanged: the per-slot Trigger Keys devices, their rename and the Settings skip changes are dropped (§2, §4, §7.2, §7.6, §11, §17, T-P1..T-P3).
  - **PhoneWindowManager** matches the slot by name and controller number (it cannot read phys), with the check order stated, the Trigger Keys before the SOURCE test (§11, T-P3); `nanoPadDeviceFor` by name (T-P1).
  - **External Controllers:** Left/Right shows a number and sends one `assign` when it settles (no idle slots on the way, no pass through Player 1); a Waiting row and the picker on a waiting pad defined; the built-in row is information only, the cursor can rest on it (one rule in §10.2 and §10.5); a hand-set row's description no longer says "if it is free" (composed descriptions); identify restored after a gammapad restart; the open screen no longer redraws every frame over a game (§5.5, §10.2-§10.5, S25, T-N24, T-N37, T-N39, T-G11 (k)).
  - **Dual Screen:** External Controllers from the touch-only Quick Menu is touch-driven, the XMB Vibrate pill is a touch target there, and identify runs during live play (§10.6, S17, T-N38).
  - **YabaSanshiro 2 patch 0012** filters only gamepad and joystick sources by descriptor, so Thimsy's injected F-keys keep reaching Yaba (§15.9, §20.6).
  - **`players.txt`:** the package variants the hotkey profiles cover (RetroArch, Dolphin MMJR, PPSSPP Gold, ES-DE Galaxy) and the system screens (TvSettings, the setup wizard, the permission controller, DocumentsUI, the package installer) added (§8.1, §8.2, §15.0, T-G8, T-G9).
  - **Controller Enable stored as "false"** (the Toolbox's form) counts as the user's Off and is kept; the Toolbox writes "1"/"0" (§6.4, §13, §14, §18, T-N34).
  - **Known limit** stated: Controller Enable turned on at runtime with Hide Source Off can give slot 1 and a raw pad the same controller number until a re-plug or restart (§6.4, §22, T-E3).
  - **A device with no built-in pad** (superseded by req 13, entry below: reduced to §5.10's defensive note): §5.2's steps written with `isFree(1, true)` for both kinds of device; the Merge toggle never moves slot 1's only member there (§5.2, §5.6, §5.10, T-M5, T-M20, T-M21).
  - **Smaller fixes:** §7.2's struct split into per-member `MemberState` and per-node `PhysicalDevice`, `builtIn` no longer listed as new, the member's flag named `rumble` (not `motor`, which `PhysicalDevice` already uses for a vibrator device); T-G7 iterates the whole player-1-only set; S21 uses the Cube's Anbernic button or the pad's Start + Select combo (the Xbox pad has no Anbernic button); S22 step 8 points to §25 instead of a removed §22 risk; the garbled history line restored; the linux-next citations corrected and marked as at 6355ac24 (the worktree has moved to f679d80e); the Dolphin Wii patch renumbered 0004 (the series holds 0001-0003); `controller_layout_plan.md`'s two stale pointers (`:265`, `:511`, outside its §17) noted for phase 11, since this round edits only this doc and that plan's §17 (which needed no change).
  - **New tests:** T-M20, T-M21, T-G27, T-G28, T-G29, T-N38, T-N39, T-P6; extended T-M5, T-G1, T-G2, T-G7, T-G8, T-G9, T-G11, T-G13, T-G21, T-E3, T-N4, T-N14, T-N20, T-N24, T-N27, T-N34, T-N37, T-P1, T-P2, T-P3, T-R1, T-D1, the Yaba patch test and the device tests.
  - **New §23.3, "Needs the owner after review":** (1) emulators' own menus, once open, can be navigated by players 2..N (req 8 against req 10 and what Android allows; recommended: read req 8 as Thimsy's and Android's menus); (2) a device with no built-in controls can lose its player 1 (nobody renumbered against "Quick Menu always reachable"; recommended and specified meanwhile: every controller may use the menus while slot 1 is empty; answered by the owner with req 13, entry below); (3) controllers gammapad does not recognise stay raw in apps that read them (recommended: a known limit, remedied by adding the controller in Gamepad Settings).
  - **Rejected:** none outright. Partly not taken: the suggestion to "renumber open non-slot gamepads into 17+" when Controller Enable turns on at runtime (EventHub cannot renumber an open device without closing it; documented as a known limit instead); the suggestion to promote the lowest-numbered player into an empty slot 1 (it renumbers a player mid-game, against req 7; offered to the owner as the alternative in §23.3 item 2); one finding's remark that `nano/NanoPadMerge.h` changed after 6355ac24 (it did not; only `NanoMenuPS3Menu.cpp` and `NanoPlatform.h` did).
  - Effort: phases 3, 4 and 5 grow by a day each; total about 40-54 days.
- **2026-12-20, owner decision "The built-in controller is always player 1." applied** (req 13 in §1.1 and §1.2; the owner's answer to §23.3's item 2, a device with no built-in controls; recorded at the end of `OWNER_DECISIONS_45.md`).
  - **Reading:** the built-in controls are always in slot 1, in Merge On and Merge Off, and can never be given another number. The "Built-in controls" row in External Controllers stays information only, now explicitly with no picker and no Left/Right, and its description says they can't be given another player. `PlayerPlan` puts the built-in member in slot 1 on every `arrive` (never remembered, never waiting), returns no change for an `assign` naming it, and moves only externals on `setMerge`; gammapad logs and ignores such an `assign`; every plan (boot, gammapad restart, Controller Enable turned on) places the built-in controls first. Checked that no text lets them leave player 1: manual reassignment, the Merge toggle, Automatic, remembered numbers, Controller Enable off and on, a gammapad restart's slots-file re-read (§0, §2, §5.1, §5.2, §5.4, §5.5, §5.6, §5.8, §7.8, §7.9, §8.1, §10.2, §10.3, §10.5, §16).
  - **Devices checked:** every profile in `mods/device-keys.json` (20) and every in-scope device of `multi_device_plan.md` §2 (47 entries) is a handheld with built-in controls; the "13 TV" GammaOS Core builds run on RK3566 handhelds. No TV box or dock-only device is supported, and the Linux port targets handhelds too. So slot 1 is never empty.
  - **Removed (made for "slot 1 can empty"):** `sys.gammaos.gamepad.p1_open` (its property-table row, its SELinux line, the system_server comment, the watched-set note), the slots file's `p1 present|none` line, `PlayerPlan::p1Open()`, `isFree(n, forExternal)`'s no-built-in branch (now `isFree(n)`, for externals), the menu-context exception in §7.5 rule 3, the reader exceptions in §8.1, §8.2 and §12, step (2) of `nanoPlayerOneKey`'s order in §11 (the steps renumbered 1-5), §5.6's no-built-in bullet, the §22 risk "a device with no built-in pad loses its only player 1", and the tests T-M20, T-M21, T-G29, T-N20 (f) and T-P3's `p1_open` step.
  - **Kept as a short defensive note (§5.10):** a profile whose built-in pad is not found (a device brought up before its profile names the pad, a driver that failed) logs one error, and the first controller takes slot 1 alone in both Merge modes; the Merge toggle moves nobody into or out of slot 1; no menu rule of its own. T-M5 rewritten for it.
  - **Added because req 13 now depends on it:** each device profile names its built-in pad by vid:pid and node name, and by phys or USB path where an external pad could share the identity (the A133P `simplepad` as 045e:02fd, the Pocket Micro's internal Xbox 360 pad, the E6 Max's USB pad) (§5.9, §5.10); a §22 risk row and a §24 item for the profiles not verified yet.
  - **Tests:** new T-M22 (the built-in member in slot 1 through every planner operation), T-L6 (Linux), a device test; T-G13, T-G18, T-G19, T-N23, T-N24 extended. Scenario S26 added. §19 states the rule on Linux (padd's built-in sources, already `kBuiltIn = 1` in linux-next's planner) and the OA entry text. §21 phases 1, 3 and 10 updated; total effort unchanged (the removed `p1_open` work offsets the per-profile built-in matching).
  - **§23:** the answer moved to §23.1 with the owner's quote; §23.3 keeps two items: (1) emulators' own menus, once open, can be navigated by players 2..N; (2) controllers gammapad does not recognise stay raw (was item 3).
- **2026-12-20, review points decided:** owner: "Go with recommended." §23.3 items 1 (emulators' own menus: req 8 covers Thimsy's and Android's menus) and 2 (unrecognised controllers: known limit, add them in Gamepad Settings) are decided; §23.3 renamed "Decided after review". Nothing is open.
