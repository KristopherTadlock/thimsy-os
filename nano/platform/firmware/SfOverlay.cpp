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

// The overlay's and the home's layer on the firmware, following SurfaceFlinger's displays: AL-05 moved this
// code here without changing it (docs/android-launcher/05-window-surface.md). overlayUpdateSurfaceSize,
// resizeFlingerSurface, followDisplay0 and resizeMainSurface were in NanoMenuOverlay.cpp,
// overlayCaptureInProcess in NanoMenuRender.cpp, and sfDisplayIds in NanoMenu.cpp's parked loop. Render
// thread, as before.

#define LOG_TAG "GammaOSNano"   // NanoMenu's tag, so the moved log lines read as before

#include <cutils/properties.h>
#include <inttypes.h>
#include <stdint.h>
#include <string.h>
#include <utils/Log.h>
#include <utils/SystemClock.h>
#include <utils/Timers.h>

#include <ui/DisplayMode.h>
#include <ui/DisplayState.h>
#include <ui/GraphicBuffer.h>
#include <ui/LayerStack.h>
#include <ui/PixelFormat.h>
#include <ui/Rect.h>

#include <gui/DisplayCaptureArgs.h>
#include <gui/LayerState.h>
#include <gui/Surface.h>
#include <gui/SurfaceComposerClient.h>
#include <gui/SurfaceControl.h>
#include <gui/SyncScreenCaptureListener.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

#include <string>
#include <vector>

#include "NanoDisplayTargetSf.h"
#include "NanoDockState.h"
#include "NanoMenu.h"
#include "NanoMenuDrm.h"
#include "platform/firmware/SfState.h"

namespace android {

void NanoMenu::overlayUpdateSurfaceSize() {
    if (!mOverlayMode || mSf->mDisplayToken == nullptr || mSf->mFlingerSurface == nullptr) return;
    ui::DisplayState state;
    if (SurfaceComposerClient::getDisplayState(mSf->mDisplayToken, &state) != NO_ERROR) return;
    // Cache the rotation BEFORE the size-unchanged early-return below: touchMapRaw
    // reads mOverlayRotation to follow a forced-portrait rotation over a landscape
    // panel. (A 90<->270 flip keeps the logical size but still rotates the axes.)
    mOverlayRotation = (int)state.orientation;
    // GammaOS hardware rotation key: on a swivel device the physical panel rotation is authoritative.
    // SurfaceFlinger's reported display orientation is NOT reliable here: on a square panel it reads
    // 0 on a clean boot, but after an app has driven the WMS logical rotation to 90 and exited it can
    // report 1 - and composing the rotate prop ON TOP of that double-rotated the overlay (the "works
    // on clean boot, breaks after app launch/exit" bug). So when the rotate feature is enabled we set
    // the overlay rotation SOLELY from sys.gammaos.rotate.state (the same signal
    // PhoneWindowManager/DisplayRotation use), ignoring state.orientation entirely. Both the render
    // matrix and touchMapRaw key off mOverlayRotation, so render and touch stay consistent.
    int renderSelfRot = mOverlayRotation;   // default: match SF orientation (non-rotate devices)
    if (property_get_bool("persist.gammaos.rotate.enabled", false)) {
        // Physical panel rotation from the authoritative rotate state prop.
        int physical = 0;
        if (property_get_int32("sys.gammaos.rotate.state", 0) == 1) {
            const int deg = property_get_int32("persist.gammaos.rotate.degrees", 90);
            physical = (deg == 270) ? 3 : (deg == 180) ? 2 : 1;
        }
        // Touch un-rotation follows the FULL physical rotation: nano reads raw evdev touch in panel
        // coordinates and its content appears at the physical rotation on screen.
        mOverlayRotation = physical;
        // Render self-rotation must COMPENSATE for what SurfaceFlinger already applies. On the nano
        // home (no app) SF keeps the display at orientation 0, so nano self-rotates the full amount.
        // Over a rotated app SF applies its own display transform (state.orientation != 0) to every
        // layer including nano's, so nano must self-rotate only the DIFFERENCE, or it double-rotates
        // and the overlay goes blank/upside-down (the "overlay over the app is blank at 90" bug).
        renderSelfRot = (physical - (int)state.orientation) & 3;
    }
    // Dual screen: the UI on the panel beside the game is upright, whatever the monitor does.
    if (mUiOnPanel) {
        mOverlayRotation = 0;
        renderSelfRot = 0;
    }
    // Turn nano's own rendering to match, compensating for any SurfaceFlinger display transform.
    nanoSetOverlayRenderRotation(renderSelfRot);
    // Instrumentation for the seamless-rotation work: log only on a change so the sequence during a
    // rotate is readable (physical from the rotate prop, SF orientation from getDisplayState, and the
    // resulting self-rotation nano applies). With SF pinned at 0 while the overlay is up this should
    // read sf=0 and renderSelfRot==physical, matching the seamless cold-boot path.
    {
        static int sLastLoggedRot = -100;
        const int packed = (mOverlayRotation << 8) | ((int)state.orientation << 4) | (renderSelfRot & 0xf);
        if (packed != sLastLoggedRot) {
            sLastLoggedRot = packed;
            ALOGI("nano rotate: physical=%d sf_orient=%d renderSelfRot=%d (lw=%d lh=%d)",
                  mOverlayRotation, (int)state.orientation, renderSelfRot,
                  (int)state.layerStackSpaceRect.getWidth(),
                  (int)state.layerStackSpaceRect.getHeight());
        }
    }
    const int lw = (int)state.layerStackSpaceRect.getWidth();
    const int lh = (int)state.layerStackSpaceRect.getHeight();
    if (lw <= 0 || lh <= 0) return;
    resizeMainSurface(lw, lh);
}

// Nano's surface at a new size: on a rotation (overlayUpdateSurfaceSize), or on another display
// (followDisplay0).
bool NanoMenu::resizeFlingerSurface(int lw, int lh) {
    if (mSf->mFlingerSurface == nullptr || lw <= 0 || lh <= 0) return false;
    displayMoved();   // the first frame on the new surface may wait on the display: not a stall
    // The display's logical size changed (a rotation, e.g. nano forced portrait, or another display).
    // We must land a producer buffer of the NEW size so SurfaceFlinger composites
    // us over the whole rotated display. setBuffersDimensions alone is not enough:
    // the GLES driver caches the window geometry at eglCreateWindowSurface time and
    // re-asserts it on every dequeue, so it clobbers a bare setBuffersDimensions and
    // keeps handing out landscape (1920x1080) buffers. SF then crops that square and
    // parks it in a corner of the portrait panel (observed on RK3576: source_crop
    // 840,0,1920,1080 -> display_frame 0,840,1080,1920). Recreate the EGL window
    // surface after resizing the ANativeWindow so the driver re-reads the new
    // dimensions and allocates portrait (1080x1920) buffers that fill the display.
    // A native window can host only ONE EGLSurface at a time, so the old surface
    // must be torn down before the new one is created: creating first fails with
    // EGL_BAD_ALLOC (the window is still connected to the old producer). Unbind the
    // context, destroy the old surface, resize the ANativeWindow, then recreate.
    const int prevW = mWidth, prevH = mHeight;
    EGLConfig config = getEglConfig(mDisplay, mOverlayMode);
    eglMakeCurrent(mDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (mSurface != EGL_NO_SURFACE) {
        eglDestroySurface(mDisplay, mSurface);
        mSurface = EGL_NO_SURFACE;
    }
    // Resize the SurfaceControl's BLASTBufferQueue to the new size. This is the
    // consumer (SurfaceFlinger) side: the layer's queue was created at the surface
    // creation size (1920x1080), and SF only latches buffers that match the queue
    // size. Without this, a portrait (1080x1920) buffer is produced but never
    // latched, so SF keeps compositing the last landscape buffer - the menu renders
    // and swaps but the panel is frozen on a stale frame (landscape-native sizes
    // happen to match, so only portrait wedged). updateDefaultBufferSize forwards to
    // BLASTBufferQueue::update so producer and consumer agree on the new geometry.
    if (mSf->mFlingerSurfaceControl != nullptr)
        mSf->mFlingerSurfaceControl->updateDefaultBufferSize((uint32_t)lw, (uint32_t)lh);
    // Use USER dimensions, not buffer (request) dimensions: eglCreateWindowSurface
    // sizes the surface from NATIVE_WINDOW_DEFAULT_WIDTH/HEIGHT, which reads the
    // user dimensions and otherwise falls back to the SurfaceControl's creation
    // size (1920x1080). setBuffersDimensions only sets the request size, so the
    // driver kept making landscape surfaces. User dimensions also drive dequeue,
    // so the whole pipeline (EGL surface + buffers) matches the portrait display.
    native_window_set_buffers_user_dimensions(mSf->mFlingerSurface.get(), lw, lh);
    EGLSurface ns = eglCreateWindowSurface(mDisplay, config, mSf->mFlingerSurface.get(), nullptr);
    if (ns == EGL_NO_SURFACE) {
        // Fall back to a surface at the previous size so rendering keeps going.
        ALOGE("nano overlay: eglCreateWindowSurface failed at %dx%d (0x%x); "
              "restoring %dx%d", lw, lh, eglGetError(), prevW, prevH);
        if (mSf->mFlingerSurfaceControl != nullptr)
            mSf->mFlingerSurfaceControl->updateDefaultBufferSize((uint32_t)prevW, (uint32_t)prevH);
        native_window_set_buffers_user_dimensions(mSf->mFlingerSurface.get(), prevW, prevH);
        ns = eglCreateWindowSurface(mDisplay, config, mSf->mFlingerSurface.get(), nullptr);
        if (ns == EGL_NO_SURFACE) {
            ALOGE("nano overlay: fallback surface create failed (0x%x)", eglGetError());
            return false;
        }
        eglMakeCurrent(mDisplay, ns, ns, mContext);
        if (mOverlayMode) eglSwapInterval(mDisplay, 0);
        mSurface = ns;
        return false;
    }
    eglMakeCurrent(mDisplay, ns, ns, mContext);
    // Overlay pacing is swap-interval 0 (the threadLoop top-up sleep drives frames),
    // matching the creation path in NanoMenu.cpp.
    if (mOverlayMode) eglSwapInterval(mDisplay, 0);
    mSurface = ns;

    // Trust the actual surface geometry the driver gave us.
    EGLint qw = lw, qh = lh;
    eglQuerySurface(mDisplay, mSurface, EGL_WIDTH, &qw);
    eglQuerySurface(mDisplay, mSurface, EGL_HEIGHT, &qh);
    mDisplaySizeChangedMs.store((long)uptimeMillis());
    ALOGI("nano overlay: display logical size %dx%d -> recreated surface %dx%d (was %dx%d)",
          lw, lh, qw, qh, prevW, prevH);
    mWidth = qw; mHeight = qh;
    mDisplayDirty = true;
    mMonitorFresh = false;   // dual screen: no frame at the new size yet
    return true;
}

// NanoDisplayTarget.h: keep Nano on the display showing layer stack 0. A monitor plugged in becomes
// that display, with the panel off (docked) or beside it (dual screen mode, setDualPanel); unplugged,
// the panel is it again.
// The home re-creates its surface at the display's mode (a monitor's can still change after it
// connects); the overlay follows the display's logical size through overlayUpdateSurfaceSize.
// Also re-applies the layer stack when DisplayManager reassigns it (port 1 can start at layer stack
// 1 and become 2).
void NanoMenu::followDisplay0() {
    if (mSf->mDisplayToken == nullptr || mSf->mFlingerSurfaceControl == nullptr) return;
    // Shorter than the home's ~480 ms check, so each check sees the display as it is now.
    const int64_t now = uptimeMillis();
    if (now - mDisplayFollowMs < 250) return;
    mDisplayFollowMs = now;
    const std::vector<PhysicalDisplayId> ids = SurfaceComposerClient::getPhysicalDisplayIds();
    const nanodisplay::Choice c = nanodisplay::sfChoose(ids);
    const bool shownBefore = mDisplayShown;
    mDisplayShown = c.target >= 0 && c.shown;
    if (mDisplayShown != shownBefore) displayMoved();   // the screens went off or came back
    if (c.target < 0 || !c.shown) return;   // asleep: no display shows layer stack 0, nothing changed
    const sp<IBinder> token = SurfaceComposerClient::getPhysicalDisplayToken(ids[c.target]);
    ui::DisplayState state;
    if (token == nullptr || SurfaceComposerClient::getDisplayState(token, &state) != NO_ERROR) return;
    // The second screen: the panel beside a monitor, or, with the built-in screen as the main screen,
    // the monitor beside it (swaproles49: the roles are the same, the screens exchanged). Worked out
    // from the displays there are now, at every look (dockwake52: a monitor unplugged while the device
    // slept is still listed after the wake; nanodisplay::Display::ghost). A panel blanked beside the
    // monitor turns dual screen on only once it shows something, but does not turn it off: around sleep
    // the screens blank one after the other (keepDual).
    const nanodock::Screens screens = nanodock::derive(c, mainScreenNow() == "panel", mDualPanel,
                                                   c.blankSecond >= 0 && ids[c.blankSecond].value == mDualPanelId);
    if (screens.monitorGone != mMonitorGoneLogged) {
        mMonitorGoneLogged = screens.monitorGone;
        ALOGI("NanoMenu: a monitor that is no longer connected is still listed; %s",
              screens.monitorGone ? "ignoring it, the built-in screen is the main screen" : "it is gone from the list");
    }
    if (nanodock::secondScreenGone(mDualPanel, screens))
        ALOGI("NanoMenu: the second screen is gone: back to a single screen, the menus on the main screen");
    if (!screens.keepDual) setDualPanel(screens.dual, screens.dual ? ids[screens.secondIndex].value : 0);
    // The panel as the main screen: Nano is on it as on a handheld, with the monitor as the second screen.
    if (screens.monitorSecond != mMonitorSecond) {
        mMonitorSecond = screens.monitorSecond;
        if (mMonitorSecond)
            ALOGI("NanoMenu: the monitor is the second screen%s", screens.secondIsMonitor ? "; Nano draws its second-screen UI there"
                                                                              : " (for now: Nano draws nothing there)");
    }
    if (c.monitor != mTargetMonitor) {
        displayMoved();
        mTargetMonitor = c.monitor;
        // A second panel's layers (wallpaper, Control Center) hide while a monitor is the screen:
        // one of them can be on the layer stack the monitor now shows.
        if (!mSf->mSecondaryWallpaperControls.empty()) {
            SurfaceComposerClient::Transaction t;
            for (const auto& sc : mSf->mSecondaryWallpaperControls) {
                if (sc == nullptr) continue;
                if (panelsOff()) t.hide(sc);
                else t.show(sc);
            }
            t.apply();
        }
        // A touch across the change: let the panel's contacts go while the monitor is the screen
        // (its events are dropped, the lift included), and read them afresh once it is back.
        if (panelsOff()) {
            std::vector<int> fds;
            for (const auto& [fd, p] : mTouchPanels) fds.push_back(fd);
            for (int fd : fds) touchPanelGone(fd);
        } else {
            touchResync(-1);
        }
    }
    const bool moved = token != mSf->mDisplayToken;
    if (moved) {
        ALOGI("NanoMenu: drawing on display %" PRIu64 "%s", ids[c.target].value,
              c.monitor ? " (monitor)" : "");
        mSf->mDisplayToken = token;
        displayMoved();
    }
    if (state.layerStack.id != mAppliedLayerStack) {
        displayMoved();
        SurfaceComposerClient::Transaction t;
        t.setLayerStack(mSf->mFlingerSurfaceControl, state.layerStack);
        t.apply();
        ALOGI("NanoMenu: layerStack changed %u -> %u, reapplied", mAppliedLayerStack, state.layerStack.id);
        mAppliedLayerStack = state.layerStack.id;
    }
    if (mOverlayMode || !(moved || c.monitor)) return;
    ui::DisplayMode mode;
    if (SurfaceComposerClient::getActiveDisplayMode(token, &mode) != NO_ERROR) return;
    const int w = mode.resolution.width, h = mode.resolution.height;
    if (moved && !c.monitor) {   // the panel: Nano sets its projection, as at start
        SurfaceComposerClient::Transaction t;
        t.setDisplayProjection(token, ui::ROTATION_0, Rect(0, 0, w, h), Rect(0, 0, w, h));
        t.apply();
    }
    resizeMainSurface(w, h);
}

// resizeFlingerSurface for the target's own surface, wherever the UI is (uiToPanel).
void NanoMenu::resizeMainSurface(int w, int h) {
    const bool onPanel = mUiOnPanel;
    const int cw = onPanel ? mMonitorUiSize.first : mWidth;
    const int ch = onPanel ? mMonitorUiSize.second : mHeight;
    if (w == cw && h == ch) return;
    if (onPanel) swapUiSurface(false);
    resizeFlingerSurface(w, h);
    if (onPanel) swapUiSurface(true);
}

GLuint NanoMenu::overlayCaptureInProcess(int* outW, int* outH) {
    const std::vector<PhysicalDisplayId> ids =
            SurfaceComposerClient::getPhysicalDisplayIds();
    if (ids.empty()) return 0;
    // The display the overlay is on (followDisplay0: a monitor while one is the screen).
    followDisplay0();
    DisplayId did = ids.front();
    for (const PhysicalDisplayId& pid : ids)
        if (SurfaceComposerClient::getPhysicalDisplayToken(pid) == mSf->mDisplayToken) { did = pid; break; }

    gui::CaptureArgs args;
    sp<SyncScreenCaptureListener> listener = new SyncScreenCaptureListener();
    if (ScreenshotClient::captureDisplay(did, args, listener) != NO_ERROR)
        return 0;
    ScreenCaptureResults res = listener->waitForResults();
    if (!res.fenceResult.ok() || res.buffer == nullptr) return 0;

    sp<GraphicBuffer> buf = res.buffer;
    void* base = nullptr;
    if (buf->lock(GraphicBuffer::USAGE_SW_READ_OFTEN, &base) != NO_ERROR || !base)
        return 0;
    const int w = (int)buf->getWidth();
    const int h = (int)buf->getHeight();
    const int stride = (int)buf->getStride();

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    if (stride == w) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, base);
    } else {
        // GLES2 has no GL_UNPACK_ROW_LENGTH; repack rows tightly.
        std::vector<uint8_t> tight((size_t)w * h * 4);
        const uint8_t* src = (const uint8_t*)base;
        for (int y = 0; y < h; y++)
            memcpy(&tight[(size_t)y * w * 4], src + (size_t)y * stride * 4, (size_t)w * 4);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, tight.data());
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    buf->unlock();
    if (outW) *outW = w;
    if (outH) *outH = h;
    return tex;
}

// The parked loop's look at the displays (their physical ids).
std::vector<uint64_t> NanoMenu::sfDisplayIds() {
    std::vector<uint64_t> ids;
    for (const PhysicalDisplayId& id : SurfaceComposerClient::getPhysicalDisplayIds())
        ids.push_back(id.value);
    return ids;
}

bool NanoMenu::sfMonitorListed() { return nanodisplay::monitorListed(); }

}  // namespace android
