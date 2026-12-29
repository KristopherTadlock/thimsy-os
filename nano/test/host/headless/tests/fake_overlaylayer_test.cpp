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

// The host's fake overlay layer (platform/host/FakeOverlayLayer.h, CU-OVERLAY-SEAM-6): the rules it
// keeps beyond the seam's Book (which test/unit/OverlayLayer_test.cpp covers): a show's "stale" mark,
// one frame event per first frame after create or a hide, destroy as an event only with a layer, the
// crop's event, and available() as the test sets it.

#include <string>
#include <vector>

#include <cutils/properties.h>
#include <gtest/gtest.h>
#include <nanocompat/nanocompat.h>

#include "headless_test_util.h"
#include "platform/host/FakeOverlayLayer.h"
#include "platform/host/HostControl.h"

namespace ol = nanoseam::overlaylayer;

namespace {

int gSwaps = 0;

}  // namespace

// The test's eglSwapBuffers, by its ABI as the GL stub defines it (no EGL header here): present()
// swaps the caller's surface.
extern "C" unsigned int eglSwapBuffers(void* /*dpy*/, void* /*surface*/) {
    gSwaps++;
    return 1;   // EGL_TRUE
}

namespace {

// Each case starts from no layer, available, and its own event file.
class FakeOverlayLayer : public ::testing::Test {
 protected:
    void SetUp() override {
        nanocompat::InitOptions o;   // present() reads a sys.thimsy.host key
        o.persistFile = dir_ / "persist.props";
        o.runDir = dir_ / "run";
        o.watch = false;
        std::string err;
        ASSERT_TRUE(nanocompat::init(o, &err)) << err;
        nanohost::resetOverlayLayerForTest();
        gSwaps = 0;
        ASSERT_TRUE(nanohost::openEvents(dir_ / "events.jsonl"));
    }
    void TearDown() override {
        nanohost::openEvents("");
        nanohost::resetOverlayLayerForTest();
    }

    // The overlay events written so far, one line each.
    std::vector<std::string> overlayEvents() const {
        std::vector<std::string> out;
        for (const std::string& line : headless_test::lines(headless_test::readFile(dir_ / "events.jsonl")))
            if (line.find("{\"ev\":\"overlay\"") == 0) out.push_back(line);
        return out;
    }

    // The overlay events of one op.
    std::vector<std::string> ofOp(const std::string& op) const {
        std::vector<std::string> out;
        for (const std::string& line : overlayEvents())
            if (line.find("\"op\":\"" + op + "\"") != std::string::npos) out.push_back(line);
        return out;
    }

    static bool has(const std::string& line, const std::string& part) {
        return line.find(part) != std::string::npos;
    }

    static bool create() {
        ol::Spec spec;
        spec.width = 1280;
        spec.height = 720;
        ol::Created made;
        return ol::create(spec, &made);
    }

    int display_ = 0;
    int surface_ = 0;
    headless_test::TmpDir dir_;
};

}  // namespace

TEST_F(FakeOverlayLayer, AShowBeforeAnyFrameIsStale) {
    ASSERT_TRUE(create());
    ol::show();
    const std::vector<std::string> shows = ofOp("show");
    ASSERT_EQ(shows.size(), 1u);
    EXPECT_TRUE(has(shows[0], "\"applied\":true"));
    EXPECT_TRUE(has(shows[0], "\"stale\":true"));
    EXPECT_EQ(nanohost::overlayLayerBook().staleShows(), 1u);
}

TEST_F(FakeOverlayLayer, AShowAfterAFrameIsNotStaleAndOnlyTheFirstFrameIsAnEvent) {
    ASSERT_TRUE(create());
    EXPECT_TRUE(ol::present(&display_, &surface_));
    EXPECT_TRUE(ol::present(&display_, &surface_));
    ol::show();
    EXPECT_EQ(gSwaps, 2);   // each frame swapped the caller's surface
    const std::vector<std::string> shows = ofOp("show");
    ASSERT_EQ(shows.size(), 1u);
    EXPECT_TRUE(has(shows[0], "\"stale\":false"));
    const std::vector<std::string> frames = ofOp("frame");
    ASSERT_EQ(frames.size(), 1u);
    EXPECT_TRUE(has(frames[0], "\"frames\":1"));
    EXPECT_EQ(nanohost::overlayLayerBook().frames(), 2u);
}

TEST_F(FakeOverlayLayer, AHideMakesTheNextFrameAnEventAgain) {
    ASSERT_TRUE(create());
    ol::present(&display_, &surface_);
    ol::show();
    ol::present(&display_, &surface_);
    ol::hide();
    ol::present(&display_, &surface_);
    const std::vector<std::string> frames = ofOp("frame");
    ASSERT_EQ(frames.size(), 2u);
    EXPECT_TRUE(has(frames[1], "\"frames\":3"));
    const std::vector<std::string> hides = ofOp("hide");
    ASSERT_EQ(hides.size(), 1u);
    EXPECT_TRUE(has(hides[0], "\"applied\":true"));
}

// A game that has not set its screen up yet (sys.thimsy.host.overlay_no_hook): the frame does not go out.
TEST_F(FakeOverlayLayer, AFrameNoHookTakesIsRefused) {
    ASSERT_TRUE(create());
    ASSERT_EQ(property_set("sys.thimsy.host.overlay_no_hook", "1"), 0);
    EXPECT_FALSE(ol::present(&display_, &surface_));
    EXPECT_EQ(gSwaps, 0);
    EXPECT_EQ(nanohost::overlayLayerBook().frames(), 0u);
    ASSERT_EQ(property_set("sys.thimsy.host.overlay_no_hook", "0"), 0);
    EXPECT_TRUE(ol::present(&display_, &surface_));
    const std::vector<std::string> frames = ofOp("frame");
    ASSERT_EQ(frames.size(), 2u);
    EXPECT_TRUE(has(frames[0], "\"applied\":false"));
    EXPECT_TRUE(has(frames[1], "\"frames\":1"));
}

TEST_F(FakeOverlayLayer, DestroyWithoutALayerWritesNothing) {
    ol::destroy();
    EXPECT_TRUE(ofOp("destroy").empty());
    ASSERT_TRUE(create());
    ol::destroy();
    const std::vector<std::string> destroys = ofOp("destroy");
    ASSERT_EQ(destroys.size(), 1u);
    EXPECT_TRUE(has(destroys[0], "\"applied\":true"));
    EXPECT_FALSE(ol::ready());
}

TEST_F(FakeOverlayLayer, NotAvailableMakesCreateRefuse) {
    nanohost::setOverlayLayerAvailable(false);
    EXPECT_FALSE(ol::available());
    EXPECT_FALSE(ol::needsComposer());   // as Linux: nothing else to wait for
    EXPECT_EQ(ol::appBehind(), ol::AppBehind::NotAsked);   // unasked: no menu built behind the app
    EXPECT_FALSE(ol::endsWithApp());
    EXPECT_STREQ(ol::pressKeys().down, "sys.thimsy.padd.fn");
    EXPECT_FALSE(create());
    EXPECT_FALSE(ol::ready());
    const std::vector<std::string> creates = ofOp("create");
    ASSERT_EQ(creates.size(), 1u);
    EXPECT_TRUE(has(creates[0], "\"applied\":false"));
    // Without a layer, present() still swaps the caller's surface and writes no frame event.
    EXPECT_TRUE(ol::present(&display_, &surface_));
    EXPECT_EQ(gSwaps, 1);
    EXPECT_TRUE(ofOp("frame").empty());
}

TEST_F(FakeOverlayLayer, OneLayerPerProcess) {
    ASSERT_TRUE(create());
    EXPECT_FALSE(create());
    const std::vector<std::string> creates = ofOp("create");
    ASSERT_EQ(creates.size(), 2u);
    EXPECT_TRUE(has(creates[0], "\"applied\":true"));
    EXPECT_TRUE(has(creates[1], "\"applied\":false"));
}

// The parked banner (NanoMenuRender.cpp): its frame, the crop with the show, then the crop lifted
// with the hide.
TEST_F(FakeOverlayLayer, TheCropRecordsItsRectangleAndCarriesTheVisibility) {
    ASSERT_TRUE(create());
    ol::present(&display_, &surface_);
    ol::setCrop(20, 600, 400, 680, ol::Visibility::Show);
    EXPECT_TRUE(nanohost::overlayLayerBook().shown());
    ol::setCrop(0, 0, 0, 0, ol::Visibility::Hide);
    EXPECT_FALSE(nanohost::overlayLayerBook().shown());
    const std::vector<std::string> events = overlayEvents();
    ASSERT_EQ(events.size(), 6u);   // create, frame, crop, show, crop, hide
    EXPECT_TRUE(has(events[2], "\"op\":\"crop\""));
    EXPECT_TRUE(has(events[2], "\"crop\":[20,600,400,680]"));
    EXPECT_TRUE(has(events[3], "\"op\":\"show\""));
    EXPECT_TRUE(has(events[3], "\"stale\":false"));
    EXPECT_TRUE(has(events[4], "\"crop\":\"none\""));
    EXPECT_TRUE(has(events[5], "\"op\":\"hide\""));
    EXPECT_TRUE(has(events[5], "\"applied\":true"));
}

TEST_F(FakeOverlayLayer, TheGateNeedsALayer) {
    EXPECT_FALSE(static_cast<bool>(ol::gamePauseGate()));
    ASSERT_TRUE(create());
    ol::Gate gate = ol::gamePauseGate();
    ASSERT_TRUE(static_cast<bool>(gate));
    EXPECT_TRUE(gate(true));
    EXPECT_TRUE(nanohost::overlayLayerBook().gateClosed());
    ol::hide();   // a hide always leaves the game ungated
    EXPECT_FALSE(nanohost::overlayLayerBook().gateClosed());
    const std::vector<std::string> gates = ofOp("gate");
    ASSERT_EQ(gates.size(), 1u);
    EXPECT_TRUE(has(gates[0], "\"on\":true"));
    EXPECT_TRUE(has(gates[0], "\"applied\":true"));
}
