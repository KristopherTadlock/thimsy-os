// Which monitor modes run the second display controller in bypass (GammaDpuBypass.h, from the
// Thimsy patch), built on the host by tests/unit/test_surfaceflinger_bypass.py against
// tests/fixtures/nano_gtest.
#include <gtest/gtest.h>

#include <cstdint>
#include <initializer_list>

#include "GammaDpuBypass.h"

using namespace android::gammadpu;

TEST(GammaDpuBypass, NarrowModesKeepTheNormalMode) {
    // 640x480, 720p, 1080p60 and 1080p120: several layers, the composer's own composition.
    for (const int32_t width : {640, 1280, 1920}) {
        EXPECT_FALSE(bypass(width));
    }
    EXPECT_FALSE(bypass(0));
    EXPECT_EQ(kNormalMaxWidth, 1920);
}

TEST(GammaDpuBypass, WiderModesRunInBypass) {
    // 1921 and more: 2560x1440, 3440x1440, 3840x2160 (30 Hz RGB and 60 Hz 4:2:0), 4096x2160.
    for (const int32_t width : {1921, 2560, 3440, 3840, 4096, 7680}) {
        EXPECT_TRUE(bypass(width));
    }
}

TEST(GammaDpuBypass, UsableInConstantExpressions) {
    static_assert(bypass(2560) && !bypass(1920), "bypass is constexpr");
    EXPECT_TRUE(bypass(kNormalMaxWidth + 1));
    EXPECT_FALSE(bypass(kNormalMaxWidth));
}
