// The power hold's decision (NanoPowerHold.h, parity plan item 5): the home opens Quick Menu > Power,
// the overlay raises, hides or opens the Power menu as Android's PhoneWindowManager toggles it, and a
// shutdown or a pop-up drops the hold. One case per branch.

#include <gtest/gtest.h>

#include "NanoPowerHold.h"

using namespace android::powerhold;

TEST(PowerHoldOverlay, NoHoldDoesNothing) {
    for (bool shown : {false, true})
        for (bool wallpaper : {false, true})
            EXPECT_EQ(overlayAction(false, false, shown, wallpaper, false, true), OverlayAct::None)
                << shown << wallpaper;
}

TEST(PowerHoldOverlay, AShutdownDropsTheHold) {
    EXPECT_EQ(overlayAction(true, true, false, false, false, true), OverlayAct::None);  // no raise
    EXPECT_EQ(overlayAction(true, true, true, false, false, true), OverlayAct::None);   // no hide
    EXPECT_EQ(overlayAction(true, true, true, true, false, true), OverlayAct::None);    // no menu
}

TEST(PowerHoldOverlay, HiddenRaises) {
    EXPECT_EQ(overlayAction(true, false, false, false, false, true), OverlayAct::Raise);
    // The raise lands on the Quick Menu whatever was up before: a pop-up or the menu flag of the
    // hidden overlay does not stop it.
    EXPECT_EQ(overlayAction(true, false, false, false, true, false), OverlayAct::Raise);
}

TEST(PowerHoldOverlay, ShownOverAGameHides) {
    EXPECT_EQ(overlayAction(true, false, true, false, false, true), OverlayAct::Hide);
    // Whatever overlay is up (a pop-up, the button map alone) is hidden, as Android's toggle does.
    EXPECT_EQ(overlayAction(true, false, true, false, true, false), OverlayAct::Hide);
}

TEST(PowerHoldOverlay, ShownAsTheHomeOpensThePowerMenu) {
    EXPECT_EQ(overlayAction(true, false, true, true, false, true), OverlayAct::PowerMenu);
}

TEST(PowerHoldOverlay, APopUpOnTheHomeDropsTheHold) {
    EXPECT_EQ(overlayAction(true, false, true, true, true, true), OverlayAct::None);
}

TEST(PowerHoldOverlay, NoMenuOnTheHomeDropsTheHold) {
    EXPECT_EQ(overlayAction(true, false, true, true, false, false), OverlayAct::None);
}

TEST(PowerHoldHome, AHoldOpensThePowerMenu) { EXPECT_TRUE(homePowerMenu(true, false, false, true)); }

TEST(PowerHoldHome, NoHoldDoesNothing) { EXPECT_FALSE(homePowerMenu(false, false, false, true)); }

TEST(PowerHoldHome, TheOverlayLeavesItToOverlayAction) {
    EXPECT_FALSE(homePowerMenu(true, true, false, true));
}

TEST(PowerHoldHome, APopUpDropsTheHold) { EXPECT_FALSE(homePowerMenu(true, false, true, true)); }

TEST(PowerHoldHome, NoMenuDropsTheHold) {
    // The setup wizard and the boot screens (mPs3Xmb false).
    EXPECT_FALSE(homePowerMenu(true, false, false, false));
}

// The RG ARC-D with an ES-DE theme (2026-12-27): Power held over a game showed the game list.
TEST(PowerHoldRaise, OverAnAppThePowerHoldOpensTheQuickMenu) {
    EXPECT_TRUE(raiseOpensQuickMenu(0, true, false, false));
    EXPECT_TRUE(raiseOpensQuickMenu(1, false, false, false));   // the function button, as before
}

TEST(PowerHoldRaise, NothingElseWithoutACodeOpensIt) {
    EXPECT_FALSE(raiseOpensQuickMenu(0, false, false, false));  // the keyboard, a pop-up, the PSP clock
    EXPECT_FALSE(raiseOpensQuickMenu(2, false, false, false));  // Applications
    EXPECT_FALSE(raiseOpensQuickMenu(3, false, false, false));  // the button map
    EXPECT_FALSE(raiseOpensQuickMenu(0, true, true, false));    // raised as the home
    EXPECT_FALSE(raiseOpensQuickMenu(1, false, true, false));
}

// The way home from a game showed the Quick Menu for a moment (the RG ARC-D, 2026-12-28).
TEST(PowerHoldRaise, TheWayHomeNeverOpensIt) {
    for (int summon : {0, 1, 2, 3})
        for (bool power : {false, true}) EXPECT_FALSE(raiseOpensQuickMenu(summon, power, false, true));
}

// Quick Menu > Power over a running RetroArch game.
TEST(ShutdownExit, NoGameNothingToDo) {
    const ShutdownExit e = shutdownExit(false, false, true, true);
    EXPECT_FALSE(e.keepPrime || e.rearm || e.sendKey);
}

TEST(ShutdownExit, AndroidSendsTheExitKeyAndRearms) {
    const ShutdownExit e = shutdownExit(true, false, true, true);
    EXPECT_TRUE(e.keepPrime && e.rearm && e.sendKey);
}

TEST(ShutdownExit, WhereThePlatformClosesTheGameNoKeyIsSent) {
    // Linux: nothing delivers an Android key, and the wait for one was 5 s of a stopped screen.
    const ShutdownExit e = shutdownExit(true, true, true, true);
    EXPECT_TRUE(e.keepPrime && e.rearm);
    EXPECT_FALSE(e.sendKey);
}

TEST(ShutdownExit, SafeModeOrQuickResumeOffRearmsNothing) {
    for (bool platformCloses : {false, true}) {
        EXPECT_FALSE(shutdownExit(true, platformCloses, false, true).rearm) << platformCloses;   // safe mode
        EXPECT_FALSE(shutdownExit(true, platformCloses, true, false).rearm) << platformCloses;
        EXPECT_TRUE(shutdownExit(true, platformCloses, false, true).keepPrime) << platformCloses;
    }
}

TEST(RetroArchProcess, IsKnownByItsOwnName) {
    EXPECT_TRUE(isRetroArchProcess("com.retroarch.aarch64"));
    EXPECT_TRUE(isRetroArchProcess("com.retroarch.ra32"));
    EXPECT_TRUE(isRetroArchProcess("com.retroarch"));
    EXPECT_TRUE(isRetroArchProcess("com.retroarch.aarch64:service"));
    EXPECT_TRUE(isRetroArchProcess("/usr/bin/retroarch"));
    EXPECT_TRUE(isRetroArchProcess("retroarch"));
}

TEST(RetroArchProcess, ACommandAboutItIsNotIt) {
    // What /proc holds for a compile of the app: the arguments follow the name's NUL.
    EXPECT_FALSE(isRetroArchProcess("cmd\0package\0compile\0com.retroarch.aarch64"));
    EXPECT_FALSE(isRetroArchProcess("sh"));
    EXPECT_FALSE(isRetroArchProcess("/system/bin/retroarch-helper"));
    EXPECT_FALSE(isRetroArchProcess("com.retroarchive"));
    EXPECT_FALSE(isRetroArchProcess(""));
}
