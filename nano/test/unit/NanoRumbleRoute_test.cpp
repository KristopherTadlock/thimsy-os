// Where player 1's rumble goes with a pad merged into it (NanoRumbleRoute.h): build 43 gammapad's
// rule (RumbleRoute.h's chooseRumbleRoute) on pad ids, which thimsy-padd follows on Linux.

#include <gtest/gtest.h>

#include <vector>

#include "NanoRumbleRoute.h"

using namespace android::rumbleroute;

namespace {

constexpr int kBuiltIn = 0;
constexpr int kMerged = 1;

std::vector<Pad> pair(bool mergedFF, const char* mergedName = "Xbox Wireless Controller") {
    Pad b;
    b.id = kBuiltIn;
    b.name = "Thimsy Gamepad";
    b.builtIn = true;
    b.hasFF = true;
    Pad m;
    m.id = kMerged;
    m.name = mergedName;
    m.hasFF = mergedFF;
    return {b, m};
}

}  // namespace

TEST(RumbleRoute, AutoFollowsThePadPressedLast) {
    EXPECT_EQ(choose(pair(true), -1, "", false).kind, Route::kBuiltIn);  // nothing pressed yet
    EXPECT_EQ(choose(pair(true), kBuiltIn, "", false).kind, Route::kBuiltIn);
    const Route r = choose(pair(true), kMerged, "", false);
    EXPECT_EQ(r.kind, Route::kPad);
    EXPECT_EQ(r.id, kMerged);
    // A merged pad that cannot rumble gets none, and the handheld's motor stays off.
    EXPECT_EQ(choose(pair(false), kMerged, "", false).kind, Route::kNone);
    // No merged pad (merge off, or it went): the built-in motor.
    EXPECT_EQ(choose({pair(true)[0]}, kMerged, "", false).kind, Route::kBuiltIn);
}

TEST(RumbleRoute, TheVibrationDeviceWins) {
    Route r = choose(pair(true), kBuiltIn, "Xbox Wireless Controller", false);
    EXPECT_EQ(r.kind, Route::kPad);
    EXPECT_EQ(r.id, kMerged);
    // Found elsewhere by name (the built-in motor's node, an unmerged pad): the direct path.
    EXPECT_EQ(choose(pair(true), kMerged, "pwm-vibrator", true).kind, Route::kDirect);
    // A merged pad of that name without rumble is not it.
    EXPECT_EQ(choose(pair(false), kBuiltIn, "Xbox Wireless Controller", false).kind, Route::kBuiltIn);
    // Not found anywhere (unplugged): as Auto.
    EXPECT_EQ(choose(pair(true), kMerged, "Gone Pad", false).kind, Route::kPad);
    EXPECT_EQ(choose(pair(true), kBuiltIn, "Gone Pad", false).kind, Route::kBuiltIn);
}

TEST(RumbleRoute, Presses) {
    EXPECT_TRUE(isPadPress(1, 304, 1));
    EXPECT_FALSE(isPadPress(1, 304, 0));
    EXPECT_FALSE(isPadPress(1, 304, 2));  // autorepeat
    EXPECT_TRUE(isPadPress(3, 0x10, -1));
    EXPECT_TRUE(isPadPress(3, 0x11, 1));
    EXPECT_FALSE(isPadPress(3, 0x11, 0));
    EXPECT_FALSE(isPadPress(3, 0x00, 32767));  // a stick
    EXPECT_FALSE(isPadPress(3, 0x05, 255));    // a trigger
    EXPECT_FALSE(isPadPress(4, 4, 1));         // MSC_SCAN
}
