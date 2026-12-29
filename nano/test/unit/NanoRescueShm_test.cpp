// The overlay's heartbeat shared with nano-rescue (NanoRescueShm.h, PLAN.md section 4.2): the writer
// and a separate read-only mapping of the same file see the same values.

#include <gtest/gtest.h>

#include <stdlib.h>
#include <unistd.h>

#include <string>

#include "NanoRescueShm.h"

using namespace android::nanorescue;

namespace {
std::string tempPath() {
    char tmpl[] = "/tmp/nano-hb-XXXXXX";
    const int fd = mkstemp(tmpl);
    if (fd >= 0) close(fd);
    unlink(tmpl);   // map() creates it
    return tmpl;
}
}  // namespace

TEST(RescueShm, WriterAndReaderShareTheBlock) {
    const std::string path = tempPath();
    OverlayHeartbeat* w = map(path.c_str(), true);
    ASSERT_TRUE(w != nullptr);
    writerInit(w, 4321);
    OverlayHeartbeat* r = map(path.c_str(), false);
    ASSERT_TRUE(r != nullptr);
    Snapshot s = read(*r);
    EXPECT_EQ(s.version, kVersion);
    EXPECT_EQ(s.pid, 4321u);
    EXPECT_TRUE(s.state == OverlayState::Hidden);
    EXPECT_EQ(s.gpuOpStartNs, 0u);

    setState(w, OverlayState::Shown);
    gpuBegin(w, 5000);
    s = read(*r);
    EXPECT_TRUE(s.state == OverlayState::Shown);
    EXPECT_EQ(s.gpuOpStartNs, 5000u);
    const uint64_t frames = s.frameSeq;
    gpuEnd(w, 6000, true);
    s = read(*r);
    EXPECT_EQ(s.gpuOpStartNs, 0u);
    EXPECT_EQ(s.frameSeq, frames + 1);
    EXPECT_EQ(s.lastFrameNs, 6000u);
    // A GPU section that ends without a frame (a park, a texture upload) adds none.
    gpuBegin(w, 7000);
    gpuEnd(w, 7100, false);
    EXPECT_EQ(read(*r).frameSeq, frames + 1);
    progress(w);
    progress(w);
    EXPECT_EQ(read(*r).progressSeq, 2u);
    setFlag(w, kFlagBuilding, true);
    EXPECT_EQ(read(*r).flags & kFlagBuilding, kFlagBuilding);
    setFlag(w, kFlagBuilding, false);
    EXPECT_EQ(read(*r).flags & kFlagBuilding, 0u);
    setFlag(w, kFlagBuilding | kFlagRaising, true);
    gpuBegin(w, 1000);
    gpuEnd(w, 2000, false);   // a GPU section without a frame keeps them
    EXPECT_EQ(read(*r).flags, kFlagBuilding | kFlagRaising);
    const uint64_t framesBefore = read(*r).frameSeq;
    gpuEnd(w, 3000, true);    // the first presented frame clears them, and is counted
    EXPECT_EQ(read(*r).flags & (kFlagBuilding | kFlagRaising), 0u);
    EXPECT_EQ(read(*r).frameSeq, framesBefore + 1);
    // A display change under way: the newest mark wins; a zero clock still marks.
    EXPECT_EQ(read(*r).displayChangeNs, 0u);
    markDisplayChange(w, 9000);
    EXPECT_EQ(read(*r).displayChangeNs, 9000u);
    markDisplayChange(w, 0);
    EXPECT_NE(read(*r).displayChangeNs, 0u);
    writerInit(w, 4322);   // a new overlay process starts with none
    EXPECT_EQ(read(*r).displayChangeNs, 0u);
    unmap(r);
    unmap(w);
    unlink(path.c_str());
}

TEST(RescueShm, AZeroClockStillMarksASection) {
    const std::string path = tempPath();
    OverlayHeartbeat* w = map(path.c_str(), true);
    ASSERT_TRUE(w != nullptr);
    gpuBegin(w, 0);
    EXPECT_NE(read(*w).gpuOpStartNs, 0u);
    unmap(w);
    unlink(path.c_str());
}

TEST(RescueShm, AReaderNeedsAnExistingSizedFile) {
    EXPECT_TRUE(map("/nonexistent/dir/hb", false) == nullptr);
    const std::string path = tempPath();
    // An empty file (the writer never sized it) is refused.
    FILE* f = fopen(path.c_str(), "w");
    ASSERT_TRUE(f != nullptr);
    fclose(f);
    EXPECT_TRUE(map(path.c_str(), false) == nullptr);
    // The writer sizes it; an existing larger file is kept.
    OverlayHeartbeat* w = map(path.c_str(), true);
    ASSERT_TRUE(w != nullptr);
    OverlayHeartbeat* r = map(path.c_str(), false);
    EXPECT_TRUE(r != nullptr);
    unmap(r);
    unmap(w);
    unlink(path.c_str());
}

namespace {
uint64_t sFakeNow = 0;
uint64_t fakeNow() { return sFakeNow; }
}  // namespace

TEST(RescueShm, ABuildOnAFramePausesTheFramesGpuSection) {
    // The XMB built on a frame (a catch-up after a button-map raise): its seconds of CPU are not a
    // GL call stuck for 750 ms. The section is closed for the build, Building set, both restored.
    OverlayHeartbeat hb{};
    gpuBegin(&hb, 1000);
    {
        sFakeNow = 5000;
        BuildScope build(&hb, fakeNow);
        EXPECT_EQ(hb.gpuOpStartNs.load(), 0u);
        EXPECT_TRUE(hb.flags.load() & kFlagBuilding);
    }
    EXPECT_EQ(hb.gpuOpStartNs.load(), 5000u);   // reopened when the build ended, not at 1000
    EXPECT_FALSE(hb.flags.load() & kFlagBuilding);
    // Outside a section it opens none; an outer Building stays set.
    gpuEnd(&hb, 6000, false);
    setFlag(&hb, kFlagBuilding, true);
    { BuildScope build(&hb, fakeNow); }
    EXPECT_EQ(hb.gpuOpStartNs.load(), 0u);
    EXPECT_TRUE(hb.flags.load() & kFlagBuilding);
    { BuildScope none(nullptr, fakeNow); }
}

TEST(RescueShm, AnUploadInsideAFrameLeavesTheFramesSectionOpen) {
    OverlayHeartbeat hb{};
    gpuBegin(&hb, 1000);
    {
        GpuSub uploads(&hb, 2000);
        uploads.end(3000);
    }
    EXPECT_EQ(hb.gpuOpStartNs.load(), 1000u);   // still the frame's, still watched
    gpuEnd(&hb, 4000, false);
    {
        GpuSub uploads(&hb, 5000);
        EXPECT_EQ(hb.gpuOpStartNs.load(), 5000u);   // alone: its own section
        uploads.end(6000);
    }
    EXPECT_EQ(hb.gpuOpStartNs.load(), 0u);
}

TEST(RescueShm, ALoadInsideAPictureDrawnUnseenIsNoStuckGpu) {
    // The rehearsal's part is a GPU section and no build (NanoMenuOverlay.cpp's overlayAheadTick); the wave's
    // files read inside a section, its own or a frame's, are a build for as long as the reading takes.
    OverlayHeartbeat hb{};
    BuildScope notThis(nullptr, fakeNow);
    GpuSub unseen(&hb, 1000);
    EXPECT_EQ(hb.gpuOpStartNs.load(), 1000u);
    EXPECT_FALSE(hb.flags.load() & kFlagBuilding);
    {
        sFakeNow = 7000;
        BuildScope load(&hb, fakeNow);
        EXPECT_EQ(hb.gpuOpStartNs.load(), 0u);
        EXPECT_TRUE(hb.flags.load() & kFlagBuilding);
    }
    EXPECT_EQ(hb.gpuOpStartNs.load(), 7000u);
    EXPECT_FALSE(hb.flags.load() & kFlagBuilding);
    unseen.end(8000);
    EXPECT_EQ(hb.gpuOpStartNs.load(), 0u);
}

TEST(RescueShm, AnOverlayThatEndsUpAsTheHomeLeavesNoHomeBehind) {
    // The DRM hand-off to a native game and a stop end the overlay without a hide.
    OverlayHeartbeat hb{};
    writerInit(&hb, 1234);
    setState(&hb, OverlayState::Shown);
    setFlag(&hb, kFlagLauncher | kFlagRaising, true);
    gpuBegin(&hb, 1000);
    ASSERT_TRUE(shownAsHome(read(hb)));
    writerGone(&hb);
    const Snapshot s = read(hb);
    EXPECT_FALSE(shownAsHome(s));
    EXPECT_TRUE(s.state == OverlayState::Hidden);
    EXPECT_EQ(s.flags, 0u);
    EXPECT_EQ(s.gpuOpStartNs, 0u);
}

TEST(RescueShm, TheUiOnThePanelCountsOnlyWhileTheOverlayIsUp) {
    OverlayHeartbeat hb{};
    writerInit(&hb, 1234);
    setFlag(&hb, kFlagUiOnPanel, true);
    EXPECT_FALSE(uiOnPanel(read(hb)));   // parked behind the game: off the panel
    setState(&hb, OverlayState::Raising);
    EXPECT_TRUE(uiOnPanel(read(hb)));
    setState(&hb, OverlayState::Shown);
    EXPECT_TRUE(uiOnPanel(read(hb)));
    setFlag(&hb, kFlagUiOnPanel, false);
    EXPECT_FALSE(uiOnPanel(read(hb)));
    setFlag(&hb, kFlagUiOnPanel, true);
    writerGone(&hb);
    EXPECT_FALSE(uiOnPanel(read(hb)));
}
