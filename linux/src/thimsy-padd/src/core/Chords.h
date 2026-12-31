// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The hotkey layer (docs/linux/controls.md 6; docs/linux/overlay.md 5.2 and 5.3): Android's
// PhoneWindowManager chord detector as HOTKEYS.md (build 43) describes it. Pure: key edges and "now"
// come in, actions and the keys to withhold go out.
//
// The rules are Nano's own, shared with Android (OA-73), not copied here:
//   - the function button's tap and hold: nano/NanoDeviceKeysRules.h (devkeys::functionRelease,
//     functionHold, functionHoldMs, kRecoveryHoldMs), as Nano and
//     ThimsyDeviceKeys.java decide them;
//   - the hotkey combo: nano/NanoHotkeyCombo.h (hkcombo::resolve, startSelectToo, boolValue, step and
//     kHoldMs), as Nano and PhoneWindowManager run it;
//   - which button a hotkey or Button Map setting names: nano/NanoPadStandard.h, the table Nano's
//     standardPadSpec is built from, so a setting is matched by position on every pad (BUTTON_Y is
//     the top button, as Android's keycode is; controls.md test 37). Each controller's keys are first
//     read as the gamepad.rst code of their position through its code family (setControllerCodes,
//     OA-76 Q10): an xpad pad's left button (307) is BTN_WEST here, its top (308) BTN_NORTH, as
//     Android's key layouts name them BUTTON_X and BUTTON_Y.
//   - Back's release and whether the function button is the system's: nano/NanoDeviceKeysRules.h too
//     (devkeys::backRelease, functionToSystem), moved there from NanoDeviceKeys.h (CU-W40-C4-1);
//   - Back held 3 s ending in Nano's menu: nano/NanoBackHold.h (backhold::guaranteeDelayMs, plan),
//     ThimsyBackHold.java's timings.
// What is Linux's alone stays here: which device a key came from (the controller), withholding
// through the devices' KeyHook, the deadlines (the daemon's timer), and the rules Android keeps in
// ThimsyHotkeyController (function + Start, the Button Map Button, the Quit Game Button's 1 s),
// which both are held to through nano/test/fixtures/devkeys/cases.json's "chords" section.
//
// Its input is Thimsy Gamepad's key edges (its Merger's KeyHook), before ABXY Swap and before
// withholding, with the controller kBuiltIn: all of player 1's pads count as one controller, as Android's
// nanoComboController has them. Players 2 to 16 never reach it (core/Router.h). It acts only while a game runs or the menu is shown. A game runs while the stage's
// pid is set (sys.thimsy.stage.pid, setGameRunning), or, with no stage, while the session's game pid
// is (sys.thimsy.game.pid, ChordConfig::gameWithoutStage: C-7a). On the home nothing is withheld, so
// Nano's own chords work as today. The menu shown with no game (intercept left on after the stage
// ended: an overlay crash) follows "Menu shown" below, so the 10 s emergency hold can still turn
// intercept off (HOTKEYS.md step 4).
//
// The function button is pad.hotkey.button on the built-in pad, or BTN_MODE on any padd device (an
// external pad's guide button, as BUTTON_MODE from any gamepad is on Android). On a device with a
// function button and no Back button (device.json: pad.hotkey.button, no pad.hotkey.back) holding it is
// the way Home (devkeys::functionIsHome, ChordConfig::holdHome), as Android's HOME key is. "Held" is
// the union over every pad, so the function button on one pad and R1 on another is a chord. On a device
// with no function button (device.json pad.hotkey.fallback "back") the built-in pad's Back button
// (pad.hotkey.back) doubles as it.
//
// Menu hidden (a game in front):
//   function tapped (devkeys::functionRelease: let go within 3 s, 2 s with holdHome, 10 s with neither
//     holdHome nor Universal Hotkeys, no key between): summon 1. With no Nano menu over this game
//     (sys.thimsy.overlay.path unset or "none", overlay.md 4.5) the tap asks for the game's own menu
//     instead (a Menu action: the router runs the profile's "menu"), and function + Start and the
//     button map open nothing.
//   Every hotkey below runs as its button is let go, once, never at the press (the owner, 2026-12-27:
//     "hotkeys are always on key release"; hkcombo::Waits), the function button or the combo still held
//     or let go before it. Only the holds act while held. The menu opening or closing, the game ending or
//     changing, Universal Hotkeys turned off and the pad going drop it: nothing runs, and the button's
//     release still stays from the game.
//   function + Start: summon 2 (Applications); function + the Button Map Button (by position, before
//     the swap): summon 3 with the controller. These work with Universal Hotkeys off.
//   function + Select: the global shader on or off (a Shader action; the daemon flips
//     persist.gammaos.shader.enable off its input thread, keeping the type). It works with the menu
//     shown too, and with the function button given to games, since Android reads the button's
//     physical state for this one chord (global-shaders.md 8).
//   function + a hotkey button (Universal Hotkeys on): its action (save_state, load_state,
//     fast_forward, rewind), matched by the position games see (after ABXY Swap, as Android matches
//     the keycode gammapad gives); the Disc Swap Button: disc_next, matched before the swap and ahead
//     of the others; the Quit Game Button held 1 s: quit (that one hold acts while held), or as it is
//     let go with Hold to Quit off, which is that button's setting alone.
//   function held 3 s on its own (devkeys::functionHold): quit. Any other key pressed during the hold
//     cancels it until the function button is let go; one already held when it went down does not.
//     With no Back button (holdHome) it goes Home instead (the GoHome action below), after 2 s
//     (devkeys::functionHoldMs), whatever Universal Hotkeys say; a key already held stops that one.
//   function held 10 s with no hold to quit (Universal Hotkeys off, or holdHome): the emergency.
//   Every key pressed while the function button is held, and the function button itself, is kept
//   from the game (press and release): the game never sees half a chord. With Universal Hotkeys off
//   only Start, Select and the Button Map Button make one; any other key is the game's, and the
//   function button's release still opens nothing. A key already held when the function button went
//   down passes untouched.
//   A function button that went down with the menu shown and is still held once it has closed makes no
//   chord over the game: Start and the Button Map Button open nothing (and stay from the game), any
//   other key runs no hotkey and is the game's, and no trigger chord is on. Its 10 s emergency stays.
//   The hotkey combo (hkcombo::step): Off until the user picks L3 + R3 or Start + Select, and then no pad
//   button is kept from the game or late for it but with the function button. Each of a combo's buttons is kept
//   from the game while it is held (the owner, 2026-12-30: "those inputs need to be held from the game or
//   app until release"). Let go without having been part of the combo, the game gets it then, as one short
//   tap (a Tap action). Once both are down the game gets nothing of them, nor of any button pressed after
//   them, until both are let go; a stick, the d-pad or a trigger moved meanwhile is held back too
//   (triggerChord). The combo + a hotkey button runs that hotkey; the combo held 3 s on its own quits,
//   unless another button was held before it. It never opens the Quick Menu over a game. While an external
//   controller of player 1's has no L3 or R3 (setPadWithoutSticks), Start + Select is a combo as well as
//   L3 + R3. Over the browser (setBrowser) Browser Mode is what reads the pad, so the two buttons go to
//   it, and it keeps them from the page itself (core/BrowserMode.h).
//   Start + Select + L1 + R1 opens the running emulator's own menu (the owner, 2026-12-27) and runs no
//   hotkey, whatever hotkeys L1 and R1 have; none runs again until Start and Select are let go. Over a
//   game whose profile has a "menu" action padd can send (setOwnMenu) the last of the four, pressed in any
//   order, stays from the game, and those of the others it has are let go in it (takeLetGo): it never has all four
//   (they reset many games), and none stays pressed in an emulator that stops reading the pad. The action
//   runs once, as the first of L1 and R1 is let go, unless the game has the button that opens its menu
//   by itself (Flycast's Select): the key would close it again.
//   RetroArch opens its menu by itself: the last of the four gives the game all of them (takeGiven), as over
//   a game with no menu, and padd sends nothing.
//   With the combo on L3 + R3, or off, the same four buttons still open the menu (menuCombo_), as they do
//   in RetroArch, and Start + Select does nothing else then.
//   The function button or the combo + a direction of the built-in d-pad, on a device that lacks a stick
//   (setDpadAxis; nano/NanoDpadAxis.h, CU-DPAD-AXIS): what the d-pad is to games, chosen as the direction is let
//   go (a DpadAxis action). Every direction pressed then is kept from the game; the first one counts, until all
//   of them are let go, so a thumb that rolls chooses once. It ends the hold to quit, as any other button does. A
//   direction held on its own is no key here: it neither stops the combo from arming nor the function button's
//   hold, as before.
// Toolbox's "%s Button Opens Quick Menu" off (persist.gammaos.nano.mode_quick_settings, S-9): over a
//   game the function button is the game's. It reaches the game and arms nothing (no tap, no hold, no
//   hotkeys, no summons); function + Select still turns the shader, and the hotkey combo still works.
//   A Back that doubles as the function button is plain Back again.
// Back (pad.hotkey.back on the built-in pad; HOTKEYS.md "Back acts when it is let go"), over a game:
//   its press is kept from the game and it acts on release (backRelease): let go on its own short of
//   the long press, the game gets a Back press and release then (a Back action). Held kLongBackMs
//   it is the long-press exit (a Quit action), and the release sends nothing. Another key pressed
//   while it is held, or the function button held when it went down with Universal Hotkeys on (a
//   chord), sends nothing. Only a device that declares Back has this: games keep B and East.
//   Where Back doubles as the function button (fallback "back"), it follows the function button's
//   rules instead, except on its own: let go within 1 s it is Back, from 1 to 3 s the Quick Menu,
//   held 3 s the hold to quit.
// Back held 3 s, with the menu shown or not (backhold::guaranteeDelayMs: 4.5 s where Back doubles
//   as the function button, after that button's own hold): Nano's menu in front with nothing open on
//   it (a GoHome action: the router shows the overlay, sends go_home and quits the game unless this
//   hold's long press already did; backhold::plan). Any other key pressed while Back is held cancels
//   it, as does the function button held when Back went down (a chord, not where Back is that
//   button). Its release then sends nothing. The 10 s emergency stays the last resort.
// Menu shown (intercept on):
//   function tapped: summon 1 (Nano opens or closes the Quick Menu); function + Start: summon 2;
//   function + the Button Map Button: summon 3; function + Select: the shader. Those keys are kept
//   from the menu. Any other goes to it as a normal press: no hotkeys run, and nothing quits.
//   Pressed with the menu shown and held 2 s with holdHome: Home, every menu closed; held 10 s: the
//   emergency. The function button never reaches the menu itself. With the Toolbox switch off the tap
//   closes nothing, as Nano's own menu does not arm the button then (holdHome: the switch has no say).
//   Nor does the release of a press made before the menu that is up now took the pad (the CPU Quick
//   Menu over an overlay that is stuck: anotherMenuShown); its holds go on.
//   Back goes to the menu as a normal press (Nano acts on its release), and held 10 s it is the
//   emergency, as the function button is.
// The menu opening or closing cancels the holds that quit (the function button's, the one Home too, the
// combo's, the Quit Game Button's, Back's long press), and opening under a held function button also a shared
// Back's 4.5 s guarantee. It neither starts nor stops a 10 s emergency: a hold to quit the menu opened
// under has none, so the button is let go and held again. Plain Back's 3 s guarantee goes on. Every
// chord is forgotten when a game starts or ends.
//
// The function button's state goes out too (a Function action on each change, C-9b): down while a
// function button is physically held and padd acts. The session reads it to turn Volume into
// brightness, and tells padd when it did (ChordConfig::fnUsed), which counts as a chord. A clean
// hold goes out beside it (a FunctionHold action, CU-W40-D13-4): the button held on its own over
// a game with the menu hidden and a Nano menu over it, from the press until a chord, the menu
// opening, the hold to quit or the emergency ends it. thimsy-rescue reads it for PLAN D5's
// take-over (the button held 2 s with no summon answered), which on Android nano-rescue times
// from evdev itself; on Linux padd owns the button, so padd publishes the hold. With holdHome the same
// 2 s go Home, which closes the game, so there the take-over is left to a tap that nothing answers.
#pragma once

#include <linux/input.h>

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "NanoDeviceKeysRules.h"
#include "NanoDpadAxis.h"
#include "NanoHotkeyCombo.h"
#include "NanoPadStandard.h"
#include "core/Merger.h"
#include "thimsy/padd_protocol.h"

namespace padd {

using thimsy::padd::kStagePidKey;
using Phys = android::bmap::Phys;

// ---- Nano's rules (nano/NanoDeviceKeysRules.h), by the names padd's code and tests use ----
using android::devkeys::BackRelease;
using android::devkeys::backRelease;
using android::devkeys::functionToSystem;
using android::devkeys::kSharedBackMenuMs;
using android::devkeys::kSharedBackTapMs;

// How long Back is held for the long-press exit over a game: PhoneWindowManager posts its long press
// after SingleKeyGestureDetector.sDefaultLongPressTimeout, AOSP's config_globalActionsKeyTimeout
// (500 ms in AOSP 14's core resources). TODO(Phase 0, PADD-CHORDS): check on a Cube that GammaOS's
// overlay leaves it at 500 (dumpsys window) before a device with Back ships.
constexpr long kLongBackMs = 500;

// The value function + Select writes to persist.gammaos.shader.enable: the other of what it holds,
// read as Android's GetBoolProperty and the plane hook's gs_parse_bool read it (default off). The
// type (persist.gammaos.shader.type) is never written: unset, the readers take CRT Simple
// (nano/shade/GlobalShaderModel.h's gs_type_parse), so the first toggle shows that.
std::string shaderToggled(const std::string& enable);

// Whether sys.thimsy.overlay.path lets Nano's menu over the game: its first word ("a" to "d"; the
// overlay may add a reason after a space, ':' or ',') is set and not "none".
bool overlayReaches(const std::string& path);

struct ChordConfig {
    int hotkey = -1;              // device.json pad.hotkey.button: the built-in pad's function button
    bool hotkeysEnabled = true;   // persist.gammaos.hotkeys.enable (Universal Hotkeys)
    // The hotkey buttons, by position (NanoPadStandard.h); Phys::kCount: none.
    Phys save = Phys::R1;            // persist.gammaos.hotkeys.save
    Phys load = Phys::L1;            // persist.gammaos.hotkeys.load
    Phys fastForward = Phys::R2;     // persist.gammaos.hotkeys.fastforward
    Phys rewind = Phys::L2;          // persist.gammaos.hotkeys.rewind
    Phys quitButton = Phys::kCount;  // persist.gammaos.hotkeys.quit (Quit Game Button, off by default)
    // persist.gammaos.hotkeys.quithold (Hold to Quit): the Quit Game Button must be held 1 s; off, its
    // release quits. The 3 s holds of the function button and the combo do not read it, as on Android.
    bool quitHold = true;
    Phys buttonMap = Phys::South;    // persist.gammaos.hotkeys.buttonmap
    // persist.gammaos.hotkeys.disc (the Disc Swap Button): by position before ABXY Swap, like the
    // Button Map Button, but a hotkey: the profile's disc_next (nano-144's nanoIsDiscButton).
    Phys disc = Phys::West;
    // The hotkey combo in effect (hkcombo::resolve); not enabled: off.
    android::hkcombo::Combo combo;
    bool bindings = true;         // sys.gammaos.bindings.enabled (Controller Bindings)
    bool swap = false;            // persist.gammaos.gamepad.abxy_swap
    // Toolbox's "%s Button Opens Quick Menu" (persist.gammaos.nano.mode_quick_settings) through
    // functionToSystem: off, the function button is the game's over a game (S-9).
    bool fnToSystem = true;
    // device.json pad.hotkey.back: the built-in pad's Back button, by the code padd's pad sends for
    // it (-1: none); pad.hotkey.fallback "back": it doubles as the function button.
    int back = -1;
    bool backFallback = false;
    // A function button and no Back button (devkeys::functionIsHome): held it goes Home, and it is
    // never the game's.
    bool holdHome = false;
    // How long the function button's hold is (devkeys::functionHoldMs): 3 s, or 2 s with holdHome.
    long functionHoldMs = android::devkeys::kFunctionHoldMs;
    // A game runs with no stage: sys.thimsy.game.pid is set (C-7a). The stage's pid comes through
    // Chords::setGameRunning; either one makes padd act.
    bool gameWithoutStage = false;
    // Nano's menu can be drawn over the game (overlayReaches). The default here is Android's world,
    // where the menu always can; chordConfigFrom reads the store, where unset means it cannot.
    bool overlay = true;
    // sys.thimsy.padd.fn_used as last read: a change while the function button is held counts as a
    // chord (the session used Volume as brightness, C-9b).
    std::string fnUsed;
    // persist.gammaos.nano.two_finger_quickmenu (nano/NanoTwoFingerTap.h; off by default): a two-finger
    // tap on the touchscreen over a game opens the Quick Menu (Router::twoFingerTap).
    bool twoFingerTap = false;
};

// The settings from the store: prop gives a key's value, "" when unset. hotkey: device.json's
// pad.hotkey.button; stickClicks: the built-in pad has BTN_THUMBL and BTN_THUMBR (else an L3 + R3
// combo falls back to Start + Select, as on Android); back and backFallback: device.json's
// pad.hotkey.back and its fallback "back". Booleans as hkcombo::boolValue reads them; a hotkey or
// Button Map value as NanoPadStandard.h's standardSettingButton names it (unset: the default; NONE,
// the d-pad or a name no button sends: none, as Nano's settingButton gives); the combo as
// hkcombo::resolve gives it.
ChordConfig chordConfigFrom(const std::function<std::string(const std::string&)>& prop, int hotkey,
                            bool stickClicks, int back = -1, bool backFallback = false);

struct ChordAction {
    // Summon: open a view (summon). Hotkey: a profile action (hotkey). Quit: close the game (the 3 s
    // holds, the Quit Game Button, the long Back). Emergency: the 10 s hold. Shader: function +
    // Select. Back: send the game a Back press and release (key). Function: the function button's
    // state changed (down). FunctionHold: a clean hold started or ended (down; holdSinceMs is when
    // it began, for thimsy-rescue). Menu: ask for the game's own menu (no Nano menu over it).
    // GoHome: Back held 3 s (quitSent: this hold's long press already quit the game), or the function
    // button with holdHome. The menu of L1 + R1 + Start + Select is a Hotkey, "menu".
    // Tap: a combo button was let go and was no hotkey: the game gets a short press of it (key).
    // DpadAxis: D-pad Acts As chosen by its hotkey (key: a dpadaxis::Mode).
    enum class Kind {
        Summon, Hotkey, Quit, Emergency, Shader, Back, Function, FunctionHold, Menu, GoHome, Tap, DpadAxis
    };
    Kind kind = Kind::Summon;
    int summon = 0;       // Summon: 1 Quick Menu, 2 Applications, 3 button map
    int controller = 0;   // the controller that made the chord (Chords::kBuiltIn or a player)
    std::string hotkey;   // Hotkey: save_state, load_state, fast_forward, rewind, disc_next, menu
    int key = -1;         // Back, Tap: the code to send on the controller's pad; DpadAxis: the mode
    bool down = false;    // Function, FunctionHold: held now
    bool quitSent = false;  // GoHome: the long press of the same hold already sent Quit
    int64_t holdSinceMs = 0;  // FunctionHold down: the CLOCK_MONOTONIC ms the hold began
    bool operator==(const ChordAction& o) const {
        return kind == o.kind && summon == o.summon && controller == o.controller && hotkey == o.hotkey &&
               key == o.key && down == o.down && quitSent == o.quitSent && holdSinceMs == o.holdSinceMs;
    }
};

class Chords {
 public:
    static constexpr int kBuiltIn = -1;
    static constexpr int64_t kMs = 1000000;
    // With Hold to Quit on, the Quit Game Button held this long quits (PhoneWindowManager's nanoHotkey;
    // cases.json "chords").
    static constexpr int64_t kQuitButtonNs = 1000 * kMs;

    explicit Chords(ChordConfig config = ChordConfig()) : cfg_(config), game_(config.gameWithoutStage) {}

    // A combo change drops a chord made with the old one (hkcombo::step's rule, applied at once).
    // Universal Hotkeys turned off ends a hold to quit under way, not one Home. A change of fnUsed while
    // the function button is held counts as a chord, and as another key for a held Back. A change of
    // gameWithoutStage that changes whether a game runs forgets every chord and timer.
    void setConfig(const ChordConfig& config);
    // Which codes a controller's pad sends for its positions (core/PadClass.h's padCodesOf). Unset, and
    // kBuiltIn (Thimsy Gamepad, whose external pads Merger already gives by
    // position): gamepad.rst's. Set it before the controller's first keys; controllerGone forgets it.
    void setControllerCodes(int controller, android::bmap::PadCodes codes);
    const ChordConfig& config() const { return cfg_; }
    // The stage runs (its pid is set). A change of whether a game runs forgets every chord and timer.
    void setGameRunning(bool on);
    // The same by the stage's pid ("" for none): another stage's pid forgets every chord and timer too,
    // even when the end of the one before was never seen.
    void setGame(const std::string& stage);
    // A game runs: the stage's, or one with no stage (ChordConfig::gameWithoutStage).
    bool gameRunning() const { return game_; }
    // The game's profile has a "menu" action L1 + R1 + Start + Select sends (HotkeyRouter::opensMenu).
    // button: BTN_START or BTN_SELECT where that one opens the menu in the game by itself, else -1.
    void setOwnMenu(bool on, int button = -1) {
        ownMenu_ = on;
        ownMenuButton_ = button;
    }
    // Browser Mode reads the pad: the combo's two buttons are its, not kept here.
    void setBrowser(bool on) { browser_ = on; }
    // An external controller of player 1's lacks L3 or R3: Start + Select is a hotkey combo too while the one
    // in effect needs them (hkcombo::startSelectToo). A change drops a Start + Select under way.
    void setPadWithoutSticks(bool on);
    // Start + Select is a hotkey combo now, beside config().combo.
    bool startSelectToo() const { return android::hkcombo::startSelectToo(cfg_.combo, padWithoutSticks_); }
    // The combo's buttons held now were used for something else (Mouse Mode's switch, the device going to
    // sleep): let go, the game gets no tap of them.
    void spendCombo();
    // L1 + R1 + Start + Select all came down over a game since the last call: an emulator that has a menu opens it,
    // by its own setting (RetroArch) or by the hotkey that follows.
    bool takeMenuButtons() {
        const bool was = menuButtons_;
        menuButtons_ = false;
        return was;
    }
    // The D-pad Acts As hotkeys act now: the device lacks a stick, and neither the browser nor Mouse Mode has the
    // pad. Off, a direction that waits runs nothing, and the next ones are the game's.
    void setDpadAxis(bool on) { dpadAxis_ = on; }
    // The hook hears the built-in d-pad (Merger::setDpadKeys), whose directions are then no other button to the
    // combo or the function button, as on every pad whose d-pad is an axis. Off, a direction is a button like any
    // other, as PhoneWindowManager takes a d-pad that sends keys (combo_other_buttons in the shared cases).
    void setDpadKeys(bool on) { dpadKeys_ = on; }
    // The menu is shown (intercept on). A change cancels the holds that quit, not the 10 s emergency
    // nor plain Back's 3 s guarantee.
    void setMenuShown(bool shown);
    // Another menu took the pad while one was shown (the CPU Quick Menu over an overlay that is stuck). A
    // function button held now was pressed before that menu: its release opens and closes nothing. Its
    // holds go on (Home, the 10 s emergency).
    void anotherMenuShown();

    // One batch of key edges from one controller (KeyHook's edges). Returns the codes among the
    // presses to keep from that device; the caller keeps their releases too. Runs tick() first.
    std::set<uint16_t> keys(int controller, const std::vector<KeyEdge>& edges, int64_t nowNs,
                            std::vector<ChordAction>* out);
    // Presses kept from this controller's device until now that the game gets after all, by the device's
    // codes (L1 + R1 + Start + Select over RetroArch, hkcombo::kGiveBack), once. The caller stops keeping them in the same
    // batch, so their press goes out with the key that gave them back and their release when it comes.
    std::set<uint16_t> takeGiven(int controller);
    // Buttons the game has that this controller lets go in it now, though they are still held: L1, R1,
    // Start and Select are all down over an emulator with a menu. Once, as gamepad.rst codes (the built-in
    // pad's). The caller keeps them from here on, so their release goes out in the same batch.
    std::set<uint16_t> takeLetGo(int controller);
    // The controller went away: forgets it. Call it before the device reports its
    // releases, so they count as the pad going, not as keys let go.
    void controllerGone(int controller);
    // Some of a controller's keys went without being let go (codes: the device's own): an external pad
    // left Thimsy Gamepad (unplugged, or another player's now) while the built-in controls stay.
    // Forgets them as controllerGone forgets a whole controller: a function button among them is no
    // tap, and a hold it started ends.
    void keysGone(int controller, const std::set<uint16_t>& codes);
    // Moves time on: a hold that reached its time acts. Also sends the function button's state when
    // it changed without a key (a game started or ended, the menu opened, a pad went).
    void tick(int64_t nowNs, std::vector<ChordAction>* out);
    // The next time tick() can act; -1 when nothing is pending.
    int64_t nextDeadlineNs() const;
    // The hotkey combo is armed (tests).
    bool comboArmed() const { return combo_.armed; }
    // A trigger chord is on now: padd acts over a game with the menu hidden, Universal
    // Hotkeys on, and either a function button held and the system's (Toolbox's switch), or
    // the hotkey combo armed with Controller Bindings on, until both of its buttons are let go. The function button counts only when it went
    // down over the game (a hold from under a menu since closed is not one). Android's triggerChordAllowed
    // exactly: Controller Bindings gates the combo's block, not the function button's. The
    // Router tells player 1's Merger when this changes (core/TriggerGate.h, nano/NanoChordAxes.h).
    bool triggerChord() const;
    // The function button's state last sent (a Function action), tests.
    bool functionShown() const { return fnShown_; }
    // A clean hold last sent (a FunctionHold action), tests.
    bool functionHoldShown() const { return fnHoldShown_; }

 private:
    // A function button by its code: BTN_MODE on any pad, the built-in pad's hotkey button, and its
    // Back where Back doubles as one. physFunction counts Back whatever path its press took (the
    // shader chord and the state the session reads go by what is held); isFunction leaves out a Back
    // whose press took Back's own path.
    bool physFunction(int controller, uint16_t code) const;
    bool isFunction(int controller, uint16_t code) const;
    bool isBack(int controller, uint16_t code) const;
    // Back doubles as the function button now (fallback "back" with Toolbox's switch on).
    bool sharedBack() const { return cfg_.backFallback && cfg_.fnToSystem; }
    bool functionHeld() const;
    bool physFunctionHeld() const;
    // padd acts: a game runs or the menu is shown.
    bool acting() const { return game_ || shown_; }
    bool heldOn(int controller, int code) const;
    // Starts Back's 3 s guarantee (backhold::guaranteeDelayMs) from NOW. sharedBack is the device's
    // (cfg_.backFallback: 4.5 s wherever Back doubles as the function button, whatever the menu's
    // state or Toolbox's switch), as Android's NanoKeys.sharedBack is.
    void armGoHome(int64_t now, bool sharedBack);
    // Any key held on any pad, other than code on controller (fnHoldClean_).
    bool otherHeld(int controller, uint16_t code) const;
    // A key on controller that, held before the hotkey combo, stops its hold to quit: Android's
    // ThimsyDeviceKeys.comboOtherButtons (cases.json combo_other_buttons) by the code padd hears.
    // A, B, X, Y, L1, R1, L2, R2, L3, R3, Start and Select by position (NanoPadStandard.h) and the
    // d-pad's keys, less the combo's own two. Home, a function button and the keys no standard pad
    // has (BTN_C, BTN_Z, paddles as BTN_TRIGGER_HAPPY*) never count, as on Android.
    bool comboOtherButton(const android::hkcombo::Combo& combo, int controller, uint16_t code) const;
    // A comboOtherButton held on any pad, other than code on controller.
    bool comboOtherHeld(const android::hkcombo::Combo& combo, int controller, uint16_t code) const;
    // The position games see a key at: after ABXY Swap.
    Phys seenAs(uint16_t code) const;
    // The Disc Swap Button (cfg_.disc), by position before ABXY Swap.
    bool isDiscButton(uint16_t code) const;
    // The universal hotkey a button has (hkcombo::Hotkey): the Disc Swap Button before the swap and ahead
    // of the rest, the others as games see them.
    int hotkeyOf(uint16_t code) const;
    // A key pressed with the function button held: its hotkey waits for its release.
    void waitFor(int controller, uint16_t code, int hotkey);
    // The Quit Game Button's own 1 s, from its press (Hold to Quit).
    void startQuitHold(int controller, uint16_t code, int hotkey, int64_t now);
    void runHotkey(int hotkey, int controller, std::vector<ChordAction>* out);
    // The keys whose hotkeys wait run nothing when they are let go.
    void dropWaits();
    // One key edge through hkcombo::step; returns whether to keep it from the game (its hotkey waits).
    bool comboKey(int controller, uint16_t code, bool down, int64_t now, std::vector<ChordAction>* out);
    // The key for one of the two chords, and one edge through it: combo_, or menuCombo_, which has only the
    // menu unless startSelectToo().
    android::hkcombo::ChordKey chordKey(const android::hkcombo::ChordState& s, const android::hkcombo::Combo& combo,
                                        int controller, uint16_t code, bool down, int64_t now) const;
    bool stepCombo(android::hkcombo::ChordState* s, const android::hkcombo::Combo& combo, int controller,
                   uint16_t code, bool down, int64_t now, std::vector<ChordAction>* out);
    // The combo's buttons went without being let go (codes: gamepad.rst's; null: the whole controller).
    void comboGone(android::hkcombo::ChordState* s, const android::hkcombo::Combo& combo, int controller,
                   const std::set<uint16_t>* codes);
    // A view to open; with the menu hidden and no Nano menu over the game, the tap's Menu instead.
    void summon(int which, int controller, std::vector<ChordAction>* out);
    void action(ChordAction::Kind kind, int controller, std::vector<ChordAction>* out);
    void forget();
    void updateGame();
    // Back's press and release on its own path (it acts on release).
    bool backPress(int64_t now);
    void backReleased(uint16_t code, int64_t now, std::vector<ChordAction>* out);
    // Sends the function button's state when it changed.
    void publishFunction(std::vector<ChordAction>* out);
    // Sends the clean hold's start or end when it changed (thimsy-rescue's D5 take-over).
    void publishHold(int64_t nowNs, std::vector<ChordAction>* out);
    // A direction of the built-in d-pad (BTN_DPAD_*). True: kept from the game.
    bool dpadPress(int controller, uint16_t code, int64_t now, std::vector<ChordAction>* out);
    void dpadRelease(int controller, uint16_t code, int64_t now, std::vector<ChordAction>* out);
    bool press(int controller, uint16_t code, int64_t now, std::vector<ChordAction>* out);
    void release(int controller, uint16_t code, int64_t now, std::vector<ChordAction>* out);

    // A controller's key as the gamepad.rst code of its position (alternative codes too: an Xbox
    // Bluetooth pad's KEY_HOMEPAGE is BTN_MODE, its function button).
    uint16_t standardCode(int controller, uint16_t code) const;

    ChordConfig cfg_;
    std::map<int, android::bmap::PadCodes> codes_;  // controller -> its code family (Standard unset)
    bool stage_ = false;  // the stage's pid is set
    std::string stageId_;  // that pid (setGame)
    bool game_ = false;   // a game runs (the stage's, or one without a stage)
    bool shown_ = false;
    std::map<int, std::set<uint16_t>> held_;  // controller -> keys physically held
    bool dpadAxis_ = false;         // setDpadAxis
    bool dpadKeys_ = false;         // setDpadKeys
    bool menuButtons_ = false;      // takeMenuButtons
    std::set<uint16_t> dpadKept_;   // the directions kept from the game, still held (never in held_)

    bool armed_ = false;      // the function button went down while a game ran or the menu was shown
    // A function button of this hold went down over a game with the menu hidden. False: the hold is the
    // menu's, and makes no chord over the game after the menu closes. The menu opening under a hold leaves it.
    bool fnOverGame_ = false;
    bool chordUsed_ = false;  // something happened while it was held: its release opens nothing
    bool fnBeforeMenu_ = false;  // anotherMenuShown while it was held: the same for its release, not its holds
    bool fnSystem_ = true;    // Toolbox's switch when it was armed: off, its tap opens nothing
    int64_t fnDownAt_ = 0;
    int fnController_ = 0;
    int64_t holdAt_ = -1;       // the 3 s hold to quit, or the 2 s one Home with holdHome
    int64_t emergencyAt_ = -1;  // the 10 s emergency
    int64_t quitButtonAt_ = -1; // the Quit Game Button's 1 s
    int quitButtonController_ = 0;
    uint16_t quitButtonCode_ = 0;

    android::hkcombo::ChordState combo_;  // downDev: the controller each combo button came from
    int64_t comboHoldAt_ = -1;            // the combo's hold to quit
    // Start + Select while it is not the combo: for the menu of L1 + R1 + Start + Select, and a hotkey
    // combo as well with startSelectToo().
    android::hkcombo::ChordState menuCombo_;
    bool padWithoutSticks_ = false;
    bool browser_ = false;
    bool ownMenu_ = false;                // setOwnMenu
    int ownMenuButton_ = -1;

    android::hkcombo::Waits fnWaits_;  // pressed with the function button held (combo_.waits: with the combo)
    // The presses kept from a device: (controller, gamepad.rst code) -> the device's own code. given_: those
    // hkcombo gave back in this batch; giveBack_: by controller, for takeGiven.
    std::map<std::pair<int, uint16_t>, uint16_t> kept_;
    std::set<std::pair<int, uint16_t>> given_;
    std::map<int, std::set<uint16_t>> giveBack_;
    std::map<int, std::set<uint16_t>> letGo_;  // by controller, for takeLetGo

    // Back on its own path (the built-in pad's).
    bool backDown_ = false;   // held, and its press took Back's path
    bool backTaken_ = false;  // kept from the game: its release decides (a game ran, the menu hidden)
    bool backUsed_ = false;   // another key went down, its long press ran, or it made a chord
    int64_t backDownAt_ = 0;
    int64_t longBackAt_ = -1;       // the long-press exit
    int64_t backEmergencyAt_ = -1;  // the 10 s recovery hold with the menu shown
    // Back held 3 s (backhold): when it acts, -1 when not armed or cancelled; and whether this hold's
    // long press sent Quit. It survives the menu opening or closing; a game starting or ending ends it.
    int64_t goHomeAt_ = -1;
    bool backQuitSent_ = false;

    bool fnShown_ = false;  // the function button's state last sent
    // The hold thimsy-rescue may time: the press had no other key held (fnHoldClean_), and it is
    // still armed, unused in a chord, over a game with the menu hidden and a Nano menu over it.
    bool fnHoldClean_ = false;
    bool fnHoldShown_ = false;  // a clean hold last sent
};

}  // namespace padd
