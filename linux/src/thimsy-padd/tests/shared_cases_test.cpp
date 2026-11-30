// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The hotkey layer held to the cases Android is held to (OA-72, OA-73): Nano's
// nano/test/fixtures/devkeys/cases.json, which ThimsyDeviceKeys.java, Nano's host tests and
// drastic-nano run as well. Each section drives core/Chords.h the way the daemon does (key edges
// from a controller, time), so these show that padd decides as Android does, not only that the
// shared headers are right:
//   function_release   the function button pressed at t and let go at t + held ("used": another key
//                      between); want quick_menu is a summon 1
//   function_hold      the function button held on its own for devkeys::kFunctionHoldMs; want quit
//   hotkey_combo       the store's values through chordConfigFrom to the combo in effect
//   combo_step         key sequences through the combo over a game; start_hold is the hold to quit
//                      pending 3 s on, stop_hold a hold cancelled, hotkey a hotkey run and its key
//                      kept from the game
//   combo_other_buttons  the pad buttons (Android keycodes) whose being held keeps the combo from
//                      arming: each held, then the combo pressed
//   chords            the rules Android keeps in ThimsyHotkeyController, by position
// Cases about an Android HOME function key, repeats or key-ups that went missing are Android's
// alone: padd has no HOME key, and hears every edge of every pad. They are counted, not run.
#include <linux/input.h>
#include <stdlib.h>

#include <map>
#include <set>
#include <string>
#include <vector>

#include "NanoDeviceKeysRules.h"
#include "core/Chords.h"
#include "gtest/gtest.h"
#include "padd_test_util.h"
#include "thimsy/atomic_file.h"
#include "thimsy/json.h"

using namespace padd;
using thimsy::json::Value;

namespace {

constexpr int64_t kMs = Chords::kMs;
constexpr int kPad = Chords::kBuiltIn;

// nano/test/fixtures (THIMSY_NANO_FIXTURES, set by the Makefile and CTest).
std::string fixturesDir() {
    const char* d = getenv("THIMSY_NANO_FIXTURES");
    return d && *d ? d : padd_test::tracesDir() + "/../../../../../nano/test/fixtures";
}

const Value& cases() {
    static Value doc;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        std::string text, err;
        if (!thimsy::readFile(fixturesDir() + "/devkeys/cases.json", &text) || !thimsy::json::parse(text, &doc, &err)) {
            doc = Value();
        }
    }
    return doc;
}

std::string fmt(const ChordAction& a) {
    switch (a.kind) {
        case ChordAction::Kind::Summon: return "summon " + std::to_string(a.summon);
        case ChordAction::Kind::Hotkey: return "hotkey " + a.hotkey;
        case ChordAction::Kind::Quit: return "quit";
        case ChordAction::Kind::Emergency: return "emergency";
    }
    return "?";
}

bool has(const std::vector<ChordAction>& out, ChordAction::Kind kind, int summon = 0) {
    for (const ChordAction& a : out) {
        if (a.kind == kind && (kind != ChordAction::Kind::Summon || a.summon == summon)) return true;
    }
    return false;
}

bool contains(const Value& list, const char* s) {
    for (const Value& v : list.elements()) {
        if (v.asString() == s) return true;
    }
    return false;
}

// A step's key name as the code padd's devices send: a position through NanoPadStandard.h, the
// function button as BTN_MODE (the built-in pad's in these tests).
int codeOf(const std::string& key) {
    static const std::map<std::string, Phys> kPos = {
        {"south", Phys::South}, {"east", Phys::East},   {"north", Phys::North},   {"west", Phys::West},
        {"a", Phys::South},     {"l1", Phys::L1},       {"r1", Phys::R1},         {"l2", Phys::L2},
        {"r2", Phys::R2},       {"l3", Phys::L3},       {"r3", Phys::R3},         {"start", Phys::Start},
        {"select", Phys::Select},
    };
    if (key == "function") return BTN_MODE;
    auto it = kPos.find(key);
    return it == kPos.end() ? -1 : android::bmap::standardEvdevOf(it->second);
}

Phys physOf(const std::string& key) { return android::bmap::standardPhysOf(codeOf(key)); }

ChordConfig withFunction() {
    ChordConfig c;
    c.hotkey = BTN_MODE;
    return c;
}

}  // namespace

TEST(SharedCases, TheFileLoads) {
    ASSERT_TRUE(cases().isObject()) << fixturesDir() << "/devkeys/cases.json";
    for (const char* section :
         {"function_release", "function_hold", "hotkey_combo", "combo_step", "combo_other_buttons", "chords"}) {
        EXPECT_GT(cases()[section].size(), 0u) << section;
    }
}

TEST(SharedCases, FunctionRelease) {
    int run = 0, androidOnly = 0;
    for (const Value& c : cases()["function_release"].elements()) {
        if (c["home"].asBool()) {
            ++androidOnly;  // Android's HOME key: no function key on Linux is one
            continue;
        }
        const int64_t held = c["held"].asInt();
        SCOPED_TRACE("hotkeys " + std::to_string(c["hotkeys"].asBool()) + " used " +
                     std::to_string(c["used"].asBool()) + " held " + std::to_string(held));
        ChordConfig cfg = withFunction();
        cfg.hotkeysEnabled = c["hotkeys"].asBool();
        Chords chords(cfg);
        chords.setGameRunning(true);
        std::vector<ChordAction> out;
        const int64_t t0 = 1000;  // so a negative held lets go before the press, as the case means
        chords.keys(kPad, {{BTN_MODE, true}}, t0 * kMs, &out);
        if (c["used"].asBool()) {
            chords.keys(kPad, {{BTN_NORTH, true}}, (t0 + 1) * kMs, &out);  // no hotkey's button
            chords.keys(kPad, {{BTN_NORTH, false}}, (t0 + 2) * kMs, &out);
        }
        chords.keys(kPad, {{BTN_MODE, false}}, (t0 + held) * kMs, &out);
        const bool menu = has(out, ChordAction::Kind::Summon, 1);
        EXPECT_EQ(menu ? std::string("quick_menu") : std::string("nothing"), c["want"].asString());
        ++run;
    }
    EXPECT_GE(run, 7);
    EXPECT_GE(androidOnly, 1);
}

TEST(SharedCases, FunctionHold) {
    int run = 0;
    for (const Value& c : cases()["function_hold"].elements()) {
        if (c["home"].asBool()) continue;  // Android's HOME key
        SCOPED_TRACE("hotkeys " + std::to_string(c["hotkeys"].asBool()));
        ChordConfig cfg = withFunction();
        cfg.hotkeysEnabled = c["hotkeys"].asBool();
        Chords chords(cfg);
        chords.setGameRunning(true);
        std::vector<ChordAction> out;
        chords.keys(kPad, {{BTN_MODE, true}}, 0, &out);
        chords.tick(android::devkeys::kFunctionHoldMs * kMs, &out);
        const bool quit = has(out, ChordAction::Kind::Quit);
        EXPECT_EQ(quit ? std::string("quit") : std::string("nothing"), c["want"].asString());
        ++run;
    }
    EXPECT_EQ(run, 2);
}

TEST(SharedCases, HotkeyComboFromTheStore) {
    int run = 0;
    for (const Value& c : cases()["hotkey_combo"].elements()) {
        SCOPED_TRACE(c["name"].asString());
        std::map<std::string, std::string> p = {{thimsy::padd::kHotkeyComboKey, c["combo"].asString()},
                                                {thimsy::padd::kHotkeyStartSelectKey, c["legacy"].asString()}};
        auto prop = [&](const std::string& k) {
            auto it = p.find(k);
            return it == p.end() ? std::string() : it->second;
        };
        const bool stickClicks = c["stick_clicks"].asBool(true);
        const ChordConfig cfg = chordConfigFrom(prop, BTN_MODE, stickClicks);
        EXPECT_EQ(cfg.combo.value(), c["want"].asString());
        EXPECT_EQ(cfg.combo.window(), c["window"].asBool());
        ++run;
    }
    EXPECT_GE(run, 19);
}

TEST(SharedCases, ComboStep) {
    int run = 0, androidOnly = 0;
    for (const Value& seq : cases()["combo_step"].elements()) {
        const std::string name = seq["name"].asString();
        bool skip = false;
        for (const Value& st : seq["steps"].elements()) {
            if (st.find("held") || (st.find("fresh") && !st["fresh"].asBool())) skip = true;
        }
        if (skip) {
            ++androidOnly;
            continue;
        }
        ChordConfig cfg = withFunction();
        ASSERT_TRUE(android::hkcombo::parse(seq["combo"].asString(), &cfg.combo)) << name;
        // A step's hotkey: true key must be a hotkey's button (R1 is Save State's by default; any
        // other is made Load State's), and no other key may be one.
        for (const Value& st : seq["steps"].elements()) {
            if (st["hotkey"].asBool() && physOf(st["key"].asString()) != cfg.save) cfg.load = physOf(st["key"].asString());
        }
        Chords chords(cfg);
        chords.setGameRunning(true);
        std::map<int, std::set<int>> held;  // what the test's pads hold, by controller
        int n = 0;
        for (const Value& st : seq["steps"].elements()) {
            SCOPED_TRACE(name + ", step " + std::to_string(n++));
            const int64_t t = st["t"].asInt();
            if (st.find("combo")) ASSERT_TRUE(android::hkcombo::parse(st["combo"].asString(), &cfg.combo));
            cfg.bindings = st["can_arm"].asBool(true);  // Controller Bindings off: the combo cannot chord
            chords.setConfig(cfg);
            const int dev = static_cast<int>(st["dev"].asInt(0));
            const int controller = dev == 0 ? kPad : dev;
            const int code = codeOf(st["key"].asString());
            const bool down = st["down"].asBool();
            std::vector<ChordAction> out;
            // other_held false: no pad button other than the combo's is held (the case's state is
            // the chord's alone); padd's is what the pads hold, so the test lets go of the rest.
            for (auto& c : held) {
                for (auto it = c.second.begin(); it != c.second.end();) {
                    const int k = *it;
                    if (cfg.combo.slotOfLinux(k) >= 0 || (c.first == controller && k == code)) {
                        ++it;
                        continue;
                    }
                    chords.keys(c.first, {{static_cast<uint16_t>(k), false}}, t * kMs, &out);
                    it = c.second.erase(it);
                }
            }
            if (st["other_held"].asBool()) chords.keys(controller, {{BTN_WEST, true}}, t * kMs, &out);
            out.clear();
            const std::set<uint16_t> keep = chords.keys(controller, {{static_cast<uint16_t>(code), down}}, t * kMs, &out);
            if (down) held[controller].insert(code);
            else held[controller].erase(code);
            const Value& want = st["want"];
            EXPECT_EQ(chords.comboArmed(), st["armed"].asBool());
            const bool hotkey = contains(want, "hotkey");
            EXPECT_EQ(has(out, ChordAction::Kind::Hotkey), hotkey);
            if (down) EXPECT_EQ(keep.count(static_cast<uint16_t>(code)) > 0, hotkey);
            if (contains(want, "start_hold")) {
                EXPECT_EQ(chords.nextDeadlineNs(), (t + android::hkcombo::kHoldMs) * kMs);
            } else if (contains(want, "stop_hold")) {
                EXPECT_EQ(chords.nextDeadlineNs(), -1);
            }
            if (st["other_held"].asBool()) {
                std::vector<ChordAction> none;
                chords.keys(controller, {{BTN_WEST, false}}, t * kMs, &none);
            }
        }
        ++run;
    }
    EXPECT_GE(run, 12);
    EXPECT_GE(androidOnly, 1);
}

namespace {

// An Android keycode as the code a padd device sends for that button: by position through
// NanoPadStandard.h; the d-pad's keys as BTN_DPAD_*, BUTTON_C and BUTTON_Z as BTN_C and BTN_Z (the
// codes Android's Generic.kl gives those keycodes). -1 for any other.
int evdevOfKeycode(int keycode) {
    namespace akey = android::bmap::akey;
    switch (keycode) {
        case akey::kDpadUp: return BTN_DPAD_UP;
        case akey::kDpadDown: return BTN_DPAD_DOWN;
        case akey::kDpadLeft: return BTN_DPAD_LEFT;
        case akey::kDpadRight: return BTN_DPAD_RIGHT;
        case akey::kButtonC: return BTN_C;
        case akey::kButtonZ: return BTN_Z;
        default: break;
    }
    for (const android::bmap::StandardButton& b : android::bmap::kStandardButtons) {
        if (b.keycode == keycode) return b.evdev;
    }
    return -1;
}

// code held on holder first (none when -1), then the combo's two buttons pressed on the built-in
// pad over a game: whether the combo armed.
bool armsWith(const android::hkcombo::Combo& combo, int holder, int code) {
    ChordConfig cfg = withFunction();
    cfg.combo = combo;
    Chords chords(cfg);
    chords.setGameRunning(true);
    std::vector<ChordAction> out;
    if (code >= 0) chords.keys(holder, {{static_cast<uint16_t>(code), true}}, 0, &out);
    chords.keys(kPad, {{static_cast<uint16_t>(combo.linuxCode(0)), true}}, 10 * kMs, &out);
    chords.keys(kPad, {{static_cast<uint16_t>(combo.linuxCode(1)), true}}, 20 * kMs, &out);
    return chords.comboArmed();
}

bool listed(const Value& list, int keycode) {
    for (const Value& v : list.elements()) {
        if (v.asInt() == keycode) return true;
    }
    return false;
}

}  // namespace

TEST(SharedCases, ComboOtherButtons) {
    namespace akey = android::bmap::akey;
    int run = 0;
    for (const Value& c : cases()["combo_other_buttons"].elements()) {
        const std::string name = c["combo"].asString();
        android::hkcombo::Combo combo;
        ASSERT_TRUE(android::hkcombo::parse(name, &combo)) << name;
        EXPECT_TRUE(armsWith(combo, kPad, -1)) << name << ": nothing else held";
        // has: held on the pad, the combo does not arm.
        for (const Value& v : c["has"].elements()) {
            const int code = evdevOfKeycode(static_cast<int>(v.asInt()));
            ASSERT_GE(code, 0) << name << ": keycode " << v.asInt();
            EXPECT_FALSE(armsWith(combo, kPad, code)) << name << ": keycode " << v.asInt() << " held";
        }
        // lacks: the combo's own buttons are not others; one held on another pad leaves it arming.
        for (const Value& v : c["lacks"].elements()) {
            const int code = evdevOfKeycode(static_cast<int>(v.asInt()));
            ASSERT_GE(code, 0) << name << ": keycode " << v.asInt();
            EXPECT_GE(combo.slotOfLinux(code), 0) << name << ": keycode " << v.asInt();
            EXPECT_TRUE(armsWith(combo, 2, code)) << name << ": keycode " << v.asInt() << " held on another pad";
        }
        // A pad button in neither list (BUTTON_C, BUTTON_Z) held leaves it arming, as on Android.
        // BUTTON_MODE is the function button on padd, so it never reaches the combo.
        for (int keycode : {static_cast<int>(akey::kButtonC), static_cast<int>(akey::kButtonZ)}) {
            if (listed(c["has"], keycode) || listed(c["lacks"], keycode)) continue;
            EXPECT_TRUE(armsWith(combo, kPad, evdevOfKeycode(keycode))) << name << ": keycode " << keycode << " held";
        }
        ++run;
    }
    EXPECT_EQ(run, 2);
}

TEST(SharedCases, Chords) {
    int run = 0;
    for (const Value& c : cases()["chords"].elements()) {
        SCOPED_TRACE(c["name"].asString());
        std::map<std::string, std::string> p;
        auto flag = [&](const char* field, const char* key) {
            if (c.find(field)) p[key] = c[field].asBool() ? "1" : "0";
        };
        auto value = [&](const char* field, const char* key) {
            if (c.find(field)) p[key] = c[field].asString();
        };
        flag("hotkeys", thimsy::padd::kHotkeysEnableKey);
        flag("quithold", thimsy::padd::kHotkeyQuitHoldKey);
        flag("swap", thimsy::padd::kSwapKey);
        value("save", thimsy::padd::kHotkeySaveKey);
        value("load", thimsy::padd::kHotkeyLoadKey);
        value("fastforward", thimsy::padd::kHotkeyFastForwardKey);
        value("rewind", thimsy::padd::kHotkeyRewindKey);
        value("quit", thimsy::padd::kHotkeyQuitKey);
        value("buttonmap", thimsy::padd::kHotkeyButtonMapKey);
        auto prop = [&](const std::string& k) {
            auto it = p.find(k);
            return it == p.end() ? std::string() : it->second;
        };
        Chords chords(chordConfigFrom(prop, BTN_MODE, true));
        chords.setGameRunning(c["game"].asBool(true));
        chords.setMenuShown(c["menu"].asBool(false));
        std::vector<ChordAction> out;
        for (const Value& st : c["steps"].elements()) {
            const int64_t t = st["t"].asInt();
            if (st["tick"].asBool()) {
                chords.tick(t * kMs, &out);
                continue;
            }
            const int code = codeOf(st["key"].asString());
            ASSERT_GE(code, 0) << st["key"].asString();
            chords.keys(kPad, {{static_cast<uint16_t>(code), st["down"].asBool()}}, t * kMs, &out);
        }
        std::vector<std::string> got, want;
        for (const ChordAction& a : out) got.push_back(fmt(a));
        for (const Value& w : c["want"].elements()) want.push_back(w.asString());
        EXPECT_EQ(got, want);
        ++run;
    }
    EXPECT_GE(run, 20);
}
