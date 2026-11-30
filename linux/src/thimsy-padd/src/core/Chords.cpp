// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Chords.h"

#include <algorithm>

namespace padd {
namespace {

std::string_view withoutKeycodePrefix(std::string_view name) {
    if (name.substr(0, 8) == "KEYCODE_") name.remove_prefix(8);
    return name;
}

struct Named {
    const char* name;
    int code;
};

// Android keycode names (Generic.kl's codes) of the buttons padd's devices send as keys.
const Named kButtons[] = {
    {"BUTTON_A", BTN_A},          {"BUTTON_B", BTN_B},          {"BUTTON_X", BTN_X},
    {"BUTTON_Y", BTN_Y},          {"BUTTON_L1", BTN_TL},        {"BUTTON_R1", BTN_TR},
    {"BUTTON_L2", BTN_TL2},       {"BUTTON_R2", BTN_TR2},       {"BUTTON_THUMBL", BTN_THUMBL},
    {"BUTTON_THUMBR", BTN_THUMBR}, {"BUTTON_START", BTN_START}, {"BUTTON_SELECT", BTN_SELECT},
    {"BUTTON_MODE", BTN_MODE},
};

// The combo's possible buttons (NanoHotkeyCombo.h's kButtons): Start, Select, L3, R3.
int comboButton(std::string_view name) {
    name = withoutKeycodePrefix(name);
    if (name == "BUTTON_START") return BTN_START;
    if (name == "BUTTON_SELECT") return BTN_SELECT;
    if (name == "BUTTON_THUMBL") return BTN_THUMBL;
    if (name == "BUTTON_THUMBR") return BTN_THUMBR;
    return -1;
}

bool isStickClick(int code) { return code == BTN_THUMBL || code == BTN_THUMBR; }

}  // namespace

bool propBool(std::string_view v, bool def) {
    if (v == "0" || v == "n" || v == "no" || v == "false" || v == "off") return false;
    if (v == "1" || v == "y" || v == "yes" || v == "true" || v == "on") return true;
    return def;
}

std::optional<int> hotkeyButtonCode(std::string_view name) {
    name = withoutKeycodePrefix(name);
    if (name == "NONE") return -1;
    if (name.substr(0, 5) == "DPAD_") return -1;  // a hat on padd's devices, never a key
    for (const Named& b : kButtons) {
        if (name == b.name) return b.code;
    }
    return std::nullopt;
}

std::optional<int> buttonMapCode(std::string_view name) {
    if (name == "FACE_SOUTH") return BTN_SOUTH;
    if (name == "FACE_EAST") return BTN_EAST;
    if (name == "FACE_NORTH") return BTN_NORTH;
    if (name == "FACE_WEST") return BTN_WEST;
    return hotkeyButtonCode(name);
}

ChordConfig chordConfigFrom(const std::function<std::string(const std::string&)>& prop, int hotkey,
                            bool stickClicks) {
    ChordConfig c;
    c.hotkey = hotkey;
    c.hotkeysEnabled = propBool(prop("persist.gammaos.hotkeys.enable"), true);
    auto button = [&](const char* key, int def) {
        std::string v = prop(key);
        std::optional<int> code = hotkeyButtonCode(v);
        return v.empty() || !code ? def : *code;
    };
    c.save = button("persist.gammaos.hotkeys.save", BTN_TR);
    c.load = button("persist.gammaos.hotkeys.load", BTN_TL);
    c.fastForward = button("persist.gammaos.hotkeys.fastforward", BTN_TR2);
    c.rewind = button("persist.gammaos.hotkeys.rewind", BTN_TL2);
    c.quitButton = button("persist.gammaos.hotkeys.quit", -1);
    c.quitHold = propBool(prop("persist.gammaos.hotkeys.quithold"), true);
    {
        std::string v = prop("persist.gammaos.hotkeys.buttonmap");
        std::optional<int> code = buttonMapCode(v);
        c.buttonMap = v.empty() || !code ? BTN_SOUTH : *code;
    }
    // The combo, as NanoHotkeyCombo.h's resolve(): two different combo buttons joined by '+', or
    // NONE; anything else falls back to Start + Select Hotkeys' On (Start + Select) or Off.
    std::string combo = prop("persist.gammaos.hotkeys.combo");
    size_t plus = combo.find('+');
    int a = -1, b = -1;
    bool parsed = false;
    if (combo == "NONE") {
        parsed = true;
    } else if (plus != std::string::npos && combo.find('+', plus + 1) == std::string::npos) {
        a = comboButton(std::string_view(combo).substr(0, plus));
        b = comboButton(std::string_view(combo).substr(plus + 1));
        parsed = a >= 0 && b >= 0 && a != b;
    }
    if (!parsed) {
        bool on = propBool(prop("persist.gammaos.hotkeys.startselect"), true);
        a = on ? BTN_START : -1;
        b = on ? BTN_SELECT : -1;
    } else if (a >= 0 && (isStickClick(a) || isStickClick(b)) && !stickClicks) {
        a = BTN_START;
        b = BTN_SELECT;
    }
    c.combo[0] = a;
    c.combo[1] = b;
    c.bindings = propBool(prop("sys.gammaos.bindings.enabled"), true);
    c.swap = propBool(prop("persist.gammaos.gamepad.abxy_swap"), false);
    return c;
}

void Chords::setConfig(const ChordConfig& config) {
    bool comboChanged = config.combo[0] != cfg_.combo[0] || config.combo[1] != cfg_.combo[1];
    cfg_ = config;
    if (comboChanged) {
        // A chord made with the old combo is dropped (NanoHotkeyCombo.h's step).
        combo_ = ComboState();
        comboHoldAt_ = -1;
    }
}

void Chords::forget() {
    armed_ = false;
    chordUsed_ = false;
    holdAt_ = emergencyAt_ = quitButtonAt_ = comboHoldAt_ = -1;
    combo_ = ComboState();
}

void Chords::setGameRunning(bool on) {
    if (on == game_) return;
    game_ = on;
    forget();
}

void Chords::setMenuShown(bool shown) {
    if (shown == shown_) return;
    shown_ = shown;
    holdAt_ = quitButtonAt_ = comboHoldAt_ = -1;
    // A function button held across the switch made the switch: its release opens nothing.
    if (functionHeld()) chordUsed_ = true;
}

bool Chords::isFunction(int controller, uint16_t code) const {
    return code == BTN_MODE || (controller == kBuiltIn && cfg_.hotkey >= 0 && code == cfg_.hotkey);
}

bool Chords::functionHeld() const {
    for (const auto& c : held_) {
        for (uint16_t k : c.second) {
            if (isFunction(c.first, k)) return true;
        }
    }
    return false;
}

bool Chords::heldOn(int controller, int code) const {
    auto it = held_.find(controller);
    return code >= 0 && it != held_.end() && it->second.count(static_cast<uint16_t>(code)) > 0;
}

bool Chords::otherHeld(int controller, uint16_t code, const std::set<int>& except) const {
    for (const auto& c : held_) {
        for (uint16_t k : c.second) {
            if (c.first == controller && (k == code || except.count(k))) continue;
            return true;
        }
    }
    return false;
}

int Chords::comboSlot(uint16_t code) const {
    if (!comboEnabled()) return -1;
    if (code == cfg_.combo[0]) return 0;
    if (code == cfg_.combo[1]) return 1;
    return -1;
}

bool Chords::comboWindow() const { return isStickClick(cfg_.combo[0]) || isStickClick(cfg_.combo[1]); }

bool Chords::isHotkeyButton(uint16_t code) const {
    int game = cfg_.swap ? swappedFace(code) : code;
    for (int b : {cfg_.save, cfg_.load, cfg_.fastForward, cfg_.rewind, cfg_.quitButton}) {
        if (b >= 0 && b == game) return true;
    }
    return false;
}

void Chords::summon(int which, int controller, std::vector<ChordAction>* out) {
    ChordAction a;
    a.kind = ChordAction::Kind::Summon;
    a.summon = which;
    a.controller = controller;
    out->push_back(a);
}

void Chords::runHotkey(int controller, uint16_t code, int64_t now, std::vector<ChordAction>* out) {
    // As games see the button: after ABXY Swap (Android matches the keycode gammapad gives).
    int game = cfg_.swap ? swappedFace(code) : code;
    const struct {
        int button;
        const char* action;
    } hot[] = {{cfg_.save, "save_state"}, {cfg_.load, "load_state"}, {cfg_.fastForward, "fast_forward"},
               {cfg_.rewind, "rewind"}};
    for (const auto& h : hot) {
        if (h.button < 0 || h.button != game) continue;
        ChordAction a;
        a.kind = ChordAction::Kind::Hotkey;
        a.controller = controller;
        a.hotkey = h.action;
        out->push_back(a);
        return;
    }
    if (cfg_.quitButton >= 0 && cfg_.quitButton == game) {
        quitButtonAt_ = now + kQuitButtonNs;
        quitButtonController_ = controller;
        quitButtonCode_ = code;
    }
}

bool Chords::press(int controller, uint16_t code, int64_t now, std::vector<ChordAction>* out) {
    const bool firstFunction = isFunction(controller, code) && !functionHeld();
    const bool others = otherHeld(controller, code);
    held_[controller].insert(code);
    // The home: Nano's own chords, nothing withheld. With the menu shown and no game (intercept
    // left on after the stage ended, an overlay crash) the function button still arms, so its 10 s
    // hold turns intercept off, as Android's recovery hold does whenever drop_input is set.
    if (!game_ && !shown_) return false;

    if (isFunction(controller, code)) {
        if (firstFunction) {
            armed_ = true;
            chordUsed_ = false;
            fnDownAt_ = now;
            fnController_ = controller;
            bool canHold = !shown_ && cfg_.hotkeysEnabled && cfg_.quitHold;
            holdAt_ = canHold && !others ? now + kHoldNs : -1;
            emergencyAt_ = canHold ? -1 : now + kEmergencyNs;
            comboHoldAt_ = -1;
        } else {
            chordUsed_ = true;  // a second function button: a chord of nothing
            holdAt_ = -1;
        }
        return true;  // never reaches the game, nor the menu
    }

    if (armed_ && functionHeld()) {
        chordUsed_ = true;
        holdAt_ = -1;  // any other key cancels the hold until the function button is let go
        if (shown_) return false;  // the menu gets it as a normal press
        if (code == BTN_START) {
            summon(2, controller, out);
        } else if (code == BTN_SELECT) {
            // Android's global shader toggle: not on Linux (FEATURE-GAPS Q-15). Withheld.
        } else if (cfg_.buttonMap >= 0 && code == cfg_.buttonMap) {
            summon(3, controller, out);
        } else if (cfg_.hotkeysEnabled) {
            runHotkey(controller, code, now, out);
        }
        return true;  // the game never sees half a chord
    }

    // The hotkey combo (NanoHotkeyCombo.h's step), over a game with the menu hidden.
    const bool canArm = !shown_ && cfg_.hotkeysEnabled && cfg_.bindings && comboEnabled();
    const int slot = comboSlot(code);
    if (slot >= 0) {
        const int other = 1 - slot;
        const bool otherDown = combo_.down[other];
        combo_.down[slot] = true;
        combo_.downAt[slot] = now;
        combo_.dev[slot] = controller;
        const bool otherPhys = heldOn(combo_.dev[other], cfg_.combo[other]);
        if (combo_.armed && !otherPhys) combo_.armed = false;  // its key-ups went missing
        if (combo_.armed) {
            comboHoldAt_ = -1;  // pressed again before both were let go
        } else if (otherDown && otherPhys && combo_.dev[other] == controller &&
                   (!comboWindow() || now - combo_.downAt[other] <= kComboWindowNs) && canArm &&
                   !otherHeld(controller, code, {cfg_.combo[other]})) {
            combo_.armed = true;
            combo_.armedAt = now;
            comboHoldAt_ = cfg_.quitHold ? now + kHoldNs : -1;
        }
        return false;  // both still reach the game
    }
    if (combo_.armed) {
        comboHoldAt_ = -1;  // any other key ends the hold
        bool h0 = heldOn(combo_.dev[0], cfg_.combo[0]);
        bool h1 = heldOn(combo_.dev[1], cfg_.combo[1]);
        if (!h0 && !h1) {
            combo_ = ComboState();
        } else if (h0 && h1 && canArm && isHotkeyButton(code)) {
            runHotkey(controller, code, now, out);
            return true;
        }
    }
    return false;
}

void Chords::release(int controller, uint16_t code, int64_t now, std::vector<ChordAction>* out) {
    const bool wasFunction = isFunction(controller, code);
    auto it = held_.find(controller);
    if (it != held_.end()) {
        it->second.erase(code);
        if (it->second.empty()) held_.erase(it);
    }
    if (quitButtonAt_ >= 0 && controller == quitButtonController_ && code == quitButtonCode_) quitButtonAt_ = -1;
    const int slot = comboSlot(code);
    if (slot >= 0 && combo_.dev[slot] == controller) {
        combo_.down[slot] = false;
        if (combo_.armed) {
            comboHoldAt_ = -1;
            if (!combo_.down[0] && !combo_.down[1]) combo_.armed = false;
        }
    }
    if (!wasFunction || functionHeld()) return;
    // The last function button let go.
    if ((game_ || shown_) && armed_ && !chordUsed_) {
        int64_t limit = cfg_.hotkeysEnabled ? kHoldNs : kTapLimitOffNs;
        if (now - fnDownAt_ < limit) summon(1, fnController_, out);
    }
    armed_ = false;
    chordUsed_ = false;
    holdAt_ = emergencyAt_ = -1;
}

std::set<uint16_t> Chords::keys(int controller, const std::vector<KeyEdge>& edges, int64_t nowNs,
                                std::vector<ChordAction>* out) {
    tick(nowNs, out);
    std::set<uint16_t> keep;
    for (const KeyEdge& e : edges) {
        if (!e.down) release(controller, e.code, nowNs, out);
    }
    // Presses: function buttons first, so a chord pressed in one report still counts.
    std::vector<uint16_t> presses;
    for (const KeyEdge& e : edges) {
        if (e.down && isFunction(controller, e.code)) presses.push_back(e.code);
    }
    for (const KeyEdge& e : edges) {
        if (e.down && !isFunction(controller, e.code)) presses.push_back(e.code);
    }
    for (uint16_t code : presses) {
        if (press(controller, code, nowNs, out)) keep.insert(code);
    }
    return keep;
}

void Chords::controllerGone(int controller) {
    held_.erase(controller);
    if (quitButtonAt_ >= 0 && quitButtonController_ == controller) quitButtonAt_ = -1;
    for (int i = 0; i < 2; ++i) {
        if (combo_.dev[i] == controller) combo_.down[i] = false;
    }
    if (combo_.armed && !combo_.down[0] && !combo_.down[1]) {
        combo_.armed = false;
        comboHoldAt_ = -1;
    }
    if (!functionHeld()) {
        armed_ = false;
        holdAt_ = emergencyAt_ = -1;
    }
}

void Chords::tick(int64_t nowNs, std::vector<ChordAction>* out) {
    auto due = [&](int64_t* at) {
        if (*at < 0 || nowNs < *at) return false;
        *at = -1;
        return true;
    };
    if (due(&holdAt_) && game_ && armed_ && !chordUsed_ && functionHeld()) {
        ChordAction a;
        a.kind = ChordAction::Kind::Quit;
        a.controller = fnController_;
        out->push_back(a);
        chordUsed_ = true;
    }
    if (due(&emergencyAt_) && (game_ || shown_) && armed_ && functionHeld()) {
        ChordAction a;
        a.kind = ChordAction::Kind::Emergency;
        a.controller = fnController_;
        out->push_back(a);
        chordUsed_ = true;
    }
    if (due(&quitButtonAt_) && game_ && heldOn(quitButtonController_, quitButtonCode_)) {
        ChordAction a;
        a.kind = ChordAction::Kind::Quit;
        a.controller = quitButtonController_;
        out->push_back(a);
        chordUsed_ = true;
    }
    if (due(&comboHoldAt_) && game_ && combo_.armed && heldOn(combo_.dev[0], cfg_.combo[0]) &&
        heldOn(combo_.dev[1], cfg_.combo[1])) {
        ChordAction a;
        a.kind = ChordAction::Kind::Quit;
        a.controller = combo_.dev[0];
        out->push_back(a);
    }
}

int64_t Chords::nextDeadlineNs() const {
    int64_t next = -1;
    for (int64_t at : {holdAt_, emergencyAt_, quitButtonAt_, comboHoldAt_}) {
        if (at >= 0 && (next < 0 || at < next)) next = at;
    }
    return next;
}

}  // namespace padd
