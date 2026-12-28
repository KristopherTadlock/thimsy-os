// Custom Button Actions' rule model (NanoPadActions.h): the keys Nano's Button Mapping editor writes,
// the rules that act for an app (the global ones, each replaced by the app's own rule for the same
// button), the action specs, and when a press fires its short and long actions. thimsy-padd carries
// the rules out on Linux with this model (core/ButtonActions.h; DECISIONS.md CU-W40-D5-1). Plain C++:
// also built and run on the host.

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

#include "NanoPadActions.h"

using namespace android::padactions;

namespace {

struct Store {
    std::map<std::string, std::string> v;
    Getter getter() const {
        return [this](const std::string& k) {
            auto it = v.find(k);
            return it == v.end() ? std::string() : it->second;
        };
    }
};

Rule rule(int code, const std::string& s, const std::string& l = "", int hold = 0) {
    Rule r;
    r.code = code;
    r.s = s;
    r.l = l;
    r.hold = hold;
    return r;
}

}  // namespace

TEST(NanoPadActionsTest, TheKeysTheEditorWrites) {
    EXPECT_EQ(scopePrefix(-1), "persist.gammaos.gamepad.");
    EXPECT_EQ(scopePrefix(3), "persist.gammaos.gamepad.pa3_");
    EXPECT_EQ(scopeKey(3), "persist.gammaos.gamepad.pa3_pkg");
    EXPECT_EQ(countKey(scopePrefix(-1)), "persist.gammaos.gamepad.act_count");
    EXPECT_EQ(ruleKey(scopePrefix(2), 5, "s"), "persist.gammaos.gamepad.pa2_act5_s");
    EXPECT_EQ(ruleKey(scopePrefix(-1), 0, "hold"), "persist.gammaos.gamepad.act0_hold");
}

TEST(NanoPadActionsTest, LoadRulesReadsTheListAndSkipsEmptySlots) {
    Store st;
    st.v["persist.gammaos.gamepad.act_count"] = "3";
    st.v["persist.gammaos.gamepad.act0_code"] = "310";
    st.v["persist.gammaos.gamepad.act0_s"] = "key=115";
    st.v["persist.gammaos.gamepad.act0_hold"] = "800";
    st.v["persist.gammaos.gamepad.act1_code"] = "0";  // no button chosen yet
    st.v["persist.gammaos.gamepad.act2_code"] = "311";
    st.v["persist.gammaos.gamepad.act2_l"] = "dpadswap=";
    const std::vector<Rule> rules = loadRules(st.getter(), scopePrefix(-1));
    ASSERT_EQ(rules.size(), 2u);
    EXPECT_EQ(rules[0], rule(310, "key=115", "", 800));
    EXPECT_EQ(rules[1], rule(311, "", "dpadswap="));
    EXPECT_TRUE(loadRules(Store().getter(), scopePrefix(-1)).empty());
}

TEST(NanoPadActionsTest, AnAppsRulesReplaceTheGlobalOnesButtonByButton) {
    Store st;
    st.v["persist.gammaos.gamepad.act_count"] = "2";
    st.v["persist.gammaos.gamepad.act0_code"] = "310";
    st.v["persist.gammaos.gamepad.act0_s"] = "key=115";
    st.v["persist.gammaos.gamepad.act1_code"] = "311";
    st.v["persist.gammaos.gamepad.act1_s"] = "key=114";
    st.v["persist.gammaos.gamepad.pa_count"] = "2";
    st.v["persist.gammaos.gamepad.pa0_pkg"] = "com.a";
    st.v["persist.gammaos.gamepad.pa1_pkg"] = "com.b";
    st.v["persist.gammaos.gamepad.pa1_act_count"] = "2";
    st.v["persist.gammaos.gamepad.pa1_act0_code"] = "311";
    st.v["persist.gammaos.gamepad.pa1_act0_l"] = "app=com.c";
    st.v["persist.gammaos.gamepad.pa1_act1_code"] = "310";  // a rule with no action replaces nothing
    const Getter get = st.getter();
    EXPECT_EQ(scopeFor(get, "com.b"), 1);
    EXPECT_EQ(scopeFor(get, "com.x"), -1);
    EXPECT_EQ(scopeFor(get, ""), -1);

    std::map<int, Rule> g = effectiveRules(get, "");
    ASSERT_EQ(g.size(), 2u);
    EXPECT_EQ(g.at(311).s, "key=114");
    EXPECT_EQ(effectiveRules(get, "com.a"), g);  // a scope with no rules of its own

    std::map<int, Rule> b = effectiveRules(get, "com.b");
    ASSERT_EQ(b.size(), 2u);
    EXPECT_EQ(b.at(311), rule(311, "", "app=com.c"));
    EXPECT_EQ(b.at(310).s, "key=115");
}

TEST(NanoPadActionsTest, ParseAction) {
    EXPECT_EQ(parseAction("").type, Type::None);
    Action a = parseAction("key=115");
    EXPECT_EQ(a.type, Type::Key);
    EXPECT_EQ(a.key, 115);
    EXPECT_EQ(parseAction("key=x").key, 0);
    EXPECT_EQ(parseAction("key=-3").key, 0);
    a = parseAction("prop=persist.gammaos.gamepad.invert_left=1=2");
    EXPECT_EQ(a.type, Type::Prop);
    EXPECT_EQ(a.name, "persist.gammaos.gamepad.invert_left");
    EXPECT_EQ(a.value, "1=2");
    EXPECT_EQ(parseAction("app=com.a").arg, "com.a");
    EXPECT_EQ(parseAction("act=com.a/.B").type, Type::Activity);
    EXPECT_EQ(parseAction("sh=echo a=b").arg, "echo a=b");
    EXPECT_EQ(parseAction("sh=echo a=b").type, Type::Shell);
    EXPECT_EQ(parseAction("dpadswap=").type, Type::DpadSwap);
    EXPECT_EQ(parseAction("dpadswap").type, Type::DpadSwap);
    EXPECT_EQ(parseAction("teleport=1").type, Type::Unknown);
}

TEST(NanoPadActionsTest, PressesFireShortAndLongActions) {
    Presses p;
    p.setRules({{310, rule(310, "key=115")}, {311, rule(311, "key=304", "dpadswap=", 300)}, {312, rule(312, "", "key=1")}});
    using F = Presses::Fired;
    // No long action: the short one at the press, nothing at the release.
    EXPECT_EQ(p.press(310, 0), (std::vector<F>{{310, false, "key=115"}}));
    EXPECT_TRUE(p.press(310, 5).empty());  // already down
    EXPECT_TRUE(p.release(310, 10).empty());
    EXPECT_TRUE(p.release(310, 11).empty());  // not seen pressed
    // Both: the short one at a release before the hold, the long one at the hold.
    EXPECT_TRUE(p.press(311, 100).empty());
    EXPECT_EQ(p.nextDeadline(), 400);
    EXPECT_EQ(p.release(311, 399), (std::vector<F>{{311, false, "key=304"}}));
    EXPECT_EQ(p.nextDeadline(), -1);
    p.press(311, 1000);
    EXPECT_TRUE(p.tick(1299).empty());
    EXPECT_EQ(p.tick(1300), (std::vector<F>{{311, true, "dpadswap="}}));
    EXPECT_TRUE(p.tick(1400).empty());
    EXPECT_TRUE(p.release(311, 1500).empty());
    // A release past the hold with no tick between still fires the long action, once.
    p.press(311, 2000);
    EXPECT_EQ(p.release(311, 2500), (std::vector<F>{{311, true, "dpadswap="}}));
    // Only a long action, at the default hold.
    p.press(312, 3000);
    EXPECT_EQ(p.nextDeadline(), 3000 + kDefaultHoldMs);
    EXPECT_TRUE(p.release(312, 3100).empty());
    // No rule: nothing.
    EXPECT_TRUE(p.press(400, 0).empty());
    EXPECT_FALSE(p.held(400));
}

// The "press a button" screen on Linux: Add Mapping's button to map.
TEST(NanoPadActionsTest, OnlyAGamepadsButtonIsTakenAsTheButtonToMap) {
    for (int code : {304, 305, 307, 308, 310, 311, 312, 313, 315, 317, 318}) {
        EXPECT_EQ(captureSource(code, false), Capture::Take) << code;
    }
    EXPECT_EQ(captureSource(306, false), Capture::Take);    // a pad's C button, sent as its own code
    EXPECT_EQ(captureSource(0x2c0, false), Capture::Take);  // a pad's first extra button
    // The device's volume buttons, a keyboard's Ctrl and Caps Lock, a mouse click, Voice Command.
    for (int code : {115, 114, 29, 58, 272, 582}) EXPECT_EQ(captureSource(code, false), Capture::Refuse) << code;
}

TEST(NanoPadActionsTest, TheFunctionButtonPowerBackAndEscapeCloseTheButtonToMapScreen) {
    EXPECT_EQ(captureSource(316, true), Capture::Leave);   // the RG ARC's F button
    EXPECT_EQ(captureSource(316, false), Capture::Leave);
    EXPECT_EQ(captureSource(68, true), Capture::Leave);    // a keyboard's F10, the function button there
    for (int code : {116, 158, 1}) EXPECT_EQ(captureSource(code, false), Capture::Leave) << code;
}

// The same screen for what an action taps ("press to set").
TEST(NanoPadActionsTest, TheTargetIsAnyKeyOrButtonThatCanBeTapped) {
    // Volume, Ctrl, Shift, Alt, punctuation, Escape, the bottom button, Guide, Voice Command.
    for (int code : {115, 29, 42, 56, 51, 12, 1, 304, 316, 582}) {
        EXPECT_EQ(captureTarget(code), Capture::Take) << code;
    }
    // Caps Lock, Num Lock, the keypad's 7, the 102nd key, a mouse click: no key of Thimsy Keys.
    for (int code : {58, 69, 71, 86, 272}) EXPECT_EQ(captureTarget(code), Capture::Refuse) << code;
}

TEST(NanoPadActionsTest, AForgottenPressFiresNothing) {
    Presses p;
    p.setRules({{311, rule(311, "key=304", "dpadswap=")}, {312, rule(312, "key=1", "key=2")}});
    p.press(311, 0);
    p.press(312, 0);
    p.forget(311);
    EXPECT_FALSE(p.held(311));
    EXPECT_TRUE(p.held(312));
    p.clear();
    EXPECT_TRUE(p.tick(10000).empty());
    EXPECT_TRUE(p.release(312, 10001).empty());
    // A press keeps the rule it started with.
    p.press(311, 20000);
    p.setRules({});
    EXPECT_EQ(p.release(311, 20010), (std::vector<Presses::Fired>{{311, false, "key=304"}}));
}
