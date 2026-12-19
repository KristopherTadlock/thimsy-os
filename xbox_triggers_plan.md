# Xbox-style triggers on the built-in pad (plan, 2026-12-15)

Owner: "I want to update all the emulators" and "The universal hotkeys also need checking". Draft from a read-only audit of the Cube's configs (build 51), the repo and the emulators' sources. Nothing is implemented yet.

## Summary

Plan to make the RG Cube's gammapad virtual pad ("Xbox Wireless Controller", 045e:0b13) report its triggers only as the axes ABS_BRAKE (Android AXIS_LTRIGGER 17 / BRAKE 23) and ABS_GAS (AXIS_RTRIGGER 18 / GAS 22), with no BTN_TL2/BTN_TR2 (KEYCODE_BUTTON_L2 104 / R2 105). Four places inside Thimsy still need a press-or-release L2/R2: the hotkey chords, Nano's menus, drastic-nano and BrowserMode (mouse clicks). Each gets its own trigger-to-button step, with one shared threshold: press at 50% of the pull, release below 37.5%. That matches Linux thimsy-padd (128 and 96 of 255).

The plan stays safe because every one of these steps runs only for a device that has a trigger axis and no BTN_TL2/BTN_TR2 key bit. While gammapad still sends the keys, they do nothing. So the consumer changes and the emulator rebinds can all land first: each new binding works with or without the key. The gammapad change goes in last, as one commit that a property can switch off.

Emulator status from the four audits:
- Need a rebind and migration of existing installs: RetroArch (player 1 L2/R2 pins and the Select+L2/R2 state hotkeys), Dolphin GameCube (the L/R full-press click), Azahar (ZL/ZR after Auto-map).
- Small clean-up only: PPSSPP; SeedlessDS (a guard); YabaSanshiro 2 (seed a keymap for fresh installs only).
- Already axis-based, no change: Flycast, ARMSX2, Joey64, hakuX, M64Plus FZ, WatermelonDS, ScummVM, Vita3K.

Thimsy code to change: PhoneWindowManager hotkeys (fed by a policy-only key made from the trigger axis in InputDispatcher), Nano menus and the Quick Resume runner, drastic-nano, the Nano Button Map model and readers, the LineageParts and TvSettings remap pages, and the docs. The Linux decision is recorded so padd is changed to match.

Nothing was edited, built or run on the device for this plan. All line numbers are from the auditors' copies.

## Order

The order keeps L2/R2 working at every step: everything added before the gammapad change either works whether or not the key is present, or switches on only for a device that has a trigger axis and no key bit.

1. Step 0: collect the device state (read-only). The migration rules depend on what it finds.
2. Step 1: shared thresholds.
3. Steps 2 and 3: the trigger-to-button steps in Nano, drastic-nano and InputDispatcher/PWM. These do nothing while the virtual pad still has BTN_TL2/TR2, so they can ship and be soak-tested with no change in behaviour.
4. Step 4: Button Map model and readers. It reads the real key bits, so it shows the right picture before and after.
5. Steps 5 to 9: emulator bindings. Each new binding (RetroArch autoconfig +6/+7 then the pin clear, Dolphin `Axis 17+`, Azahar HostAxis_17/18, PPSSPP clean-up, SeedlessDS, YabaSanshiro seed) works today, because the axis already exists alongside the key. RetroArch step 5 must come before step 6, so the autoconfig exists before the pins are cleared.
6. Step 10: Settings UIs. Capture of the trigger by axis works today too.
7. Step 11: gammapad, as the last commit, with the persist.gammaos.gamepad.digital_triggers switch as the fallback.
8. Step 12: docs and the OWNER_DECISIONS entry, in the same merge.

All of this can go into one build, but it is only one build if the owner tests the first part. A safer path is two builds:
- Build A: steps 1–10. On the Cube nothing should change, except that RetroArch and Dolphin presses now come from the axis.
- Build B: step 11.

The device-wide migrations (RetroArch, Dolphin, Azahar, gammapad props) are one-time, guarded by markers, skip a running app, and keep the user's own values.

No compiles or builds without the owner's go-ahead (standing rule).

## Changes

### 0. Read the device state before any migration code is final (read-only, owner runs it or approves adb)

- Files: (no repo change) device: getprop; /data/system/gammapad per-app profiles (GamepadManager.cpp loadPerAppProfiles :1364); <card>/emulator_config/retroarch/config/**/*.cfg; com.seedlessds.app files keymap.xml + seedless_config.xml; <card>/emulator_config/vita3k/app/external/config.yml; Azahar prefs; YabaSanshiro fresh default keymap; com.dsemu.drastic present?
- Change: Collect what the l2dump did not have: `getprop | grep gammaos.gamepad` (remap_btn, btn_axis, axis_btn, combo_map, blacklist_vpad, blacklist_pass, hide_source), `getprop | grep gammaos.hotkeys`, the per-app gammapad profiles, RetroArch core and game overrides, SeedlessDS k_*/s_* and _AnalogTriggers, and the Vita3K controller-axis-binds. Also find out why the Azahar F-key sets (InputMapping_HostAxis_132/134/136/138) and WatermelonDS controller_config.json are missing, since mods/hotkeys/azahar.json and watermelonds.json should have provisioned them. Finally, the real trigger peak: `getevent -l` on the gammapad-virtual node, full pull, to check that ABS_BRAKE and ABS_GAS reach 32767. Dolphin's 90% click and the 50% press point depend on this.

- Tests: none (data collection). The results become fixtures for the migration tests in steps 6–9.

### 1. Shared trigger thresholds

- Files: new frameworks/native/services/gammapad/TriggerThreshold.h; new frameworks/base/cmds/gammaos-nano/NanoTriggerKeys.h (same numbers); InputDispatcher hook (step 3); BrowserMode.cpp :36
- Change: One definition: kTriggerPressFrac = 0.5, kTriggerReleaseFrac = 0.375. On the gammapad 0..32767 scale that is press >= 16384 and release < 12288. On Android float axes it is press >= 0.5f and release < 0.375f. This matches padd Merger.h:110-111 (128/96 of 255). AOSP modules cannot share one header across frameworks/native and frameworks/base without a new library, so keep two copies. A host test pins both to the same values. BrowserMode's TRIGGER_PRESS=16000 and TRIGGER_RELEASE=8000 move to the shared values (owner decision D3).

- Tests: gammapad/test/TriggerThreshold_test.cpp and gammaos-nano/test/unit/NanoTriggerKeys_test.cpp both assert 0.5/0.375 and the integer forms 16384/12288. An existing BrowserMode test (if any), or a new one, checks clicks at 16384 and release at 12287.

### 2. Nano and drastic-nano: trigger-to-button step (inert while the virtual pad has the key bits)

- Files: frameworks/base/cmds/gammaos-nano/NanoTriggerKeys.h (new, header-only, also included by drastic-nano); NanoMenuInput.cpp nextInputEvent :1620-1631 and openInputDevices :77-100; NanoMenu.cpp Quick Resume loop ~3615-3690; frameworks/base/cmds/drastic-nano/InputMap.cpp (EV_ABS switch :1117-1122, device open :123-145)
- Change: Each device fd is probed once at open: EVIOCGBIT(EV_KEY) for BTN_TL2/BTN_TR2, EVIOCGBIT(EV_ABS) for ABS_BRAKE/ABS_GAS, and unipolar ABS_Z/ABS_RZ (EVIOCGABS min >= 0). Store the ranges. If the fd has a trigger axis and NO trigger key bit, then an axis value crossing 50% up queues EV_KEY BTN_TL2/BTN_TR2 value 1, and falling below 37.5% queues value 0. The event goes out before the frame's SYN, through the existing mKeyReplay queue (Nano) or straight into InputMap's EV_KEY path (drastic-nano). All existing BTN_TL2/TR2 cases then work unchanged: XMB/ES-DE skip, PDF, ES-DE viewer, BIOS UI, the QR runner (RETRO_DEVICE_ID_JOYPAD_L2/R2), drastic slots 16/17 (104/105 through evdevToAndroidKeycode), hotkeyButton('fastforward', BTN_TR2), and the cheats page. The QR runner also returns the analog value for RETRO_DEVICE_INDEX_ANALOG_BUTTON L2/R2. drastic-nano also adds case ABS_BRAKE/ABS_GAS so it reads gammapad's trigger axes at all. Work happens only on trigger ABS events, so there is no per-frame cost. With gammapad off, the physical pad has the key bits, so nothing is made from the axis and nothing fires twice.

- Tests: NanoTriggerKeys_test.cpp drives a fake device with axis only through 0, 10000, 16384, 20000, 12300, 12287, 0 and expects exactly one down and one up. Then axis plus key bit: no synthetic events. Then unipolar ABS_Z 0..255: edges at 128 and 96. Then bipolar ABS_Z (the Cube right stick): ignored. Ordering: the synthetic key comes before the SYN_REPORT. NanoMenuInput: a scene test where an axis-only pad pages XMB first/last once. drastic-nano: an InputMap unit test where an axis-only pull gives swap (slot 16) once and Anbernic + R2 toggles FF.

### 3. Universal hotkeys: a policy-only L2/R2 key made from the trigger axis (inert while the device has the BUTTON_L2 key)

- Files: frameworks/native/services/inputflinger/dispatcher/InputDispatcher.cpp (Thimsy hook next to gammaosReportDroppedMotion, patch 263751-263777); new frameworks/native/services/inputflinger/dispatcher/GammaosTriggerKeys.h; frameworks/base/core/java/android/view/WindowManagerPolicyConstants.java (new POLICY_FLAG_GAMMA_TRIGGER); PhoneWindowManager.java (Thimsy hotkey blocks, patch 242361-244240); ThimsyDeviceKeys.java comboOtherButtons (~244802)
- Change: In notifyMotion, for SOURCE_JOYSTICK only, and only if the device's KeyCharacterMap/layout lacks KEYCODE_BUTTON_L2 (or R2):
- L = max(AXIS_LTRIGGER, AXIS_BRAKE), R = max(AXIS_RTRIGGER, AXIS_GAS).
- Per-deviceId state edge-detects press >= 0.5 and release < 0.375.
- On an edge, build a KeyEvent (KEYCODE_BUTTON_L2/R2, SOURCE_GAMEPAD, same deviceId and eventTime, not FLAG_INJECTED, no FLAG_WAKE). Call mPolicy.interceptKeyBeforeQueueing with policyFlags | POLICY_FLAG_GAMMA_TRIGGER, then discard it: it is never enqueued, never dispatched to any window, and never counted by gammaosReportDroppedKey (the motion is already counted).
- Skip all of this while sys.gammaos.nano.drop_input is set, or while Nano or drastic-nano is in front (they read evdev themselves).

In PWM, a POLICY_FLAG_GAMMA_TRIGGER key is fed to the existing chord, combo and Button-Map code unchanged, so persist.gammaos.hotkeys.fastforward=BUTTON_R2, rewind=BUTTON_L2 and buttonmap=BUTTON_L2 keep working. PWM keeps a small held-bitset per deviceId. nanoOtherPadButtonHeld and ThimsyDeviceKeys.comboOtherButtons consult it, because getKeyCodeState no longer knows about it. The Quick Menu (F10) and the 3 s Back hold are untouched. Cost: two float compares per joystick motion, no per-frame work. Real Xbox and PS USB pads also gain the Anbernic+L2/R2 chords.

- Tests: inputflinger/tests/GammaosTriggerKeys_test.cpp (pure edge detector): thresholds, hysteresis, per-device state, no edge for a device that has the L2 key, no edge while drop_input is set. Extend GammaosDroppedActivity_test so a trigger edge is not counted twice. A PWM unit or robolectric test (if the patch has a harness; otherwise a JVM test of the extracted Thimsy chord helper) checks: Anbernic down, then a GAMMA_TRIGGER R2 down gives fast forward once; R2 held before Anbernic does not fire; the held bitset blocks Start+Select.

### 4. Nano Button Map model, readers and hotkey rows

- Files: frameworks/base/cmds/gammaos-nano/NanoButtonMap.cpp padModelFor :380-428, settingButton :439-448, :1279; NanoButtonMapReaders.cpp (kHot loop ~24524-24540, readPpsspp defaults ~24648, readDolphin, readAzahar, readArmsx2 25040, readJoey64 25777, readHakuX 25686, kDsSeed 25313, kM64BuiltIn 25432); ps3xmb/buttonmap/pads.json; test/fixtures/buttonmap/pads/rg_cube.json; test/unit/NanoButtonMap_test.cpp, NanoButtonMapReaders_test.cpp, scenes ps2_hotkeys.json, gamecube.json, driving.json; test/buttonmap/goldens.sha256
- Change: padModelFor: read the virtual pad's real key bits through the gp state, not an assumption. When BTN_TL2/TR2 are absent, Phys::L2/R2 = Input::axis(kLTrigger,+1), axis(kBrake,+1) and evAbs(ABS_BRAKE,+1) (R side likewise), with no evKey 312/313 and no key 104/105. Also add a 'resolved by trigger' rule so key 104/105 still draws on the trigger for emulators that map that key from the axis: ARMSX2, Joey64 'k104', drastic-nano and the DS seed (Nano's step makes the key from the axis), and hakuX defaults. For RetroArch, Dolphin and Azahar, a leftover 104/105 is shown as unreachable. settingButton maps the names BUTTON_L2/BUTTON_R2 to Phys::L2/R2 directly, so the 'Anbernic + R2 Fast forward' rows and sameButton swapping survive. The RetroArch kHot loop also reads input_<hotkey>_axis through raAxis. readPpsspp defaults: Fast-forward = axis kRTrigger/kGas, Pause = kLTrigger/kBrake. readDolphin: an 'Axis 17+' token on Triggers/L counts as the digital L.

- Tests: Update NanoButtonMap_test and NanoButtonMapReaders_test so the cube pad has no TL2 key. New fixtures: RetroArch with l2/r2 _btn nul plus the Thimsy 0b13 autoconfig (+6/+7), and load/save_state_axis +6/+7; Dolphin with Triggers/L = `Axis 17+`; Azahar with HostAxis_17_GuestButton=707; PPSSPP without 10-104/10-105. Expectations: the hotkey rows are still present; a leftover RetroArch l2_btn=104 is reported as unreachable. Regenerate goldens.sha256 and review the diffs.

### 5. RetroArch: Thimsy-owned autoconfig for the virtual pad

- Files: new mods/retroarch-autoconfig/Thimsy Virtual Pad.cfg; mods/10-update-emulators.sh (install into data/data/com.retroarch.aarch64/autoconfig/android/); Nano NanoRaConfig.cpp (copy into the folder joypad_autoconfig_dir names, e.g. /storage/<card>/emulator_config/retroarch/autoconfig/, only if absent)
- Change: File content:
- input_driver = "android", input_device = "Xbox Wireless Controller", input_vendor_id = "1118", input_product_id = "2835" (name plus VID/PID scores 50; the name 'Thimsy …' sorts before 'Xbox …' on a tie).
- input_l2_axis = "+6", input_r2_axis = "+7", and NO input_l2_btn/input_r2_btn.
- l = "102", r = "103", l3 = "106", r3 = "107", start = "108", select = "109".
- Faces copied from the by-position values in mods/10-update-emulators.sh:224-248 (b = "96", a = "97", y = "99", x = "100" per the audit; verify against that script).
- D-pad: up_btn "h0up", down "h0down", left "h0left", right "h0right".
- l_x_plus_axis "+0", l_x_minus "-0", l_y_plus "+1", l_y_minus "-1", r_x_plus "+2", r_x_minus "-2", r_y_plus "+3", r_y_minus "-3", plus labels.
Never overwrite an existing file of that name. If a user-saved 'Xbox Wireless Controller.cfg' exists, log it, and check that its l2/r2 are axes.

- Tests: NanoRaConfig_test: the file is copied only when absent, into both the card folder and the app data folder. Reader test: autoconfig scoring picks the Thimsy file over the stock 2020 file.

### 6. RetroArch: player 1 pins and the state hotkeys (payload plus a one-time migration)

- Files: mods/10-update-emulators.sh (python edit next to the face-button edit, :224-248); Nano: new step in NanoHotkeys.cpp next to raComboSyncLocked (patch 37136-37323), or NanoRaConfig.cpp
- Change: For new installs, edit the payload retroarch.cfg: input_player1_l2_btn = "nul", input_player1_r2_btn = "nul" (the _axis lines stay "nul", so each pad's autoconfig decides: +6/+7 for the virtual pad, 104/105 for retrogame_joypad.cfg with gammapad off). Also input_load_state_btn = "nul" with input_load_state_axis = "+6", and input_save_state_btn = "nul" with input_save_state_axis = "+7".

For existing installs, a one-time pass guarded by persist.gammaos.triggers_v2.retroarch=1. It runs only while com.retroarch.aarch64 is not running (config_save_on_exit=true) and covers retroarch.cfg plus every <rgui_config_directory>/<core>/*.cfg override:
- input_playerN_l2_btn == "104" AND _l2_axis == "nul" → l2_btn "nul"; the same for r2 with 105.
- Any hotkey input_<name>_btn == "104" with _axis "nul" → _btn "nul", _axis "+6"; 105 → "+7".
Any other value is left alone. .rmp remaps are untouched (they use RetroPad ids). input_axis_threshold stays 0.5 unless the owner decides otherwise (D4). Order: this runs after step 5, so the autoconfig is in place before the pins are cleared. It works today too, because the autoconfig already ORs +6/+7.

- Tests: Unit test on cfg text: 104/nul becomes nul/nul; a user's 99/nul is unchanged; 104/'+8' is unchanged; hotkey 104 becomes axis +6; the second run is a no-op (marker); a running package is skipped. Fixture comparison of the payload output from 10-update-emulators.sh (a python unit test in scripts/ if present).

### 7. Dolphin GameCube and Wii pad: the digital click comes from the axis

- Files: Nano: new ini step 'replaceToken' in NanoHotkeys.cpp provision modes (~36831 wantValue), or a dedicated one-time step; NanoEmuSync (must not restore the old value); docs controller_layout_plan.md (planned GC template)
- Change: Guarded by persist.gammaos.triggers_v2.dolphin=1, and only while org.dolphinemu.dolphinemu is not running. Files: GCPadNew.ini, WiimoteNew.ini and Config/Profiles/{GCPad,Wiimote}/*.ini, in all three copies: Android/data/org.dolphinemu.dolphinemu/files/Config, /sdcard/dolphin-emu/Config and <card>/emulator_config/dolphin/Config. In sections whose Device names 'Xbox Wireless Controller' (any Android/<n>/ index), replace the whole backtick token `Button L2` with `Axis 17+` and `Button R2` with `Axis 18+`. This includes the fully qualified forms and tokens inside |, & and parentheses. Everything else is kept. Result on the owner's Cube: Triggers/L = `Axis 17+`, Triggers/R = `Axis 18+`; Triggers/L-Analog = `Axis 17+`&`Axis 23+` and R-Analog = `Axis 18+`&`Axis 22+` unchanged. Triggers/Threshold is left as is (default 90) unless the step 0 peak is short. Digital L/R then fire at 90%. This works now as well (the axis exists today), so it can land before gammapad.

- Tests: Unit tests on the owner's l2dump GCPadNew.ini: exact expected output; a qualified token `Android/1/Xbox Wireless Controller:Button L2` is rewritten; a token for another device is untouched; idempotent; Dolphin running = skipped. An emu-sync test checks the card copy wins and is not reverted.

### 8. Azahar ZL/ZR on the axes

- Files: mods/hotkeys/azahar.json (xml_prefs provision) or a Nano one-time step; NanoButtonMapReaders readAzahar
- Change: In org.azahar_emu.azahar_preferences.xml, where ZL is unbound or mapped only to key 104:
<int name="InputMapping_HostAxis_17_GuestButton" value="707"/>
<int name="InputMapping_HostAxis_17_GuestOrientation" value="0"/>
<boolean name="InputMapping_HostAxis_17_Inverted" value="false"/>
<string name="button_zl">Axis 17+</string>
<string name="InputMapping_ReverseMapping_button_zl">InputMapping_HostAxis_17</string>
ZR is the same with 18 / 708 / button_zr. Remove 707 from the InputMapping_HostAxis_104 set (708 from _105) only if it is the only entry. Never write a set under the bare InputMapping_HostAxis_17 key. Because Auto-map re-binds 104/105, Nano re-checks at each Azahar launch: if HostAxis_104 holds 707, it re-applies the step. Guarded by persist.gammaos.triggers_v2.azahar, plus the launch check. Also fix the missing F-key sets found in step 0.

- Tests: xml_prefs unit tests: a fresh prefs file gets all five keys per side; an Auto-mapped file (104→{707}) is rewritten; a user ZL on another key is untouched; a mixed 104 set keeps its other entries.

### 9. Small emulator clean-ups and guards

- Files: mods/27-controller-layout.sh :32-76 (PPSSPP payload); mods/hotkeys/ppsspp.json (optional new 'removeItems' mode); mods/hotkeys/seedlessds.json; tools/yabasanshiro2 or a Nano seed (TODO.md:83 yabahot52); optional guards for M64Plus FZ / hakuX / WatermelonDS
- Change: PPSSPP: in the payload controls.ini, Fast-forward = 10-4036,10-4044,1-62 and Pause = 10-4034,10-4046 (drop 10-105 and 10-104). For existing installs, an optional removeItems pass over [ControlMapping] in controls.ini and PSP/SYSTEM/*_ppsspp.ini removes only those two tokens from those two keys. Any other user 10-104/10-105 is rewritten to 10-4034/10-4036. Nothing is lost if this is skipped, because the axis items already exist.
SeedlessDS: provision _AnalogTriggers=true with mode ifUnset in seedless_config.xml. If k_8/k_9 = 104/105, clear them (the triggers cover them). Any s_N on 104/105 is reported in the Nano log or a toast.
YabaSanshiro 2: seed keymap_v2.json only when absent, with BUTTON_LEFT_TRIGGER -2147483631 and BUTTON_RIGHT_TRIGGER -2147483630 plus the owner's by-position faces from the .bak-20261215 work (already planned). Any keymap holding the 104/105 key codes gets the axis values.
M64Plus FZ, hakuX, WatermelonDS: no action by default. Guard rewrites only if step 0 finds user files with 104/105: M64 '5:104' → add '5:-35' (and 105 → '5:-37'); hakuX LT ["k104"] → ["a17+","k104"], RT → ["a18+","k105"]; WatermelonDS keyCode 104 → {"type":"axis","axisCode":17,"direction":"POSITIVE"}, file kept valid JSON. Joey64 keeps "k104" (a17+ is not supported). ARMSX2, Flycast, ScummVM and Vita3K: none.

- Tests: A unit test per writer. PPSSPP removeItems: tokens removed, order kept, other keys untouched. SeedlessDS ifUnset: an existing false is kept (owner decision D7). YabaSanshiro seed: only when absent. A JSON round-trip for WatermelonDS and hakuX.

### 10. Settings: remap capture and targets

- Files: packages/apps/LineageParts .../input/GamepadSettings.java (:853-1118), GamepadRemapDialogFragment.java (:51, :82-83, :104; base tree); TvSettings GamepadSettingsFragment.java (:3320-3347)
- Change: Capture: add onGenericMotionEvent. AXIS_LTRIGGER (or BRAKE) >= 0.5 captures source 312, and RTRIGGER (or GAS) captures 313. These stay valid sources because gammapad still sees the physical 312/313. Targets: replace 'LT'=0x138 and 'RT'=0x139 with 'LT (axis)' and 'RT (axis)', written as btn_axis rules X:10 and X:9. Remove 'keep button' from the btn_axis editor, or mark it ineffective. Do not offer 312/313 as axis_btn targets. GamepadTestFragment and calibration already read the axes; their 'LT' key label becomes the axis bar.

- Tests: JVM unit tests of the mapping helpers: a motion of 0.6 on AXIS_LTRIGGER gives 312; target 'LT (axis)' serialises to 'X:10'. Manual checks on the device (below).

### 11. gammapad: drop the trigger keys (the switch-over, done last)

- Files: frameworks/native/services/gammapad/GamepadManager.cpp (kDefaultButtons :55-59, createVirtualGamepadFromDiscovery :945-990, computeRequiredCodes :1599-1634, handleInputEvent :1050-1061 / :1111-1144); InputTransformer.cpp/.h (transform :255-332); BrowserMode.cpp (:36, :447-456); README.md
- Change: (a) Remove BTN_TL2/BTN_TR2 from kDefaultButtons. (b) Add a helper stripDigitalTriggers(std::set<int>& keys, const std::set<int>& axes) that erases 0x138/0x139 when the axes include ABS_BRAKE and ABS_GAS. Call it at the end of BOTH createVirtualGamepadFromDiscovery (after the blacklist) and computeRequiredCodes, so remap targets, axis_btn, combos and ACT_KEY cannot bring the bits back. (c) In handleInputEvent, pass a per-source hasAnalogTriggers flag next to setDeviceMaps/setSourceNintendo. (d) InputTransformer::transform, after the combo step and before blacklist_pass: EV_KEY 0x138/0x139 from a source with analog triggers is dropped (return false). From a source with no trigger axis, it is rewritten as EV_ABS ABS_BRAKE/ABS_GAS with value 32767 or 0 (the btn_axis keep=0 path). remap_btn and combos keep working because they run earlier. (e) A one-time prop rewrite at load, guarded by persist.gammaos.gamepad.triggers_v2=1: remap_btn X:312 becomes btn_axis X:10 (313 becomes X:9); btn_axis keep=1 drops the 4th field; axis_btn rules targeting 312/313 are removed; combo_map and per-app combos or actions that emit 312/313 are re-targeted to an axis pulse or dropped with a log line. The same rewrite applies to the per-app profile files. (f) Compatibility switch persist.gammaos.gamepad.digital_triggers (default 0 = axes only; 1 = today's behaviour). It is read only at virtual pad create (owner decision D1). Every consumer in steps 2–3 adapts by itself through the key bits. (g) BrowserMode: the shared thresholds; its mLtBtn/mRtBtn branch is kept for the switch=1 case. Toolbox reset (GammaOSToolboxFragment :227-229) does not touch the new switch or the marker.

- Tests: Extend gammapad/test/InputTransformer_test.cpp: BTN_TL2 from an analog source → dropped; from a digital-only source → ABS_BRAKE 32767, then 0; remap 312→BTN_A still fires; a combo containing 312 still fires; blacklist_pass ordering is unchanged. New GamepadManager key-set test (extract computeRequiredCodes or stripDigitalTriggers into a testable unit): discovery with 312/313 plus BRAKE/GAS yields no 0x138/0x139; an axis_btn target 312 is stripped; switch=1 keeps them. Prop-rewrite test: every rule form in (e), idempotent with the marker.

### 12. Docs, decisions and Linux parity

- Files: HOTKEYS.md (:15-16, :39, :213-214, :223); frameworks/native/services/gammapad/README.md (btn_axis keep=1, axis_btn 2:312:80:60:h example); controller_layout_plan.md; new OWNER_DECISIONS_4x entry (OA-xx 'triggers analog only'); thimsy-os-linux-wt catchup plan (padd Merger.cpp :20-24, :239-252)
- Change: Document: triggers are analog only (ABS_BRAKE/ABS_GAS = AXIS_LTRIGGER 17 / AXIS_RTRIGGER 18, plus BRAKE 23 / GAS 22). Hotkey chords and Nano menus press at a 50% pull and release below 37.5%. RetroArch Select+L2/R2 use the axis. Dolphin's digital L/R comes at 90%. Remove btn_axis keep=1 and the axis_btn→312 example. Record the rule for any future added app: it must accept the trigger axis, not only KEYCODE_BUTTON_L2/R2. Linux: record the same decision. In padd, extend triggerKeys to every source with an analog trigger, drop the digital BTN_TL2/TR2 from kStandardButtons for those sources, and use 128/96. Write the future RG Cube Linux device JSON analog-only. This is queued for the paused catch-up (wave 4+), not done now.

- Tests: padd host test when that work resumes: a source with both key and axis gives axis-only output, and the chord fires at 128.

### 12b. Owner decision 2026-12-16: a trigger held before the chord stays the game's

- Decision: a trigger already held when the Anbernic button (or the hotkey combo) goes down stays held for the game, like any other held button; only a trigger pressed during the chord is the chord's (its policy key runs the L2/R2 hotkey and the game reads 0 until it is let go below 37.5% after the chord). "Held" is the shared hysteresis: pressed at 50%, held down to 37.5%. A trigger resting short of 50% at the chord's start is not held and reads 0 for the chord. A held trigger let go below 37.5% during the chord becomes the chord's (one 0 goes out). Supersedes the first chord block, which zeroed every trigger at the chord's start.
- Android: gammapad TriggerGate.h (held_ / passThru_), its gtest cases 5, 5b-5e, 11, 11b and 12; HOTKEYS.md chord detector item 7; gammapad README.
- Linux follow-up (parity, queued for the catch-up wave 4+): thimsy-padd's chord-time trigger handling must follow the same rule when the RG Cube Linux device lands: held at the chord's start (128, held down to 96 of 255) passes through until it falls below 96; pressed during the chord is the chord's. Share the decision table if the trigger gate moves into nanoplat.

### 12c. One summon per hold of the function button (anbernic-start, build 52)

- PhoneWindowManager's press-time chords (Anbernic + Start, + the Button Map Button, + the Switch Screen Button) act at most once per hold of the function button that Nano owns (ThimsyDeviceKeys.functionHoldOwnedByNano, pressChordSummons), never while drop_input is 1 or for a key at or before sys.gammaos.nano.drop_fence_ns; a raise keeps the chord armed but used (no Quick Menu on the release). An armed press goes to Nano's menu while it is up, is swallowed while Nano is letting the keys go (drop_input or the fence), and runs its hotkey again once the menu has closed with the button still held, so the game never gets a plain L1/R1 in a chord hold and L1/R1 match gammapad's L2/R2 there (armedPress, review 2). The press chords read the hold's HOME-ness from its press (functionHoldHome), not from the armed chord. Host cases: tests/fixtures/device_keys/fn_hold.json.
- Linux follow-up: the Linux chord detector (thimsy-padd / Nano on Linux, which answers its own chords from one reader) has no two-reader race, but it must keep the same visible rules: one raise per hold, no hotkey behind a raised menu, hotkeys again (never plain presses to the game) once the menu has closed with the button still held, the summoning key and its release never reach the game.

## Found by the completeness check (to fold into the steps)

- **Missed:** Shattered Pixel Dungeon (com.shatteredpixel.shatteredpixeldungeon) is shipped by Thimsy and installed on the owner's Cube. Its default controller bindings put the triggers on its mouse clicks, and on Android it reads triggers only as key events. After the change its L2/R2 do nothing.
  - Fix: Add SPD to the plan. Options: (a) seed SPD's controller keybindings (its keybinding prefs) so the click actions sit on other buttons; (b) a per-app gammapad exception that keeps digital triggers for this package (needs per-app key bits, so in practice a second virtual device, or accept the loss); or (c) document the loss in D1. Add a device check: in SPD, R2 clicks and L2 right-clicks.

- **Missed:** Nothing in the plan stops the trigger axis reaching the game during an Anbernic + L2/R2 (or combo + L2/R2) chord. PWM consumes only the KeyEvent, and gammapad has no chord-time trigger block outside BrowserMode. The plan's device check 'The game never sees R2 during the chord' cannot pass.
  - Fix: Add a gammapad step: while the function key (KEY_F10/BTN_MODE, raw) or the hotkey combo is held, hold ABS_BRAKE/ABS_GAS at 0 on the virtual pad. Keep a trigger pulled during the chord blocked until it falls below the release threshold, as BrowserMode's mLtBlock does. This is per-event work only. Alternatively, drop the claim and record it as an owner decision.

- **Missed:** WatermelonDS's layout editor resizes the selected screen with L2/R2 key events. That is a documented owner workflow (DS layouts on the Cube and on monitors), and it breaks.
  - Fix: List it in the plan. Either accept it (resize by typing the size or with a mouse) and update ds_layouts_plan.md step 8 and T2, or add a per-app trigger-key exception. Add it to the device checks.

- **Missed:** The RetroArch one-time migration and the payload edit name only 'retroarch.cfg' plus core overrides. Nano actually launches RetroArch with a config that can be on the card (Move Emulator Files), and the existing pass edits both files.
  - Fix: Step 6: run the rewrite over the same ruleFiles set (default and launch config) and over the override folders under each config's rgui_config_directory. Step 5: put the autoconfig in the folder each config's joypad_autoconfig_dir names.

- **Missed:** A user-selectable virtual pad identity changes which axes Android sees as triggers. The plan and all the emulator migrations assume the default 045e:0b13 'Xbox Wireless Controller'.
  - Fix: Define the rule per identity. Strip BTN_TL2/TR2 only when the Android key layout chosen for the identity maps the virtual pad's trigger axes as LTRIGGER/RTRIGGER (today: 0x0b13 through Generic.kl, and 0x02fd with Z/RZ). Otherwise keep the keys, or stop offering presets whose layouts lose the triggers. Key the RetroArch autoconfig, the Dolphin Device match and the Flycast mapping file on the configured device_name/vid/pid, not on hardcoded strings. Add a device check with one non-default preset.

- **Missed:** Linux Nano needs the same trigger-to-button step. Step 12 changes only padd, and Nano on Linux reads padd's pad directly.
  - Fix: Put NanoTriggerKeys in shared nanoplat code (or record in the Linux catch-up plan that Linux Nano needs it), with the same 128/96 thresholds.

- **Missed:** ScreenMapMode has a third set of trigger thresholds that the plan does not bring in line with the shared ones.
  - Fix: Either use the shared TriggerThreshold.h in ScreenMapMode too, or record why touch mapping keeps a lighter press point.

- **Wrong in the draft:** Step 3 decides whether to make L2/R2 keys by checking whether the device's 'KeyCharacterMap/layout lacks KEYCODE_BUTTON_L2'. The virtual pad uses Generic.kl, which always maps key 312/313 to BUTTON_L2/R2, so this check never passes. The synthesis would never run and every hotkey on L2/R2 would die.
  - Fix: Decide from the device's real key bits: host the edge detector in InputReader (for example JoystickInputMapper or a Thimsy mapper, using getDeviceContext().hasScanCode(BTN_TL2)), or have InputReader record a per-device 'has L2 key' flag the dispatcher can read. Unit test: Generic.kl device without the 0x138 key bit gets edges; with the bit, none.

- **Wrong in the draft:** Step 3's hook in InputDispatcher::notifyMotion would make double edges in Dual Screen, and the synthetic KeyEvent fields as described do not satisfy PWM's fresh-press check.
  - Fix: Run the detector once per real event: after the Dual Screen re-route, or skip it when mGammaosRouted is set, or put it in InputReader as above. On a down, set downTime = eventTime; on the up, use the down's downTime. Add both cases to the GammaosTriggerKeys tests.

- **Wrong in the draft:** The step 11(e) prop migration and the step 11(d) transformer drop miss btn_axis rules whose source button is 312/313. That rule is the README's own example. It runs before the planned drop, so the physical digital L2 (at about 20% of the pull) still writes ABS_BRAKE=32767 over the analog value. The trigger keeps flapping, only now as an axis, which is the exact Oblivion symptom.
  - Fix: In the migration, delete btn_axis rules whose btn is 312/313 when the source has analog triggers. In transform(), skip a btn_axis rule for 0x138/0x139 from an analog-trigger source (do the drop before btn_axis for those two codes only, after remap_btn). Add a test: rule 312:10 plus an analog source, a key press, then no ABS_BRAKE 32767.

- **Wrong in the draft:** Step 4 says padModelFor should 'read the virtual pad's real key bits through the gp state'. The gp state has no key information: it is built only from properties, so it cannot tell whether triggers were stripped.
  - Fix: Add the new persist.gammaos.gamepad.digital_triggers switch (and the identity rule above) to GamepadState, or probe EVIOCGBIT(EV_KEY) on the gammapad-virtual node (NanoAbxy isGammapadPad already finds it). Test both states in NanoButtonMap_test.

## Device checks

- getevent -l on the gammapad-virtual node: a trigger pull shows only ABS_BRAKE/ABS_GAS, 0 → 32767 → 0, with no BTN_TL2/BTN_TR2 at about 20%. dumpsys input device 'Xbox Wireless Controller' has no BUTTON_L2/R2 key, and still has LTRIGGER/RTRIGGER/BRAKE/GAS.

- Oblivion (com.tj.oblivion): the triggers no longer flap; a partial pull acts as analog or one press as the game intends. Vita3K: the triggers are reported as SDL gamepad trigger axes (PS TV mode L2/R2 work). Check that the SDL GUID change did not lose any saved mapping.

- Hotkeys over RetroArch, PPSSPP, Dolphin, ARMSX2, Azahar and Flycast: Anbernic + R2 (a firm pull past half) toggles fast forward once per pull; Anbernic + L2 rewinds; Start+Select + R2/L2 do the same. With buttonmap=BUTTON_L2, Anbernic + L2 opens the Button Map. Holding R2, then Start+Select, does not chord. A partial pull below 37% does not repeat. The game never sees R2 during the chord.

- Owner rules: the Anbernic tap opens the Quick Menu, and the 3 s Back hold returns to Nano, both with a trigger held and released, in Dual Screen and with a monitor.

- Nano: XMB and ES-DE first/last on a half pull, once per pull; PDF viewer; ES-DE image viewer; BIOS UI; Quick Resume L2/R2 in a PS1 and a GBA game before handoff; the gamepad tester bars follow the triggers. A USB Xbox pad's triggers now also page.

- drastic-nano: L2 swaps screens and R2 toggles FF once per pull; Anbernic + R2 FF; Anbernic + L1/R1 save and load; rebinding an action to L2 in the overlay captures the trigger; the cheats page L2/R2 work.

- RetroArch: Port 1 Controls show L2/R2 on the trigger axis, and the 'configured' toast names 'Thimsy Virtual Pad'. PCSX-ReARMed/SwanStation L2/R2, mgba Turbo L/R and FBNeo Fire 7/8 press once per pull. Flycast-libretro throttle is proportional. Select + R2 saves the state and Select + L2 loads it, and the trigger alone does neither. After exiting RetroArch, retroarch.cfg still has l2/r2 _btn = nul. With gammapad switched off by reboot (never stop/start), the raw pad's 104/105 still work.

- Dolphin GC: the Triggers L/R bars move from 0 to 100%; the digital L/R light near 90%. Super Mario Sunshine R spray, F-Zero GX drift and Wind Waker L-target work, and a half pull is analog only. The card copy of GCPadNew.ini was changed and survives a Dolphin exit and a Nano emu-sync. The F2/F4/F6 hotkeys still work.

- Azahar: ZL/ZR work after Auto-map plus the re-apply (Kid Icarus Uprising / MH4U), and Controls shows Axis 17+/18+. PPSSPP: holding the right trigger fast-forwards, and the left trigger opens pause once. SeedlessDS: the triggers press L/R. YabaSanshiro 2 on the owner's Cube and on a fresh keymap: L/R on the triggers. Joey64 Z past half, M64Plus FZ Z. hakuX: partial LT/RT values, no 255 snap. ARMSX2: pressure ramps, no snap to 100%.

- Browser profile (Brave): R2 left-clicks and L2 right-clicks past half. Screen Mapper: a trigger mapped to a touch still taps. Docked and asleep: pulling R2 wakes the Cube. With the Quick Menu up, a trigger pull still prevents screen dimming.

- Settings > Gamepad: the test page bars go through the full range; calibration works; remap captures L2 from a pull; the 'LT (axis)' target produces ABS_BRAKE 32767 in getevent. The gammapad prop migration result matches the step 0 getprop snapshot.

- Button Map (Anbernic + bottom) over RetroArch, Dolphin, Flycast, PPSSPP, ARMSX2, Joey64, hakuX and drastic-nano: L2/R2 are drawn on the triggers; the hotkey rows still show 'Anbernic + R2 Fast forward' and 'Select + R2 Save state'. Nano settings: Rewind = R1 swaps correctly with Fast Forward.

- Performance: compare gammapad and system_server CPU in a trigger-heavy game against build 51 (no per-frame cost). Run nano-rescue once (10 s hold, D-pad + A).

## Decisions for the owner

- D1 Compatibility switch: keep persist.gammaos.gamepad.digital_triggers (default 0 = analog only; 1 = today's key plus axis) for apps that want L2/R2 keys, or ship analog-only with no switch? Recommended: keep it as a hidden property, not shown in the UI, and per-app later if ever needed.

- D2 Hotkey press point: chords, Nano menus and drastic-nano now press at a 50% pull (release below 37.5%), where the hardware switch used to fire at about 20%. Accept 50%/37.5% (Linux parity), or choose a lower shared value such as 30%/20%?

- D3 BrowserMode click thresholds: move from 16000/8000 to the shared 16384/12288?

- D4 RetroArch input_axis_threshold: keep 0.5 (L2/R2 at half pull), or lower it to about 0.3? A lower value also makes the left stick work as a D-pad earlier.

- D5 Dolphin GC digital L/R: keep Dolphin's 90% Triggers/Threshold (real GameCube feel), or set a lower Threshold such as 85 if the Cube's peak is short?

- D6 DocumentsUI (Files) L2/R2 page up/down: accept the loss (stock behaviour with a real Xbox pad), or add an axis-to-page handler in the GammaOS base tree?

- D7 SeedlessDS: force _AnalogTriggers=true even if the user turned it off, or only when unset? Specials on L2/R2 cannot be rebound in the app: is a notice enough?

- D8 Gammapad-off mode: leave mods/keylayout/Vendor_484b_Product_1101.kl with key 312/313 (recommended: gammapad off is not the supported mode), or remove them for full parity?

- D9 Digital-only external pads (no trigger axis): convert their BTN_TL2/TR2 into a full-scale ABS_BRAKE/ABS_GAS (recommended, Xbox-like), or pass the keys through?

- D10 Build split: two builds (consumers first, then the gammapad switch-over) or one build?

- D11 DraStic app (com.dsemu.drastic, not installed): move slots 16/17 off 104/105 automatically if it is ever installed, or just document?

## Risks

- SDL apps (Oblivion, Vita3K): removing the key bits changes InputDevice.hasKeys and SDL's Android GUID and automatic mapping. Saved SDL mappings keyed by GUID may reset. Exactly which way the SDL3 mapping goes was not confirmed from source, so test both apps.

- If the gammapad key-bit strip is done without the transformer drop (or the reverse), combo, ACT_KEY and axis_btn writes or physical keys still reach Android. Both are needed, in both builders (createVirtualGamepadFromDiscovery and computeRequiredCodes).

- Policy-only synthetic keys go through every Thimsy branch of interceptKeyBeforeQueueing (Back-held marks used, quit-hold cancel, mNanoChordKeys). They must never be enqueued, must not be counted twice as dropped activity, and must be skipped while drop_input is set or Nano is in front.

- Any trigger-to-button step that runs on a device that still has the key bits would fire twice. Each one must check the key bits per device (with gammapad off, USB pads with digital triggers).

- Emulator configs are saved on exit (RetroArch config_save_on_exit, Dolphin). A migration that runs while the app is open is lost, and a Nano emu-sync could bring old card copies back.

- Azahar's Auto-map writes 104/105 again every time the user runs it. This needs the launch-time re-check, or ZL/ZR die silently.

- If the Cube's trigger does not reach 90% after the Android mapping, the Dolphin click never fires. Check the peak in step 0.

- The user's gammapad props and per-app profiles were not in the dump. The prop rewrite must handle every 312/313 form, or remaps to 'LT' silently do nothing.

- RetroArch relies on the autoconfig after the pins are cleared. A profile updater or a user-saved 'Xbox Wireless Controller.cfg' could outscore or tie with the Thimsy profile. Check in Nano at launch.

- Button Map goldens and many fixtures change at once, so review the diffs, not only the hashes.

- Linux parity is recorded but not implemented until the catch-up resumes. Until then a Linux Cube JSON written by hand could reintroduce digital triggers.

- The YabaSanshiro 2 fresh-install default keymap is unverified, and so are the SeedlessDS, Vita3K and RetroArch override states on the owner's Cube (not in the dump).

## Per-component audit (evidence)

### Group: core

#### gammapad: virtual pad key bits and forwarding (GamepadManager.cpp, VirtualGamepad.cpp)

- l2r2_today: Both. The virtual pad ("Xbox Wireless Controller", 045e:0b13; dumpsys_input.txt device 9) advertises BTN_TL2/BTN_TR2 and ABS_BRAKE/ABS_GAS. Key bits: GamepadManager.cpp:55-59 kDefaultButtons has BTN_TL2 and BTN_TR2, and :952-953 also adds mDiscoveredKeys, which holds the physical retrogame_joypad's 312/313 (mods/keylayout/Vendor_484b_Product_1101.kl: key 312 BUTTON_L2, key 313 BUTTON_R2; axis 0x02 LTRIGGER, axis 0x05 RTRIGGER). The same happens in computeRequiredCodes() :1599-1634, which is used for the first create (:118) and for recreate (:1315-1319). Forwarding: handleInputEvent :1111-1144 writes every transformed EV_KEY to mVirtualGamepad->writeEvent. Nothing filters 0x138/0x139. VirtualGamepad.cpp:16-21 has its own fallback default set without TL2/TR2, but it is not used on the discovery path. Axes: the physical ABS_Z/RZ triggers are normalised to ABS_BRAKE(10)/ABS_GAS(9), range 0..32767 (:935-943). dumpsys shows LTRIGGER rawAxis=10 and RTRIGGER rawAxis=9, plus BRAKE and GAS.

- thimsy_sets_it: frameworks/native/services/gammapad/GamepadManager.cpp (patch patches/thimsy/0001-thimsy.patch from line 261908; full source at /aosp/gammaos/frameworks/native/services/gammapad). kDefaultButtons is at :55-59, createVirtualGamepadFromDiscovery is at :945-990, computeRequiredCodes is at :1599. The existing user knob persist.gammaos.gamepad.blacklist_vpad (:264-275) is applied only in createVirtualGamepadFromDiscovery (:965-968). It is not applied in computeRequiredCodes, and Toolbox reset clears it, so it is not a safe place for the fix.

- analog_binding: Keep ABS_BRAKE=10 (Android AXIS_LTRIGGER 17, also AXIS_BRAKE 23) and ABS_GAS=9 (AXIS_RTRIGGER 18, also AXIS_GAS 22), range 0..32767, rest 0, with no BTN_TL2/TR2 key bits. Cleanest change, all in code (not a property): (a) remove BTN_TL2/BTN_TR2 from kDefaultButtons. (b) Add one helper, e.g. stripDigitalTriggers(std::set<int>&), that erases 0x138/0x139 whenever the pad's axis set has ABS_BRAKE and ABS_GAS. Call it at the end of both createVirtualGamepadFromDiscovery (after the blacklist) and computeRequiredCodes, so every path builds the same set: discovered keys, remap targets, axis_btn targets (:946-949), combo emits, ACT_KEY targets. The input core then silently drops any 0x138/0x139 write, at no per-frame cost. (c) In InputTransformer (see the next item), stop forwarding the key event from a source that has analog triggers. For a source with digital-only triggers (a merged pad with no trigger axis), turn its BTN_TL2/TR2 into ABS_BRAKE/ABS_GAS 0/32767, as a real Xbox pad would show a fully pulled trigger. Otherwise such a pad loses L2/R2.

- digital_need: Apps do not get one. Internally, BrowserMode, ScreenMapMode, the universal hotkey chord and Nano need a digital L2/R2. They derive it from the axis with hysteresis (see their items). One shared constant pair is recommended: press at 50% (16384) and release at 37.5% (12288), matching Linux thimsy-padd kTriggerPress=128 and kTriggerRelease=96 of 255 (Merger.h:110-111).

- migration: There is nothing to migrate for the default install. The virtual device is recreated at every boot, and Android drops the KEYCODE_BUTTON_L2/R2 capability with it. No Thimsy-shipped property names 312/313. User props that target 312/313 (remap_btn, axis_btn, btn_axis keep=1, combo_map, per-app profiles) are covered in the InputTransformer item. persist.gammaos.gamepad.config_version is only a reload counter (GamepadManager.cpp:1291), not a schema version. A one-time rewrite needs its own marker property, e.g. persist.gammaos.gamepad.triggers_v2.

- risks: (1) A pad with digital-only triggers loses L2/R2 unless the transformer converts BTN_TL2 to a full axis. (2) Apps or emulators bound to KEYCODE_BUTTON_L2/R2 (104/105) stop getting L2/R2 until they are rebound. That is the whole point, and is covered by the emulator audit. (3) InputDevice.hasKeys(BUTTON_L2) becomes false. Some Java input code (e.g. SDL's) then falls back to axes, which is the goal. (4) If only the transform drop is done and not the key-bit strip, combo, ACT_KEY or axis_btn writes would still reach Android. Do both.

- device_test: On the Cube: dumpsys input should show device 'Xbox Wireless Controller' with no BUTTON_L2/R2 key events, and getevent -l on the gammapad-virtual node should show only ABS_BRAKE/ABS_GAS on trigger pulls (no BTN_TL2/BTN_TR2 at about 20%). Check that the full travel reaches 32767 and returns to 0. Oblivion (com.tj.oblivion) triggers should no longer flap. Plug in a USB pad with digital L2/R2 and check that it now produces ABS_BRAKE/GAS 0/32767. Check that a gammapad restart (stop/start is a known Cube hazard, so use a reboot) keeps the same capability set.

#### gammapad: InputTransformer rules (remap_btn, btn_axis, axis_btn, combo_map, blacklist_pass, per-app profiles)

- l2r2_today: Buttons, through user rules. InputTransformer.cpp key path :255-332: ABXY swap, then remap_btn (:283-286), then btn_axis (:288-311; keep=1 re-emits the digital key as an extra event), then per-button actions, then combos (:323-326), then blacklist_pass (:329-331). axis_btn (:140-170, processAxisButton :488-540) turns an axis into a key, e.g. the README example 2:312:80:60:h. There is no per-source notion of whether a source has analog triggers. setDeviceMaps/setSourceNintendo are set per batch in GamepadManager::handleInputEvent :1050-1061, which is the natural place to also pass a hasAnalogTriggers flag.

- thimsy_sets_it: Thimsy ships no default for these properties: grep of mods/, scripts/ and installer/ finds no remap_btn, btn_axis, axis_btn or blacklist_* defaults. They are user and app defaults set from Settings: LineageParts GamepadSettings.java:123-132, :853-962 (axis_btn), :969-1118 (btn_axis with keepButton), and GamepadRemapDialogFragment.java:51 (target 'LT'=0x138) and :82-83. TvSettings GamepadSettingsFragment.java:123-131 and :3346-3347. Toolbox reset defaults: Settings GammaOSToolboxFragment.java:227-229 ('' for axis_btn and blacklist_pass).

- analog_binding: Inside transform(), after the combo step and before blacklist_pass, add: if ev.code is BTN_TL2/BTN_TR2 and the current source has analog triggers, return false (drop). If the source has no trigger axis, rewrite the event in place as EV_ABS ABS_BRAKE/ABS_GAS with value pressed?32767:0, which is the existing btn_axis code path with keep=0. A remap_btn rule from 312 to another button keeps working because the remap runs before the drop. Combos built with 312/313 keep working because they also run first.

- digital_need: Not for apps. If a user wants a digital L2 for a specific app, the only remaining mechanism is axis_btn, which now has no key bit to land on. Hide or disallow 312/313 as targets.

- migration: One-time rewrite of the user's persist props, done by gammapad at load under a new marker (e.g. persist.gammaos.gamepad.triggers_v2=1). (a) remap_btn X:312 becomes btn_axis X:10 (and X:313 becomes X:9): the button now drives the trigger axis. (b) btn_axis rules with keep=1 drop the 4th field. (c) axis_btn rules whose target is 312/313 are removed, since the trigger is already analog. (d) combo_map and per-app combos or actions that emit 312/313 are re-targeted to an axis pulse or dropped with a log line. The settings UIs (LineageParts/TvSettings) must stop offering LT/RT as a key target and offer 'Left/Right trigger (axis)' instead. Settings key-capture dialogs (GamepadRemapDialogFragment KEYCODE_TO_EVDEV :82-83) must capture L2/R2 from MotionEvent AXIS_LTRIGGER/RTRIGGER over the threshold, because pressing L2 no longer sends KEYCODE_BUTTON_L2.

- risks: Without the rewrite, a user's remap to 'LT' and the btn_axis keep=1 option silently do nothing. Per-app profiles are on the device and must be inspected (loadPerAppProfiles, GamepadManager.cpp:1364). The owner's Cube props were not in the dump: run 'getprop | grep gammaos.gamepad' before migrating.

- device_test: On the owner's Cube, getprop persist.gammaos.gamepad.remap_btn, btn_axis, axis_btn, combo_map and blacklist_* (and the per-app profile files) to see if anything targets 312/313. After the change: remap a face button to 'Left trigger' in Settings and check that ABS_BRAKE goes to 32767 in getevent. Check that the Settings remap dialog captures L2/R2 from a trigger pull.

#### gammapad internal users: BrowserMode, MouseMode, ScreenMapMode, DockWake, RumbleRoute

- l2r2_today: BrowserMode reads both. BTN_TL2/TR2 set mLtBtn/mRtBtn (BrowserMode.cpp:447-456). The axes mLtCode=ABS_BRAKE/mRtCode=ABS_GAS (:139-141, BrowserMode.h:96) set mLtAxis/mRtAxis with hysteresis TRIGGER_PRESS=16000, TRIGGER_RELEASE=8000 (:36, :499-505). Mouse clicks use mRtBtn||mRtAxis (left click) and mLtBtn||mLtAxis (right click) (:546). Anbernic-hotkey blocking uses mLtBlock/mRtBlock, which are axis based (:229-243). MouseMode has no trigger use (grep finds none). ScreenMapMode.cpp:452-455 already turns ABS_GAS/ABS_BRAKE into internal IDs 0x139/0x138 for touch mapping. DockWake (GamepadManager.cpp:1091) and RumbleRoute isPadPress (RumbleRoute.h:45-51) read the RAW physical event before transform, so the physical BTN_TL2 still counts as a press there.

- thimsy_sets_it: frameworks/native/services/gammapad/BrowserMode.cpp (patch line 260594 onwards), ScreenMapMode.cpp (base), RumbleRoute.h (patch 262387), DockWake.h (patch 261362).

- analog_binding: There is nothing to rebind. BrowserMode already works from ABS_BRAKE/ABS_GAS with hysteresis, so dropping BTN_TL2/TR2 before processEvent leaves trigger clicks working. Recommended: move TRIGGER_PRESS/RELEASE into a shared header (e.g. gammapad/TriggerThreshold.h, reused by the hotkey and Nano synthesis) with one agreed value. Today's 16000/8000 (49%/24%) differs from Linux padd's 128/96 of 255 (50%/38%).

- digital_need: BrowserMode needs a digital state (mouse click), and it already derives it from the axis. ScreenMapMode does the same. The mLtBtn/mRtBtn branch becomes dead code for the Cube but still serves digital-only pads if the transformer does not convert them. If the transformer converts digital-only BTN_TL2 to ABS_BRAKE=32767, the BTN_TL2 case can be removed.

- migration: None. These have no persistent L2/R2 settings, except GammaScreenMapper's per-app maps, which store 0x138/0x139 as IDs. Those IDs are still produced from the axes.

- risks: If the drop happens at transform (return false), BrowserMode and ScreenMapMode see only axes, which is fine. DockWake: a trigger pull alone still wakes the dock, because the raw physical key is read before transform. On a future pad with analog-only triggers it would not, since isPadPress ignores axes (minor, same as a stick).

- device_test: In the browser profile (Brave), check that R2 still left-clicks and L2 right-clicks, from a partial pull past half. In Screen Mapper, check that a trigger mapped to a touch still taps. Docked and asleep under an app, check that pulling R2 still wakes the Cube.

#### Universal hotkeys chord detector (PhoneWindowManager + ThimsyHotkeyController + ThimsyDeviceKeys)

- l2r2_today: Buttons only, from the VIRTUAL pad. The physical pad is EVIOCGRAB'd and hidden by gammapad (GamepadManager.cpp:542, :577), so PWM.interceptKeyBeforeQueueing sees only device 9 (dumpsys shows the Anbernic button as F10 scan 68 from deviceId 9). Defaults are Anbernic+R2 = fast forward and Anbernic+L2 = rewind: nanoIsHotkeyButton/nanoHotkey compare the KeyEvent keyCode with nanoHotkeyButton('fastforward', KEYCODE_BUTTON_R2) and ('rewind', KEYCODE_BUTTON_L2) (patch lines 243146-243175). The chord path fires on a fresh gamepad-button KeyEvent while Anbernic is held (patch ~244074-244093). The combo (Start+Select) + R2/L2 path is at ~244110-244140. Both are KeyEvent-only. PWM never sees joystick MotionEvents (HOTKEYS.md:223 already notes the same limit for the D-pad hat). ThimsyDeviceKeys.comboOtherButtons includes BUTTON_L2/R2 (patch ~244802), read via getKeyCodeState: a held trigger stops Start+Select from chording. buttonMapKeycode allows BUTTON_L2/R2 as the Button Map Button (GENERIC_KL 312/313). Once BTN_TL2/TR2 are gone, all four break: FF and rewind chords, combo+L2/R2, Button Map Button = L2/R2, and a held trigger no longer blocks the combo.

- thimsy_sets_it: frameworks/base/services/core/java/com/android/server/policy/PhoneWindowManager.java (patch 242361-244240), ThimsyHotkeyController.java (patch 245030, the action dispatcher only; its drivers are F-keys or RA network commands, not L2/R2), and ThimsyDeviceKeys.java (patch 244444). Defaults come from persist.gammaos.hotkeys.fastforward=BUTTON_R2 and rewind=BUTTON_L2 (unset means the default). device_keys.json (mods/device-keys.json) names only function and Back keys, not triggers.

- analog_binding: Recommended: in Thimsy's InputDispatcher hook (frameworks/native/services/inputflinger/dispatcher/InputDispatcher.cpp, which already reads AXIS_LTRIGGER/RTRIGGER/GAS/BRAKE for dropped-activity at patch 263751-263777), add per-device trigger-key edge detection on JOYSTICK NotifyMotionArgs: max(AXIS_LTRIGGER, AXIS_BRAKE) >= 0.5 gives L2 down, < 0.375 gives L2 up, and the same for R with RTRIGGER/GAS. On an edge, call mPolicy.interceptKeyBeforeQueueing with a synthesized KeyEvent(KEYCODE_BUTTON_L2/R2, source GAMEPAD, same deviceId, a new flag e.g. POLICY_FLAG_GAMMA_TRIGGER, without FLAG_WAKE), and never enqueue it to any window. This runs on the reader thread in event order with the F10 key, so PWM's chord, combo and Button-Map code works unchanged and gets the same keycodes. It costs two float compares per joystick motion, with no per-frame work. It also gives hotkeys to real Xbox and PS pads, whose triggers are analog only. Alternative: gammapad emits edges on a private non-gamepad uinput device. That needs non-gamepad scancodes plus a custom .kl, because EventHub marks any device that maps BUTTON_L2 as GAMEPAD class (SDL would then list it as a joystick), and PWM must swallow all of it. It is more moving parts.

- digital_need: Yes, a digital L2/R2 edge for the chords. Threshold: press at 50% of travel, release below 37.5%, the same as Linux thimsy-padd (Merger.h:110-111), for parity. The real pad's digital switch fired at about 20%, so a chord now needs a firmer pull. Edges must exist only for the policy: the dispatcher drops the synthetic key, so apps never see KEYCODE_BUTTON_L2. The synthetic held state must be readable by nanoOtherPadButtonHeld (getKeyCodeState no longer knows it). Keep a small trigger-held bitset that PWM queries, or pass it in the flag.

- migration: None for settings. persist.gammaos.hotkeys.fastforward/rewind keep their keycode-name values (BUTTON_R2/BUTTON_L2). The synthesized keys reuse those names, so users' custom hotkey choices stay valid. Button Map Button = BUTTON_L2/R2 also stays valid.

- risks: (1) Synthesizing in interceptKeyBeforeQueueing reaches every Thimsy branch: Back-held-plus-another-key marks Back used, quit-hold cancel, mNanoChordKeys. That matches today's digital-L2 behaviour, but must be tested. (2) Skip synthesis while sys.gammaos.nano.drop_input is set or Nano or drastic-nano is in front. Nano reads the pad itself there. (3) The Quick Menu and the 3 s Back hold are untouched (F10 and Back are keys). (4) The keyed synthetic events must be FLAG_INJECTED-free (nanoChordKey requires non-injected) but must never go into the inbound queue. (5) A trigger held before Anbernic is pressed must not fire a hotkey on Anbernic's press: edge-only, as with keys.

- device_test: Over RetroArch, PPSSPP, Dolphin and the rest, check that Anbernic + R2 (a firm pull) toggles fast forward once per pull and that Anbernic + L2 rewinds. Check that Start+Select + R2 does the same. With persist.gammaos.hotkeys.buttonmap=BUTTON_L2, check that Anbernic + L2 opens the button map. Check that holding R2, then Start+Select, does not chord. Check that a partial pull (<37%) during a chord does not repeat. Check that the game never sees R2 during the chord and that Oblivion gets only the axis. Check that the 3 s Back hold returns to Nano and that the Anbernic tap opens the Quick Menu, with a trigger held or not.

#### Nano menus, overlay and Quick Resume runner (gammaos-nano NanoMenuInput.cpp, NanoMenuEsdeMenu.cpp, NanoMenuPdf.cpp, NanoBiosUi.cpp, NanoMenu.cpp)

- l2r2_today: Buttons (evdev BTN_TL2/BTN_TR2), read straight from /dev/input including gammapad's virtual pad (NanoMenuInput.cpp openInputDevices :77-100; NanoAbxy.h isGammapadPad tells it the virtual pad by phys 'gammapad-virtual'). Uses: XMB, NDS, Minima and ES-DE bumper skip / first and last game (NanoMenuInput.cpp:4268-4279, patch 49666-49680); ES-DE viewer first/last image (NanoMenuEsdeMenu.cpp:1497-1499); PDF first/last page (NanoMenuPdf.cpp:337-338); BIOS UI (NanoBiosUi.cpp:442); Quick Resume native libretro runner L2/R2 to RETRO_DEVICE_ID_JOYPAD_L2/R2 (NanoMenu.cpp:3657-3658, its own read loop); touch help prompts 'lt'/'rt'/'ltrt' replay a synthetic BTN_TL2/TR2 (NanoMenuInput.cpp:1587-1591, still fine). The gamepad tester already uses axes: trigFill(ABS_BRAKE, ABS_Z, BTN_TL2) (NanoMenuPS3Menu.cpp:3398-3406).

- thimsy_sets_it: frameworks/base/cmds/gammaos-nano/* (in the patch; NanoMenuInput.cpp hunks around patch 46900-49700). nano-rescue is separate (see its item).

- analog_binding: Add one evdev-level synthesizer shared by Nano and drastic-nano, e.g. gammaos-nano/NanoTriggerKeys.h. Per fd it remembers whether the device has BTN_TL2/BTN_TR2 key bits and which trigger axes it has (ABS_BRAKE/ABS_GAS, or unipolar ABS_Z/ABS_RZ with min>=0). For a device with a trigger axis and no trigger key (gammapad's pad after the change, a USB Xbox pad), an ABS_BRAKE/GAS crossing 50% gives a synthetic EV_KEY BTN_TL2/TR2 value 1, and dropping below 37.5% gives value 0. Hook it once in NanoMenu::nextInputEvent (NanoMenuInput.cpp:1620-1631) by queuing into mKeyReplay (or a per-fd pending event), so every menu switch keeps its BTN_TL2/TR2 cases. Also hook it in the Quick Resume loop (NanoMenu.cpp ~3615-3690). For the libretro runner, also feed the analog value (RETRO_DEVICE_INDEX_ANALOG / L2 analog for cores that read it) if wanted.

- digital_need: Yes. Menus need digital L2/R2 edges, using the same 50%/37.5% hysteresis as the policy and Linux. No per-frame cost: work happens only on trigger ABS events.

- migration: None. Nano has no stored L2/R2 bindings for its own menus.

- risks: Nano reads every node: with gammapad off, the physical pad has both the key and the axis, so synthesize only when the device lacks the key bit. Otherwise a pull gives two presses. The Anbernic and Back handling (KEY_F10/BTN_MODE) is untouched, so the Quick Menu stays reachable. Edges must be emitted in event order relative to the SYN frame.

- device_test: In the XMB and the ES-DE theme, check that a half pull of L2/R2 jumps to first/last once. Do the same in the PDF viewer and the ES-DE image viewer. In the BIOS UI, check the trigger action. On a Quick Resume boot, check L2/R2 in a PS1/GBA game before handoff. In the gamepad tester, check the fill bars still follow the triggers. Check that a USB Xbox pad's triggers now also page in menus.

#### Nano button map (bmap: NanoButtonMap.cpp/.h, NanoButtonMapReaders.cpp, NanoMenuButtonMap.cpp) and Nano hotkey pickers (NanoMenuPS3Menu.cpp)

- l2r2_today: Both are modelled. For the gammapad pad model (padModelFor, NanoButtonMap.cpp:380-428), a built-in pad button L2 (BTN_TL2) adds evKey(312) and Android key kL2 (104) via genericKl (:75-77, :401-402). The axes add Phys::L2 as AXIS_LTRIGGER plus evAbs ABS_BRAKE through virtualAxis (:352-354). Readers already parse axis bindings: RetroArch input_*_axis (:594-595, :495), Dolphin 'Axis N+' (:876-880), and Android L2 keycode also maps to the LTRIGGER/BRAKE axis (:1226-1227). Hotkey rows: settingButton(BUTTON_L2) resolves through m.physFor(Input::key(104)) (:439-448), so 'Anbernic + L2 Rewind' is labelled from the KEY send. The pickers offer BUTTON_L2/R2 for Fast Forward and Rewind (NanoMenuPS3Menu.cpp:9711, :9939-9940), and Button Map accepts BUTTON_L2/R2 (NanoButtonMap.cpp:1279).

- thimsy_sets_it: frameworks/base/cmds/gammaos-nano/NanoButtonMap.cpp (patch ~18700-20500), NanoMenuButtonMap.cpp:700 (hotkey defaults save=R1, load=L1, fastforward=R2, rewind=L2), NanoMenuPS3Menu.cpp:9939-9944.

- analog_binding: In padModelFor, when gp.running and the virtual pad strips triggers, do not add evKey 312/313 or key 104/105 for Phys::L2/R2. Keep Input::axis(kLTrigger,+1), axis(kBrake,+1) and evAbs(ABS_BRAKE,+1) (and the R side). An emulator still bound to the button then shows as not reaching L2, which is truthful. Change settingButton to map the names BUTTON_L2/BUTTON_R2 to Phys::L2/R2 directly (by position, as FACE_* already are) rather than via physFor(key), so hotkey rows and the duplicate rule keep working.

- digital_need: No digital L2 is needed for drawing. Hotkey settings keep the keycode names BUTTON_L2/R2 as labels for 'the left/right trigger'.

- migration: None for settings. Update the test fixtures and scenes (test/unit/NanoButtonMap_test.cpp, NanoButtonMapReaders_test.cpp, scenes/ps2_hotkeys.json, gamecube.json, driving.json) to expect L2 via axis on the virtual pad.

- risks: If settingButton is not changed, the 'Anbernic + R2 Fast forward' and 'Anbernic + L2 Rewind' rows disappear from the button map, and swapping hotkey buttons (sameButton) breaks for L2/R2. ps3xmb buttonmap/pads.json and controllers.json declare L2 entries, which must keep the axis.

- device_test: Open the button map (Anbernic + bottom) over RetroArch (after l2_axis +17), Dolphin GC (Axis 17+), Flycast (axes 17/18) and PPSSPP. Check that L2/R2 are labelled from the axis binding and that a leftover 104/105 binding is shown as unreachable. Check that the hotkey rows still list 'Anbernic + R2 Fast forward'. In Nano settings, set Rewind = R1 and check that Fast Forward and Rewind swap correctly.

#### drastic-nano input (InputMap.cpp/.h, OverlayMenu.cpp, DrasticPrefs.cpp)

- l2r2_today: Buttons from the virtual pad's evdev BTN_TL2/BTN_TR2. drastic-nano opens every /dev/input node (InputMap.cpp:123-145); the physical pad is grabbed by gammapad. Uses: st->btnL2/btnR2 (:952-953); the keymap through evdevToAndroidKeycode (104/105, DrasticPrefs.cpp:849-850). Default keymap: Screen Swap = BUTTON_L2 (104) and Fast Forward = BUTTON_R2 (105) (OverlayMenu.cpp:3691-3692). Hotkeys: hotkeyButton('fastforward', BTN_TR2) and isHotkeyButton (InputMap.cpp:567, :604, :644). Cheats page skip 104/105 (:516-517). Analog: it reads only ABS_Z/ABS_RZ (:1121-1122, :194-195), never ABS_BRAKE/ABS_GAS, so after the change it would get no L2/R2 at all from gammapad's pad.

- thimsy_sets_it: frameworks/base/cmds/drastic-nano/InputMap.cpp (patch 2870-3445), OverlayMenu.cpp:3691-3692 (defaults written into DraStic's _KeyMapConfigs_0_*).

- analog_binding: Use the same NanoTriggerKeys.h synthesizer at the top of InputMap's EV_ABS/EV_KEY loop. ABS_BRAKE/ABS_GAS (and unipolar ABS_Z/RZ) crossing 50%/37.5% on a device without BTN_TL2 key bits become an EV_KEY BTN_TL2/TR2 event, which then goes through the existing path (capture-key, keymap 104/105, hotkey chord, overlay nav). The DS has no analog trigger, so only the edges matter.

- digital_need: Yes, entirely. The DS L/R-style actions (Screen Swap, Fast Forward toggle, Anbernic + R2 FF hotkey, cheats page skip) are all digital. Use 50% press and 37.5% release for parity.

- migration: None. Users' DraStic keymaps hold Android keycodes 104/105. The synthesized BTN_TL2/TR2 still map to 104/105 through evdevToAndroidKeycode, so custom maps survive untouched.

- risks: Real key and axis from the same node (gammapad off, physical node visible) would give double presses: synthesize only when the node lacks the key bit. The capture-key rebind UI must accept the synthetic press, which it will, because it runs after synthesis.

- device_test: In a DS game in drastic-nano: L2 swaps screens and R2 toggles fast forward once per pull. Check that Anbernic + R2 toggles FF and that Anbernic + L1/R1 still save and load. Check that rebinding an action to L2 in the overlay captures the trigger. Check the cheats page with L2/R2.

#### nano-rescue (gammaos-nano/rescue/nano_rescue.cpp, NanoRescueInput.h)

- l2r2_today: None. The rescue menu reads the D-pad (buttons or hat), the left stick past half way, the face buttons and Back/Anbernic (NanoRescueInput.h:23-24; nano_rescue.cpp:795 reads only ABS_X/ABS_Y). Neither BTN_TL2/TR2 nor the trigger axes appear (grep).

- thimsy_sets_it: frameworks/base/cmds/gammaos-nano/rescue/nano_rescue.cpp (patch 190137), NanoRescueInput.h (patch 90459).

- analog_binding: None needed.

- digital_need: No.

- migration: None.

- risks: None. The 10 s recovery hold uses BACK and the function button only.

- device_test: Quick check only: rescue still opens (10 s hold) and navigates with the D-pad and A after the gammapad change.

#### Settings app pages (LineageParts GamepadSettings / GamepadTestFragment / GamepadCalibrationDialogFragment / GamepadRemapDialogFragment; TvSettings GamepadSettingsFragment; Settings GammaOSToolboxFragment)

- l2r2_today: Both. The gamepad test shows LT/RT from KEYCODE_BUTTON_L2/R2 (GamepadTestFragment.java:48-49) and from AXIS_LTRIGGER/RTRIGGER (:198-200). Calibration reads the trigger axes (GamepadCalibrationDialogFragment.java:417-423). The remap dialog offers target 'LT'=0x138 and maps captured KEYCODE_BUTTON_L2/R2 to 0x138/0x139 (GamepadRemapDialogFragment.java:51, :82-83, :104). TvSettings does the same (GamepadSettingsFragment.java:3320-3347). axis_btn and btn_axis editors (GamepadSettings.java:853-1118) can create L2/R2 button rules. Toolbox reset defaults: axis_btn='' and blacklist_pass='' (GammaOSToolboxFragment.java:227-229; TvSettings :157-159). The hotkey pickers are not here: they are in Nano (see the bmap item).

- thimsy_sets_it: packages/apps/LineageParts and TvSettings: GamepadSettings.java and GamepadSettingsFragment.java are in the patch (269237, 271881). The other fragments are in the GammaOS base tree (/aosp/gammaos/packages/apps/LineageParts/src/org/lineageos/lineageparts/input/).

- analog_binding: The gamepad test and calibration already read AXIS_LTRIGGER (17) and AXIS_RTRIGGER (18), so they work. The remap dialog needs to capture L2/R2 as a source from onGenericMotionEvent, with AXIS_LTRIGGER/RTRIGGER over 0.5 mapping to physical 312/313 (gammapad still receives 312/313 from the physical pad, so 312 as a source stays valid). As a target, offer 'LT (axis)', written as btn_axis X:10, and 'RT (axis)', written as X:9, instead of key 0x138/0x139. Remove the btn_axis 'keep button' option or label it ineffective.

- digital_need: Only for capture (picking the trigger as a remap source). Use the 0.5 threshold.

- migration: Covered by gammapad's one-time prop rewrite (InputTransformer item). The UI must not write new 312/313 targets afterwards.

- risks: Without the UI change, users can still pick LT/RT as a key target that silently does nothing. The test page loses its 'LT' key label (cosmetic), but the trigger bars still move.

- device_test: Settings > Gamepad: in the test page, check that the trigger bars move over the full range. In calibration, check that triggers calibrate. In remap, press L2 as a source and check that it is captured. Choose 'LT (axis)' as a target for a button and check ABS_BRAKE in getevent.

#### DocumentsUI gamepad shortcuts (GammaOS base, not Thimsy patch)

- l2r2_today: Buttons. SharedInputHandler.java:109-115: KEYCODE_BUTTON_L2 gives Page Up and KEYCODE_BUTTON_R2 gives Page Down in the Files app.

- thimsy_sets_it: Shipped by the GammaOS base tree (/aosp/gammaos/packages/apps/DocumentsUI/src/com/android/documentsui/SharedInputHandler.java). It is not in patches/thimsy/0001-thimsy.patch.

- analog_binding: Either accept the loss (a real Xbox pad behaves the same in stock DocumentsUI) or add an onGenericMotionEvent in the activity that turns an AXIS_LTRIGGER/RTRIGGER crossing of 0.5 into PAGE_UP/PAGE_DOWN.

- digital_need: An edge for paging, if it is kept.

- migration: None.

- risks: Low. L1/R1, X and Y shortcuts are unaffected.

- device_test: In Files, check that L2/R2 page (if implemented), or confirm that it is acceptable that they no longer do.

#### Built-in pad key layout used when gammapad is off (mods/keylayout/Vendor_484b_Product_1101.kl, mods/idc)

- l2r2_today: Both. key 312 BUTTON_L2, key 313 BUTTON_R2, axis 0x02 LTRIGGER, axis 0x05 RTRIGGER (mods/keylayout/Vendor_484b_Product_1101.kl). This applies only when gammapad is disabled or the node is not hidden (persist.gammaos.gamepad.hide_source).

- thimsy_sets_it: mods/keylayout/Vendor_484b_Product_1101.kl (Thimsy-shipped, by position).

- analog_binding: For the same behaviour with gammapad off, the two key lines could be removed so Android has no BUTTON_L2/R2 for the built-in pad. Caution: the scancodes would still arrive as KEYCODE_UNKNOWN key events. Also check that gammapad's KeyLayoutParser (which parses this .kl per device, GamepadManager.cpp rebuildGlobalMaps :626) does not need them. Gammapad reads the raw 312/313 for remap sources and DockWake.

- digital_need: No (by goal).

- migration: None (it is a system file).

- risks: Medium if changed carelessly: gammapad's per-device keyMap comes from the .kl. Dropping the lines could change gammapad's discovered or mapped codes. Lowest risk: leave the .kl as is (gammapad on is the supported mode) and document it.

- device_test: Only if changed: with gammapad stopped (by reboot with persist.gammaos.gamepad off, avoiding stop/start), check in dumpsys input that the built-in pad shows the LTRIGGER/RTRIGGER axes and that no BUTTON_L2 events come through.

#### InputDispatcher dropped-input user activity (Thimsy patch)

- l2r2_today: Axes are already counted. gammaosReportDroppedMotion reads AXIS_LTRIGGER/RTRIGGER/GAS/BRAKE with a per-device baseline (InputDispatcher.cpp, patch 263751-263777). gammaosReportDroppedKey counts key presses.

- thimsy_sets_it: frameworks/native/services/inputflinger/dispatcher/InputDispatcher.cpp, GammaosDroppedActivity.h (patch 263050, 263444).

- analog_binding: No change for activity. This is the recommended host for the policy-only trigger-key synthesis (see the Universal hotkeys item).

- digital_need: No.

- migration: None.

- risks: If trigger-key synthesis is added here, the synthetic key must not also be reported as dropped-key activity twice. The motion is already counted.

- device_test: With the Quick Menu up (drop_input), check that pulling a trigger keeps the screen from dimming, as before.

#### Linux port parity (thimsy-os-linux-wt: thimsy-padd)

- l2r2_today: Both possible. The padd virtual pad advertises BTN_TL2/BTN_TR2 in kStandardButtons (cu-padd-chords linux/src/thimsy-padd/src/core/Merger.cpp:22-24) with triggers on ABS_Z/ABS_RZ (xpad layout, isTriggerOut :20). Built-in digital triggers pass through as buttons (rk3566 RG ARC device JSONs map BTN_TL2 to BTN_TL2). A merged pad's analog trigger becomes a key only when the layout has no trigger axis: triggerKeys at kTriggerPress=128 and kTriggerRelease=96 of 255 (Merger.h:107-111, Merger.cpp:239-252). Chords use these internal trigger inputs above KEY_MAX. Mappings.cpp:85-86 and :125-126 already prefer the axis over the button (SDL mapping and RA autoconfig). There is no RG Cube device JSON on Linux yet.

- thimsy_sets_it: thimsy-os-linux-wt catch-up trees (e.g. cu-padd-chords/linux/src/thimsy-padd), not on nano-144.

- analog_binding: For parity (OA-4 shared logic), the rule is: when a source has an analog trigger, the virtual pad reports only ABS_Z/ABS_RZ (the Linux equivalent of Android's ABS_BRAKE/GAS) and no BTN_TL2/TR2. Chords take the trigger from the axis at the same 50%/37.5% thresholds. Padd already has the mechanism (triggerKeys) but applies it only to merged pads on layouts without trigger axes. Extend it to every analog-trigger source that also has digital keys, and drop the digital key.

- digital_need: Chords: yes, through padd's internal trigger input (already exists).

- migration: None today, because no Linux Cube device exists. Record the decision in OWNER_DECISIONS and the Linux catch-up plan so the Cube device JSON is written analog-only from the start.

- risks: Threshold drift: Android BrowserMode uses 16000/8000 while Linux uses 128/96. Put the constants in shared nanoplat code (or document them) so both ports match.

- device_test: Not testable on the Cube now. Re-check when the Linux Cube device JSON lands.

#### Docs: HOTKEYS.md, gammapad README.md, controller_layout_plan.md

- l2r2_today: HOTKEYS.md:15-16 lists 'Anbernic + R2 / L2, or the combo + R2 / L2'. :213-214 gives the Fast Forward and Rewind defaults R2/L2. :223 explains that the D-pad can't be a hotkey because PWM never sees the hat axis, which is now also true of triggers unless the dispatcher synthesis is added. gammapad README.md documents btn_axis keep=1 ('still sending L2/R2 as buttons') and the axis_btn example 2:312:80:60:h.

- thimsy_sets_it: HOTKEYS.md (repo root); frameworks/native/services/gammapad/README.md (patch 262326).

- analog_binding: Document that triggers are analog only (ABS_BRAKE/ABS_GAS, AXIS_LTRIGGER 17 / AXIS_RTRIGGER 18), and that hotkey chords use a pull past 50% (release below 37.5%). Remove or annotate btn_axis keep=1 and the axis_btn to 312/313 example.

- digital_need: n/a

- migration: n/a

- risks: Stale docs would lead users to set L2/R2 key bindings in emulators that never fire.

- device_test: n/a

### Group: retroarch

#### RetroArch retroarch.cfg player 1 L2/R2 binds (com.retroarch.aarch64)

- l2r2_today: BOTH, from two places. (1) Pinned digital buttons in the owner's retroarch.cfg: input_player1_l2_btn = "104" (l2dump/retroarch.cfg:1496) and input_player1_r2_btn = "105" (:1529), with input_player1_l2_axis/r2_axis = "nul". (2) Because the player axis fields are nul, RetroArch fills them from the autoconfig of the pad at joypad index 0. For gammapad's 045e:0b13 that is 'Xbox Wireless Controller 2020.cfg' (VID/PID 1118/2835, score 30: the name 'Xbox Wireless Controller 4416' does not match). It has input_l2_axis = "+6" and input_r2_axis = "+7" (l2dump/ra_autoconfig/Xbox Wireless Controller 2020.cfg). RetroArch v1.22.2 android_joypad.c android_joypad_state() ORs the two: button 104 pressed, OR the axis above input_axis_threshold. That threshold is 0.5 (retroarch.cfg:200). So today RetroArch takes L2 from BTN_TL2 at about 20% of the pull and from LTRIGGER at 50%. Digital RetroArch input does not flap because of the OR, but the press point is the button's.

- thimsy_sets_it: Thimsy does not write the L2/R2 binds. retroarch.cfg comes from the base payload (/system/etc/retroarch.tar.zst, sdcard/Android/data/com.retroarch.aarch64/files/retroarch.cfg). mods/10-update-emulators.sh:224-248 rewrites only the four face-button binds (a/b/x/y _btn) in that file and in data/data/com.retroarch.aarch64/autoconfig/android/retrogame_joypad.cfg. NanoRaConfig.cpp (patch 88736+) only sets folder keys (joypad_autoconfig_dir, input_remapping_directory, ...). It writes no binds. mods/hotkeys/retroarch.json provisions only keyboard keys (f2/f4/space/r/pageup/pagedown). button_map_overlay_plan.md:225 records that the player 1 binds are pinned and the l2/r2 axes are nul.

- analog_binding: RetroArch Android axis syntax is '+N'/'-N', where N indexes android->analog_state[port][N]. RetroArch v1.22.2 input/drivers/android_input.c:543-550 fills 0=AXIS_X, 1=Y, 2=Z, 3=RZ, 6=AXIS_LTRIGGER(17), 7=AXIS_RTRIGGER(18), 8=AXIS_BRAKE(23), 9=AXIS_GAS(22). The enum is at :132-135, and slots 4 and 5 are unused. android_joypad_axis_state() returns only the positive half for '+N'. The dumpsys shows the virtual pad's LTRIGGER (rawAxis 10 = ABS_BRAKE) and RTRIGGER (rawAxis 9 = ABS_GAS) at 0..1, with BRAKE and GAS as Android's duplicate ranges. So '+6'/'+7' and '+8'/'+9' both read the triggers. Use '+6'/'+7' to match the stock Xbox 2020 profile. (The Retroid/Xbox One S profiles use +8/+9 for pads that report only BRAKE/GAS.) Recommended bind: input_player1_l2_btn = "nul", input_player1_l2_axis = "nul", input_player1_r2_btn = "nul", input_player1_r2_axis = "nul" in retroarch.cfg. RetroArch then takes the binds from the pad's autoconfig: +6/+7 for 045e:0b13, and 104/105 for retrogame_joypad.cfg when gammapad is off. If the owner prefers pins: input_player1_l2_axis = "+6" and input_player1_r2_axis = "+7" with both _btn = "nul". That pins the axes for any pad at index 0, including the raw pad with gammapad off, so the autoconfig route is safer.

- digital_need: Yes. Most cores read RetroPad L2/R2 as digital (SNES-less systems, PS1 digital pad, Saturn, arcade Fire 7/8, mgba Turbo L/R, gpsp R2 fast-forward). RetroArch makes a digital press from an axis bind by itself: abs(axis)/0x8000 > input_axis_threshold (android_joypad.c android_joypad_state; input_driver.c:811-835). There is no per-bind threshold syntax. The only knob is the global input_axis_threshold (0.5 now). It also drives analog-dpad-mode and stick-to-digital, so lowering it to about 0.2 to match today's BTN_TL2 point also makes the left stick as D-pad trigger earlier. Recommend keeping 0.5 unless the owner wants the earlier press. A 0.25-0.3 value is a reasonable compromise to test on the Cube.

- migration: A one-time, marker-guarded Nano pass that edits retroarch.cfg only while RetroArch is not running. Model it on NanoHotkeys raComboSyncLocked (patch 37136-37323: skips running packages, keeps user values, uses a persist marker prop). Reason: config_save_on_exit = "true" (retroarch.cfg:103), so RetroArch rewrites the file when it exits. Rules for each of retroarch.cfg and every core/folder/game override (<rgui_config_directory>/<library_name>/*.cfg): if input_playerN_l2_btn is "104" and input_playerN_l2_axis is "nul", set the _btn to "nul" (and 105 to nul for r2). Any other value is the user's own and is left alone. Remaps (.rmp) map RetroPad id to RetroPad id, not physical codes, so they need no change. The dump's ra_remaps is empty. Shipped overrides contain no input_ keys (button_map_overlay_plan.md). Also change the image payload in mods/10-update-emulators.sh next to the face-button python, so new installs ship with l2/r2 _btn nul.

- risks: (a) If RetroArch's controller-profile updater replaces or removes 'Xbox Wireless Controller 2020.cfg', or a different profile outscores it, L2/R2 vanish with btn nul. Mitigation: ship a Thimsy-owned autoconfig (see the next item). (b) The press point moves from about 20% of the pull to input_axis_threshold (50%), about 10 ms later on a 45 ms pull. (c) Gammapad off (raw retrogame_joypad, 484b:1101) must keep 104/105. That works only if the player pins are nul, not pinned axes. (d) RetroArch must not be running during the edit, or its exit save restores the old binds. (e) Players 2-5 normally have nul binds, so external pads use their own autoconfig. No change there. (f) No per-frame cost: the axis is already polled every frame today.

- device_test: With the new gammapad (no BTN_TL2/TR2) on the owner's Cube: open RetroArch > Settings > Input > Port 1 Controls and check that L2/R2 show the trigger axis (autoconfig). Use Input > ... test or a core: SNES9x has no L2, so use PCSX-ReARMed or SwanStation digital pad (L2/R2 menu nav in a game), mgba Turbo L/R, and FBNeo Fire 7/8 on a 6-button game. Check one press per pull with no double or flap, and note the press point. Repeat with gammapad off (raw pad) to confirm 104/105 still work. Exit RetroArch and confirm retroarch.cfg kept the l2/r2 _btn = nul.

#### RetroArch autoconfig for the gammapad virtual pad (Xbox Wireless Controller 045e:0b13)

- l2r2_today: Axes. The pad is matched to the stock 'Xbox Wireless Controller 2020.cfg' (input_vendor_id 1118, input_product_id 2835, score 30). It has input_l2_axis "+6" and input_r2_axis "+7", no l2/r2 _btn, and select = "4" (KEYCODE_BACK), which the player pin 109 hides. 'Retroid_Pocket_5_Xbox.cfg', 'Xbox One S Wireless Controller.cfg' and 'Xbox One Wireless Controller.cfg' all have input_device "Xbox Wireless Controller" (+20 by name only), so they lose to the 2020 file's +30. They use +8/+9 or +2/+3, which would be wrong if one of them ever won. The profiles live on the card: joypad_autoconfig_dir = /storage/00000000-0000-0000-0000-000000000001/emulator_config/retroarch/autoconfig (retroarch.cfg:2901). Nano's reader falls back to /data/user/0/com.retroarch.aarch64/autoconfig.

- thimsy_sets_it: Thimsy ships none for 045e:0b13. It ships only retrogame_joypad.cfg (data/data/com.retroarch.aarch64/autoconfig/android/, edited by mods/10-update-emulators.sh:227-248). The 2020 profile is RetroArch's stock autoconfig pack.

- analog_binding: Recommended: ship a Thimsy-owned profile in autoconfig/android/, for example 'Thimsy_Virtual_Pad.cfg', with input_driver = "android", input_device = "Xbox Wireless Controller", input_vendor_id = "1118" and input_product_id = "2835". Name plus VID/PID scores 50 and beats any stock file (task_autodetect.c scoring, as button_map_overlay_plan.md §3.1 item 3 and NanoButtonMapReaders raAutoconfig describe). Contents: input_l2_axis = "+6", input_r2_axis = "+7", no input_l2_btn/r2_btn, by-position faces b=96 a=97 y=99 x=100, l/r 102/103, l3/r3 106/107, start 108, select 109, D-pad h0*, sticks ±0/±1 and ±2/±3 (RetroArch's right stick is Z/RZ), plus labels. The file must reach the folder joypad_autoconfig_dir names: on this install that is the card folder, otherwise the app's data folder. Seed both, or let Nano write it where the cfg points.

- digital_need: Same as retroarch.cfg: digital comes from input_axis_threshold. No threshold syntax exists in autoconfig files.

- migration: Add the file without overwriting a user-edited file with the same name. RetroArch never writes into autoconfig unless the user saves a profile, and a saved profile is named after the device ('Xbox Wireless Controller.cfg'). If such a user-saved file exists, leave it and log it. It scores 50 too, and on a tie the earlier sorted name wins, so a user-saved profile could win. Nano should check that its l2/r2 entries are axes.

- risks: RetroArch's Online Updater 'Update Controller Profiles' replaces the stock files but not an extra file. Two files at score 50 tie and the first wins, so name the file to sort deterministically. The input_device string must be exactly what Android reports ('Xbox Wireless Controller', dumpsys Device 9). If gammapad's uinput name or PID changes, the profile stops matching.

- device_test: Launch RetroArch and check the 'configured' toast names the Thimsy profile (notification_show_autoconfig is true). In Nano's Button Map overlay, check 'Pad profile:' names it and L2/R2 show the trigger. Run the Settings > Input port 1 bind display.

#### RetroArch hotkeys bound to L2/R2 (Select + L2 load state, Select + R2 save state)

- l2r2_today: Buttons: input_load_state_btn = "104" (retroarch.cfg:299) and input_save_state_btn = "105" (:2823), with input_enable_hotkey_btn = "109" (Select, :258). input_load_state = "f4" is the keyboard key Nano's hotkey profile uses. HOTKEYS.md:39 documents 'Select stays RetroArch's own hotkey button (Select + L2 / R2 / R1 / A)'. With no BTN_TL2/TR2 these two hotkeys die.

- thimsy_sets_it: Base payload retroarch.cfg. Thimsy keeps them and documents them in HOTKEYS.md:39. mods/hotkeys/retroarch.json:14-27 adds only the keyboard keys (f2, f4, space, r, pageup, pagedown).

- analog_binding: RetroArch hotkeys accept axis binds. input_driver.c:4630-4650 (v1.22.2) checks joykey, then joyaxis against input_axis_threshold for meta binds. Set input_load_state_btn = "nul" with input_load_state_axis = "+6", and input_save_state_btn = "nul" with input_save_state_axis = "+7".

- digital_need: Digital, from the axis threshold (0.5), with Select held as the enable key.

- migration: Same marker-guarded pass, RetroArch not running. For every hotkey key input_<name>_btn that is "104" with input_<name>_axis "nul", move it to _axis "+6" and set _btn "nul". Do the same for 105 to "+7". Leave any other user value. Apply it to the image payload's retroarch.cfg too.

- risks: Nano's Button Map reader lists RetroArch hotkeys only from *_btn keys (NanoButtonMapReaders.cpp: kHot loop, patch about 24524-24540, raButton only). After the move, the overlay would drop 'Save state' and 'Load state' unless the reader also reads input_<hotkey>_axis through raAxis. The Select + L2/R2 chord also depends on the hotkey-enable timing, so it needs a check that holding Select and pulling the trigger fires once.

- device_test: In a RetroArch game, hold Select and pull R2: the state is saved. Hold Select and pull L2: the state is loaded. Check that each fires once per pull and that the trigger alone, without Select, does not fire them. Check that the Button Map overlay still lists both hotkeys.

#### Analog-trigger cores in RetroArch (RETRO_DEVICE_INDEX_ANALOG_BUTTON users: PS1 DualShock/Analog in SwanStation/PCSX-ReARMed/Beetle, Flycast DC LT/RT, Saturn 3D pad, Dolphin-libretro if added)

- l2r2_today: Already analog via the autoconfig axis. input_joypad_analog_button() (input_driver.c:920-958) uses bind->joyaxis, or auto_binds[ident].joyaxis when the player axis is AXIS_NONE. It returns the axis value, and falls back to 0x7fff from the button only when the axis reads 0. input_analog_deadzone is "0.000000" (retroarch.cfg:190), so normal_mag stays 0 and the plain axis value is returned. Flycast DC LT/RT and the DualShock analog mode therefore get the proportional trigger today.

- thimsy_sets_it: user/app default (the cores' device type comes from .rmp or core options. None ships for L2/R2.)

- analog_binding: Nothing extra: +6/+7 from the autoconfig (or the player pin) serves both analog and digital queries.

- digital_need: Cores that read the digital L2 in analog mode get it from the threshold (see the first item).

- migration: None.

- risks: Before the change, a released-but-held BTN_TL2 could make the analog value 0x7fff when the axis read 0 (input_joypad_analog_button fallback). After it there is no such jump. This is better behaviour, not worse.

- device_test: Flycast (libretro) Crazy Taxi or a DC racer: check the throttle is proportional. A PS1 analog game in SwanStation with Analog/DualShock device: L2/R2 still register.

#### Nano Button Map reader for RetroArch (NanoButtonMapReaders.cpp) and arcade remaps (NanoArcadeRemap / mod 51)

- l2r2_today: The reader resolves each RetroPad id as in RetroArch: player _btn, else the autoconfig _btn, plus player _axis, else the autoconfig _axis. raAxis maps +6/+7/+8/+9 to LTRIGGER/RTRIGGER/BRAKE/GAS (patch about 23980-23987, 24329-24333). So L2/R2 already show the trigger axis for the virtual pad. Hotkeys are read from *_btn only (patch about 24524-24540). Arcade remaps write .rmp files of RetroPad ids (input_player1_btn_l2 = id), with no physical codes, and the patch has no l2_btn outside test fixtures.

- thimsy_sets_it: patches/thimsy/0001-thimsy.patch: NanoButtonMapReaders.cpp (diff at 23480), NanoArcadeRemap.cpp (6840). Test fixtures carry input_player1_l2_btn = "104" and input_load_state_btn = "104" (patch about 199910-200530), plus the linux-wt fixtures with the Xbox 2020 profile.

- analog_binding: Reader: extend the kHot loop to also read input_<hotkey>_axis with raAxis, so Select + L2/R2 still show. Add fixtures with l2/r2 _btn nul and the Thimsy 0b13 profile (+6/+7) and update the goldens. No change for the remaps.

- digital_need: n/a (display only).

- migration: Code change plus fixture and golden update. No user data.

- risks: Without the hotkey-axis read, the overlay silently drops two hotkeys. The buttonmap golden test needs new goldens.

- device_test: Open the Button Map overlay on a RetroArch game. Check L2/R2 show the triggers and 'Save state'/'Load state' show Select + R2/L2.

#### Thimsy system hotkeys that reach RetroArch (Anbernic + L2 rewind, Anbernic + R2 fast-forward; mods/hotkeys/retroarch.json actions)

- l2r2_today: Buttons. HOTKEYS.md:15-16 and :213-214 (persist.gammaos.hotkeys.fastforward = R2, rewind = L2) resolve key presses in PhoneWindowManager. They need KEYCODE_BUTTON_L2/R2 key events, and hotkey rows can be set to L2/R2 (HOTKEYS.md:223-225). The RetroArch side receives keyboard keys only (space, r).

- thimsy_sets_it: mods/hotkeys/retroarch.json:7-27 (keyboard actions), mods/55-hotkeys.sh, and Nano's hotkey settings (persist.gammaos.hotkeys.*).

- analog_binding: Not a RetroArch bind. Once the virtual pad drops BTN_TL2/TR2, gammapad or the hotkey detector must recognise a trigger 'press' from the axis (ABS_BRAKE/ABS_GAS over a threshold) inside the Anbernic/combo chord. That belongs to the gammapad audit item. RetroArch's keyboard binds stay unchanged.

- digital_need: Yes. The chord detector needs a digital L2/R2 made from the axis with a threshold and hysteresis (for example press above 0.3, release below 0.2), done in gammapad on its own event path with no per-frame cost.

- migration: None in RetroArch files.

- risks: If gammapad drops the keys without such a detector, the Anbernic + L2/R2 rewind/fast-forward, and any user hotkey row set to L2/R2 (including the Button Map, Disc Swap and Switch Screen buttons), stop working in every app. The Quick Menu and 3 s Back are unaffected only if they do not use L2/R2.

- device_test: In RetroArch, Anbernic + R2 toggles fast-forward and Anbernic + L2 toggles rewind, once per pull. A hotkey row set to L2 still fires.

### Group: standalone_a

#### Dolphin (GameCube: GCPadNew.ini; Wii: WiimoteNew.ini; Hotkeys.ini; Profiles)

- l2r2_today: Both, on the owner's Cube. l2dump/dolphin/GCPadNew.ini [GCPad1] (Device = Android/1/Xbox Wireless Controller) has: Triggers/L = `Button L2` and Triggers/R = `Button R2` (digital keycodes 104/105); Triggers/L-Analog = `Axis 17+`&`Axis 23+` and Triggers/R-Analog = `Axis 18+`&`Axis 22+` (analog; Dolphin's '&' is std::min, so with LTRIGGER and BRAKE always equal the result is just the trigger value). GCPad2-4 have only Device lines. WiimoteNew.ini [Wiimote1] has only IMU, Rumble and Extension = Nunchuk, with no button binds at all, so Wii/Classic ZL/ZR do not use L2/R2. Hotkeys.ini uses only `Android/0/Virtual:F2/F4/F6`. emu_config_lists/dolphin.txt shows no Config/Profiles folder, so no per-game pad profiles. These binds are the owner's own: they were made with Dolphin's detect, which joins inputs that arrive together with '&' and which caught the 20% digital L2 first. They are not Thimsy defaults: Dolphin on Android binds no pad buttons (upstream GCPadEmu.cpp LoadDefaults #ifdef ANDROID sets only Rumble and the Triforce coin), and controller_layout_plan.md:198 says the same ('no pad binds at all').

- thimsy_sets_it: Only the hotkeys: mods/hotkeys/dolphin.json:14-35 provisions [Hotkeys] F2/F4/F6 into Android/data/org.dolphinemu.dolphinemu/files/Config/Hotkeys.ini and dolphin-emu/Config/Hotkeys.ini. mods/45-dolphin-malisx2.sh writes only GFX.ini and Dolphin.ini. Thimsy writes no GCPadNew.ini or WiimoteNew.ini. A GameCube template is planned but not built (controller_layout_plan.md:519,560,590). Nano only reads these files for the Button Map overlay: patch 0001-thimsy.patch, NanoButtonMapReaders.cpp, readDolphin/dolphinInput/dolphinExpr around patch lines 24680-24800. kNames maps 'Button L2'->104 and 'Button R2'->105. An expression with & ! ( ) + * ^ outside the backticks is shown as 'advanced'.

- analog_binding: Android axis numbers as Dolphin's Android backend names them: Axis 17 = AXIS_LTRIGGER, 18 = RTRIGGER, 22 = GAS, 23 = BRAKE (dumpsys_input.txt lines 357-360 shows all four on the Xbox Wireless Controller, range 0..1, flat 0). Recommended binds:
Triggers/L-Analog = `Axis 17+`
Triggers/R-Analog = `Axis 18+`
The existing `Axis 17+`&`Axis 23+` also works and can stay. Add `Axis 17+`|`Axis 23+` (max) only if some pad reports just one of the pair.

- digital_need: Yes. The GameCube L/R full-press click is a separate digital bit: Super Mario Sunshine, F-Zero GX, Wind Waker L-target, and Melee shield and L-cancel use it. Upstream MixedTriggers.cpp GetState sets the digital bit ONLY from the digital control (index 0/1). When button_value >= Threshold it sets the bit and forces analog to 1.0. An analog value alone never sets it. So leaving Triggers/L empty LOSES the click. Bind the digital input to the axis:
Triggers/L = `Axis 17+`
Triggers/R = `Axis 18+`
The click then fires at the group's 'Threshold' setting, default 90% (range 1-100, ini key Triggers/Threshold; the key name is to be confirmed in a Dolphin-written ini). An explicit alternative is Triggers/L = `Axis 17+` > 0.9. Dolphin's ExpressionParser supports TOK_GTHAN and numeric literals, and the result 1.0/0.0 passes any threshold. But Nano's dolphinExpr would show that form as 'advanced', so the plain axis plus Threshold is preferred. Hotkeys need no L2/R2 (F keys).

- migration: Thimsy has no rule format that rewrites one token inside a Dolphin expression. NanoHotkeys provision modes are add/append/ifUnset/set only (patch ~line 36831, wantValue). Needed: a one-time, marker-guarded Nano step, or a new ini mode such as 'replaceToken'. For every [GCPad1-4] section whose Device names the built-in pad (Android/<n>/Xbox Wireless Controller), and only for values that reference it, replace the whole quoted token `Button L2` with `Axis 17+` and `Button R2` with `Axis 18+`. This applies whether it stands alone or sits inside |, & or a full qualifier `Android/<n>/Xbox Wireless Controller:Button L2`. Leave every other key and expression untouched, which keeps the user's customisations. Apply the same to WiimoteNew.ini (Classic ZL/ZR, Nunchuk) and Config/Profiles/GCPad|Wiimote/*.ini if present. Run it on all three places readDolphin/readMovedAppFile resolves: Android/data/org.dolphinemu.dolphinemu/files/Config, /sdcard/dolphin-emu/Config, and the card's emulator_config/dolphin/Config reached through the Move Emulator Files link (the owner's live copy is the card one, per emu_config_lists/dolphin.txt). Do not run it while Dolphin is running, or Dolphin's save on exit overwrites it. The Nano emu-sync between card and app copy must not bring the old value back. Leave Triggers/Threshold alone unless missing (default 90). The owner's file after migration: Triggers/L = `Axis 17+`, Triggers/R = `Axis 18+`, the Analog lines unchanged. Ship the same text in a future GC template. Linux parity: SDL already gives triggers as axes there, so the Linux Dolphin config uses the axis (the shared decision is 'L/R digital = trigger past threshold').

- risks: (1) Missing the digital rewrite silently breaks GC L/R click games while analog still works, which is easy to miss in a quick test. (2) Device index: the Device line is Android/1/...; a qualified token with a different index must still be matched by name. (3) If the Cube's trigger does not reach 90% of 32767 after the Android mapping, the click never fires. The dump shows max=1.0, but check the real peak; if short, lower Triggers/Threshold, e.g. 85. (4) Nano Button Map: dolphinInput handles 'Axis 17+' fine. A threshold expression would show as 'advanced'. Update the fixtures (patch 199172-199250 use `Button L2`) and add an axis fixture. (5) Dolphin's in-app 'Detect' would now catch only the axis, which is good. A user who re-maps by hand after the change gets axis binds automatically. (6) No per-frame cost: Dolphin already polls the axes.

- device_test: After migration, with no 104/105 coming from gammapad (getevent shows no BTN_TL2/TR2): in Dolphin > GameCube Input > Triggers, the L/R bars move smoothly 0..100% and the 'L'/'R' digital indicators light only near full pull (about 90%). In Super Mario Sunshine (full-press R sprays while running/standing) or F-Zero GX (full L/R drift) the click works. Wind Waker L-target holds. A half pull gives analog without the click. Check the card copy (emulator_config/dolphin/Config/GCPadNew.ini) is the one changed and survives a Dolphin exit and a Nano emu-sync. Dolphin hotkeys F2/F4/F6 still work. The Button Map overlay shows L/R on the triggers.

#### PPSSPP (controls.ini ControlMapping, incl. per-game <ID>_ppsspp.ini)

- l2r2_today: Both, but only for hotkeys; the PSP itself has no L2/R2 (PSP L/R = 10-102/10-103 = L1/R1). l2dump/ppsspp_controls.ini has 'Fast-forward = 10-4036,10-105,10-4044,1-136,0-136' and 'Pause = 10-4034,10-104,10-4046,0-4'. PPSSPP axis codes are 4000 + axis*2 + (negative ? 1 : 0), so 4036 = axis 18+ (RTRIGGER), 4044 = 22+ (GAS), 4034 = 17+ (LTRIGGER), 4046 = 23+ (BRAKE); 10 = pad device. 10-105/10-104 are R2/L2 keycodes. These come from PPSSPP's OWN defaults, not Thimsy's extras: upstream Core/KeyMapDefaults.cpp defaultPadMapAndroid has FASTFORWARD on NKCODE_BUTTON_R2 plus RTRIGGER/GAS axes and PAUSE on NKCODE_BUTTON_L2 plus LTRIGGER/BRAKE axes. defaultAndroidXboxControllerMap has only the axes. The GammaOS payload's controls.ini, mirrored by Nano test fixture ppsspp/shipped (patch ~199717-199744), has 'Fast-forward = 10-4036,10-105,1-62' and 'Pause = 10-4034,10-104'. Thimsy's own additions are only 1-132/0-132, 1-134/0-134, 1-136/0-136, 1-137/0-137 (F keys from the virtual keyboard).

- thimsy_sets_it: mods/hotkeys/ppsspp.json:26-38 (ini append into ${sdcard}/PSP/SYSTEM/controls.ini [ControlMapping]: Save State, Load State, Fast-forward 1-136,0-136, Rewind 1-137,0-137) and :15-25 (ppsspp.ini [Graphics] ExternalDisplay). mods/27-controller-layout.sh:32-76 rewrites only the four face buttons in the payload's sdcard/PSP/SYSTEM/controls.ini and leaves the 104/105 binds as shipped. Nano's Button Map reader readPpsspp (patch ~24600-24680) shows the defaults branch as Fast forward = key R2 and Pause = key L2 (patch ~24648-24649: Input::key(akey::kR2)/kL2).

- analog_binding: Already present: Fast-forward 10-4036 (RTRIGGER+) and 10-4044 (GAS+); Pause 10-4034 (LTRIGGER+) and 10-4046 (BRAKE+). The format is <device>-<code>, with codes 4000 + 2*axis for +, +1 for -. Nothing new is needed.

- digital_need: No emulated-PSP need. The only L2/R2 users are PPSSPP's Pause (left trigger opens the pause menu) and hold-Fast-forward (right trigger). They already fire from the axis binds through PPSSPP's own trigger-to-button threshold (believed to be a Control setting, analog trigger threshold, default about 0.75; to confirm in PPSSPP 2.0's Control settings). Thimsy's universal fast forward uses F6 (1-136), which is unaffected.

- migration: Functionally nothing breaks: once gammapad stops sending 104/105, the 10-104/10-105 entries never fire and the axis entries keep working. For cleanliness and a correct overlay: (a) extend mods/27-controller-layout.sh's payload edit to remove '10-104' and '10-105' from the Fast-forward and Pause lines (and add 10-4044/10-4046 if absent), so fresh installs match. (b) For existing installs, optionally add a Nano ini mode that removes listed items from a comma list ('removeItems') for controls.ini and any PSP/SYSTEM/*_ppsspp.ini [ControlMapping]. It must touch only those exact tokens, so the user's other binds and any 104/105 they bound elsewhere stay; leaving them is harmless. (c) Change readPpsspp's defaults branch to the axes (Input::axis(kRTrigger,1)/kGas and kLTrigger/kBrake), matching PPSSPP's Xbox map. Linux parity: the Linux PPSSPP (SDL) already reports triggers as axes.

- risks: Low. (1) A user who bound a PSP button or hotkey to key 104/105 by hand would lose it. Scan controls.ini and *_ppsspp.ini for other 10-104/10-105 uses and rewrite them to 10-4034/10-4036 rather than delete. (2) Pause on the left trigger: a light pull may now cross PPSSPP's analog threshold where before only the 20% digital fired. Confirm the threshold feels the same. (3) The per-game *_ppsspp.ini replaces controls.ini and needs the same treatment. (4) The Button Map overlay keeps showing an L2/R2 'key' entry until the reader or the files change.

- device_test: In a PSP game with no 104/105 from gammapad: hold the right trigger and fast-forward runs while held; pull the left trigger and PPSSPP's pause menu opens once (no flapping). The universal hotkeys F2/F4/F6/F7 via Anbernic combos still work. Settings > Controls > Control mapping shows Fast-forward/Pause with the trigger axes. A half pull below the threshold does nothing. The Button Map overlay is correct.

#### Flycast (mappings/Android_Xbox Wireless Controller.cfg, Android_Virtual.cfg, Flycast_Virtual Gamepad.cfg)

- l2r2_today: Axes only for the built-in pad. l2dump/flycast/Android_Xbox Wireless Controller.cfg [analog] bind8 = 17+:btn_trigger_left, bind9 = 18+:btn_trigger_right; [emulator] triggers = 17,18,22,23 (the half-axis list). [digital] has no 104 or 105 bind (L1 102 -> btn_z, R1 103 -> btn_c). This matches upstream Flycast android_gamepad.h DefaultInputMapping: triggers go to AXIS_LTRIGGER/RTRIGGER (BRAKE/GAS fallback), and AKEYCODE_BUTTON_L2/R2 are never bound by default. Android_Virtual.cfg holds only Thimsy's F-key hotkeys (132/134/136). Flycast_Virtual Gamepad.cfg is Flycast's on-screen touch pad (its own codes 16777217+ etc.), not the Cube's pad.

- thimsy_sets_it: mods/hotkeys/flycast.json:13-20 provisions only Android_Virtual.cfg (format flycast_mapping, binds 132:btn_quick_save, 134:btn_jump_state, 136:btn_fforward). Thimsy does not write Android_Xbox Wireless Controller.cfg; Flycast generated it (user/app default). Nano's reader flycastDefaults (patch ~24891-24910) already shows btn-l/btn-r as Input::axis(kLTrigger/kRTrigger) and maps btn_trigger_left/right and axis_trigger_left/right.

- analog_binding: Already correct. Format: '<axis><+|->:<action>' in [analog], e.g. 'bind8 = 17+:btn_trigger_left' and 'bind9 = 18+:btn_trigger_right'. Half axes are declared in [emulator] 'triggers = 17,18,22,23' (Android axis numbers: 17 LTRIGGER, 18 RTRIGGER, 22 GAS, 23 BRAKE).

- digital_need: No. Dreamcast L/R are analog only. NAOMI/Atomiswave buttons do not use L2/R2 in the default 'Standard' layout (the Arcade Hitbox layout would put trigger axes on buttons, still as axes). The Flycast menu is on Select.

- migration: None needed for the owner's Cube or fresh installs: no 104/105 binds exist, and Flycast's default mapping uses the axes. Optional guard: if a user's Android_Xbox Wireless Controller.cfg ever has '104:' or '105:' in [digital], rewrite it to '17+:<same action>' / '18+:<same action>' in [analog]. The current flycast_mapping provisioner only adds binds, so this would need a new small rule. Not recommended unless such a file is seen. Linux parity: Flycast on Linux (SDL) also maps the triggers as axes.

- risks: Very low. (1) If gammapad stops declaring ABS_BRAKE/ABS_GAS, or changes which Android axes appear, Flycast's 'triggers' list and DefaultInputMapping fallback still pick LTRIGGER/RTRIGGER. Keep LTRIGGER/RTRIGGER. (2) The mapping file name follows the device name; keep the 'Xbox Wireless Controller' name or Flycast makes a new default file (still axes, but the user's edits would not apply).

- device_test: In a Dreamcast game using analog triggers (a racing game such as Test Drive Le Mans, or Crazy Taxi), accelerate and brake proportionally with no flapping, from 0 to full. Flycast > Controls > the Xbox Wireless Controller mapping still shows Left/Right Trigger on Axis 17+/18+. The F2/F4/F6 hotkeys work. The Button Map overlay is unchanged.

#### YabaSanshiro 2 (org.devmiyax.yabasanshioro2, Thimsy build, keymap_v2.json)

- l2r2_today: Axes, on the owner's Cube: keymap_v2.json has BUTTON_LEFT_TRIGGER -2147483631 and BUTTON_RIGHT_TRIGGER -2147483630, i.e. 0x80000000 | 0x11 (AXIS_LTRIGGER 17) and 0x80000000 | 0x12 (AXIS_RTRIGGER 18). It was set by hand on 2026-12-15 (TODO.md:83 'yabahot52': Saturn buttons by position, L/R on L2/R2, old file kept as .bak-20261215). Saturn L/R are digital on the standard pad, so YabaSanshiro already turns the axis into a press. Nothing else in Thimsy binds L2/R2 for it: mods/hotkeys/yabasanshiro2.json:1-14 uses only F2/F4/F6/F8, and tools/yabasanshiro2/patches/0005-thimsy-hotkeys.sh handles only KEYCODE_F2/F4/F6/F8. Nano has no YabaSanshiro reader in NanoButtonMapReaders.cpp.

- thimsy_sets_it: Thimsy seeds no keymap (TODO.md:83: 'a fresh install still has the app's own default (not seeded by Nano yet)'). The F-key hotkeys are in Thimsy's app patch tools/yabasanshiro2/patches/0005-thimsy-hotkeys.sh. The keymap is set by the user or the app default.

- analog_binding: keymap_v2.json value = 0x80000000 | <Android axis> as a signed 32-bit int: LTRIGGER 17 -> -2147483631, RTRIGGER 18 -> -2147483630 (BRAKE 23 would be -2147483625, GAS 22 -> -2147483626). Already in place on the owner's Cube.

- digital_need: Saturn L/R are digital buttons: YabaSanshiro presses them when the axis passes its internal threshold. Already working with axes, so no change is needed. (The 3D-pad analog L/R uses the same axis binding.)

- migration: Owner's Cube: nothing. Fresh installs: the app's own default keymap could not be confirmed. The upstream source was not reachable: the yabause repo is not on GitHub under devmiyax/yabause, and the Thimsy build's source tarball is not unpacked locally. If its default binds BUTTON_LEFT/RIGHT_TRIGGER to KEYCODE_BUTTON_L2/R2 (104/105), a fresh install loses Saturn L/R once gammapad stops sending them. Either seed keymap_v2.json from Nano with the owner's file (planned in TODO.md:83), or patch the Thimsy YabaSanshiro build's default map to the axis codes above, only when no keymap exists, keeping user files. Linux parity: Linux uses the Beetle Saturn/RetroArch path, already axis-based via the RA autoconfig work.

- risks: (1) Fresh-install default not verified (see migration). (2) If a user re-maps with the in-app 'press a button' dialog, YabaSanshiro must record axis motion for L/R. It did when the owner set it, since the file has axis codes. (3) The digital threshold is inside YabaSanshiro and should feel like a click, but confirm it does not flap near the threshold (no hysteresis known).

- device_test: On the owner's Cube in a Saturn game using L/R (e.g. a shoulder-strafe or camera game), pull each trigger and the press registers once with no repeat flapping. After a fresh install (or with keymap_v2.json moved aside), open YabaSanshiro's input settings, see what L/R are bound to by default, and confirm they still work with gammapad sending no BTN_TL2/TR2.

#### MAME4droid (standalone)

- l2r2_today: None: not shipped and not installed. l2dump/packages.txt has no MAME4droid package (it lists org.ppsspp.ppsspp, org.devmiyax.yabasanshioro2, com.flycast.emulator, org.dolphinemu.dolphinemu among others). mods/added-apps.txt and mods/esde-emulators.txt do not mention it. Thimsy's MAME is the libretro MAME core in RetroArch (mods/10-update-emulators.sh:152-199, mods/buttonmap-arcade/mame.tsv). Its L2/R2 (incl. the driving pedals 'R2 gas, L2 brake', NanoButtonMapReaders patch ~24233) belongs to the RetroArch audit item.

- thimsy_sets_it: Not applicable (not shipped). RetroArch MAME: MAME.opt via scripts/mame_opt.py from mods/10-update-emulators.sh:193-199. Its trigger binds come from RetroArch's input_player*_l2/r2, covered by the RetroArch item.

- analog_binding: Not applicable. If MAME4droid is ever added: it reads Android MotionEvent axes for the analog sticks. Its button mapping for L2/R2 would need checking against its own key-capture code before shipping.

- digital_need: Not applicable for MAME4droid. For RetroArch MAME the pedals and buttons on L2/R2 need RetroArch input_player1_l2_axis=+4-style trigger axis binds (see the RetroArch item).

- migration: None. Record in the decision that any future standalone arcade app must be checked for keycode-only L2/R2 before it is added to added-apps.txt.

- risks: None now. The risk is a later addition that only accepts KEYCODE_BUTTON_L2/R2.

- device_test: None for MAME4droid. Confirm `pm list packages | grep -i mame` stays empty on the Cube.

### Group: standalone_b

#### ARMSX2 2.9.2 (com.armsx2, PS2)

- l2r2_today: Both. Pad rows are keyed on keycodes: Action("l2", KEYCODE_BUTTON_L2) / Action("r2", KEYCODE_BUTTON_R2), upstream platforms/android/.../input/ControllerMappings.kt:31-32. ARMSX2 also reads the trigger axes: MainActivityRuntime.kt triggerAxes()/triggerTravel() (around lines 4893-4922) takes max(AXIS_LTRIGGER, AXIS_BRAKE) and sends it as proportional L2 pressure, using code 104 (triggerKeyCode, around line 4987). It reads ABS_Z/RZ only when that axis is unsigned, and on the Cube Z/RZ are the right stick (dumpsys_input.txt shows ABS_Z=-1). In the default mode the key event arrives at about 20% and overwrites the axis value with a full press. Upstream explains this "half-pulled trigger snaps to 100%" case at ControllerMappings.kt:973-989, and pad.triggerPressure.l2/r2 (off by default) fixes it. On the owner's Cube l2dump/apps/com.armsx2/shared_prefs/ARMSX2.xml has no pad.map.* keys, so the defaults apply (l2=104, r2=105, NanoButtonMapReaders.cpp kActions). The only Thimsy pad keys are hotkeys on F-keys: pad.savestate.keycode 132, loadstate 134, fastforwardtoggle 136, saveandexit 138.

- thimsy_sets_it: mods/hotkeys/armsx2.json "provision" adds only pad.savestate/loadstate/fastforwardtoggle/saveandexit.keycode (132/134/136/138) to /data/data/com.armsx2/shared_prefs/ARMSX2.xml. Nothing writes pad.map.l2/r2, which stay at the app defaults.

- analog_binding: Nothing to write. ARMSX2 has no axis syntax. The axis path stands in for keycode 104/105: pad.map.l2=104 (default) is pressed by max(AXIS_LTRIGGER=17, AXIS_BRAKE=23), and pad.map.r2=105 by max(AXIS_RTRIGGER=18, AXIS_GAS=22). Pressure is proportional after a 0.06 dead zone. With only axes, pad.triggerPressure.* makes no difference except that it turns on the response curve.

- digital_need: Hotkeys and macros on L2/R2 come from the axis path in sendTrigger: pressed above 0.5, released below 0.35 (TRIGGER_DIGITAL_THRESHOLD and TRIGGER_RELEASE_THRESHOLD in MainActivityRuntime.kt:103-106). The binding capture screen turns a trigger pulled past 0.5 into code 104/105 (around line 5387). No Thimsy work is needed.

- migration: None. A user mapping that names 104/105 keeps working because the axis path resolves to the same codes. Users who turned on pad.triggerPressure.l2/r2 keep that setting, and it is harmless.

- risks: Low. The key copy used to take ownership of an L2/R2 hotkey press (triggerHotkeyOwner). With axes only, the axis owns every press at 0.5, so a hotkey bound to R2 fires later in the pull than before (about 50% instead of about 20%). NanoButtonMapReaders.cpp readArmsx2 (patch line 25040) already lists key and axes, so it stays correct.

- device_test: PS2 game with analog pressure (for example a racing game): half-pull L2/R2 and check that pressure ramps (Pad tab live readout) and no longer snaps to 100%. A hotkey or macro bound to R2 fires exactly once. ARMSX2 Controller Manager can still capture L2/R2 by pulling the trigger.

#### Azahar 2126.2 (org.azahar_emu.azahar, 3DS; ZL/ZR, plus L/R when a user puts them on triggers)

- Since 2127.0 (Thimsy ships 2127.1.1 from azahar53, OWNER_DECISIONS_45.md azahar53-2): the binds below moved to `[Controls]` of `config/config.ini` in Azahar's user folder (`button_zl = engine:gamepad,code:104` after Auto-map; on the axis `engine:gamepad,axis:17,threshold:0.5,direction:1`), with per-game overrides in `config/custom/*.ini`. NanoTriggerPins' `azaharIniPins` moves them there; the preference step below stays for a 2127 that has not started yet (its one-time move reads the reverse mappings it writes). The rest of this section describes 2126.2.

- l2r2_today: Buttons, but on the owner's Cube effectively nothing. l2dump/apps/org.azahar_emu.azahar/shared_prefs/org.azahar_emu.azahar_preferences.xml contains only button_a = "Xbox Wireless Controller: Button B" and InputMapping_HostAxis_97 = {700}; InputMapping_HostAxis_96 is an empty set. There is no ZL/ZR mapping and no _GuestButton axis entry, so ZL/ZR are unbound today. The Thimsy hotkey sets that mods/hotkeys/azahar.json should add (InputMapping_HostAxis_132/134/136/138) are also missing from that file. Azahar's Auto-map (a user action) binds ZL to KEYCODE_BUTTON_L2 and ZR to KEYCODE_BUTTON_R2 as key mappings (upstream InputBindingSetting.kt commonButtonMappings, around lines 355-363).

- thimsy_sets_it: mods/hotkeys/azahar.json provision (xml_prefs, type set) writes only InputMapping_HostAxis_132/134/136/138 = 10005/10006/10007/10003, the F-key hotkeys. No game buttons are provisioned; the user runs Azahar > Settings > Controls > Auto-map (named in NanoButtonMapReaders.cpp readAzahar notMappedWhere).

- analog_binding: In the default shared prefs (same file), for ZL: <int name="InputMapping_HostAxis_17_GuestButton" value="707"/>, <int name="InputMapping_HostAxis_17_GuestOrientation" value="0"/>, <boolean name="InputMapping_HostAxis_17_Inverted" value="false"/>, <string name="button_zl">Axis 17+</string>, <string name="InputMapping_ReverseMapping_button_zl">InputMapping_HostAxis_17</string>. For ZR use axis 18 and guest 708 with button_zr. The axis keys are InputMapping_HostAxis_<axis>_GuestButton/_GuestOrientation/_Inverted (InputBindingSetting.kt getInputAxisButtonKey etc.). ButtonType BUTTON_ZL=707, BUTTON_ZR=708, TRIGGER_L=773, TRIGGER_R=774 (NativeLibrary.kt:1067-1084). Setting keys are "button_zl" and "button_zr" (Settings.kt:130-131). EmulationActivity.dispatchGenericMotionEvent (lines 398-540) skips an axis unless both _GuestButton and _GuestOrientation are set (not -1), so the orientation int must be written even though triggers ignore it.

- digital_need: None separately. Azahar turns an axis bound to a trigger button into a digital press at value != 0 after its 0.1 wobble cut, so ZL presses at about 10% travel. Azahar's hotkeys (HotkeyUtility) are key-based, and Thimsy's are on F-keys.

- migration: Run once per install (a Nano/setup step, same xml_prefs writer as the hotkey provisioner). (a) If the set InputMapping_HostAxis_104 contains 707 (or 105 contains 708), or button_zl/button_zr is unset, write the axis keys above and set the reverse mapping to the axis. Remove 707 from the 104 set (or 708 from the 105 set) only when that is all the set holds, so other entries survive. (b) If the user bound ZL/ZR to some other key, leave it. Also fix Auto-map: after the change it binds ZL/ZR to keys that never arrive. Either re-apply the axis mapping after Auto-map (Nano can detect InputMapping_HostAxis_104 containing 707 at launch) or document that the user maps ZL/ZR by pulling the trigger. Manual mapping by pull works because onMotionInput records "Axis 17+".

- risks: Medium. With no migration, every Auto-mapped Azahar silently loses ZL/ZR. The key namespace is shared: InputMapping_HostAxis_17 is also the keycode-17 set key (KEYCODE_STAR) and 23 is KEYCODE_DPAD_CENTER. That is harmless for 17/18 because only suffixed keys are ints, but a migration must not write a set under the bare axis key. The F-key hotkey sets are missing from the owner's prefs, so check whether the provisioner ran or was undone.

- device_test: On the Cube: run Auto-map, apply the migration, then in a game that uses ZL/ZR (for example Kid Icarus Uprising or Monster Hunter 4 Ultimate) check that ZL/ZR press from the trigger. Settings > Controls shows "Axis 17+" / "Axis 18+". Re-check the F2/F4/F6/F8 hotkeys.

#### WatermelonDS 0.8.0.rc3 (me.magnum.melondualds, NDS)

- l2r2_today: None. With no controller_config.json the app defaults apply (upstream impl/input/DefaultControllerConfigurationFactory.kt:13-25): L = KEYCODE_BUTTON_L1, R = KEYCODE_BUTTON_R1, the D-pad on hat and left stick, PAUSE = BUTTON_MODE. No L2/R2 anywhere. The owner's dump has no controller_config.json (l2dump/apps/me.magnum.melondualds/files holds only rom_data.json and rom_metadata_mirror.json; the prefs have no input keys).

- thimsy_sets_it: mods/hotkeys/watermelonds.json provision (format melonds_mapper) writes QUICK_SAVE 132, QUICK_LOAD 134, FAST_FORWARD 136, REWIND 137, EXIT_GAME 138 into /data/data/me.magnum.melondualds/files/controller_config.json. That file is absent on the owner's Cube, so check whether the provisioner ran. No L2/R2.

- analog_binding: Only for a user who wants triggers: inputMapper entry {"input":"L","assignment":{"type":"axis","axisCode":17,"direction":"POSITIVE"}} and axisCode 18 for R. Leave deviceId out (null means any device), because an axis honours deviceId (InputProcessor.kt:159). Format: impl/dtos/input/InputConfigDto.kt:50-55.

- digital_need: None by default. The app's own axis-to-button handling covers axis assignments. Hotkeys use F-keys.

- migration: None needed. A user's controller_config.json with keyCode 104/105 for any input would go dead; rewrite such entries to the axis form above, keeping everything else. An unknown input name makes the app drop the whole file and fall back to defaults (NanoButtonMapReaders.cpp readWatermelonDs), so the writer must keep the file valid.

- risks: Low. The app parses the whole file or nothing, so any edit has to produce valid JSON with known input names.

- device_test: Launch a DS game: L/R on L1/R1 work, triggers do nothing (as before), and the F-key hotkeys work. Confirm whether controller_config.json exists on the card or in /data.

#### SeedlessDS 1.0.1 (com.seedlessds.app, NDS, DraStic reconstruction)

- l2r2_today: Both, but L2/R2 are not used for any binding by default. DS buttons come from keymap.xml k_<idx> keycodes, defaulting to L1/R1 for L/R (upstream emu/KeyMap.kt defaults). Specials s_<fn> are key-only with no defaults (-1). EmulatorActivity.onGenericMotionEvent (around line 432) presses DS L/R from max(AXIS_LTRIGGER, AXIS_BRAKE) > 0.5 and max(AXIS_RTRIGGER, AXIS_GAS) > 0.5 while SettingsRepo analogTriggers (_AnalogTriggers, default true) is on. The owner's keymap.xml and seedless_config.xml are not in the dump.

- thimsy_sets_it: mods/hotkeys/seedlessds.json provision: keymap.xml s_1=136 (fast forward), s_2=132 (quick save), s_3=134 (quick load), mode add; seedless_config.xml layout ints and booleans. No L2/R2.

- analog_binding: There is no axis syntax in keymap.xml; KeyCapture records key events only (KeyMap.kt KeyCapture.onKey). The only trigger path is _AnalogTriggers=true in seedless_config.xml (boolean): triggers then press DS L/R at more than 0.5.

- digital_need: Specials (fast forward, swap screens and so on) cannot be bound to L2/R2 once the key events are gone, because the app has no axis-to-special path.

- migration: Make sure _AnalogTriggers is not false (Thimsy could add it with mode ifUnset). Any k_N or s_N whose value is 104 or 105 can no longer be pressed. For k_8/k_9 (L/R) it is covered by _AnalogTriggers, so the entry can be cleared. For an s_N special on 104/105, tell the user (or move the special to a free key); nothing else can be done inside the app.

- risks: Low by default. A user who put Swap Screens or similar on L2/R2 loses it, and the app cannot rebind it to a trigger.

- device_test: DS game: both triggers press L/R (with _AnalogTriggers on); L1/R1 still work; the F-key specials still work. Open the key mapper and check how it handles a trigger pull (expected: no capture).

#### M64Plus FZ 3.0.335 (org.mupen64plusae.v3.fzurita, N64)

- l2r2_today: Both, through the app's built-in "Android Gamepad" profile (used because the owner's prefs have no controllerProfile1 and there is no files/Profiles/controller.cfg in l2dump). The map (assets profiles/controller.cfg, copied in NanoButtonMapReaders.cpp kM64BuiltIn, patch line 25432) binds Z (command 5) to key 104 and to axis codes -35 (axis 17 LTRIGGER +), -47 (axis 23 BRAKE +) and -37 (axis 18 RTRIGGER +). R2 key 105 is not bound. Both triggers already press Z through their axes.

- thimsy_sets_it: User/app default. mods/hotkeys/mupen64plus-fz.json has no provision (all drivers none except quit=exit).

- analog_binding: Profile map syntax command:code, where an axis code is -(axis*2+1) for positive and -(axis*2+2) for negative. So Z on LT is "5:-35" and on RT "5:-37" (BRAKE "5:-47", GAS "5:-45"). The built-in profile already has "5:-35,5:-47,5:-37".

- digital_need: None. Z is digital and the app's axis-to-button threshold handles it.

- migration: None for the default profile. A user profile in files/Profiles/controller.cfg (or a per-game controllerProfile1Game) whose Z or other buttons use only 104/105: add the matching axis codes (104 to -35, 105 to -37) in the same [profile] map= line and keep the rest.

- risks: Low. The app's axis threshold for buttons was not read from source; check it on the device.

- device_test: N64 game in M64Plus FZ: Z fires on the left trigger (and on the right, as the default profile has it), and a light pull below the threshold does not fire Z.

#### Joey64 0.2.14 (com.joeysretro.joey64, default N64 emulator; N64 Z on L2)

- l2r2_today: Both. Thimsy's first-run seed (mods/joey64-first-run.hook:152) writes all.json buttons "Z": "k104", and the owner's l2dump/apps/com.joeysretro.joey64/files/controls/all.json has that. Upstream (v0.2.14) treats k104/k105 as the trigger axis: MainActivity.kt:4726 takes lt = max(AXIS_LTRIGGER, AXIS_BRAKE) and rt the same with RTRIGGER/GAS, and PlayerInput.setTriggers (PlayerInput.kt:72-94) makes KEYCODE_BUTTON_L2 held when lt > Stick feel triggerThreshold (50% by default). Once a pad's trigger axis has moved, the key copy is dropped (MainActivity.kt:4685-4690 analogTriggers). Hotkeys: hotkeys.json has Rewind=104 as a combo with button 109 (Select), but rewindOn=false, so it is inactive. Fast forward is 136 (F6). TriggerKeys.kt turns axis-only triggers into L2/R2 key presses for hotkeys and the UI (ON 0.5, OFF 0.3) when the pad never sent the key.

- thimsy_sets_it: mods/joey64-first-run.hook line 152 (all.json, Z = k104) and line 177 (hotkeys.json, Rewind = 104), installed by mods/49-joey64-first-run.sh. mods/hotkeys/joey64.json has no provision (the F-keys come from the hook).

- analog_binding: Keep "k104" / "k105". In Joey64 those names mean the analog trigger past the Stick feel threshold. Do NOT write "a17+": PadInput.Axis only reads X, Y, Z and RZ (PlayerInput.axisValue, PlayerInput.kt:98-101), so a17+ would never press.

- digital_need: Hotkeys on L2/R2 (Select+L2 rewind when it is turned on, and the UI tab switch) come from TriggerKeys' axis-to-key synthesis (0.5 on, 0.3 off), which applies because the key is never seen.

- migration: None. all.json and hotkeys.json stay as they are; the user's customisations are untouched.

- risks: Low. Z now presses at the Stick feel threshold (50%) instead of the key's about 20%, which is the intended behaviour. NanoButtonMapReaders.cpp joey64 (kJoey64Default, patch line 25777) shows Z as key 104 and stays correct as a name.

- device_test: N64 game: Z fires on a left-trigger pull past halfway, with no double press. Joey64 menus: L2/R2 still switch tabs. If Rewind is turned on, Select+L2 rewinds once.

#### hakuX 1.3.0 a7cdb5a thimsy1 (com.rfandango.haku_x, original Xbox; LT/RT are the Duke's analog triggers)

- l2r2_today: Both. With no saved profile, Controllers.defaults() (upstream data/Controllers.kt:256-286) binds XInput.LT to [Axis(AXIS_LTRIGGER,+1) or else AXIS_BRAKE, Key(KEYCODE_BUTTON_L2)] and RT likewise with RTRIGGER/GAS/R2. PadState.compute takes max() of the bindings and sends analog 0..255 (Controllers.kt:180-196). The key copy at about 20% therefore snaps LT/RT to 255, so triggers are not analog today. The owner's Cube has no files/controllers.json (l2dump/apps/com.rfandango.haku_x/files holds only gpu_driver and logs; x1box_prefs.xml has no input keys), so the defaults apply.

- thimsy_sets_it: User/app default. Nothing in the repo writes controllers.json (NanoHakuxSetup.cpp and mods/47-hakux-folder.sh handle folders only; mods/hotkeys/hakux.json has no provision).

- analog_binding: controllers.json profiles["m:045e:0b13:Xbox Wireless Controller"] (the model key) or "u:<descriptor>": {"bind":{"LT":["a17+"],"RT":["a18+"], ...}, "threshold":0.5}. Encoding is Binding.encode: k<code>, or a<axis> followed by + or - (Controllers.kt:30-45). The defaults already produce ["a17+","k104"]; once the key is gone only the axis acts.

- digital_need: None. LT/RT are analog on the Duke. hakuX's in-game menu is on BUTTON_MODE (Thimsy reader).

- migration: Default profiles need nothing. A saved profile (the user remapped in Controllers) whose LT/RT list contains only "k104"/"k105": replace it with "a17+"/"a18+" (or add it as the second entry, since there are at most two per input) and keep every other input, deadzone and threshold. Write the whole file and rename it into place, as the app does.

- risks: Low, and this is the biggest gain: LT/RT become truly analog (the key had been snapping them to full). Controllers.isGameController rejects device names that contain "uinput", which does not apply to "Xbox Wireless Controller". NanoButtonMapReaders.cpp readHakuX defaults (patch line 25686) list axis+key and stay correct.

- device_test: Xbox game with analog triggers (for example a racing game, or Halo's grenade/fire): partial pulls give partial values, with no 255 snap at about 20%. hakuX Controllers mapping screen: pulling a trigger captures "Axis 17+".

#### Vita3K 0.2.1 build 4277 (org.vita3k.emulator, PS Vita; SDL3)

- l2r2_today: Axes through SDL3's gamepad layer. Vita games have no L2/R2. Vita3K sets SCE_CTRL_L2/R2 only in PS TV mode, from the gamepad trigger axes bound in controller-axis-binds[4]/[5] when the value is > 0x3FFF (about 50%) (upstream vita3k/ctrl/src/ctrl.cpp:276-289). L/R come from SDL LEFT/RIGHT_SHOULDER (ctrl.cpp:226-227 and 246-247). config.yml on the card (emulator_config/vita3k/app/external/config.yml) was not dumped. vita3k_app.xml has only initial_setup_completed.

- thimsy_sets_it: User/app default. mods/hotkeys/vita3k.json has no provision.

- analog_binding: config.yml controller-axis-binds: [0, 1, 2, 3, 4, 5]. Indices 4 and 5 are SDL_GAMEPAD_AXIS_LEFT_TRIGGER/RIGHT_TRIGGER, the default, so nothing needs writing. What matters is that SDL3 maps the Android device's triggers to its gamepad trigger axes.

- digital_need: Only in PS TV mode (L2/R2 above 0x3FFF), handled in Vita3K's own code.

- migration: None in Vita3K's config.

- risks: SDL on Android builds the device GUID from its button and axis masks (KEYCODE_BUTTON_L2 presence). If gammapad also drops the BTN_TL2/TR2 capability bits, SDL's GUID and possibly its generated mapping change. If it keeps the bits but never sends them, SDL may map lefttrigger to a button that never fires. Which way the generated mapping goes was not confirmed from SDL3 source here. This applies to every SDL app (Vita3K, Oblivion).

- device_test: In Vita3K's controls/overlay or SDL debug: check that the left and right triggers report as the gamepad trigger axes. In PS TV mode L2/R2 work; in normal mode L/R stay on L1/R1.

#### ScummVM (org.scummvm.scummvm)

- l2r2_today: Axes only. The Android backend maps AKEYCODE_BUTTON_L2/R2 to KEYCODE_INVALID, and the joystick-button mapping for them is commented out (upstream master backends/platform/android/events.cpp:209-210 and 1294-1305). Triggers arrive as JOYSTICK_AXIS_LEFT/RIGHT_TRIGGER motion (events.cpp:1385-1392). The owner's scummvm.ini (l2dump/apps/org.scummvm.scummvm/files/scummvm.ini) has no [keymapper] section, so the default keymaps apply and bind no trigger (NanoButtonMapReaders.cpp readScummvm kActions).

- thimsy_sets_it: User/app default. mods/hotkeys/scummvm.json has no provision; its hotkeys are Ctrl+F and Ctrl+Q keyboard keys. mods/46-scummvm-game.sh handles game entries only.

- analog_binding: [keymapper] keymap_<map>_<ACTION>=JOY_LEFT_TRIGGER / JOY_RIGHT_TRIGGER, the trigger axes (reader patch line 25565).

- digital_need: None. ScummVM's keymapper handles the trigger axis as a hardware input.

- migration: None.

- risks: None. The source checked was upstream master, not the Thimsy-pinned ScummVM version.

- device_test: Optional: in ScummVM Global Options > Keymaps, bind an action to the left trigger and check that it fires.

#### drastic-nano (Nano's own DS runner, frameworks/base/cmds/drastic-nano, reads evdev directly)

- l2r2_today: Buttons only, as evdev codes. The DraStic action-slot seed is slot 16 (swap screens) = 104 and slot 17 (fast forward) = 105 (kDsSeed, mirrored in NanoButtonMapReaders.cpp, patch line 25313; persist.gammaos.drastic_nano.key.N overrides). Those map to BTN_TL2 312 and BTN_TR2 313 (DrasticPrefs.cpp kKeyTable lines 849-850 in /aosp/gammaos). The universal hotkey default is fast forward on BTN_TR2 (InputMap.cpp hotkeyButton BUTTON_L2/R2 to BTN_TL2/BTN_TR2, patch lines 3014 and 3091), and InputMap.cpp:952-953 tracks btnL2/btnR2 from EV_KEY. EV_ABS handles ABS_X/Y/RX/RY/Z/RZ and HAT0 (InputMap.cpp:1117-1122 in /aosp/gammaos) but not ABS_BRAKE or ABS_GAS.

- thimsy_sets_it: Thimsy code: frameworks/base/cmds/drastic-nano/InputMap.cpp and DrasticPrefs.cpp (the kKeyTable and slot seed) in patches/thimsy/0001-thimsy.patch; persist.gammaos.drastic_nano.key.* properties; per-game overrides in <data_dir>/overrides/<rom>.cfg.

- analog_binding: No config syntax; this needs C++. In InputMap.cpp's EV_ABS switch add case ABS_BRAKE / ABS_GAS. Read the range with EVIOCGABS (0..1023 or whatever gammapad sets), and with hysteresis (press at 50%, release at 35%, the same as the Java emulators) feed a synthetic key BTN_TL2/BTN_TR2 press or release into the existing EV_KEY path. Slots 16/17, the hotkeyButton("fastforward") chord and the btnL2/btnR2 state then work unchanged. This is per-event work only, no per-frame cost.

- digital_need: Yes. Swap screens (slot 16), fast forward (slot 17) and the Anbernic+R2 / Anbernic+L2 universal hotkeys all need a digital L2/R2 made from the axis.

- migration: None in data. The stored codes stay 104/105 (312/313); only the event source changes. Linux parity: if the Linux build runs drastic-nano or a shared evdev reader, put the same axis-to-button synthesis in the shared code (nanoplat).

- risks: High if it is left out: with gammapad no longer sending BTN_TL2/TR2, drastic-nano loses swap screens, fast forward and the Anbernic+L2/R2 hotkeys. The synthesis has to be suppressed when a pad still sends real BTN_TL2 (another USB pad), so a press is never seen twice. Remember which source pressed, as Joey64's TriggerKeys does.

- device_test: DS game in drastic-nano: L2 swaps screens and R2 toggles fast forward exactly once per pull; Anbernic+R2 fast forward works; a half pull below 50% does nothing; a second USB pad with digital L2 does not double-fire.

#### DraStic app (com.dsemu.drastic)

- l2r2_today: Buttons. The default _KeyMapConfigs_0_16 = 104 (swap screens) and _17 = 105 (fast forward), read by NanoButtonMapReaders.cpp readDrastic from /data/user/0/com.dsemu.drastic/shared_prefs/_Dra$t1c_Pref$_.xml with the kDsSeed defaults. Not installed on the owner's Cube (l2dump/packages.txt has no com.dsemu.drastic). emulator_config/drastic exists on the card (emu_config_lists/drastic.txt).

- thimsy_sets_it: User/app default. mods/hotkeys/drastic.json has no provision. Closed source, so it cannot be patched.

- analog_binding: None known. DraStic's key mapper is keycode-based; no trigger-axis binding was found or confirmed.

- digital_need: Swap screens and fast forward on L2/R2 would need key events that no longer come.

- migration: If it is installed: move slots 16/17 off 104/105 to free keys (for example F-keys through a Thimsy hotkey profile), or tell the user these two actions are gone from the triggers.

- risks: Medium for users who install DraStic: swap screens and fast forward on the triggers stop working. Not installed for the owner, and SeedlessDS / drastic-nano cover DS.

- device_test: Only if installed: check whether DraStic's controller mapping can capture a trigger pull.

#### YabaSanshiro 2 1.20.55 Thimsy build 4 (org.devmiyax.yabasanshioro2, Saturn)

- l2r2_today: Axes already. keymap_v2.json has BUTTON_LEFT_TRIGGER = -2147483631 (axis 0x11 LTRIGGER encoded) and BUTTON_RIGHT_TRIGGER = -2147483630 (0x12 RTRIGGER), per the device evidence in the task.

- thimsy_sets_it: User/app default (the keymap captured by the app). mods/hotkeys/yabasanshiro2.json has no provision; its hotkeys are F-keys.

- analog_binding: Axis encoding is 0x80000000 | axis: -2147483631 for axis 17 and -2147483630 for axis 18 (BRAKE would be 0x80000017, GAS 0x80000016).

- digital_need: None. Saturn L/R are digital, and the app thresholds the axis.

- migration: None for the owner. A keymap that holds 104/105 (if someone captured the key) should become the axis values above.

- risks: Low.

- device_test: Saturn game: L/R on the triggers still work after the gammapad change.

#### Nano Button Map overlay readers (frameworks/base/cmds/gammaos-nano/NanoButtonMapReaders.cpp) and drastic-nano/DnButtonMap

- l2r2_today: Thimsy code that shows each emulator's binds. It treats key 104/105 as the trigger in several readers: readArmsx2 adds key plus axes (patch line 25040), readHakuX defaults list axis plus key 104/105 (line 25686), readJoey64 shows Z = k104 (line 25777), readDrasticNano and readDrastic use kDsSeed 104/105 (line 25313), and kM64BuiltIn has 5:104. The pad model files ps3xmb/buttonmap/pads.json and test/fixtures/buttonmap/pads/rg_cube.json carry BUTTON_L2 for the Cube's pad.

- thimsy_sets_it: patches/thimsy/0001-thimsy.patch, NanoButtonMapReaders.cpp, NanoButtonMap.cpp (ABS_BRAKE and BTN_TL2 references) and ps3xmb/buttonmap/pads.json.

- analog_binding: In the pad model, the Cube's L2/R2 physical inputs should be Input::axis(17 or 23, +1) / Input::axis(18 or 22, +1), and Input::key(104/105) should be treated as "pressed by the trigger axis" for the emulators that resolve it that way (ARMSX2, Joey64), so the overlay still draws the bind on the trigger.

- digital_need: n/a (display only).

- migration: None (code).

- risks: Without the update, the button map overlay shows L2/R2 binds as unreachable for gammapad's pad, or draws nothing on the triggers. Goldens in test/buttonmap/goldens.sha256 will change.

- device_test: Open Button Map over ARMSX2, Joey64, hakuX and drastic-nano: the triggers show L2/R2, Z, LT/RT and swap/FF as before.
