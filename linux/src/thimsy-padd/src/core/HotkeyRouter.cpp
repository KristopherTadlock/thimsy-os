// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/HotkeyRouter.h"

#include <dirent.h>
#include <errno.h>
#include <linux/input.h>
#include <string.h>

#include <algorithm>
#include <cctype>
#include <utility>

#include "thimsy/atomic_file.h"

namespace padd {

namespace json = thimsy::json;

// ---- key names ----

namespace {

struct KeyName {
    const char* name;
    uint16_t code;
};

// Android's KeyEvent names (without KEYCODE_) for the keys of a keyboard, as the Linux codes Android's
// Generic.kl gives them, so a profile names the same key on both builds.
constexpr KeyName kKeyNames[] = {
    {"A", KEY_A}, {"B", KEY_B}, {"C", KEY_C}, {"D", KEY_D}, {"E", KEY_E}, {"F", KEY_F}, {"G", KEY_G},
    {"H", KEY_H}, {"I", KEY_I}, {"J", KEY_J}, {"K", KEY_K}, {"L", KEY_L}, {"M", KEY_M}, {"N", KEY_N},
    {"O", KEY_O}, {"P", KEY_P}, {"Q", KEY_Q}, {"R", KEY_R}, {"S", KEY_S}, {"T", KEY_T}, {"U", KEY_U},
    {"V", KEY_V}, {"W", KEY_W}, {"X", KEY_X}, {"Y", KEY_Y}, {"Z", KEY_Z},
    {"0", KEY_0}, {"1", KEY_1}, {"2", KEY_2}, {"3", KEY_3}, {"4", KEY_4}, {"5", KEY_5}, {"6", KEY_6},
    {"7", KEY_7}, {"8", KEY_8}, {"9", KEY_9},
    {"F1", KEY_F1}, {"F2", KEY_F2}, {"F3", KEY_F3}, {"F4", KEY_F4}, {"F5", KEY_F5}, {"F6", KEY_F6},
    {"F7", KEY_F7}, {"F8", KEY_F8}, {"F9", KEY_F9}, {"F10", KEY_F10}, {"F11", KEY_F11}, {"F12", KEY_F12},
    {"SPACE", KEY_SPACE}, {"ENTER", KEY_ENTER}, {"ESCAPE", KEY_ESC}, {"TAB", KEY_TAB},
    {"DEL", KEY_BACKSPACE}, {"FORWARD_DEL", KEY_DELETE}, {"INSERT", KEY_INSERT},
    {"MOVE_HOME", KEY_HOME}, {"MOVE_END", KEY_END}, {"PAGE_UP", KEY_PAGEUP}, {"PAGE_DOWN", KEY_PAGEDOWN},
    {"DPAD_UP", KEY_UP}, {"DPAD_DOWN", KEY_DOWN}, {"DPAD_LEFT", KEY_LEFT}, {"DPAD_RIGHT", KEY_RIGHT},
    {"CTRL_LEFT", KEY_LEFTCTRL}, {"CTRL_RIGHT", KEY_RIGHTCTRL}, {"ALT_LEFT", KEY_LEFTALT},
    {"ALT_RIGHT", KEY_RIGHTALT}, {"SHIFT_LEFT", KEY_LEFTSHIFT}, {"SHIFT_RIGHT", KEY_RIGHTSHIFT},
    {"META_LEFT", KEY_LEFTMETA}, {"META_RIGHT", KEY_RIGHTMETA},
    {"MINUS", KEY_MINUS}, {"EQUALS", KEY_EQUAL}, {"LEFT_BRACKET", KEY_LEFTBRACE},
    {"RIGHT_BRACKET", KEY_RIGHTBRACE}, {"BACKSLASH", KEY_BACKSLASH}, {"SEMICOLON", KEY_SEMICOLON},
    {"APOSTROPHE", KEY_APOSTROPHE}, {"GRAVE", KEY_GRAVE}, {"COMMA", KEY_COMMA}, {"PERIOD", KEY_DOT},
    {"SLASH", KEY_SLASH}, {"BREAK", KEY_PAUSE}, {"SYSRQ", KEY_SYSRQ}, {"SCROLL_LOCK", KEY_SCROLLLOCK},
    {"BACK", KEY_BACK},  // Android's Back, which opens Joey64's pause menu
    {"MENU", KEY_MENU},  // Android's Menu key, which opens M64Plus FZ's menu there
};

constexpr KeyName kModNames[] = {
    {"CTRL", KEY_LEFTCTRL}, {"SHIFT", KEY_LEFTSHIFT}, {"ALT", KEY_LEFTALT}, {"META", KEY_LEFTMETA},
};

std::string upper(std::string_view s) {
    std::string u(s);
    for (char& c : u) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return u;
}

}  // namespace

int keyCodeOfName(std::string_view name) {
    std::string n = upper(name);
    if (n.compare(0, 8, "KEYCODE_") == 0) n = n.substr(8);
    for (const KeyName& k : kKeyNames) {
        if (n == k.name) return k.code;
    }
    return -1;
}

int modifierCodeOfName(std::string_view name) {
    const std::string n = upper(name);
    for (const KeyName& k : kModNames) {
        if (n == k.name) return k.code;
    }
    return -1;
}

const std::set<uint16_t>& routerKeys() {
    static const std::set<uint16_t> keys = [] {
        std::set<uint16_t> s;
        for (const KeyName& k : kKeyNames) s.insert(k.code);
        for (const KeyName& k : kModNames) s.insert(k.code);
        return s;
    }();
    return keys;
}

// ---- profiles ----

namespace {

struct DriverName {
    HotkeyAction::Driver driver;
    const char* name;
};

constexpr DriverName kDrivers[] = {
    {HotkeyAction::Driver::None, "none"},
    {HotkeyAction::Driver::Key, "key"},
    {HotkeyAction::Driver::KeyToggle, "key_toggle"},
    {HotkeyAction::Driver::KeyHold, "key_hold"},
    {HotkeyAction::Driver::KeySequence, "key_sequence"},
    {HotkeyAction::Driver::RetroarchCmd, "retroarch_cmd"},
    {HotkeyAction::Driver::Intent, "intent"},
    {HotkeyAction::Driver::Exit, "exit"},
    {HotkeyAction::Driver::ForceStop, "force_stop"},
};

// RetroArch's commands are words of capitals, digits and '_', perhaps with an argument after a space;
// nothing that could end the stage's packet or start another verb.
bool plainCommand(const std::string& c) {
    if (c.empty() || c.size() > 80) return false;
    for (char ch : c) {
        if (ch < 0x20 || ch > 0x7e) return false;
    }
    return std::isupper(static_cast<unsigned char>(c[0])) != 0;
}

}  // namespace

const char* driverName(HotkeyAction::Driver d) {
    for (const DriverName& n : kDrivers) {
        if (n.driver == d) return n.name;
    }
    return "unknown";
}

HotkeyAction::Driver driverOfName(std::string_view name) {
    for (const DriverName& n : kDrivers) {
        if (name == n.name) return n.driver;
    }
    return HotkeyAction::Driver::Unknown;
}

bool parseHotkeyAction(const json::Value& v, HotkeyAction* out) {
    if (!v.isObject()) return false;
    // A Linux target replaces the action on Linux ("linux" is not a name to use here: GNU C++ may
    // define it as a macro).
    const json::Value* lx = v.find("linux");
    const json::Value& a = lx && lx->isObject() ? *lx : v;
    HotkeyAction r;
    r.driverName = a["driver"].asString("none");
    r.driver = driverOfName(r.driverName);
    auto key = [&r](const json::Value& k) {
        const int code = k.isString() ? keyCodeOfName(k.asString()) : -1;
        if (code < 0) r.badKey = true;
        else r.keys.push_back(static_cast<uint16_t>(code));
    };
    if (r.driver == HotkeyAction::Driver::KeySequence) {
        for (const json::Value& k : a["keys"].elements()) key(k);
        if (r.keys.empty()) r.badKey = true;
        const int64_t gap = a["gap_ms"].asInt(150);
        r.gapMs = static_cast<int>(std::max<int64_t>(0, std::min<int64_t>(gap, HotkeyRouter::kMaxTimeoutMs)));
    } else if (r.driver == HotkeyAction::Driver::Key || r.driver == HotkeyAction::Driver::KeyToggle ||
               r.driver == HotkeyAction::Driver::KeyHold) {
        key(a["key"]);
    }
    for (const json::Value& m : a["mods"].elements()) {
        const int code = m.isString() ? modifierCodeOfName(m.asString()) : -1;
        if (code < 0) r.badKey = true;
        else r.mods.push_back(static_cast<uint16_t>(code));
    }
    r.command = a["command"].asString("");
    const std::string own = a["own_button"].asString("");
    if (own == "BUTTON_START") r.ownButton = BTN_START;
    if (own == "BUTTON_SELECT") r.ownButton = BTN_SELECT;
    if (const json::Value* then = a.find("then")) {
        r.hasThen = true;
        r.thenName = then->asString("");
        r.then = driverOfName(r.thenName);
        const int64_t t = a["timeout_ms"].asInt(3000);
        r.timeoutMs = static_cast<int>(std::max<int64_t>(0, std::min<int64_t>(t, HotkeyRouter::kMaxTimeoutMs)));
    }
    *out = std::move(r);
    return true;
}

bool parseHotkeyProfile(std::string_view text, HotkeyProfile* out, std::string* err) {
    json::Value doc;
    std::string why;
    if (!json::parse(text, &doc, &why)) {
        if (err) *err = why;
        return false;
    }
    if (!doc.isObject()) {
        if (err) *err = "not an object";
        return false;
    }
    HotkeyProfile p;
    p.id = doc["id"].asString("");
    if (p.id.empty()) {
        if (err) *err = "no \"id\"";
        return false;
    }
    p.name = doc["name"].asString(p.id);
    for (const json::Value& pkg : doc["packages"].elements()) {
        if (!pkg.isString()) continue;
        p.packages.push_back(pkg.asString());
        if (pkg.asString() == "*") p.fallback = true;
    }
    for (const json::Value& def : doc["definitions"].elements()) {
        if (def.isString() && !def.asString().empty()) p.definitions.push_back(def.asString());
    }
    for (const json::Member& m : doc["actions"].members()) {
        HotkeyAction a;
        if (parseHotkeyAction(m.value, &a)) p.actions[m.key] = std::move(a);
    }
    *out = std::move(p);
    return true;
}

bool HotkeyProfiles::add(HotkeyProfile p) {
    for (HotkeyProfile& had : profiles_) {
        if (had.id != p.id) continue;
        if (had.definitions.empty()) had.definitions = std::move(p.definitions);
        return false;
    }
    profiles_.push_back(std::move(p));
    return true;
}

const HotkeyProfile* HotkeyProfiles::find(const std::string& id) const {
    for (const HotkeyProfile& p : profiles_) {
        if (p.id == id) return &p;
    }
    return nullptr;
}

const HotkeyProfile& HotkeyProfiles::forDefinition(const std::string& definition) const {
    if (!definition.empty()) {
        if (const HotkeyProfile* p = find(definition)) return *p;
        for (const HotkeyProfile& p : profiles_) {
            for (const std::string& d : p.definitions) {
                if (d == definition) return p;
            }
        }
    }
    for (const HotkeyProfile& p : profiles_) {
        if (p.fallback) return p;
    }
    return builtIn();
}

const HotkeyProfile& HotkeyProfiles::builtIn() {
    static const HotkeyProfile p = [] {
        HotkeyProfile f;
        f.id = "fallback";
        f.name = "Other apps";
        f.packages = {"*"};
        f.fallback = true;
        HotkeyAction none;
        none.driverName = "none";  // as fallback.json spells it, for the log
        for (const char* a : {"save_state", "load_state", "fast_forward", "rewind", "disc_next"}) {
            f.actions[a] = none;
        }
        HotkeyAction quit;
        quit.driver = HotkeyAction::Driver::Exit;
        quit.driverName = "exit";
        f.actions["quit"] = quit;
        return f;
    }();
    return p;
}

std::vector<std::string> hotkeyProfileDirs(bool safeMode) {
    if (safeMode) return {kShippedHotkeyDir};
    return {kUserHotkeyDir, kShippedHotkeyDir};
}

HotkeyProfiles loadHotkeyProfiles(const std::vector<std::string>& dirs, std::vector<std::string>* warnings) {
    HotkeyProfiles set;
    for (const std::string& dir : dirs) {
        DIR* d = opendir(dir.c_str());
        if (!d) continue;  // no such folder: nothing from it
        std::vector<std::string> names;
        while (struct dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n.size() <= 5 || n[0] == '.' || n.compare(n.size() - 5, 5, ".json") != 0) continue;
            if (names.size() >= kMaxHotkeyProfileFiles) {
                if (warnings) warnings->push_back(dir + ": more than " + std::to_string(kMaxHotkeyProfileFiles) +
                                                  " profiles, the rest left out");
                break;
            }
            names.push_back(n);
        }
        closedir(d);
        std::sort(names.begin(), names.end());
        std::vector<HotkeyProfile> own;  // this folder's
        for (const std::string& n : names) {
            const std::string path = dir + "/" + n;
            std::string text, err;
            HotkeyProfile p;
            if (!thimsy::readRegularFile(path, &text, kMaxHotkeyProfileBytes)) {
                const int e = errno;
                if (warnings) warnings->push_back(path + ": can't read: " + strerror(e));
                continue;
            }
            if (!parseHotkeyProfile(text, &p, &err)) {
                if (warnings) warnings->push_back(path + ": " + err);
                continue;
            }
            p.file = path;
            auto same = std::find_if(own.begin(), own.end(), [&p](const HotkeyProfile& o) { return o.id == p.id; });
            if (same == own.end()) {
                own.push_back(std::move(p));
                continue;
            }
            if (warnings) warnings->push_back(same->file + ": left out, " + path + " has the same id");
            *same = std::move(p);
        }
        for (HotkeyProfile& p : own) set.add(std::move(p));  // a user file with a shipped id came first and wins
    }
    return set;
}

// ---- the router ----

void HotkeyRouter::note(const std::string& text, std::vector<HotkeyOut>* out) {
    HotkeyOut o;
    o.kind = HotkeyOut::Kind::Note;
    o.text = text;
    out->push_back(std::move(o));
}

void HotkeyRouter::press(const std::vector<uint16_t>& mods, uint16_t code, std::vector<OutEvent>* ev) {
    auto down = [&](uint16_t c) {
        if (down_[c]++ == 0) ev->push_back(OutEvent{Dev::Keys, EV_KEY, c, 1});
    };
    for (uint16_t m : mods) down(m);
    down(code);
}

void HotkeyRouter::release(const std::vector<uint16_t>& mods, uint16_t code, std::vector<OutEvent>* ev) {
    auto up = [&](uint16_t c) {
        auto it = down_.find(c);
        if (it == down_.end()) return;
        if (--it->second > 0) return;
        down_.erase(it);
        ev->push_back(OutEvent{Dev::Keys, EV_KEY, c, 0});
    };
    up(code);
    for (auto m = mods.rbegin(); m != mods.rend(); ++m) up(*m);
}

void HotkeyRouter::flush(std::vector<OutEvent>* ev, std::vector<HotkeyOut>* out) {
    if (ev->empty()) return;
    ev->push_back(OutEvent{Dev::Keys, EV_SYN, SYN_REPORT, 0});
    HotkeyOut o;
    o.kind = HotkeyOut::Kind::Keys;
    o.keys.swap(*ev);
    out->push_back(std::move(o));
    ev->clear();
}

void HotkeyRouter::tap(uint16_t code, const std::vector<uint16_t>& mods, int64_t now, std::vector<HotkeyOut>* out) {
    std::vector<OutEvent> ev;
    // The same key tapped again before its release: let go first, so the game sees a second press.
    for (auto it = taps_.begin(); it != taps_.end();) {
        if (it->code != code) {
            ++it;
            continue;
        }
        release(it->mods, it->code, &ev);
        it = taps_.erase(it);
    }
    flush(&ev, out);
    press(mods, code, &ev);
    flush(&ev, out);
    Tap t;
    t.code = code;
    t.mods = mods;
    t.upAt = now + kTapNs;
    taps_.push_back(t);
}

void HotkeyRouter::releaseTaps(int64_t upTo, bool all, std::vector<HotkeyOut>* out) {
    std::vector<OutEvent> ev;
    for (auto it = taps_.begin(); it != taps_.end();) {
        if (!all && it->upAt > upTo) {
            ++it;
            continue;
        }
        release(it->mods, it->code, &ev);
        it = taps_.erase(it);
    }
    flush(&ev, out);
}

void HotkeyRouter::releaseHolds(std::vector<HotkeyOut>* out) {
    if (holds_.empty()) return;
    std::vector<OutEvent> ev;
    for (const auto& h : holds_) release(h.second.mods, h.second.code, &ev);
    holds_.clear();
    flush(&ev, out);
}

void HotkeyRouter::dropAll(std::vector<HotkeyOut>* out) {
    releaseTaps(0, /*all=*/true, out);
    releaseHolds(out);
    seq_ = Sequence();
    queued_.clear();
    thens_.clear();
    thaw_ = Thaw();
    quitting_ = false;
}

void HotkeyRouter::setGame(const std::string& definition, const std::string& launch, int64_t nowNs,
                           std::vector<HotkeyOut>* out) {
    (void)nowNs;
    if (definition == definition_ && launch == launch_) return;
    // Another app or another launch: what this one held goes, nothing waits for it.
    dropAll(out);
    definition_ = definition;
    launch_ = launch;
}

bool HotkeyRouter::opensMenu() const {
    const HotkeyProfile& p = profile();
    const auto it = p.actions.find("menu");
    if (it == p.actions.end() || it->second.badKey || it->second.keys.empty()) return false;
    switch (it->second.driver) {
        case HotkeyAction::Driver::Key:
        case HotkeyAction::Driver::KeyToggle:
        case HotkeyAction::Driver::KeyHold:
        case HotkeyAction::Driver::KeySequence:
            return true;
        default:
            return false;
    }
}

bool HotkeyRouter::hasMenu() const {
    const HotkeyProfile& p = profile();
    const auto it = p.actions.find("menu");
    return it != p.actions.end() && it->second.driver != HotkeyAction::Driver::None;
}

int HotkeyRouter::menuButton() const {
    const HotkeyProfile& p = profile();
    const auto it = p.actions.find("menu");
    return it == p.actions.end() ? -1 : it->second.ownButton;
}

void HotkeyRouter::setHeld(bool menu, bool asleep, int64_t nowNs, std::vector<HotkeyOut>* out) {
    const bool was = held();
    if (asleep && !asleep_) releaseHolds(out);  // the screen goes off
    menu_ = menu;
    asleep_ = asleep;
    if (was && !held()) freedAt_ = nowNs;
    if (!thaw_.action.empty()) {
        // An action asked for while held waits for the menu to close, then for the thaw.
        if (held()) thaw_.at = -1;
        else if (was) thaw_.at = nowNs + kThawNs;
    }
    if (!seq_.active) return;
    if (held()) {
        seq_.deferred = true;
        seq_.heldBack = true;
    } else if (was || seq_.deferred) {
        // Back in front: the rest goes once the game has been resumed.
        seq_.deferred = false;
        seq_.nextAt = nowNs + kThawNs;
    }
}

void HotkeyRouter::menuOpened(int64_t nowNs, std::vector<HotkeyOut>* out) {
    (void)nowNs;
    releaseHolds(out);
    if (seq_.active) seq_.deferred = seq_.heldBack = true;
}

void HotkeyRouter::run(const std::string& action, int64_t nowNs, std::vector<HotkeyOut>* out) {
    const HotkeyProfile& p = profile();
    const bool quit = action == "quit";
    if (quit) {
        // Quit lets every tap and hold go at once and holds back a sequence's rest; it never waits.
        // The rest goes on after the thaw's wait if the game is still there: an emulator's own quit key
        // may ask first, and the player say no. Once the game is told to close it waits (runPlain).
        releaseTaps(0, /*all=*/true, out);
        releaseHolds(out);
        queued_.clear();
        if (seq_.active) {
            seq_.heldBack = true;
            seq_.nextAt = nowNs + kThawNs;
        }
    } else if (seq_.active) {
        if (seq_.action == action && seq_.heldBack && seq_.next < seq_.keys.size()) {
            // The same action while its keys wait: they go now, instead of a second sequence.
            seq_.deferred = false;
            seq_.nextAt = nowNs;
            stepSequence(nowNs, out);
            return;
        }
        if (action != "menu") {
            queued_.push_back(action);  // it waits for the sequence to end
            return;
        }
    }
    auto it = p.actions.find(action);
    if (it == p.actions.end()) {
        note(action + " " + p.id + ": not available", out);
        // Quit always has somewhere to go: the stage's close (fallback.json's exit).
        if (quit) runPlain(action, HotkeyAction::Driver::Exit, out);
        return;
    }
    if (quit && closing_ && it->second.hasThen && it->second.then == HotkeyAction::Driver::Exit) {
        // The game was told to end, or has gone and a switch's next is to come: its own key adds nothing,
        // and the exit cannot wait for its time. A switch may be all that is under way, and the player
        // wants out of that too.
        note(action + " " + p.id + ": the game is closing or gone, exit now", out);
        runPlain(action, HotkeyAction::Driver::Exit, out);
        return;
    }
    if (!runAction(action, it->second, nowNs, out) && quit) {
        note(action + " " + p.id + ": closing the game instead", out);
        runPlain(action, HotkeyAction::Driver::Exit, out);
    }
}

void HotkeyRouter::runPlain(const std::string& action, HotkeyAction::Driver d, std::vector<HotkeyOut>* out) {
    HotkeyOut o;
    switch (d) {
        case HotkeyAction::Driver::Exit:
        case HotkeyAction::Driver::ForceStop:
            quitting_ = true;
            if (seq_.active) seq_.deferred = seq_.heldBack = true;
            if (stage_) {
                o.kind = HotkeyOut::Kind::Stage;
                o.text = d == HotkeyAction::Driver::Exit ? "close" : "close now";
            } else {
                o.kind = HotkeyOut::Kind::SessionQuit;
            }
            out->push_back(o);
            return;
        case HotkeyAction::Driver::Intent:
            note(action + ": intent is Android's, nothing sent", out);
            return;
        case HotkeyAction::Driver::None:
            return;
        default:
            note(action + ": " + driverName(d) + " needs its arguments, nothing sent", out);
            return;
    }
}

bool HotkeyRouter::runAction(const std::string& action, const HotkeyAction& a, int64_t now,
                             std::vector<HotkeyOut>* out) {
    const std::string where = action + " " + profile().id + ": ";
    note(where + a.driverName, out);
    if (a.badKey) {
        note(where + "a key name is not known, nothing sent", out);
        return false;
    }
    switch (a.driver) {
        case HotkeyAction::Driver::Key:
        case HotkeyAction::Driver::KeyToggle:
            if (!a.keys.empty()) tap(a.keys[0], a.mods, now, out);
            break;
        case HotkeyAction::Driver::KeyHold: {
            if (a.keys.empty()) break;
            std::vector<OutEvent> ev;
            auto it = holds_.find(action);
            if (it != holds_.end()) {
                release(it->second.mods, it->second.code, &ev);  // toggled off
                holds_.erase(it);
            } else {
                // Another hold starting lets the one before go.
                for (const auto& h : holds_) release(h.second.mods, h.second.code, &ev);
                holds_.clear();
                press(a.mods, a.keys[0], &ev);
                Hold h;
                h.code = a.keys[0];
                h.mods = a.mods;
                holds_[action] = h;
            }
            flush(&ev, out);
            break;
        }
        case HotkeyAction::Driver::KeySequence:
            seq_ = Sequence();
            seq_.active = true;
            seq_.action = action;
            seq_.keys = a.keys;
            seq_.mods = a.mods;
            seq_.gapNs = static_cast<int64_t>(a.gapMs) * kMs;
            seq_.next = 0;
            seq_.nextAt = now;
            seq_.deferred = seq_.heldBack = held();
            if (!seq_.deferred) stepSequence(now, out);
            break;
        case HotkeyAction::Driver::RetroarchCmd:
            if (!plainCommand(a.command)) {
                note(where + "no command, or one that is not plain text", out);
                return false;
            }
            if (!stage_) {
                note(where + "no stage, " + a.command + " not sent", out);
                return false;
            }
            {
                HotkeyOut o;
                o.kind = HotkeyOut::Kind::Stage;
                o.text = "ra " + a.command;
                out->push_back(o);
            }
            break;
        case HotkeyAction::Driver::Intent:
            runPlain(action, a.driver, out);
            return false;
        case HotkeyAction::Driver::Exit:
        case HotkeyAction::Driver::ForceStop:
        case HotkeyAction::Driver::None:
            runPlain(action, a.driver, out);
            break;
        case HotkeyAction::Driver::Unknown:
            note(where + "no such driver", out);
            return false;
    }
    if (a.hasThen) {
        Then t;
        t.driver = a.then;
        t.action = action;
        t.launch = launch_;
        t.at = now + static_cast<int64_t>(a.timeoutMs) * kMs;
        thens_.push_back(t);
    }
    return true;
}

void HotkeyRouter::stepSequence(int64_t now, std::vector<HotkeyOut>* out) {
    while (seq_.active && !seq_.deferred && seq_.nextAt <= now) {
        if (seq_.next >= seq_.keys.size()) {
            endSequence(now, out);
            return;
        }
        tap(seq_.keys[seq_.next], seq_.mods, now, out);
        seq_.heldBack = false;
        ++seq_.next;
        // From this press, not from when it was due: after a stall the next key still comes a gap later.
        // After the last key too: a game that reads its keys once a frame would not see the same key let
        // go and pressed again at once, and a second disc swap would leave RetroArch's tray open.
        seq_.nextAt = now + seq_.gapNs;
    }
}

void HotkeyRouter::endSequence(int64_t now, std::vector<HotkeyOut>* out) {
    seq_ = Sequence();
    // What was pressed meanwhile, in order, until one starts another sequence.
    while (!queued_.empty() && !seq_.active) {
        const std::string next = queued_.front();
        queued_.pop_front();
        run(next, now, out);
    }
}

void HotkeyRouter::runAfterThaw(const std::string& action, int64_t nowNs, std::vector<HotkeyOut>* out) {
    thaw_.action = action;
    if (held()) {
        thaw_.at = -1;  // setHeld starts the thaw wait when the menu closes
        return;
    }
    const int64_t at = freedAt_ < 0 ? nowNs : freedAt_ + kThawNs;
    if (at > nowNs) {
        thaw_.at = at;
        return;
    }
    thaw_ = Thaw();
    run(action, nowNs, out);
}

bool HotkeyRouter::tapKey(uint16_t code, int64_t nowNs, std::vector<HotkeyOut>* out,
                          const std::set<uint16_t>& allowed) {
    if (!allowed.count(code)) return false;
    tap(code, {}, nowNs, out);
    return true;
}

void HotkeyRouter::tick(int64_t nowNs, std::vector<HotkeyOut>* out) {
    const size_t down = taps_.size();
    releaseTaps(nowNs, /*all=*/false, out);
    if (seq_.active && seq_.next >= seq_.keys.size() && taps_.size() < down) {
        // The sequence's last key goes up now, perhaps late: what waits for its end (another disc swap
        // starts with the same key) still comes as long after the release as when the timer is on time.
        seq_.nextAt = std::max(seq_.nextAt, nowNs + std::max<int64_t>(0, seq_.gapNs - kTapNs));
    }
    if (!thaw_.action.empty() && thaw_.at >= 0 && thaw_.at <= nowNs) {
        const std::string action = thaw_.action;
        thaw_ = Thaw();
        run(action, nowNs, out);
    }
    stepSequence(nowNs, out);
    for (auto it = thens_.begin(); it != thens_.end();) {
        if (it->at > nowNs) {
            ++it;
            continue;
        }
        const Then t = *it;
        it = thens_.erase(it);
        if (t.launch.empty() || t.launch != launch_) continue;  // the app went: the fallback is moot
        if (closing_ && t.driver == HotkeyAction::Driver::Exit) {
            // The stage ends the game by itself, to its kill. A close now would only end a switch that waits
            // for that: the game picked next would never start.
            note(t.action + " " + profile().id + ": the game is closing, no exit", out);
            continue;
        }
        note(t.action + " " + profile().id + ": then " + driverName(t.driver), out);
        runPlain(t.action, t.driver, out);
    }
}

bool HotkeyRouter::thenDue(int64_t nowNs) const {
    for (const Then& t : thens_) {
        if (t.at <= nowNs) return true;
    }
    return false;
}

int64_t HotkeyRouter::nextDeadlineNs() const {
    int64_t next = -1;
    auto take = [&next](int64_t at) {
        if (at >= 0 && (next < 0 || at < next)) next = at;
    };
    for (const Tap& t : taps_) take(t.upAt);
    if (seq_.active && !seq_.deferred) take(seq_.nextAt);
    if (!thaw_.action.empty()) take(thaw_.at);
    for (const Then& t : thens_) take(t.at);
    return next;
}

}  // namespace padd
