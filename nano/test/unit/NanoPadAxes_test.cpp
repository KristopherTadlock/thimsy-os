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


}  // namespace
