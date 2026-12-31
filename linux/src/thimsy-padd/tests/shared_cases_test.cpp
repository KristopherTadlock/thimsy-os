// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The hotkey layer held to the cases Android is held to (OA-72, OA-73): Nano's
// nano/test/fixtures/devkeys/cases.json, which ThimsyDeviceKeys.java, Nano's host tests and
// run as well. Each section drives core/Chords.h the way the daemon does (key edges
// from a controller, time), so these show that padd decides as Android does, not only that the
// shared headers are right. Every action padd takes is compared, and a section, a field or a word this
// file does not know fails: a case written for Android is run here too, or named as Android's own.
//   function_release   the function button pressed at t and let go at t + held ("used": another key
//                      between); want quick_menu is a summon 1
//   function_hold      the function button held on its own for devkeys::kFunctionHoldMs; want quit or
//                      home (go-home)
//   function_is_home   whether that hold is the way Home, and how long it is, from the buttons the device
//                      declares
//   hotkey_combo       the store's values through chordConfigFrom to the combo in effect
//   combo_step         key sequences through the combo over a game; start_hold is the hold to quit
//                      pending 3 s on, stop_hold a hold cancelled, wait a press kept from the game,
//                      hotkey its hotkey run as it is let go, give the other shoulder button's kept
//                      press the game gets after all, menu the emulator's own menu opened
//   combo_other_buttons  the pad buttons (Android keycodes) whose being held keeps the combo from
//                      arming: each held, then the combo pressed
//   chords            the rules Android keeps in PhoneWindowManager and ThimsyHotkeyController, by
//                     position; to_game: the keys the game gets; a step's acts: its own actions, and
//                     given: the kept presses the game gets with it, and
//                     let_go: the buttons let go in the game with it though still held
//   back_release      Back let go after held (devkeys::backRelease, nano/NanoDeviceKeysRules.h,
//                     the one copy Android's Nano and padd compile): the rule, and Back through the layer
// And Merge Controllers, player numbers and the External Controllers sub-section's reassignments:
// nano/test/fixtures/players/cases.json, the player slots' cases (nano/NanoPadMerge.h, which gammapad and
// Nano's host tests run as well), through the Router; and the drivers' code families (OA-76 Q10):
// nano/test/fixtures/padcodes/drivers.json through the hotkey layer and another player's device.
// The home cases run with ChordConfig::holdHome and Android's HOME key's 3 s; the 2 s of a device with no
// Back button are chords_test.cpp's (HoldHomeTest). Cases about repeats or key-ups that went missing are
// Android's alone: padd hears every edge of every pad. They are not run.
#include <linux/input.h>
#include <stdlib.h>

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "NanoBackHold.h"
#include "NanoDeviceKeysRules.h"
#include "core/Chords.h"
#include "core/InputCodes.h"
#include "core/Merger.h"
#include "core/PadClass.h"
#include "core/PadSpec.h"
#include "core/Players.h"
#include "core/Router.h"
#include "gtest/gtest.h"
#include "padd_test_util.h"
#include "slots_host.h"
#include "thimsy/atomic_file.h"
#include "thimsy/json.h"

using namespace padd;
using padd_test::Strings;
using thimsy::json::Value;

namespace {

constexpr int64_t kMs = Chords::kMs;
constexpr int kPad = Chords::kBuiltIn;

// nano/test/fixtures (THIMSY_NANO_FIXTURES, set by the Makefile and CTest).
std::string fixturesDir() {
    const char* d = getenv("THIMSY_NANO_FIXTURES");
    return d && *d ? d : padd_test::tracesDir() + "/../../../../../nano/test/fixtures";
}

// A file of cases by its path under nano/test/fixtures; one that cannot be read fails and has no cases.
const Value& fixture(const std::string& name) {
    static std::map<std::string, Value> docs;
    auto it = docs.find(name);
    if (it == docs.end()) {
        Value doc;
        std::string text, err;
        if (!thimsy::readFile(fixturesDir() + "/" + name, &text)) {
            ADD_FAILURE() << "cannot read " << fixturesDir() << "/" << name;
        } else if (!thimsy::json::parse(text, &doc, &err)) {
            ADD_FAILURE() << name << ": " << err;
            doc = Value();
        }
        it = docs.emplace(name, doc).first;
    }
    return it->second;
}

const Value& cases() { return fixture("devkeys/cases.json"); }

// The fields a case has that are not in needs or may, and those of needs it lacks; "" when it fits.
std::string misfit(const Value& v, const std::set<std::string>& needs, const std::set<std::string>& may = {}) {
    std::string out;
    for (const auto& m : v.members()) {
        if (!needs.count(m.key) && !may.count(m.key)) out += "unknown field " + m.key + "; ";
    }
    for (const std::string& k : needs) {
        if (!v.find(k)) out += "no field " + k + "; ";
    }
    return out;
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
        case ChordAction::Kind::DpadAxis: return "d-pad " + std::to_string(a.key);
        case ChordAction::Kind::GoHome: return "go-home";
        case ChordAction::Kind::Tap: return "tap";
    }
    return "?";
}

// Every action as text, in order, but padd's own output (the function button's state and its clean
// hold), which is no shared case.
Strings acted(const std::vector<ChordAction>& out) {
    Strings l;
    for (const ChordAction& a : out) {
        if (a.kind != ChordAction::Kind::Function && a.kind != ChordAction::Kind::FunctionHold) l.push_back(fmt(a));
    }
    return l;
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
    c.combo = android::hkcombo::startSelect();
    return c;
}

}  // namespace

TEST(SharedCases, TheFileLoads) {
    ASSERT_TRUE(cases().isObject()) << fixturesDir() << "/devkeys/cases.json";
    const std::set<std::string> run = {"back_release", "function_release", "function_hold",       "function_is_home",
                                       "hotkey_combo", "combo_step",       "combo_other_buttons", "chords",
                                       "start_select_too", "chord_axes", "combo_tap"};
    // The Android device table, its keycode of the Button Map Button and RetroArch's own combo: Nano's
    // tests and test_device_keys.py run them.
    const std::set<std::string> others = {"start_select_too_note", "chord_axes_note", "table", "cases", "button_map", "ra_combo", "hotkey_combo_note",
                                          "combo_step_note", "combo_other_buttons_note", "ra_combo_note",
                                          "chords_note", "combo_tap_note"};
    EXPECT_EQ(misfit(cases(), run, others), "");
    for (const std::string& section : run) EXPECT_GT(cases()[section].size(), 0u) << section;
}

TEST(SharedCases, FunctionRelease) {
    int run = 0;
    for (const Value& c : cases()["function_release"].elements()) {
        EXPECT_EQ(misfit(c, {"home", "hotkeys", "used", "held", "want"}), "");
        const int64_t held = c["held"].asInt();
        SCOPED_TRACE("home " + std::to_string(c["home"].asBool()) + " hotkeys " +
                     std::to_string(c["hotkeys"].asBool()) + " used " +
                     std::to_string(c["used"].asBool()) + " held " + std::to_string(held));
        ChordConfig cfg = withFunction();
        cfg.hotkeysEnabled = c["hotkeys"].asBool();
        cfg.holdHome = c["home"].asBool();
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
        const std::string& want = c["want"].asString();
        EXPECT_TRUE(want == "quick_menu" || want == "nothing") << want;
        Strings all;
        // Held that long on its own, the hold itself acted before the release.
        if (!c["used"].asBool()) {
            const bool hold = cfg.holdHome || cfg.hotkeysEnabled;
            if (hold && held >= cfg.functionHoldMs) all.push_back(cfg.holdHome ? "go-home" : "quit");
            if ((cfg.holdHome || !cfg.hotkeysEnabled) && held >= android::devkeys::kRecoveryHoldMs)
                all.push_back("emergency");
        }
        if (want == "quick_menu") all.push_back("summon 1");
        EXPECT_EQ(acted(out), all);
        ++run;
    }
    EXPECT_GE(run, 14);
}

TEST(SharedCases, FunctionHold) {
    int run = 0;
    for (const Value& c : cases()["function_hold"].elements()) {
        EXPECT_EQ(misfit(c, {"home", "hotkeys", "want"}), "");
        SCOPED_TRACE("home " + std::to_string(c["home"].asBool()) + " hotkeys " +
                     std::to_string(c["hotkeys"].asBool()));
        ChordConfig cfg = withFunction();
        cfg.holdHome = c["home"].asBool();
        cfg.hotkeysEnabled = c["hotkeys"].asBool();
        Chords chords(cfg);
        chords.setGameRunning(true);
        std::vector<ChordAction> out;
        chords.keys(kPad, {{BTN_MODE, true}}, 0, &out);
        chords.tick(cfg.functionHoldMs * kMs, &out);
        const std::string& want = c["want"].asString();
        EXPECT_TRUE(want == "home" || want == "quit" || want == "nothing") << want;
        EXPECT_EQ(acted(out), want == "home"   ? Strings{"go-home"}
                              : want == "quit" ? Strings{"quit"}
                                               : Strings{});
        ++run;
    }
    EXPECT_EQ(run, 4);
}

TEST(SharedCases, FunctionIsHome) {
    int run = 0;
    for (const Value& c : cases()["function_is_home"].elements()) {
        SCOPED_TRACE(c["name"].asString());
        EXPECT_EQ(misfit(c, {"name", "android_home", "back", "want", "hold_ms"}), "");
        EXPECT_EQ(android::devkeys::functionIsHome(c["android_home"].asBool(), c["back"].asBool()),
                  c["want"].asBool());
        if (!c["android_home"].asBool()) {
            const auto none = [](const std::string&) { return std::string(); };
            const ChordConfig cfg = chordConfigFrom(none, BTN_MODE, false, c["back"].asBool() ? KEY_BACK : -1);
            EXPECT_EQ(cfg.holdHome, c["want"].asBool());
            EXPECT_EQ(cfg.functionHoldMs, c["hold_ms"].asInt());
        }
        ++run;
    }
    EXPECT_EQ(run, 4);
}

TEST(SharedCases, HotkeyComboFromTheStore) {
    int run = 0;
    for (const Value& c : cases()["hotkey_combo"].elements()) {
        SCOPED_TRACE(c["name"].asString());
        EXPECT_EQ(misfit(c, {"name", "combo", "legacy", "stick_clicks", "want", "sticks", "label"}), "");
        std::map<std::string, std::string> p = {{thimsy::padd::kHotkeyComboKey, c["combo"].asString()},
                                                {thimsy::padd::kHotkeyStartSelectKey, c["legacy"].asString()}};
        auto prop = [&](const std::string& k) {
            auto it = p.find(k);
            return it == p.end() ? std::string() : it->second;
        };
        const bool stickClicks = c["stick_clicks"].asBool(true);
        const ChordConfig cfg = chordConfigFrom(prop, BTN_MODE, stickClicks);
        EXPECT_EQ(cfg.combo.value(), c["want"].asString());
        EXPECT_EQ(cfg.combo.sticks(), c["sticks"].asBool());
        ++run;
    }
    EXPECT_GE(run, 21);
}

// An external controller without stick clicks: Start + Select is a combo too, where the case says so. It
// arms, and with L3 + R3 as the combo that one still does.
TEST(SharedCases, StartSelectToo) {
    int run = 0;
    for (const Value& c : cases()["start_select_too"].elements()) {
        EXPECT_EQ(misfit(c, {"combo", "pad_without_sticks", "want"}), "");
        SCOPED_TRACE(c["combo"].asString() + " " + std::to_string(c["pad_without_sticks"].asBool()));
        ChordConfig cfg = withFunction();
        ASSERT_TRUE(android::hkcombo::parse(c["combo"].asString(), &cfg.combo));
        Chords chords(cfg);
        chords.setGameRunning(true);
        chords.setPadWithoutSticks(c["pad_without_sticks"].asBool());
        std::vector<ChordAction> out;
        chords.keys(kPad, {{BTN_START, true}}, 0, &out);
        chords.keys(kPad, {{BTN_SELECT, true}}, 10 * kMs, &out);
        EXPECT_EQ(chords.triggerChord(), c["want"].asBool() || cfg.combo == android::hkcombo::startSelect());
        ++run;
    }
    EXPECT_GE(run, 8);
}

// The sticks and the hat during a chord (nano/NanoChordAxes.h), one control's readings at a time.
TEST(SharedCases, ChordAxes) {
    int run = 0;
    for (const Value& c : cases()["chord_axes"].elements()) {
        EXPECT_EQ(misfit(c, {"name", "steps"}), "");
        nanochord::ChordAxis axis;
        int n = 0;
        for (const Value& st : c["steps"].elements()) {
            SCOPED_TRACE(c["name"].asString() + ", step " + std::to_string(n++));
            if (st.find("chord")) axis.setChord(st["chord"].asBool());
            if (st.find("moved")) axis.update(static_cast<int>(st["moved"].asInt()));
            EXPECT_EQ(axis.blocked(), st["blocked"].asBool());
        }
        ++run;
    }
    EXPECT_GE(run, 6);
}

TEST(SharedCases, ComboStep) {
    int run = 0, androidOnly = 0;
    for (const Value& seq : cases()["combo_step"].elements()) {
        const std::string name = seq["name"].asString();
        EXPECT_EQ(misfit(seq, {"name", "combo", "steps"}, {"menu", "menu_button", "own"}), "") << name;
        bool skip = false;
        for (const Value& st : seq["steps"].elements()) {
            EXPECT_EQ(misfit(st, {"key", "down", "t", "want", "armed"},
                             {"dev", "other_held", "can_arm", "hotkey", "combo", "fresh", "held", "pad", "spend"}),
                      "")
                << name;
            for (const Value& w : st["want"].elements()) {
                const std::string& word = w.asString();
                EXPECT_TRUE(word == "start_hold" || word == "stop_hold" || word == "hotkey" || word == "wait" ||
                            word == "give" || word == "menu" || word == "tap")
                    << name << ": " << word;
            }
            // padd hears every edge once, and no key but a controller's.
            if (st.find("held") || st.find("pad") || (st.find("fresh") && !st["fresh"].asBool())) skip = true;
        }
        if (skip) {
            ++androidOnly;
            continue;
        }
        ChordConfig cfg = withFunction();
        ASSERT_TRUE(android::hkcombo::parse(seq["combo"].asString(), &cfg.combo)) << name;
        // Followed for the menu alone: the hotkey combo is L3 + R3 then.
        const bool own = seq["own"].asBool(true);
        if (!own) {
            ASSERT_TRUE(android::hkcombo::parse("BUTTON_THUMBL+BUTTON_THUMBR", &cfg.combo)) << name;
        }
        // A step's hotkey: true key must be a hotkey's button, and no other key may be one: R1 is Save
        // State's, L2 Rewind's and any other Load State's.
        std::set<std::string> hot;
        for (const Value& st : seq["steps"].elements()) {
            if (st["hotkey"].asBool()) hot.insert(st["key"].asString());
        }
        cfg.save = cfg.load = cfg.fastForward = cfg.rewind = cfg.disc = Phys::kCount;
        std::map<std::string, std::string> runs;
        for (const std::string& key : hot) {
            if (key == "r1") {
                cfg.save = Phys::R1;
                runs[key] = "hotkey save_state";
            } else if (key == "l2") {
                cfg.rewind = Phys::L2;
                runs[key] = "hotkey rewind";
            } else {
                cfg.load = physOf(key);
                runs[key] = "hotkey load_state";
            }
        }
        Chords chords(cfg);
        chords.setGameRunning(true);
        chords.setOwnMenu(seq["menu"].asBool(), seq.find("menu_button") ? codeOf(seq["menu_button"].asString()) : -1);
        std::set<uint16_t> keptNow;         // what the steps left kept from the game
        int64_t quitAt = -1;                // when the hold to quit the steps left running ends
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
            if (st["spend"].asBool()) {
                chords.setMenuShown(true);
                chords.setMenuShown(false);
            }
            std::vector<ChordAction> out;
            Strings all;  // every action this step brings
            if (quitAt >= 0 && t >= quitAt) {
                all.push_back("quit");
                quitAt = -1;
            }
            if (st["other_held"].asBool()) chords.keys(controller, {{BTN_WEST, true}}, t * kMs, &out);
            const std::set<uint16_t> keep = chords.keys(controller, {{static_cast<uint16_t>(code), down}}, t * kMs, &out);
            const Value& want = st["want"];
            EXPECT_EQ(chords.comboArmed(), st["armed"].asBool());
            std::set<uint16_t> kept;
            if (contains(want, "hotkey")) all.push_back(runs[st["key"].asString()]);
            if (contains(want, "menu")) all.push_back("hotkey menu");
            if (contains(want, "tap")) all.push_back("tap");
            if (contains(want, "wait")) kept.insert(static_cast<uint16_t>(code));
            std::set<uint16_t> given;
            for (int c : {BTN_START, BTN_SELECT, BTN_TL, BTN_TR}) {
                const uint16_t k = static_cast<uint16_t>(c);
                if (contains(want, "give") && c != code && keptNow.count(k)) given.insert(k);
            }
            EXPECT_EQ(chords.takeGiven(controller), given);
            for (uint16_t k : given) keptNow.erase(k);
            if (down) keptNow.insert(kept.begin(), kept.end());
            else keptNow.erase(static_cast<uint16_t>(code));
            EXPECT_EQ(acted(out), all);
            EXPECT_EQ(keep, kept);
            if (contains(want, "stop_hold")) quitAt = -1;
            if (contains(want, "start_hold")) quitAt = t + android::hkcombo::kHoldMs;
            EXPECT_EQ(chords.nextDeadlineNs(), quitAt < 0 ? int64_t{-1} : quitAt * kMs);
            if (st["other_held"].asBool()) {
                std::vector<ChordAction> none;
                chords.keys(controller, {{BTN_WEST, false}}, t * kMs, &none);
            }
        }
        ++run;
    }
    EXPECT_GE(run, 70);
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
// pad over a game: whether the combo has its hold to quit.
bool armsWith(const android::hkcombo::Combo& combo, int holder, int code) {
    ChordConfig cfg = withFunction();
    cfg.combo = combo;
    Chords chords(cfg);
    chords.setGameRunning(true);
    std::vector<ChordAction> out;
    if (code >= 0) chords.keys(holder, {{static_cast<uint16_t>(code), true}}, 0, &out);
    chords.keys(kPad, {{static_cast<uint16_t>(combo.linuxCode(0)), true}}, 10 * kMs, &out);
    chords.keys(kPad, {{static_cast<uint16_t>(combo.linuxCode(1)), true}}, 20 * kMs, &out);
    EXPECT_TRUE(chords.comboArmed());
    return chords.nextDeadlineNs() >= 0;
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
        EXPECT_EQ(misfit(c, {"combo", "has", "lacks"}), "") << name;
        android::hkcombo::Combo combo;
        ASSERT_TRUE(android::hkcombo::parse(name, &combo)) << name;
        EXPECT_TRUE(armsWith(combo, kPad, -1)) << name << ": nothing else held";
        // Every button a pad has but the function button (BUTTON_MODE, which never reaches the combo): held on
        // the pad, one of has keeps the combo from quitting and one in neither list (BUTTON_C, BUTTON_Z) does
        // not. lacks: the combo's own two; one held on another pad leaves it the quit.
        std::set<int> buttons = {static_cast<int>(akey::kDpadUp),   static_cast<int>(akey::kDpadDown),
                                 static_cast<int>(akey::kDpadLeft), static_cast<int>(akey::kDpadRight),
                                 static_cast<int>(akey::kButtonC),  static_cast<int>(akey::kButtonZ)};
        for (const android::bmap::StandardButton& b : android::bmap::kStandardButtons) {
            if (b.phys != Phys::Home) buttons.insert(b.keycode);
        }
        for (const char* list : {"has", "lacks"}) {
            for (const Value& v : c[list].elements()) {
                EXPECT_TRUE(buttons.count(static_cast<int>(v.asInt()))) << name << ": keycode " << v.asInt();
            }
        }
        for (int keycode : buttons) {
            SCOPED_TRACE(name + ": keycode " + std::to_string(keycode));
            const int code = evdevOfKeycode(keycode);
            ASSERT_GE(code, 0);
            const bool own = combo.slotOfLinux(code) >= 0;
            EXPECT_EQ(listed(c["lacks"], keycode), own);
            if (own) {
                EXPECT_FALSE(listed(c["has"], keycode));
                EXPECT_TRUE(armsWith(combo, 2, code));
            } else {
                EXPECT_EQ(armsWith(combo, kPad, code), !listed(c["has"], keycode));
            }
        }
        ++run;
    }
    EXPECT_EQ(run, 2);
}

// Which presses the game sees of a combo button let go on its own: hkcombo::nextTap, as Router::comboTap has it.
TEST(SharedCases, ComboTap) {
    int run = 0;
    for (const Value& c : cases()["combo_tap"].elements()) {
        SCOPED_TRACE(c["name"].asString());
        EXPECT_EQ(misfit(c, {"name", "let_go", "want"}), "");
        std::vector<android::hkcombo::Tap> taps;
        for (const Value& t : c["let_go"].elements()) {
            taps.push_back(android::hkcombo::nextTap(taps.empty() ? nullptr : &taps.back(), static_cast<long>(t.asInt())));
        }
        ASSERT_EQ(taps.size(), c["want"].size());
        size_t i = 0;
        for (const Value& w : c["want"].elements()) {
            EXPECT_EQ(taps[i].downAt, w.elements()[0].asInt());
            EXPECT_EQ(taps[i].upAt, w.elements()[1].asInt());
            ++i;
        }
        ++run;
    }
    EXPECT_GE(run, 7);
}

TEST(SharedCases, Chords) {
    int run = 0;
    for (const Value& c : cases()["chords"].elements()) {
        SCOPED_TRACE(c["name"].asString());
        EXPECT_EQ(misfit(c, {"name", "steps", "want"},
                         {"hotkeys", "quithold", "swap", "save", "load", "fastforward", "rewind", "quit", "buttonmap",
                          "disc", "combo", "game", "menu", "own_menu", "own_menu_button", "pad_without_sticks",
                          "to_game"}),
                  "");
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
        value("combo", thimsy::padd::kHotkeyComboKey);
        p[thimsy::padd::kOverlayPathKey] = "a";  // Android's world: Nano's menu over every game
        auto prop = [&](const std::string& k) {
            auto it = p.find(k);
            return it == p.end() ? std::string() : it->second;
        };
        // A device with a Back button, as every Android one has: without it holding the button goes Home.
        Chords chords(chordConfigFrom(prop, BTN_MODE, true, KEY_BACK));
        chords.setGameRunning(c["game"].asBool(true));
        chords.setMenuShown(c["menu"].asBool(false));
        chords.setPadWithoutSticks(c["pad_without_sticks"].asBool(false));
        chords.setOwnMenu(c["own_menu"].asBool(false),
                          c.find("own_menu_button") ? codeOf(c["own_menu_button"].asString()) : -1);
        std::vector<ChordAction> out;
        Strings toGame;
        for (const Value& st : c["steps"].elements()) {
            EXPECT_EQ(st.find("tick") ? misfit(st, {"t", "tick"}, {"acts"})
                                      : misfit(st, {"t", "key", "down"}, {"acts", "given", "let_go"}),
                      "");
            const int64_t t = st["t"].asInt();
            SCOPED_TRACE("t " + std::to_string(t));
            const size_t before = out.size();
            // A step's own actions, where the case gives them.
            auto stepActs = [&]() {
                if (!st.find("acts")) return;
                Strings l;
                for (const Value& v : st["acts"].elements()) l.push_back(v.asString());
                EXPECT_EQ(acted(std::vector<ChordAction>(out.begin() + static_cast<long>(before), out.end())), l);
            };
            if (st["tick"].asBool()) {
                chords.tick(t * kMs, &out);
                stepActs();
                continue;
            }
            const int code = codeOf(st["key"].asString());
            ASSERT_GE(code, 0) << st["key"].asString();
            const size_t mark = out.size();
            const std::set<uint16_t> keep =
                chords.keys(kPad, {{static_cast<uint16_t>(code), st["down"].asBool()}}, t * kMs, &out);
            stepActs();
            std::set<uint16_t> given;
            for (const Value& v : st["given"].elements()) {
                given.insert(static_cast<uint16_t>(codeOf(v.asString())));
                toGame.push_back(v.asString());
            }
            EXPECT_EQ(chords.takeGiven(kPad), given);
            std::set<uint16_t> letGo;
            for (const Value& v : st["let_go"].elements()) letGo.insert(static_cast<uint16_t>(codeOf(v.asString())));
            EXPECT_EQ(chords.takeLetGo(kPad), letGo);
            if (st["down"].asBool() && keep.empty()) toGame.push_back(st["key"].asString());
            for (size_t i = mark; i < out.size(); ++i) {
                if (out[i].kind == ChordAction::Kind::Tap) toGame.push_back(st["key"].asString());
            }
        }
        auto texts = [](const Value& list) {
            Strings l;
            for (const Value& v : list.elements()) l.push_back(v.asString());
            return l;
        };
        EXPECT_EQ(acted(out), texts(c["want"]));
        if (c.find("to_game")) {
            EXPECT_EQ(toGame, texts(c["to_game"]));
        }
        ++run;
    }
    EXPECT_GE(run, 85);
}

// Back's release: devkeys::backRelease (nano/NanoDeviceKeysRules.h, the copy Nano compiles too, since
// W40-C4), held to every case; then Back
// through the layer. Where Back doubles as the function button (fallback "back") it is the function
// button with its own tap: back is a Back sent, quick_menu a summon 1. The holds act before the release,
// in PhoneWindowManager too: a plain Back has the long-press exit at kLongBackMs, then Nano's menu at
// backhold::kHoldMs, whatever the rule alone would make of the release; a shared one the hold to quit.
TEST(SharedCases, BackRelease) {
    auto name = [](BackRelease r) {
        return r == BackRelease::Back ? "back" : r == BackRelease::QuickMenu ? "quick_menu" : "nothing";
    };
    int run = 0;
    for (const Value& c : cases()["back_release"].elements()) {
        EXPECT_EQ(misfit(c, {"shared", "used", "held", "want"}), "");
        const bool shared = c["shared"].asBool();
        const bool used = c["used"].asBool();
        const int64_t held = c["held"].asInt();
        SCOPED_TRACE("shared " + std::to_string(shared) + " used " + std::to_string(used) + " held " +
                     std::to_string(held));
        EXPECT_EQ(name(backRelease(shared, used, static_cast<long>(held))), c["want"].asString());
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
        Strings all;
        if (!used && !shared && held >= kLongBackMs) {
            all.push_back("quit");
            if (held >= android::backhold::kHoldMs) all.push_back("go-home");
        } else if (!used && shared && held >= android::devkeys::kFunctionHoldMs) {
            all.push_back("quit");
        } else if (c["want"].asString() == "back") {
            all.push_back("back");
        } else if (c["want"].asString() == "quick_menu") {
            all.push_back("summon 1");
        }
        EXPECT_EQ(acted(out), all);
        ++run;
    }
    EXPECT_GE(run, 10);
}

// ---- players and Merge Controllers: nano/test/fixtures/players/cases.json ----
//
// The player slots' cases through the daemon's Router: the numbers it gives, the devices it asks the host
// for, and what it publishes (sys.thimsy.padd.pads, .player.<N>, .merged and the slots file). A case's "merge" step is
// the player's row (persist.gammaos.gamepad.merge_external) and its "assign" step a request in
// sys.thimsy.padd.assign as Nano's External Controllers sub-section writes it, each applied as a store
// change wakes the daemon. A case's id 1 is the built-in controls, which are Thimsy Gamepad here; its key is
// the pad's own address (uniq). Each case runs in each display mode, and with none set: merging does not
// follow it (OA-77 F2). And the player LEDs (controls.md 4.12): after every step each pad's LEDs were last
// asked to show its player, and only the pads whose player changed were asked.
//
// Not run here, as the Router cannot be put in that state from outside: the cases with no built-in controls
// or with ones that come and go, and the plan's own bulk steps (arrive_boot, restore, remember, promote,
// new_boot), which player_slots_test.cpp reaches through a scan, a restart and a boot. Nano's
// NanoPadMerge_test runs every case on the plan itself.

namespace {

const Value& players() { return fixture("players/cases.json"); }

constexpr int kBuiltInCaseId = 1;

bool throughTheRouter(const Value& c) {
    int n = 0;
    for (const Value& st : c["steps"].elements()) {
        const std::string what = st["do"].asString();
        const bool own = what == "arrive" && st["built_in"].asBool();
        if (own != (n == 0)) return false;
        if (own && st["id"].asInt() != kBuiltInCaseId) return false;
        if (what == "leave" && st["id"].asInt() == kBuiltInCaseId) return false;
        if (what != "arrive" && what != "leave" && what != "assign" && what != "merge") return false;
        ++n;
    }
    return n > 0;
}

padd_test::Pad casePad(int id, const std::string& key) {
    padd_test::Pad p = padd_test::btPad(key);
    p.info.name = "Pad " + std::to_string(id);
    p.info.vendor = 0x1234;
    p.info.product = id;
    return p;
}

}  // namespace

TEST(SharedCases, PlayersThroughTheRouter) {
    ASSERT_TRUE(players().isObject()) << fixturesDir() << "/players/cases.json";
    EXPECT_EQ(misfit(players(), {"note", "version", "max_players", "cases", "merge_on"}), "");
    for (const Value& c : players()["cases"].elements()) {
        SCOPED_TRACE(c["name"].asString());
        EXPECT_EQ(misfit(c, {"name", "steps"}, {"merge"}), "");
        for (const Value& st : c["steps"].elements()) {
            EXPECT_EQ(misfit(st, {"do", "want", "players", "merged"},
                             {"id", "key", "built_in", "on", "player", "manual", "members"}),
                      "");
        }
    }
    int steps = 0, cases = 0, left = 0;
    // The display mode Nano's External Display row writes (persist.gammaos.display.mode); none of
    // them may change a step's answer.
    for (const char* mode : {"", "docked", "dual", "mirror"}) {
        for (const Value& c : players()["cases"].elements()) {
            if (!throughTheRouter(c)) {
                ++left;
                continue;
            }
            ++cases;
            const std::string name = c["name"].asString();
            padd_test::Bench b({{"persist.gammaos.display.mode", mode},
                                {thimsy::padd::kMergeKey, c["merge"].isNull() || c["merge"].asBool() ? "1" : "0"}});
            std::map<int, padd_test::Pad> pads;  // by the case's id, which is the host's too
            int n = 0;
            long seq = 0;
            std::map<int, int> shown;  // pad id -> the number its LEDs show; one that has to wait keeps it
            for (const Value& st : c["steps"].elements()) {
                SCOPED_TRACE(name + " (display mode '" + mode + "'), step " + std::to_string(n++));
                b.host.lightCalls = 0;
                const std::string what = st["do"].asString();
                const int id = static_cast<int>(st["id"].asInt(-1));
                if (what == "arrive" && id != kBuiltInCaseId) {
                    padd_test::Pad& p = pads[id] = casePad(id, st["key"].asString());
                    p.id = id;
                    b.host.pads[id] = &p;
                    b.router->padArrived(id, p.info, p.caps, 0);
                } else if (what == "leave") {
                    b.router->padLeft(id, 0);
                    b.host.pads.erase(id);
                    b.host.lit.erase(id);
                    pads.erase(id);
                    shown.erase(id);
                } else if (what == "merge") {
                    b.merge(st["on"].asBool());
                } else if (what == "assign") {
                    // Nano names the pad by the handle padd gave it.
                    const int handle = id == kBuiltInCaseId ? Router::kBuiltInMember : b.router->handleOf(id);
                    b.set(thimsy::padd::kAssignKey,
                          thimsy::padd::assignValue(++seq, handle, static_cast<int>(st["player"].asInt())));
                }
                std::set<int> taken;
                std::vector<thimsy::padd::PadPlace> places;
                int changed = 0;
                android::padslots::SlotsFile file;
                ASSERT_TRUE(android::padslots::parseSlotsFile(b.host.slots, file)) << b.host.slots;
                EXPECT_EQ(file.pads.size(), st["players"].size());
                for (const Value& p : st["players"].elements()) {
                    const int pid = static_cast<int>(p[0].asInt());
                    const int player = static_cast<int>(p[1].asInt());
                    const int handle = pid == kBuiltInCaseId ? Router::kBuiltInMember : b.router->handleOf(pid);
                    bool found = false;
                    for (const android::padslots::SlotPadLine& l : file.pads) {
                        if (l.memberId != handle) continue;
                        found = true;
                        EXPECT_EQ(l.player, player) << "pad " << pid;
                        EXPECT_EQ(l.manual, p[2].asInt() != 0) << "pad " << pid;
                        EXPECT_EQ(l.waiting, player == 0) << "pad " << pid;
                        EXPECT_EQ(l.builtIn, pid == kBuiltInCaseId) << "pad " << pid;
                    }
                    EXPECT_TRUE(found) << "pad " << pid;
                    if (pid == kBuiltInCaseId) continue;
                    EXPECT_EQ(b.router->playerOf(pid), player) << "pad " << pid;
                    // Its LEDs show its player, merged (1) or its own number; waiting, nothing new.
                    EXPECT_TRUE(player == 0 || (b.host.lit.count(pid) && b.host.lit[pid] == player)) << "pad " << pid;
                    if (player > 0) places.push_back({handle, player});
                    if (player > 0 && shown[pid] != player) ++changed;
                    if (player > 0) shown[pid] = player;
                    if (player > 1) taken.insert(player);
                }
                // On the home a player has a device while it has a pad.
                EXPECT_EQ(b.host.devices, taken);
                for (int k = 2; k <= kMaxPublishedPlayers; ++k) {
                    EXPECT_EQ(b.host.get(kPlayerKeyPrefix + std::to_string(k)),
                              taken.count(k) ? playerValue("event" + std::to_string(20 + k), kVendor, kPadProduct,
                                                           "Thimsy Player " + std::to_string(k))
                                             : std::string())
                        << k;
                }
                // sys.thimsy.padd.pads: "<handle>:<player>", lowest player first, for Nano's sub-section.
                std::sort(places.begin(), places.end(),
                          [](const thimsy::padd::PadPlace& x, const thimsy::padd::PadPlace& y) {
                              return std::make_pair(x.player, x.id) < std::make_pair(y.player, y.id);
                          });
                EXPECT_EQ(b.host.get(thimsy::padd::kPadsKey), thimsy::padd::padsValue(places));
                // Only the pads whose player changed were lit (a pad gone is not).
                EXPECT_EQ(b.host.lightCalls, changed);
                const int merged = static_cast<int>(st["merged"].asInt(-1));
                EXPECT_EQ(b.router->mergedPad() ? *b.router->mergedPad() : -1, merged);
                EXPECT_EQ(b.host.get(thimsy::padd::kMergedKey),
                          merged < 0 ? std::string()
                                     : playerValue("", 0x1234, merged, "Pad " + std::to_string(merged)));
                ++steps;
            }
        }
    }
    EXPECT_GE(steps, 1000);
    EXPECT_GE(cases, 4 * 39);
    EXPECT_LE(left, 4 * 9);  // a new case padd cannot run is looked at, not lost
}

// The one Merge Controllers key and its default (on), as padd reads it before any pad is placed; the
// older persist.gammaos.gamepad.merge counts while it is unset (padmerge::mergeStored). A request
// already in sys.thimsy.padd.assign when padd starts is not acted on.
TEST(SharedCases, TheMergeKey) {
    int run = 0;
    for (const Value& c : players()["merge_on"].elements()) {
        EXPECT_EQ(misfit(c, {"value", "old_value", "want"}), "");
        padd_test::Bench b({{thimsy::padd::kMergeKey, c["value"].asString()},
                            {"persist.gammaos.gamepad.merge", c["old_value"].asString()}});
        EXPECT_EQ(b.router->merging(), c["want"].asBool()) << c["value"].asString();
        ++run;
    }
    EXPECT_GE(run, 10);
    padd_test::Bench b({{thimsy::padd::kAssignKey, thimsy::padd::assignValue(1, 2, 9)}});
    padd_test::Pad x = casePad(5, "aa"), y = casePad(6, "bb");
    b.plug(&x);
    b.plug(&y);
    b.router->applySettings(0);
    EXPECT_EQ(b.router->playerOf(x.id), 1);
    EXPECT_EQ(b.router->playerOf(y.id), 2);
    EXPECT_EQ(b.host.get(thimsy::padd::kPadsKey), "2:1 3:2");
}

// A pad's handle in sys.thimsy.padd.pads is never given again while padd runs: a pad that comes in
// the id (the daemon's place) another pad left gets a new one, so Nano's request for the pad that went,
// written before it saw the change, moves nobody. A padd started later gives other handles than one
// started at boot.
TEST(SharedCases, AHandleIsNeverReused) {
    padd_test::Bench b;
    padd_test::Pad x = casePad(5, "aa"), y = casePad(6, "bb"), z = casePad(7, "cc");
    b.plug(&x);
    b.plug(&y);
    EXPECT_EQ(b.host.get(thimsy::padd::kPadsKey), "2:1 3:2");
    const int id = y.id, gone = b.router->handleOf(y.id);
    b.unplug(&y);
    EXPECT_EQ(b.router->handleOf(id), -1);
    b.plug(&z);  // another pad in its id, and the lowest free number
    EXPECT_EQ(z.id, id);
    EXPECT_NE(b.router->handleOf(z.id), gone);
    EXPECT_EQ(b.router->playerOf(z.id), 2);
    EXPECT_EQ(b.host.get(thimsy::padd::kPadsKey), "2:1 4:2");
    // The request Nano wrote for the pad that went (to player 1): nothing changes.
    b.host.clear();
    b.set(thimsy::padd::kAssignKey, thimsy::padd::assignValue(1, gone, 1));
    EXPECT_TRUE(b.host.calls.empty());
    EXPECT_EQ(b.host.get(thimsy::padd::kPadsKey), "2:1 4:2");
    // The same request with the new pad's handle: the two share player 1.
    b.set(thimsy::padd::kAssignKey, thimsy::padd::assignValue(2, b.router->handleOf(z.id), 1));
    EXPECT_EQ(b.host.get(thimsy::padd::kPadsKey), "2:1 4:1");
    // A padd started 5 s after boot: its handles start at 5000.
    padd_test::Bench later({}, /*start=*/false);
    later.run(5000);
    padd_test::Pad w = casePad(8, "dd");
    later.plug(&w);
    EXPECT_EQ(later.router->handleOf(w.id), 5000);
    EXPECT_EQ(later.host.get(thimsy::padd::kPadsKey), "5000:1");
}

// ---- code families (OA-76 Q10): nano/test/fixtures/padcodes/drivers.json ----

namespace {

const Value& drivers() { return fixture("padcodes/drivers.json"); }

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
// button its function button), and Thimsy Gamepad, with the pad merged in and ABXY Swap on, sending each
// face button as the position it swaps with, in gamepad.rst's codes.
TEST(SharedCases, EveryDriversButtonsByPosition) {
    ASSERT_TRUE(drivers().isObject()) << fixturesDir() << "/padcodes/drivers.json";
    PadSpec arc;
    std::string err;
    ASSERT_TRUE(loadPadSpec(padd_test::linuxDir() + "/board/rk3566/devices/anbernic-rg-arc-d.json", &arc, &err)) << err;
    int rows = 0;
    for (const Value& row : drivers()["rows"].elements()) {
        const std::string id = row["id"].asString();
        SCOPED_TRACE(id);
        EXPECT_EQ(misfit(row,
                         {"id", "name", "bus", "vendor", "product", "driver", "phys", "family", "codes", "keys",
                          "source"},
                         {"kl", "kl_skip", "sdl"}),
                  "");
        NodeInfo n;
        n.name = row["name"].asString();
        n.bus = static_cast<int>(row["bus"].asInt());
        n.vendor = static_cast<int>(strtol(row["vendor"].asString().c_str(), nullptr, 16));
        n.product = static_cast<int>(strtol(row["product"].asString().c_str(), nullptr, 16));
        n.driver = row["driver"].asString();
        n.phys = row["phys"].asString();
        static const std::map<std::string, PadCodes> kFamilies = {{"Standard", PadCodes::Standard},
                                                                 {"XInput", PadCodes::XInput},
                                                                 {"XboxBtLegacy", PadCodes::XboxBtLegacy},
                                                                 {"NintendoPrint", PadCodes::NintendoPrint},
                                                                 {"DirectInput", PadCodes::DirectInput}};
        const std::string family = row["family"].asString();
        ASSERT_TRUE(kFamilies.count(family)) << family;
        const PadCodes fam = padCodesOf(n);
        EXPECT_EQ(fam, kFamilies.at(family));
        std::map<Phys, uint16_t> codes;
        for (const auto& m : row["codes"].members()) {
            const Phys p = positionNamed(m.key);
            ASSERT_NE(p, Phys::kCount) << m.key;
            codes[p] = static_cast<uint16_t>(m.value.asInt());
        }
        // The hotkey layer, the pad as player 2.
        for (const auto& c : codes) {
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
                EXPECT_EQ(acted(out), Strings{"summon 1"});
                continue;
            }
            chords.keys(kPad, {{BTN_MODE, true}}, 0, &out);
            out.clear();  // the function button's own state and clean hold (padd's own output)
            EXPECT_TRUE(chords.keys(2, {{c.second, true}}, 10 * kMs, &out).count(c.second));
            chords.keys(2, {{c.second, false}}, 20 * kMs, &out);
            // The chord ends the clean hold too; the summon is the shared case's action.
            std::vector<ChordAction> shared;
            for (const ChordAction& a : out)
                if (a.kind != ChordAction::Kind::FunctionHold) shared.push_back(a);
            ASSERT_EQ(shared.size(), 1u);
            // Start and Select have chords of their own: Applications and the shader.
            EXPECT_EQ(fmt(shared[0]), c.first == Phys::Start    ? "summon 2"
                                      : c.first == Phys::Select ? "shader"
                                                                : "summon 3");
            EXPECT_EQ(shared[0].controller, 2);
        }
        // Merged into player 1 under ABXY Swap.
        SourceCaps caps;
        for (const Value& k : row["keys"].elements()) caps.keys.insert(static_cast<uint16_t>(k.asInt()));
        Merger one(arc, std::vector<std::optional<SourceCaps>>(arc.sources.size()), /*mergeRoom=*/true);
        Merger m(one.layout());
        m.setFaceTag(kTagXbox);
        const int member = m.attachMember(caps, kTagXbox, fam);
        std::vector<OutEvent> out;
        m.setSwap(true, &out);
        for (Phys p : {Phys::South, Phys::East, Phys::North, Phys::West}) {
            const Phys to = android::bmap::swappedPhys(p);
            ASSERT_TRUE(codes.count(p)) << "no code for face button " << static_cast<int>(p);
            for (int32_t v : {1, 0}) {
                out.clear();
                SourceEvent e;
                e.source = member;
                e.type = EV_KEY;
                e.code = codes[p];
                e.value = v;
                m.process(e, &out);
                e.type = EV_SYN;
                e.code = SYN_REPORT;
                e.value = 0;
                m.process(e, &out);
                const uint16_t want = static_cast<uint16_t>(android::bmap::standardEvdevOf(to));
                EXPECT_EQ(padd_test::fmt(out),
                          (padd_test::Strings{"pad MSC_SERIAL 2",
                                              "pad " + eventCodeName(EV_KEY, want) + " " + std::to_string(v),
                                              "pad SYN_REPORT 0"}));
            }
        }
        ++rows;
    }
    EXPECT_GE(rows, 10);
}
