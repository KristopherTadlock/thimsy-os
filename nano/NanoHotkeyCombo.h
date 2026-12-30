// The hotkey combo (hotkey_combo_plan.md): the two buttons that stand in for the function button's
// hotkeys and its hold to quit in a game, Start + Select by default. persist.gammaos.hotkeys.combo
// holds two keycode names ("BUTTON_THUMBL+BUTTON_THUMBR") or NONE. Header only and plain C++, so
// Nano and the host tests share it; ThimsyDeviceKeys.java (PhoneWindowManager) and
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
    int linuxCode;         // what Nano read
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
    // The pair is Start + Select, half of RetroArch's own menu combo (L1 + R1 + Start + Select).
    bool startSelect() const { return enabled && button[0] == 0 && button[1] == 1; }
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

// ---- hotkeys run on release ----

// The universal hotkeys. A key carries the one it was pressed for from its press to its release, so a
// setting changed meanwhile changes nothing for it.
enum Hotkey : int {
    kNoHotkey = 0,
    kSaveState = 1,
    kLoadState = 2,
    kFastForward = 3,
    kRewind = 4,
    kDiscNext = 5,
    kQuitGame = 6,        // the Quit Game Button (held 1 s with Hold to Quit on: that hold is the caller's)
    kApplications = 7,    // function + Start
    kButtonMap = 8,       // function + the Button Map Button
    kShader = 9,          // function + Select
    kSwitchScreen = 10,   // function + the Switch Screen Button (Dual Screen, Android only)
    kMenu = 11,           // L1 + R1 on Start + Select: the running emulator's own menu (step's menu)
    // + a direction of the built-in D-pad, on a device that lacks a stick (NanoDpadAxis.h)
    kDpadAxisLeft = 12,
    kDpadAxisDown = 13,
    kDpadAxisRight = 14,
    kDpadAxisUp = 15,
};

// The keys whose hotkey waits for their release (the owner, 2026-12-27: "hotkeys are always on key
// release"). A key in the list is kept from the game, its release too. Forgetting a wait (clear, drop)
// runs nothing, and the caller still keeps that key's release from the game, so none is left stuck.
struct Waits {
    struct Wait {
        int key = 0;                // the caller's code for the key
        int dev = 0;                // the controller it was pressed on
        int hotkey = kNoHotkey;     // what its release runs
        int shoulder = -1;          // 0 L1, 1 R1 by position, -1 any other
    };
    std::vector<Wait> list;

    bool empty() const { return list.empty(); }
    void add(const Wait& w) {
        drop(w.dev, w.key);   // pressed again with its release missed
        list.push_back(w);
    }
    // The key was let go: the hotkey to run now, kNoHotkey when it was not waiting.
    int letGo(int dev, int key) {
        for (size_t i = 0; i < list.size(); i++) {
            if (list[i].dev != dev || list[i].key != key) continue;
            const int hotkey = list[i].hotkey;
            list.erase(list.begin() + (long)i);
            return hotkey;
        }
        return kNoHotkey;
    }
    // Takes the wait of a shoulder button out of the list; false when it has none, or waits for the menu.
    bool takeShoulder(int shoulder, Wait* out) {
        for (size_t i = 0; i < list.size(); i++) {
            if (list[i].shoulder != shoulder || list[i].hotkey == kMenu) continue;
            *out = list[i];
            list.erase(list.begin() + (long)i);
            return true;
        }
        return false;
    }
    // The menu waits on L1 and R1 together: without one of them it is forgotten.
    void drop(int dev, int key) {
        if (letGo(dev, key) == kMenu) clear();
    }
    void dropDevice(int dev) {
        for (size_t i = list.size(); i-- > 0;) {
            if (list[i].dev == dev) list.erase(list.begin() + (long)i);
        }
    }
    void clear() { list.clear(); }
};

// ---- the chord over a game (PhoneWindowManager's detector) ----

// What the chord asks of its caller after a key.
enum Act : unsigned {
    kPass = 0,
    kStartHold = 1,   // (re)start the hold to quit, kHoldMs from now
    kStopHold = 2,    // cancel a pending hold to quit (done before kStartHold when both are set)
    kHotkey = 4,      // this key's hotkey waited and the key is let go: run ChordState::run now
    kWait = 8,        // keep this press from the game, its release too: its hotkey waits for the release
    kGiveBack = 16,   // the other shoulder button's press was kept (ChordState::give): the game gets it
                      // now, before this one, and its release when it comes
};

struct ChordState {
    std::string pair;          // the combo's value() the state belongs to
    bool down[2] = {false, false};
    long downAt[2] = {0, 0};   // event time of each press, in ms
    int downDev[2] = {0, 0};   // the controller each was pressed on
    bool armed = false;
    long armedAt = 0;
    bool noop = false;         // L1, R1, Start and Select were all down: no other hotkey, and no new chord, until
                               // Start and Select are both up
    bool shoulder[2] = {false, false};   // L1 and R1 are down, by their events, on shoulderDev
    int shoulderDev[2] = {0, 0};
    int shoulderKey[2] = {0, 0};
    Waits waits;
    int run = kNoHotkey;       // kHotkey: the hotkey to run
    Waits::Wait give;          // kGiveBack: the key the game gets
};

// One key event. slot: which of the combo's buttons it is (Combo::slotOf*), -1 for another key.
// fresh: a press, not a repeat. dev: the controller it came from (one id for every built-in input
// node: both buttons must come from one controller). canArm: the combo may chord now (Controller
// Bindings on, over a game). otherHeld: a pad button other than the combo's two is held (A + B +
// Start + Select resets many games). held: the combo's buttons are physically down (the caller's
// best knowledge). key: the caller's code for it. hotkey: the hotkey this key has (Hotkey), pressed
// with hotkeys on; kNoHotkey for none. shoulder: 0 for L1, 1 for R1 (by position), -1 for any other;
// shoulderHeld: L1 and R1 are physically down. menu: the program in front has a menu that L1 + R1 +
// Start + Select opens (its hotkey profile's "menu" action), and hotkeys may run over it now; false for
// RetroArch, which opens its own by itself. menuSlot: which of Start (0) and Select (1) opens that menu in
// the program by itself, at its press (the action's "own_button": Flycast's Select), -1 for neither.
struct ChordKey {
    int slot = -1;
    bool down = false;
    bool fresh = false;
    long t = 0;
    int dev = 0;
    bool canArm = false;
    bool otherHeld = false;
    bool held[2] = {false, false};
    int key = 0;
    int hotkey = kNoHotkey;
    int shoulder = -1;
    bool shoulderHeld[2] = {false, false};
    bool menu = false;
    int menuSlot = -1;
};

// The chord ends: the next one may have hotkeys again.
inline void disarm(ChordState& s) { s.armed = s.noop = false; }

// Whether this press makes L1, R1, Start and Select all down, in whatever order, on one controller. The
// presses must have been seen here: what is physically down is ahead of the events when several come at once.
inline bool lastOfFour(const ChordState& s, const Combo& c, const ChordKey& k) {
    if (!c.startSelect() || !k.down || !k.fresh || (k.slot < 0 && k.shoulder < 0)) return false;
    for (int i = 0; i < 2; i++) {
        if (i != k.slot && !(s.down[i] && s.downDev[i] == k.dev && k.held[i])) return false;
        if (i != k.shoulder && !(s.shoulder[i] && s.shoulderDev[i] == k.dev && k.shoulderHeld[i])) return false;
    }
    return true;
}

// Both buttons are pressed and armed: another button pressed now is a hotkey, which runs once that
// button is let go, the combo's own buttons still held or not. L1 + R1 + Start + Select is the menu
// combo, so with Start + Select a shoulder button's hotkey runs only if the other shoulder button was not
// pressed meanwhile: with both down no hotkey runs, not even another button's that waited (the callers
// drop the Quit Game Button's own hold as noop comes on), until Start and Select are let go. What the four
// do then is the program's. One with a menu (ChordKey::menu) opens it once, as the first of L1 and R1 is let
// go. The last of the four to be pressed, in any order, is kept from the game (kWait with noop on), and the
// caller lets go in it of the ones it has: L1 + R1 + Start + Select together resets many games, and no
// button may stay pressed behind the menu. Where the game already has the button that opens its menu by
// itself (menuSlot), the menu is open and nothing runs: its key would close it again. Any other program
// (RetroArch reads the combo itself) gets all four.
inline unsigned step(ChordState& s, const Combo& c, const ChordKey& k) {
    unsigned act = kPass;
    s.run = kNoHotkey;
    const std::string pair = c.value();
    if (s.pair != pair) {   // the combo changed: a chord made with the old one is dropped
        if (s.armed) act |= kStopHold;
        s = ChordState();
        s.pair = pair;
    }
    if (!c.enabled) return act;
    const bool four = lastOfFour(s, c, k);
    if (k.shoulder >= 0 && (k.down ? k.fresh : s.shoulderDev[k.shoulder] == k.dev)) {
        s.shoulder[k.shoulder] = k.down;
        s.shoulderDev[k.shoulder] = k.dev;
        s.shoulderKey[k.shoulder] = k.key;
    }
    if (four && k.menu) {   // L1 and R1 wait for it now, unless it is open, and nothing else does
        if (k.slot >= 0) {
            s.down[k.slot] = true;
            s.downAt[k.slot] = k.t;
            s.downDev[k.slot] = k.dev;
        }
        const bool opens = !s.noop;   // once, until Start and Select are both up
        s.armed = s.noop = true;
        if (opens) s.waits.clear();
        for (int i = 0; i < 2 && opens && (k.menuSlot < 0 || k.menuSlot == k.slot); i++) {
            s.waits.add({s.shoulderKey[i], k.dev, kMenu, i});
        }
        return act | kStopHold | kWait;
    }
    if (four) {
        s.noop = true;
        if (k.slot >= 0) s.waits.clear();   // (a shoulder button: below, once the other one's is taken)
    }
    if (k.slot >= 0) {
        const int me = k.slot, other = 1 - k.slot;
        if (k.down && k.fresh) {
            const bool otherDown = s.down[other];
            s.down[me] = true;
            s.downAt[me] = k.t;
            s.downDev[me] = k.dev;
            // A chord whose key-ups went missing (the overlay holds them back) is over.
            if ((s.armed || s.noop) && !k.held[other]) {
                disarm(s);
                s.waits.clear();
            }
            if (s.armed) {
                act |= kStopHold;   // pressed again before both were let go
            } else if (otherDown && k.held[other] && s.downDev[other] == k.dev
                       && (!c.window() || k.t - s.downAt[other] <= kWindowMs) && !k.otherHeld && k.canArm && !s.noop) {
                s.armed = true;
                s.armedAt = k.t;
                act |= kStopHold | kStartHold;
            }
        } else if (!k.down) {
            s.down[me] = false;
            if (s.armed) {
                // Past the hold the quit runs, even if the caller has not got to it yet.
                if (k.t - s.armedAt < kHoldMs) act |= kStopHold;
            }
            if (!s.down[0] && !s.down[1]) disarm(s);
        }
        return act;
    }
    if (!k.down) {
        const int hotkey = s.waits.letGo(k.dev, k.key);
        if (hotkey == kMenu) s.waits.clear();   // once: the other shoulder button's release runs nothing
        if (hotkey != kNoHotkey && k.canArm) {   // no longer over the game: forgotten
            s.run = hotkey;
            act |= kHotkey;
        }
        return act;
    }
    if (!k.fresh) return act;
    s.waits.drop(k.dev, k.key);   // pressed again with its release missed
    if (s.armed) {
        act |= kStopHold;   // any other key ends the hold
        if (!k.held[0] && !k.held[1]) {
            disarm(s);   // its key-ups went missing
            s.down[0] = s.down[1] = false;
            s.waits.clear();
            return act;
        }
    }
    const bool both = s.armed && k.held[0] && k.held[1];
    if (k.shoulder >= 0 && c.startSelect()) {
        const int other = 1 - k.shoulder;
        if (s.waits.takeShoulder(other, &s.give)) {
            act |= kGiveBack;
            // With Start or Select up it is not the four yet: the one pressed again may still complete them.
            if (both) s.noop = true;
        } else if (both && s.shoulder[other] && s.shoulderDev[other] == k.dev && k.shoulderHeld[other]) {
            s.noop = true;   // the other one has no hotkey: the game has it already
        }
        if (s.noop) s.waits.clear();   // a third button that was waiting runs nothing either
    }
    if (both && !s.noop && k.hotkey != kNoHotkey) {
        s.waits.add({k.key, k.dev, k.hotkey, k.shoulder});
        act |= kWait;
    }
    return act;
}

// ---- RetroArch's own menu combo (hotkey_combo_plan.md D6) ----

// input_menu_toggle_gamepad_combo: Thimsy's default is "3" (L1 + R1 + Start + Select), which each config file
// got once (Android: nanora::raMenuComboOnce; Linux: the profile's provisioning rule) and which no hotkey
// combo clashes with: those four buttons run no hotkey (step above). A "2" (L3 + R3) is the user's pick, or an
// Android config whose hotkeys the user had changed.
// While the hotkey combo is L3 + R3 and Universal Hotkeys is on, Nano moves a "2" to "7" (Hold Start),
// so a hotkey chord does not open RetroArch's menu too, and puts "2" back after. Only a value Nano
// moved is put back: the marker says Nano moved it. It is one marker for all the config files, not one
// per file: a copy of a moved file (RetroArch's folder moved to the card, or back) carries Nano's "7",
// and that "7" is Nano's too.
inline constexpr const char* kRaComboKey = "input_menu_toggle_gamepad_combo";
inline constexpr const char* kRaComboMovedProp = "persist.gammaos.hotkeys.ra_combo_moved";
inline constexpr const char* kRaComboDefault = "3";   // Thimsy's own, never moved
inline constexpr const char* kRaComboSticks = "2";    // L3 + R3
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
// read). marked: the marker before. A value other than L3 + R3, or the moved one with the
// marker, is the user's: never written. The marker stays while a moved value may be left somewhere:
// a "7" in a file, or a file that could not be read (the one on a card that is out too).
inline RaComboPass raComboPass(bool active, bool marked, const std::vector<std::string>& cur) {
    RaComboPass p;
    bool moved = false, seven = false, unknown = false;
    for (const auto& v : cur) {
        std::string w;
        if (v.empty()) {
            unknown = true;
        } else if (active && v == kRaComboSticks) {
            w = kRaComboMoved;   // also after RetroArch wrote it back
            moved = true;
        } else if (v == kRaComboMoved) {
            seven = true;
            if (!active && marked) w = kRaComboSticks;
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
