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
//   back_release      Back let go after held (devkeys::backRelease, nano/NanoDeviceKeysRules.h,
//                     the one copy Android's Nano and padd compile): the rule, and Back through the layer
// And Merge Controllers, player numbers and the External Controllers sub-section's reassignments:
// tests/traces/players/plan_v1_cases.json through the Router (core/PadPlanV1.h);
// and the drivers' code families (OA-76 Q10): nano/test/fixtures/padcodes/drivers.json through the
// hotkey layer and the mirror.
// Cases about an Android HOME function key, repeats or key-ups that went missing are Android's
// alone: padd has no HOME key, and hears every edge of every pad. They are counted, not run.
#include <linux/input.h>
#include <stdlib.h>

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "NanoDeviceKeysRules.h"
#include "core/Chords.h"
#include "core/InputCodes.h"
#include "core/Mirror.h"
#include "core/PadClass.h"
#include "core/PadSpec.h"
#include "core/Players.h"
#include "core/Router.h"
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
        case ChordAction::Kind::Shader: return "shader";
        case ChordAction::Kind::Back: return "back";
        case ChordAction::Kind::Function: return "fn";
        case ChordAction::Kind::FunctionHold: return "fn-hold";
        case ChordAction::Kind::Menu: return "menu";
        case ChordAction::Kind::GoHome: return "go-home";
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
            if (st.find("combo")) {
                ASSERT_TRUE(android::hkcombo::parse(st["combo"].asString(), &cfg.combo));
            }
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
            if (down) {
                EXPECT_EQ(keep.count(static_cast<uint16_t>(code)) > 0, hotkey);
            }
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
        value("disc", thimsy::padd::kHotkeyDiscKey);
        p[thimsy::padd::kOverlayPathKey] = "a";  // Android's world: Nano's menu over every game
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
        for (const ChordAction& a : out) {
            // padd's own output (the button's state and its clean hold) is no shared case.
            if (a.kind != ChordAction::Kind::Function && a.kind != ChordAction::Kind::FunctionHold)
                got.push_back(fmt(a));
        }
        for (const Value& w : c["want"].elements()) want.push_back(w.asString());
        EXPECT_EQ(got, want);
        ++run;
    }
    EXPECT_GE(run, 20);
}

// Back's release: devkeys::backRelease (nano/NanoDeviceKeysRules.h, the copy Nano compiles too, since
// W40-C4), held to every case; then Back
// through the layer. Where Back doubles as the function button (fallback "back") it is the function
// button with its own tap: back is a Back sent, quick_menu a summon 1. A plain Back has the
// long-press exit at kLongBackMs, which runs first in a longer hold (PhoneWindowManager's long press
// comes first there too): those cases are counted, not run through the layer.
TEST(SharedCases, BackRelease) {
    auto name = [](BackRelease r) {
        return r == BackRelease::Back ? "back" : r == BackRelease::QuickMenu ? "quick_menu" : "nothing";
    };
    int rule = 0, layer = 0, longPress = 0;
    for (const Value& c : cases()["back_release"].elements()) {
        const bool shared = c["shared"].asBool();
        const bool used = c["used"].asBool();
        const int64_t held = c["held"].asInt();
        SCOPED_TRACE("shared " + std::to_string(shared) + " used " + std::to_string(used) + " held " +
                     std::to_string(held));
        EXPECT_EQ(name(backRelease(shared, used, static_cast<long>(held))), c["want"].asString());
        ++rule;
        if (!shared && !used && held >= kLongBackMs) {
            ++longPress;
            continue;
        }
        ChordConfig cfg = withFunction();
        cfg.back = KEY_BACK;
        if (shared) {
            cfg.hotkey = -1;
            cfg.backFallback = true;
        }
        Chords chords(cfg);
        chords.setGameRunning(true);
        std::vector<ChordAction> out;
        const int64_t t0 = 1000;
        chords.keys(kPad, {{KEY_BACK, true}}, t0 * kMs, &out);
        if (used) {
            chords.keys(kPad, {{BTN_NORTH, true}}, (t0 + 1) * kMs, &out);
            chords.keys(kPad, {{BTN_NORTH, false}}, (t0 + 2) * kMs, &out);
        }
        chords.keys(kPad, {{KEY_BACK, false}}, (t0 + held) * kMs, &out);
        std::string got = "nothing";
        if (has(out, ChordAction::Kind::Back)) got = "back";
        else if (has(out, ChordAction::Kind::Summon, 1)) got = "quick_menu";
        EXPECT_EQ(got, c["want"].asString());
        ++layer;
    }
    EXPECT_GE(rule, 10);
    EXPECT_GE(layer, 8);
    EXPECT_GE(longPress, 1);
}

// ---- players and Merge Controllers: tests/traces/players/plan_v1_cases.json ----
//
// The cases of the plan before the player slots (core/PadPlanV1.h; the owner56-1 plan's are
// nano/test/fixtures/players/cases.json, for the Router's move to it), through the daemon's Router:
// the mirrors it asks the host to make and take away, the pads it merges into Thimsy Gamepad, the
// numbers it gives and the keys it publishes (sys.thimsy.padd.pads among them). A case's "merge" step
// is the player's row (persist.gammaos.gamepad.merge_external) and its "assign" step a request in
// sys.thimsy.padd.assign as Nano's External Controllers sub-section writes it, each applied as a
// store change wakes the daemon. Every case runs in each display mode, and with none set: merging
// does not follow it (OA-77 F2). And the player LEDs (controls.md 4.12): after every step each
// connected pad's LEDs were last asked to show its player, and only the pads whose player changed were
// asked.

namespace {

// tests/traces/players/plan_v1_cases.json: the plan padd still follows (core/PadPlanV1.h).
std::string playersFile() {
    const char* d = getenv("THIMSY_PADD_TRACES");
    return std::string(d ? d : "traces") + "/players/plan_v1_cases.json";
}

const Value& players() {
    static Value doc;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        std::string text, err;
        if (!thimsy::readFile(playersFile(), &text) || !thimsy::json::parse(text, &doc, &err)) {
            doc = Value();
        }
    }
    return doc;
}

class PlanHost : public RouterHost {
 public:
    std::vector<std::string> calls;
    std::map<std::string, std::string> store;
    std::map<int, int> lit;  // pad id -> the player its LEDs were last asked to show
    int lightCalls = 0;

    void padEvents(const std::vector<OutEvent>&) override {}
    void mirrorEvents(int, const std::vector<OutEvent>&) override {}
    std::string get(const std::string& key) override {
        auto it = store.find(key);
        return it == store.end() ? std::string() : it->second;
    }
    void set(const std::string& key, const std::string& value) override { store[key] = value; }
    void summonTap(int, int, int32_t) override {}
    bool createMirror(int id, int player, std::string* eventNode) override {
        calls.push_back("mirror " + std::to_string(id) + " " + std::to_string(player));
        *eventNode = "event" + std::to_string(id);
        return true;
    }
    void destroyMirror(int id, int player) override {
        calls.push_back("unmirror " + std::to_string(id) + " " + std::to_string(player));
    }
    void mergedChanged(int id, bool on) override {
        calls.push_back(std::string(on ? "merge " : "unmerge ") + std::to_string(id) + " 1");
    }
    void lights(int id, int player) override {
        lit[id] = player;
        ++lightCalls;
    }
};

NodeInfo padNode(int id) {
    NodeInfo n;
    n.name = "Pad " + std::to_string(id);
    n.bus = BUS_USB;
    n.vendor = 0x1234;
    n.product = id;
    return n;
}

PadSpec arcSpec() {
    PadSpec s;
    std::string err;
    EXPECT_TRUE(loadPadSpec(padd_test::linuxDir() + "/board/rk3566/devices/anbernic-rg-arc-d.json", &s, &err)) << err;
    return s;
}

}  // namespace

TEST(SharedCases, PlayersThroughTheRouter) {
    ASSERT_TRUE(players().isObject()) << playersFile();
    int steps = 0;
    // The display mode Nano's External Display row writes (persist.gammaos.display.mode); none of
    // them may change a step's answer.
    for (const char* mode : {"", "docked", "dual", "mirror"}) {
        for (const Value& c : players()["cases"].elements()) {
            const std::string name = c["name"].asString();
            PlanHost host;
            host.store["persist.gammaos.display.mode"] = mode;
            Router router(arcSpec(), &host);
            router.begin(0);  // merge on, as every case starts
            router.attachPad(std::vector<std::optional<SourceCaps>>(router.spec().sources.size()));
            router.padReady("event1", 0);
            SourceCaps caps;
            caps.keys = {BTN_SOUTH, BTN_EAST};
            int n = 0;
            long seq = 0;
            std::map<int, int> before;  // pad id -> its player before the step
            for (const Value& st : c["steps"].elements()) {
                SCOPED_TRACE(name + " (display mode '" + mode + "'), step " + std::to_string(n++));
                host.calls.clear();
                host.lightCalls = 0;
                const std::string what = st["do"].asString();
                const int id = static_cast<int>(st["id"].asInt(-1));
                if (what == "arrive") {
                    router.padArrived(id, padNode(id), caps, 0);
                } else if (what == "leave") {
                    router.padLeft(id, 0);
                } else if (what == "merge") {
                    host.store[thimsy::padd::kMergeKey] = st["on"].asBool() ? "1" : "0";
                    router.applySettings(0);
                } else if (what == "assign") {
                    // Nano names the pad by the handle the pads key gave it.
                    host.store[thimsy::padd::kAssignKey] = thimsy::padd::assignValue(
                            ++seq, router.handleOf(id), static_cast<int>(st["player"].asInt()));
                    router.applySettings(0);
                } else {
                    ADD_FAILURE() << "unknown step " << what;
                }
                std::vector<std::string> want;
                for (const Value& w : st["want"].elements()) {
                    want.push_back(w[0].asString() + " " + std::to_string(w[1].asInt()) + " " +
                                   std::to_string(w[2].asInt()));
                }
                EXPECT_EQ(host.calls, want);
                // Every connected pad's player, and what the router published for it.
                std::set<int> mirrored;
                std::map<int, int> now;
                std::vector<std::pair<int, int>> places;  // (player, id)
                int changed = 0;
                for (const Value& p : st["players"].elements()) {
                    const int pid = static_cast<int>(p[0].asInt());
                    const int player = static_cast<int>(p[1].asInt());
                    EXPECT_EQ(router.playerOf(pid), player) << "pad " << pid;
                    // Its LEDs show its player, merged (1) or its own number.
                    EXPECT_EQ(host.lit.count(pid) ? host.lit[pid] : 0, player) << "pad " << pid << "'s LEDs";
                    now[pid] = player;
                    places.push_back({player, pid});
                    auto was = before.find(pid);
                    if (was == before.end() || was->second != player) ++changed;
                    if (player == Players::kBuiltIn) continue;
                    mirrored.insert(player);
                    if (player <= kMaxPublishedPlayers) {
                        EXPECT_EQ(host.get(kPlayerKeyPrefix + std::to_string(player)),
                                  playerValue("event" + std::to_string(pid), 0x1234, pid, "Pad " + std::to_string(pid)));
                    }
                }
                for (int k = 2; k <= kMaxPublishedPlayers; ++k) {
                    if (!mirrored.count(k)) {
                        EXPECT_EQ(host.get(kPlayerKeyPrefix + std::to_string(k)), "") << k;
                    }
                }
                // sys.thimsy.padd.pads: "<handle>:<player>", lowest player first, for Nano's sub-section.
                std::sort(places.begin(), places.end());
                std::string pads;
                for (const auto& pl : places) {
                    const int handle = router.handleOf(pl.second);
                    EXPECT_GE(handle, 0) << "pad " << pl.second;
                    pads += (pads.empty() ? "" : " ") + std::to_string(handle) + ":" + std::to_string(pl.first);
                }
                EXPECT_EQ(host.get(thimsy::padd::kPadsKey), pads);
                // Only the pads whose player changed were lit (a pad gone is not).
                EXPECT_EQ(host.lightCalls, changed);
                // A pad that left and comes back is a new arrival: its LEDs are asked again.
                for (const auto& b : before) {
                    if (!now.count(b.first)) host.lit.erase(b.first);
                }
                before = now;
                const int merged = static_cast<int>(st["merged"].asInt(-1));
                EXPECT_EQ(router.mergedPad() ? *router.mergedPad() : -1, merged);
                EXPECT_EQ(host.get(thimsy::padd::kMergedKey),
                          merged < 0 ? std::string()
                                     : playerValue("", 0x1234, merged, "Pad " + std::to_string(merged)));
                ++steps;
            }
        }
    }
    EXPECT_GE(steps, 400);
}

// The one Merge Controllers key and its default (on), as padd reads it before any pad is placed; the
// older persist.gammaos.gamepad.merge counts while it is unset (padmerge::mergeStored). A request already in sys.thimsy.padd.assign
// when padd starts is not acted on.
TEST(SharedCases, TheMergeKey) {
    int run = 0;
    for (const Value& c : players()["merge_on"].elements()) {
        PlanHost host;
        host.store[thimsy::padd::kMergeKey] = c["value"].asString();
        host.store["persist.gammaos.gamepad.merge"] = c["old_value"].asString();
        Router router(arcSpec(), &host);
        router.begin(0);
        EXPECT_EQ(router.merging(), c["want"].asBool()) << c["value"].asString();
        ++run;
    }
    EXPECT_GE(run, 10);
    PlanHost host;
    host.store[thimsy::padd::kAssignKey] = thimsy::padd::assignValue(1, 0, 2);
    Router router(arcSpec(), &host);
    router.begin(0);
    router.attachPad(std::vector<std::optional<SourceCaps>>(router.spec().sources.size()));
    router.padReady("event1", 0);
    SourceCaps caps;
    caps.keys = {BTN_SOUTH, BTN_EAST};
    router.padArrived(0, padNode(0), caps, 0);
    router.padArrived(1, padNode(1), caps, 0);
    router.applySettings(0);
    EXPECT_EQ(router.playerOf(0), 1);
    EXPECT_EQ(router.playerOf(1), 2);
    EXPECT_EQ(host.get(thimsy::padd::kPadsKey), "0:1 1:2");
}

// A pad's handle in sys.thimsy.padd.pads is never given again while padd runs: a pad that comes in
// the id (the daemon's mirror slot) another pad left gets a new one, so Nano's request for the pad
// that went, written before it saw the change, moves nobody. A padd started later gives other
// handles than one started at boot.
TEST(SharedCases, AHandleIsNeverReused) {
    PlanHost host;
    Router router(arcSpec(), &host);
    router.begin(0);
    router.attachPad(std::vector<std::optional<SourceCaps>>(router.spec().sources.size()));
    router.padReady("event1", 0);
    SourceCaps caps;
    caps.keys = {BTN_SOUTH, BTN_EAST};
    router.padArrived(0, padNode(0), caps, 0);
    router.padArrived(1, padNode(1), caps, 0);
    EXPECT_EQ(host.get(thimsy::padd::kPadsKey), "0:1 1:2");
    const int gone = router.handleOf(1);
    // Pad 1 leaves and another pad comes in its id: a new handle, and the lowest free number, 2.
    router.padLeft(1, 0);
    EXPECT_EQ(router.handleOf(1), -1);
    router.padArrived(1, padNode(1), caps, 0);
    EXPECT_NE(router.handleOf(1), gone);
    EXPECT_EQ(router.handleOf(1), 2);
    EXPECT_EQ(router.playerOf(1), 2);
    EXPECT_EQ(host.get(thimsy::padd::kPadsKey), "0:1 2:2");
    // The request Nano wrote for the pad that went (to player 1): nothing changes.
    host.calls.clear();
    host.store[thimsy::padd::kAssignKey] = thimsy::padd::assignValue(1, gone, 1);
    router.applySettings(0);
    EXPECT_TRUE(host.calls.empty());
    EXPECT_EQ(router.playerOf(0), 1);
    EXPECT_EQ(router.playerOf(1), 2);
    EXPECT_EQ(host.get(thimsy::padd::kPadsKey), "0:1 2:2");
    // The same request for the new pad's handle swaps the two.
    host.store[thimsy::padd::kAssignKey] = thimsy::padd::assignValue(2, router.handleOf(1), 1);
    router.applySettings(0);
    EXPECT_EQ(router.playerOf(1), 1);
    EXPECT_EQ(router.playerOf(0), 2);
    EXPECT_EQ(host.get(thimsy::padd::kPadsKey), "2:1 0:2");
    // A padd started 5 s after boot: its handles start at 5000.
    PlanHost later;
    Router again(arcSpec(), &later);
    again.begin(5000000000LL);
    again.attachPad(std::vector<std::optional<SourceCaps>>(again.spec().sources.size()));
    again.padReady("event1", 0);
    again.padArrived(0, padNode(0), caps, 0);
    EXPECT_EQ(again.handleOf(0), 5000);
    EXPECT_EQ(later.get(thimsy::padd::kPadsKey), "5000:1");
}

// ---- code families (OA-76 Q10): nano/test/fixtures/padcodes/drivers.json ----

namespace {

const Value& drivers() {
    static Value doc;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        std::string text, err;
        if (!thimsy::readFile(fixturesDir() + "/padcodes/drivers.json", &text) || !thimsy::json::parse(text, &doc, &err)) {
            doc = Value();
        }
    }
    return doc;
}

Phys positionNamed(const std::string& name) {
    static const std::map<std::string, Phys> kNames = {
        {"South", Phys::South}, {"East", Phys::East},   {"North", Phys::North}, {"West", Phys::West},
        {"L1", Phys::L1},       {"R1", Phys::R1},       {"L2", Phys::L2},       {"R2", Phys::R2},
        {"L3", Phys::L3},       {"R3", Phys::R3},       {"Start", Phys::Start}, {"Select", Phys::Select},
        {"Home", Phys::Home}};
    auto it = kNames.find(name);
    return it == kNames.end() ? Phys::kCount : it->second;
}

}  // namespace

// Every driver row through padd: its node's family (core/PadClass.h's padCodesOf), the hotkey layer
// finding each of its buttons at its position (the Button Map Button set to that position, the Home
// button its function button), and its mirror's ABXY Swap moving each face button to the code of the
// position it swaps with, in its own codes.
TEST(SharedCases, EveryDriversButtonsByPosition) {
    ASSERT_TRUE(drivers().isObject()) << fixturesDir() << "/padcodes/drivers.json";
    int rows = 0;
    for (const Value& row : drivers()["rows"].elements()) {
        const std::string id = row["id"].asString();
        SCOPED_TRACE(id);
        NodeInfo n;
        n.name = row["name"].asString();
        n.bus = static_cast<int>(row["bus"].asInt());
        n.vendor = static_cast<int>(strtol(row["vendor"].asString().c_str(), nullptr, 16));
        n.product = static_cast<int>(strtol(row["product"].asString().c_str(), nullptr, 16));
        n.driver = row["driver"].asString();
        n.phys = row["phys"].asString();
        const std::string family = row["family"].asString();
        const PadCodes fam = padCodesOf(n);
        EXPECT_EQ(fam, family == "XInput"         ? PadCodes::XInput
                       : family == "XboxBtLegacy" ? PadCodes::XboxBtLegacy
                                                  : PadCodes::Standard);
        std::map<Phys, uint16_t> codes;
        for (const auto& m : row["codes"].members()) {
            const Phys p = positionNamed(m.key);
            ASSERT_NE(p, Phys::kCount) << m.key;
            codes[p] = static_cast<uint16_t>(m.value.asInt());
        }
        // The hotkey layer, the pad as player 2.
        for (const auto& c : codes) {
            if (c.first == Phys::Start || c.first == Phys::Select) continue;  // their own chords
            SCOPED_TRACE(static_cast<int>(c.first));
            ChordConfig cfg = withFunction();
            cfg.buttonMap = c.first;
            Chords chords(cfg);
            chords.setGameRunning(true);
            chords.setControllerCodes(2, fam);
            std::vector<ChordAction> out;
            if (c.first == Phys::Home) {  // its function button: tapped, the Quick Menu
                EXPECT_TRUE(chords.keys(2, {{c.second, true}}, 0, &out).count(c.second));
                chords.keys(2, {{c.second, false}}, 100 * kMs, &out);
                EXPECT_TRUE(has(out, ChordAction::Kind::Summon, 1));
                continue;
            }
            chords.keys(kPad, {{BTN_MODE, true}}, 0, &out);
            out.clear();  // the function button's own state and clean hold (padd's own output)
            EXPECT_TRUE(chords.keys(2, {{c.second, true}}, 10 * kMs, &out).count(c.second));
            // The chord ends the clean hold too; the summon is the shared case's action.
            std::vector<ChordAction> shared;
            for (const ChordAction& a : out)
                if (a.kind != ChordAction::Kind::FunctionHold) shared.push_back(a);
            ASSERT_EQ(shared.size(), 1u);
            EXPECT_EQ(fmt(shared[0]), "summon 3");
            EXPECT_EQ(shared[0].controller, 2);
        }
        // Its mirror under ABXY Swap.
        SourceCaps caps;
        for (const Value& k : row["keys"].elements()) caps.keys.insert(static_cast<uint16_t>(k.asInt()));
        for (Phys p : {Phys::South, Phys::East, Phys::North, Phys::West}) {
            const Phys to = android::bmap::swappedPhys(p);
            if (!codes.count(p) || !codes.count(to)) continue;
            Mirror m(caps, kTagXbox, fam);
            std::vector<OutEvent> out;
            m.setSwap(true, &out);
            SourceEvent e;
            e.type = EV_KEY;
            e.code = codes[p];
            e.value = 1;
            m.process(e, &out);
            e.type = EV_SYN;
            e.code = SYN_REPORT;
            e.value = 0;
            m.process(e, &out);
            EXPECT_EQ(padd_test::fmt(out),
                      (padd_test::Strings{"pad MSC_SERIAL 2", "pad " + eventCodeName(EV_KEY, codes[to]) + " 1",
                                          "pad SYN_REPORT 0"}));
        }
        ++rows;
    }
    EXPECT_GE(rows, 10);
}
