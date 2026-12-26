// When the CPU Quick Menu takes over from the overlay (NanoGpuStall.h, PLAN.md section 4.3): a GPU
// wedged by a game must never leave the user without a Quick Menu, and a healthy overlay must never
// be replaced.

#include <gtest/gtest.h>

#include "NanoGpuStall.h"

using namespace android::nanostall;
using android::nanorescue::OverlayState;
using android::nanorescue::Snapshot;
using android::nanorescue::kFlagBuilding;
using android::nanorescue::kFlagRaising;

namespace {
constexpr int64_t kMsNs = 1000000;

Snapshot hidden() {
    Snapshot s;
    s.pid = 1234;
    s.state = OverlayState::Hidden;
    s.frameSeq = 100;
    s.progressSeq = 5000;
    return s;
}

Env shownEnv() {
    Env e;
    e.showOverlay = true;
    return e;
}
}  // namespace

TEST(GpuStall, AHealthySummonIsLeftToTheOverlay) {
    Detector d;
    Snapshot hb = hidden();
    Env e = shownEnv();
    EXPECT_TRUE(d.onSummon(0, kSummonQuickMenu, hb, e) == Verdict::None);
    // The overlay draws its first frame at 120 ms.
    hb.state = OverlayState::Shown;
    hb.frameSeq++;
    EXPECT_TRUE(d.tick(120, hb, e) == Verdict::None);
    // And keeps drawing: frames come and go, no GPU section lasts.
    for (int64_t t = 170; t < 10000; t += 50) {
        hb.gpuOpStartNs = (uint64_t)t * kMsNs;
        hb.frameSeq++;
        EXPECT_TRUE(d.tick(t + 16, hb, e) == Verdict::None);
        hb.gpuOpStartNs = 0;
    }
    EXPECT_TRUE(d.latched() == Verdict::None);
}

TEST(GpuStall, ASummonWithNoFrameIn800MsIsAStall) {
    Detector d;
    Snapshot hb = hidden();
    Env e = shownEnv();
    d.onSummon(1000, kSummonQuickMenu, hb, e);
    EXPECT_TRUE(d.tick(1500, hb, e) == Verdict::None);
    EXPECT_TRUE(d.tick(1800, hb, e) == Verdict::None);   // exactly 800 ms: not yet
    EXPECT_TRUE(d.tick(1801, hb, e) == Verdict::Stall);
    EXPECT_TRUE(d.latched() == Verdict::Stall);
}

TEST(GpuStall, AFrameAt790MsAnswersTheSummon) {
    Detector d;
    Snapshot hb = hidden();
    Env e = shownEnv();
    d.onSummon(0, kSummonQuickMenu, hb, e);
    hb.frameSeq++;
    EXPECT_TRUE(d.tick(790, hb, e) == Verdict::None);
    // Then no more frames (the menu is static and idle-paced): still fine, no GPU section stuck.
    EXPECT_TRUE(d.tick(5000, hb, e) == Verdict::None);
}

TEST(GpuStall, AGpuSectionStuckPast750MsIsAStall) {
    // The overlay was up and drawing, then the game wedged the GPU mid-frame.
    Detector d;
    Snapshot hb = hidden();
    hb.state = OverlayState::Shown;
    Env e = shownEnv();
    hb.gpuOpStartNs = 10000 * kMsNs;
    EXPECT_TRUE(d.tick(10700, hb, e) == Verdict::None);
    EXPECT_TRUE(d.tick(10750, hb, e) == Verdict::None);
    EXPECT_TRUE(d.tick(10751, hb, e) == Verdict::Stall);
}

TEST(GpuStall, AStuckGpuSectionWhileHiddenIsNotWatched) {
    // Parked behind the app (show_overlay=0): the overlay draws nothing anyone waits for.
    Detector d;
    Snapshot hb = hidden();
    hb.gpuOpStartNs = 1 * kMsNs;
    Env e;
    EXPECT_TRUE(d.tick(60000, hb, e) == Verdict::None);
}

TEST(GpuStall, ASlowFirstRaiseBuildingTheXmbIsNotAStall) {
    // The first raise over an app builds the XMB on the CPU (seconds): the loop moves, no GPU section.
    Detector d;
    Snapshot hb = hidden();
    hb.state = OverlayState::Raising;
    hb.flags = kFlagBuilding;
    Env e = shownEnv();
    d.onSummon(0, kSummonQuickMenu, hb, e);
    for (int64_t t = 50; t <= 4000; t += 50) {
        hb.progressSeq++;
        EXPECT_TRUE(d.tick(t, hb, e) == Verdict::None);
    }
    hb.flags = 0;
    hb.state = OverlayState::Shown;
    hb.frameSeq++;
    EXPECT_TRUE(d.tick(4050, hb, e) == Verdict::None);
    EXPECT_TRUE(d.latched() == Verdict::None);
}

TEST(GpuStall, ABuildPastItsCapIsAStall) {
    Detector d;
    Snapshot hb = hidden();
    hb.flags = kFlagBuilding;
    Env e = shownEnv();
    d.onSummon(0, kSummonQuickMenu, hb, e);
    Verdict v = Verdict::None;
    int64_t t = 50;
    for (; t <= 7000 && v == Verdict::None; t += 50) {
        hb.progressSeq++;
        v = d.tick(t, hb, e);
    }
    EXPECT_TRUE(v == Verdict::Stall);
    EXPECT_GT(t, kBuildCapMs);
}

TEST(GpuStall, ABuildIsGivenItsCapEvenWithoutLoopProgress) {
    // The first raise's menu build runs inside one call (no loop iteration, no frame): it is CPU work
    // with no GPU section open, so it gets the build cap, not the 800 ms.
    Detector d;
    Snapshot hb = hidden();
    hb.flags = kFlagBuilding;
    Env e = shownEnv();
    d.onSummon(0, kSummonQuickMenu, hb, e);
    EXPECT_TRUE(d.tick(901, hb, e) == Verdict::None);
    EXPECT_TRUE(d.tick(kBuildCapMs, hb, e) == Verdict::None);
    EXPECT_TRUE(d.tick(kBuildCapMs + 1, hb, e) == Verdict::Stall);
}

TEST(GpuStall, ARaiseWithItsGpuUploadsOpenIsNotAStallWhileItIsUnderWay) {
    // A healthy raise on the Cube with its GPU working set dropped: the GPU uploads (a short GPU
    // section), a long CPU category rebuild, the wave build, then the first frame (1.1 to 1.6 s).
    Detector d;
    Snapshot hb = hidden();
    hb.state = OverlayState::Raising;
    hb.flags = kFlagRaising;
    Env e = shownEnv();
    d.onSummon(0, kSummonQuickMenu, hb, e);
    for (int64_t t = 50; t <= 1700; t += 50) {
        hb.progressSeq++;
        hb.gpuOpStartNs = (t >= 40 && t < 140) ? (uint64_t)t * kMsNs : 0;   // one short GPU section
        EXPECT_TRUE(d.tick(t, hb, e) == Verdict::None);
    }
    hb.gpuOpStartNs = 0;
    hb.flags = 0;
    hb.state = OverlayState::Shown;
    hb.frameSeq++;
    EXPECT_TRUE(d.tick(1750, hb, e) == Verdict::None);
    EXPECT_TRUE(d.latched() == Verdict::None);
}

TEST(GpuStall, ARaisePastItsCapIsAStall) {
    // A raise that blocks outside the GPU (a stuck card while the lists reload) gets 3 s, not the
    // first build's 6 s.
    Detector d;
    Snapshot hb = hidden();
    hb.state = OverlayState::Raising;
    hb.flags = kFlagRaising;
    Env e = shownEnv();
    d.onSummon(0, kSummonQuickMenu, hb, e);
    EXPECT_TRUE(d.tick(kRaiseCapMs, hb, e) == Verdict::None);
    EXPECT_TRUE(d.tick(kRaiseCapMs + 1, hb, e) == Verdict::Stall);
}

TEST(GpuStall, ALongBuildInARaiseLeavesTimeForTheFirstFrame) {
    // The first raise's XMB build takes 4 s, past the raise cap: once it ends the first frame still
    // gets 800 ms (the 2 ms race that opened the CPU menu on healthy raises in test 46), no more.
    Detector d;
    Snapshot hb = hidden();
    hb.state = OverlayState::Raising;
    hb.flags = kFlagRaising | kFlagBuilding;
    Env e = shownEnv();
    d.onSummon(0, kSummonQuickMenu, hb, e);
    for (int64_t t = 50; t <= 4000; t += 50) EXPECT_TRUE(d.tick(t, hb, e) == Verdict::None);
    hb.flags = kFlagRaising;   // built; the first frame is being drawn
    EXPECT_TRUE(d.tick(4002, hb, e) == Verdict::None);
    EXPECT_TRUE(d.tick(4800, hb, e) == Verdict::None);
    EXPECT_TRUE(d.tick(4801, hb, e) == Verdict::Stall);
}

TEST(GpuStall, AShortBuildEarlyInARaiseKeepsTheRaiseCap) {
    // The wave scene's build early in a raise: after it, the raise cap still applies from the summon.
    Detector d;
    Snapshot hb = hidden();
    hb.state = OverlayState::Raising;
    hb.flags = kFlagRaising | kFlagBuilding;
    Env e = shownEnv();
    d.onSummon(0, kSummonQuickMenu, hb, e);
    EXPECT_TRUE(d.tick(300, hb, e) == Verdict::None);
    hb.flags = kFlagRaising;
    EXPECT_TRUE(d.tick(2000, hb, e) == Verdict::None);
    EXPECT_TRUE(d.tick(kRaiseCapMs + 1, hb, e) == Verdict::Stall);
}

TEST(GpuStall, ABuildWithAGpuSectionStuckIsAStall) {
    Detector d;
    Snapshot hb = hidden();
    hb.flags = kFlagBuilding;
    Env e = shownEnv();
    d.onSummon(0, kSummonQuickMenu, hb, e);
    hb.gpuOpStartNs = 100 * kMsNs;
    hb.progressSeq++;
    EXPECT_TRUE(d.tick(200, hb, e) == Verdict::None);
    EXPECT_TRUE(d.tick(851, hb, e) == Verdict::Stall);   // the GPU section, 751 ms
}

TEST(GpuStall, AnOverlayThatCannotDrawIsTakenOverAtOnce) {
    Detector d;
    Snapshot hb = hidden();
    hb.state = OverlayState::GpuUnavailable;
    Env e = shownEnv();
    EXPECT_TRUE(d.onSummon(0, kSummonQuickMenu, hb, e) == Verdict::GpuUnavailable);
}

TEST(GpuStall, ADeadOverlayIsTakenOverAtOnce) {
    Detector d;
    Snapshot hb = hidden();
    Env e = shownEnv();
    e.overlayAlive = false;
    EXPECT_TRUE(d.onSummon(0, kSummonQuickMenu, hb, e) == Verdict::OverlayDead);
    // And it dying while up.
    Detector d2;
    Env e2 = shownEnv();
    EXPECT_TRUE(d2.onSummon(0, kSummonQuickMenu, hb, e2) == Verdict::None);
    e2.overlayAlive = false;
    EXPECT_TRUE(d2.tick(100, hb, e2) == Verdict::OverlayDead);
}

TEST(GpuStall, TheSettingTakesQuickMenuSummonsAtOnce) {
    Detector d;
    Snapshot hb = hidden();
    Env e = shownEnv();
    e.forced = true;
    EXPECT_TRUE(d.onSummon(0, kSummonQuickMenu, hb, e) == Verdict::Forced);
    // The Applications view and the controller view stay with the overlay.
    for (int summon : {2, kSummonButtonMap, 0}) {
        Detector d2;
        EXPECT_TRUE(d2.onSummon(0, summon, hb, e) == Verdict::None);
    }
}

TEST(GpuStall, NeverWithTheScreenOffOrDuringSetup) {
    Snapshot hb = hidden();
    hb.state = OverlayState::GpuUnavailable;
    hb.gpuOpStartNs = 1;
    for (int which = 0; which < 2; which++) {
        Detector d;
        Env e = shownEnv();
        e.forced = true;
        e.overlayAlive = false;
        if (which == 0) e.screenOn = false;
        else e.setupActive = true;
        EXPECT_TRUE(d.onSummon(0, kSummonQuickMenu, hb, e) == Verdict::None);
        EXPECT_TRUE(d.tick(60000, hb, e) == Verdict::None);
    }
}

TEST(GpuStall, TheFunctionButtonHeldWithSystemServerStuckOpensIt) {
    Detector d;
    Snapshot hb = hidden();
    Env e;
    e.functionHeldMs = 1999;
    e.systemStuck = true;
    EXPECT_TRUE(d.armed(e));
    EXPECT_TRUE(d.tick(1999, hb, e) == Verdict::None);
    e.functionHeldMs = 2000;
    EXPECT_TRUE(d.tick(2000, hb, e) == Verdict::HoldNoSummon);
}

TEST(GpuStall, AHoldAHealthySystemAnswersNeverOpensIt) {
    // system_server answers the ping: the hold is its (Quick Menu on release, Home after 3 s).
    Detector d;
    Snapshot hb = hidden();
    Env e;
    e.functionHeldMs = 5000;
    EXPECT_TRUE(d.tick(5000, hb, e) == Verdict::None);
    // A summon came during the hold.
    e.systemStuck = true;
    e.summonDuringHold = true;
    EXPECT_TRUE(d.tick(5000, hb, e) == Verdict::None);
    // The overlay is already up.
    e.summonDuringHold = false;
    e.showOverlay = true;
    hb.frameSeq++;
    EXPECT_TRUE(d.tick(5000, hb, e) == Verdict::None);
}

TEST(GpuStall, OnceTakenOverItStaysUntilClosed) {
    Detector d;
    Snapshot hb = hidden();
    Env e = shownEnv();
    d.onSummon(0, kSummonQuickMenu, hb, e);
    EXPECT_TRUE(d.tick(900, hb, e) == Verdict::Stall);
    EXPECT_FALSE(d.armed(e));
    // The overlay recovers underneath: the CPU menu is not swapped away, and no second verdict fires.
    hb.frameSeq += 10;
    EXPECT_TRUE(d.tick(1000, hb, e) == Verdict::None);
    EXPECT_TRUE(d.onSummon(1100, kSummonQuickMenu, hb, e) == Verdict::None);
    EXPECT_TRUE(d.latched() == Verdict::Stall);
    d.release();
    EXPECT_TRUE(d.latched() == Verdict::None);
    EXPECT_TRUE(d.onSummon(2000, kSummonQuickMenu, hb, e) == Verdict::None);
    EXPECT_TRUE(d.tick(2900, hb, e) == Verdict::Stall);
}

TEST(GpuStall, ASummonThatGoesAwayStopsBeingWatched) {
    Detector d;
    Snapshot hb = hidden();
    Env e = shownEnv();
    d.onSummon(0, kSummonQuickMenu, hb, e);
    d.onSummonCleared();
    Env hiddenEnv;
    EXPECT_FALSE(d.armed(hiddenEnv));
    EXPECT_TRUE(d.tick(5000, hb, hiddenEnv) == Verdict::None);
}

TEST(GpuStall, TheControllerViewSummonIsRemembered) {
    Detector d;
    Snapshot hb = hidden();
    Env e = shownEnv();
    d.onSummon(0, kSummonButtonMap, hb, e);
    EXPECT_TRUE(d.tick(900, hb, e) == Verdict::Stall);
    EXPECT_EQ(d.summonCode(), kSummonButtonMap);
    // Closed, and later a frame gets stuck at the home, with no summon: not for the controller view.
    d.release();
    hb.gpuOpStartNs = 20000 * kMsNs;
    EXPECT_TRUE(d.tick(20751, hb, e) == Verdict::Stall);
    EXPECT_EQ(d.summonCode(), 0);
}

TEST(GpuStall, AFrameThatWaitsOnAMonitorConnectingIsNotAStall) {
    // Test 47: the overlay up, a monitor connects; its DisplayPort link trains and the panel's frame
    // waits 1.5 s. The overlay marked the dock's change before the frame: a pause, not a stall.
    Detector d;
    Snapshot hb = hidden();
    hb.state = OverlayState::Shown;
    Env e = shownEnv();
    e.displayChangeMs = 44000;
    hb.gpuOpStartNs = 44100 * kMsNs;
    for (int64_t t = 44150; t <= 45700; t += 50) EXPECT_TRUE(d.tick(t, hb, e) == Verdict::None);
    hb.gpuOpStartNs = 0;
    hb.frameSeq++;
    EXPECT_TRUE(d.tick(45750, hb, e) == Verdict::None);
    EXPECT_TRUE(d.latched() == Verdict::None);
}

TEST(GpuStall, AGpuLockDuringAMonitorConnectIsStillCaught) {
    // The display change gives the section kDisplayChangeCapMs from its own start, however long the
    // marks go on.
    Detector d;
    Snapshot hb = hidden();
    hb.state = OverlayState::Shown;
    Env e = shownEnv();
    hb.gpuOpStartNs = 10000 * kMsNs;
    for (int64_t t = 10050; t <= 10000 + kDisplayChangeCapMs; t += 50) {
        e.displayChangeMs = t;   // still marking
        EXPECT_TRUE(d.tick(t, hb, e) == Verdict::None);
    }
    EXPECT_TRUE(d.tick(10000 + kDisplayChangeCapMs + 1, hb, e) == Verdict::Stall);
}

TEST(GpuStall, AChangeSeenDuringTheSectionCounts) {
    // nano-rescue saw the displays change after the frame began (SurfaceFlinger added the monitor).
    Detector d;
    Snapshot hb = hidden();
    hb.state = OverlayState::Shown;
    Env e = shownEnv();
    hb.gpuOpStartNs = 20000 * kMsNs;
    e.displayChangeMs = 20600;
    EXPECT_TRUE(d.tick(20800, hb, e) == Verdict::None);
    EXPECT_TRUE(d.tick(24000, hb, e) == Verdict::None);
}

TEST(GpuStall, AnOldDisplayChangeGivesNoGrace) {
    // A section that began past the window after the last mark is watched as usual.
    Detector d;
    Snapshot hb = hidden();
    hb.state = OverlayState::Shown;
    Env e = shownEnv();
    e.displayChangeMs = 30000;
    hb.gpuOpStartNs = (30000 + kDisplayChangeWindowMs + 1) * kMsNs;
    const int64_t start = 30000 + kDisplayChangeWindowMs + 1;
    EXPECT_TRUE(d.tick(start + kGpuOpMs, hb, e) == Verdict::None);
    EXPECT_TRUE(d.tick(start + kGpuOpMs + 1, hb, e) == Verdict::Stall);
}

TEST(GpuStall, ASummonDuringADisplayChangeWaitsLongerForItsFrame) {
    // Summoned as the overlay moves to the monitor and rebuilds its surface: the first frame comes
    // on the new display 2 s later.
    Detector d;
    Snapshot hb = hidden();
    Env e = shownEnv();
    e.displayChangeMs = 1000;
    d.onSummon(1200, kSummonQuickMenu, hb, e);
    EXPECT_TRUE(d.tick(2100, hb, e) == Verdict::None);
    EXPECT_TRUE(d.tick(3100, hb, e) == Verdict::None);
    hb.frameSeq++;
    EXPECT_TRUE(d.tick(3200, hb, e) == Verdict::None);
    EXPECT_TRUE(d.latched() == Verdict::None);
}

TEST(GpuStall, ASummonDuringADisplayChangeWithNoFrameStillStalls) {
    Detector d;
    Snapshot hb = hidden();
    Env e = shownEnv();
    e.displayChangeMs = 1000;
    d.onSummon(1200, kSummonQuickMenu, hb, e);
    EXPECT_TRUE(d.tick(1200 + kDisplayChangeCapMs, hb, e) == Verdict::None);
    EXPECT_TRUE(d.tick(1200 + kDisplayChangeCapMs + 1, hb, e) == Verdict::Stall);
}

TEST(GpuStall, ARaiseWhoseGpuUploadsNeverReturnIsAStallAt750Ms) {
    // The game wedged the GPU and the function button is pressed: the raise's first GL call blocks. The
    // raise cap (3 s) is for work outside the GPU.
    Detector d;
    Snapshot hb = hidden();
    hb.state = OverlayState::Raising;
    hb.flags = kFlagRaising;
    Env e = shownEnv();
    d.onSummon(0, kSummonQuickMenu, hb, e);
    hb.gpuOpStartNs = 100 * kMsNs;
    EXPECT_TRUE(d.tick(850, hb, e) == Verdict::None);
    EXPECT_TRUE(d.tick(851, hb, e) == Verdict::Stall);
}

TEST(GpuStall, ARaiseDuringADisplayChangeGetsTheLongerOfTheTwoCaps) {
    // The Quick Menu raised as a monitor connects: past the raise's 3 s, within the change's 5 s.
    Detector d;
    Snapshot hb = hidden();
    hb.state = OverlayState::Raising;
    hb.flags = kFlagRaising;
    Env e = shownEnv();
    e.displayChangeMs = 1000;
    d.onSummon(1200, kSummonQuickMenu, hb, e);
    EXPECT_TRUE(d.tick(1200 + kRaiseCapMs + 1, hb, e) == Verdict::None);
    EXPECT_TRUE(d.tick(1200 + kDisplayChangeCapMs, hb, e) == Verdict::None);
    EXPECT_TRUE(d.tick(1200 + kDisplayChangeCapMs + 1, hb, e) == Verdict::Stall);
}

TEST(GpuStall, AnOverlayThatDiesAfterItAnsweredIsTakenOver) {
    // The menu came up, then the overlay crashed: no summon waits any more, and no GPU section is open.
    Detector d;
    Snapshot hb = hidden();
    Env e = shownEnv();
    d.onSummon(0, kSummonQuickMenu, hb, e);
    hb.state = OverlayState::Shown;
    hb.frameSeq++;
    EXPECT_TRUE(d.tick(100, hb, e) == Verdict::None);
    e.overlayAlive = false;
    EXPECT_TRUE(d.tick(5000, hb, e) == Verdict::OverlayDead);
}
