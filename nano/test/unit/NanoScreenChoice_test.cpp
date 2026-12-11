#include <gtest/gtest.h>

#include "NanoScreenChoice.h"

using namespace nanoscreen;

TEST(ScreenChoice, ControllerScreenIsGone) {
    // Only cleared at boot: nothing reads it any more.
    EXPECT_EQ(std::string(kOldCtrlScreenProp), "persist.gammaos.nano.ctrl_screen");
}

TEST(ScreenChoice, WhereAnAppOpens) {
    EXPECT_FALSE(openOnPanel(false, false, false));   // nothing on the monitor: there
    EXPECT_TRUE(openOnPanel(false, false, true));     // a game there: beside it
    EXPECT_TRUE(openOnPanel(true, false, false));     // chosen for it
    EXPECT_FALSE(openOnPanel(false, true, true));
}

TEST(ScreenChoice, NoticeChangesEachTime) {
    EXPECT_EQ(noticeValue(1, 0), "1:0");
    EXPECT_EQ(noticeValue(2, 3), "2:3");
    EXPECT_NE(noticeValue(1, 3), noticeValue(2, 3));
}

TEST(ScreenChoice, BackNamesTheSecondScreen) {
    EXPECT_EQ(backCommand(3), "input -d 3 keyevent 4 2>/dev/null");
    EXPECT_EQ(backCommand(2), "input -d 2 keyevent 4 2>/dev/null");
}

// The Main Screen row shows only in Dual Screen with a monitor in.
TEST(ScreenChoice, DualScreenRowsNeedDualScreenAndAMonitor) {
    EXPECT_TRUE(dualScreenRowsShown("dual", 3));
    EXPECT_FALSE(dualScreenRowsShown("dual", -1));     // no monitor
    EXPECT_FALSE(dualScreenRowsShown("dual", 0));      // never display 0
    EXPECT_FALSE(dualScreenRowsShown("docked", 3));    // just switched away: hidden at once
    EXPECT_FALSE(dualScreenRowsShown("mirror", 3));
    EXPECT_FALSE(dualScreenRowsShown("", 3));
}

TEST(ScreenChoice, MainScreenAsksSystemServer) {
    EXPECT_EQ(mainTryArgs(true, ""), "try panel");
    EXPECT_EQ(mainTryArgs(false, ""), "try monitor");
    EXPECT_EQ(mainTryArgs(true, "org.ppsspp.ppsspp"), "try panel game org.ppsspp.ppsspp");
    EXPECT_EQ(mainTrialSeconds("trial panel 15\n"), 15);
    EXPECT_EQ(mainTrialSeconds("trial panel 9"), 9);
    EXPECT_EQ(mainTrialSeconds("main monitor\n"), -1);
    EXPECT_EQ(mainTrialSeconds("trial panel \n"), -1);
    EXPECT_EQ(mainTrialSeconds("Error: busy\n"), -1);
}

TEST(ScreenChoice, RefusalsHaveTheirOwnWords) {
    EXPECT_STREQ(mainRefusalMessage("Error: presentation\n"), "Close the game's second screen first");
    EXPECT_STREQ(mainRefusalMessage("Error: game\n"), "Close the game to change the main screen");
    EXPECT_STREQ(mainRefusalMessage("Error: busy\n"), "Wait a moment, then try again");
    EXPECT_STREQ(mainRefusalMessage("Error: trial\n"), "Wait a moment, then try again");
    EXPECT_STREQ(mainRefusalMessage("Error: resolution-trial\n"), "Wait a moment, then try again");
    EXPECT_STREQ(mainRefusalMessage("Error: not-dual\n"), "The main screen could not be changed");
    EXPECT_STREQ(mainRefusalMessage(""), "The main screen could not be changed");
}

// Owner rule 2026-12-10: the controller never has focus on the second screen. Whatever an old
// persist.gammaos.display.ctrl_focus holds, the controller's display is the main screen's, and Nano
// clears the two properties Controller Focus used.
TEST(ScreenChoice, TheControllerNeverGoesToTheSecondScreen) {
    for (const char* stale : {"top", "bottom", "main", "", "left", "3"}) {
        for (int second : {-1, 0, 2, 3}) {
            EXPECT_EQ(controllerDisplayFor(stale, second), 0) << stale << " " << second;
        }
    }
    EXPECT_EQ(kControllerDisplay, 0);
    EXPECT_STREQ(kOldCtrlFocusProp, "persist.gammaos.display.ctrl_focus");
    EXPECT_STREQ(kOldCtrlFocusLiveProp, "sys.gammaos.display.controller");
}

// The notice names the main screen: no screen but display 0 ever "took the controller".
TEST(ScreenChoice, TheNoticeNamesTheMainScreen) {
    EXPECT_EQ(noticeValue(5, kControllerDisplay), "5:0");
}

// Keep This Main Screen? opens on Keep: the press that answered 2 s after the one that chose the row
// reverted the swap at once (mainscr 2026-12-09).
TEST(ScreenChoice, MainTrialOpensOnKeep) {
    EXPECT_EQ(mainTrialDefaultSel(), kMainTrialKeep);
    EXPECT_EQ(kMainTrialKeep, 0);      // the dialog's options: 0 Keep, 1 Revert
    EXPECT_EQ(kMainTrialRevert, 1);
}

TEST(ScreenChoice, MainTrialAskedAgainOnlyWhenItWentWithoutAnAnswer) {
    // Gone with time left and tries left: asked again, so it stays up for its whole countdown.
    EXPECT_TRUE(mainTrialAskAgain(false, 0, 9000, 750));
    EXPECT_TRUE(mainTrialAskAgain(false, kMainTrialMaxReasks - 1, 9000, 750));
    // Another dialog is in its place: not kept (nothing to ask over it).
    EXPECT_FALSE(mainTrialAskAgain(true, 0, 9000, 750));
    // Closed again and again: given up. Too little time left to answer: given up.
    EXPECT_FALSE(mainTrialAskAgain(false, kMainTrialMaxReasks, 9000, 750));
    EXPECT_FALSE(mainTrialAskAgain(false, 0, 750, 750));
    EXPECT_FALSE(mainTrialAskAgain(false, 0, -5, 750));
}

TEST(ScreenChoice, MainTrialDialogIsNotAskedOverTheQuickMenu) {
    // The Quick Menu is up over the closed dialog: wait (the countdown runs on), never cover the menu.
    EXPECT_TRUE(mainTrialDeferAsk(false, true, 9000));
    EXPECT_FALSE(mainTrialDeferAsk(false, false, 9000));   // no menu: asked again as before
    EXPECT_FALSE(mainTrialDeferAsk(true, true, 9000));     // a dialog is up: not this case
    EXPECT_FALSE(mainTrialDeferAsk(false, true, 0));       // time is up: the trial is not kept
}
