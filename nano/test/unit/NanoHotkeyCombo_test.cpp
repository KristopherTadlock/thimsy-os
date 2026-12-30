// The hotkey combo (NanoHotkeyCombo.h): what the setting resolves to, the chord over a game and
// RetroArch's menu combo, on the cases ThimsyDeviceKeys (PhoneWindowManager) is held to as well
// (test/fixtures/devkeys/cases.json). Plain C++ and NanoJson: also built and run on the host.

#include <gtest/gtest.h>

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "NanoChordAxes.h"
#include "NanoHotkeyCombo.h"
#include "NanoJson.h"
#include "NanoPadRemap.h"
#include "nano_test_util.h"

using namespace android;

namespace {

njson::Value cases() {
    std::ifstream f(nanotest::fixture("devkeys/cases.json"), std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    njson::Value doc;
    EXPECT_TRUE(njson::parse(s.str(), &doc));
    return doc;
}

// A step's key as a Linux code (what Nano reads).
int linuxOf(const std::string& key) {
    if (key == "start") return 315;
    if (key == "select") return 314;
    if (key == "l3") return 317;
    if (key == "r3") return 318;
    if (key == "a") return 304;
    if (key == "l1") return 310;
    if (key == "r1") return 311;
    if (key == "l2") return 312;
    return -1;
}

std::vector<std::string> acts(unsigned a, int run) {
    std::vector<std::string> out;
    if (a & hkcombo::kStopHold) out.push_back("stop_hold");
    if (a & hkcombo::kStartHold) out.push_back("start_hold");
    if (a & hkcombo::kHotkey) out.push_back(run == hkcombo::kMenu ? "menu" : "hotkey");
    if (a & hkcombo::kWait) out.push_back("wait");
    if (a & hkcombo::kGiveBack) out.push_back("give");
    if (a & hkcombo::kTap) out.push_back("tap");
    return out;
}

}  // namespace

TEST(HotkeyCombo, ResolveSharedCases) {
    const njson::Value doc = cases();
    const njson::Value* list = doc.find("hotkey_combo");
    ASSERT_TRUE(list && list->isArray() && !list->arr.empty());
    for (const auto& c : list->arr) {
        const std::string name = c.getString("name");
        const hkcombo::Combo combo =
                hkcombo::resolve(c.getString("combo"), c.getString("legacy"), c.getBool("stick_clicks", true));
        EXPECT_EQ(combo.value(), c.getString("want")) << name;
        EXPECT_EQ(combo.sticks(), c.getBool("sticks")) << name;
        EXPECT_EQ(combo.label(), c.getString("label")) << name;
        EXPECT_EQ(combo.enabled, c.getString("want") != "NONE") << name;
    }
}

// The setting's row shows this value while nothing is chosen, so it must be what resolve gives then.
TEST(HotkeyCombo, DefaultValueIsWhatUnsetResolvesTo) {
    for (const bool sticks : {true, false}) {
        EXPECT_EQ(hkcombo::resolve("", "", sticks).value(), hkcombo::defaultValue(sticks));
    }
}

// A controller of player 1's with no stick clicks: Start + Select as well, unless there is no combo at all.
TEST(HotkeyCombo, StartSelectTooSharedCases) {
    const njson::Value doc = cases();
    const njson::Value* list = doc.find("start_select_too");
    ASSERT_TRUE(list && list->isArray() && !list->arr.empty());
    for (const auto& c : list->arr) {
        hkcombo::Combo combo;
        ASSERT_TRUE(hkcombo::parse(c.getString("combo"), &combo));
        EXPECT_EQ(hkcombo::startSelectToo(combo, c.getBool("pad_without_sticks")), c.getBool("want"))
                << c.getString("combo");
    }
}

// The sticks and the hat during a chord (NanoChordAxes.h), as thimsy-padd and gammapad have them.
TEST(HotkeyCombo, ChordAxesSharedCases) {
    const njson::Value doc = cases();
    const njson::Value* list = doc.find("chord_axes");
    ASSERT_TRUE(list && list->isArray() && !list->arr.empty());
    for (const auto& c : list->arr) {
        nanochord::ChordAxis axis;
        const njson::Value* steps = c.find("steps");
        ASSERT_TRUE(steps && steps->isArray());
        int n = 0;
        for (const auto& st : steps->arr) {
            if (st.find("chord")) axis.setChord(st.getBool("chord"));
            if (st.find("moved")) axis.update(st.getInt("moved"));
            EXPECT_EQ(axis.blocked(), st.getBool("blocked")) << c.getString("name") << ", step " << n;
            n++;
        }
    }
    // A stick's way from its rest, in thousandths, and never more than all of it.
    EXPECT_EQ(nanochord::deflection(128, 128, 0, 255), 0);
    EXPECT_EQ(nanochord::deflection(0, 128, 0, 255), 1000);
    EXPECT_EQ(nanochord::deflection(-1, 0, -1, 1), 1000);
    EXPECT_EQ(nanochord::deflection(400, 128, 0, 255), 1000);
    EXPECT_EQ(nanochord::deflection(5, 0, 0, 0), 0);
}

TEST(HotkeyCombo, ButtonsAndSlots) {
    hkcombo::Combo c;
    ASSERT_TRUE(hkcombo::parse("BUTTON_THUMBR+BUTTON_THUMBL", &c));
    EXPECT_EQ(c.value(), "BUTTON_THUMBL+BUTTON_THUMBR");
    EXPECT_EQ(c.linuxCode(0), 317);
    EXPECT_EQ(c.linuxCode(1), 318);
    EXPECT_EQ(c.keycode(0), 106);
    EXPECT_EQ(c.slotOfLinux(318), 1);
    EXPECT_EQ(c.slotOfLinux(315), -1);
    EXPECT_EQ(c.slotOfKeycode(106), 0);
    EXPECT_EQ(hkcombo::startSelect().value(), hkcombo::defaultValue(false));
    EXPECT_EQ(hkcombo::startSelect().slotOfLinux(314), 1);   // BTN_SELECT
    EXPECT_EQ(hkcombo::indexOfLinux(317), 2);
    EXPECT_EQ(hkcombo::indexOfLinux(304), -1);
    const hkcombo::Combo off;
    EXPECT_EQ(off.value(), "NONE");
    EXPECT_EQ(off.slotOfLinux(315), -1);
    EXPECT_EQ(off.linuxCode(0), -1);
    EXPECT_FALSE(off.sticks());
}

TEST(HotkeyCombo, ChordSharedCases) {
    const njson::Value doc = cases();
    const njson::Value* list = doc.find("combo_step");
    ASSERT_TRUE(list && list->isArray() && !list->arr.empty());
    for (const auto& seq : list->arr) {
        const std::string name = seq.getString("name");
        hkcombo::ChordState s;
        std::string comboValue = seq.getString("combo");
        bool shoulder[2] = {false, false};   // L1 and R1, as the steps hold them
        int n = 0;
        for (const auto& st : seq.find("steps")->arr) {
            if (st.find("combo")) comboValue = st.getString("combo");
            hkcombo::Combo combo;
            ASSERT_TRUE(hkcombo::parse(comboValue, &combo)) << name;
            if (st.getBool("spend", false)) hkcombo::spend(s);
            hkcombo::ChordKey k;
            k.own = seq.getBool("own", true);
            k.pad = st.getBool("pad", true);
            k.slot = combo.slotOfLinux(linuxOf(st.getString("key")));
            k.down = st.getBool("down");
            k.fresh = st.getBool("fresh", k.down);
            k.t = st.getInt("t");
            k.dev = st.getInt("dev", 0);
            k.canArm = st.getBool("can_arm", true);
            k.otherHeld = st.getBool("other_held", false);
            // Each key's hotkey is told by the key's own code, so the one a release runs is its own.
            k.key = linuxOf(st.getString("key"));
            k.hotkey = st.getBool("hotkey", false) ? k.key : hkcombo::kNoHotkey;
            k.shoulder = k.key == 310 ? 0 : k.key == 311 ? 1 : -1;
            if (k.shoulder >= 0) shoulder[k.shoulder] = k.down;
            for (int i = 0; i < 2; i++) k.shoulderHeld[i] = shoulder[i];
            k.menu = seq.getBool("menu", false);
            k.menuSlot = combo.slotOfLinux(linuxOf(seq.getString("menu_button", "")));
            const bool same = s.pair == combo.value();
            for (int i = 0; i < 2; i++) k.held[i] = i == k.slot ? k.down : same && s.down[i];
            if (const njson::Value* held = st.find("held")) {
                for (int i = 0; i < 2; i++) k.held[i] = held->arr[i].b;
            }
            std::vector<std::string> want;
            for (const auto& w : st.find("want")->arr) want.push_back(w.str);
            const unsigned got = hkcombo::step(s, combo, k);
            EXPECT_EQ(acts(got, s.run), want) << name << ", step " << n;
            EXPECT_EQ(s.armed, st.getBool("armed")) << name << ", step " << n;
            if (s.run != hkcombo::kMenu) {
                EXPECT_EQ(s.run, (got & hkcombo::kHotkey) ? k.key : 0) << name << ", step " << n;
            }
            n++;
        }
    }
}

// A combo button let go on its own: when the game has it down (thimsy-padd's Router and PhoneWindowManager).
TEST(HotkeyCombo, TapSharedCases) {
    const njson::Value doc = cases();
    const njson::Value* list = doc.find("combo_tap");
    ASSERT_TRUE(list && list->isArray() && !list->arr.empty());
    for (const auto& c : list->arr) {
        const std::string name = c.getString("name");
        std::vector<hkcombo::Tap> taps;
        for (const auto& t : c.find("let_go")->arr) {
            taps.push_back(hkcombo::nextTap(taps.empty() ? nullptr : &taps.back(), (long)t.num));
        }
        const njson::Value* want = c.find("want");
        ASSERT_EQ(taps.size(), want->arr.size()) << name;
        for (size_t i = 0; i < taps.size(); i++) {
            EXPECT_EQ(taps[i].downAt, (long)want->arr[i].arr[0].num) << name << ", tap " << i;
            EXPECT_EQ(taps[i].upAt, (long)want->arr[i].arr[1].num) << name << ", tap " << i;
            EXPECT_GE(taps[i].upAt - taps[i].downAt, hkcombo::kTapMinMs) << name;
            if (i > 0) {
                EXPECT_GE(taps[i].downAt - taps[i - 1].upAt, hkcombo::kTapMinMs) << name;
            }
        }
    }
}

// What Nano stores as it starts, the user's Button Combo Map on L3 + R3 included.
TEST(HotkeyCombo, StoredSharedCases) {
    const njson::Value doc = cases();
    const njson::Value* list = doc.find("combo_stored");
    ASSERT_TRUE(list && list->isArray() && !list->arr.empty());
    for (const auto& c : list->arr) {
        EXPECT_EQ(hkcombo::stored(c.getString("combo"), c.getString("legacy"), c.getBool("stick_clicks"),
                                  c.getBool("sticks_mapped")),
                  c.getString("want"))
                << c.getString("name");
    }
    // The map's entry, in either order and among others.
    EXPECT_TRUE(padremap::mapsPair("310+311=316,318+317=314", 317, 318));
    EXPECT_TRUE(padremap::mapsPair("0x13d+0x13e=314", 317, 318));
    EXPECT_FALSE(padremap::mapsPair("317+310=314,318+311=315", 317, 318));
    EXPECT_FALSE(padremap::mapsPair("317+318", 317, 318));
    EXPECT_FALSE(padremap::mapsPair("", 317, 318));
}

TEST(HotkeyCombo, ResetKeepsThePair) {
    hkcombo::ChordState s;
    hkcombo::ChordKey k;
    k.slot = 0;
    k.down = k.fresh = true;
    k.canArm = true;
    hkcombo::step(s, hkcombo::startSelect(), k);
    k.slot = 1;
    k.t = 10;
    k.held[0] = k.held[1] = true;
    EXPECT_EQ(hkcombo::step(s, hkcombo::startSelect(), k), unsigned(hkcombo::kStopHold | hkcombo::kStartHold | hkcombo::kWait));
    hkcombo::reset(s);
    EXPECT_FALSE(s.armed);
    EXPECT_FALSE(s.down[0]);
    EXPECT_EQ(s.pair, hkcombo::startSelect().value());
}

// The list both kinds of chord keep (the function button's too).
TEST(HotkeyCombo, WaitsRunOnceAndForget) {
    hkcombo::Waits w;
    w.add({311, 0, hkcombo::kSaveState, 1});
    w.add({311, 3, hkcombo::kLoadState, 1});
    w.add({310, 0, hkcombo::kLoadState, 0});
    w.add({311, 0, hkcombo::kRewind, 1});   // pressed again, its release missed: one wait, the last
    EXPECT_EQ(w.list.size(), 3u);
    EXPECT_EQ(w.letGo(0, 311), hkcombo::kRewind);
    EXPECT_EQ(w.letGo(0, 311), hkcombo::kNoHotkey);   // once
    EXPECT_EQ(w.letGo(3, 310), hkcombo::kNoHotkey);   // another controller's
    EXPECT_TRUE(w.has(3, 311));
    EXPECT_FALSE(w.has(0, 311));
    hkcombo::Waits::Wait got;
    EXPECT_FALSE(w.takeShoulder(-2, &got));
    ASSERT_TRUE(w.takeShoulder(0, &got));
    EXPECT_EQ(got.key, 310);
    w.dropDevice(3);
    EXPECT_TRUE(w.empty());
    w.add({312, 0, hkcombo::kRewind, -1});
    w.drop(0, 312);
    EXPECT_EQ(w.letGo(0, 312), hkcombo::kNoHotkey);
    w.add({312, 0, hkcombo::kRewind, -1});
    w.clear();
    EXPECT_TRUE(w.empty());
}

TEST(HotkeyCombo, ResetForgetsAWaitAndTheNoOp) {
    hkcombo::ChordState s;
    s.pair = hkcombo::startSelect().value();
    s.armed = s.noop = true;
    s.waits.add({311, 0, hkcombo::kSaveState, 1});
    hkcombo::reset(s);
    EXPECT_FALSE(s.armed);
    EXPECT_FALSE(s.noop);
    EXPECT_TRUE(s.waits.empty());
}

TEST(HotkeyCombo, RetroArchMenuComboSharedCases) {
    const njson::Value doc = cases();
    const njson::Value* list = doc.find("ra_combo");
    ASSERT_TRUE(list && list->isArray() && !list->arr.empty());
    for (const auto& c : list->arr) {
        std::vector<std::string> cur, want;
        for (const auto& v : c.find("cur")->arr) cur.push_back(v.str);
        for (const auto& v : c.find("write")->arr) want.push_back(v.str);
        std::string name = std::string(c.getBool("active") ? "active" : "not active") +
                           (c.getBool("marked") ? ", marked:" : ":");
        for (const auto& v : cur) name += " [" + v + "]";
        const hkcombo::RaComboPass r = hkcombo::raComboPass(c.getBool("active"), c.getBool("marked"), cur);
        EXPECT_EQ(r.write, want) << name;
        EXPECT_EQ(r.marked, c.getBool("marked_after")) << name;
    }
    hkcombo::Combo lr;
    ASSERT_TRUE(hkcombo::parse("BUTTON_THUMBL+BUTTON_THUMBR", &lr));
    EXPECT_TRUE(hkcombo::raComboActive(lr, true));
    EXPECT_FALSE(hkcombo::raComboActive(lr, false));   // Universal Hotkeys off puts RetroArch's back
    EXPECT_FALSE(hkcombo::raComboActive(hkcombo::startSelect(), true));
    EXPECT_FALSE(hkcombo::raComboActive(hkcombo::Combo(), true));
}
