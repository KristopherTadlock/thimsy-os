// Custom Button Actions (Gamepad Settings > Button Mapping > Custom Button Actions and Per-App
// Actions; docs/linux/controls.md 11.11; FEATURE-GAPS C-4e, C-4f): the rules Nano's editor writes and
// the pad daemon carries out, header only and plain C++, so Nano's editor (NanoMenuPS3Menu.cpp's
// actLoadRules) and thimsy-padd on Linux read one model of the keys. gammapad reads the same keys on
// Android; it can take this header in place of its own reader after the AOSP job (Android TODO.md).
//
// The keys (Android's names, unchanged): a scope's prefix is persist.gammaos.gamepad. for the global
// rules, or persist.gammaos.gamepad.pa<N>_ for the app or emulator in persist.gammaos.gamepad.pa<N>_pkg
// (at most kMaxScopes, persist.gammaos.gamepad.pa_count of them). Under a prefix: act_count, then for
// each rule i below it (at most kMaxRules) act<i>_code (an evdev key code; a rule with none is
// skipped), act<i>_hold (the long press's time in ms), act<i>_s and act<i>_l (the short and the long
// press's actions). An action is "<type>=<arg>" (parseAction); "" is no action.
//
// When an action fires (Presses): a rule with no long action fires its short one at the press; a rule
// with a long action fires the short one at a release before its hold time, and the long one when the
// button has been held that long (its release then does nothing). A hold of 0 or less is 500 ms, the
// editor's default. The rules for the app or emulator in front take a button's place over the global
// rule for that button (effectiveRules).
#pragma once

#include <cstdint>
#include <cstdlib>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace android {
namespace padactions {

inline constexpr const char* kGlobalPrefix = "persist.gammaos.gamepad.";
inline constexpr const char* kScopeCountKey = "persist.gammaos.gamepad.pa_count";
inline constexpr int kMaxRules = 64;
inline constexpr int kMaxScopes = 20;
inline constexpr int kDefaultHoldMs = 500;

// The key that holds a scope's app or emulator (persist.gammaos.gamepad.pa<N>_pkg).
inline std::string scopeKey(int scope) { return std::string(kGlobalPrefix) + "pa" + std::to_string(scope) + "_pkg"; }
// A scope's prefix: the global one for scope < 0.
inline std::string scopePrefix(int scope) {
    return scope < 0 ? std::string(kGlobalPrefix) : std::string(kGlobalPrefix) + "pa" + std::to_string(scope) + "_";
}
inline std::string countKey(const std::string& prefix) { return prefix + "act_count"; }
// field: "code", "hold", "s" or "l".
inline std::string ruleKey(const std::string& prefix, int i, const char* field) {
    return prefix + "act" + std::to_string(i) + "_" + field;
}

struct Rule {
    int code = 0;
    int hold = 0;   // ms; <= 0 means kDefaultHoldMs when it fires
    std::string s;  // the short press's action
    std::string l;  // the long press's action
    bool operator==(const Rule& o) const { return code == o.code && hold == o.hold && s == o.s && l == o.l; }
};

using Getter = std::function<std::string(const std::string& key)>;

// A decimal number at the front of v, as atoi reads it (0 for none).
inline int number(const std::string& v) { return std::atoi(v.c_str()); }

// The rules under prefix, in their order, as the editor stores them: a rule whose code is not a
// positive number is skipped.
inline std::vector<Rule> loadRules(const Getter& get, const std::string& prefix) {
    std::vector<Rule> out;
    const int n = number(get(countKey(prefix)));
    for (int i = 0; i < n && i < kMaxRules; i++) {
        Rule r;
        r.code = number(get(ruleKey(prefix, i, "code")));
        if (r.code <= 0) continue;
        r.hold = number(get(ruleKey(prefix, i, "hold")));
        r.s = get(ruleKey(prefix, i, "s"));
        r.l = get(ruleKey(prefix, i, "l"));
        out.push_back(r);
    }
    return out;
}

// The scope whose app or emulator is pkg, or -1 (pkg empty, or no scope names it).
inline int scopeFor(const Getter& get, const std::string& pkg) {
    if (pkg.empty()) return -1;
    const int n = number(get(kScopeCountKey));
    for (int i = 0; i < n && i < kMaxScopes; i++) {
        if (get(scopeKey(i)) == pkg) return i;
    }
    return -1;
}

// The rules that act while pkg is in front ("" for none), by button: the global rules, each replaced
// by pkg's own rule for the same button. A rule with neither action is left out.
inline std::map<int, Rule> effectiveRules(const Getter& get, const std::string& pkg) {
    std::map<int, Rule> out;
    for (const Rule& r : loadRules(get, kGlobalPrefix)) {
        if (!r.s.empty() || !r.l.empty()) out[r.code] = r;
    }
    const int scope = scopeFor(get, pkg);
    if (scope >= 0) {
        for (const Rule& r : loadRules(get, scopePrefix(scope))) {
            if (!r.s.empty() || !r.l.empty()) out[r.code] = r;
        }
    }
    return out;
}

// An action's type, from the text before its '='.
enum class Type { None, Key, App, Activity, Prop, Shell, DpadSwap, Unknown };

struct Action {
    Type type = Type::None;
    std::string arg;    // after the first '='
    int key = 0;        // Key: the evdev code (0 when arg is not a positive number)
    std::string name;   // Prop: the key before the second '='
    std::string value;  // Prop: what follows it
};

inline Action parseAction(const std::string& spec) {
    Action a;
    if (spec.empty()) return a;
    const size_t eq = spec.find('=');
    const std::string type = eq == std::string::npos ? spec : spec.substr(0, eq);
    a.arg = eq == std::string::npos ? std::string() : spec.substr(eq + 1);
    if (type == "key") {
        a.type = Type::Key;
        a.key = number(a.arg) > 0 ? number(a.arg) : 0;
    } else if (type == "app") {
        a.type = Type::App;
    } else if (type == "act") {
        a.type = Type::Activity;
    } else if (type == "prop") {
        a.type = Type::Prop;
        const size_t e2 = a.arg.find('=');
        a.name = e2 == std::string::npos ? a.arg : a.arg.substr(0, e2);
        a.value = e2 == std::string::npos ? std::string() : a.arg.substr(e2 + 1);
    } else if (type == "sh") {
        a.type = Type::Shell;
    } else if (type == "dpadswap") {
        a.type = Type::DpadSwap;
    } else {
        a.type = Type::Unknown;
    }
    return a;
}

// What a press of a button with a rule does, over time. The caller feeds each press and release of a
// button that has a rule, and calls tick at nextDeadline(); every call gives the actions that fire, in
// order. A button's press while it is already down is ignored, and so is a release of a button not
// seen pressed. Rules are given by button (effectiveRules); a press keeps the rule it started with.
class Presses {
 public:
    struct Fired {
        int code = 0;
        bool longPress = false;
        std::string spec;
        bool operator==(const Fired& o) const { return code == o.code && longPress == o.longPress && spec == o.spec; }
    };

    void setRules(std::map<int, Rule> rules) { rules_ = std::move(rules); }
    const std::map<int, Rule>& rules() const { return rules_; }
    bool hasRule(int code) const { return rules_.count(code) != 0; }

    std::vector<Fired> press(int code, int64_t nowMs) {
        std::vector<Fired> out;
        auto it = rules_.find(code);
        if (it == rules_.end() || held_.count(code)) return out;
        Held h;
        h.rule = it->second;
        h.downMs = nowMs;
        if (h.rule.l.empty()) {
            h.done = true;  // no long action: the short one fires now
            if (!h.rule.s.empty()) out.push_back(Fired{code, false, h.rule.s});
        }
        held_[code] = h;
        return out;
    }

    std::vector<Fired> release(int code, int64_t nowMs) {
        std::vector<Fired> out = tick(nowMs);
        auto it = held_.find(code);
        if (it == held_.end()) return out;
        if (!it->second.done && !it->second.rule.s.empty()) out.push_back(Fired{code, false, it->second.rule.s});
        held_.erase(it);
        return out;
    }

    std::vector<Fired> tick(int64_t nowMs) {
        std::vector<Fired> out;
        for (auto& [code, h] : held_) {
            if (!h.done && nowMs - h.downMs >= holdMs(h.rule)) {
                h.done = true;
                out.push_back(Fired{code, true, h.rule.l});
            }
        }
        return out;
    }

    // The next time a held button's long action is due, or -1.
    int64_t nextDeadline() const {
        int64_t at = -1;
        for (const auto& [code, h] : held_) {
            (void)code;
            if (h.done) continue;
            const int64_t due = h.downMs + holdMs(h.rule);
            if (at < 0 || due < at) at = due;
        }
        return at;
    }

    // Every held button forgotten, nothing fired (the pad went, or the menu took the pad).
    void clear() { held_.clear(); }
    // One held button forgotten, nothing fired (it went without a release).
    void forget(int code) { held_.erase(code); }
    bool held(int code) const { return held_.count(code) != 0; }

    static int64_t holdMs(const Rule& r) { return r.hold > 0 ? r.hold : kDefaultHoldMs; }

 private:
    struct Held {
        Rule rule;
        int64_t downMs = 0;
        bool done = false;  // its action has fired (or it has none left to fire)
    };
    std::map<int, Rule> rules_;
    std::map<int, Held> held_;
};

// The keyboard, media and system keys an action can tap (evdev codes), the editor's "Keys & Media"
// list, offered beside the gamepad buttons (NanoMenuPS3Menu.cpp's buildActionKeyList). gammapad sends
// them on its companion keyboard; thimsy-padd's Thimsy Keys carries every one, so a Key action reaches
// the program in front and the session acts on the system keys among them (CU-W40-D5-7).
struct ActionKey {
    int code;
    const char* name;
};
inline constexpr ActionKey kActionKeys[] = {
    // System / navigation
    {158,"Back"}, {172,"Home"}, {139,"Menu"}, {217,"Search"}, {171,"Settings"},
    {116,"Power"}, {142,"Sleep"}, {143,"Wake"}, {212,"Camera"},
    {582,"Voice Command"}, {583,"Assistant"}, {226,"Media Key"},
    // Volume / brightness
    {115,"Volume Up"}, {114,"Volume Down"}, {113,"Mute"},
    {225,"Brightness Up"}, {224,"Brightness Down"},
    // Media transport
    {164,"Play / Pause"}, {207,"Play"}, {119,"Pause"}, {128,"Stop"},
    {163,"Next Track"}, {165,"Previous Track"}, {168,"Rewind"}, {208,"Fast Forward"},
    {167,"Record"}, {161,"Eject"},
    // Radios
    {238,"Wi-Fi"}, {237,"Bluetooth"}, {247,"Airplane Mode"},
    // Editing / navigation keys
    {28,"Enter"}, {1,"Escape"}, {15,"Tab"}, {57,"Space"}, {14,"Backspace"}, {111,"Delete"},
    {103,"Up"}, {108,"Down"}, {105,"Left"}, {106,"Right"},
    {104,"Page Up"}, {109,"Page Down"}, {102,"Home Key"}, {107,"End"}, {110,"Insert"},
    {133,"Copy"}, {135,"Paste"}, {137,"Cut"},
    // Function keys
    {59,"F1"}, {60,"F2"}, {61,"F3"}, {62,"F4"}, {63,"F5"}, {64,"F6"},
    {65,"F7"}, {66,"F8"}, {67,"F9"}, {68,"F10"}, {87,"F11"}, {88,"F12"},
    // Apps
    {155,"Email"}, {140,"Calculator"}, {144,"Files"},
    // Digits
    {11,"0"}, {2,"1"}, {3,"2"}, {4,"3"}, {5,"4"}, {6,"5"}, {7,"6"}, {8,"7"}, {9,"8"}, {10,"9"},
    // Letters
    {30,"A"}, {48,"B"}, {46,"C"}, {32,"D"}, {18,"E"}, {33,"F"}, {34,"G"}, {35,"H"},
    {23,"I"}, {36,"J"}, {37,"K"}, {38,"L"}, {50,"M"}, {49,"N"}, {24,"O"}, {25,"P"},
    {16,"Q"}, {19,"R"}, {31,"S"}, {20,"T"}, {22,"U"}, {47,"V"}, {17,"W"}, {45,"X"},
    {21,"Y"}, {44,"Z"},
};

// The other keys thimsy-padd can tap: its hotkey profiles' (core/HotkeyRouter.cpp's kKeyNames) that the
// list above has not. A keyboard's press gives them in the editor's "press to set". padd's
// button_actions_test holds the two lists together to exactly what padd taps (ButtonActions::tapKeys).
inline constexpr int kMoreTapKeys[] = {
    29, 97, 42, 54, 56, 100, 125, 126,           // Ctrl, Shift, Alt and Meta, left and right
    12, 13, 26, 27, 43, 39, 40, 41, 51, 52, 53,  // - = [ ] \ ; ' ` , . /
    99, 70,                                      // SysRq, Scroll Lock
};
inline bool isTapKey(int code) {
    for (const ActionKey& k : kActionKeys)
        if (k.code == code) return true;
    for (int k : kMoreTapKeys)
        if (k == code) return true;
    return false;
}

// A gamepad's button: BTN_JOYSTICK to BTN_THUMBR (every pad's own are in there), or one of the extra
// buttons (BTN_TRIGGER_HAPPY1 to 40). Not a key, a mouse's button or a pen's.
inline bool isPadButton(int code) { return (code >= 0x120 && code <= 0x13e) || (code >= 0x2c0 && code <= 0x2e7); }

// What the editor's "press a button" screen does with a press where thimsy-padd carries out the rules.
enum class Capture {
    Take,    // the button or key is stored
    Refuse,  // it could never work: the screen says so and waits for another
    Leave,   // the screen closes and nothing is stored
};
// The button to map. padd's rules see the gamepad's buttons only: a volume button, a keyboard's key or a
// mouse's button would be listed and never fire. The function button is never a rule's either
// (ButtonActions::keys). That one, Power, Back and Escape close the screen, so that it holds up neither
// the Quick Menu nor somebody whose device has no Select in reach.
inline Capture captureSource(int code, bool functionButton) {
    constexpr int kEsc = 1, kPower = 116, kBack = 158, kMode = 0x13c;
    if (functionButton || code == kMode || code == kPower || code == kBack || code == kEsc) return Capture::Leave;
    return isPadButton(code) ? Capture::Take : Capture::Refuse;
}
// The button or key an action taps: a gamepad's button (Guide too), or a key Thimsy Keys carries.
inline Capture captureTarget(int code) {
    return isPadButton(code) || isTapKey(code) ? Capture::Take : Capture::Refuse;
}

}  // namespace padactions
}  // namespace android
