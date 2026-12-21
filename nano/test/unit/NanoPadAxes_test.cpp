// NanoPadAxes.h: the calibration wizard saves the right stick under the codes gammapad's virtual pad
// sends it on (padaxes53).
#include <gtest/gtest.h>

#include "NanoPadAxes.h"

using namespace nanopadaxes;

namespace {

TEST(PadAxes, TheDefaultIdentitysRightStickIsZAndRz) {
    // The Xbox Wireless Controller (045e:0b13, the default): no RX/RY on the virtual pad.
    const StickAxes a = rightStickAxes(devicePid(""));
    EXPECT_EQ(ABS_Z, a.x);
    EXPECT_EQ(ABS_RZ, a.y);
    EXPECT_EQ(ABS_Z, rightStickAxes(devicePid("0x0b13")).x);
    // The other Settings identities send the same layout.
    for (const char* pid : {"0x028e", "0x02ea", "0x05c4", "0x2009"}) {
        EXPECT_EQ(ABS_Z, rightStickAxes(devicePid(pid)).x);
        EXPECT_EQ(ABS_RZ, rightStickAxes(devicePid(pid)).y);
    }
}

TEST(PadAxes, TheXbox360LayoutsRightStickIsRxAndRy) {
    EXPECT_EQ(ABS_RX, rightStickAxes(devicePid("0x02fd")).x);
    EXPECT_EQ(ABS_RY, rightStickAxes(devicePid("765")).y);   // 0x02fd in decimal
}

TEST(PadAxes, TheWizardsDeadZoneStartsAtZero) {
    // gammapad's 5% round dead zone on the built-in sticks comes first; 8% more on top was too much.
    EXPECT_EQ(0, kCalibDeadzoneDefault);
}

TEST(PadAxes, ABrokenValueIsTheDefault) {
    EXPECT_EQ(0x0b13, devicePid("x"));
    EXPECT_EQ(0x0b13, devicePid("0x02fdz"));
}

}  // namespace
