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
