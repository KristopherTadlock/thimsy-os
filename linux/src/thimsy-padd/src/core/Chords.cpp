// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Chords.h"

#include "NanoDeviceKeysRules.h"

namespace padd {

namespace devkeys = android::devkeys;
namespace hkcombo = android::hkcombo;
namespace bmap = android::bmap;
namespace pp = thimsy::padd;

ChordConfig chordConfigFrom(const std::function<std::string(const std::string&)>& prop, int hotkey,
                            bool stickClicks) {
    ChordConfig c;
    c.hotkey = hotkey;
    c.hotkeysEnabled = hkcombo::boolValue(prop(pp::kHotkeysEnableKey), true);
    auto button = [&](const char* key, Phys def) {
        const std::string v = prop(key);
        return v.empty() ? def : bmap::standardSettingButton(v);
    };
    c.save = button(pp::kHotkeySaveKey, Phys::R1);
    c.load = button(pp::kHotkeyLoadKey, Phys::L1);
    c.fastForward = button(pp::kHotkeyFastForwardKey, Phys::R2);
    c.rewind = button(pp::kHotkeyRewindKey, Phys::L2);
    c.quitButton = button(pp::kHotkeyQuitKey, Phys::kCount);
    c.quitHold = hkcombo::boolValue(prop(pp::kHotkeyQuitHoldKey), true);
    c.buttonMap = button(pp::kHotkeyButtonMapKey, Phys::South);
    c.combo = hkcombo::resolve(prop(pp::kHotkeyComboKey), prop(pp::kHotkeyStartSelectKey), stickClicks);
    c.bindings = hkcombo::boolValue(prop(pp::kBindingsKey), true);
    c.swap = hkcombo::boolValue(prop(pp::kSwapKey), false);
    return c;
}

void Chords::setConfig(const ChordConfig& config) {
    cfg_ = config;
    // A chord made with another combo is dropped: hkcombo::step does it on the first key after the
    // change; a key that is no combo button's, let go, does nothing else, so this does it now and
    // the old combo's hold cannot fire meanwhile.
    hkcombo::ChordKey none;
    if (hkcombo::step(combo_, cfg_.combo, none) & hkcombo::kStopHold) comboHoldAt_ = -1;
}

void Chords::setControllerCodes(int controller, bmap::PadCodes codes) {
    if (codes == bmap::PadCodes::Standard) codes_.erase(controller);
    else codes_[controller] = codes;
}

uint16_t Chords::standardCode(int controller, uint16_t code) const {
    auto it = codes_.find(controller);
    if (it == codes_.end()) return code;
    return static_cast<uint16_t>(bmap::toStandard(it->second, code, /*alts=*/true));
}

void Chords::forget() {
    armed_ = false;
    chordUsed_ = false;
    holdAt_ = emergencyAt_ = quitButtonAt_ = comboHoldAt_ = -1;
    hkcombo::reset(combo_);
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

bool Chords::otherHeld(int controller, uint16_t code) const {
    for (const auto& c : held_) {
        for (uint16_t k : c.second) {
            if (c.first == controller && k == code) continue;
            return true;
        }
    }
    return false;
}

bool Chords::comboOtherButton(int controller, uint16_t code) const {
    if (isFunction(controller, code) || cfg_.combo.slotOfLinux(code) >= 0) return false;
    switch (code) {
        case BTN_DPAD_UP:
        case BTN_DPAD_DOWN:
        case BTN_DPAD_LEFT:
        case BTN_DPAD_RIGHT:
            return true;  // KEYCODE_DPAD_* (a hat is axes: Android's policy sees no key for it either)
        default:
            break;
    }
    const Phys p = bmap::standardPhysOf(code);
    return p != Phys::kCount && p != Phys::Home;
}

bool Chords::comboOtherHeld(int controller, uint16_t code) const {
    for (const auto& c : held_) {
        for (uint16_t k : c.second) {
            if (c.first == controller && k == code) continue;
            if (comboOtherButton(c.first, k)) return true;
        }
    }
    return false;
}

Phys Chords::seenAs(uint16_t code) const {
    const Phys p = bmap::standardPhysOf(code);
    return cfg_.swap ? bmap::swappedPhys(p) : p;
}

bool Chords::isHotkeyButton(uint16_t code) const {
    const Phys game = seenAs(code);
    if (game == Phys::kCount) return false;
    for (Phys b : {cfg_.save, cfg_.load, cfg_.fastForward, cfg_.rewind, cfg_.quitButton}) {
        if (b == game) return true;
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
    // By the position games see (after ABXY Swap), as Android matches the keycode gammapad gives.
    const Phys game = seenAs(code);
    if (game == Phys::kCount) return;
    const struct {
        Phys button;
        const char* action;
    } hot[] = {{cfg_.save, "save_state"}, {cfg_.load, "load_state"}, {cfg_.fastForward, "fast_forward"},
               {cfg_.rewind, "rewind"}};
    for (const auto& h : hot) {
        if (h.button != game) continue;
        ChordAction a;
        a.kind = ChordAction::Kind::Hotkey;
        a.controller = controller;
        a.hotkey = h.action;
        out->push_back(a);
        return;
    }
    if (cfg_.quitButton == game) {
        quitButtonAt_ = now + kQuitButtonNs;
        quitButtonController_ = controller;
        quitButtonCode_ = code;
    }
}

bool Chords::comboKey(int controller, uint16_t code, bool down, int64_t now, std::vector<ChordAction>* out) {
    // padd's (controller, code, held) state as hkcombo's key. padd hears every edge of every pad, so
    // a press is always fresh and "held" is what the pads really hold; a release counts only from
    // the controller its press came from (several pads at once).
    hkcombo::ChordKey k;
    k.slot = cfg_.combo.slotOfLinux(code);
    if (!down && k.slot >= 0 && combo_.downDev[k.slot] != controller) k.slot = -1;
    k.down = down;
    k.fresh = down;
    k.t = static_cast<long>(now / kMs);
    k.dev = controller;
    k.canArm = game_ && !shown_ && cfg_.hotkeysEnabled && cfg_.bindings;
    // Only the pad buttons Android's comboOtherButtons lists stop it arming (A + B + Start + Select
    // resets many games); a capture button or a paddle held does not, as on Android.
    k.otherHeld = comboOtherHeld(controller, code);
    for (int i = 0; i < 2; ++i) {
        k.held[i] = i == k.slot ? down : heldOn(combo_.downDev[i], cfg_.combo.linuxCode(i));
    }
    k.hotkey = k.canArm && isHotkeyButton(code);
    const unsigned act = hkcombo::step(combo_, cfg_.combo, k);
    if (act & hkcombo::kStopHold) comboHoldAt_ = -1;
    if ((act & hkcombo::kStartHold) && cfg_.quitHold) comboHoldAt_ = now + hkcombo::kHoldMs * kMs;
    if (act & hkcombo::kHotkey) {
        runHotkey(controller, code, now, out);
        return true;
    }
    return false;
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
            // Held on its own: devkeys::functionHold (never Android's HOME here), with Hold to Quit
            // on and the menu hidden; otherwise only the recovery hold gives the pad back.
            const bool canHold = !shown_ && cfg_.quitHold &&
                                 devkeys::functionHold(false, cfg_.hotkeysEnabled) == devkeys::FunctionHold::Quit;
            holdAt_ = canHold && !others ? now + devkeys::kFunctionHoldMs * kMs : -1;
            emergencyAt_ = canHold ? -1 : now + devkeys::kRecoveryHoldMs * kMs;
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
        const Phys p = bmap::standardPhysOf(code);  // before the swap
        if (p == Phys::Start) {
            summon(2, controller, out);
        } else if (p == Phys::Select) {
            // Android's global shader toggle: not on Linux (FEATURE-GAPS Q-15). Withheld.
        } else if (p != Phys::kCount && p == cfg_.buttonMap) {
            summon(3, controller, out);
        } else if (cfg_.hotkeysEnabled) {
            runHotkey(controller, code, now, out);
        }
        return true;  // the game never sees half a chord
    }

    // The hotkey combo, over a game with the menu hidden: both buttons still reach the game.
    return comboKey(controller, code, true, now, out);
}

void Chords::release(int controller, uint16_t code, int64_t now, std::vector<ChordAction>* out) {
    const bool wasFunction = isFunction(controller, code);
    auto it = held_.find(controller);
    if (it != held_.end()) {
        it->second.erase(code);
        if (it->second.empty()) held_.erase(it);
    }
    if (quitButtonAt_ >= 0 && controller == quitButtonController_ && code == quitButtonCode_) quitButtonAt_ = -1;
    comboKey(controller, code, false, now, out);
    if (!wasFunction || functionHeld()) return;
    // The last function button let go: devkeys::functionRelease decides (never Android's HOME here).
    if ((game_ || shown_) && armed_) {
        const long heldMs = static_cast<long>((now - fnDownAt_) / kMs);
        if (devkeys::functionRelease(false, cfg_.hotkeysEnabled, chordUsed_, heldMs) ==
            devkeys::FunctionRelease::QuickMenu) {
            summon(1, fnController_, out);
        }
    }
    armed_ = false;
    chordUsed_ = false;
    holdAt_ = emergencyAt_ = -1;
}

std::set<uint16_t> Chords::keys(int controller, const std::vector<KeyEdge>& edges, int64_t nowNs,
                                std::vector<ChordAction>* out) {
    tick(nowNs, out);
    std::set<uint16_t> keep;
    // Every rule below reads gamepad.rst codes; what to keep is said in the device's own codes.
    for (const KeyEdge& e : edges) {
        if (!e.down) release(controller, standardCode(controller, e.code), nowNs, out);
    }
    // Presses: function buttons first, so a chord pressed in one report still counts.
    std::vector<std::pair<uint16_t, uint16_t>> presses;  // (the device's code, its gamepad.rst code)
    for (const KeyEdge& e : edges) {
        const uint16_t s = standardCode(controller, e.code);
        if (e.down && isFunction(controller, s)) presses.push_back({e.code, s});
    }
    for (const KeyEdge& e : edges) {
        const uint16_t s = standardCode(controller, e.code);
        if (e.down && !isFunction(controller, s)) presses.push_back({e.code, s});
    }
    for (const auto& p : presses) {
        if (press(controller, p.second, nowNs, out)) keep.insert(p.first);
    }
    return keep;
}

void Chords::controllerGone(int controller) {
    held_.erase(controller);
    codes_.erase(controller);
    if (quitButtonAt_ >= 0 && quitButtonController_ == controller) quitButtonAt_ = -1;
    for (int i = 0; i < 2; ++i) {
        if (combo_.downDev[i] == controller) combo_.down[i] = false;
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

void Chords::keysGone(int controller, const std::set<uint16_t>& codes) {
    if (codes.empty()) return;
    auto it = held_.find(controller);
    for (uint16_t c : codes) {
        const uint16_t s = standardCode(controller, c);
        if (it != held_.end()) it->second.erase(s);
        if (quitButtonAt_ >= 0 && quitButtonController_ == controller && quitButtonCode_ == s) quitButtonAt_ = -1;
        const int slot = cfg_.combo.slotOfLinux(s);
        if (slot >= 0 && combo_.downDev[slot] == controller) combo_.down[slot] = false;
    }
    if (it != held_.end() && it->second.empty()) held_.erase(it);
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
    if (due(&comboHoldAt_) && game_ && combo_.armed && heldOn(combo_.downDev[0], cfg_.combo.linuxCode(0)) &&
        heldOn(combo_.downDev[1], cfg_.combo.linuxCode(1))) {
        ChordAction a;
        a.kind = ChordAction::Kind::Quit;
        a.controller = combo_.downDev[0];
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
