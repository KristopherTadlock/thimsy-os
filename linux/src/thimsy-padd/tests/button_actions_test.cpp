// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Custom Button Actions (core/ButtonActions.h; DECISIONS.md CU-W40-D5-1 to -4): which presses the rules
// take, when the actions fire, the steps each type takes, and the rules read from the store with
// Nano's own model (nano/NanoPadActions.h). tests/traces/button-actions.trace runs the same through
// the daemon's Router.
#include "core/ButtonActions.h"
#include "core/HotkeyRouter.h"
#include "thimsy/padd_protocol.h"

#include <linux/input.h>

#include <map>
#include <set>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "NanoPadTransform.h"

using namespace padd;
namespace pa = android::padactions;
namespace bm = android::bmap;

namespace {

constexpr int kPad = -1;  // Chords::kBuiltIn: Thimsy Gamepad
constexpr int kP2 = 2;    // another controller
constexpr int64_t kMs = 1000000;

KeyEdge down(uint16_t code) { return KeyEdge{code, true}; }
KeyEdge up(uint16_t code) { return KeyEdge{code, false}; }

pa::Rule rule(int code, const std::string& s, const std::string& l = "", int hold = 0) {
    pa::Rule r;
    r.code = code;
    r.s = s;
    r.l = l;
    r.hold = hold;
    return r;
}

struct Run {
    std::set<uint16_t> kept;
    std::vector<std::pair<int, pa::Presses::Fired>> fired;
    std::vector<KeyEdge> rest;
};

Run keys(ButtonActions& b, int controller, const std::vector<KeyEdge>& edges, int64_t ms) {
    Run r;
    r.kept = b.keys(controller, edges, ms * kMs, &r.fired, &r.rest);
    return r;
}

std::map<std::string, std::string> store;
std::string getStore(const std::string& k) {
    auto it = store.find(k);
    return it == store.end() ? std::string() : it->second;
}

}  // namespace

TEST(ButtonActionsTest, ARuleWithoutALongActionFiresAtThePress) {
    ButtonActions b;
    b.setRules({{BTN_TL, rule(BTN_TL, "key=115")}});
    Run r = keys(b, kPad, {down(BTN_TL)}, 10);
    EXPECT_EQ(r.kept, std::set<uint16_t>{BTN_TL});
    ASSERT_EQ(r.fired.size(), 1u);
    EXPECT_EQ(r.fired[0].first, kPad);
    EXPECT_EQ(r.fired[0].second.spec, "key=115");
    EXPECT_FALSE(r.fired[0].second.longPress);
    EXPECT_TRUE(r.rest.empty());
    r = keys(b, kPad, {up(BTN_TL)}, 20);
    EXPECT_TRUE(r.fired.empty());  // its release does nothing more
    EXPECT_TRUE(r.rest.empty());   // and is the action's too
}

TEST(ButtonActionsTest, AShortPressBeforeTheHoldAndALongOneAtIt) {
    ButtonActions b;
    b.setRules({{BTN_TL, rule(BTN_TL, "key=115", "key=114", 300)}});
    Run r = keys(b, kPad, {down(BTN_TL)}, 0);
    EXPECT_TRUE(r.fired.empty());
    EXPECT_EQ(b.nextDeadlineNs(), 300 * kMs);
    r = keys(b, kPad, {up(BTN_TL)}, 299);
    ASSERT_EQ(r.fired.size(), 1u);
    EXPECT_EQ(r.fired[0].second.spec, "key=115");
    EXPECT_EQ(b.nextDeadlineNs(), -1);

    keys(b, kPad, {down(BTN_TL)}, 1000);
    std::vector<std::pair<int, pa::Presses::Fired>> due;
    b.tick(1299 * kMs, &due);
    EXPECT_TRUE(due.empty());
    b.tick(1300 * kMs, &due);
    ASSERT_EQ(due.size(), 1u);
    EXPECT_TRUE(due[0].second.longPress);
    EXPECT_EQ(due[0].second.spec, "key=114");
    r = keys(b, kPad, {up(BTN_TL)}, 1400);
    EXPECT_TRUE(r.fired.empty());  // the long press has fired: the release does nothing
}

TEST(ButtonActionsTest, AHoldOfZeroIsTheEditorsDefault) {
    ButtonActions b;
    b.setRules({{BTN_TL, rule(BTN_TL, "", "dpadswap=")}});
    keys(b, kPad, {down(BTN_TL)}, 0);
    EXPECT_EQ(b.nextDeadlineNs(), pa::kDefaultHoldMs * kMs);
    // Only a long action: a short press fires nothing.
    Run r = keys(b, kPad, {up(BTN_TL)}, 100);
    EXPECT_TRUE(r.fired.empty());
}

TEST(ButtonActionsTest, ButtonsWithoutARuleGoOnAsTheyCame) {
    ButtonActions b;
    b.setRules({{BTN_TL, rule(BTN_TL, "key=115")}});
    Run r = keys(b, kPad, {down(BTN_SOUTH), down(BTN_TL)}, 0);
    EXPECT_EQ(r.kept, std::set<uint16_t>{BTN_TL});
    ASSERT_EQ(r.rest.size(), 1u);
    EXPECT_EQ(r.rest[0], down(BTN_SOUTH));
}

TEST(ButtonActionsTest, TheFunctionButtonIsNeverTaken) {
    ButtonActions b;
    b.setRules({{BTN_MODE, rule(BTN_MODE, "key=115")}, {BTN_TR2, rule(BTN_TR2, "key=114")}});
    b.setExempt({BTN_TR2});  // device.json's pad.hotkey.button
    Run r = keys(b, kPad, {down(BTN_MODE), down(BTN_TR2)}, 0);
    EXPECT_TRUE(r.kept.empty());
    EXPECT_TRUE(r.fired.empty());
    EXPECT_EQ(r.rest.size(), 2u);
}

TEST(ButtonActionsTest, TheMenuTakesNewPressesAndForgetsHeldOnes) {
    ButtonActions b;
    b.setRules({{BTN_TL, rule(BTN_TL, "key=115", "key=114")}});
    keys(b, kPad, {down(BTN_TL)}, 0);
    b.setIntercept(true);
    std::vector<std::pair<int, pa::Presses::Fired>> due;
    b.tick(10000 * kMs, &due);
    EXPECT_TRUE(due.empty());  // forgotten: no long press fires under the menu
    Run r = keys(b, kPad, {up(BTN_TL), down(BTN_TL)}, 10001);
    EXPECT_TRUE(r.fired.empty());
    EXPECT_TRUE(r.kept.empty());
    EXPECT_EQ(r.rest.size(), 2u);  // the menu's
    b.setIntercept(false);
    r = keys(b, kPad, {up(BTN_TL)}, 10002);  // that press was the menu's: so is its release
    EXPECT_EQ(r.rest.size(), 1u);
}

TEST(ButtonActionsTest, EachControllerHasItsOwnPresses) {
    ButtonActions b;
    b.setRules({{BTN_TL, rule(BTN_TL, "key=115", "key=114", 100)}});
    keys(b, kPad, {down(BTN_TL)}, 0);
    keys(b, kP2, {down(BTN_TL)}, 50);
    std::vector<std::pair<int, pa::Presses::Fired>> due;
    b.tick(100 * kMs, &due);
    ASSERT_EQ(due.size(), 1u);
    EXPECT_EQ(due[0].first, kPad);
    b.controllerGone(kP2);
    due.clear();
    b.tick(1000 * kMs, &due);
    EXPECT_TRUE(due.empty());  // the pad went: its press is forgotten
}

TEST(ButtonActionsTest, KeysGoneAreForgottenWithoutFiring) {
    ButtonActions b;
    b.setRules({{BTN_TL, rule(BTN_TL, "key=115", "key=114", 100)}});
    keys(b, kPad, {down(BTN_TL)}, 0);
    b.keysGone(kPad, {BTN_TL});
    std::vector<std::pair<int, pa::Presses::Fired>> due;
    b.tick(1000 * kMs, &due);
    EXPECT_TRUE(due.empty());
}

TEST(ButtonActionsTest, RulesNameGammapadsCodesOnEveryPad) {
    // gammapad's space crosses gamepad.rst's top and left buttons (NanoPadTransform.h): Nano's list
    // names 0x133 "X (West)", the left button, which Thimsy Gamepad sends as BTN_WEST (0x134).
    ButtonActions b;
    b.setRules({{0x133, rule(0x133, "key=115")}});
    Run r = keys(b, kPad, {down(BTN_WEST)}, 0);
    EXPECT_EQ(r.kept, std::set<uint16_t>{BTN_WEST});
    ASSERT_EQ(r.fired.size(), 1u);
    EXPECT_EQ(r.fired[0].second.code, 0x133);
    // An xpad pad sends its left button as BTN_X (0x133): the same rule.
    b.setControllerCodes(kP2, bm::PadCodes::XInput);
    r = keys(b, kP2, {down(BTN_X)}, 0);
    EXPECT_EQ(r.kept, std::set<uint16_t>{BTN_X});
    ASSERT_EQ(r.fired.size(), 1u);
    // And a tap of "X (West)" goes out in each pad's own code for the left button.
    EXPECT_EQ(b.deviceCode(kPad, 0x133), BTN_WEST);
    EXPECT_EQ(b.deviceCode(kP2, 0x133), BTN_X);
    // Keyboard keys are taken as they are.
    EXPECT_EQ(b.ruleCode(kPad, KEY_VOLUMEUP), KEY_VOLUMEUP);
    EXPECT_EQ(b.deviceCode(kPad, KEY_VOLUMEUP), KEY_VOLUMEUP);
}

// Nano's editor stores the code it reads from the pad, and a padd device sends a button after ABXY
// Swap and Button Remap (core/Merger.h); the edges here come before both. A rule is for the button
// the pad sends its code for.
TEST(ButtonActionsTest, WithAbxySwapARuleIsForTheButtonThePadSendsItsCodeFor) {
    ButtonActions b;
    // Captured with Swap on by pressing the bottom button: the pad sent BTN_EAST (305).
    b.setRules({{BTN_EAST, rule(BTN_EAST, "key=115")}});
    // Swap off: the right button sends 305 and has the rule; the bottom one has none.
    Run r = keys(b, kPad, {down(BTN_SOUTH)}, 0);
    EXPECT_TRUE(r.kept.empty());
    EXPECT_TRUE(r.fired.empty());
    ASSERT_EQ(r.rest.size(), 1u);
    keys(b, kPad, {up(BTN_SOUTH)}, 1);
    r = keys(b, kPad, {down(BTN_EAST)}, 2);
    EXPECT_EQ(r.kept, std::set<uint16_t>{BTN_EAST});
    EXPECT_EQ(r.fired.size(), 1u);
    keys(b, kPad, {up(BTN_EAST)}, 3);

    // Swap on: the bottom button sends 305, so the rule is its; the right one sends 304 and goes on.
    b.setSeen(/*swap=*/true, {});
    EXPECT_EQ(b.seenCode(kPad, BTN_SOUTH), BTN_EAST);
    EXPECT_EQ(b.seenCode(kPad, BTN_EAST), BTN_SOUTH);
    r = keys(b, kPad, {down(BTN_SOUTH)}, 10);
    EXPECT_EQ(r.kept, std::set<uint16_t>{BTN_SOUTH});  // withheld by the edge's own code
    ASSERT_EQ(r.fired.size(), 1u);
    EXPECT_EQ(r.fired[0].second.code, BTN_EAST);
    EXPECT_TRUE(r.rest.empty());
    r = keys(b, kPad, {up(BTN_SOUTH)}, 11);
    EXPECT_TRUE(r.rest.empty());  // its release is the action's too
    r = keys(b, kPad, {down(BTN_EAST)}, 12);
    EXPECT_TRUE(r.kept.empty());
    EXPECT_TRUE(r.fired.empty());
    EXPECT_EQ(r.rest.size(), 1u);

    // Top and left: the top button (BTN_NORTH) is sent as the left one with Swap on, which gammapad's
    // space names 0x133; off, it is 0x134 there (NanoPadTransform.h's ruleFromStandard).
    EXPECT_EQ(b.seenCode(kPad, BTN_NORTH), 0x133);
    EXPECT_EQ(b.seenCode(kPad, BTN_WEST), 0x134);
    b.setSeen(false, {});
    EXPECT_EQ(b.seenCode(kPad, BTN_NORTH), 0x134);
    // An xpad pad's left button is BTN_X (0x133) in its own codes: with Swap on its device sends the
    // top button's code for it, 0x134 in gammapad's space. Shoulders and keyboard keys never swap.
    b.setControllerCodes(kP2, bm::PadCodes::XInput);
    EXPECT_EQ(b.seenCode(kP2, BTN_X), 0x133);
    b.setSeen(true, {});
    EXPECT_EQ(b.seenCode(kP2, BTN_X), 0x134);
    EXPECT_EQ(b.seenCode(kPad, BTN_TL), BTN_TL);
    EXPECT_EQ(b.seenCode(kPad, KEY_VOLUMEUP), KEY_VOLUMEUP);
}

TEST(ButtonActionsTest, ARemappedButtonHasTheRuleOfTheCodeItIsSentAs) {
    // Button Remap sends R1 as L1 (remap_btn "311:310"): pressing R1 in the editor stores 310.
    ButtonActions b;
    b.setRules({{BTN_TL, rule(BTN_TL, "key=115")}, {BTN_TR, rule(BTN_TR, "key=114")}});
    b.setSeen(false, {{BTN_TR, BTN_TL}});
    Run r = keys(b, kPad, {down(BTN_TR)}, 0);
    EXPECT_EQ(r.kept, std::set<uint16_t>{BTN_TR});
    ASSERT_EQ(r.fired.size(), 1u);
    EXPECT_EQ(r.fired[0].second.spec, "key=115");  // L1's rule; no button sends 311 now
    // L1 itself still sends 310. Held with R1 it adds no second press, and the rule's press ends
    // with the last of the two.
    r = keys(b, kPad, {down(BTN_TL)}, 1);
    EXPECT_EQ(r.kept, std::set<uint16_t>{BTN_TL});
    EXPECT_TRUE(r.fired.empty());
    r = keys(b, kPad, {up(BTN_TR)}, 2);
    EXPECT_TRUE(r.rest.empty());
    r = keys(b, kPad, {up(BTN_TL)}, 3);
    EXPECT_TRUE(r.rest.empty());
    r = keys(b, kPad, {down(BTN_TL)}, 4);
    EXPECT_EQ(r.fired.size(), 1u);  // a new press
    keys(b, kPad, {up(BTN_TL)}, 5);
    // The swap first, then the remap, as the pad's output stage has them: with Swap on and A sent as
    // L1 ("304:310"), it is the right button (sent as 304 by the swap) that comes out as L1.
    b.setSeen(true, {{BTN_SOUTH, BTN_TL}});
    EXPECT_EQ(b.seenCode(kPad, BTN_EAST), BTN_TL);
    EXPECT_EQ(b.seenCode(kPad, BTN_SOUTH), BTN_EAST);
}

TEST(ButtonActionsTest, APressKeepsItsCodeWhenTheSettingsChangeUnderIt) {
    // A rule that turns ABXY Swap over at its press: the release is still that press's, and the
    // long action does not fire on a button no longer held.
    ButtonActions b;
    b.setRules({{BTN_SOUTH, rule(BTN_SOUTH, "key=115", "key=114", 300)}});
    Run r = keys(b, kPad, {down(BTN_SOUTH)}, 0);
    EXPECT_EQ(r.kept, std::set<uint16_t>{BTN_SOUTH});
    b.setSeen(true, {});
    r = keys(b, kPad, {up(BTN_SOUTH)}, 100);
    EXPECT_TRUE(r.rest.empty());
    ASSERT_EQ(r.fired.size(), 1u);
    EXPECT_EQ(r.fired[0].second.spec, "key=115");  // the short press
    std::vector<std::pair<int, pa::Presses::Fired>> due;
    b.tick(1000 * kMs, &due);
    EXPECT_TRUE(due.empty());
    EXPECT_EQ(b.nextDeadlineNs(), -1);
    // A key gone without a release (keysGone) is forgotten by the code its press had, too.
    b.setSeen(false, {});
    keys(b, kPad, {down(BTN_SOUTH)}, 2000);
    b.setSeen(true, {});
    b.keysGone(kPad, {BTN_SOUTH});
    b.tick(5000 * kMs, &due);
    EXPECT_TRUE(due.empty());
}

TEST(ButtonActionsTest, APressKeepsItsRuleWhenTheRulesAreReadAgain) {
    // Every settings change reads the rules again, a game's start among them: a button held then still
    // fires what it was pressed for, even where the new rules have nothing for it.
    ButtonActions b;
    b.setRules({{BTN_TL, rule(BTN_TL, "key=115", "key=114", 300)}});
    keys(b, kPad, {down(BTN_TL)}, 0);
    b.setRules({});
    EXPECT_EQ(b.nextDeadlineNs(), 300 * kMs);
    Run r = keys(b, kPad, {up(BTN_TL)}, 100);
    ASSERT_EQ(r.fired.size(), 1u);
    EXPECT_EQ(r.fired[0].second.spec, "key=115");
    EXPECT_TRUE(r.rest.empty());
    r = keys(b, kPad, {down(BTN_TL)}, 200);  // the next press goes by the new rules
    EXPECT_TRUE(r.fired.empty());
    EXPECT_EQ(r.rest.size(), 1u);
}

TEST(ButtonActionsTest, AKeyActionMayTapEveryKeyTheEditorOffers) {
    // The editor's Keys & Media list (NanoPadActions.h's kActionKeys) and the router's keys; the
    // overlay's key requests keep to the router's (CU-W40-D5-7).
    const std::set<uint16_t>& tap = ButtonActions::tapKeys();
    for (const android::padactions::ActionKey& k : android::padactions::kActionKeys) {
        EXPECT_TRUE(ButtonActions::actionKeys().count(static_cast<uint16_t>(k.code))) << k.name;
        EXPECT_TRUE(tap.count(static_cast<uint16_t>(k.code))) << k.name;
    }
    for (uint16_t c : routerKeys()) EXPECT_TRUE(tap.count(c)) << c;
    EXPECT_FALSE(tap.count(BTN_SOUTH));
    EXPECT_FALSE(tap.count(BTN_MODE));
    // The editor's "press to set" takes exactly these keys (NanoPadActions.h's isTapKey): a key added to
    // the router's names goes into its kMoreTapKeys too.
    for (int c = 0; c <= KEY_MAX; ++c) {
        EXPECT_EQ(pa::isTapKey(c), tap.count(static_cast<uint16_t>(c)) > 0) << c;
    }

    HotkeyRouter r;
    std::vector<HotkeyOut> out;
    EXPECT_FALSE(r.tapKey(KEY_VOLUMEUP, 0, &out));  // an overlay's request: not a router key
    EXPECT_TRUE(out.empty());
    EXPECT_TRUE(r.tapKey(KEY_VOLUMEUP, 0, &out, ButtonActions::tapKeys()));
    EXPECT_FALSE(out.empty());
    EXPECT_FALSE(r.tapKey(BTN_SOUTH, 0, &out, ButtonActions::tapKeys()));
}

TEST(ButtonActionsTest, TheStepsEachActionTakes) {
    store.clear();
    auto plan = [](const std::string& spec) { return ButtonActions::plan(kPad, spec, getStore); };
    EXPECT_TRUE(plan("").empty());
    std::vector<ActionStep> s = plan("key=115");
    ASSERT_EQ(s.size(), 1u);
    EXPECT_EQ(s[0].kind, ActionStep::Kind::KeyTap);
    EXPECT_EQ(s[0].code, KEY_VOLUMEUP);
    s = plan("key=582");  // Voice Command: a keyboard key above the buttons
    ASSERT_EQ(s.size(), 1u);
    EXPECT_EQ(s[0].kind, ActionStep::Kind::KeyTap);
    EXPECT_EQ(s[0].code, KEY_VOICECOMMAND);
    s = plan("key=304");
    ASSERT_EQ(s.size(), 1u);
    EXPECT_EQ(s[0].kind, ActionStep::Kind::PadTap);
    EXPECT_EQ(s[0].code, 304);
    EXPECT_EQ(plan("key=")[0].kind, ActionStep::Kind::Note);
    EXPECT_EQ(plan("key=99999")[0].kind, ActionStep::Kind::Note);

    // DPAD/Analog Swap turns both keys over together.
    s = plan("dpadswap=");
    ASSERT_EQ(s.size(), 2u);
    EXPECT_EQ(s[0], (ActionStep{ActionStep::Kind::Set, kPad, 0, android::padxform::kAnalogToDpadKey, "1"}));
    EXPECT_EQ(s[1], (ActionStep{ActionStep::Kind::Set, kPad, 0, android::padxform::kDpadToAnalogKey, "1"}));
    store[android::padxform::kAnalogToDpadKey] = "1";
    store[android::padxform::kDpadToAnalogKey] = "1";
    EXPECT_EQ(plan("dpadswap=")[0].value, "0");
    store[android::padxform::kDpadToAnalogKey] = "0";  // half on: the tile's next press turns both on
    EXPECT_EQ(plan("dpadswap=")[0].value, "1");

    s = plan("prop=persist.gammaos.hotkeys.enable=0");
    ASSERT_EQ(s.size(), 1u);
    EXPECT_EQ(s[0], (ActionStep{ActionStep::Kind::Set, kPad, 0, "persist.gammaos.hotkeys.enable", "0"}));
    EXPECT_EQ(plan("prop=sys.powerctl=reboot")[0].kind, ActionStep::Kind::Note);
    EXPECT_EQ(plan("prop=persist.thimsy.safe_mode_next=1")[0].kind, ActionStep::Kind::Note);

    // Launch App names an emulator definition (CU-W40-D5-9); anything else is only noted.
    s = plan("app=retroarch");
    ASSERT_EQ(s.size(), 1u);
    EXPECT_EQ(s[0], (ActionStep{ActionStep::Kind::OpenApp, kPad, 0, "", "retroarch"}));
    for (const char* spec : {"app=", "app=com.retroarch.aarch64/Main", "app=../x", "app=RetroArch"}) {
        EXPECT_EQ(plan(spec)[0].kind, ActionStep::Kind::Note) << spec;
    }
    // Run Shell Command goes to the session as it was typed (CU-W40-D5-10).
    s = plan("sh=date +%s; ls /storage");
    ASSERT_EQ(s.size(), 1u);
    EXPECT_EQ(s[0], (ActionStep{ActionStep::Kind::Shell, kPad, 0, "", "date +%s; ls /storage"}));
    EXPECT_EQ(plan("sh=")[0].kind, ActionStep::Kind::Note);

    for (const char* spec : {"act=com.a/.B", "teleport=1"}) {
        s = plan(spec);
        ASSERT_EQ(s.size(), 1u) << spec;
        EXPECT_EQ(s[0].kind, ActionStep::Kind::Note) << spec;
    }
}

TEST(ButtonActionsTest, LaunchAppsValue) {
    namespace pp = thimsy::padd;
    EXPECT_EQ(pp::padOpenValue(1234, "ppsspp"), "1234 ppsspp");
    long long ms = 0;
    std::string id;
    ASSERT_TRUE(pp::parsePadOpen("1234 ppsspp", &ms, &id));
    EXPECT_EQ(ms, 1234);
    EXPECT_EQ(id, "ppsspp");
    for (const char* bad : {"", "1234", " ppsspp", "12a4 ppsspp", "1234 PPSSPP", "1234 pp sspp", "1234 .x",
                            "12345678901234567890 x"}) {
        EXPECT_FALSE(pp::parsePadOpen(bad, &ms, &id)) << bad;
    }
    EXPECT_TRUE(pp::isDefinitionId("mupen64plus-next_1.0"));
    EXPECT_FALSE(pp::isDefinitionId(std::string(65, 'a')));
}

TEST(ButtonActionsTest, WhichPropertiesSetPropertyMayWrite) {
    EXPECT_TRUE(ButtonActions::propAllowed("persist.gammaos.gamepad.invert_left"));
    EXPECT_TRUE(ButtonActions::propAllowed("sys.gammaos.nano.dosleep"));
    EXPECT_FALSE(ButtonActions::propAllowed("persist.gammaos."));
    EXPECT_FALSE(ButtonActions::propAllowed("sys.thimsy.padd.intercept"));
    EXPECT_FALSE(ButtonActions::propAllowed("persist.thimsy.safe_mode_next"));
    EXPECT_FALSE(ButtonActions::propAllowed("ro.thimsy.device.slide"));
    EXPECT_FALSE(ButtonActions::propAllowed("persist.gammaos.a b"));
    EXPECT_FALSE(ButtonActions::propAllowed(""));
}

TEST(ButtonActionsTest, TheRulesFromTheStoreForTheDefinitionInFront) {
    store.clear();
    store["persist.gammaos.gamepad.act_count"] = "2";
    store["persist.gammaos.gamepad.act0_code"] = "310";
    store["persist.gammaos.gamepad.act0_s"] = "key=115";
    store["persist.gammaos.gamepad.act1_code"] = "311";
    store["persist.gammaos.gamepad.act1_s"] = "key=114";
    store["persist.gammaos.gamepad.pa_count"] = "1";
    store["persist.gammaos.gamepad.pa0_pkg"] = "ppsspp";
    store["persist.gammaos.gamepad.pa0_act_count"] = "1";
    store["persist.gammaos.gamepad.pa0_act0_code"] = "311";
    store["persist.gammaos.gamepad.pa0_act0_l"] = "dpadswap=";
    ButtonActions b;
    b.readRules(getStore, "");
    ASSERT_EQ(b.rules().size(), 2u);
    EXPECT_EQ(b.rules().at(311).s, "key=114");
    b.readRules(getStore, "ppsspp");
    ASSERT_EQ(b.rules().size(), 2u);
    EXPECT_EQ(b.rules().at(310).s, "key=115");  // the global rule stays
    EXPECT_EQ(b.rules().at(311).s, "");         // ppsspp's own takes R1's place
    EXPECT_EQ(b.rules().at(311).l, "dpadswap=");
    b.readRules(getStore, "retroarch");
    EXPECT_EQ(b.rules().at(311).s, "key=114");
}
