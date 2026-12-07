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

// Main Screen and Controller Focus show only in Dual Screen with a monitor in.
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

TEST(ScreenChoice, ControllerFocusValues) {
    EXPECT_EQ(controllerFocusValue("top"), "top");
    EXPECT_EQ(controllerFocusValue("bottom"), "bottom");
    EXPECT_EQ(controllerFocusValue("main"), "main");
    EXPECT_EQ(controllerFocusValue(""), "main");
    EXPECT_EQ(controllerFocusValue("left"), "main");
}
