// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The hotkey layer (core/Chords.h; docs/linux/controls.md 6, overlay.md 5.2 and 5.3), with a fake
// clock: what only padd has (several pads at once, withholding, the controller of each action, the
// menu switching under a held button). The rules both builds share are held to Nano's cases in
// shared_cases_test.cpp; tests/traces/chords.trace runs the same layer through the daemon's Router.
#include "core/Chords.h"

#include <linux/input.h>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "padd_test_util.h"

using namespace padd;

namespace {

constexpr int kPad = Chords::kBuiltIn;
constexpr int64_t kMs = Chords::kMs;

// The function button's state (a Function action) and its clean hold (a FunctionHold action) come
// with every press of it: "" here, which the fixture leaves out of actions; their tests read
// fnStates and holdStates.
std::string fmt(const ChordAction& a) {
    switch (a.kind) {
        case ChordAction::Kind::Summon: return "summon " + std::to_string(a.summon) + " " + std::to_string(a.controller);
        case ChordAction::Kind::Hotkey: return "hotkey " + a.hotkey + " " + std::to_string(a.controller);
        case ChordAction::Kind::Quit: return "quit " + std::to_string(a.controller);
        case ChordAction::Kind::Emergency: return "emergency " + std::to_string(a.controller);
        case ChordAction::Kind::Shader: return "shader " + std::to_string(a.controller);
        case ChordAction::Kind::Back: return "back " + std::to_string(a.key);
        case ChordAction::Kind::Function: return "";
        case ChordAction::Kind::FunctionHold: return "";
        case ChordAction::Kind::Menu: return "menu " + std::to_string(a.controller);
        case ChordAction::Kind::Tap: return "tap " + std::to_string(a.key);
        case ChordAction::Kind::DpadAxis: return "d-pad " + std::to_string(a.key);
        case ChordAction::Kind::GoHome: return std::string("go-home") + (a.quitSent ? " quit-sent" : "");
    }
    return "?";
}

// A layer for the ARC: its function button is BTN_MODE, and a game runs.
class ChordsTest : public ::testing::Test {
 protected:
    void SetUp() override {
        ChordConfig c;
        c.hotkey = BTN_MODE;
        c.combo = android::hkcombo::startSelect();  // chosen: it is Off by default (WithNoComboChosen...)
        chords.setConfig(c);
        chords.setGameRunning(true);
    }
    // One edge at ms; returns whether it was withheld, and appends the actions as text.
    bool key(int controller, uint16_t code, bool down, int64_t ms) {
        return report(controller, {{code, down}}, ms).count(code) > 0;
    }
    // Several edges of one report at ms, as Merger and Mirror give them (releases first, then presses,
    // each by code); returns every code withheld.
    std::set<uint16_t> report(int controller, const std::vector<KeyEdge>& edges, int64_t ms) {
        std::vector<ChordAction> out;
        std::set<uint16_t> keep = chords.keys(controller, edges, ms * kMs, &out);
        take(out);
        return keep;
    }
    void tick(int64_t ms) {
        std::vector<ChordAction> out;
        chords.tick(ms * kMs, &out);
        take(out);
    }
    void take(const std::vector<ChordAction>& out) {
        for (const ChordAction& a : out) {
            if (a.kind == ChordAction::Kind::Function) fnStates.push_back(a.down ? "fn 1" : "fn 0");
            else if (a.kind == ChordAction::Kind::FunctionHold)
                holdStates.push_back(a.down ? "hold " + std::to_string(a.holdSinceMs) : "hold 0");
            else actions.push_back(fmt(a));
        }
    }
    Chords chords;
    std::vector<std::string> actions;
    std::vector<std::string> fnStates;    // the function button's state as it went out
    std::vector<std::string> holdStates;  // the clean hold as it went out ("hold <since ms>", "hold 0")
};

using padd_test::Strings;
using Codes = std::set<uint16_t>;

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
    EXPECT_TRUE(key(2, BTN_SELECT, true, 200));  // an external pad's Select is Select: half of the combo
    key(2, BTN_SELECT, false, 300);
    EXPECT_EQ(actions, (Strings{"summon 1 -1", "tap 314"}));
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

// Both buttons in one report. Merger lists R1 (311) before the function button (316), and the chord
// still counts: R1 never reaches the game.
TEST_F(ChordsTest, AChordPressedInOneReport) {
    EXPECT_EQ(report(kPad, {{BTN_TR, true}, {BTN_MODE, true}}, 0), (Codes{BTN_TR, BTN_MODE}));
    EXPECT_TRUE(report(kPad, {{BTN_TR, false}, {BTN_MODE, false}}, 100).empty());
    EXPECT_EQ(actions, Strings{"hotkey save_state -1"});  // and no Quick Menu
}

// A key let go in the report the function button goes down in is not held with it: the hold is clean.
TEST_F(ChordsTest, AKeyLetGoAsTheFunctionButtonGoesDownLeavesTheHoldClean) {
    EXPECT_FALSE(key(kPad, BTN_TR, true, 0));
    EXPECT_EQ(report(kPad, {{BTN_TR, false}, {BTN_MODE, true}}, 100), Codes{BTN_MODE});
    EXPECT_EQ(holdStates, Strings{"hold 100"});
    EXPECT_EQ(chords.nextDeadlineNs(), 3100 * kMs);
    tick(3100);
    EXPECT_EQ(actions, Strings{"quit -1"});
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
    EXPECT_TRUE(key(kPad, BTN_SELECT, true, 200));  // the global shader (C-9a), Select withheld
    key(kPad, BTN_SELECT, false, 250);
    EXPECT_TRUE(key(2, BTN_SOUTH, true, 300));
    key(2, BTN_SOUTH, false, 350);
    key(kPad, BTN_MODE, false, 400);
    EXPECT_EQ(actions, (Strings{"summon 2 -1", "shader -1", "summon 3 2"}));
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

// The Disc Swap Button (W40-D5b; nano-144's HOTKEYS.md, Disc swap): the function button + the left
// button runs the profile's disc_next, by position, so ABXY Swap never moves it.
TEST_F(ChordsTest, TheDiscSwapButtonIsAHotkeyByPosition) {
    key(kPad, BTN_MODE, true, 0);
    EXPECT_TRUE(key(kPad, BTN_WEST, true, 100));
    key(kPad, BTN_WEST, false, 150);
    key(kPad, BTN_MODE, false, 200);
    ChordConfig c = chords.config();
    c.swap = true;
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 300);
    key(kPad, BTN_WEST, true, 400);   // still the left button under the swap
    key(kPad, BTN_WEST, false, 450);
    key(kPad, BTN_NORTH, true, 500);  // the top button, which games see as the left: no disc
    key(kPad, BTN_NORTH, false, 550);
    key(kPad, BTN_MODE, false, 600);
    EXPECT_EQ(actions, (Strings{"hotkey disc_next -1", "hotkey disc_next -1"}));
}

TEST_F(ChordsTest, TheDiscSwapButtonOffOrHotkeysOff) {
    ChordConfig c = chords.config();
    c.disc = Phys::kCount;  // Off (NONE)
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 0);
    EXPECT_TRUE(key(kPad, BTN_WEST, true, 100));  // withheld as any chord, but nothing runs
    key(kPad, BTN_WEST, false, 150);
    key(kPad, BTN_MODE, false, 200);
    c.disc = Phys::West;
    c.hotkeysEnabled = false;
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 300);
    key(kPad, BTN_WEST, true, 400);
    key(kPad, BTN_WEST, false, 450);
    key(kPad, BTN_MODE, false, 500);
    EXPECT_TRUE(actions.empty());
}

TEST_F(ChordsTest, TheDiscSwapButtonThroughTheCombo) {
    key(kPad, BTN_START, true, 0);
    key(kPad, BTN_SELECT, true, 50);
    EXPECT_TRUE(key(kPad, BTN_WEST, true, 100));  // a hotkey button with the combo: kept from the game
    key(kPad, BTN_WEST, false, 150);
    key(kPad, BTN_SELECT, false, 300);
    key(kPad, BTN_START, false, 310);
    EXPECT_EQ(actions, Strings{"hotkey disc_next -1"});
}

TEST_F(ChordsTest, UniversalHotkeysOff) {
    ChordConfig c = chords.config();
    c.hotkeysEnabled = false;
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 0);
    EXPECT_FALSE(key(kPad, BTN_TR, true, 100));  // no hotkey: the game's, as on Android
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

// A key held since before the function button (R2 on the gas) does not stop the hold to quit, as on
// Android, whose press posts mNanoHoldQuit whatever else is down.
TEST_F(ChordsTest, AKeyAlreadyHeldLeavesTheHoldToQuit) {
    EXPECT_FALSE(key(kPad, BTN_TR2, true, 0));
    EXPECT_TRUE(key(kPad, BTN_MODE, true, 100));
    EXPECT_EQ(chords.nextDeadlineNs(), 3100 * kMs);
    tick(3099);
    EXPECT_TRUE(actions.empty());
    tick(3100);
    EXPECT_EQ(actions, Strings{"quit -1"});
}

// The function button pressed under the held hotkey combo ends the combo's hold to quit and starts its own.
TEST_F(ChordsTest, TheFunctionButtonUnderTheComboHasItsOwnHoldToQuit) {
    key(kPad, BTN_START, true, 0);
    key(kPad, BTN_SELECT, true, 10);
    EXPECT_EQ(chords.nextDeadlineNs(), 3010 * kMs);
    key(kPad, BTN_MODE, true, 1000);
    EXPECT_EQ(chords.nextDeadlineNs(), 4000 * kMs);
    tick(3999);
    EXPECT_TRUE(actions.empty());
    tick(4000);
    EXPECT_EQ(actions, Strings{"quit -1"});
}

// Hold to Quit is the Quit Game Button's setting: off, its release quits, with the function button
// and with the combo. The 3 s holds stay (PhoneWindowManager's nanoHotkey and mNanoHoldQuit).
TEST_F(ChordsTest, HoldToQuitOffIsTheQuitGameButtonsAlone) {
    ChordConfig c = chords.config();
    c.quitButton = Phys::North;
    c.quitHold = false;
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 0);
    EXPECT_TRUE(key(kPad, BTN_NORTH, true, 100));
    EXPECT_TRUE(actions.empty());
    EXPECT_EQ(chords.nextDeadlineNs(), -1);
    key(kPad, BTN_NORTH, false, 150);
    EXPECT_EQ(actions, Strings{"quit -1"});
    key(kPad, BTN_MODE, false, 200);  // a chord: no Quick Menu
    EXPECT_EQ(actions, Strings{"quit -1"});

    actions.clear();
    key(kPad, BTN_START, true, 1000);
    key(kPad, BTN_SELECT, true, 1010);
    EXPECT_EQ(chords.nextDeadlineNs(), 4010 * kMs);  // the combo's own hold
    EXPECT_TRUE(key(kPad, BTN_NORTH, true, 1100));
    EXPECT_TRUE(actions.empty());
    key(kPad, BTN_NORTH, false, 1150);
    EXPECT_EQ(actions, Strings{"quit -1"});
    key(kPad, BTN_SELECT, false, 1200);
    key(kPad, BTN_START, false, 1210);

    actions.clear();
    key(kPad, BTN_MODE, true, 2000);
    tick(5000);
    EXPECT_EQ(actions, Strings{"quit -1"});
}

// Universal Hotkeys turned off while the function button is held: no quit at 3 s (Android asks the
// setting again then), and let go within 10 s it opens the Quick Menu. The combo's hold ends too.
TEST_F(ChordsTest, UniversalHotkeysTurnedOffUnderAHold) {
    key(kPad, BTN_MODE, true, 0);
    ChordConfig c = chords.config();
    c.hotkeysEnabled = false;
    chords.setConfig(c);
    EXPECT_EQ(chords.nextDeadlineNs(), 10000 * kMs);  // the emergency, as one pressed now
    tick(3000);
    EXPECT_TRUE(actions.empty());
    key(kPad, BTN_MODE, false, 4000);
    EXPECT_EQ(actions, Strings{"summon 1 -1"});

    c.hotkeysEnabled = true;
    chords.setConfig(c);
    key(kPad, BTN_START, true, 5000);
    key(kPad, BTN_SELECT, true, 5010);
    EXPECT_EQ(chords.nextDeadlineNs(), 8010 * kMs);
    c.hotkeysEnabled = false;
    chords.setConfig(c);
    EXPECT_EQ(chords.nextDeadlineNs(), -1);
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
    EXPECT_EQ(chords.nextDeadlineNs(), 2000 * kMs);  // the daemon wakes for it
    tick(2000);
    EXPECT_EQ(actions, Strings{"quit -1"});
}

TEST_F(ChordsTest, TheQuitGameButtonThroughTheCombo) {
    ChordConfig c = chords.config();
    c.quitButton = Phys::North;
    chords.setConfig(c);
    key(kPad, BTN_START, true, 0);
    key(kPad, BTN_SELECT, true, 50);
    EXPECT_TRUE(key(kPad, BTN_NORTH, true, 100));
    EXPECT_EQ(chords.nextDeadlineNs(), 1100 * kMs);  // its 1 s, and no longer the combo's 3 s
    tick(1100);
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

// CU-W40-D3-2: with the menu shown, the function button with Start or the Button Map Button is the
// same chord as over the game (nano-144's evdev path: Anbernic + Start, Anbernic + bottom); any other
// key goes to the menu, and no hotkey runs. The Toolbox switch off changes only the lone tap.
TEST_F(ChordsTest, MenuShownChords) {
    ChordConfig c = chords.config();
    c.buttonMap = Phys::South;
    chords.setConfig(c);
    chords.setMenuShown(true);
    key(kPad, BTN_MODE, true, 0);
    EXPECT_TRUE(key(kPad, BTN_START, true, 100));   // Applications: kept from the menu
    EXPECT_TRUE(key(kPad, BTN_SOUTH, true, 200));   // the button map: kept from the menu
    EXPECT_FALSE(key(kPad, BTN_NORTH, true, 300));  // the menu's, as a normal press; no hotkey
    key(kPad, BTN_NORTH, false, 350);
    key(kPad, BTN_SOUTH, false, 400);
    key(kPad, BTN_START, false, 500);
    key(kPad, BTN_MODE, false, 600);                // a chord: no summon 1
    EXPECT_EQ(actions, (Strings{"summon 3 -1", "summon 2 -1"}));  // each as its button is let go

    actions.clear();
    c.fnToSystem = false;
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 1000);
    EXPECT_TRUE(key(kPad, BTN_START, true, 1100));
    key(kPad, BTN_START, false, 1200);
    key(kPad, BTN_MODE, false, 1300);
    key(kPad, BTN_MODE, true, 2000);
    key(kPad, BTN_MODE, false, 2100);               // the lone tap: nothing
    EXPECT_EQ(actions, Strings{"summon 2 -1"});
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

// The combo held as the menu opens: its hold to quit ends, and a hotkey button is the menu's.
TEST_F(ChordsTest, OpeningTheMenuEndsTheCombosHoldAndHotkeys) {
    key(kPad, BTN_START, true, 0);
    key(kPad, BTN_SELECT, true, 10);
    chords.setMenuShown(true);
    EXPECT_EQ(chords.nextDeadlineNs(), -1);
    tick(4000);
    EXPECT_FALSE(key(kPad, BTN_TR, true, 4100));
    key(kPad, BTN_SELECT, false, 4200);
    chords.setMenuShown(false);
    key(kPad, BTN_START, false, 4300);  // no tap in the game either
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
    EXPECT_TRUE(key(kPad, BTN_START, true, 0));
    EXPECT_TRUE(key(kPad, BTN_SELECT, true, 50));  // neither reaches the game
    EXPECT_TRUE(key(kPad, BTN_TR, true, 100));
    key(kPad, BTN_TR, false, 150);
    EXPECT_TRUE(key(kPad, BTN_SOUTH, true, 200));  // no hotkey button: kept all the same
    key(kPad, BTN_SOUTH, false, 250);
    key(kPad, BTN_SELECT, false, 300);
    EXPECT_TRUE(key(kPad, BTN_EAST, true, 305));  // Start is still held
    key(kPad, BTN_EAST, false, 306);
    key(kPad, BTN_START, false, 310);
    EXPECT_FALSE(key(kPad, BTN_EAST, true, 400));  // over: the game's again
    key(kPad, BTN_EAST, false, 410);
    tick(5000);
    EXPECT_EQ(actions, Strings{"hotkey save_state -1"});
}

TEST_F(ChordsTest, TheComboPressedInOneReport) {
    EXPECT_EQ(report(kPad, {{BTN_SELECT, true}, {BTN_START, true}}, 0), (Codes{BTN_SELECT, BTN_START}));
    EXPECT_EQ(chords.nextDeadlineNs(), 3000 * kMs);
    EXPECT_TRUE(key(kPad, BTN_TR, true, 100));
    key(kPad, BTN_TR, false, 200);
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

TEST_F(ChordsTest, TheComboIsNoChordAcrossPads) {
    key(kPad, BTN_START, true, 0);
    key(2, BTN_SELECT, true, 10);
    EXPECT_FALSE(key(kPad, BTN_TR, true, 20));
    key(kPad, BTN_TR, false, 30);
    EXPECT_TRUE(actions.empty());
    key(2, BTN_SELECT, false, 40);  // each was its own press: a tap each
    key(kPad, BTN_START, false, 50);
    EXPECT_EQ(actions, (Strings{"tap 314", "tap 315"}));
}

// A button held before the combo stays the game's and runs no hotkey; the combo works, but does not quit.
TEST_F(ChordsTest, TheComboWithAnotherButtonHeldRunsHotkeysAndQuitsNothing) {
    EXPECT_FALSE(key(kPad, BTN_SOUTH, true, 100));
    EXPECT_TRUE(key(kPad, BTN_START, true, 110));
    EXPECT_TRUE(key(kPad, BTN_SELECT, true, 120));
    tick(10000);
    key(kPad, BTN_SOUTH, false, 10010);
    EXPECT_TRUE(actions.empty());
    EXPECT_TRUE(key(kPad, BTN_TR, true, 10020));
    key(kPad, BTN_TR, false, 10030);
    EXPECT_EQ(actions, Strings{"hotkey save_state -1"});
}

// ---- the combo's buttons are kept while held (CU-HOTKEY-HOLD-1). The rules are in cases.json; here what the
// layer adds to them ----

TEST_F(ChordsTest, AComboButtonLetGoIsATapHoweverLongItWasHeld) {
    EXPECT_TRUE(key(kPad, BTN_START, true, 0));
    tick(20000);
    EXPECT_TRUE(actions.empty());  // nothing while it is held, however long: no timer decides
    key(kPad, BTN_START, false, 20001);
    EXPECT_EQ(actions, Strings{"tap 315"});
}

// The owner, 2026-12-30: "the binding of hotkeys to controller inputs should be default off" and "the
// anbernic/home/function buttons are always enabled".
TEST_F(ChordsTest, WithNoComboChosenEveryPadButtonIsTheGames) {
    chords.setConfig(chordConfigFrom([](const std::string&) { return std::string(); }, BTN_MODE, true));
    EXPECT_FALSE(chords.config().combo.enabled);
    for (bool withoutSticks : {false, true}) {   // a controller without L3 or R3 brings no combo either
        SCOPED_TRACE(withoutSticks);
        chords.setPadWithoutSticks(withoutSticks);
        const std::vector<uint16_t> all = {BTN_THUMBL, BTN_THUMBR, BTN_START, BTN_SELECT, BTN_SOUTH, BTN_EAST, BTN_NORTH,
                                           BTN_WEST,   BTN_TL,     BTN_TR,    BTN_TL2,    BTN_TR2};
        for (uint16_t code : all) EXPECT_FALSE(key(kPad, code, true, 100)) << code;
        EXPECT_FALSE(chords.triggerChord());
        EXPECT_EQ(chords.nextDeadlineNs(), -1);   // no hold to quit
        tick(9000);
        for (uint16_t code : all) EXPECT_FALSE(key(kPad, code, false, 9100)) << code;
        EXPECT_TRUE(actions.empty());
    }
    // The function button has its hotkeys, and what it uses stays from the game.
    key(kPad, BTN_MODE, true, 10000);
    EXPECT_TRUE(chords.triggerChord());
    EXPECT_TRUE(key(kPad, BTN_TR, true, 10100));
    key(kPad, BTN_TR, false, 10200);
    key(kPad, BTN_MODE, false, 10300);
    EXPECT_EQ(actions, Strings{"hotkey save_state -1"});
}

TEST_F(ChordsTest, WithL3AndR3StartAndSelectAreTheGames) {
    ChordConfig c = chords.config();
    c.combo = android::hkcombo::resolve("BUTTON_THUMBL+BUTTON_THUMBR", "", true);
    chords.setConfig(c);
    EXPECT_FALSE(key(kPad, BTN_START, true, 0));
    EXPECT_FALSE(key(kPad, BTN_SELECT, true, 10));
    tick(9000);
    EXPECT_FALSE(key(kPad, BTN_SOUTH, true, 9010));  // A + B + Start + Select, a port's own quit
    for (uint16_t code : {BTN_SOUTH, BTN_START, BTN_SELECT}) key(kPad, code, false, 9100);
    EXPECT_TRUE(actions.empty());
}

// An external controller without L3 or R3 (player 1's): Start + Select is a combo beside L3 + R3, the hold to
// quit included, and is the game's again when that controller has gone.
TEST_F(ChordsTest, AControllerWithoutStickClicksHasStartAndSelect) {
    ChordConfig c = chords.config();
    c.combo = android::hkcombo::resolve("BUTTON_THUMBL+BUTTON_THUMBR", "", true);
    chords.setConfig(c);
    chords.setPadWithoutSticks(true);
    EXPECT_TRUE(key(2, BTN_START, true, 0));
    EXPECT_TRUE(key(2, BTN_SELECT, true, 10));
    EXPECT_TRUE(key(2, BTN_TR, true, 100));
    key(2, BTN_TR, false, 150);
    for (uint16_t code : {BTN_START, BTN_SELECT}) key(2, code, false, 200);
    key(2, BTN_START, true, 1000);
    key(2, BTN_SELECT, true, 1010);
    tick(4010);
    for (uint16_t code : {BTN_START, BTN_SELECT}) key(2, code, false, 4100);
    key(kPad, BTN_THUMBL, true, 5000);
    key(kPad, BTN_THUMBR, true, 5010);
    key(kPad, BTN_TL, true, 5100);
    key(kPad, BTN_TL, false, 5150);
    for (uint16_t code : {BTN_THUMBL, BTN_THUMBR}) key(kPad, code, false, 5200);
    EXPECT_EQ(actions, (Strings{"hotkey save_state 2", "quit 2", "hotkey load_state -1"}));
    chords.setPadWithoutSticks(false);
    EXPECT_FALSE(key(kPad, BTN_START, true, 6000));
}

// A setting changed, the hotkeys or the bindings turned off, a menu, the game's end or the controller's under
// a held combo button: its release is no tap in what is there then.
TEST_F(ChordsTest, WhatChangesUnderAHeldComboButtonLeavesNoTap) {
    const ChordConfig all = chords.config();
    int64_t t = 0;
    for (int how = 0; how < 7; ++how) {
        SCOPED_TRACE(how);
        EXPECT_TRUE(key(kPad, BTN_START, true, t += 100));
        ChordConfig c = all;
        if (how == 0) c.combo = android::hkcombo::resolve("BUTTON_THUMBL+BUTTON_THUMBR", "", true);
        if (how == 1) c.hotkeysEnabled = false;
        if (how == 2) c.bindings = false;
        chords.setConfig(c);
        if (how == 3) chords.setMenuShown(true);
        if (how == 4) chords.setGameRunning(false);
        if (how == 5) chords.controllerGone(kPad);
        if (how == 6) chords.spendCombo();  // asleep, or Mouse Mode's
        key(kPad, BTN_START, false, t += 100);
        chords.setConfig(all);
        chords.setMenuShown(false);
        chords.setGameRunning(true);
        EXPECT_TRUE(actions.empty());
    }
}

// ---- hotkeys run as their button is let go: what drops one, and L1 + R1 on Start + Select. What both
// builds share is in cases.json ("combo_step", "chords") ----

TEST_F(ChordsTest, TheMenuOpeningDropsAWaitingHotkey) {
    key(kPad, BTN_MODE, true, 0);
    EXPECT_TRUE(key(kPad, BTN_TR, true, 100));
    chords.setMenuShown(true);
    key(kPad, BTN_TR, false, 200);
    key(kPad, BTN_MODE, false, 300);
    chords.setMenuShown(false);
    // The combo's the same.
    key(kPad, BTN_START, true, 1000);
    key(kPad, BTN_SELECT, true, 1010);
    EXPECT_TRUE(key(kPad, BTN_TL, true, 1100));
    chords.setMenuShown(true);
    key(kPad, BTN_TL, false, 1200);
    chords.setMenuShown(false);
    EXPECT_TRUE(actions.empty());
}

TEST_F(ChordsTest, TheGameEndingDropsAWaitingHotkey) {
    key(kPad, BTN_START, true, 0);
    key(kPad, BTN_SELECT, true, 10);
    EXPECT_TRUE(key(kPad, BTN_TL, true, 100));
    key(kPad, BTN_MODE, true, 150);
    EXPECT_TRUE(key(kPad, BTN_TR, true, 200));
    chords.setGameRunning(false);
    chords.setGameRunning(true);
    key(kPad, BTN_TL, false, 300);
    key(kPad, BTN_TR, false, 310);
    key(kPad, BTN_MODE, false, 320);
    EXPECT_TRUE(actions.empty());
}

TEST_F(ChordsTest, AnotherGamesStageDropsAWaitingHotkey) {
    chords.setGame("100");
    key(kPad, BTN_START, true, 0);
    key(kPad, BTN_SELECT, true, 10);
    EXPECT_TRUE(key(kPad, BTN_TL, true, 100));
    chords.setGame("100");  // any other setting changed: the same game
    key(kPad, BTN_TL, false, 200);
    EXPECT_EQ(actions, Strings{"hotkey load_state -1"});
    actions.clear();
    EXPECT_TRUE(key(kPad, BTN_TL, true, 300));
    chords.setGame("200");  // the end of the first was never seen
    EXPECT_TRUE(chords.gameRunning());
    key(kPad, BTN_TL, false, 400);
    EXPECT_TRUE(actions.empty());
}

TEST_F(ChordsTest, UniversalHotkeysTurnedOffDropsAWaitingHotkey) {
    key(kPad, BTN_MODE, true, 0);
    EXPECT_TRUE(key(kPad, BTN_TR, true, 100));
    ChordConfig c = chords.config();
    c.hotkeysEnabled = false;
    chords.setConfig(c);
    key(kPad, BTN_TR, false, 200);
    EXPECT_TRUE(actions.empty());
    // Applications works with them off, and another setting's change in between does not lose it.
    EXPECT_TRUE(key(kPad, BTN_START, true, 300));
    c.swap = true;
    chords.setConfig(c);
    key(kPad, BTN_START, false, 400);
    EXPECT_EQ(actions, Strings{"summon 2 -1"});
}

TEST_F(ChordsTest, ThePadGoingDropsItsWaitingHotkeys) {
    key(2, BTN_START, true, 0);
    key(2, BTN_SELECT, true, 10);
    EXPECT_TRUE(key(2, BTN_TL, true, 100));
    chords.controllerGone(2);
    key(2, BTN_TL, false, 200);
    // One pad's keys leave the merged controller: only what they held is dropped.
    key(kPad, BTN_MODE, true, 1000);
    EXPECT_TRUE(key(kPad, BTN_TR, true, 1100));
    EXPECT_TRUE(key(kPad, BTN_TL, true, 1110));
    chords.keysGone(kPad, {BTN_TR});
    key(kPad, BTN_TL, false, 1200);
    EXPECT_EQ(actions, Strings{"hotkey load_state -1"});
}

TEST_F(ChordsTest, TheFourButtonsInOneReportAreTheGames) {
    key(kPad, BTN_START, true, 0);
    key(kPad, BTN_SELECT, true, 10);
    EXPECT_EQ(report(kPad, {{BTN_TL, true}, {BTN_TR, true}}, 100), Codes{});
    EXPECT_EQ(chords.takeGiven(kPad), (Codes{BTN_SELECT, BTN_START}));  // L1 and R1 were never kept
    report(kPad, {{BTN_TL, false}, {BTN_TR, false}}, 200);
    tick(20000);
    EXPECT_TRUE(actions.empty());
}

TEST_F(ChordsTest, AGivenBackPressIsSaidOnce) {
    key(kPad, BTN_START, true, 0);
    key(kPad, BTN_SELECT, true, 10);
    EXPECT_TRUE(key(kPad, BTN_TL, true, 100));
    EXPECT_FALSE(key(kPad, BTN_TR, true, 400));
    EXPECT_EQ(chords.takeGiven(2), Codes{});
    EXPECT_EQ(chords.takeGiven(kPad), (Codes{BTN_TL, BTN_SELECT, BTN_START}));
    EXPECT_EQ(chords.takeGiven(kPad), Codes{});
}

// Over an emulator whose menu padd opens (setOwnMenu): the last of the four stays from the game, and the
// others it has are let go in it then (with Start + Select as the combo it has none).
TEST_F(ChordsTest, TheFourButtonsOpenTheEmulatorsMenuAndLeaveNoneDown) {
    chords.setOwnMenu(true);
    key(kPad, BTN_START, true, 0);
    key(kPad, BTN_SELECT, true, 10);
    EXPECT_TRUE(key(kPad, BTN_TL, true, 100));
    EXPECT_TRUE(key(kPad, BTN_TR, true, 400));
    EXPECT_EQ(chords.takeLetGo(kPad), Codes{});
    tick(9000);  // no hold to quit
    EXPECT_EQ(chords.takeGiven(kPad), Codes{});
    EXPECT_TRUE(actions.empty());  // nothing before the release
    key(kPad, BTN_TR, false, 9100);
    EXPECT_EQ(actions, Strings{"hotkey menu -1"});
    EXPECT_EQ(chords.takeLetGo(kPad), Codes{});
    key(kPad, BTN_TL, false, 9200);
    EXPECT_TRUE(key(kPad, BTN_TR2, true, 9300));  // kept, and no hotkey, until both are up
    key(kPad, BTN_TR2, false, 9400);
    key(kPad, BTN_START, false, 9500);
    key(kPad, BTN_SELECT, false, 9600);
    tick(30000);
    EXPECT_EQ(actions, Strings{"hotkey menu -1"});
}

TEST_F(ChordsTest, TheMenusButtonsInOneReportOpenItOnce) {
    chords.setOwnMenu(true);
    key(kPad, BTN_START, true, 0);
    key(kPad, BTN_SELECT, true, 10);
    EXPECT_EQ(report(kPad, {{BTN_TL, true}, {BTN_TR, true}}, 100), (Codes{BTN_TL, BTN_TR}));
    report(kPad, {{BTN_TL, false}, {BTN_TR, false}, {BTN_SELECT, false}, {BTN_START, false}}, 200);
    EXPECT_EQ(actions, Strings{"hotkey menu -1"});
}

// In each of the 24 orders the game never has all four, has none left once the last is pressed, and the menu
// opens once. An emulator that opens it with Select by itself never had Select, so it gets the key too.
TEST_F(ChordsTest, TheMenuOpensInEveryOrder) {
    int64_t t = 0;
    for (int own : {-1, BTN_SELECT}) {
        chords.setOwnMenu(true, own);
        std::vector<uint16_t> order = {BTN_TL, BTN_TR, BTN_SELECT, BTN_START};
        std::sort(order.begin(), order.end());
        int orders = 0;
        do {
            SCOPED_TRACE(std::to_string(own) + ": " + std::to_string(order[0]) + " " + std::to_string(order[1]) + " " +
                         std::to_string(order[2]) + " " + std::to_string(order[3]));
            ++orders;
            actions.clear();
            Codes game;
            for (uint16_t code : order) {
                if (!key(kPad, code, true, t += 50)) game.insert(code);
                EXPECT_LT(game.size(), 4u);
                EXPECT_EQ(chords.takeGiven(kPad), Codes{});
                for (uint16_t c : chords.takeLetGo(kPad)) EXPECT_EQ(game.erase(c), 1u);
            }
            EXPECT_EQ(game, Codes{});
            EXPECT_TRUE(actions.empty());
            for (uint16_t code : order) key(kPad, code, false, t += 50);
            EXPECT_EQ(actions, Strings{"hotkey menu -1"});
        } while (std::next_permutation(order.begin(), order.end()));
        EXPECT_EQ(orders, 24);
    }
}

// Start or Select slips while L1 or R1 waits, and is pressed again last: the four are down then, so the menu
// opens, and the game never has them all.
TEST_F(ChordsTest, TheMenuOpensWhenStartOrSelectIsPressedAgain) {
    int64_t t = 0;
    for (uint16_t slips : {BTN_START, BTN_SELECT}) {
        for (uint16_t first : {BTN_TL, BTN_TR}) {
            SCOPED_TRACE(std::to_string(slips) + " " + std::to_string(first));
            const uint16_t second = first == BTN_TL ? BTN_TR : BTN_TL;
            const uint16_t stays = slips == BTN_START ? BTN_SELECT : BTN_START;
            chords.setOwnMenu(true);
            actions.clear();
            key(kPad, BTN_START, true, t += 1000);
            key(kPad, BTN_SELECT, true, t += 50);
            EXPECT_TRUE(key(kPad, first, true, t += 50));
            key(kPad, slips, false, t += 50);
            EXPECT_TRUE(key(kPad, second, true, t += 50));  // the combo is not over: kept as well
            EXPECT_EQ(chords.takeGiven(kPad), Codes{});
            EXPECT_TRUE(key(kPad, slips, true, t += 50));
            EXPECT_EQ(chords.takeLetGo(kPad), Codes{});
            key(kPad, first, false, t += 50);
            EXPECT_EQ(actions, Strings{"hotkey menu -1"});
            for (uint16_t code : Codes{second, BTN_START, BTN_SELECT}) key(kPad, code, false, t += 50);
            EXPECT_EQ(actions, Strings{"hotkey menu -1"});

            // With no menu the game has the four, and no hotkey runs until Start and Select are let go.
            chords.setOwnMenu(false);
            actions.clear();
            key(kPad, BTN_START, true, t += 1000);
            key(kPad, BTN_SELECT, true, t += 50);
            key(kPad, first, true, t += 50);
            key(kPad, slips, false, t += 50);
            key(kPad, second, true, t += 50);
            EXPECT_FALSE(key(kPad, slips, true, t += 50));
            EXPECT_EQ(chords.takeGiven(kPad), (Codes{first, second, stays}));
            EXPECT_FALSE(key(kPad, BTN_TR2, true, t += 50));
            tick(t += 5000);
            for (uint16_t code : Codes{BTN_TR2, first, second, BTN_START, BTN_SELECT}) key(kPad, code, false, t += 50);
            EXPECT_TRUE(actions.empty());
        }
    }
}

// After the menu opened, with Start held on: the press that completes the four again is kept too.
TEST_F(ChordsTest, TheGameNeverHasTheFourAfterTheMenuEither) {
    chords.setOwnMenu(true);
    int64_t t = 0;
    for (uint16_t code : {BTN_START, BTN_SELECT, BTN_TL, BTN_TR}) key(kPad, code, true, t += 50);
    for (uint16_t code : {BTN_TL, BTN_TR, BTN_SELECT}) key(kPad, code, false, t += 50);
    chords.takeLetGo(kPad);
    for (uint16_t code : {BTN_SELECT, BTN_TL}) EXPECT_TRUE(key(kPad, code, true, t += 50));
    EXPECT_TRUE(key(kPad, BTN_TR, true, t += 50));
    EXPECT_EQ(chords.takeLetGo(kPad), Codes{});
    for (uint16_t code : {BTN_TL, BTN_TR, BTN_SELECT, BTN_START}) key(kPad, code, false, t += 50);
    EXPECT_EQ(actions, Strings{"hotkey menu -1"});
}

// Over RetroArch, or a program with no menu, the game has all four in every order, and nothing runs.
TEST_F(ChordsTest, WithNoMenuTheGameHasAllFourInEveryOrder) {
    int64_t t = 0;
    std::vector<uint16_t> order = {BTN_TL, BTN_TR, BTN_SELECT, BTN_START};
    std::sort(order.begin(), order.end());
    do {
        Codes game;
        for (uint16_t code : order) {
            if (!key(kPad, code, true, t += 50)) game.insert(code);
            for (uint16_t c : chords.takeGiven(kPad)) game.insert(c);
            EXPECT_EQ(chords.takeLetGo(kPad), Codes{});
        }
        EXPECT_EQ(game.size(), 4u);
        for (uint16_t code : order) key(kPad, code, false, t += 50);
        EXPECT_TRUE(actions.empty());
    } while (std::next_permutation(order.begin(), order.end()));
}

// A button the game was not let go of here is not: another controller's.
TEST_F(ChordsTest, TheFourMustBeOneControllers) {
    chords.setOwnMenu(true);
    key(kPad, BTN_TL, true, 0);
    key(kPad, BTN_START, true, 10);
    key(3, BTN_TR, true, 20);
    EXPECT_TRUE(key(3, BTN_SELECT, true, 30));  // as half of the combo
    EXPECT_EQ(chords.takeLetGo(kPad), Codes{});
    EXPECT_EQ(chords.takeLetGo(3), Codes{});
    key(kPad, BTN_TL, false, 100);
    key(3, BTN_TR, false, 110);
    EXPECT_TRUE(actions.empty());
}

// What drops a hotkey that waits drops the menu too: a view opening, the game ending, the pad going.
TEST_F(ChordsTest, AMenuThatWaitsIsDroppedAsAHotkeyIs) {
    int64_t t = 0;
    for (int how = 0; how < 4; ++how) {
        SCOPED_TRACE(how);
        chords.setOwnMenu(true);
        chords.setGameRunning(true);
        key(kPad, BTN_START, true, t += 1000);
        key(kPad, BTN_SELECT, true, t += 10);
        EXPECT_TRUE(key(kPad, BTN_TL, true, t += 10));
        EXPECT_TRUE(key(kPad, BTN_TR, true, t += 10));
        EXPECT_EQ(chords.takeLetGo(kPad), Codes{});
        if (how == 0) chords.setMenuShown(true);
        else if (how == 1) chords.setGameRunning(false);
        else if (how == 2) chords.controllerGone(kPad);
        else chords.keysGone(kPad, {BTN_TL, BTN_TR});
        for (uint16_t code : {BTN_TL, BTN_TR, BTN_START, BTN_SELECT}) key(kPad, code, false, t += 10);
        if (how == 0) chords.setMenuShown(false);
        EXPECT_TRUE(actions.empty());
        EXPECT_EQ(chords.takeLetGo(kPad), Codes{});
    }
}

// The hotkey combo on L3 + R3, or off: Start + Select has no hotkeys and no hold to quit, and with L1 and R1
// it still opens the menu.
TEST_F(ChordsTest, TheMenuOpensWhateverTheComboIs) {
    chords.setOwnMenu(true);
    int64_t t = 0;
    for (const char* combo : {"BUTTON_THUMBL+BUTTON_THUMBR", "NONE"}) {
        SCOPED_TRACE(combo);
        ChordConfig c = chords.config();
        c.combo = android::hkcombo::resolve(combo, "", true);
        chords.setConfig(c);
        actions.clear();
        key(kPad, BTN_START, true, t += 1000);
        key(kPad, BTN_SELECT, true, t += 10);
        tick(t += 5000);
        EXPECT_FALSE(key(kPad, BTN_TR2, true, t += 10));  // the game's
        key(kPad, BTN_TR2, false, t += 10);
        EXPECT_FALSE(key(kPad, BTN_TL, true, t += 10));   // the game's too: it has no hotkey here
        EXPECT_TRUE(key(kPad, BTN_TR, true, t += 10));
        EXPECT_EQ(chords.takeLetGo(kPad), (Codes{BTN_TL, BTN_SELECT, BTN_START}));
        EXPECT_TRUE(actions.empty());
        key(kPad, BTN_TL, false, t += 10);
        EXPECT_EQ(actions, Strings{"hotkey menu -1"});
        for (uint16_t code : {BTN_TR, BTN_START, BTN_SELECT}) key(kPad, code, false, t += 10);
        // Over a game with no menu the four are the game's, as with the combo.
        chords.setOwnMenu(false);
        key(kPad, BTN_START, true, t += 10);
        key(kPad, BTN_SELECT, true, t += 10);
        EXPECT_FALSE(key(kPad, BTN_TL, true, t += 10));
        EXPECT_FALSE(key(kPad, BTN_TR, true, t += 10));
        for (uint16_t code : {BTN_TL, BTN_TR, BTN_START, BTN_SELECT}) key(kPad, code, false, t += 10);
        chords.setOwnMenu(true);
        EXPECT_EQ(actions, Strings{"hotkey menu -1"});
        EXPECT_EQ(chords.takeLetGo(kPad), Codes{});
    }
}

// Universal Hotkeys off, or the Quick Menu's Controller Bindings off: Thimsy sends nothing, and the four
// buttons are the game's.
TEST_F(ChordsTest, NoMenuWithHotkeysOrBindingsOff) {
    chords.setOwnMenu(true);
    const ChordConfig all = chords.config();
    for (bool hotkeysOff : {true, false}) {
        SCOPED_TRACE(hotkeysOff);
        ChordConfig c = all;
        if (hotkeysOff) c.hotkeysEnabled = false;
        else c.bindings = false;
        chords.setConfig(c);
        for (uint16_t code : {BTN_START, BTN_SELECT, BTN_TL, BTN_TR}) EXPECT_FALSE(key(kPad, code, true, 0));
        for (uint16_t code : {BTN_TL, BTN_TR, BTN_START, BTN_SELECT}) key(kPad, code, false, 100);
        EXPECT_TRUE(actions.empty());
    }
}

TEST_F(ChordsTest, NoTimeDecidesWhetherItIsTheCombo) {
    ChordConfig c = chords.config();
    ASSERT_TRUE(android::hkcombo::parse("BUTTON_THUMBL+BUTTON_THUMBR", &c.combo));
    chords.setConfig(c);
    int64_t t = 0;
    for (int64_t gap : {1, 199, 201, 5000}) {
        SCOPED_TRACE(gap);
        actions.clear();
        EXPECT_TRUE(key(kPad, BTN_THUMBL, true, t += 1000));
        EXPECT_TRUE(key(kPad, BTN_THUMBR, true, t += gap));
        EXPECT_TRUE(key(kPad, BTN_TR, true, t += 10));
        key(kPad, BTN_TR, false, t += 10);
        for (uint16_t code : {BTN_THUMBL, BTN_THUMBR}) key(kPad, code, false, t += 10);
        EXPECT_EQ(actions, Strings{"hotkey save_state -1"});
    }
}

TEST_F(ChordsTest, TheComboNeedsBindingsAndHotkeys) {
    ChordConfig c = chords.config();
    c.bindings = false;
    chords.setConfig(c);
    key(kPad, BTN_START, true, 0);
    key(kPad, BTN_SELECT, true, 10);
    EXPECT_FALSE(key(kPad, BTN_TR, true, 20));
    key(kPad, BTN_TR, false, 30);
    key(kPad, BTN_SELECT, false, 40);
    key(kPad, BTN_START, false, 50);
    c.bindings = true;
    c.hotkeysEnabled = false;
    chords.setConfig(c);
    key(kPad, BTN_START, true, 100);
    key(kPad, BTN_SELECT, true, 110);
    EXPECT_EQ(chords.nextDeadlineNs(), -1);  // no hold to quit either
    EXPECT_FALSE(key(kPad, BTN_TR, true, 120));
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
    // The router forgets the controller before its device reports the releases (core/Router.h).
    key(2, BTN_MODE, true, 0);
    chords.controllerGone(2);
    key(2, BTN_MODE, false, 500);  // the pad's drop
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

TEST_F(ChordsTest, APadGoingAwayWithTheComboHeldQuitsNothing) {
    key(2, BTN_START, true, 0);
    key(2, BTN_SELECT, true, 10);
    chords.controllerGone(2);
    EXPECT_FALSE(chords.comboArmed());
    EXPECT_EQ(chords.nextDeadlineNs(), -1);
    report(2, {{BTN_SELECT, false}, {BTN_START, false}}, 500);  // the mirror's drop
    tick(4000);
    EXPECT_FALSE(key(kPad, BTN_TR, true, 4100));  // the built-in pad's R1 is the game's
    EXPECT_TRUE(actions.empty());
}

TEST_F(ChordsTest, TheMergedPadGoingWithTheComboHeldQuitsNothing) {
    key(kPad, BTN_START, true, 0);
    key(kPad, BTN_SELECT, true, 10);
    chords.keysGone(kPad, {BTN_START, BTN_SELECT});
    EXPECT_FALSE(chords.comboArmed());
    EXPECT_EQ(chords.nextDeadlineNs(), -1);
    tick(4000);
    EXPECT_FALSE(key(kPad, BTN_TR, true, 4100));
    EXPECT_TRUE(actions.empty());
}

TEST_F(ChordsTest, APadGoingAwayWithTheQuitGameButtonHeldQuitsNothing) {
    ChordConfig c = chords.config();
    c.quitButton = Phys::North;
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 0);
    key(2, BTN_NORTH, true, 100);
    EXPECT_EQ(chords.nextDeadlineNs(), 1100 * kMs);
    chords.controllerGone(2);
    EXPECT_EQ(chords.nextDeadlineNs(), -1);
    tick(1100);
    EXPECT_TRUE(actions.empty());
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
    p["persist.gammaos.hotkeys.disc"] = "NONE";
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
    EXPECT_EQ(c.disc, Phys::kCount);  // Off
    EXPECT_EQ(c.combo.value(), "BUTTON_THUMBL+BUTTON_THUMBR");
    EXPECT_FALSE(c.bindings);
    EXPECT_TRUE(c.swap);
    // The legacy switch counts while the combo is unset, and stickClicks reaches resolve.
    p.erase("persist.gammaos.hotkeys.combo");
    EXPECT_FALSE(chordConfigFrom(prop, BTN_MODE, true).combo.enabled);
    p["persist.gammaos.hotkeys.startselect"] = "1";
    EXPECT_EQ(chordConfigFrom(prop, BTN_MODE, true).combo.value(), "BUTTON_START+BUTTON_SELECT");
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
                                            {"persist.gammaos.hotkeys.fastforward", "bogus"},
                                            // Nano keeps the Disc Swap Button off a hotkey's button.
                                            {"persist.gammaos.hotkeys.disc", "NONE"}};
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
    out.clear();  // the function button's own state (Kind::Function)
    EXPECT_TRUE(chords.keys(Chords::kBuiltIn, {{BTN_WEST, true}}, 10 * kMs, &out).count(BTN_WEST));
    chords.keys(Chords::kBuiltIn, {{BTN_WEST, false}}, 15 * kMs, &out);
    chords.keys(Chords::kBuiltIn, {{BTN_NORTH, true}}, 20 * kMs, &out);
    chords.keys(Chords::kBuiltIn, {{BTN_NORTH, false}}, 25 * kMs, &out);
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

// ---- PADD-CHORDS: the shader chord, the Toolbox switch, the function button's state, Back, and a
// game with no stage or no Nano menu (docs/linux/DECISIONS.md CU-PADD-CHORDS) ----

// C-9a: function + Select flips the global shader on Select's press, Select withheld; the release
// opens nothing. With the menu shown too, where every other key goes to the menu.
TEST_F(ChordsTest, FunctionPlusSelectIsTheShaderHiddenOrShown) {
    key(kPad, BTN_MODE, true, 0);
    EXPECT_TRUE(key(kPad, BTN_SELECT, true, 100));
    key(kPad, BTN_SELECT, false, 150);
    tick(5000);  // the chord ended the hold to quit
    key(kPad, BTN_MODE, false, 5100);
    chords.setMenuShown(true);
    key(kPad, BTN_MODE, true, 6000);
    EXPECT_FALSE(key(kPad, BTN_TR, true, 6100));   // the menu's
    key(kPad, BTN_TR, false, 6150);
    EXPECT_TRUE(key(kPad, BTN_SELECT, true, 6200));  // not the menu's: the shader
    key(kPad, BTN_SELECT, false, 6250);
    key(kPad, BTN_MODE, false, 6300);
    // From another pad's Select, and with Universal Hotkeys off.
    chords.setMenuShown(false);
    ChordConfig c = chords.config();
    c.hotkeysEnabled = false;
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 7000);
    EXPECT_TRUE(key(2, BTN_SELECT, true, 7100));
    key(2, BTN_SELECT, false, 7150);
    key(kPad, BTN_MODE, false, 7200);
    EXPECT_EQ(actions, (Strings{"shader -1", "shader -1", "shader 2"}));
}

TEST_F(ChordsTest, SelectAloneAndOnTheHomeIsNoShader) {
    key(kPad, BTN_SELECT, true, 0);
    key(kPad, BTN_SELECT, false, 100);
    EXPECT_EQ(actions, Strings{"tap 314"});
    chords.setGameRunning(false);  // the home: Nano's own chord
    EXPECT_FALSE(key(kPad, BTN_MODE, true, 200));
    EXPECT_FALSE(key(kPad, BTN_SELECT, true, 300));
    EXPECT_EQ(actions, Strings{"tap 314"});
}

TEST(ChordRules, TheShaderSwitchFlipsAsAndroidReadsIt) {
    EXPECT_EQ(shaderToggled(""), "1");  // unset is off (GetBoolProperty's default false)
    EXPECT_EQ(shaderToggled("0"), "1");
    EXPECT_EQ(shaderToggled("1"), "0");
    EXPECT_EQ(shaderToggled("true"), "0");
    EXPECT_EQ(shaderToggled("on"), "0");
    EXPECT_EQ(shaderToggled("off"), "1");
    EXPECT_EQ(shaderToggled("maybe"), "1");  // anything else: the default, off
}

TEST(ChordRules, WhereTheOverlayReaches) {
    EXPECT_FALSE(overlayReaches(""));
    EXPECT_FALSE(overlayReaches("none"));
    EXPECT_FALSE(overlayReaches("none static binary"));
    EXPECT_FALSE(overlayReaches("none:fbdev"));
    EXPECT_TRUE(overlayReaches("a"));
    EXPECT_TRUE(overlayReaches("c demoted: plane refused"));
    EXPECT_TRUE(overlayReaches("d,frozen"));
}

// S-9: Toolbox's switch off gives the function button to the game over a game. It arms nothing;
// function + Select still turns the shader; the hotkey combo still works.
TEST_F(ChordsTest, TheToolboxSwitchOffGivesTheButtonToTheGame) {
    ChordConfig c = chords.config();
    c.fnToSystem = false;
    chords.setConfig(c);
    EXPECT_FALSE(key(kPad, BTN_MODE, true, 0));     // the game's
    EXPECT_FALSE(key(kPad, BTN_MODE, false, 100));  // no tap
    key(kPad, BTN_MODE, true, 200);
    EXPECT_EQ(chords.nextDeadlineNs(), -1);  // no hold to quit, no emergency over a game
    EXPECT_FALSE(key(kPad, BTN_TR, true, 300));     // no hotkey: R1 is the game's
    key(kPad, BTN_TR, false, 350);
    key(kPad, BTN_START, true, 400);  // no Applications: Start, half of the combo, is a tap
    key(kPad, BTN_START, false, 450);
    EXPECT_FALSE(key(kPad, BTN_SOUTH, true, 500));  // no button map
    key(kPad, BTN_SOUTH, false, 550);
    EXPECT_TRUE(key(kPad, BTN_SELECT, true, 600));  // the shader still
    key(kPad, BTN_SELECT, false, 650);
    tick(5000);
    key(kPad, BTN_MODE, false, 5000);
    key(kPad, BTN_START, true, 6000);  // the combo still
    key(kPad, BTN_SELECT, true, 6010);
    EXPECT_TRUE(key(kPad, BTN_TR, true, 6100));
    key(kPad, BTN_TR, false, 6150);
    key(kPad, BTN_SELECT, false, 6200);
    key(kPad, BTN_START, false, 6200);
    EXPECT_EQ(actions, (Strings{"tap 315", "shader -1", "hotkey save_state -1"}));
}

TEST_F(ChordsTest, TheToolboxSwitchOffWithTheMenuShown) {
    ChordConfig c = chords.config();
    c.fnToSystem = false;
    chords.setConfig(c);
    chords.setMenuShown(true);
    EXPECT_TRUE(key(kPad, BTN_MODE, true, 0));  // never the menu's
    key(kPad, BTN_MODE, false, 200);            // a tap closes nothing, as Nano's own menu
    key(kPad, BTN_MODE, true, 1000);
    tick(11000);                                // the 10 s hold still gives the pad back
    key(kPad, BTN_MODE, false, 11100);
    EXPECT_EQ(actions, Strings{"emergency -1"});
}

// C-7a: no Nano menu over the game (sys.thimsy.overlay.path unset or none): the tap asks for the
// game's own menu, and Applications and the button map have nothing to open. Shown, the menu is there.
TEST_F(ChordsTest, NoNanoMenuOverTheGame) {
    ChordConfig c = chords.config();
    c.overlay = false;
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 0);
    key(kPad, BTN_MODE, false, 100);
    key(kPad, BTN_MODE, true, 200);
    EXPECT_TRUE(key(kPad, BTN_START, true, 300));  // still withheld: no half chord
    key(kPad, BTN_START, false, 350);
    EXPECT_TRUE(key(kPad, BTN_SOUTH, true, 400));
    key(kPad, BTN_SOUTH, false, 450);
    EXPECT_TRUE(key(kPad, BTN_TR, true, 500));     // the hotkeys as ever
    key(kPad, BTN_TR, false, 550);
    key(kPad, BTN_MODE, false, 600);
    key(kPad, BTN_MODE, true, 700);
    tick(3700);                                    // and the hold to quit
    key(kPad, BTN_MODE, false, 3800);
    chords.setMenuShown(true);
    key(kPad, BTN_MODE, true, 4000);
    key(kPad, BTN_MODE, false, 4100);
    EXPECT_EQ(actions, (Strings{"menu -1", "hotkey save_state -1", "quit -1", "summon 1 -1"}));
}

// C-7a: a game the session started with no stage (sys.thimsy.game.pid) is a game to the layer.
TEST_F(ChordsTest, AGameWithoutAStage) {
    chords.setGameRunning(false);
    EXPECT_FALSE(chords.gameRunning());
    ChordConfig c = chords.config();
    c.gameWithoutStage = true;
    chords.setConfig(c);
    EXPECT_TRUE(chords.gameRunning());
    EXPECT_TRUE(key(kPad, BTN_MODE, true, 0));
    key(kPad, BTN_MODE, false, 100);
    // The stage coming changes nothing (still a game); the game pid going with no stage ends it.
    chords.setGameRunning(true);
    key(kPad, BTN_MODE, true, 200);
    chords.setGameRunning(false);  // the chord stays: a game still runs
    key(kPad, BTN_MODE, false, 300);
    c.gameWithoutStage = false;
    chords.setConfig(c);
    EXPECT_FALSE(chords.gameRunning());
    EXPECT_FALSE(key(kPad, BTN_MODE, true, 400));
    EXPECT_EQ(actions, (Strings{"summon 1 -1", "summon 1 -1"}));
}

// C-9b: the function button's state, down while it is held and padd acts, sent on each change.
TEST_F(ChordsTest, TheFunctionButtonsStateGoesOut) {
    key(kPad, BTN_MODE, true, 0);
    key(kPad, BTN_TR, true, 100);
    key(kPad, BTN_TR, false, 150);
    key(2, BTN_MODE, true, 200);  // a second function button: still down
    key(kPad, BTN_MODE, false, 300);
    EXPECT_TRUE(chords.functionShown());
    key(2, BTN_MODE, false, 400);
    EXPECT_FALSE(chords.functionShown());
    EXPECT_EQ(fnStates, (Strings{"fn 1", "fn 0"}));
    // On the home nothing goes out (Nano's own chord); the game starting with the button held does,
    // at the next tick (the router's runActions).
    fnStates.clear();
    chords.setGameRunning(false);
    key(kPad, BTN_MODE, true, 1000);
    EXPECT_TRUE(fnStates.empty());
    chords.setGameRunning(true);
    tick(1100);
    EXPECT_EQ(fnStates, Strings{"fn 1"});
    // A pad going with it held: up.
    key(kPad, BTN_MODE, false, 1200);
    key(3, BTN_MODE, true, 1300);
    chords.controllerGone(3);
    tick(1400);
    EXPECT_EQ(fnStates, (Strings{"fn 1", "fn 0", "fn 1", "fn 0"}));
    // With the Toolbox switch off the button is the game's, and still held for brightness.
    fnStates.clear();
    ChordConfig c = chords.config();
    c.fnToSystem = false;
    chords.setConfig(c);
    EXPECT_FALSE(key(kPad, BTN_MODE, true, 2000));
    key(kPad, BTN_MODE, false, 2100);
    EXPECT_EQ(fnStates, (Strings{"fn 1", "fn 0"}));
}

// C-9b: the session used Volume as brightness (sys.thimsy.padd.fn_used changed): a chord, so the
// release opens nothing and the hold to quit ends.
TEST_F(ChordsTest, VolumeAsBrightnessIsAChord) {
    key(kPad, BTN_MODE, true, 0);
    ChordConfig c = chords.config();
    c.fnUsed = "1";
    chords.setConfig(c);
    EXPECT_EQ(chords.nextDeadlineNs(), -1);
    tick(5000);
    key(kPad, BTN_MODE, false, 5100);
    // The same value again is no new use: the next tap opens the Quick Menu.
    key(kPad, BTN_MODE, true, 6000);
    chords.setConfig(c);
    key(kPad, BTN_MODE, false, 6100);
    EXPECT_EQ(actions, Strings{"summon 1 -1"});
}

// The clean hold for thimsy-rescue (PLAN D5, CU-W40-D13-4): published at the press with its start,
// ended by the release. The tap still summons, and the hold to quit still quits at 3 s (the
// published hold ends there too, so thimsy-rescue never times past it).
TEST_F(ChordsTest, ACleanHoldGoesOutWithItsStart) {
    key(kPad, BTN_MODE, true, 1000);
    EXPECT_TRUE(chords.functionHoldShown());
    tick(2500);
    key(kPad, BTN_MODE, false, 2600);
    EXPECT_FALSE(chords.functionHoldShown());
    EXPECT_EQ(holdStates, (Strings{"hold 1000", "hold 0"}));
    EXPECT_EQ(actions, Strings{"summon 1 -1"});

    holdStates.clear();
    key(kPad, BTN_MODE, true, 5000);
    tick(7999);
    EXPECT_TRUE(actions.size() == 1);
    tick(8000);  // the hold to quit, as before
    EXPECT_EQ(actions, (Strings{"summon 1 -1", "quit -1"}));
    EXPECT_EQ(holdStates, (Strings{"hold 5000", "hold 0"}));
    key(kPad, BTN_MODE, false, 8100);
    EXPECT_EQ(holdStates, (Strings{"hold 5000", "hold 0"}));  // no second end
}

// A chord ends the clean hold: a hotkey key, the shader's Select, a second function button, and
// the session's fn_used (Volume as brightness) alike. So does another key already held at the
// press: that hold is never published, though its release still summons.
TEST_F(ChordsTest, AChordEndsTheCleanHold) {
    // Each is checked with the button still down: its release would end the hold too.
    key(kPad, BTN_MODE, true, 0);
    key(kPad, BTN_TR, true, 100);
    EXPECT_EQ(holdStates, (Strings{"hold 0", "hold 0"}));
    key(kPad, BTN_TR, false, 150);
    key(kPad, BTN_MODE, false, 200);

    holdStates.clear();
    key(kPad, BTN_MODE, true, 300);
    key(kPad, BTN_SELECT, true, 400);  // the shader
    EXPECT_EQ(holdStates, (Strings{"hold 300", "hold 0"}));
    key(kPad, BTN_SELECT, false, 450);
    key(kPad, BTN_MODE, false, 500);

    holdStates.clear();
    key(kPad, BTN_MODE, true, 1000);
    key(2, BTN_MODE, true, 1100);  // a second function button
    EXPECT_EQ(holdStates, (Strings{"hold 1000", "hold 0"}));
    key(2, BTN_MODE, false, 1200);
    key(kPad, BTN_MODE, false, 1300);

    holdStates.clear();
    key(kPad, BTN_MODE, true, 2000);
    ChordConfig c = chords.config();
    c.fnUsed = "1";
    chords.setConfig(c);
    tick(2100);  // the router's next pass publishes the end
    EXPECT_EQ(holdStates, (Strings{"hold 2000", "hold 0"}));
    key(kPad, BTN_MODE, false, 2200);

    holdStates.clear();
    actions.clear();
    key(kPad, BTN_TR, true, 3000);  // held before the function button
    key(kPad, BTN_MODE, true, 3100);
    key(kPad, BTN_TR, false, 3200);
    tick(5900);
    key(kPad, BTN_MODE, false, 6000);  // let go within 3 s: the Quick Menu
    EXPECT_TRUE(holdStates.empty());
    EXPECT_EQ(actions, Strings{"summon 1 -1"});
}

// No clean hold where thimsy-rescue cannot act on it: the menu shown (or opening under the hold),
// no Nano menu over the game, the button given to games, and on the home.
TEST_F(ChordsTest, NoCleanHoldWhereTheRescueCannotUseIt) {
    chords.setMenuShown(true);
    key(kPad, BTN_MODE, true, 0);
    key(kPad, BTN_MODE, false, 100);
    chords.setMenuShown(false);
    EXPECT_TRUE(holdStates.empty());

    // The menu opens under a clean hold (a summon from elsewhere): the hold ends.
    key(kPad, BTN_MODE, true, 1000);
    chords.setMenuShown(true);
    tick(1100);
    EXPECT_EQ(holdStates, (Strings{"hold 1000", "hold 0"}));
    key(kPad, BTN_MODE, false, 1200);
    chords.setMenuShown(false);

    holdStates.clear();
    ChordConfig c = chords.config();
    c.overlay = false;  // no Nano menu over this game: the tap asks the game's own menu
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 2000);
    key(kPad, BTN_MODE, false, 2100);
    EXPECT_TRUE(holdStates.empty());
    c.overlay = true;
    c.fnToSystem = false;  // the button is the game's
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 3000);
    key(kPad, BTN_MODE, false, 3100);
    EXPECT_TRUE(holdStates.empty());

    c.fnToSystem = true;
    chords.setConfig(c);
    chords.setGameRunning(false);  // the home: Nano's own chords
    key(kPad, BTN_MODE, true, 4000);
    chords.setGameRunning(true);
    tick(4100);
    key(kPad, BTN_MODE, false, 4200);
    EXPECT_TRUE(holdStates.empty());
}

// A Nano menu over the game arriving under a hold already running (the overlay's path published
// late in a launch) publishes the hold from then, not from the press: thimsy-rescue gets its whole
// 2 s, never a hold already old enough to take over. Losing and regaining it restarts the same way.
TEST_F(ChordsTest, ALateMenuOverTheGameStartsThePublishedHoldThen) {
    ChordConfig c = chords.config();
    c.overlay = false;
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 1000);
    tick(2500);
    EXPECT_TRUE(holdStates.empty());
    c.overlay = true;
    chords.setConfig(c);
    tick(2600);  // the router's next pass publishes it, timed from here
    EXPECT_EQ(holdStates, Strings{"hold 2600"});
    c.overlay = false;
    chords.setConfig(c);
    tick(2700);
    c.overlay = true;
    chords.setConfig(c);
    tick(2800);
    EXPECT_EQ(holdStates, (Strings{"hold 2600", "hold 0", "hold 2800"}));
    key(kPad, BTN_MODE, false, 2900);
}

// The emergency ends the clean hold too (Universal Hotkeys off: only the 10 s hold gives the pad back).
TEST_F(ChordsTest, TheEmergencyEndsTheCleanHold) {
    ChordConfig c = chords.config();
    c.hotkeysEnabled = false;
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 0);
    tick(10000);
    EXPECT_EQ(actions, Strings{"emergency -1"});
    EXPECT_EQ(holdStates, (Strings{"hold 0", "hold 0"}));
    key(kPad, BTN_MODE, false, 10100);
}

// A device with a function button and no Back button (the ARC-D): held 2 s on its own it goes Home
// (devkeys::functionHoldMs, the owner's wish after its second run; 3 s with a Back button).
class HoldHomeTest : public ChordsTest {
 protected:
    void SetUp() override {
        ChordsTest::SetUp();
        const auto none = [](const std::string&) { return std::string(); };
        const ChordConfig lone = chordConfigFrom(none, BTN_MODE, true);
        ChordConfig c = chords.config();
        c.holdHome = lone.holdHome;
        c.functionHoldMs = lone.functionHoldMs;
        chords.setConfig(c);
    }
};

TEST_F(HoldHomeTest, HeldTwoSecondsOverAGameItGoesHomeNotQuit) {
    EXPECT_TRUE(key(kPad, BTN_MODE, true, 0));
    EXPECT_EQ(chords.nextDeadlineNs(), 2000 * kMs);
    tick(1999);
    EXPECT_EQ(actions, Strings{});
    tick(2000);
    EXPECT_EQ(actions, Strings{"go-home"});   // no quit sent yet: the router's go-home quits the game
    key(kPad, BTN_MODE, false, 2200);         // and its release opens no Quick Menu
    EXPECT_EQ(actions, Strings{"go-home"});
}

TEST_F(HoldHomeTest, ATapIsStillTheQuickMenu) {
    key(kPad, BTN_MODE, true, 0);
    key(kPad, BTN_MODE, false, 200);
    key(kPad, BTN_MODE, true, 1000);
    key(kPad, BTN_MODE, false, 2900);   // 1.9 s: short of the hold
    EXPECT_EQ(actions, (Strings{"summon 1 -1", "summon 1 -1"}));
}

TEST_F(HoldHomeTest, WhateverTheHotkeySettingsSay) {
    for (const bool hotkeys : {false, true}) {
        for (const bool quitHold : {false, true}) {
            actions.clear();
            ChordConfig c = chords.config();
            c.hotkeysEnabled = hotkeys;
            c.quitHold = quitHold;
            chords.setConfig(c);
            key(kPad, BTN_MODE, true, 0);
            tick(2000);
            key(kPad, BTN_MODE, false, 2100);
            EXPECT_EQ(actions, Strings{"go-home"}) << hotkeys << quitHold;
        }
    }
}

// The settings are read again on every change of a watched key: with Universal Hotkeys off, or turned off
// under the hold, the way Home stays.
TEST_F(HoldHomeTest, ASettingsChangeUnderTheHoldLeavesIt) {
    key(kPad, BTN_MODE, true, 0);
    ChordConfig c = chords.config();
    c.hotkeysEnabled = false;
    chords.setConfig(c);
    c.quitHold = false;
    chords.setConfig(c);
    EXPECT_EQ(chords.nextDeadlineNs(), 2000 * kMs);
    tick(2000);
    EXPECT_EQ(actions, Strings{"go-home"});
}

TEST_F(HoldHomeTest, WithTheMenuShownTooAndWithNoGameBehindIt) {
    chords.setMenuShown(true);
    key(kPad, BTN_MODE, true, 0);
    tick(2000);
    key(kPad, BTN_MODE, false, 2100);
    EXPECT_EQ(actions, Strings{"go-home"});
    actions.clear();
    chords.setGameRunning(false);   // an overlay that crashed left the pad with the menu
    key(kPad, BTN_MODE, true, 5000);
    tick(7000);
    key(kPad, BTN_MODE, false, 7100);
    EXPECT_EQ(actions, Strings{"go-home"});
    actions.clear();
    chords.setMenuShown(false);     // the home: Nano's own button there
    EXPECT_FALSE(key(kPad, BTN_MODE, true, 9000));
    tick(20000);
    EXPECT_EQ(actions, Strings{});
}

TEST_F(HoldHomeTest, AChordNeverGoesHome) {
    const struct {
        uint16_t key;
        const char* want;
    } cases[] = {{BTN_START, "summon 2 -1"}, {BTN_SELECT, "shader -1"}, {BTN_TR, "hotkey save_state -1"},
                 {BTN_SOUTH, "summon 3 -1"}, {BTN_NORTH, ""}};
    for (const bool shown : {false, true}) {
        chords.setMenuShown(shown);
        for (const auto& c : cases) {
            actions.clear();
            key(kPad, BTN_MODE, true, 0);
            key(kPad, c.key, true, 1900);
            tick(3500);
            key(kPad, c.key, false, 3600);
            tick(9000);
            key(kPad, BTN_MODE, false, 9100);
            Strings want;
            if (*c.want && !(shown && c.key == BTN_TR)) want.push_back(c.want);
            EXPECT_EQ(actions, want) << c.key << (shown ? " shown" : "");
        }
    }
    // Held with another button already down (a grip on the shoulder): not a hold on its own.
    chords.setMenuShown(false);
    actions.clear();
    key(kPad, BTN_NORTH, true, 10000);
    key(kPad, BTN_MODE, true, 10100);
    tick(14000);
    key(kPad, BTN_MODE, false, 14100);
    key(kPad, BTN_NORTH, false, 14200);
    EXPECT_EQ(actions, Strings{});
}

TEST_F(HoldHomeTest, VolumeAsBrightnessIsAChordToo) {
    key(kPad, BTN_MODE, true, 0);
    ChordConfig c = chords.config();
    c.fnUsed = "7";
    chords.setConfig(c);
    tick(3500);
    key(kPad, BTN_MODE, false, 3600);
    EXPECT_EQ(actions, Strings{});
}

// A menu opening under the hold (thimsy-rescue's CPU menu after a tap nothing answered, say): the hold
// was the way there.
TEST_F(HoldHomeTest, AMenuOpeningUnderTheHoldCancelsIt) {
    key(kPad, BTN_MODE, true, 0);
    tick(1900);
    chords.setMenuShown(true);
    tick(3500);
    key(kPad, BTN_MODE, false, 3600);
    EXPECT_EQ(actions, Strings{});
}

TEST_F(HoldHomeTest, TheEmergencyIsStillTheWayOut) {
    key(kPad, BTN_MODE, true, 0);
    tick(2000);
    chords.setMenuShown(true);   // the router's raise, which nothing answers
    EXPECT_EQ(chords.nextDeadlineNs(), 10000 * kMs);
    tick(10000);
    EXPECT_EQ(actions, (Strings{"go-home", "emergency -1"}));
}

TEST_F(HoldHomeTest, AGameEndingOrThePadGoingEndsTheHold) {
    key(kPad, BTN_MODE, true, 0);
    chords.setGameRunning(false);
    chords.setGameRunning(true);
    tick(3500);
    key(kPad, BTN_MODE, false, 3600);
    EXPECT_EQ(actions, Strings{});
    key(kPad, BTN_MODE, true, 5000);
    chords.controllerGone(kPad);
    tick(9000);
    EXPECT_EQ(actions, Strings{});
}

// Toolbox's switch cannot give the only way to the menus and Home to the game.
TEST(ChordConfig, ALoneFunctionButtonStaysTheSystems) {
    const auto off = [](const std::string& k) {
        return k == "persist.gammaos.nano.mode_quick_settings" ? std::string("0") : std::string();
    };
    EXPECT_TRUE(chordConfigFrom(off, BTN_MODE, true).holdHome);
    EXPECT_TRUE(chordConfigFrom(off, BTN_MODE, true).fnToSystem);
    EXPECT_FALSE(chordConfigFrom(off, BTN_MODE, true, KEY_BACK).fnToSystem);
    EXPECT_EQ(chordConfigFrom(off, BTN_MODE, true, KEY_BACK).functionHoldMs, 3000);   // Back's own stays 3 s too
    EXPECT_FALSE(chordConfigFrom(off, -1, true).holdHome);   // no function button at all
}

// Back (P-31, HOTKEYS.md "Back acts when it is let go") on a device that declares it: KEY_BACK on
// the built-in pad, next to its function button.
class BackTest : public ChordsTest {
 protected:
    void SetUp() override {
        ChordsTest::SetUp();
        ChordConfig c = chords.config();
        c.back = KEY_BACK;
        chords.setConfig(c);
    }
};

TEST_F(BackTest, ATapIsSentOnRelease) {
    EXPECT_TRUE(key(kPad, KEY_BACK, true, 0));  // kept until it is let go
    EXPECT_TRUE(actions.empty());
    key(kPad, KEY_BACK, false, 300);
    EXPECT_EQ(actions, Strings{"back " + std::to_string(KEY_BACK)});
    EXPECT_TRUE(fnStates.empty());  // Back is no function button here
}

TEST_F(BackTest, TheLongPressExitsAndItsReleaseSendsNothing) {
    key(kPad, KEY_BACK, true, 1000);
    EXPECT_EQ(chords.nextDeadlineNs(), (1000 + kLongBackMs) * kMs);
    tick(1000 + kLongBackMs - 1);
    EXPECT_TRUE(actions.empty());
    tick(1000 + kLongBackMs);
    key(kPad, KEY_BACK, false, 2000);
    EXPECT_EQ(actions, Strings{"quit -1"});
}

TEST_F(BackTest, AnotherKeyWhileHeldSendsNothing) {
    key(kPad, KEY_BACK, true, 0);
    EXPECT_FALSE(key(kPad, BTN_SOUTH, true, 100));  // the game's
    key(kPad, BTN_SOUTH, false, 150);
    EXPECT_EQ(chords.nextDeadlineNs(), -1);  // no long press either
    key(kPad, KEY_BACK, false, 200);
    EXPECT_TRUE(actions.empty());
}

TEST_F(BackTest, AnotherKeyInTheSameReportSendsNothing) {
    EXPECT_EQ(report(kPad, {{KEY_BACK, true}, {BTN_SOUTH, true}}, 0), Codes{KEY_BACK});
    EXPECT_EQ(chords.nextDeadlineNs(), -1);  // no long press, no 3 s hold
    report(kPad, {{KEY_BACK, false}, {BTN_SOUTH, false}}, 200);
    EXPECT_TRUE(actions.empty());
}

// The merged pad held Back and went: no Back, and the game stays open.
TEST_F(BackTest, TheMergedPadGoingWithBackHeldSendsNothing) {
    key(kPad, KEY_BACK, true, 0);
    chords.keysGone(kPad, {KEY_BACK});
    EXPECT_EQ(chords.nextDeadlineNs(), -1);
    tick(5000);
    EXPECT_TRUE(actions.empty());
    key(kPad, KEY_BACK, true, 6000);  // the built-in one is a first press
    key(kPad, KEY_BACK, false, 6100);
    EXPECT_EQ(actions, Strings{"back " + std::to_string(KEY_BACK)});
}

TEST_F(BackTest, WithTheFunctionButtonItIsAChord) {
    key(kPad, BTN_MODE, true, 0);
    EXPECT_TRUE(key(kPad, KEY_BACK, true, 100));
    key(kPad, KEY_BACK, false, 200);  // hotkeys on: nothing
    key(kPad, BTN_MODE, false, 300);  // a chord: no Quick Menu
    EXPECT_TRUE(actions.empty());
    ChordConfig c = chords.config();
    c.hotkeysEnabled = false;
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 1000);
    key(kPad, KEY_BACK, true, 1100);
    key(kPad, KEY_BACK, false, 1200);  // hotkeys off: the game gets Back
    key(kPad, BTN_MODE, false, 1300);  // and the button opens nothing
    EXPECT_EQ(actions, Strings{"back " + std::to_string(KEY_BACK)});
}

TEST_F(BackTest, BackEndsTheCombosHoldToQuit) {
    key(kPad, BTN_START, true, 0);
    key(kPad, BTN_SELECT, true, 10);  // the combo armed: its hold to quit runs
    EXPECT_EQ(chords.nextDeadlineNs(), 3010 * kMs);
    key(kPad, KEY_BACK, true, 100);   // ends it, as any key does
    EXPECT_EQ(chords.nextDeadlineNs(), (100 + kLongBackMs) * kMs);  // Back's own long press only
    tick(3000);
    EXPECT_EQ(actions, Strings{"quit -1"});  // the long Back's exit, once
}

TEST_F(BackTest, WithTheMenuShownItIsTheMenusAndTheRecoveryKey) {
    chords.setMenuShown(true);
    EXPECT_FALSE(key(kPad, KEY_BACK, true, 0));  // Nano acts on its release
    key(kPad, KEY_BACK, false, 300);
    EXPECT_FALSE(key(kPad, KEY_BACK, true, 1000));
    tick(3999);
    EXPECT_TRUE(actions.empty());
    tick(4000);  // held 3 s: Nano's menu in front, with nothing open on it
    EXPECT_EQ(actions, Strings{"go-home"});
    tick(10999);
    EXPECT_EQ(actions.size(), 1u);
    tick(11000);
    key(kPad, KEY_BACK, false, 11500);
    EXPECT_EQ(actions, (Strings{"go-home", "emergency -1"}));
}

// Back held 3 s always ends in Nano's menu (nano/NanoBackHold.h, ThimsyBackHold on Android).
TEST_F(BackTest, HeldThreeSecondsOverAGameItGoesHomeAfterTheLongPress) {
    key(kPad, KEY_BACK, true, 0);
    tick(500);
    EXPECT_EQ(actions, Strings{"quit -1"});  // the long press first
    EXPECT_EQ(chords.nextDeadlineNs(), 3000 * kMs);
    tick(2999);
    EXPECT_EQ(actions.size(), 1u);
    tick(3000);
    EXPECT_EQ(actions, (Strings{"quit -1", "go-home quit-sent"}));  // no second quit in the same hold
    key(kPad, KEY_BACK, false, 3500);
    EXPECT_EQ(actions.size(), 2u);  // its release sends nothing
    EXPECT_EQ(chords.nextDeadlineNs(), -1);
}

// One late tick for both of Back's times (a busy device): still one quit, and go-home knows of it.
TEST_F(BackTest, ALateTickQuitsOnceAndGoesHome) {
    key(kPad, KEY_BACK, true, 0);
    tick(3500);
    EXPECT_EQ(actions, (Strings{"quit -1", "go-home quit-sent"}));
}

TEST_F(BackTest, LetGoBeforeThreeSecondsItDoesNotGoHome) {
    key(kPad, KEY_BACK, true, 0);
    tick(500);
    key(kPad, KEY_BACK, false, 2999);
    tick(5000);
    EXPECT_EQ(actions, Strings{"quit -1"});
}

TEST_F(BackTest, AnotherKeyWhileHeldCancelsTheThreeSecondHold) {
    key(kPad, KEY_BACK, true, 0);
    key(kPad, BTN_SOUTH, true, 100);
    key(kPad, BTN_SOUTH, false, 200);
    tick(5000);
    EXPECT_TRUE(actions.empty());  // no long press, no go-home
    key(kPad, KEY_BACK, false, 5100);
    EXPECT_TRUE(actions.empty());
}

TEST_F(BackTest, WithTheFunctionButtonHeldItIsAChordNotAHold) {
    key(kPad, BTN_MODE, true, 0);
    key(kPad, KEY_BACK, true, 100);
    tick(4000);
    key(kPad, KEY_BACK, false, 4100);
    EXPECT_EQ(std::count(actions.begin(), actions.end(), std::string("go-home")), 0);
}

TEST_F(BackTest, AMenuOpeningWhileHeldKeepsTheThreeSecondHold) {
    key(kPad, KEY_BACK, true, 0);
    chords.setMenuShown(true);
    tick(3000);
    EXPECT_EQ(actions, Strings{"go-home"});
}

TEST_F(BackTest, AGameEndingWhileHeldEndsTheThreeSecondHold) {
    key(kPad, KEY_BACK, true, 0);
    tick(500);
    chords.setGameRunning(false);  // the long press's quit closed it: the session shows Nano's home
    tick(3000);
    EXPECT_EQ(actions, Strings{"quit -1"});
}

TEST_F(BackTest, OnTheHomeThereIsNoThreeSecondHold) {
    chords.setGameRunning(false);
    key(kPad, KEY_BACK, true, 0);
    tick(5000);
    EXPECT_TRUE(actions.empty());
    EXPECT_EQ(chords.nextDeadlineNs(), -1);
}

TEST_F(BackTest, OnTheHomeAndAcrossAGameEndingItIsNano) {
    chords.setGameRunning(false);
    EXPECT_FALSE(key(kPad, KEY_BACK, true, 0));
    key(kPad, KEY_BACK, false, 100);
    chords.setGameRunning(true);
    key(kPad, KEY_BACK, true, 200);
    chords.setGameRunning(false);  // the game ended with Back held: its release sends nothing
    key(kPad, KEY_BACK, false, 300);
    tick(2000);
    EXPECT_TRUE(actions.empty());
}

TEST_F(BackTest, AMenuOpeningWhileHeldSendsNothing) {
    key(kPad, KEY_BACK, true, 0);
    chords.setMenuShown(true);
    tick(1000);
    key(kPad, KEY_BACK, false, 1100);
    EXPECT_TRUE(actions.empty());
}

// HOTKEYS.md "Devices without a function or Back button": Back doubles as the function button.
class SharedBackTest : public ChordsTest {
 protected:
    void SetUp() override {
        ChordsTest::SetUp();
        ChordConfig c = chords.config();
        c.hotkey = -1;
        c.back = KEY_BACK;
        c.backFallback = true;
        chords.setConfig(c);
    }
};

TEST_F(SharedBackTest, ATapIsBackAHoldTheQuickMenuALongerHoldQuits) {
    EXPECT_TRUE(key(kPad, KEY_BACK, true, 0));
    key(kPad, KEY_BACK, false, 999);   // under 1 s: Back
    key(kPad, KEY_BACK, true, 2000);
    key(kPad, KEY_BACK, false, 3000);  // 1 to 3 s: the Quick Menu
    key(kPad, KEY_BACK, true, 4000);
    tick(7000);                        // 3 s on its own: the hold to quit
    key(kPad, KEY_BACK, false, 7100);
    EXPECT_EQ(actions, (Strings{"back " + std::to_string(KEY_BACK), "summon 1 -1", "quit -1"}));
    EXPECT_EQ(fnStates, (Strings{"fn 1", "fn 0", "fn 1", "fn 0", "fn 1", "fn 0"}));
    // Back as the function button publishes its clean hold the same way (CU-W40-D13-4).
    EXPECT_EQ(holdStates, (Strings{"hold 0", "hold 0", "hold 2000", "hold 0", "hold 4000", "hold 0"}));
}

// Back held 3 s where it doubles as the function button: the guarantee waits 1.5 s more, after the
// button's own hold to quit (backhold::guaranteeDelayMs).
TEST_F(SharedBackTest, HeldItGoesHomeAfterTheFunctionButtonsHoldToQuit) {
    key(kPad, KEY_BACK, true, 0);
    tick(3000);
    EXPECT_EQ(actions, Strings{"quit -1"});
    EXPECT_EQ(chords.nextDeadlineNs(), 4500 * kMs);
    tick(4499);
    EXPECT_EQ(actions.size(), 1u);
    tick(4500);
    EXPECT_EQ(actions, (Strings{"quit -1", "go-home quit-sent"}));
    key(kPad, KEY_BACK, false, 5000);
    EXPECT_EQ(actions.size(), 2u);
}

TEST_F(SharedBackTest, AKeyAlreadyHeldLeavesTheQuitAndGoHome) {
    key(kPad, BTN_TR2, true, 0);
    key(kPad, KEY_BACK, true, 100);
    tick(3100);
    EXPECT_EQ(chords.nextDeadlineNs(), 4600 * kMs);
    tick(4600);
    EXPECT_EQ(actions, (Strings{"quit -1", "go-home quit-sent"}));
}

TEST_F(SharedBackTest, ALateTickQuitsOnceAndGoesHome) {
    key(kPad, KEY_BACK, true, 0);
    tick(5000);
    EXPECT_EQ(actions, (Strings{"quit -1", "go-home quit-sent"}));
}

// Volume as brightness while Back is held is another key: however long Back stays down, the game is
// neither quit nor left, and its release sends nothing. With Toolbox's switch off too.
TEST_F(SharedBackTest, VolumeAsBrightnessEndsTheHoldAndGoHome) {
    key(kPad, KEY_BACK, true, 0);
    ChordConfig c = chords.config();
    c.fnUsed = "1";
    chords.setConfig(c);
    EXPECT_EQ(chords.nextDeadlineNs(), -1);
    tick(5000);
    key(kPad, KEY_BACK, false, 5100);
    EXPECT_TRUE(actions.empty());

    c.fnToSystem = false;
    chords.setConfig(c);
    key(kPad, KEY_BACK, true, 6000);
    c.fnUsed = "2";
    chords.setConfig(c);
    EXPECT_EQ(chords.nextDeadlineNs(), -1);
    key(kPad, KEY_BACK, false, 6300);
    EXPECT_TRUE(actions.empty());
}

// A menu opening under the hold (thimsy-rescue's CPU menu at 2 s, CU-W40-D13-4) cancels the hold
// to quit and the go-home guarantee both: keeping Back down under the menu quits nothing.
TEST_F(SharedBackTest, AMenuOpeningUnderTheHoldCancelsQuitAndGoHome) {
    key(kPad, KEY_BACK, true, 0);
    chords.setMenuShown(true);  // the CPU menu, at the 2 s hold
    tick(10000);
    EXPECT_TRUE(actions.empty());
    EXPECT_EQ(holdStates, (Strings{"hold 0", "hold 0"}));
    key(kPad, KEY_BACK, false, 10100);
    EXPECT_TRUE(actions.empty());
}

TEST_F(SharedBackTest, WithNoHoldToQuitItsReleaseAfterGoingHomeOpensNothing) {
    ChordConfig c = chords.config();
    c.hotkeysEnabled = false;
    chords.setConfig(c);
    key(kPad, KEY_BACK, true, 0);
    tick(4500);
    EXPECT_EQ(actions, Strings{"go-home"});
    key(kPad, KEY_BACK, false, 5000);  // no Quick Menu, no Back
    EXPECT_EQ(actions, Strings{"go-home"});
}

TEST_F(SharedBackTest, ItsChordsAreTheFunctionButtons) {
    key(kPad, KEY_BACK, true, 0);
    EXPECT_TRUE(key(kPad, BTN_TR, true, 100));
    key(kPad, BTN_TR, false, 150);
    EXPECT_TRUE(key(kPad, BTN_SELECT, true, 200));
    key(kPad, BTN_SELECT, false, 250);
    EXPECT_TRUE(key(kPad, BTN_START, true, 300));
    key(kPad, BTN_START, false, 350);
    key(kPad, KEY_BACK, false, 400);  // a chord: no Back, no Quick Menu
    EXPECT_EQ(actions, (Strings{"hotkey save_state -1", "shader -1", "summon 2 -1"}));
}

TEST_F(SharedBackTest, TheToolboxSwitchOffMakesItPlainBack) {
    ChordConfig c = chords.config();
    c.fnToSystem = false;
    chords.setConfig(c);
    EXPECT_TRUE(key(kPad, KEY_BACK, true, 0));  // kept until let go, as any Back
    key(kPad, KEY_BACK, false, 2000);  // past the long press: the exit already ran
    key(kPad, KEY_BACK, true, 3000);
    EXPECT_TRUE(key(kPad, BTN_SELECT, true, 3100));  // still the shader's
    key(kPad, BTN_SELECT, false, 3150);
    key(kPad, KEY_BACK, false, 3200);  // another key came: nothing
    key(kPad, KEY_BACK, true, 4000);
    key(kPad, KEY_BACK, false, 4100);
    EXPECT_EQ(actions, (Strings{"quit -1", "shader -1", "back " + std::to_string(KEY_BACK)}));
}

TEST_F(SharedBackTest, WithTheMenuShownItIsTheMenusBack) {
    chords.setMenuShown(true);
    EXPECT_FALSE(key(kPad, KEY_BACK, true, 0));
    key(kPad, KEY_BACK, false, 1500);  // Nano's: its 1 to 3 s hold is its own Quick Menu
    EXPECT_TRUE(actions.empty());
}

// The guarantee's delay goes by the device (Android's NanoKeys.sharedBack, given to nanoBackHoldKey
// at every Back press), not by the path the press took: 4.5 s with the menu shown too, and with
// Toolbox's switch off (CU-W40-C4-2).
TEST_F(SharedBackTest, WithTheMenuShownTheGuaranteeStillWaitsFourAndAHalfSeconds) {
    chords.setMenuShown(true);
    key(kPad, KEY_BACK, true, 0);
    tick(3000);
    EXPECT_TRUE(actions.empty());
    EXPECT_EQ(chords.nextDeadlineNs(), 4500 * kMs);
    tick(4499);
    EXPECT_TRUE(actions.empty());
    tick(4500);
    EXPECT_EQ(actions, Strings{"go-home"});
}

TEST_F(SharedBackTest, WithTheToolboxSwitchOffTheGuaranteeStillWaitsFourAndAHalfSeconds) {
    ChordConfig c = chords.config();
    c.fnToSystem = false;
    chords.setConfig(c);
    key(kPad, KEY_BACK, true, 0);
    tick(500);
    EXPECT_EQ(actions, Strings{"quit -1"});  // plain Back's long press
    tick(3000);
    EXPECT_EQ(actions.size(), 1u);
    tick(4500);
    EXPECT_EQ(actions, (Strings{"quit -1", "go-home quit-sent"}));
}

TEST(ChordConfig, ThePackagesKeys) {
    std::map<std::string, std::string> p;
    auto prop = [&](const std::string& k) {
        auto it = p.find(k);
        return it == p.end() ? std::string() : it->second;
    };
    ChordConfig c = chordConfigFrom(prop, BTN_MODE, true);
    EXPECT_TRUE(c.fnToSystem);        // the switch's default is on
    EXPECT_FALSE(c.gameWithoutStage);
    EXPECT_FALSE(c.overlay);          // unset: no Nano menu over a game
    EXPECT_EQ(c.back, -1);
    EXPECT_FALSE(c.backFallback);
    p[thimsy::padd::kFunctionToSystemKey] = "0";
    p[thimsy::padd::kGamePidKey] = "1234";
    p[thimsy::padd::kOverlayPathKey] = "b";
    p[thimsy::padd::kFnUsedKey] = "7";
    c = chordConfigFrom(prop, -1, true, KEY_BACK, true);
    EXPECT_FALSE(c.fnToSystem);
    EXPECT_TRUE(c.gameWithoutStage);
    EXPECT_TRUE(c.overlay);
    EXPECT_EQ(c.fnUsed, "7");
    EXPECT_EQ(c.back, KEY_BACK);
    EXPECT_TRUE(c.backFallback);
    // A fallback with no Back is none.
    EXPECT_FALSE(chordConfigFrom(prop, BTN_MODE, true, -1, true).backFallback);
    // The keys are the ones Android's rows and the session use.
    EXPECT_STREQ(thimsy::padd::kFunctionToSystemKey, "persist.gammaos.nano.mode_quick_settings");
    EXPECT_STREQ(thimsy::padd::kShaderEnableKey, "persist.gammaos.shader.enable");
    EXPECT_TRUE(thimsy::padd::isPaddSetting(thimsy::padd::kFunctionToSystemKey));
    EXPECT_FALSE(thimsy::padd::isPaddSetting(thimsy::padd::kShaderEnableKey));
    EXPECT_TRUE(thimsy::padd::isWatched(thimsy::padd::kFnUsedKey));
    EXPECT_TRUE(thimsy::padd::isWatched(thimsy::padd::kGamePidKey));
    EXPECT_TRUE(thimsy::padd::isWatched(thimsy::padd::kOverlayPathKey));
    EXPECT_FALSE(thimsy::padd::isWatched(thimsy::padd::kFnKey));      // padd writes it
    EXPECT_FALSE(thimsy::padd::isWatched(thimsy::padd::kActionKey));  // nobody acts on it since PADD-ROUTER
}

// parity-10: whether a trigger chord is on (core/TriggerGate.h's gate), Android's
// triggerChordAllowed: over a game, menu hidden, Universal Hotkeys on, and a function button
// held and the system's, or the combo armed with Controller Bindings on.
TEST_F(ChordsTest, TriggerChordFollowsTheFunctionButton) {
    EXPECT_FALSE(chords.triggerChord());
    key(kPad, BTN_MODE, true, 0);
    EXPECT_TRUE(chords.triggerChord());
    chords.setMenuShown(true);
    EXPECT_FALSE(chords.triggerChord());  // the menu is up: intercept centres the axes
    chords.setMenuShown(false);
    EXPECT_TRUE(chords.triggerChord());
    key(kPad, BTN_MODE, false, 100);
    EXPECT_FALSE(chords.triggerChord());
    // No game: nothing.
    key(kPad, BTN_MODE, true, 200);
    chords.setGameRunning(false);
    EXPECT_FALSE(chords.triggerChord());
}

// A function button pressed with the menu shown and still held after it closed is the menu's: over the game
// it is no chord, for the triggers and for the keys.
TEST_F(ChordsTest, AHoldFromUnderTheMenuIsNoChordOnceItCloses) {
    chords.setMenuShown(true);
    key(kPad, BTN_MODE, true, 0);
    EXPECT_FALSE(chords.triggerChord());
    chords.setMenuShown(false);
    EXPECT_FALSE(chords.triggerChord());
    // A hotkey button runs nothing and is the game's.
    EXPECT_FALSE(key(kPad, BTN_TR, true, 100));
    key(kPad, BTN_TR, false, 150);
    EXPECT_FALSE(key(kPad, BTN_TR2, true, 200));
    key(kPad, BTN_TR2, false, 250);
    // Start and the Button Map Button open nothing, and stay from the game.
    EXPECT_TRUE(key(kPad, BTN_START, true, 300));
    key(kPad, BTN_START, false, 350);
    EXPECT_TRUE(key(kPad, BTN_SOUTH, true, 400));
    key(kPad, BTN_SOUTH, false, 450);
    // Let go, it opens nothing either; the next hold, over the game, chords.
    key(kPad, BTN_MODE, false, 500);
    EXPECT_TRUE(actions.empty());
    EXPECT_TRUE(holdStates.empty());  // nor did thimsy-rescue get a hold to time
    key(kPad, BTN_MODE, true, 600);
    EXPECT_TRUE(chords.triggerChord());
    EXPECT_TRUE(key(kPad, BTN_TR, true, 700));
    key(kPad, BTN_TR, false, 750);
    EXPECT_EQ(actions, Strings{"hotkey save_state -1"});
}

// With Universal Hotkeys off too: a key pressed with the leftover hold is the game's.
TEST_F(ChordsTest, AHoldFromUnderTheMenuLeavesTheGameItsKeysWithHotkeysOff) {
    ChordConfig c = chords.config();
    c.hotkeysEnabled = false;
    chords.setConfig(c);
    chords.setMenuShown(true);
    key(kPad, BTN_MODE, true, 0);
    chords.setMenuShown(false);
    EXPECT_FALSE(key(kPad, BTN_TR, true, 100));
    EXPECT_TRUE(actions.empty());
}

// The recovery hold is not a chord: begun under the menu it still gives the pad back at 10 s.
TEST_F(ChordsTest, AHoldFromUnderTheMenuKeepsItsEmergency) {
    chords.setMenuShown(true);
    key(kPad, BTN_MODE, true, 0);
    chords.setMenuShown(false);
    EXPECT_EQ(chords.nextDeadlineNs(), 10000 * kMs);
    tick(9900);
    EXPECT_TRUE(actions.empty());
    tick(10000);
    EXPECT_EQ(actions, Strings{"emergency -1"});
}

// A second pad's function button pressed over the game makes the hold the game's.
TEST_F(ChordsTest, AFunctionButtonPressedOverTheGameChordsBesideTheMenusHold) {
    chords.setMenuShown(true);
    key(kPad, BTN_MODE, true, 0);
    chords.setMenuShown(false);
    key(2, BTN_MODE, true, 100);
    EXPECT_TRUE(chords.triggerChord());
    // That pad goes: the hold still has the built-in button, and stays what it was made.
    chords.controllerGone(2);
    key(kPad, BTN_MODE, false, 300);
    EXPECT_FALSE(chords.triggerChord());
}

TEST_F(ChordsTest, TriggerChordNeedsUniversalHotkeysAndTheSystemFunctionButton) {
    ChordConfig c = chords.config();
    c.hotkeysEnabled = false;
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 0);
    EXPECT_FALSE(chords.triggerChord());
    key(kPad, BTN_MODE, false, 100);
    // Toolbox's switch off: the function button is the game's, so it blocks nothing.
    c = chords.config();
    c.hotkeysEnabled = true;
    c.fnToSystem = false;
    chords.setConfig(c);
    key(kPad, BTN_MODE, true, 200);
    EXPECT_FALSE(chords.triggerChord());
}

TEST_F(ChordsTest, TriggerChordWhileTheComboIsArmed) {
    key(kPad, BTN_SELECT, true, 0);
    EXPECT_FALSE(chords.triggerChord());
    key(kPad, BTN_START, true, 50);
    EXPECT_TRUE(chords.comboArmed());
    EXPECT_TRUE(chords.triggerChord());
    key(kPad, BTN_START, false, 100);
    key(kPad, BTN_SELECT, false, 100);
    EXPECT_FALSE(chords.triggerChord());
    // A trigger pulled before the combo is no hindrance (TriggerGate leaves that one to the game).
    key(kPad, BTN_TR2, true, 200);
    key(kPad, BTN_SELECT, true, 250);
    key(kPad, BTN_START, true, 300);
    EXPECT_TRUE(chords.comboArmed());
    EXPECT_TRUE(chords.triggerChord());
}

// The triggers, sticks and D-pad are held back until both buttons are let go, as Android's TriggerGate does.
TEST_F(ChordsTest, TriggerChordEndsWhenBothComboButtonsAreLetGo) {
    key(kPad, BTN_SELECT, true, 0);
    key(kPad, BTN_START, true, 50);
    EXPECT_TRUE(chords.triggerChord());
    key(kPad, BTN_START, false, 100);
    EXPECT_TRUE(chords.comboArmed());
    EXPECT_TRUE(chords.triggerChord());
    key(kPad, BTN_START, true, 150);  // Select still held, nothing else
    EXPECT_TRUE(chords.comboArmed());
    EXPECT_TRUE(chords.triggerChord());
    key(kPad, BTN_SELECT, false, 200);
    EXPECT_TRUE(chords.triggerChord());
    key(kPad, BTN_START, false, 250);
    EXPECT_FALSE(chords.comboArmed());
    EXPECT_FALSE(chords.triggerChord());
}

TEST_F(ChordsTest, ControllerBindingsGatesTheCombosBlockNotTheFunctionButtons) {
    ChordConfig c = chords.config();
    c.bindings = false;
    chords.setConfig(c);
    key(kPad, BTN_SELECT, true, 0);
    key(kPad, BTN_START, true, 50);
    EXPECT_FALSE(chords.triggerChord());
    key(kPad, BTN_START, false, 100);
    key(kPad, BTN_SELECT, false, 100);
    key(kPad, BTN_MODE, true, 200);
    EXPECT_TRUE(chords.triggerChord());
}
