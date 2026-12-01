// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The hotkey layer (core/Chords.h; docs/linux/controls.md 6, overlay.md 5.2 and 5.3), with a fake
// clock: what only padd has (several pads at once, withholding, the controller of each action, the
// menu switching under a held button). The rules both builds share are held to Nano's cases in
// shared_cases_test.cpp; tests/traces/chords.trace runs the same layer through the daemon's Router.
#include "core/Chords.h"

#include <linux/input.h>

#include <map>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "padd_test_util.h"

using namespace padd;

namespace {

constexpr int kPad = Chords::kBuiltIn;
constexpr int64_t kMs = Chords::kMs;

std::string fmt(const ChordAction& a) {
    switch (a.kind) {
        case ChordAction::Kind::Summon: return "summon " + std::to_string(a.summon) + " " + std::to_string(a.controller);
        case ChordAction::Kind::Hotkey: return "hotkey " + a.hotkey + " " + std::to_string(a.controller);
        case ChordAction::Kind::Quit: return "quit " + std::to_string(a.controller);
        case ChordAction::Kind::Emergency: return "emergency " + std::to_string(a.controller);
    }
    return "?";
}

// A layer for the ARC: its function button is BTN_MODE, and a game runs.
class ChordsTest : public ::testing::Test {
 protected:
    void SetUp() override {
        ChordConfig c;
        c.hotkey = BTN_MODE;
        chords.setConfig(c);
        chords.setGameRunning(true);
    }
    // One edge at ms; returns whether it was withheld, and appends the actions as text.
    bool key(int controller, uint16_t code, bool down, int64_t ms) {
        std::vector<ChordAction> out;
        std::set<uint16_t> keep = chords.keys(controller, {{code, down}}, ms * kMs, &out);
        for (const ChordAction& a : out) actions.push_back(fmt(a));
        return keep.count(code) > 0;
    }
    void tick(int64_t ms) {
        std::vector<ChordAction> out;
        chords.tick(ms * kMs, &out);
        for (const ChordAction& a : out) actions.push_back(fmt(a));
    }
    Chords chords;
    std::vector<std::string> actions;
};

using padd_test::Strings;

}  // namespace

TEST_F(ChordsTest, TapIsTheQuickMenu) {
    EXPECT_TRUE(key(kPad, BTN_MODE, true, 0));    // withheld
    EXPECT_FALSE(key(kPad, BTN_MODE, false, 500));
    EXPECT_EQ(actions, Strings{"summon 1 -1"});
}

TEST_F(ChordsTest, AnExternalGuideButtonIsAFunctionButtonToo) {
    EXPECT_TRUE(key(3, BTN_MODE, true, 0));
    key(3, BTN_MODE, false, 100);
    EXPECT_EQ(actions, Strings{"summon 1 3"});
}

TEST_F(ChordsTest, OnlyTheBuiltInPadsHotkeyButtonIsOneThere) {
    ChordConfig c = chords.config();
    c.hotkey = BTN_SELECT;  // a device whose function button maps to another code
    chords.setConfig(c);
    EXPECT_TRUE(key(kPad, BTN_SELECT, true, 0));
    key(kPad, BTN_SELECT, false, 100);
    EXPECT_FALSE(key(2, BTN_SELECT, true, 200));  // an external pad's Select is Select
    key(2, BTN_SELECT, false, 300);
    EXPECT_EQ(actions, Strings{"summon 1 -1"});
}

TEST_F(ChordsTest, AfterAChordTheReleaseOpensNothing) {
    key(kPad, BTN_MODE, true, 0);
    key(kPad, BTN_TL, true, 100);  // cancels the hold
    key(kPad, BTN_TL, false, 200);
    key(kPad, BTN_MODE, false, 3500);
    EXPECT_EQ(actions, Strings{"hotkey load_state -1"});
}

TEST_F(ChordsTest, HotkeysAreWithheldAndRun) {
    key(kPad, BTN_MODE, true, 0);
    EXPECT_TRUE(key(kPad, BTN_TR, true, 100));
    EXPECT_FALSE(key(kPad, BTN_TR, false, 150));  // the caller keeps a withheld press's release
    EXPECT_TRUE(key(kPad, BTN_TL2, true, 200));
    key(kPad, BTN_TL2, false, 250);
    EXPECT_TRUE(key(kPad, BTN_TR2, true, 300));
    key(kPad, BTN_TR2, false, 350);
    // No hotkey (nor Start, Select or the Button Map Button, BTN_SOUTH by default): withheld all
    // the same.
    EXPECT_TRUE(key(kPad, BTN_NORTH, true, 400));
    key(kPad, BTN_NORTH, false, 450);
    key(kPad, BTN_MODE, false, 500);  // after a chord: nothing
    EXPECT_EQ(actions, (Strings{"hotkey save_state -1", "hotkey rewind -1", "hotkey fast_forward -1"}));
}

TEST_F(ChordsTest, AChordCanSpanPads) {
    key(kPad, BTN_MODE, true, 0);
    EXPECT_TRUE(key(2, BTN_TR, true, 100));
    key(2, BTN_TR, false, 200);
    key(kPad, BTN_MODE, false, 300);
    EXPECT_EQ(actions, Strings{"hotkey save_state 2"});
}

TEST_F(ChordsTest, StartSelectAndTheButtonMap) {
    key(kPad, BTN_MODE, true, 0);
    EXPECT_TRUE(key(kPad, BTN_START, true, 100));
    key(kPad, BTN_START, false, 150);
    EXPECT_TRUE(key(kPad, BTN_SELECT, true, 200));  // the shader toggle: not on Linux, withheld
    key(kPad, BTN_SELECT, false, 250);
    EXPECT_TRUE(key(2, BTN_SOUTH, true, 300));
    key(2, BTN_SOUTH, false, 350);
    key(kPad, BTN_MODE, false, 400);
    EXPECT_EQ(actions, (Strings{"summon 2 -1", "summon 3 2"}));
}

TEST_F(ChordsTest, TheButtonMapIsByPositionAndHotkeysAsGamesSeeThem) {
    ChordConfig c = chords.config();
    c.swap = true;
    c.save = Phys::South;  // BUTTON_A: bottom without the swap, right with it, as Android's keycode
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 0);
    key(kPad, BTN_SOUTH, true, 100);  // the bottom button: the Button Map Button, whatever the swap
    key(kPad, BTN_SOUTH, false, 150);
    key(kPad, BTN_EAST, true, 200);  // the right button: games see BTN_SOUTH (BUTTON_A) under the swap
    key(kPad, BTN_EAST, false, 250);
    key(kPad, BTN_MODE, false, 300);
    EXPECT_EQ(actions, (Strings{"summon 3 -1", "hotkey save_state -1"}));
}

TEST_F(ChordsTest, UniversalHotkeysOff) {
    ChordConfig c = chords.config();
    c.hotkeysEnabled = false;
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 0);
    EXPECT_TRUE(key(kPad, BTN_TR, true, 100));  // no hotkey runs, but no half chord either
    key(kPad, BTN_TR, false, 150);
    EXPECT_TRUE(key(kPad, BTN_SOUTH, true, 200));  // the button map still works
    key(kPad, BTN_SOUTH, false, 250);
    key(kPad, BTN_MODE, false, 300);
    // No hold to quit; a tap opens the Quick Menu within 10 s.
    key(kPad, BTN_MODE, true, 1000);
    tick(5000);
    key(kPad, BTN_MODE, false, 9000);
    EXPECT_EQ(actions, (Strings{"summon 3 -1", "summon 1 -1"}));
    EXPECT_EQ(chords.nextDeadlineNs(), -1);
}

TEST_F(ChordsTest, HoldToQuit) {
    key(kPad, BTN_MODE, true, 1000);
    EXPECT_EQ(chords.nextDeadlineNs(), 4000 * kMs);
    tick(3999);
    EXPECT_TRUE(actions.empty());
    tick(4000);
    key(kPad, BTN_MODE, false, 4500);  // its release opens nothing
    EXPECT_EQ(actions, Strings{"quit -1"});
}

TEST_F(ChordsTest, HoldToQuitOffAndAHoldNotAlone) {
    ChordConfig c = chords.config();
    c.quitHold = false;
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 0);
    tick(5000);
    key(kPad, BTN_MODE, false, 5000);  // past 3 s: no Quick Menu either
    EXPECT_TRUE(actions.empty());
    c.quitHold = true;
    chords.setConfig(c);
    key(kPad, BTN_TL, true, 6000);  // already held: the hold needs the button on its own
    EXPECT_TRUE(key(kPad, BTN_MODE, true, 6100));
    EXPECT_EQ(chords.nextDeadlineNs(), -1);
    tick(9200);
    EXPECT_TRUE(actions.empty());
}

TEST_F(ChordsTest, AKeyHeldBeforeTheFunctionButtonPassesUntouched) {
    EXPECT_FALSE(key(kPad, BTN_TR, true, 0));
    key(kPad, BTN_MODE, true, 100);
    EXPECT_FALSE(key(kPad, BTN_TR, false, 200));
    key(kPad, BTN_MODE, false, 300);
    EXPECT_EQ(actions, Strings{"summon 1 -1"});
}

TEST_F(ChordsTest, TheQuitGameButton) {
    ChordConfig c = chords.config();
    c.quitButton = Phys::North;
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 0);
    key(kPad, BTN_NORTH, true, 100);
    key(kPad, BTN_NORTH, false, 900);  // under 1 s: cancelled
    key(kPad, BTN_NORTH, true, 1000);
    tick(2000);
    EXPECT_EQ(actions, Strings{"quit -1"});
}

TEST_F(ChordsTest, MenuShown) {
    chords.setMenuShown(true);
    EXPECT_TRUE(key(kPad, BTN_MODE, true, 0));  // never reaches the menu
    EXPECT_FALSE(key(kPad, BTN_TR, true, 100));  // goes to the menu as a normal press
    key(kPad, BTN_TR, false, 200);
    key(kPad, BTN_MODE, false, 300);              // a key came between: no summon
    key(kPad, BTN_MODE, true, 1000);
    key(kPad, BTN_MODE, false, 1200);             // a tap: summon 1, which closes the menu
    key(kPad, BTN_MODE, true, 2000);
    tick(5000);                                    // no hold to quit while shown
    tick(12000);                                   // the emergency at 10 s
    key(kPad, BTN_MODE, false, 12500);
    EXPECT_EQ(actions, (Strings{"summon 1 -1", "emergency -1"}));
}

TEST_F(ChordsTest, TheEmergencyHoldWorksWithTheMenuLeftShownAndNoGame) {
    // Intercept left on after the stage ended (an overlay crash): every padd device is silent, and
    // the 10 s hold still turns it off, as Android's does whenever drop_input is set.
    chords.setGameRunning(false);
    chords.setMenuShown(true);
    EXPECT_TRUE(key(kPad, BTN_MODE, true, 0));
    tick(5000);  // no hold to quit
    tick(10000);
    key(kPad, BTN_MODE, false, 10500);
    EXPECT_TRUE(key(2, BTN_MODE, true, 11000));  // an external pad's guide button too
    tick(21000);
    key(2, BTN_MODE, false, 21100);
    EXPECT_EQ(actions, (Strings{"emergency -1", "emergency 2"}));
    // Once the menu is gone, the home withholds nothing again.
    chords.setMenuShown(false);
    EXPECT_FALSE(key(kPad, BTN_MODE, true, 22000));
    key(kPad, BTN_MODE, false, 22100);
    tick(40000);
    EXPECT_EQ(actions.size(), 2u);
}

TEST_F(ChordsTest, OpeningTheMenuCancelsAHold) {
    key(kPad, BTN_MODE, true, 0);
    chords.setMenuShown(true);  // e.g. Power opened it
    tick(4000);
    key(kPad, BTN_MODE, false, 4100);
    EXPECT_TRUE(actions.empty());
}

TEST_F(ChordsTest, TheHomeWithholdsNothing) {
    chords.setGameRunning(false);
    EXPECT_FALSE(key(kPad, BTN_MODE, true, 0));
    EXPECT_FALSE(key(kPad, BTN_TR, true, 100));
    key(kPad, BTN_TR, false, 200);
    key(kPad, BTN_MODE, false, 300);
    tick(10000);
    EXPECT_TRUE(actions.empty());
}

TEST_F(ChordsTest, AGameStartingOrEndingForgetsTheChord) {
    key(kPad, BTN_MODE, true, 0);
    chords.setGameRunning(false);
    chords.setGameRunning(true);
    tick(5000);
    key(kPad, BTN_MODE, false, 5100);  // its key-up opens nothing
    EXPECT_TRUE(actions.empty());
}

TEST_F(ChordsTest, TheComboFromOneController) {
    EXPECT_FALSE(key(kPad, BTN_START, true, 0));
    EXPECT_FALSE(key(kPad, BTN_SELECT, true, 50));  // both still reach the game
    EXPECT_TRUE(key(kPad, BTN_TR, true, 100));
    key(kPad, BTN_TR, false, 150);
    EXPECT_FALSE(key(kPad, BTN_SOUTH, true, 200));  // not a hotkey button: reaches the game
    key(kPad, BTN_SOUTH, false, 250);
    key(kPad, BTN_SELECT, false, 300);
    key(kPad, BTN_START, false, 310);
    tick(5000);
    EXPECT_EQ(actions, Strings{"hotkey save_state -1"});
}

TEST_F(ChordsTest, TheComboHeldQuitsAndNeverOpensTheMenu) {
    key(kPad, BTN_SELECT, true, 0);
    key(kPad, BTN_START, true, 10);
    tick(3010);
    key(kPad, BTN_START, false, 3100);
    key(kPad, BTN_SELECT, false, 3100);
    EXPECT_EQ(actions, Strings{"quit -1"});
}

TEST_F(ChordsTest, TheComboIsNoChordAcrossPadsOrWithAnotherButtonHeld) {
    key(kPad, BTN_START, true, 0);
    key(2, BTN_SELECT, true, 10);
    EXPECT_FALSE(key(kPad, BTN_TR, true, 20));
    key(kPad, BTN_TR, false, 30);
    key(2, BTN_SELECT, false, 40);
    key(kPad, BTN_START, false, 50);
    key(kPad, BTN_SOUTH, true, 100);  // A + B + Start + Select resets many games
    key(kPad, BTN_START, true, 110);
    key(kPad, BTN_SELECT, true, 120);
    EXPECT_FALSE(key(kPad, BTN_TR, true, 130));
    tick(10000);
    EXPECT_TRUE(actions.empty());
}

TEST_F(ChordsTest, AStickClickComboNeedsItsWindow) {
    ChordConfig c = chords.config();
    ASSERT_TRUE(android::hkcombo::parse("BUTTON_THUMBL+BUTTON_THUMBR", &c.combo));
    chords.setConfig(c);
    key(kPad, BTN_THUMBL, true, 0);
    key(kPad, BTN_THUMBR, true, 500);  // past 200 ms: a sprint, then R3
    EXPECT_FALSE(key(kPad, BTN_TR, true, 600));
    key(kPad, BTN_TR, false, 650);
    key(kPad, BTN_THUMBR, false, 700);
    key(kPad, BTN_THUMBL, false, 700);
    key(kPad, BTN_THUMBL, true, 1000);
    key(kPad, BTN_THUMBR, true, 1150);
    EXPECT_TRUE(key(kPad, BTN_TR, true, 1200));
    EXPECT_EQ(actions, Strings{"hotkey save_state -1"});
}

TEST_F(ChordsTest, TheComboNeedsBindingsAndHotkeys) {
    ChordConfig c = chords.config();
    c.bindings = false;
    chords.setConfig(c);
    key(kPad, BTN_START, true, 0);
    key(kPad, BTN_SELECT, true, 10);
    EXPECT_FALSE(key(kPad, BTN_TR, true, 20));
    EXPECT_TRUE(actions.empty());
}

TEST_F(ChordsTest, AComboChangeDropsAnArmedChordAtOnce) {
    key(kPad, BTN_START, true, 0);
    key(kPad, BTN_SELECT, true, 10);
    EXPECT_TRUE(chords.comboArmed());
    EXPECT_EQ(chords.nextDeadlineNs(), 3010 * kMs);
    ChordConfig c = chords.config();
    ASSERT_TRUE(android::hkcombo::parse("BUTTON_THUMBL+BUTTON_THUMBR", &c.combo));
    chords.setConfig(c);  // no key between: the old combo's hold must not fire
    EXPECT_FALSE(chords.comboArmed());
    EXPECT_EQ(chords.nextDeadlineNs(), -1);
    tick(5000);
    EXPECT_TRUE(actions.empty());
}

TEST_F(ChordsTest, APadGoingAwayWhileHoldingTheFunctionButtonIsNoTap) {
    // The router forgets the controller before its mirror reports the releases (core/Router.h).
    key(2, BTN_MODE, true, 0);
    chords.controllerGone(2);
    key(2, BTN_MODE, false, 500);  // the mirror's drop
    tick(5000);
    EXPECT_TRUE(actions.empty());
    // The built-in pad's function button is a first press again.
    key(kPad, BTN_MODE, true, 6000);
    key(kPad, BTN_MODE, false, 6100);
    EXPECT_EQ(actions, Strings{"summon 1 -1"});
}

TEST_F(ChordsTest, TheMergedPadGoingWithTheFunctionButtonHeldIsNoTap) {
    // The merged pad is part of the built-in controller (kPad); when it leaves, the router tells the
    // hotkey layer which keys went with it (keysGone) instead of reporting them let go.
    key(kPad, BTN_MODE, true, 0);
    chords.keysGone(kPad, {BTN_MODE});
    tick(5000);
    EXPECT_TRUE(actions.empty());  // no hold to quit either
    key(kPad, BTN_MODE, true, 6000);
    key(kPad, BTN_MODE, false, 6100);
    EXPECT_EQ(actions, Strings{"summon 1 -1"});  // a first press again, then a tap
}

// Which store key feeds which setting (the values' own rules are Nano's: hkcombo::resolve and
// boolValue, NanoPadStandard.h's standardSettingButton, held to cases.json elsewhere).
TEST(ChordConfig, EachStoreKeyReachesItsSetting) {
    std::map<std::string, std::string> p;
    auto prop = [&](const std::string& k) {
        auto it = p.find(k);
        return it == p.end() ? std::string() : it->second;
    };
    p["persist.gammaos.hotkeys.enable"] = "0";
    p["persist.gammaos.hotkeys.save"] = "BUTTON_L1";
    p["persist.gammaos.hotkeys.load"] = "BUTTON_R1";
    p["persist.gammaos.hotkeys.fastforward"] = "BUTTON_L2";
    p["persist.gammaos.hotkeys.rewind"] = "BUTTON_R2";
    p["persist.gammaos.hotkeys.quit"] = "BUTTON_THUMBL";
    p["persist.gammaos.hotkeys.quithold"] = "false";
    p["persist.gammaos.hotkeys.buttonmap"] = "FACE_WEST";
    p["persist.gammaos.hotkeys.combo"] = "BUTTON_THUMBR+BUTTON_THUMBL";
    p["sys.gammaos.bindings.enabled"] = "0";
    p["persist.gammaos.gamepad.abxy_swap"] = "1";
    ChordConfig c = chordConfigFrom(prop, BTN_MODE, true);
    EXPECT_EQ(c.hotkey, BTN_MODE);
    EXPECT_FALSE(c.hotkeysEnabled);
    EXPECT_EQ(c.save, Phys::L1);
    EXPECT_EQ(c.load, Phys::R1);
    EXPECT_EQ(c.fastForward, Phys::L2);
    EXPECT_EQ(c.rewind, Phys::R2);
    EXPECT_EQ(c.quitButton, Phys::L3);
    EXPECT_FALSE(c.quitHold);
    EXPECT_EQ(c.buttonMap, Phys::West);
    EXPECT_EQ(c.combo.value(), "BUTTON_THUMBL+BUTTON_THUMBR");
    EXPECT_FALSE(c.bindings);
    EXPECT_TRUE(c.swap);
    // The legacy switch decides while the combo is unset, and stickClicks reaches resolve.
    p.erase("persist.gammaos.hotkeys.combo");
    p["persist.gammaos.hotkeys.startselect"] = "0";
    EXPECT_FALSE(chordConfigFrom(prop, BTN_MODE, true).combo.enabled);
    p["persist.gammaos.hotkeys.combo"] = "BUTTON_THUMBL+BUTTON_THUMBR";
    EXPECT_EQ(chordConfigFrom(prop, BTN_MODE, false).combo.value(), "BUTTON_START+BUTTON_SELECT");
    // The protocol header's key is NanoHotkeyCombo.h's.
    EXPECT_STREQ(thimsy::padd::kHotkeyComboKey, android::hkcombo::kProp);
    EXPECT_STREQ(thimsy::padd::kHotkeyStartSelectKey, android::hkcombo::kLegacyProp);
}

// controls.md test 37: a hotkey set to Y fires on the top button on every pad, as BUTTON_Y does on
// Android. The Thimsy Gamepad sends the top button as BTN_NORTH (307, the code BTN_X has).
TEST(ChordConfig, YIsTheTopButton) {
    std::map<std::string, std::string> p = {{"persist.gammaos.hotkeys.save", "KEYCODE_BUTTON_Y"},
                                            {"persist.gammaos.hotkeys.load", "BUTTON_X"},
                                            {"persist.gammaos.hotkeys.rewind", "DPAD_UP"},
                                            {"persist.gammaos.hotkeys.fastforward", "bogus"}};
    auto prop = [&](const std::string& k) {
        auto it = p.find(k);
        return it == p.end() ? std::string() : it->second;
    };
    ChordConfig c = chordConfigFrom(prop, BTN_MODE, true);
    EXPECT_EQ(c.save, Phys::North);
    EXPECT_EQ(c.load, Phys::West);
    EXPECT_EQ(c.rewind, Phys::kCount);       // the d-pad is a hat, never a key
    EXPECT_EQ(c.fastForward, Phys::kCount);  // a name no button sends: none, as Nano's settingButton
    Chords chords(c);
    chords.setGameRunning(true);
    std::vector<ChordAction> out;
    chords.keys(Chords::kBuiltIn, {{BTN_MODE, true}}, 0, &out);
    EXPECT_TRUE(chords.keys(Chords::kBuiltIn, {{BTN_WEST, true}}, 10 * kMs, &out).count(BTN_WEST));
    chords.keys(Chords::kBuiltIn, {{BTN_NORTH, true}}, 20 * kMs, &out);
    ASSERT_EQ(out.size(), 2u);
    EXPECT_EQ(out[0].hotkey, "load_state");  // the left button: X
    EXPECT_EQ(out[1].hotkey, "save_state");  // the top button: Y
}

// OA-76 Q10: each controller's keys by its pad's code family. xpad sends X (the left button) as 307
// and Y (the top) as 308; a gamepad.rst pad (a DualSense) Square as 308 and Triangle as 307. The
// Button Map Button set to FACE_WEST is the left button on both, and a hotkey set to BUTTON_Y the top.
TEST_F(ChordsTest, EachPadsButtonsByItsCodeFamily) {
    chords.setControllerCodes(2, android::bmap::PadCodes::XInput);
    ChordConfig c = chords.config();
    c.buttonMap = Phys::West;
    c.save = Phys::North;
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 0);
    EXPECT_TRUE(key(2, 307, true, 100));  // the Xbox pad's X: the button map
    key(2, 307, false, 150);
    EXPECT_TRUE(key(2, 308, true, 200));  // its Y: save state
    key(2, 308, false, 250);
    key(kPad, BTN_MODE, false, 300);
    key(kPad, BTN_MODE, true, 400);
    EXPECT_TRUE(key(3, 308, true, 500));  // the DualSense's Square: the button map
    key(3, 308, false, 550);
    EXPECT_TRUE(key(3, 307, true, 600));  // its Triangle: save state
    key(3, 307, false, 650);
    key(kPad, BTN_MODE, false, 700);
    EXPECT_EQ(actions, (Strings{"summon 3 2", "hotkey save_state 2", "summon 3 3", "hotkey save_state 3"}));
}

// The Xbox One S pad's first Bluetooth firmware (045e:02e0): its Xbox button is KEY_MENU, its function
// button; its LB is 308, L1 (load state by default), not the left face button. Withheld in its own
// codes. Gone, its family is forgotten: a gamepad.rst pad taking its number reads 308 as the left.
TEST_F(ChordsTest, TheLegacyXboxBluetoothPad) {
    chords.setControllerCodes(4, android::bmap::PadCodes::XboxBtLegacy);
    EXPECT_TRUE(key(4, KEY_MENU, true, 0));
    EXPECT_TRUE(key(4, 308, true, 100));
    key(4, 308, false, 150);
    key(4, KEY_MENU, false, 200);
    EXPECT_TRUE(key(4, KEY_MENU, true, 300));
    EXPECT_FALSE(key(4, KEY_MENU, false, 400));  // tapped: the Quick Menu
    chords.controllerGone(4);
    ChordConfig c = chords.config();
    c.buttonMap = Phys::West;
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 500);
    key(4, 308, true, 600);
    key(4, 308, false, 650);
    key(kPad, BTN_MODE, false, 700);
    EXPECT_EQ(actions, (Strings{"hotkey load_state 4", "summon 1 4", "summon 3 4"}));
}
