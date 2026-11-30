// The hotkey combo (hotkey_combo_plan.md): the two buttons that stand in for the function button's
// hotkeys and its hold to quit in a game, Start + Select by default. persist.gammaos.hotkeys.combo
// holds two keycode names ("BUTTON_THUMBL+BUTTON_THUMBR") or NONE. Header only and plain C++, so
// Nano, drastic-nano and the host tests share it; ThimsyDeviceKeys.java (PhoneWindowManager) and
// gammapad's BrowserMode follow the same rules, held to the same cases (test/fixtures/devkeys).
#pragma once

#include <string>
#include <vector>

namespace android {
namespace hkcombo {

inline constexpr const char* kProp = "persist.gammaos.hotkeys.combo";
// Before build 43: Start + Select Hotkeys, On or Off. Read only while the combo is unset.
inline constexpr const char* kLegacyProp = "persist.gammaos.hotkeys.startselect";
inline constexpr const char* kDefault = "BUTTON_START+BUTTON_SELECT";
inline constexpr const char* kOff = "NONE";
// A pair with a stick click is a chord only when its second button goes down this soon after the
// first, so a held L3 (sprint) and a later R3 are not one. Start + Select has no window.
inline constexpr long kWindowMs = 200;
// The combo held on its own this long quits, as the function button held (devkeys::kFunctionHoldMs).
inline constexpr long kHoldMs = 3000;

struct Button {
    const char* android;   // Android keycode name without KEYCODE_
    const char* evdev;     // Linux code name, as browser.json names it
    int linuxCode;         // what Nano and drastic-nano read
    int keycode;           // what PhoneWindowManager sees
    const char* label;     // the built-in pad's print (pads.json)
    bool stickClick;
};
// The buttons a combo can be made of, in the order a stored value lists them.
inline constexpr Button kButtons[] = {
    {"BUTTON_START", "BTN_START", 315, 108, "Start", false},
    {"BUTTON_SELECT", "BTN_SELECT", 314, 109, "Select", false},
    {"BUTTON_THUMBL", "BTN_THUMBL", 317, 106, "L3", true},
    {"BUTTON_THUMBR", "BTN_THUMBR", 318, 107, "R3", true},
};
inline constexpr int kButtonCount = 4;

// The kButtons index of a Linux code, -1 for a button no combo can have.
inline int indexOfLinux(int code) {
    for (int i = 0; i < kButtonCount; i++) if (kButtons[i].linuxCode == code) return i;
    return -1;
}

struct Combo {
    bool enabled = false;
    int button[2] = {-1, -1};   // kButtons indexes, the lower first

    bool operator==(const Combo& o) const {
        return enabled == o.enabled && button[0] == o.button[0] && button[1] == o.button[1];
    }
    bool operator!=(const Combo& o) const { return !(*this == o); }
    // The stored value: "BUTTON_START+BUTTON_SELECT", or NONE.
    std::string value() const {
        if (!enabled) return kOff;
        return std::string(kButtons[button[0]].android) + "+" + kButtons[button[1]].android;
    }
    int linuxCode(int i) const { return enabled ? kButtons[button[i]].linuxCode : -1; }
    int keycode(int i) const { return enabled ? kButtons[button[i]].keycode : -1; }
    // Which of the two a Linux code or Android keycode is: 0, 1, or -1 for neither.
    int slotOfLinux(int code) const {
        for (int i = 0; enabled && i < 2; i++) if (kButtons[button[i]].linuxCode == code) return i;
        return -1;
    }
    int slotOfKeycode(int code) const {
        for (int i = 0; enabled && i < 2; i++) if (kButtons[button[i]].keycode == code) return i;
        return -1;
    }
    // The second press must come within kWindowMs: the pair has a stick click.
    bool window() const { return enabled && (kButtons[button[0]].stickClick || kButtons[button[1]].stickClick); }
    // "Start + Select", "L3 + R3"; "" when off.
    std::string label() const {
        if (!enabled) return std::string();
        return std::string(kButtons[button[0]].label) + " + " + kButtons[button[1]].label;
    }
};

inline Combo startSelect() {
    Combo c;
    c.enabled = true;
    c.button[0] = 0;
    c.button[1] = 1;
    return c;
}

// A stored value: two different names of kButtons joined by '+', in either order (KEYCODE_ allowed),
// or NONE. False for anything else.
inline bool parse(const std::string& v, Combo* out) {
    if (v == kOff) {
        *out = Combo();
        return true;
    }
    const size_t plus = v.find('+');
    if (plus == std::string::npos || v.find('+', plus + 1) != std::string::npos) return false;
    auto index = [](std::string name) {
        if (name.compare(0, 8, "KEYCODE_") == 0) name = name.substr(8);
        for (int i = 0; i < kButtonCount; i++) if (name == kButtons[i].android) return i;
        return -1;
    };
    const int a = index(v.substr(0, plus)), b = index(v.substr(plus + 1));
    if (a < 0 || b < 0 || a == b) return false;
    out->enabled = true;
    out->button[0] = a < b ? a : b;
    out->button[1] = a < b ? b : a;
    return true;
}

// A boolean property as property_get_bool and SystemProperties.getBoolean read it: false for
// 0, n, no, false, off; true for 1, y, yes, true, on; else def.
inline bool boolValue(const std::string& v, bool def) {
    if (v == "0" || v == "n" || v == "no" || v == "false" || v == "off") return false;
    if (v == "1" || v == "y" || v == "yes" || v == "true" || v == "on") return true;
    return def;
}

// The combo in effect. combo: persist.gammaos.hotkeys.combo; legacy: Start + Select Hotkeys'
// property, which counts while the combo is unset or not valid (the first boot after the update,
// before Nano migrates it); stickClicks: the device's built-in controller has L3 and R3
// (device_keys.json), else a pair with one is Start + Select.
inline Combo resolve(const std::string& combo, const std::string& legacy, bool stickClicks) {
    Combo c;
    if (!parse(combo, &c)) return boolValue(legacy, true) ? startSelect() : Combo();
    if (c.window() && !stickClicks) return startSelect();
    return c;
}

// ---- the chord over a game (PhoneWindowManager's detector, drastic-nano's) ----

// What the chord asks of its caller after a key.
enum Act : unsigned {
    kPass = 0,
    kStartHold = 1,   // (re)start the hold to quit, kHoldMs from now
    kStopHold = 2,    // cancel a pending hold to quit (done before kStartHold when both are set)
    kHotkey = 4,      // run the hotkey of this key and keep the key from the game, its release too
};

struct ChordState {
    std::string pair;          // the combo's value() the state belongs to
    bool down[2] = {false, false};
    long downAt[2] = {0, 0};   // event time of each press, in ms
    int downDev[2] = {0, 0};   // the controller each was pressed on
    bool armed = false;
    long armedAt = 0;
};

// One key event. slot: which of the combo's buttons it is (Combo::slotOf*), -1 for another key.
// fresh: a press, not a repeat. dev: the controller it came from (one id for every built-in input
// node: both buttons must come from one controller). canArm: the combo may chord now (Controller
// Bindings on, over a game). otherHeld: a pad button other than the combo's two is held (A + B +
// Start + Select resets many games). held: the combo's buttons are physically down (the caller's
// best knowledge). hotkey: this key is a hotkey's button, pressed with hotkeys on.
struct ChordKey {
    int slot = -1;
    bool down = false;
    bool fresh = false;
    long t = 0;
    int dev = 0;
    bool canArm = false;
    bool otherHeld = false;
    bool held[2] = {false, false};
    bool hotkey = false;
};

// Both buttons are pressed and armed: another button pressed now is a hotkey.
inline unsigned step(ChordState& s, const Combo& c, const ChordKey& k) {
    unsigned act = kPass;
    const std::string pair = c.value();
    if (s.pair != pair) {   // the combo changed: a chord made with the old one is dropped
        if (s.armed) act |= kStopHold;
        s = ChordState();
        s.pair = pair;
    }
    if (!c.enabled) return act;
    if (k.slot >= 0) {
        const int me = k.slot, other = 1 - k.slot;
        if (k.down && k.fresh) {
            const bool otherDown = s.down[other];
            s.down[me] = true;
            s.downAt[me] = k.t;
            s.downDev[me] = k.dev;
            // A chord whose key-ups went missing (the overlay holds them back) is over.
            if (s.armed && !k.held[other]) s.armed = false;
            if (s.armed) {
                act |= kStopHold;   // pressed again before both were let go
            } else if (otherDown && k.held[other] && s.downDev[other] == k.dev
                       && (!c.window() || k.t - s.downAt[other] <= kWindowMs) && !k.otherHeld && k.canArm) {
                s.armed = true;
                s.armedAt = k.t;
                act |= kStopHold | kStartHold;
            }
        } else if (!k.down) {
            s.down[me] = false;
            if (s.armed) {
                // Past the hold the quit runs, even if the caller has not got to it yet.
                if (k.t - s.armedAt < kHoldMs) act |= kStopHold;
                if (!s.down[0] && !s.down[1]) s.armed = false;
            }
        }
        return act;
    }
    if (s.armed && k.down && k.fresh) {
        act |= kStopHold;   // any other key ends the hold
        if (!k.held[0] && !k.held[1]) {
            s.armed = false;   // its key-ups went missing
            s.down[0] = s.down[1] = false;
        } else if (k.held[0] && k.held[1] && k.hotkey) {
            act |= kHotkey;
        }
    }
    return act;
}

// ---- RetroArch's own menu combo (hotkey_combo_plan.md D6) ----

// RetroArch ships input_menu_toggle_gamepad_combo = "2" (L3 + R3). While the hotkey combo is L3 + R3
// and Universal Hotkeys is on, Nano moves it to "7" (Hold Start), so a hotkey chord does not open
// RetroArch's menu too, and puts "2" back after. Only a value Nano moved is put back: the marker says
// Nano moved it. It is one marker for all the config files, not one per file: a copy of a moved file
// (RetroArch's folder moved to the card, or back) carries Nano's "7", and that "7" is Nano's too.
inline constexpr const char* kRaComboKey = "input_menu_toggle_gamepad_combo";
inline constexpr const char* kRaComboMovedProp = "persist.gammaos.hotkeys.ra_combo_moved";
inline constexpr const char* kRaComboShipped = "2";
inline constexpr const char* kRaComboMoved = "7";

// The move is wanted: the combo is L3 + R3 and Universal Hotkeys is on.
inline bool raComboActive(const Combo& c, bool hotkeys) {
    return hotkeys && c.enabled && c.button[0] == 2 && c.button[1] == 3;
}

struct RaComboPass {
    std::vector<std::string> write;   // for each file: the value to write, "" to leave it
    bool marked = false;              // the marker after, once the writes are made
};
// One pass over the config files, by their values (cur: "" for a file that has none or could not be
// read). marked: the marker before. A value other than the shipped one, or the moved one with the
// marker, is the user's: never written. The marker stays while a moved value may be left somewhere:
// a "7" in a file, or a file that could not be read.
inline RaComboPass raComboPass(bool active, bool marked, const std::vector<std::string>& cur) {
    RaComboPass p;
    bool moved = false, seven = false, unknown = false;
    for (const auto& v : cur) {
        std::string w;
        if (v.empty()) {
            unknown = true;
        } else if (active && v == kRaComboShipped) {
            w = kRaComboMoved;   // also after RetroArch wrote it back
            moved = true;
        } else if (v == kRaComboMoved) {
            seven = true;
            if (!active && marked) w = kRaComboShipped;
        }
        p.write.push_back(w);
    }
    p.marked = active ? moved || (marked && (seven || unknown)) : marked && unknown;
    return p;
}

// Forgets the chord (the buttons' key-ups will not come: a rescan, the overlay raised).
inline void reset(ChordState& s) {
    const std::string pair = s.pair;
    s = ChordState();
    s.pair = pair;
}

}  // namespace hkcombo
}  // namespace android
