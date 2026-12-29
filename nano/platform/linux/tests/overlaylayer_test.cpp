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

// The Linux overlay layer (OverlayLayer.cpp, CU-OVERLAY-SEAM-4) before OVERLAY-NANO: not available,
// create refuses and leaves nothing behind, every other call is harmless without a layer, the game
// pause gets no gate, and present() with no layer still swaps the caller's own surface. No platform is
// installed, so a call that reached nanoplat's get() would abort the test.

#include "platform/seams/OverlayLayer.h"

#include <EGL/egl.h>

#include "compat_test_util.h"

namespace {

int gSwaps = 0;
EGLDisplay gSwapDisplay = EGL_NO_DISPLAY;
EGLSurface gSwapSurface = EGL_NO_SURFACE;

}  // namespace

// The test's eglSwapBuffers (libEGL is not linked here): counts the swaps present() makes.
extern "C" EGLBoolean eglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
    gSwaps++;
    gSwapDisplay = dpy;
    gSwapSurface = surface;
    return EGL_TRUE;
}

namespace ol = nanoseam::overlaylayer;

TEST(LinuxOverlayLayer, NotAvailableUntilOverlayNano) {
    EXPECT_FALSE(ol::available());
}

// NanoMenu's readyToRun then ends the overlay instance instead of waiting for SurfaceFlinger (CU-FIRST-IMAGE-6).
TEST(LinuxOverlayLayer, NeedsNoComposer) {
    EXPECT_FALSE(ol::needsComposer());
}

// The menu is built ahead here (NanoOverlayRaise.h's Ahead), but not before a game's hook is there.
TEST(LinuxOverlayLayer, NoAppBehindWithoutAPlane) {
    EXPECT_EQ(ol::appBehind(), ol::AppBehind::Starting);
}

// The home that starts after the game takes over from it, with a plane or without.
TEST(LinuxOverlayLayer, EndsWithItsGame) { EXPECT_TRUE(ol::endsWithApp()); }

// thimsy-padd writes both at the button's press (core/Router.cpp), before the release that opens the menu.
TEST(LinuxOverlayLayer, TheButtonIsPaddsToTell) {
    EXPECT_STREQ(ol::pressKeys().down, "sys.thimsy.padd.fn");
    EXPECT_STREQ(ol::pressKeys().clean, "sys.thimsy.padd.fn_hold");
}

TEST(LinuxOverlayLayer, CreateRefusesAndClearsItsAnswer) {
    ol::Spec spec;
    spec.width = 1280;
    spec.height = 720;
    ol::Created made;
    made.width = 7;
    made.window = &made;
    EXPECT_FALSE(ol::create(spec, &made));
    EXPECT_EQ(made.window, nullptr);
    EXPECT_EQ(made.native, nullptr);
    EXPECT_EQ(made.width, 0);
    EXPECT_EQ(made.height, 0);
    EXPECT_FALSE(ol::create(spec, nullptr));
    EXPECT_FALSE(ol::ready());
}

TEST(LinuxOverlayLayer, CallsWithoutALayerDoNothing) {
    ol::show();
    ol::hide();
    ol::setCrop(10, 10, 200, 60, ol::Visibility::Show);
    ol::setCrop(0, 0, 0, 0, ol::Visibility::Hide);
    ol::setOpaque(true);
    EXPECT_FALSE(ol::ready());
    ol::destroy();   // no layer: the game pause is not touched (no platform is installed)
    EXPECT_FALSE(ol::ready());
}

TEST(LinuxOverlayLayer, TheGamePauseGetsNoGate) {
    EXPECT_FALSE(static_cast<bool>(ol::gamePauseGate()));
}

TEST(LinuxOverlayLayer, PresentWithoutALayerSwapsTheCallersSurface) {
    int display = 0, surface = 0;
    gSwaps = 0;
    EXPECT_TRUE(ol::present(&display, &surface));
    EXPECT_EQ(gSwaps, 1);
    EXPECT_EQ(gSwapDisplay, static_cast<EGLDisplay>(&display));
    EXPECT_EQ(gSwapSurface, static_cast<EGLSurface>(&surface));
}
