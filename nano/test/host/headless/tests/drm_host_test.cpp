/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// DrmHost.cpp (nano-headless' NanoMenuDrm.cpp) through the fake display's binding to it: the panel's
// flip keys, read for the panel and cleared for a monitor (HostDrm::readPanelFlips), and the matrix
// the overlay's canvas takes from them (nanoSetCanvasTurn; PARITY.md PA-220). What decides both is
// shared with NanoMenuDrm.cpp (NanoCanvasTurn.h).

#include <memory>
#include <string>

#include <cutils/properties.h>
#include <gtest/gtest.h>
#include <nanocompat/nanocompat.h>

#include "NanoMenuDrm.h"
#include "headless_test_util.h"
#include "platform/host/FakeDisplay.h"
#include "platform/host/HostControl.h"

using headless_test::TmpDir;

namespace {

constexpr char kFlipH[] = "persist.gammaos.nano.drm_flip_h";
constexpr char kFlipV[] = "persist.gammaos.nano.drm_flip_v";

class DrmHost : public ::testing::Test {
 protected:
    void SetUp() override {
        nanocompat::InitOptions o;
        o.persistFile = dir / "persist.props";
        o.runDir = dir / "run";
        o.watch = false;
        std::string err;
        ASSERT_TRUE(nanocompat::init(o, &err)) << err;
        reset(false, false);
    }
    void TearDown() override { reset(false, false); }

    // A fresh overlay process's state (no scanout of its own), with the flips given.
    static void reset(bool flipH, bool flipV) {
        android::nanoSetCanvasTurn(0, 0, 0, 0);   // no turn left over
        android::sDrmActive = false;
        android::sDrmRotationDeg = 0;
        android::sDrmFlipH = flipH;
        android::sDrmFlipV = flipV;
        android::sDrmGlRotation = false;
        android::sDrmRotMat[0] = 1.0f;
        android::sDrmRotMat[1] = 0.0f;
        android::sDrmRotMat[2] = 0.0f;
        android::sDrmRotMat[3] = 1.0f;
    }
    // The stub has no current context, so drmStop() leaves the slots it would free.
    static void noSlots() {
        for (int i = 0; i < android::AHB_RING_DEPTH; i++) {
            android::sAhbRingPrimary[i] = {};
            android::sAhbRingSecondary[i] = {};
        }
    }
    static void expectMatrix(float a, float b, float c, float d) {
        EXPECT_FLOAT_EQ(android::sDrmRotMat[0], a);
        EXPECT_FLOAT_EQ(android::sDrmRotMat[1], b);
        EXPECT_FLOAT_EQ(android::sDrmRotMat[2], c);
        EXPECT_FLOAT_EQ(android::sDrmRotMat[3], d);
    }

    TmpDir dir;
};

}  // namespace

TEST_F(DrmHost, AHorizontalFlipAloneMirrorsTheCanvas) {
    reset(true, false);
    android::nanoSetCanvasTurn(0, 0, 640, 480);
    expectMatrix(-1.0f, 0.0f, 0.0f, 1.0f);
    EXPECT_TRUE(android::sDrmGlRotation);          // the matrix path, which the scissors follow too
    EXPECT_EQ(android::nanoTargetTurnDeg(), 0);    // a mirror is not a turn: layout and touch stay
    EXPECT_FALSE(android::nanoTargetTurned());
}

TEST_F(DrmHost, AVerticalFlipAloneTurnsTheCanvasOver) {
    reset(false, true);
    android::nanoSetCanvasTurn(0, 0, 640, 480);
    expectMatrix(1.0f, 0.0f, 0.0f, -1.0f);
    EXPECT_TRUE(android::sDrmGlRotation);
}

TEST_F(DrmHost, NeitherTurnNorFlipLeavesTheIdentity) {
    android::nanoSetCanvasTurn(0, 0, 640, 480);
    expectMatrix(1.0f, 0.0f, 0.0f, 1.0f);
    EXPECT_FALSE(android::sDrmGlRotation);
}

// The overlay turned by the Screen Orientation row (CU-GROUP-W40-7): the matrix, the turns touch and the
// layout read, and the effects' half turn.
TEST_F(DrmHost, TheCanvasOfALandscapePanelShownPortrait) {
    android::nanoSetCanvasTurn(0, 270, 1280, 720);
    expectMatrix(0.0f, 1.0f, -1.0f, 0.0f);
    EXPECT_TRUE(android::sDrmGlRotation);
    EXPECT_TRUE(android::nanoCanvasOwn());
    EXPECT_TRUE(android::nanoTargetTurned());
    EXPECT_EQ(android::nanoTargetTurnDeg(), 270);
    EXPECT_EQ(android::nanoTargetHomeTurnDeg(), 270);
    EXPECT_FALSE(android::nanoTargetEffectHalfTurn());
    android::nanoSetCanvasTurn(0, 90, 1280, 720);
    EXPECT_TRUE(android::nanoTargetEffectHalfTurn());
}

TEST_F(DrmHost, ThePortraitPanelsTurnUndoneByTheRowIsStillDrawnThroughAMatrix) {
    android::nanoSetCanvasTurn(90, 270, 480, 640);
    expectMatrix(1.0f, 0.0f, 0.0f, -1.0f);   // the home's identity there, less the scanout y-flip
    EXPECT_TRUE(android::sDrmGlRotation);
    EXPECT_TRUE(android::nanoTargetTurned());
    EXPECT_EQ(android::nanoTargetTurnDeg(), 0);         // laid out as it lies
    EXPECT_EQ(android::nanoTargetHomeTurnDeg(), 270);   // and the row's part is still told apart
}

TEST_F(DrmHost, NoCanvasIsNoneOfNanosOwn) {
    EXPECT_FALSE(android::nanoCanvasOwn());   // the firmware's overlay: SurfaceFlinger's layer
    android::nanoSetCanvasTurn(0, 0, 640, 480);
    EXPECT_TRUE(android::nanoCanvasOwn());
    EXPECT_EQ(android::nanoTargetHomeTurnDeg(), 0);
    EXPECT_FALSE(android::nanoTargetTurned());
}

TEST_F(DrmHost, TheHomeOnItsOwnPanelKeepsItsMatrix) {
    reset(true, true);
    android::sDrmActive = true;   // the DRM-direct home: its install matrix has the flips already
    android::nanoSetCanvasTurn(0, 0, 640, 480);
    expectMatrix(1.0f, 0.0f, 0.0f, 1.0f);
    EXPECT_FALSE(android::sDrmGlRotation);
}

TEST_F(DrmHost, TheFirstFrameCompletesTheBoot) {
    // As Linux's control keys publish it: without it no ROM is scanned and no game starts.
    ASSERT_EQ(property_get_int32("sys.boot_completed", 0), 0);
    android::drmEarlySplash();
    EXPECT_EQ(property_get_int32("sys.gammaos.nano.drm_active", 0), 1);
    EXPECT_EQ(property_get_int32("sys.boot_completed", 0), 1);
    android::drmReleaseEarly();
}

TEST_F(DrmHost, ThePanelsFlipKeysAreReadAndAMonitorClearsThem) {
    ASSERT_EQ(property_set(kFlipH, "1"), 0);
    ASSERT_EQ(property_set(kFlipV, "true"), 0);
    std::unique_ptr<nanohost::HostDrm> drm = nanohost::createHostDrm();
    ASSERT_TRUE(drm != nullptr);
    drm->readPanelFlips(true);
    EXPECT_TRUE(android::sDrmFlipH);
    EXPECT_TRUE(android::sDrmFlipV);
    drm->readPanelFlips(false);   // the keys are the panel's: a monitor is never flipped
    EXPECT_FALSE(android::sDrmFlipH);
    EXPECT_FALSE(android::sDrmFlipV);
    android::nanoSetCanvasTurn(0, 0, 1920, 1080);
    EXPECT_FALSE(android::sDrmGlRotation);
    // One key off, the other on: each is its own.
    ASSERT_EQ(property_set(kFlipH, "0"), 0);
    drm->readPanelFlips(true);
    EXPECT_FALSE(android::sDrmFlipH);
    EXPECT_TRUE(android::sDrmFlipV);
}

TEST_F(DrmHost, AFlipWithoutARingIsNoPresent) {
    // The device shows nothing then, so a scenario must not count a frame.
    android::drmEarlySplash();
    ASSERT_TRUE(android::sDrmActive);
    const uint64_t before = nanohost::presentCount();
    android::drmFlipAll();
    android::drmFlipRingSlot(1);
    EXPECT_EQ(nanohost::presentCount(), before);
    android::drmSetupZeroCopy(EGL_NO_DISPLAY);
    ASSERT_TRUE(android::sDrmZeroCopy);
    android::drmFlipAll();
    EXPECT_EQ(nanohost::presentCount(), before + 1);
    android::drmStop();
    android::drmFlipAll();
    EXPECT_EQ(nanohost::presentCount(), before + 1);
}

TEST_F(DrmHost, TheFirstSetupMayLeaveTheRingsOtherSlotsForAfterThePicture) {
    nanohost::DisplayConfig two;
    two.count = 2;
    two.pace = false;
    nanohost::setDisplayConfig(two);
    noSlots();
    android::drmEarlySplash();
    ASSERT_FALSE(android::sDrmPlatformLateRing);   // the firmware's way unless the platform asks
    android::sDrmPlatformLateRing = true;
    android::drmSetupZeroCopy(EGL_NO_DISPLAY);
    ASSERT_TRUE(android::sDrmZeroCopy);
    EXPECT_TRUE(android::sDrmRingPending);
    EXPECT_FALSE(android::sDrmPlatformLateRing);
    EXPECT_NE(android::sAhbRingSecondary[0].glFbo, 0u);
    for (int i = 1; i < android::AHB_RING_DEPTH; i++) {
        EXPECT_EQ(android::sAhbRingPrimary[i].glFbo, 0u) << i;
        EXPECT_EQ(android::sAhbRingSecondary[i].glFbo, 0u) << i;
    }
    const uint64_t before = nanohost::presentCount();
    android::drmFlipRingSlot(1);   // not there yet
    EXPECT_EQ(nanohost::presentCount(), before);
    android::drmFlipAll();
    EXPECT_EQ(nanohost::presentCount(), before + 1);
    EXPECT_TRUE(android::drmFinishRing(EGL_NO_DISPLAY));
    EXPECT_FALSE(android::sDrmRingPending);
    for (int i = 1; i < android::AHB_RING_DEPTH; i++) {
        EXPECT_NE(android::sAhbRingPrimary[i].glFbo, 0u) << i;
        EXPECT_NE(android::sAhbRingSecondary[i].glFbo, 0u) << i;
    }
    // Stopped before its first picture (a game started at once): nothing is made for a card that is gone,
    // and the home that comes back has the whole ring at once, as ever.
    android::drmStop();
    noSlots();
    android::drmEarlySplash();
    android::sDrmPlatformLateRing = true;
    android::drmSetupZeroCopy(EGL_NO_DISPLAY);
    ASSERT_TRUE(android::sDrmRingPending);
    android::drmStop();
    noSlots();
    EXPECT_FALSE(android::sDrmRingPending);
    EXPECT_FALSE(android::drmFinishRing(EGL_NO_DISPLAY));
    EXPECT_EQ(android::sAhbRingPrimary[1].glFbo, 0u);
    android::drmEarlySplash();
    android::drmSetupZeroCopy(EGL_NO_DISPLAY);
    EXPECT_FALSE(android::sDrmRingPending);
    EXPECT_NE(android::sAhbRingPrimary[4].glFbo, 0u);
    android::drmStop();
    noSlots();
    nanohost::setDisplayConfig({});
}
