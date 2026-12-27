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

// Dual Screen's second screen at the Linux home (display/SecondScreen.h; DUAL-1b2, CU-DUAL-9 to
// CU-DUAL-11) over libthimsy's fake card: the plan (CRTC, mode, turn), the matrices that copy the
// pass's canvas to the screen, and the three buffers' modeset and flips.

#include <errno.h>

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "display/SecondScreen.h"
#include "fake_kms.h"

namespace ss = nanolinux::secondscreen;
using thimsy::testing::FakeKms;

namespace {

ss::Mat mat(float a, float b, float c, float d) {
    ss::Mat m;
    m.m[0] = a;
    m.m[1] = b;
    m.m[2] = c;
    m.m[3] = d;
    return m;
}

bool same(const ss::Mat& a, const ss::Mat& b) {
    for (int i = 0; i < 4; i++) {
        if (a.m[i] != b.m[i]) return false;
    }
    return true;
}

// Where a point in clip space lands under m.
void apply(const ss::Mat& m, float x, float y, float* ox, float* oy) {
    *ox = m.m[0] * x + m.m[2] * y;
    *oy = m.m[1] * x + m.m[3] * y;
}

// The RK3566 handheld with HDMI lit by the splash on CRTC 68 and modes on both connectors.
FakeKms litHandheld() {
    FakeKms k = FakeKms::handheld();
    k.conns[0].modes = {FakeKms::mode(480, 640, 60, true)};
    k.conns[1].modes = {FakeKms::mode(3840, 2160, 30, true), FakeKms::mode(1920, 1080, 60, false),
                        FakeKms::mode(1280, 720, 60, false)};
    k.fbs = {1, 2, 3, 4};
    k.crtcState[68].fb = 4;   // the main screen
    return k;
}

}  // namespace

// The matrices are the home's own: an upright screen is the y-flip alone, a turned one initShaders'
// turn then the flip.
TEST(SecondScreen, OutputMatrices) {
    EXPECT_TRUE(same(ss::outputMatrix(0), mat(1, 0, 0, -1)));
    EXPECT_TRUE(same(ss::outputMatrix(90), mat(0, 1, 1, 0)));
    EXPECT_TRUE(same(ss::outputMatrix(180), mat(-1, 0, 0, 1)));
    EXPECT_TRUE(same(ss::outputMatrix(270), mat(0, -1, -1, 0)));
    EXPECT_TRUE(same(ss::outputMatrix(-90), ss::outputMatrix(270)));
    EXPECT_TRUE(ss::swapsAxes(ss::outputMatrix(90)));
    EXPECT_FALSE(ss::swapsAxes(ss::outputMatrix(180)));
}

// Every pair of turns: the copy takes the point the pass drew a logical point at to where the second
// screen's own matrix puts it, and is the identity when the two are the same turn.
TEST(SecondScreen, BlitMatrixUndoesTheDrawTurn) {
    const int turns[] = {0, 90, 180, 270};
    for (int d : turns) {
        for (int o : turns) {
            const ss::Mat draw = ss::outputMatrix(d);
            const ss::Mat out = ss::outputMatrix(o);
            const ss::Mat a = ss::blitMatrix(draw, out);
            EXPECT_EQ(ss::isIdentity(a), d == o) << d << " " << o;
            // A logical point p: the canvas has it at draw*p; the screen at out*p; the copy samples
            // the canvas at a * (out*p), which must be draw*p.
            const float px = 0.25f, py = -0.75f;
            float sx, sy, cx, cy, wx, wy;
            apply(out, px, py, &sx, &sy);
            apply(a, sx, sy, &cx, &cy);
            apply(draw, px, py, &wx, &wy);
            EXPECT_EQ(cx, wx) << d << " " << o;
            EXPECT_EQ(cy, wy) << d << " " << o;
        }
    }
}

TEST(SecondScreen, Sizes) {
    int w = 0, h = 0;
    ss::logicalSize(480, 640, 90, &w, &h);
    EXPECT_EQ(w, 640);
    EXPECT_EQ(h, 480);
    ss::logicalSize(1920, 1080, 0, &w, &h);
    EXPECT_EQ(w, 1920);
    EXPECT_EQ(h, 1080);
    // A monitor beside a panel turned 90 degrees: the pass draws with the panel's quarter turn, so its
    // canvas is the monitor's size on its side, and the copy turns it without scaling.
    ss::canvasSize(1920, 1080, ss::outputMatrix(90), &w, &h);
    EXPECT_EQ(w, 1080);
    EXPECT_EQ(h, 1920);
    ss::canvasSize(640, 480, ss::outputMatrix(0), &w, &h);
    EXPECT_EQ(w, 640);
    EXPECT_EQ(h, 480);
}

TEST(SecondScreen, MonitorsAndPanels) {
    EXPECT_TRUE(ss::isMonitor("HDMI-A-1"));
    EXPECT_TRUE(ss::isMonitor("DP-2"));
    EXPECT_FALSE(ss::isMonitor("DSI-1"));
    EXPECT_FALSE(ss::isMonitor("eDP-1"));
    EXPECT_FALSE(ss::isMonitor("LVDS-1"));
}

TEST(SecondScreen, PicksModes) {
    std::vector<thimsy::kms::Mode> modes(3);
    modes[0].width = 3840; modes[0].height = 2160; modes[0].refreshHz = 30; modes[0].preferred = true;
    modes[1].width = 1920; modes[1].height = 1080; modes[1].refreshHz = 60;
    modes[2].width = 1280; modes[2].height = 720; modes[2].refreshHz = 60;
    EXPECT_EQ(ss::pickMode(modes, true), 1);    // the home's Auto rule: 4K does not fit
    EXPECT_EQ(ss::pickMode(modes, false), 0);   // a panel: its preferred mode
    modes[0].preferred = false;
    EXPECT_EQ(ss::pickMode(modes, false), 0);   // none preferred: the first
    EXPECT_EQ(ss::pickMode({}, false), -1);
    modes[2].preferred = true;
    EXPECT_EQ(ss::pickMode(modes, false), 2);   // a panel whose preferred mode is not listed first
}

// A television that prefers 1080i: never an interlaced mode.
TEST(SecondScreen, ATelevisionThatPrefersAnInterlacedMode) {
    std::vector<thimsy::kms::Mode> modes(2);
    modes[0].width = 1920; modes[0].height = 1080; modes[0].refreshHz = 60;
    modes[0].preferred = true; modes[0].interlaced = true;
    modes[1].width = 1280; modes[1].height = 720; modes[1].refreshHz = 60;
    EXPECT_EQ(ss::pickMode(modes, true), 1);
}

// Screens that list nothing up to 1920x1080 are lit at their own size, as when they are the main one.
TEST(SecondScreen, AMonitorWithNoModeUpTo1080p) {
    std::vector<thimsy::kms::Mode> modes(1);
    modes[0].width = 1080; modes[0].height = 1920; modes[0].refreshHz = 60;   // an upright portable screen
    modes[0].preferred = true;
    EXPECT_EQ(ss::pickMode(modes, true), 0);
    modes.resize(2);
    modes[0].preferred = false;
    modes[1].width = 2560; modes[1].height = 1600; modes[1].refreshHz = 60;
    modes[1].preferred = true;
    EXPECT_EQ(ss::pickMode(modes, true), 1);   // its preferred one, not the first
    EXPECT_EQ(ss::pickMode({}, true), -1);

    FakeKms k = litHandheld();
    k.crtcState.clear();
    k.crtcState[85].fb = 4;   // the panel is the main screen
    k.probeFinds[172] = {FakeKms::mode(2560, 1600, 60, true)};
    ss::Plan p;
    std::string why;
    ASSERT_TRUE(ss::plan(3, k.fn(), "HDMI-A-1", &p, &why)) << why;
    EXPECT_EQ(p.crtcId, 68u);
    EXPECT_EQ(p.mode.width, 2560u);
    EXPECT_EQ(p.mode.height, 1600u);
    EXPECT_TRUE(p.monitor);
}

TEST(SecondScreen, PanelTurnFollowsTheContract) {
    EXPECT_EQ(ss::panelTurn("drm-panel-orientation", "Right Side Up", "", "270"), 90);
    EXPECT_EQ(ss::panelTurn("device-json", "Right Side Up", "", "270"), 270);
    EXPECT_EQ(ss::panelTurn("", "", "", "90"), 90);   // no DRM property: device.json
    EXPECT_EQ(ss::panelTurn("", "", "", ""), 0);
}

// The panel as the second screen, the splash having lit HDMI on 68: the panel's other CRTC.
TEST(SecondScreen, PlansThePanelBesideTheMonitor) {
    FakeKms k = litHandheld();
    ss::Plan p;
    std::string why;
    ASSERT_TRUE(ss::plan(3, k.fn(), "DSI-1", &p, &why)) << why;
    EXPECT_EQ(p.connectorId, 170u);
    EXPECT_EQ(p.crtcId, 85u);
    EXPECT_EQ(p.mode.width, 480u);
    EXPECT_FALSE(p.monitor);
    EXPECT_EQ(k.probes, 0);
}

TEST(SecondScreen, PlansTheMonitorBesideThePanel) {
    FakeKms k = litHandheld();
    k.crtcState.clear();
    k.crtcState[85].fb = 4;   // the splash lit the panel on 85 this time
    ss::Plan p;
    std::string why;
    ASSERT_TRUE(ss::plan(3, k.fn(), "HDMI-A-1", &p, &why)) << why;
    EXPECT_EQ(p.crtcId, 68u);
    EXPECT_EQ(p.mode.width, 1920u);
    EXPECT_TRUE(p.monitor);
}

// Main Screen on the built-in screen and a monitor plugged in while the home runs: the kernel lists its
// modes only when asked, or still has those of the monitor that was there before.
TEST(SecondScreen, PlansAMonitorPluggedInWhileTheHomeRuns) {
    FakeKms k = litHandheld();
    k.crtcState.clear();
    k.crtcState[85].fb = 4;   // the panel is the main screen
    k.conns[1].modes.clear();
    k.probeFinds[172] = {FakeKms::mode(1920, 1080, 60, true)};
    ss::Plan p;
    std::string why;
    ASSERT_TRUE(ss::plan(3, k.fn(), "HDMI-A-1", &p, &why)) << why;
    EXPECT_EQ(p.crtcId, 68u);
    EXPECT_EQ(p.mode.width, 1920u);
    EXPECT_EQ(k.probes, 1);
    // Another monitor in its place, which cannot show 1920x1080.
    k.probeFinds[172] = {FakeKms::mode(1366, 768, 60, true), FakeKms::mode(1280, 720, 60, false)};
    ASSERT_TRUE(ss::plan(3, k.fn(), "HDMI-A-1", &p, &why)) << why;
    EXPECT_EQ(p.mode.width, 1366u);
}

TEST(SecondScreen, PlanRefusals) {
    FakeKms k = litHandheld();
    ss::Plan p;
    std::string why;
    EXPECT_FALSE(ss::plan(3, k.fn(), "DP-1", &p, &why));
    EXPECT_EQ(why, "DP-1 is not on the card");
    k.conns[0].connected = false;
    EXPECT_FALSE(ss::plan(3, k.fn(), "DSI-1", &p, &why));
    EXPECT_EQ(why, "DSI-1 is not connected");
    k.conns[0].connected = true;
    k.crtcState[85].fb = 3;   // both CRTCs lit
    EXPECT_FALSE(ss::plan(3, k.fn(), "DSI-1", &p, &why));
    EXPECT_NE(why.find("every CRTC"), std::string::npos) << why;
    k.crtcState.erase(85);
    k.conns[0].modes.clear();
    EXPECT_FALSE(ss::plan(3, k.fn(), "DSI-1", &p, &why));
    EXPECT_EQ(why, "DSI-1 lists no mode");
}

// The overlay's lease lists the second screen's objects alone. An overlay the stage started again
// finds the CRTC lit by the one before it, plans it all the same and lights it with its own buffer.
TEST(SecondScreen, AnOverlayStartedAgainPlansTheCrtcItsLeaseLeftLit) {
    FakeKms k = litHandheld();
    k.crtcs = {85};                                        // the lease: the panel, its CRTC, its plane
    k.conns.erase(k.conns.begin() + 1);
    k.encs = {{169, 0x1}};
    k.planes = {{57, 1, 0x1}};
    k.crtcState.clear();
    k.crtcState[85].fb = 4;                                // the last overlay's frame is still shown
    ss::Plan p;
    std::string why;
    EXPECT_FALSE(ss::plan(3, k.fn(), "DSI-1", &p, &why));  // as the whole card: taken
    EXPECT_NE(why.find("every CRTC"), std::string::npos) << why;
    ASSERT_TRUE(ss::plan(3, k.fn(), "DSI-1", &p, &why, /*lease=*/true)) << why;
    EXPECT_EQ(p.crtcId, 85u);
    EXPECT_EQ(p.connectorId, 170u);
    const uint32_t fbs[3] = {1, 2, 3};
    ss::FlipChain chain(3, k.fn(), p, fbs);
    ASSERT_TRUE(chain.present(&why)) << why;
    EXPECT_EQ(k.kmsCalls, std::vector<std::string>({"setcrtc 85 fb 1 conn 170 480x640"}));
}

// The whole card (the home) still leaves a lit CRTC to the main screen.
TEST(SecondScreen, TheHomesPlanStillLeavesALitCrtcAlone) {
    FakeKms k = litHandheld();
    ss::Plan p;
    std::string why;
    ASSERT_TRUE(ss::plan(3, k.fn(), "DSI-1", &p, &why, /*lease=*/false)) << why;
    EXPECT_EQ(p.crtcId, 85u);                              // not 68, which the splash lit
}

// The first frame lights the CRTC; the next ones flip without an event; a flip refused while the last
// is queued keeps its frame for the next present, drawn over in the same buffer; nothing ever draws
// into the buffer on the screen or the one queued.
TEST(SecondScreen, FlipChain) {
    FakeKms k = litHandheld();
    ss::Plan p;
    std::string why;
    ASSERT_TRUE(ss::plan(3, k.fn(), "DSI-1", &p, &why)) << why;
    const uint32_t fbs[3] = {1, 2, 3};
    ss::FlipChain chain(3, k.fn(), p, fbs);
    EXPECT_FALSE(chain.lit());
    EXPECT_EQ(chain.target(), 0);
    ASSERT_TRUE(chain.present(&why)) << why;
    EXPECT_TRUE(chain.lit());
    EXPECT_EQ(chain.shown(), 0);
    EXPECT_EQ(chain.target(), 1);
    ASSERT_TRUE(chain.present(&why)) << why;   // flip to 2nd buffer
    EXPECT_EQ(chain.queued(), 1);
    EXPECT_EQ(chain.target(), 2);
    ASSERT_TRUE(chain.present(&why)) << why;   // refused: 1 is still queued
    EXPECT_EQ(chain.waiting(), 2);
    EXPECT_EQ(chain.target(), 2);
    k.vblank();
    ASSERT_TRUE(chain.present(&why)) << why;   // 1 landed; 2 queued; 0 free
    EXPECT_EQ(chain.shown(), 1);
    EXPECT_EQ(chain.queued(), 2);
    EXPECT_EQ(chain.waiting(), -1);
    EXPECT_EQ(chain.target(), 0);
    k.vblank();
    ASSERT_TRUE(chain.present(&why)) << why;
    EXPECT_EQ(chain.shown(), 2);
    EXPECT_EQ(chain.queued(), 0);
    chain.off();
    EXPECT_FALSE(chain.lit());
    EXPECT_EQ(k.kmsCalls, std::vector<std::string>({"setcrtc 85 fb 1 conn 170 480x640", "flip 85 fb 2",
                                                    "flip 85 fb 3", "flip 85 fb 1", "off 85"}));
    for (const std::string& c : k.kmsCalls) EXPECT_EQ(c.find("event"), std::string::npos) << c;
}

// The Control Center leaves the bottom panel with one black frame, a few ms after its last one: refused,
// and no present follows while the game runs on. It still goes out, not the older picture for good.
TEST(SecondScreen, TheLastFrameIsShownWhenNoneFollows) {
    FakeKms k = litHandheld();
    ss::Plan p;
    std::string why;
    ASSERT_TRUE(ss::plan(3, k.fn(), "DSI-1", &p, &why)) << why;
    const uint32_t fbs[3] = {1, 2, 3};
    ss::FlipChain chain(3, k.fn(), p, fbs);
    EXPECT_TRUE(chain.settle(0, &why));        // not lit: nothing
    ASSERT_TRUE(chain.present(&why)) << why;
    ASSERT_TRUE(chain.present(&why)) << why;   // the dashboard's last frame, queued
    ASSERT_TRUE(chain.present(&why)) << why;   // the black one, refused
    ASSERT_EQ(chain.waiting(), 2);
    EXPECT_TRUE(chain.settle(1000, &why));     // seen: a newer frame may still come
    EXPECT_TRUE(chain.settle(1099, &why));
    EXPECT_EQ(k.kmsCalls.size(), 2u);
    EXPECT_TRUE(chain.settle(1100, &why));     // the one before is still queued: it waits on
    EXPECT_EQ(chain.waiting(), 2);
    k.vblank();
    EXPECT_TRUE(chain.settle(1350, &why));     // seen again
    EXPECT_TRUE(chain.settle(1600, &why));
    EXPECT_EQ(chain.waiting(), -1);
    EXPECT_EQ(chain.queued(), 2);
    EXPECT_TRUE(chain.settle(5000, &why));     // out: nothing more to send
    k.vblank();
    EXPECT_EQ(k.crtcState[85].fb, 3u);
    EXPECT_EQ(k.kmsCalls, std::vector<std::string>({"setcrtc 85 fb 1 conn 170 480x640", "flip 85 fb 2",
                                                    "flip 85 fb 3"}));
}

// A menu in motion: the next frame takes the refused one's place, and settle sends nothing between, or
// every frame after it would be refused in its turn and shown late.
TEST(SecondScreen, WhileFramesComeTheLastFrameIsNotSentBetween) {
    FakeKms k = litHandheld();
    ss::Plan p;
    std::string why;
    ASSERT_TRUE(ss::plan(3, k.fn(), "DSI-1", &p, &why)) << why;
    const uint32_t fbs[3] = {1, 2, 3};
    ss::FlipChain chain(3, k.fn(), p, fbs);
    ASSERT_TRUE(chain.present(&why)) << why;
    ASSERT_TRUE(chain.present(&why)) << why;
    for (int64_t now = 1000; now < 1400; now += 33) {   // a pass every second turn, no vblank yet
        ASSERT_TRUE(chain.present(&why)) << why;
        EXPECT_TRUE(chain.settle(now, &why));
        EXPECT_TRUE(chain.settle(now + 16, &why));
        EXPECT_EQ(chain.waiting(), 2);
    }
    k.vblank();
    EXPECT_TRUE(chain.settle(1412, &why));
    EXPECT_EQ(k.kmsCalls.size(), 2u);
    ASSERT_TRUE(chain.present(&why)) << why;            // the newest frame, at once
    EXPECT_EQ(chain.queued(), 2);
    EXPECT_EQ(k.kmsCalls.size(), 3u);
}

// The game ended and its lease went with the frame still waiting: told once, not tried for ever.
TEST(SecondScreen, ALastFrameTheLeaseNoLongerTakesIsGivenUp) {
    FakeKms k = litHandheld();
    ss::Plan p;
    std::string why;
    ASSERT_TRUE(ss::plan(3, k.fn(), "DSI-1", &p, &why)) << why;
    const uint32_t fbs[3] = {1, 2, 3};
    ss::FlipChain chain(3, k.fn(), p, fbs);
    ASSERT_TRUE(chain.present(&why)) << why;
    ASSERT_TRUE(chain.present(&why)) << why;
    ASSERT_TRUE(chain.present(&why)) << why;
    k.crtcState.erase(85);
    EXPECT_TRUE(chain.settle(1000, &why));
    EXPECT_FALSE(chain.settle(1200, &why));
    EXPECT_NE(why.find("PAGE_FLIP 85"), std::string::npos) << why;
    EXPECT_EQ(chain.waiting(), -1);
    EXPECT_TRUE(chain.settle(1400, &why));
}

TEST(SecondScreen, AFailedModesetIsReported) {
    FakeKms k = litHandheld();
    ss::Plan p;
    std::string why;
    ASSERT_TRUE(ss::plan(3, k.fn(), "DSI-1", &p, &why)) << why;
    const uint32_t fbs[3] = {9, 2, 3};   // 9 is no framebuffer
    ss::FlipChain chain(3, k.fn(), p, fbs);
    EXPECT_FALSE(chain.present(&why));
    EXPECT_NE(why.find("SETCRTC 85"), std::string::npos) << why;
    EXPECT_FALSE(chain.lit());
}

// The home lights the second screen only beside its own (CU-DUAL-11), anew after a splash.
TEST(SecondScreen, TheHomeWantsTheOtherKindOfScreen) {
    const ss::Want panel = ss::homeWant("DSI-1", /*shown=*/true, /*onOutput=*/true, 0);
    EXPECT_TRUE(panel.on);
    EXPECT_TRUE(panel.mainIsMonitor);
    EXPECT_NE(panel.id, 0u);
    EXPECT_NE(ss::homeWant("DSI-1", true, true, 1).id, panel.id);   // after a splash: made again
    // Main Screen changed: the other screen is the second one now, and its surface is made anew.
    EXPECT_NE(ss::homeWant("HDMI-A-1", true, false, 0).id, panel.id);
    EXPECT_TRUE(ss::homeWant("HDMI-A-1", true, false, 0).on);       // the monitor beside the panel
    EXPECT_FALSE(ss::homeWant("HDMI-A-1", true, true, 0).on);       // the same kind as the main screen
    EXPECT_FALSE(ss::homeWant("DSI-1", false, true, 0).on);         // the home is not shown
    EXPECT_FALSE(ss::homeWant("", true, true, 0).on);               // not Dual Screen
    EXPECT_EQ(ss::homeWant("", true, true, 0).id, 0u);
}

// The overlay lights it on its lease while Dual Screen is arranged (CU-DUAL-12).
TEST(SecondScreen, TheOverlayWantsItsLease) {
    const ss::Want w = ss::overlayWant("DSI-1", /*leased=*/true, "monitor");
    EXPECT_TRUE(w.on);
    EXPECT_TRUE(w.mainIsMonitor);
    EXPECT_NE(w.id, 0u);
    EXPECT_EQ(ss::overlayWant("DSI-1", true, "monitor").id, w.id);   // steady while nothing changes
    const ss::Want monitor = ss::overlayWant("HDMI-A-1", true, "panel");
    EXPECT_TRUE(monitor.on);
    EXPECT_FALSE(monitor.mainIsMonitor);
    EXPECT_FALSE(ss::overlayWant("DSI-1", false, "monitor").on);   // no lease from the stage
    EXPECT_FALSE(ss::overlayWant("DSI-1", true, "").on);           // not arranged
    EXPECT_FALSE(ss::overlayWant("", true, "monitor").on);         // no second screen named
}

// A two-panel device: the overlay lights the bottom panel on its lease for the Control Center, not as
// Dual Screen (DUAL-PANEL-b3, CU-DUAL-PANEL-7).
TEST(SecondScreen, TheOverlayWantsTheBottomPanelsLease) {
    const ss::Want w = ss::panelWant("DSI-1", /*leased=*/true);
    EXPECT_TRUE(w.on);
    EXPECT_TRUE(w.builtInPanel);
    EXPECT_FALSE(w.mainIsMonitor);
    EXPECT_NE(w.id, 0u);
    EXPECT_EQ(ss::panelWant("DSI-1", true).id, w.id);
    EXPECT_NE(ss::overlayWant("DSI-1", true, "panel").id, w.id);   // a move to Dual Screen is a new surface
    EXPECT_FALSE(ss::overlayWant("DSI-1", true, "panel").builtInPanel);
    EXPECT_FALSE(ss::panelWant("DSI-1", false).on);   // no lease from the stage
    EXPECT_FALSE(ss::panelWant("", true).on);         // the session has not split the panels
    EXPECT_FALSE(ss::panelWant("", true).builtInPanel);
}

// The overlay's choice between the two (poll): Dual Screen's second screen first, else the bottom
// panel, else neither, and then what Dual Screen says of the main screen is kept.
TEST(SecondScreen, TheOverlayChoosesBetweenDualScreenAndTheBottomPanel) {
    // A one-panel device docked in Dual Screen, the game without leases: nothing is lit here, and the
    // main screen is still the monitor (the built-in screen's touches are not the menu's).
    const ss::Want noLease = ss::overlayChoice(ss::overlayWant("DSI-1", /*leased=*/false, "monitor"),
                                               ss::panelWant("", /*leased=*/false));
    EXPECT_FALSE(noLease.on);
    EXPECT_TRUE(noLease.mainIsMonitor);
    EXPECT_FALSE(noLease.builtInPanel);
    EXPECT_EQ(noLease.id, 0u);
    // The same with the built-in screen as the main one, and outside Dual Screen: not the monitor.
    EXPECT_FALSE(ss::overlayChoice(ss::overlayWant("HDMI-A-1", false, "panel"), ss::panelWant("", false)).mainIsMonitor);
    EXPECT_FALSE(ss::overlayChoice(ss::overlayWant("", false, ""), ss::panelWant("", false)).mainIsMonitor);
    // Dual Screen's lease: its second screen, whatever the panel key says.
    const ss::Want dual = ss::overlayWant("DSI-1", true, "monitor");
    const ss::Want both = ss::overlayChoice(dual, ss::panelWant("DSI-2", true));
    EXPECT_TRUE(both.on);
    EXPECT_EQ(both.id, dual.id);
    EXPECT_TRUE(both.mainIsMonitor);
    EXPECT_FALSE(both.builtInPanel);
    // A two-panel device outside Dual Screen: the bottom panel, never with a monitor as the main screen.
    const ss::Want bottom = ss::panelWant("DSI-2", true);
    const ss::Want panels = ss::overlayChoice(ss::overlayWant("", true, ""), bottom);
    EXPECT_TRUE(panels.on);
    EXPECT_TRUE(panels.builtInPanel);
    EXPECT_EQ(panels.id, bottom.id);
    EXPECT_FALSE(panels.mainIsMonitor);
}

TEST(SecondScreen, ParsesTheLeaseDescriptor) {
    EXPECT_EQ(ss::parseLeaseFd("9"), 9);
    EXPECT_EQ(ss::parseLeaseFd("0"), 0);
    EXPECT_EQ(ss::parseLeaseFd("1023"), 1023);
    EXPECT_EQ(ss::parseLeaseFd(nullptr), -1);
    EXPECT_EQ(ss::parseLeaseFd(""), -1);
    EXPECT_EQ(ss::parseLeaseFd("9x"), -1);
    EXPECT_EQ(ss::parseLeaseFd("-1"), -1);
    EXPECT_EQ(ss::parseLeaseFd("1024"), -1);
    EXPECT_EQ(ss::parseLeaseFd("99999999999999999999"), -1);
}

// Round 2's D1 (CU-REVIEW-46): what a crashed overlay left on the lease's file is removed before the
// next overlay's second screen, every framebuffer the file lists, and nothing else is touched.
TEST(SecondScreen, RemovesTheFramebuffersTheLeaseFileStillHolds) {
    FakeKms k = litHandheld();
    k.fbs = {41, 42, 43};
    std::string err;
    EXPECT_EQ(ss::removeFileFbs(9, k.fn(), &err), 3) << err;
    EXPECT_TRUE(k.fbs.empty());
    EXPECT_EQ(k.kmsCalls, (std::vector<std::string>{"rmfb 41", "rmfb 42", "rmfb 43"}));
    // None left: nothing to do.
    k.kmsCalls.clear();
    EXPECT_EQ(ss::removeFileFbs(9, k.fn(), &err), 0);
    EXPECT_TRUE(k.kmsCalls.empty());
}

TEST(SecondScreen, ARefusedRemovalIsToldAndTheRestStillGo) {
    FakeKms k = litHandheld();
    k.fbs = {41, 42, 43};
    const thimsy::kms::IoctlFn inner = k.fn();
    const thimsy::kms::IoctlFn io = [&](int fd, unsigned long request, void* arg) {
        if (request == DRM_IOCTL_MODE_RMFB && *static_cast<uint32_t*>(arg) == 42) {
            errno = EPERM;
            return -1;
        }
        return inner(fd, request, arg);
    };
    std::string err;
    EXPECT_EQ(ss::removeFileFbs(9, io, &err), 2);
    EXPECT_NE(err.find("RMFB 42"), std::string::npos) << err;
    EXPECT_EQ(k.fbs, (std::vector<uint32_t>{42}));
}

TEST(SecondScreen, AnUnreadableListRemovesNothing) {
    FakeKms k = litHandheld();
    const thimsy::kms::IoctlFn io = [](int, unsigned long, void*) {
        errno = EBADF;
        return -1;
    };
    std::string err;
    EXPECT_EQ(ss::removeFileFbs(9, io, &err), -1);
    EXPECT_NE(err.find("GETRESOURCES"), std::string::npos) << err;
    EXPECT_EQ(k.fbs.size(), 4u);
}

// The Quick Menu on the second screen over a game, then the cable pulled: the menu's next frame is the
// main screen's, and is drawn into the overlay's canvas only if the last pass left that bound.
TEST(SecondScreen, TheOverlaysCanvasIsBoundAgainAfterAPass) {
    ss::MainTarget t;
    t.left(7, false);
    EXPECT_EQ(t.back(), 7u);
    // Every pass notes its own: the canvas made again at another size has another name.
    t.left(12, false);
    EXPECT_EQ(t.back(), 12u);
}

TEST(SecondScreen, APassBoundTwiceStillGivesTheMainCanvasBack) {
    ss::MainTarget t;
    t.left(7, false);
    t.left(31, true);   // the second screen's own buffer, bound by the first call
    EXPECT_EQ(t.back(), 7u);
}

// The home notes none: 0 as before, and never one from an earlier pass.
TEST(SecondScreen, WithNoMainTargetNotedNoneIsBound) {
    ss::MainTarget t;
    EXPECT_EQ(t.back(), 0u);
    t.left(7, false);
    EXPECT_EQ(t.back(), 7u);
    EXPECT_EQ(t.back(), 0u);
}
