// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The hotkey layer (docs/linux/controls.md 6; docs/linux/overlay.md 5.2 and 5.3): Android's
// PhoneWindowManager chord detector as HOTKEYS.md (build 43) describes it. Pure: key edges and "now"
// come in, actions and the keys to withhold go out.
//
// The rules are Nano's own, shared with Android (OA-73), not copied here:
//   - the function button's tap and hold: nano/NanoDeviceKeysRules.h (devkeys::functionRelease,
//     functionHold, kFunctionHoldMs, kRecoveryHoldMs), as Nano, drastic-nano and
//     ThimsyDeviceKeys.java decide them;
//   - the hotkey combo: nano/NanoHotkeyCombo.h (hkcombo::resolve, boolValue, step, kHoldMs and
//     kWindowMs), as Nano, drastic-nano and PhoneWindowManager run it;
//   - which button a hotkey or Button Map setting names: nano/NanoPadStandard.h, the table Nano's
//     standardPadSpec is built from, so a setting is matched by position on every pad (BUTTON_Y is
//     the top button, as Android's keycode is; controls.md test 37). Each controller's keys are first
//     read as the gamepad.rst code of their position through its code family (setControllerCodes,
//     OA-76 Q10): an xpad pad's left button (307) is BTN_WEST here, its top (308) BTN_NORTH, as
//     Android's key layouts name them BUTTON_X and BUTTON_Y.
// What is Linux's alone stays here: which device a key came from (the controller), withholding
// through the devices' KeyHook, the deadlines (the daemon's timer), and the rules Android keeps in
// ThimsyHotkeyController (function + Start, the Button Map Button, the Quit Game Button's 1 s),
// which both are held to through nano/test/fixtures/devkeys/cases.json's "chords" section.
//
// Its input is every padd device's key edges (Merger's and each Mirror's KeyHook), before ABXY Swap
// and before withholding, each with its controller: kBuiltIn for Thimsy Gamepad (all built-in
// source nodes count as one controller, as Android's nanoComboController does), the player number
// for a mirror. It acts only while a game runs (sys.thimsy.stage.pid is set) or the menu is shown;
// on the home nothing is withheld, so Nano's own chords work as today. The menu shown with no game
// (intercept left on after the stage ended: an overlay crash) follows "Menu shown" below, so the
// 10 s emergency hold can still turn intercept off (HOTKEYS.md step 4).
//
// The function button is pad.hotkey.button on the built-in pad, or BTN_MODE on any padd device (an
// external pad's guide button, as BUTTON_MODE from any gamepad is on Android). No function button
// is Android's HOME key on Linux. "Held" is the union over every pad, so the function button on one
// pad and R1 on another is a chord.
//
// Menu hidden (a game in front):
//   function tapped (devkeys::functionRelease: let go within 3 s, 10 s with Universal Hotkeys off,
//     no key between): summon 1
//   function + Start: summon 2 (Applications); function + Select: nothing (no global shader on
//     Linux, FEATURE-GAPS Q-15); function + the Button Map Button (by position, before the swap):
//     summon 3 with the controller. These three work with Universal Hotkeys off.
//   function + a hotkey button (Universal Hotkeys on): its action (save_state, load_state,
//     fast_forward, rewind), matched by the position games see (after ABXY Swap, as Android matches
//     the keycode gammapad gives); the Quit Game Button held 1 s: quit.
//   function held 3 s on its own (devkeys::functionHold, with Hold to Quit on): quit. Any other key
//     during the hold cancels it until the function button is let go.
//   function held 10 s with no hold to quit (Universal Hotkeys or Hold to Quit off): the emergency.
//   Every key pressed while the function button is held, and the function button itself, is kept
//   from the game (press and release): the game never sees half a chord. A key already held when
//   the function button went down passes untouched.
//   The hotkey combo (hkcombo::step): Start + Select by default, or L3 + R3; both still reach the
//   game. The combo + a hotkey button runs that hotkey (the button is withheld); the combo held 3 s
//   on its own quits (with Hold to Quit on). It never opens the Quick Menu over a game.
// Menu shown (intercept on):
//   function tapped: summon 1 (the overlay closes); held 10 s: the emergency; no hold to quit and
//   no hotkeys: a key pressed with the function button goes to the menu as a normal press. The
//   function button never reaches the menu itself.
// A hold timer is cancelled whenever the menu opens or closes, and every chord is forgotten when a
// game starts or ends.
#pragma once

#include <linux/input.h>

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "NanoHotkeyCombo.h"
#include "NanoPadStandard.h"
#include "core/Merger.h"
#include "thimsy/padd_protocol.h"

namespace padd {

using thimsy::padd::kStagePidKey;
using Phys = android::bmap::Phys;

struct ChordConfig {
    int hotkey = -1;              // device.json pad.hotkey.button: the built-in pad's function button
    bool hotkeysEnabled = true;   // persist.gammaos.hotkeys.enable (Universal Hotkeys)
    // The hotkey buttons, by position (NanoPadStandard.h); Phys::kCount: none.
    Phys save = Phys::R1;            // persist.gammaos.hotkeys.save
    Phys load = Phys::L1;            // persist.gammaos.hotkeys.load
    Phys fastForward = Phys::R2;     // persist.gammaos.hotkeys.fastforward
    Phys rewind = Phys::L2;          // persist.gammaos.hotkeys.rewind
    Phys quitButton = Phys::kCount;  // persist.gammaos.hotkeys.quit (Quit Game Button, off by default)
    bool quitHold = true;            // persist.gammaos.hotkeys.quithold (Hold to Quit)
    Phys buttonMap = Phys::South;    // persist.gammaos.hotkeys.buttonmap
    // The hotkey combo in effect (hkcombo::resolve); not enabled: off.
    android::hkcombo::Combo combo = android::hkcombo::startSelect();
    bool bindings = true;         // sys.gammaos.bindings.enabled (Controller Bindings)
    bool swap = false;            // persist.gammaos.gamepad.abxy_swap
};

// The settings from the store: prop gives a key's value, "" when unset. hotkey: device.json's
// pad.hotkey.button; stickClicks: the built-in pad has BTN_THUMBL and BTN_THUMBR (else an L3 + R3
// combo falls back to Start + Select, as on Android). Booleans as hkcombo::boolValue reads them; a
// hotkey or Button Map value as NanoPadStandard.h's standardSettingButton names it (unset: the
// default; NONE, the d-pad or a name no button sends: none, as Nano's settingButton gives); the
// combo as hkcombo::resolve gives it.
ChordConfig chordConfigFrom(const std::function<std::string(const std::string&)>& prop, int hotkey,
                            bool stickClicks);

struct ChordAction {
    enum class Kind { Summon, Hotkey, Quit, Emergency };
    Kind kind = Kind::Summon;
    int summon = 0;       // Summon: 1 Quick Menu, 2 Applications, 3 button map
    int controller = 0;   // the controller that made the chord (Chords::kBuiltIn or a player)
    std::string hotkey;   // Hotkey: save_state, load_state, fast_forward, rewind
    bool operator==(const ChordAction& o) const {
        return kind == o.kind && summon == o.summon && controller == o.controller && hotkey == o.hotkey;
    }
};

class Chords {
 public:
    static constexpr int kBuiltIn = -1;
    static constexpr int64_t kMs = 1000000;
    // The Quit Game Button held this long quits (ThimsyHotkeyController's rule; cases.json "chords").
    static constexpr int64_t kQuitButtonNs = 1000 * kMs;

    explicit Chords(ChordConfig config = ChordConfig()) : cfg_(config) {}

    // A combo change drops a chord made with the old one (hkcombo::step's rule, applied at once).
    void setConfig(const ChordConfig& config);
    // Which codes a controller's pad sends for its positions (core/PadClass.h's padCodesOf for a
    // mirror's pad). Unset, and kBuiltIn (Thimsy Gamepad, whose merged pad Merger already gives by
    // position): gamepad.rst's. Set it before the controller's first keys; controllerGone forgets it.
    void setControllerCodes(int controller, android::bmap::PadCodes codes);
    const ChordConfig& config() const { return cfg_; }
    // A game runs (the stage's pid is set). A change forgets every chord and timer.
    void setGameRunning(bool on);
    bool gameRunning() const { return game_; }
    // The menu is shown (intercept on). A change cancels the hold timers.
    void setMenuShown(bool shown);

    // One batch of key edges from one controller (KeyHook's edges). Returns the codes among the
    // presses to keep from that device; the caller keeps their releases too. Runs tick() first.
    std::set<uint16_t> keys(int controller, const std::vector<KeyEdge>& edges, int64_t nowNs,
                            std::vector<ChordAction>* out);
    // The controller went away: forgets it. Call it before the device reports its releases (a
    // Mirror's drop), so they count as the pad going, not as keys let go.
    void controllerGone(int controller);
    // Some of a controller's keys went without being let go (codes: the device's own): the merged pad
    // left Thimsy Gamepad (unplugged, or moved to its own mirror) while the built-in controls stay.
    // Forgets them as controllerGone forgets a whole controller: a function button among them is no
    // tap, and a hold it started ends.
    void keysGone(int controller, const std::set<uint16_t>& codes);
    // Moves time on: a hold that reached its time acts.
    void tick(int64_t nowNs, std::vector<ChordAction>* out);
    // The next time tick() can act; -1 when nothing is pending.
    int64_t nextDeadlineNs() const;
    // The hotkey combo is armed (tests).
    bool comboArmed() const { return combo_.armed; }

 private:
    bool isFunction(int controller, uint16_t code) const;
    bool functionHeld() const;
    bool heldOn(int controller, int code) const;
    // Any key held on any pad, other than code on controller (a key pressed during the function
    // button's hold cancels it).
    bool otherHeld(int controller, uint16_t code) const;
    // A key on controller that, held, keeps the hotkey combo from chording: Android's
    // ThimsyDeviceKeys.comboOtherButtons (cases.json combo_other_buttons) by the code padd hears.
    // A, B, X, Y, L1, R1, L2, R2, L3, R3, Start and Select by position (NanoPadStandard.h) and the
    // d-pad's keys, less the combo's own two. Home, a function button and the keys no standard pad
    // has (BTN_C, BTN_Z, paddles as BTN_TRIGGER_HAPPY*) never count, as on Android.
    bool comboOtherButton(int controller, uint16_t code) const;
    // A comboOtherButton held on any pad, other than code on controller.
    bool comboOtherHeld(int controller, uint16_t code) const;
    // The position games see a key at: after ABXY Swap.
    Phys seenAs(uint16_t code) const;
    bool isHotkeyButton(uint16_t code) const;
    void runHotkey(int controller, uint16_t code, int64_t now, std::vector<ChordAction>* out);
    // One key edge through hkcombo::step; returns whether to keep it from the game (a hotkey ran).
    bool comboKey(int controller, uint16_t code, bool down, int64_t now, std::vector<ChordAction>* out);
    void summon(int which, int controller, std::vector<ChordAction>* out);
    void forget();
    bool press(int controller, uint16_t code, int64_t now, std::vector<ChordAction>* out);
    void release(int controller, uint16_t code, int64_t now, std::vector<ChordAction>* out);

    // A controller's key as the gamepad.rst code of its position (alternative codes too: an Xbox
    // Bluetooth pad's KEY_HOMEPAGE is BTN_MODE, its function button).
    uint16_t standardCode(int controller, uint16_t code) const;

    ChordConfig cfg_;
    std::map<int, android::bmap::PadCodes> codes_;  // controller -> its code family (Standard unset)
    bool game_ = false;
    bool shown_ = false;
    std::map<int, std::set<uint16_t>> held_;  // controller -> keys physically held

    bool armed_ = false;      // the function button went down while a game ran or the menu was shown
    bool chordUsed_ = false;  // something happened while it was held: its release opens nothing
    int64_t fnDownAt_ = 0;
    int fnController_ = 0;
    int64_t holdAt_ = -1;       // the 3 s hold to quit
    int64_t emergencyAt_ = -1;  // the 10 s emergency
    int64_t quitButtonAt_ = -1; // the Quit Game Button's 1 s
    int quitButtonController_ = 0;
    uint16_t quitButtonCode_ = 0;

    android::hkcombo::ChordState combo_;  // downDev: the controller each combo button came from
    int64_t comboHoldAt_ = -1;            // the combo's hold to quit
};

}  // namespace padd
