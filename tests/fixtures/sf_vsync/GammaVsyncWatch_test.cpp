// SurfaceFlinger's monitor vsync watchdog timing (GammaVsyncWatch.h, from the Thimsy patch), built
// on the host by tests/unit/test_surfaceflinger_vsync.py against tests/fixtures/nano_gtest.
#include <gtest/gtest.h>

#include <initializer_list>

#include "GammaVsyncWatch.h"

using namespace android::gammavsync;

namespace {

constexpr Nsecs kMs = 1'000'000;
constexpr Nsecs kSwitch = 1'000'000 * kMs;   // when the mode switch happened

}  // namespace

TEST(GammaVsyncWatch, NoGraceTripsAfterThreeSeconds) {
    EXPECT_TRUE(check(nullptr, kSwitch + kStale - 1, kSwitch) == Verdict::Fine);
    EXPECT_TRUE(check(nullptr, kSwitch + kStale, kSwitch) == Verdict::Broken);
}

TEST(GammaVsyncWatch, GraceSetOnASwitchAndAtConnect) {
    const Grace switched = start(kSwitch, true);
    EXPECT_EQ(switched.startedAt, kSwitch);
    EXPECT_EQ(switched.firstAt, 0);
    EXPECT_EQ(switched.toggledAt, 0);
    EXPECT_TRUE(switched.switched);
    EXPECT_FALSE(start(kSwitch, false).switched);
    EXPECT_EQ(kGrace, 10'000 * kMs);
    EXPECT_EQ(kStale, 3'000 * kMs);
}

TEST(GammaVsyncWatch, NoTripDuringTheGrace) {
    const Grace grace = start(kSwitch, true);
    // Test 42 B4: the old rule gave the monitor up 3.03 s after it was powered on again.
    for (const Nsecs at : {3'030 * kMs, 5'000 * kMs, kGrace - 1}) {
        EXPECT_TRUE(check(&grace, kSwitch + at, kSwitch) == Verdict::Wait);
    }
}

TEST(GammaVsyncWatch, TogglesBeforeBroken) {
    Grace grace = start(kSwitch, true);
    EXPECT_TRUE(check(&grace, kSwitch + kGrace, kSwitch) == Verdict::Toggle);
    grace.toggledAt = kSwitch + kGrace;   // what SurfaceFlinger does when it toggles
    EXPECT_TRUE(check(&grace, kSwitch + kGrace + 1, kSwitch + kGrace) == Verdict::Wait);
    EXPECT_TRUE(check(&grace, kSwitch + kGrace + kStale - 1, kSwitch + kGrace) == Verdict::Wait);
    EXPECT_TRUE(check(&grace, kSwitch + kGrace + kStale, kSwitch + kGrace) == Verdict::Broken);
}

TEST(GammaVsyncWatch, FirstVsyncEndsTheGrace) {
    Grace grace = start(kSwitch, true);
    onVsync(grace, kSwitch + 2'501 * kMs, kSwitch + 2'500 * kMs);
    onVsync(grace, kSwitch + 2'518 * kMs, kSwitch + 2'517 * kMs);   // only the first counts
    EXPECT_EQ(grace.firstAt, kSwitch + 2'500 * kMs);
    EXPECT_EQ(grace.firstAt - grace.startedAt, 2'500 * kMs);   // the latency SurfaceFlinger logs
    const Nsecs last = kSwitch + 2'517 * kMs;
    // Then the plain rule: fine while vsync comes, broken 3 s after the last one.
    EXPECT_TRUE(check(&grace, last + 16 * kMs, last) == Verdict::Fine);
    EXPECT_TRUE(check(&grace, last + kStale, last) == Verdict::Broken);
}

TEST(GammaVsyncWatch, AVsyncAfterTheToggleEndsItToo) {
    Grace grace = start(kSwitch, false);
    grace.toggledAt = kSwitch + kGrace;
    onVsync(grace, kSwitch + kGrace + 900 * kMs, kSwitch + kGrace + 899 * kMs);
    EXPECT_TRUE(check(&grace, kSwitch + kGrace + kStale, kSwitch + kGrace + 900 * kMs) ==
                Verdict::Fine);
}

TEST(GammaVsyncWatch, AVsyncFromBeforeTheSwitchDoesNotEndIt) {
    Grace grace = start(kSwitch, true);
    // The old mode's last vsync, timestamped before the switch, comes 1 ms after it.
    onVsync(grace, kSwitch + 1 * kMs, kSwitch - 5 * kMs);
    EXPECT_EQ(grace.firstAt, 0);
    EXPECT_TRUE(check(&grace, kSwitch + kStale, kSwitch + 1 * kMs) == Verdict::Wait);
    onVsync(grace, kSwitch + 2'801 * kMs, kSwitch + 2'800 * kMs);   // the new mode's first
    EXPECT_EQ(grace.firstAt - grace.startedAt, 2'800 * kMs);
    Grace atSwitch = start(kSwitch, true);   // one timestamped at the switch itself counts
    onVsync(atSwitch, kSwitch + 1, kSwitch);
    EXPECT_EQ(atSwitch.firstAt, kSwitch);
}

TEST(GammaVsyncWatch, ATimestampOnAnotherClockCountsWhenItCame) {
    for (const Nsecs timestamp : {Nsecs{0}, kSwitch + 3'000 * kMs, kSwitch + 400 * kMs - kLate}) {
        Grace grace = start(kSwitch, true);
        onVsync(grace, kSwitch + 400 * kMs, timestamp);
        EXPECT_EQ(grace.firstAt, kSwitch + 400 * kMs);
    }
    EXPECT_EQ(kLate, 1'000 * kMs);
}
