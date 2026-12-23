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

// The second screens' layers on the firmware (a second panel, or Dual Screen's): AL-05 moved this code here
// without changing it (docs/android-launcher/05-window-surface.md), out of NanoMenu.cpp, NanoMenuOverlay.cpp
// and NanoMenuRender.cpp; each function says where it was. Render thread, as before.

#define LOG_TAG "GammaOSNano"   // NanoMenu's tag, so the moved log lines read as before

#include <cutils/properties.h>
#include <stdlib.h>
#include <utils/Log.h>
#include <utils/SystemClock.h>
#include <utils/Timers.h>

#include <ui/DisplayMode.h>
#include <ui/DisplayState.h>
#include <ui/LayerStack.h>
#include <ui/PixelFormat.h>
#include <ui/Rect.h>
#include <ui/StaticDisplayInfo.h>

#include <gui/Surface.h>
#include <gui/SurfaceComposerClient.h>
#include <gui/SurfaceControl.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <algorithm>
#include <vector>

#include "NanoDisplayTargetSf.h"
#include "NanoMenu.h"
#include "NanoMenuDrm.h"
#include "platform/firmware/SfState.h"

namespace android {

using ui::DisplayMode;

EGLConfig nanoContextConfig(EGLDisplay display, EGLContext context);   // NanoMenuRender.cpp

// Shared code compares a layer stack's number with the one for "none".
static_assert(ui::INVALID_LAYER_STACK.id == nanodisplay::kBlankLayerStack);

// An external monitor is not a second panel (nanodisplay::isMonitor, as system_server decides it).
static bool nanoInternalDisplay(const PhysicalDisplayId& id) {
    ui::StaticDisplayInfo info;
    if (SurfaceComposerClient::getStaticDisplayInfo(id.value, &info) != NO_ERROR) return true;
    const bool external = info.connectionType != ui::DisplayConnectionType::Internal;
    const bool connected = nanodisplay::monitorConnected();
    const bool hasInfo = info.deviceProductInfo.has_value();
    const bool two = nanodisplay::twoPanels();
    // A monitor unplugged and still listed is no panel either (isGhostMonitor).
    return !nanodisplay::isMonitor(external, connected, hasInfo, two) &&
           !nanodisplay::isGhostMonitor(external, connected, hasInfo, two);
}

// hasSecondaryDisplay where the platform does not know its panels.
bool NanoMenu::sfSecondPanel() {
    if (mDualScreenCache < 0) {
        const std::vector<PhysicalDisplayId> ids = SurfaceComposerClient::getPhysicalDisplayIds();
        const int dual = std::count_if(ids.begin(), ids.end(), nanoInternalDisplay) > 1 ? 1 : 0;
        // Asked again while a monitor is in, or on its way out (its connector already reads
        // disconnected while SurfaceFlinger still lists it): a display the composer calls external on a
        // one-panel device.
        bool settled = !nanodisplay::monitorConnected();
        for (const PhysicalDisplayId& id : ids) {
            ui::StaticDisplayInfo info;
            if (!nanodisplay::twoPanels() && SurfaceComposerClient::getStaticDisplayInfo(id.value, &info) == NO_ERROR
                && info.connectionType != ui::DisplayConnectionType::Internal)
                settled = false;
        }
        if (settled) mDualScreenCache = dual;
        return dual == 1;
    }
    return mDualScreenCache == 1;
}

// setupSecondaryEglSurfaces where no other platform lights the second screen.
void NanoMenu::sfSetupSecondSurfaces() {
    int64_t t0 = systemTime(SYSTEM_TIME_MONOTONIC) / 1000000LL;

    const std::vector<PhysicalDisplayId> ids =
            SurfaceComposerClient::getPhysicalDisplayIds();
    // Called every frame until set up: remember a display set with no second panel (one being an
    // external monitor) instead of querying each display again.
    static size_t sNoSecondPanelFor = 0;
    if (ids.size() <= 1 || (!mDualPanel && ids.size() == sNoSecondPanelFor)) {
        return;
    }
    if (!mDualPanel && std::count_if(ids.begin(), ids.end(), nanoInternalDisplay) <= 1) {
        sNoSecondPanelFor = ids.size();
        return;
    }

    // Match the same primary_display port the readyToRun() path used so we
    // skip exactly the display the XMB renders on.
    int primaryPort = 0;
    {
        char p[PROPERTY_VALUE_MAX] = {};
        property_get("persist.gammaos.nano.primary_display", p, "0");
        primaryPort = atoi(p);
    }

    // wantAlpha=true: the secondary layer is RGBA now (focus ring shows a bottom app through its
    // transparent centre, and the CC dashboard alpha-force needs a writable alpha plane). The dual
    // screen panel is drawn like the primary: the context's own config (an EGL surface must match
    // its context's), on an opaque layer.
    EGLConfig config = mDualPanel ? nanoContextConfig(mDisplay, mContext) : getEglConfig(mDisplay, true);
    if (mDualPanel) {
        EGLint ctxId = 0, alpha = -1;
        eglQueryContext(mDisplay, mContext, EGL_CONFIG_ID, &ctxId);
        if (config) eglGetConfigAttrib(mDisplay, config, EGL_ALPHA_SIZE, &alpha);
        ALOGI("NanoMenu: dual screen panel surface: context config %d (alpha %d)", ctxId, alpha);
    }
    if (config == nullptr) {
        ALOGW("NanoMenu: secondary setup failed — no EGL config");
        return;
    }

    for (const PhysicalDisplayId& pid : ids) {
        const int port = static_cast<int>(pid.getPort());
        // Dual screen: the panel beside the monitor, which WindowManager owns (no projection, and
        // DisplayManager powers it with the monitor).
        if (mDualPanel ? pid.value != mDualPanelId : (port == primaryPort || !nanoInternalDisplay(pid)))
            continue;

        sp<IBinder> token = SurfaceComposerClient::getPhysicalDisplayToken(pid);
        if (token == nullptr) {
            ALOGW("NanoMenu: secondary port %d has no display token", port);
            continue;
        }

        // GammaOS: When nano restarts after exiting an SF/HWC-based app
        // (e.g. RetroArch), SurfaceFlinger may leave the secondary HWC
        // display in an inactive power state. dumpsys SurfaceFlinger shows
        // it as "Display 1 (inactive)" and the bottom screen stays blank
        // no matter what we render into it. Force the display ON here so
        // the HWC scans out our wallpaper surface. PowerMode::ON = 2 per
        // android.hardware.graphics.composer@2.1 IComposerClient.hal.
        if (!mDualPanel) SurfaceComposerClient::setDisplayPowerMode(token, 2);

        ui::DisplayState state;
        ui::LayerStack stack = ui::DEFAULT_LAYER_STACK;
        if (SurfaceComposerClient::getDisplayState(token, &state) == NO_ERROR) {
            stack = state.layerStack;
        } else {
            ALOGW("NanoMenu: secondary port %d getDisplayState failed", port);
            continue;
        }

        DisplayMode mode;
        if (SurfaceComposerClient::getActiveDisplayMode(token, &mode) != NO_ERROR) {
            ALOGW("NanoMenu: secondary port %d getActiveDisplayMode failed", port);
            continue;
        }

        ui::Size res = mode.resolution;
        if (mDualPanel && stack == ui::INVALID_LAYER_STACK) continue;   // not enabled yet: next frame
        if (mDualPanel && state.layerStackSpaceRect.getWidth() > 0 && state.layerStackSpaceRect.getHeight() > 0)
            res = ui::Size(state.layerStackSpaceRect.getWidth(), state.layerStackSpaceRect.getHeight());   // WindowManager's size
        // TRANSLUCENT (RGBA, no eOpaque), mirroring the top overlay layer (NanoMenu.cpp:1070): the CC
        // frames still fill the panel opaquely (they clear alpha=1 and force alpha=1 before the swap),
        // but this lets the focus-ring frame clear to alpha 0 so a bottom app shows through the ring's
        // transparent centre. With nothing behind the CC on this display, opaque vs translucent looks
        // identical for the dashboard.
        sp<SurfaceControl> sc = mSf->mSession->createSurface(
                String8("GammaOSNanoWallpaper"),
                res.getWidth(), res.getHeight(),
                mDualPanel ? PIXEL_FORMAT_RGBX_8888 : PIXEL_FORMAT_RGBA_8888,
                mDualPanel ? ISurfaceComposerClient::eOpaque : 0u);
        if (sc == nullptr || !sc->isValid()) {
            ALOGW("NanoMenu: secondary port %d createSurface failed", port);
            continue;
        }

        // Route to the secondary display's layer stack at top z so it
        // overrides bootanim (which uses STRATUM_BOOT_PROGRESS layers).
        SurfaceComposerClient::Transaction t;
        Rect bounds(0, 0, res.width, res.height);
        // Do NOT reset this port's projection to the physical size while a Dual-Stack app has
        // forced it to a TALL logical canvas (640x960): that clobbers DualStackController's tall
        // projection (the documented WM/SF desync), which then flips layerStackSpaceRect back to
        // 640x480 and defeats the Dual-Stack coverage stretch below (carousel drops to half). Let
        // DualStack own the projection while it is active; the coverage stretch fills the canvas.
        if (!mDualPanel && !property_get_bool("sys.gammaos.dualstack.active", false)) {
            t.setDisplayProjection(token, ui::ROTATION_0, bounds, bounds);
        }
        // Dual screen, the overlay: the Quick Menu over a game draws here (uiOnPanel), at the overlay's
        // own Z, above anything else on the panel (only the CPU Quick Menu goes higher).
        t.setLayer(sc, (mDualPanel && mOverlayMode) ? 0x7FFFFFF0 : 0x40000001);
        t.setLayerStack(sc, stack);
        t.show(sc);
        t.apply();

        sp<Surface> s = sc->getSurface();
        EGLSurface eglSurf = eglCreateWindowSurface(mDisplay, config, s.get(), nullptr);
        if (eglSurf == EGL_NO_SURFACE) {
            ALOGW("NanoMenu: secondary port %d eglCreateWindowSurface failed: 0x%x",
                  port, eglGetError());
            continue;
        }

        // Set the secondary surface to swap interval 0 (no vsync wait) so its
        // swap doesn't block the primary 60fps loop. The wallpaper still
        // animates smoothly because the render loop runs every frame; we just
        // don't artificially serialize on the secondary's vsync.
        // eglSwapInterval applies to the surface that is currently bound, so
        // we need to make the secondary current temporarily.
        EGLSurface prevDraw = eglGetCurrentSurface(EGL_DRAW);
        EGLSurface prevRead = eglGetCurrentSurface(EGL_READ);
        EGLContext prevCtx  = eglGetCurrentContext();
        if (eglMakeCurrent(mDisplay, eglSurf, eglSurf, mContext) == EGL_TRUE) {
            eglSwapInterval(mDisplay, 0);
            // Restore primary as current.
            eglMakeCurrent(mDisplay, prevDraw, prevRead, prevCtx);
        }

        mSf->mSecondaryDisplayTokens.push_back(token);
        mSf->mSecondaryWallpaperControls.push_back(sc);
        mSf->mSecondarySurfaces.push_back(s);
        mSecondaryEglSurfaces.push_back(eglSurf);
        mSecondaryAppliedLayerStacks.push_back(stack.id);
        mSecondaryCreatedSize.push_back({res.width, res.height});
        mSecondaryAppliedLssH.push_back(-1);   // stretch not yet applied (Dual-Stack coverage)

        int64_t now = systemTime(SYSTEM_TIME_MONOTONIC) / 1000000LL;
        ALOGI("NanoMenu: secondary EGL surface ready: port=%d layerStack=%u %dx%d at T+%lldms",
              port, stack.id, res.width, res.height, now);
    }

    if (!mSecondaryEglSurfaces.empty()) {
        // Tell bootanim to exit so it stops painting on the secondary display.
        // CRITICAL: do NOT set service.bootanim.exit — that property is also
        // nano's OWN exit signal, polled in threadLoop. Setting it here would
        // make nano shut itself down two frames after secondary setup. Use the
        // init ctl.stop command instead, which kills the bootanimation
        // service via init without touching the shared exit-signal property.
        property_set("ctl.stop", "bootanim");
        int64_t now = systemTime(SYSTEM_TIME_MONOTONIC) / 1000000LL;
        ALOGI("NanoMenu: secondary wallpaper setup complete (%zu surfaces, %lldms)",
              mSecondaryEglSurfaces.size(), now - t0);
    }
}

// The home's look at the second displays about every half second (threadLoop).
void NanoMenu::sfFollowSecondDisplays(bool monitorPlugged) {
    for (size_t i = 0; !monitorPlugged && i < mSf->mSecondaryDisplayTokens.size(); i++) {
        const sp<IBinder>& token = mSf->mSecondaryDisplayTokens[i];
        if (token == nullptr) continue;
        ui::DisplayState state;
        if (SurfaceComposerClient::getDisplayState(token, &state) != NO_ERROR) {
            continue;
        }
        // GammaOS: Re-assert PowerMode::ON on the secondary display.
        // Cheap idempotent call; cheap insurance against SF putting
        // the display to sleep mid-session (observed when returning
        // from RetroArch, dreamManager, or any policy that touches
        // non-default display power state). Without this, the
        // secondary display renders into a black HWC output even
        // though our EGL surface is swapping correctly.
        SurfaceComposerClient::setDisplayPowerMode(token, 2);
        // GammaOS: When returning to nano from an SF/HWC-based app
        // (e.g. RetroArch), DualStackController's teardown may
        // re-assign the secondary display's layer stack after our
        // setupSecondaryEglSurfaces() already read and applied the
        // stack on our SurfaceControl. The secondary display then
        // scans out a stack that has no layer, and the bottom
        // screen goes blank. Detect the drift and re-route our
        // wallpaper SurfaceControl to whatever stack the secondary
        // display is currently on. Same shape as the primary's
        // self-healing layer-stack reapply a few dozen lines up.
        if (i < mSecondaryAppliedLayerStacks.size()
                && i < mSf->mSecondaryWallpaperControls.size()
                && mSf->mSecondaryWallpaperControls[i] != nullptr
                && state.layerStack.id != mSecondaryAppliedLayerStacks[i]) {
            SurfaceComposerClient::Transaction lt;
            lt.setLayerStack(mSf->mSecondaryWallpaperControls[i],
                             state.layerStack);
            lt.apply();
            ALOGI("NanoMenu: secondary %zu layerStack %u → %u, reapplied",
                  i, mSecondaryAppliedLayerStacks[i],
                  state.layerStack.id);
            mSecondaryAppliedLayerStacks[i] = state.layerStack.id;
        }
        if (state.orientation == ui::ROTATION_0) continue;
        DisplayMode mode;
        if (SurfaceComposerClient::getActiveDisplayMode(token, &mode) != NO_ERROR) {
            continue;
        }
        ui::Size res = mode.resolution;
        Rect bounds(0, 0, res.width, res.height);
        SurfaceComposerClient::Transaction t;
        t.setDisplayProjection(token, ui::ROTATION_0, bounds, bounds);
        t.apply();
        ALOGI("NanoMenu: secondary display %zu rotated to %d, "
              "reset to ROTATION_0 (%dx%d)",
              i, static_cast<int>(state.orientation),
              res.width, res.height);
    }
}

// dualPanelTick's look at the panel's layer stack and size. true: its surface was made again.
bool NanoMenu::sfPanelMoved() {
    // DisplayManager can give the panel another layer stack after a connect.
    const int64_t now = uptimeMillis();
    if (now - mPanelStackCheckMs >= 500 && !mSf->mSecondaryDisplayTokens.empty() &&
        mSf->mSecondaryDisplayTokens[0] != nullptr && !mSf->mSecondaryWallpaperControls.empty() &&
        !mSecondaryAppliedLayerStacks.empty()) {
        mPanelStackCheckMs = now;
        ui::DisplayState st;
        if (SurfaceComposerClient::getDisplayState(mSf->mSecondaryDisplayTokens[0], &st) == NO_ERROR &&
            st.layerStack != ui::INVALID_LAYER_STACK) {   // blanked or not enabled yet
            if (st.layerStack.id != mSecondaryAppliedLayerStacks[0]) {
                SurfaceComposerClient::Transaction t;
                t.setLayerStack(mSf->mSecondaryWallpaperControls[0], st.layerStack);
                t.apply();
                ALOGI("NanoMenu: panel layerStack %u -> %u", mSecondaryAppliedLayerStacks[0], st.layerStack.id);
                mSecondaryAppliedLayerStacks[0] = st.layerStack.id;
            }
            // The display's size is not the surface's: the screens exchanged roles and the surface was made
            // while the display still had the other screen's size (dualcrash52). Made again at the size it
            // has now, once that has settled (the same on two looks in a row); no added work otherwise.
            const int shownW = (int)st.layerStackSpaceRect.getWidth();
            const int shownH = (int)st.layerStackSpaceRect.getHeight();
            if (!mSecondaryCreatedSize.empty() &&
                nanodisplay::secondSurfaceStale(mSecondaryCreatedSize[0].first, mSecondaryCreatedSize[0].second, shownW,
                                                shownH, mSecondarySeenSize.first, mSecondarySeenSize.second)) {
                mSecondarySeenSize = {0, 0};
                rebuildSecondarySurfaces(shownW, shownH);
                return true;   // made again there, UI back on it; the layers follow on the next frame
            }
            mSecondarySeenSize = {shownW, shownH};
        }
    }
    return false;
}

bool NanoMenu::sfHasSecondLayers() const { return !mSf->mSecondaryWallpaperControls.empty(); }

// For the overlay's hide, which takes them down in the same transaction (platform/seams/OverlayLayer.h).
std::vector<void*> NanoMenu::sfSecondLayers() const {
    std::vector<void*> secondaries;
    secondaries.reserve(mSf->mSecondaryWallpaperControls.size());
    for (const auto& sc : mSf->mSecondaryWallpaperControls) secondaries.push_back(sc.get());
    return secondaries;
}

// All of them shown or hidden in one transaction.
void NanoMenu::sfShowSecondLayers(bool on) {
    SurfaceComposerClient::Transaction t;
    for (const auto& sc : mSf->mSecondaryWallpaperControls) {
        if (sc == nullptr) continue;
        if (on) t.show(sc); else t.hide(sc);
    }
    t.apply();
}

// renderControlCenterFrame's stretch.
void NanoMenu::sfStretchPanel() {
    if (!mSf->mSecondaryWallpaperControls.empty()
            && !mSf->mSecondaryDisplayTokens.empty()
            && !mSecondaryCreatedSize.empty()
            && mSf->mSecondaryWallpaperControls[0] != nullptr
            && mSf->mSecondaryDisplayTokens[0] != nullptr) {
        ui::DisplayState st;
        if (SurfaceComposerClient::getDisplayState(mSf->mSecondaryDisplayTokens[0], &st) == NO_ERROR) {
            const int lssW = (int)st.layerStackSpaceRect.getWidth();
            const int lssH = (int)st.layerStackSpaceRect.getHeight();
            const int cw = mSecondaryCreatedSize[0].first;
            const int ch = mSecondaryCreatedSize[0].second;
            if (lssW > 0 && lssH > 0 && cw > 0 && ch > 0) {
                SurfaceComposerClient::Transaction t;
                t.setMatrix(mSf->mSecondaryWallpaperControls[0],
                            (float)lssW / (float)cw, 0.0f, 0.0f, (float)lssH / (float)ch);
                t.apply();
            }
        }
    }
}

// render()'s stretch.
void NanoMenu::sfStretchSecondLayers() {
    for (size_t i = 0; i < mSf->mSecondaryWallpaperControls.size()
                    && i < mSf->mSecondaryDisplayTokens.size()
                    && i < mSecondaryCreatedSize.size()
                    && i < mSecondaryAppliedLssH.size(); i++) {
        if (mSf->mSecondaryWallpaperControls[i] == nullptr
                || mSf->mSecondaryDisplayTokens[i] == nullptr) continue;
        ui::DisplayState st;
        if (SurfaceComposerClient::getDisplayState(mSf->mSecondaryDisplayTokens[i], &st) != NO_ERROR)
            continue;
        const int lssW = (int)st.layerStackSpaceRect.getWidth();
        const int lssH = (int)st.layerStackSpaceRect.getHeight();
        const int cw = mSecondaryCreatedSize[i].first;
        const int ch = mSecondaryCreatedSize[i].second;
        if (lssW <= 0 || lssH <= 0 || cw <= 0 || ch <= 0) continue;
        const float sx = (float)lssW / (float)cw;
        const float sy = (float)lssH / (float)ch;
        // REASSERT the stretch every tick, not just when lssH changes. A display reconfigure
        // (an app taking display 0 on launch, or a resume from sleep) resets the secondary
        // surface's transform back to identity while its logical size is UNCHANGED; the old
        // skip-if-unchanged then never re-applied, leaving the Control Center squished into the
        // top half of the panel (user: "stretched/squished, like dualstack mode"). setMatrix is a
        // cheap idempotent ~4Hz transaction, so reassert unconditionally and only log on a real move.
        SurfaceComposerClient::Transaction t;
        t.setMatrix(mSf->mSecondaryWallpaperControls[i], sx, 0.0f, 0.0f, sy);
        t.apply();
        if (lssH != mSecondaryAppliedLssH[i]) {
            mSecondaryAppliedLssH[i] = lssH;
            ALOGI("nano ds-cover: secondary %zu stretch buf %dx%d -> canvas %dx%d (sx=%.2f sy=%.2f)",
                  i, cw, ch, lssW, lssH, sx, sy);
        }
    }
}

// The Surfaces and the layers go, after the EGL surfaces on them.
void NanoMenu::sfReleaseSecondLayers() {
    mSf->mSecondarySurfaces.clear();
    if (!mSf->mSecondaryWallpaperControls.empty()) {
        SurfaceComposerClient::Transaction t;
        for (const auto& sc : mSf->mSecondaryWallpaperControls) if (sc != nullptr) t.reparent(sc, nullptr);
        t.apply();
        mSf->mSecondaryWallpaperControls.clear();
    }
}

void NanoMenu::sfForgetSecondDisplays() { mSf->mSecondaryDisplayTokens.clear(); }

}  // namespace android
