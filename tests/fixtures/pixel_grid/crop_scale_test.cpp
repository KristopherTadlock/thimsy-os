// ThimsySurfaceFilter.h's geometry and filter marking, on the host
// (tests/unit/test_thimsy_pixel_grid.py), with the android-base stand-in of
// tests/fixtures/gammapad.
#include <renderengine/ThimsySurfaceFilter.h>

#include <gtest/gtest.h>

#include <sstream>

namespace android::renderengine {
namespace {

TEST(ThimsyCrop, FourThreeScalesTenNinthsBothWays) {
    for (auto [w, h] :
         {std::pair{720.f, 720.f}, std::pair{1920.f, 1080.f}, std::pair{2560.f, 1440.f}}) {
        const auto s = gammaCropScale(GammaCrop::k4x3, w, h);
        ASSERT_TRUE(s.has_value());
        EXPECT_NEAR(s->sx, 10.f / 9.f, 1e-6);
        EXPECT_NEAR(s->sy, 10.f / 9.f, 1e-6);
    }
}

TEST(ThimsyCrop, EightSevenOnThePanel) {
    // 720x720 to 800x960: a 720x540 picture becomes 800x720.
    const auto s = gammaCropScale(GammaCrop::k8x7, 720.f, 720.f);
    ASSERT_TRUE(s.has_value());
    EXPECT_NEAR(s->sx, 10.f / 9.f, 1e-6);
    EXPECT_NEAR(s->sy, 4.f / 3.f, 1e-6);
    EXPECT_NEAR(720.f * s->sx, 800.f, 1e-3);
    EXPECT_NEAR(540.f * s->sy, 720.f, 1e-3);
}

TEST(ThimsyCrop, EightSevenAt1080p) {
    // A 1440x1080 picture becomes 1200x1080, today's 8:7 Cropped at 1080p.
    const auto s = gammaCropScale(GammaCrop::k8x7, 1920.f, 1080.f);
    ASSERT_TRUE(s.has_value());
    EXPECT_NEAR(1440.f * s->sx, 1200.f, 1e-3);
    EXPECT_NEAR(1080.f * s->sy, 1080.f, 1e-3);
}

TEST(ThimsyCrop, EightSevenOnAPortraitDisplay) {
    // The largest centred 4:3 area of 720x1280 is 720x540; m is 720.
    const auto s = gammaCropScale(GammaCrop::k8x7, 720.f, 1280.f);
    ASSERT_TRUE(s.has_value());
    EXPECT_NEAR(s->sx, 10.f / 9.f, 1e-6);
    EXPECT_NEAR(s->sy, 4.f / 3.f, 1e-6);
}

TEST(ThimsyCrop, NoScaleForAnEmptyDisplay) {
    EXPECT_FALSE(gammaCropScale(GammaCrop::k4x3, 0.f, 720.f).has_value());
    EXPECT_FALSE(gammaCropScale(GammaCrop::k8x7, 720.f, -1.f).has_value());
}

TEST(ThimsyCrop, FilterEqualityIgnoresTheFrameNumber) {
    const ThimsySurfaceFilter a{GammaCrop::k4x3, 12, 100};
    const ThimsySurfaceFilter b{GammaCrop::k4x3, 12, 101};
    const ThimsySurfaceFilter c{GammaCrop::k4x3, 13, 100};
    const ThimsySurfaceFilter d{GammaCrop::k8x7, 12, 100};
    EXPECT_TRUE(a == b);
    EXPECT_TRUE(a != c);
    EXPECT_TRUE(a != d);
    std::ostringstream os;
    PrintTo(d, &os);
    EXPECT_EQ(os.str(), "ThimsySurfaceFilter { .crop = 8:7, .layerId = 12, .frameNumber = 100 }");
}

TEST(ThimsyCrop, TheShaderTypeSelectsTheCrop) {
    base::SetProperty("persist.gammaos.shader.enable", "true");
    base::SetProperty("persist.gammaos.shader.type", "8x7-cropped");
    EXPECT_TRUE(gammaSurfaceCrop() == GammaCrop::k8x7);
    EXPECT_TRUE(gammaShaderMode() == GammaShaderMode::Surface);
    base::SetProperty("persist.gammaos.shader.type", "4x3-cropped");
    EXPECT_TRUE(gammaSurfaceCrop() == GammaCrop::k4x3);
    base::SetProperty("persist.gammaos.shader.type", "crt-simple");
    EXPECT_FALSE(gammaSurfaceCrop().has_value());
    EXPECT_TRUE(gammaShaderMode() == GammaShaderMode::Composition);
    base::SetProperty("persist.gammaos.shader.enable", "false");
    EXPECT_TRUE(gammaShaderMode() == GammaShaderMode::Off);
}

}  // namespace
}  // namespace android::renderengine
