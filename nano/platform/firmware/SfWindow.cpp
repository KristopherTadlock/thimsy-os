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

// Nano's own window on the firmware: a layer of SurfaceFlinger's. AL-05 moved this code here from
// NanoMenu.cpp without changing it (docs/android-launcher/05-window-surface.md): readyToRun's
// SurfaceFlinger path is sfMakeWindow, and initSurfaceFlingerPath came whole. The same calls in the same
// order with the same arguments, on the render thread as before.
//
// Files named Sf*.cpp here hold NanoMenu's own SurfaceFlinger code. Linux and the Android app do not
// build them (feature::kCompositor); the headless host does, against stand-ins (test/host/Makefile).

#define LOG_TAG "GammaOSNano"   // NanoMenu's tag, so the moved log lines read as before

#include <binder/IServiceManager.h>
#include <cutils/properties.h>
#include <string.h>
#include <unistd.h>
#include <utils/Log.h>
#include <utils/SystemClock.h>
#include <utils/Timers.h>

#include <ui/DisplayMode.h>
#include <ui/DisplayState.h>
#include <ui/LayerStack.h>
#include <ui/PixelFormat.h>
#include <ui/Rect.h>

#include <gui/ISurfaceComposer.h>
#include <gui/Surface.h>
#include <gui/SurfaceComposerClient.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <vector>

#include "NanoDisplayTargetSf.h"
#include "NanoMenu.h"
#include "NanoMenuDrm.h"
#include "platform/firmware/SfState.h"
#include "platform/seams/OverlayLayer.h"   // the overlay's layer (CU-OVERLAY-SEAM)

namespace android {

using ui::DisplayMode;

bool nanoForceSfPath();   // NanoMenu.cpp

void NanoMenu::initSurfaceFlingerPath() {
    if (!mDrmBootPath) return;

    {
        sp<IServiceManager> sm = defaultServiceManager();
        const String16 name("SurfaceFlinger");
        while (sm->checkService(name) == nullptr) {
            usleep(10000);
        }
    }

    mSf->mSession = new SurfaceComposerClient();
    mSf->mSession->linkToComposerDeath(mSf->death(this));

    const std::vector<PhysicalDisplayId> ids = SurfaceComposerClient::getPhysicalDisplayIds();
    if (ids.empty()) {
        ALOGE("initSurfaceFlingerPath: no displays");
        return;
    }

    const nanodisplay::Choice choice = nanodisplay::sfChoose(ids);
    const PhysicalDisplayId chosenId = ids[choice.target];
    mTargetMonitor = choice.monitor;

    mSf->mDisplayToken = SurfaceComposerClient::getPhysicalDisplayToken(chosenId);
    if (mSf->mDisplayToken == nullptr) {
        ALOGE("initSurfaceFlingerPath: no display token");
        return;
    }

    ui::DisplayState chosenDisplayState;
    ui::LayerStack chosenLayerStack = ui::DEFAULT_LAYER_STACK;
    if (SurfaceComposerClient::getDisplayState(mSf->mDisplayToken, &chosenDisplayState) == NO_ERROR) {
        chosenLayerStack = chosenDisplayState.layerStack;
    }
    mAppliedLayerStack = chosenLayerStack.id;

    DisplayMode displayMode;
    if (SurfaceComposerClient::getActiveDisplayMode(mSf->mDisplayToken, &displayMode) != NO_ERROR) {
        ALOGE("initSurfaceFlingerPath: getActiveDisplayMode failed");
        return;
    }

    ui::Size resolution = displayMode.resolution;
    sp<SurfaceControl> control = mSf->mSession->createSurface(
        String8("GammaOSNano"), resolution.getWidth(), resolution.getHeight(),
        PIXEL_FORMAT_RGBX_8888, ISurfaceComposerClient::eOpaque);

    SurfaceComposerClient::Transaction t;
    Rect forcedRes(0, 0, resolution.width, resolution.height);
    Rect physRes(0, 0, displayMode.resolution.width, displayMode.resolution.height);
    // A monitor's projection is WindowManager's (it is display 0).
    if (!mTargetMonitor) t.setDisplayProjection(mSf->mDisplayToken, ui::ROTATION_0, forcedRes, physRes);
    t.setLayer(control, 0x40000001);
    t.setLayerStack(control, chosenLayerStack);
    t.apply();

    sp<Surface> s = control->getSurface();
    // Overlay: extra buffer depth - see the twin call in readyToRun's SF block
    // for the full rationale (phase-bistable dequeue pacing under the SF client
    // composite).
    if (mOverlayMode) s->setMaxDequeuedBufferCount(3);
    EGLConfig config = getEglConfig(mDisplay, mOverlayMode);   // the context's (readyToRun)
    EGLSurface sfSurface = eglCreateWindowSurface(mDisplay, config, s.get(), nullptr);
    eglMakeCurrent(mDisplay, sfSurface, sfSurface, mContext);
    // Overlay: don't vsync-block in eglSwapBuffers. SurfaceFlinger latches on
    // its own vsync regardless (no tearing); the clock-based top-up sleep in
    // threadLoop paces submission. With interval 1 a frame that took a hair
    // over 16.7ms stalled to the NEXT vsync (33ms) - the scroll judder.
    // overlayShow switches to interval 1 in wallpaper mode.
    if (mOverlayMode) eglSwapInterval(mDisplay, 0);
    eglDestroySurface(mDisplay, mSurface);
    mSurface = sfSurface;
    mSf->mFlingerSurfaceControl = control;
    mSf->mFlingerSurface = s;

    EGLint w, h;
    eglQuerySurface(mDisplay, mSurface, EGL_WIDTH, &w);
    eglQuerySurface(mDisplay, mSurface, EGL_HEIGHT, &h);
    mWidth = w; mHeight = h;

    mDrmBootPath = false;
    ALOGD("NanoMenu: deferred SF init done, display %dx%d", mWidth, mHeight);
}

// readyToRun's end on the SurfaceFlinger path: the real surface, in place of the pbuffer the start was
// drawn on.
status_t NanoMenu::sfMakeWindow() {
    auto tlog = [](const char*) {};
    tlog("waiting for SF");
    // Overlay mode can start before SurfaceFlinger is up (e.g. the resident
    // service launches at boot_completed while the home nano still owns the
    // DRM-direct display and SF has not been needed yet). Wait for SF rather
    // than failing, so the overlay is ready by the time an app launches and
    // SF takes over the display.
    if (mOverlayMode || nanoForceSfPath()) {
        sp<IServiceManager> sm = defaultServiceManager();
        const String16 sfName("SurfaceFlinger");
        int waited = 0;
        while (sm->checkService(sfName) == nullptr) {
            usleep(100000);
            waited += 100;
            if ((waited % 5000) == 0)
                ALOGI("overlay: waiting for SurfaceFlinger (%dms)", waited);
        }
    }
    mSf->mSession = new SurfaceComposerClient();
    mSf->mSession->linkToComposerDeath(mSf->death(this));
    tlog("SurfaceComposerClient ready");

    std::vector<PhysicalDisplayId> ids = SurfaceComposerClient::getPhysicalDisplayIds();
    if (ids.empty() && (mOverlayMode || nanoForceSfPath())) {
        // Displays not enumerated yet; poll until SF reports them.
        int waited = 0;
        while (ids.empty() && waited < 30000) {
            usleep(100000);
            waited += 100;
            ids = SurfaceComposerClient::getPhysicalDisplayIds();
        }
    }
    if (ids.empty()) { ALOGE("No displays found"); return NAME_NOT_FOUND; }

    // One screen at a time: the display showing layer stack 0 (NanoDisplayTarget.h).
    const nanodisplay::Choice choice = nanodisplay::sfChoose(ids);
    const PhysicalDisplayId chosenId = ids[choice.target];
    mTargetMonitor = choice.monitor;
    // The second screen: the panel beside a monitor, or the monitor beside the built-in screen while
    // that is the main screen (nanodisplay::secondScreen).
    const nanodisplay::SecondScreen sec = nanodisplay::secondScreen(choice, mainScreenNow() == "panel");
    setDualPanel(sec.index >= 0, sec.index >= 0 ? ids[sec.index].value : 0);

    mSf->mDisplayToken = SurfaceComposerClient::getPhysicalDisplayToken(chosenId);
    if (mSf->mDisplayToken == nullptr) return NAME_NOT_FOUND;

    ui::DisplayState chosenDisplayState;
    ui::LayerStack chosenLayerStack = ui::DEFAULT_LAYER_STACK;
    if (SurfaceComposerClient::getDisplayState(mSf->mDisplayToken, &chosenDisplayState) == NO_ERROR) {
        chosenLayerStack = chosenDisplayState.layerStack;
    }
    mAppliedLayerStack = chosenLayerStack.id;

    DisplayMode displayMode;
    if (SurfaceComposerClient::getActiveDisplayMode(mSf->mDisplayToken, &displayMode) != NO_ERROR)
        return NO_INIT;

    ui::Size resolution = displayMode.resolution;
    sp<SurfaceControl> control;
    sp<Surface> s;
    if (mOverlayMode) {
        // The overlay's layer comes from the overlay layer seam (platform/seams/OverlayLayer.h;
        // Android: platform/firmware/OverlayLayerSf.cpp, NanoMenu's own transaction moved there
        // verbatim, CU-OVERLAY-SEAM): a TRANSLUCENT layer (RGBA, no eOpaque) so the running app
        // shows through the transparent regions of the XMB, at a very high Z on the chosen
        // display's layer stack, created HIDDEN (resident, shown on a summon), with the 60 fps vote
        // and one extra dequeueable buffer. It never retargets the display projection (the running
        // app owns it). This is the SurfaceFlinger path: the layer must give a window to draw on.
        nanoseam::overlaylayer::Spec spec;
        spec.width = resolution.getWidth();
        spec.height = resolution.getHeight();
        spec.layerStack = chosenLayerStack.id;
        spec.voteFrameRate = property_get_bool("persist.gammaos.nano.perf.framerate", true);
        spec.composer = mSf->mSession.get();
        spec.eglDisplay = mDisplay;
        spec.eglContext = mContext;
        nanoseam::overlaylayer::Created made;
        if (!nanoseam::overlaylayer::create(spec, &made) || made.window == nullptr) {
            ALOGE("overlay: no overlay layer");
            return NO_INIT;
        }
        control = static_cast<SurfaceControl*>(made.native);
        s = static_cast<Surface*>(made.window);
    } else {
        // Home mode: the opaque RGBX fast path.
        control = mSf->mSession->createSurface(
            String8("GammaOSNano"),
            resolution.getWidth(), resolution.getHeight(),
            PIXEL_FORMAT_RGBX_8888,
            ISurfaceComposerClient::eOpaque);

        SurfaceComposerClient::Transaction t;
        Rect forcedRes(0, 0, resolution.width, resolution.height);
        Rect physRes(0, 0, displayMode.resolution.width, displayMode.resolution.height);
        // Only the home instance forces the projection/size.
        if (!mTargetMonitor) {   // a monitor's is WindowManager's (display 0)
            t.setDisplayProjection(mSf->mDisplayToken, ui::ROTATION_0, forcedRes, physRes);
        }
        t.setLayer(control, 0x40000001);
        t.setLayerStack(control, chosenLayerStack);
        // Explicitly show the layer. createSurface usually creates a
        // visible SurfaceControl on Android 14, but the 2026-05-13 boot
        // path change (StartPropertySetThread no longer fires bootanim
        // on the nano route) leaves the primary display with no boot-time
        // layer chain. On the Brick (Allwinner A133 + sunxi HWC) the
        // SurfaceFlinger composition output then shows pure black for the
        // QR libretro loop even though NanoMenu is calling
        // eglSwapBuffers, because the layer's visibility flag never got
        // flipped on by anything else. Mirrors what
        // setupSecondaryEglSurfaces() already does for the wallpaper
        // SurfaceControl.
        // The home instance shows immediately.
        t.show(control);
        char dsActive[PROPERTY_VALUE_MAX] = {};
        property_get("sys.gammaos.dualstack.active", dsActive, "0");
        if (!strcmp(dsActive, "1")) {
            property_set("sys.gammaos.dualstack.active", "0");
            property_set("sys.gammaos.nano.clear_forced_size", "1");
        }
        t.apply();

        s = control->getSurface();
    }
    EGLConfig config = getEglConfig(mDisplay, mOverlayMode);
    EGLSurface sfSurface = eglCreateWindowSurface(mDisplay, config, s.get(), nullptr);
    eglMakeCurrent(mDisplay, sfSurface, sfSurface, mContext);
    // Overlay: swap interval 0 + the threadLoop top-up sleep paces frames;
    // a vsync-blocking swap turned any frame a hair over 16.7ms into a
    // 33ms one (see the pacing comment in threadLoop). overlayShow switches
    // to interval 1 in wallpaper mode (overlayApplyPresentMode).
    if (mOverlayMode) eglSwapInterval(mDisplay, 0);
    eglDestroySurface(mDisplay, mSurface);
    mSurface = sfSurface;
    mSf->mFlingerSurfaceControl = control;
    mSf->mFlingerSurface = s;

    EGLint w, h;
    eglQuerySurface(mDisplay, mSurface, EGL_WIDTH, &w);
    eglQuerySurface(mDisplay, mSurface, EGL_HEIGHT, &h);
    mWidth = w; mHeight = h;

    drmSetupZeroCopy(mDisplay);

    ALOGD("NanoMenu: SF surface ready %dx%d (pre-init complete)", mWidth, mHeight);
    tlog("SF surface switch done");
    return NO_ERROR;
}

std::shared_ptr<SfState> NanoMenu::sfNewState() { return std::make_shared<SfState>(); }

const void* NanoMenu::sfLayer() const { return mSf->mFlingerSurfaceControl.get(); }

// threadLoop's teardown, after the EGL surface on it has gone.
void NanoMenu::sfReleaseWindow() {
    mSf->mFlingerSurface.clear();
    mSf->mFlingerSurfaceControl.clear();
}

}  // namespace android
