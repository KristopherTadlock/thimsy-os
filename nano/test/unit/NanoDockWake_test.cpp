// A docked device asleep wakes on a controller's button (NanoDockWake.h): build 44 gammapad's own
// cases (its test/DockWake_test.cpp), which thimsy-padd's dock wake follows on Linux.

#include <gtest/gtest.h>

#include "NanoDockWake.h"
#include "NanoRumbleRoute.h"

using namespace android::dockwake;

TEST(DockWake, NothingUnlessArmed) {
    PressGap w;
    // Undocked, awake, on battery, or in Nano's own sleep (which reads the buttons itself).
    EXPECT_FALSE(w.press(false, 1000));
    EXPECT_FALSE(w.press(false, 5000));
    // Armed: the first press asks for a wake.
    EXPECT_TRUE(w.press(true, 6000));
}

TEST(DockWake, OneRequestPerGap) {
    PressGap w;
    EXPECT_TRUE(w.press(true, 10000));
    // Presses right after it (the device still waking, the flag not cleared yet): no more requests.
    for (int64_t t = 10100; t < 10000 + kGapMs; t += 100) EXPECT_FALSE(w.press(true, t)) << t;
    // Asleep again later: the next press asks again.
    EXPECT_TRUE(w.press(true, 10000 + kGapMs));
    EXPECT_FALSE(w.press(true, 10000 + kGapMs + 1));
    // Disarmed presses don't count toward the gap.
    EXPECT_FALSE(w.press(false, 60000));
    EXPECT_TRUE(w.press(true, 60001));
}

TEST(DockWake, AClockThatWentBackIsAGap) {
    PressGap w;
    EXPECT_TRUE(w.press(true, 50000));
    EXPECT_TRUE(w.press(true, 1000));
}

TEST(DockWake, ThePressThatCountsIsGammapads) {
    using android::rumbleroute::isPadPress;
    EXPECT_TRUE(isPadPress(1, 0x130, 1));    // BTN_A down
    EXPECT_FALSE(isPadPress(1, 0x130, 0));   // its release
    EXPECT_FALSE(isPadPress(1, 0x130, 2));   // a repeat
    EXPECT_TRUE(isPadPress(3, 0x10, -1));    // the d-pad pushed left
    EXPECT_FALSE(isPadPress(3, 0x10, 0));    // and let go
    EXPECT_FALSE(isPadPress(3, 0x00, 32000));   // a stick never wakes it (drift)
}
