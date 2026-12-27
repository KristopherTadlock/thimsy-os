// NanoPadAxes.h: the calibration wizard saves the right stick under the codes gammapad's virtual pad
// sends it on (padaxes53).
#include <gtest/gtest.h>

#include "NanoPadAxes.h"

using namespace nanopadaxes;

namespace {

TEST(PadAxes, TheSlotIdentitysRightStickIsZAndRz) {
    // The fixed slot identity (045e:0b13, padmerge56 Q3): no RX/RY on a slot.
    const StickAxes a = rightStickAxes();
    EXPECT_EQ(ABS_Z, a.x);
    EXPECT_EQ(ABS_RZ, a.y);
}

TEST(PadAxes, TheWizardsDeadZoneStartsAtZero) {
    // gammapad's 5% round dead zone on the built-in sticks comes first; 8% more on top was too much.
    EXPECT_EQ(0, kCalibDeadzoneDefault);
}


TEST(PadAxes, ASideOfTheStickNotMovedFarEnoughKeepsTheDefault) {
    struct Case { int center, min, max, wantMin, wantMax; };
    for (const Case& c : {Case{100, -30000, 29000, -30000, 29000},          // full circles: as measured
                          Case{100, 32767, -32768, 100 - 25000, 100 + 25000},   // never moved
                          Case{0, -300, 400, -25000, 25000},                // barely moved
                          Case{0, -20, 30000, -25000, 30000},               // one way only
                          Case{0, -8192, 8191, -8192, 25000}}) {            // the least that counts
        int mn = c.min, mx = c.max;
        calibRange(c.center, &mn, &mx);
        EXPECT_EQ(c.wantMin, mn);
        EXPECT_EQ(c.wantMax, mx);
    }
}

}  // namespace
