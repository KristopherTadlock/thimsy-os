// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The hotkey layer (docs/linux/controls.md 6; docs/linux/overlay.md 5.2 and 5.3), ported from
// Android's PhoneWindowManager chord detector as HOTKEYS.md (build 43) describes it, with its
// timings. Pure: key edges and "now" come in, actions and the keys to withhold go out.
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
// external pad's guide button, as BUTTON_MODE from any gamepad is on Android). "Held" is the union
// over every pad, so the function button on one pad and R1 on another is a chord.
//
// Menu hidden (a game in front):
//   function tapped (let go within 3 s, 10 s with Universal Hotkeys off, no key between): summon 1
//   function + Start: summon 2 (Applications); function + Select: nothing (no global shader on
//     Linux, FEATURE-GAPS Q-15); function + the Button Map Button (matched by position, before the
//     swap): summon 3 with the controller. These three work with Universal Hotkeys off.
//   function + a hotkey button (Universal Hotkeys on): its action (save_state, load_state,
//     fast_forward, rewind), matched as games see the button (after ABXY Swap, as Android matches
//     the keycode gammapad gives); the Quit Game Button held 1 s: quit.
//   function held 3 s on its own (Universal Hotkeys and Hold to Quit on): quit. Any other key
//     during the hold cancels it until the function button is let go.
//   function held 10 s with no hold to quit (Universal Hotkeys or Hold to Quit off): the emergency.
//   Every key pressed while the function button is held, and the function button itself, is kept
//   from the game (press and release): the game never sees half a chord. A key already held when
//   the function button went down passes untouched.
//   The hotkey combo (Start + Select by default, or L3 + R3): its two buttons from one controller,
//   no other pad button held, the second within 200 ms of the first for a pair with a stick click,
//   Controller Bindings and Universal Hotkeys on. Both still reach the game. The combo + a hotkey
//   button runs that hotkey (the button is withheld); the combo held 3 s on its own quits. It never
//   opens the Quick Menu over a game.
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
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "core/Merger.h"

namespace padd {

constexpr const char* kStagePidKey = "sys.thimsy.stage.pid";

struct ChordConfig {
    int hotkey = -1;              // device.json pad.hotkey.button: the built-in pad's function button
    bool hotkeysEnabled = true;   // persist.gammaos.hotkeys.enable (Universal Hotkeys)
    int save = BTN_TR;            // persist.gammaos.hotkeys.save; -1: none
    int load = BTN_TL;            // persist.gammaos.hotkeys.load
    int fastForward = BTN_TR2;    // persist.gammaos.hotkeys.fastforward
    int rewind = BTN_TL2;         // persist.gammaos.hotkeys.rewind
    int quitButton = -1;          // persist.gammaos.hotkeys.quit (Quit Game Button, off by default)
    bool quitHold = true;         // persist.gammaos.hotkeys.quithold (Hold to Quit)
    int buttonMap = BTN_SOUTH;    // persist.gammaos.hotkeys.buttonmap: a position; -1: none
    int combo[2] = {BTN_START, BTN_SELECT};  // the hotkey combo; {-1, -1}: off
    bool bindings = true;         // sys.gammaos.bindings.enabled (Controller Bindings)
    bool swap = false;            // persist.gammaos.gamepad.abxy_swap
};

// A boolean property as Android reads one: false for 0, n, no, false, off; true for 1, y, yes,
// true, on; else def (an unset key too).
bool propBool(std::string_view v, bool def);
// A hotkey button's value (an Android keycode name, "BUTTON_R1", KEYCODE_ allowed) as the evdev
// code padd's devices send for it: BUTTON_A..Y are BTN_A..BTN_Y by code, as Android's Generic.kl
// reads them. -1 for NONE and for the d-pad (a hat on padd's devices, never a key, as on Android);
// nullopt for a value it does not know.
std::optional<int> hotkeyButtonCode(std::string_view name);
// The Button Map Button's value: FACE_SOUTH, FACE_EAST, FACE_NORTH, FACE_WEST (positions) or a
// BUTTON_ name as above. -1 for NONE, nullopt for a value it does not know.
std::optional<int> buttonMapCode(std::string_view name);
// The settings from the store: prop gives a key's value, "" when unset. hotkey: device.json's
// pad.hotkey.button; stickClicks: the built-in pad has BTN_THUMBL and BTN_THUMBR (else an L3 + R3
// combo falls back to Start + Select, as on Android). The combo comes from
// persist.gammaos.hotkeys.combo ("BUTTON_START+BUTTON_SELECT", "BUTTON_THUMBL+BUTTON_THUMBR",
// "NONE"); while that is unset or not valid, Start + Select Hotkeys
// (persist.gammaos.hotkeys.startselect) decides between Start + Select and off.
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
    static constexpr int64_t kHoldNs = 3000 * kMs;          // tap limit, hold to quit, combo hold
    static constexpr int64_t kTapLimitOffNs = 10000 * kMs;  // the tap limit with Universal Hotkeys off
    static constexpr int64_t kEmergencyNs = 10000 * kMs;
    static constexpr int64_t kQuitButtonNs = 1000 * kMs;
    static constexpr int64_t kComboWindowNs = 200 * kMs;

    explicit Chords(ChordConfig config = ChordConfig()) : cfg_(config) {}

    void setConfig(const ChordConfig& config);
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
    // The controller went away (its device's releases already came as edges): forgets it.
    void controllerGone(int controller);
    // Moves time on: a hold that reached its time acts.
    void tick(int64_t nowNs, std::vector<ChordAction>* out);
    // The next time tick() can act; -1 when nothing is pending.
    int64_t nextDeadlineNs() const;

 private:
    struct ComboState {
        bool down[2] = {false, false};
        int64_t downAt[2] = {0, 0};
        int dev[2] = {0, 0};
        bool armed = false;
        int64_t armedAt = 0;
    };

    bool isFunction(int controller, uint16_t code) const;
    bool functionHeld() const;
    bool heldOn(int controller, int code) const;
    // Any key held on any pad, other than code on controller and the codes in except on controller.
    bool otherHeld(int controller, uint16_t code, const std::set<int>& except = {}) const;
    int comboSlot(uint16_t code) const;
    bool comboEnabled() const { return cfg_.combo[0] >= 0 && cfg_.combo[1] >= 0; }
    bool comboWindow() const;
    bool isHotkeyButton(uint16_t code) const;
    void runHotkey(int controller, uint16_t code, int64_t now, std::vector<ChordAction>* out);
    void summon(int which, int controller, std::vector<ChordAction>* out);
    void forget();
    bool press(int controller, uint16_t code, int64_t now, std::vector<ChordAction>* out);
    void release(int controller, uint16_t code, int64_t now, std::vector<ChordAction>* out);

    ChordConfig cfg_;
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

    ComboState combo_;
    int64_t comboHoldAt_ = -1;  // the combo's 3 s hold to quit
};

}  // namespace padd
