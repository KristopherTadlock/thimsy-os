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

// The firmware's overlay layer (platform/seams/OverlayLayer.h): a SurfaceFlinger layer. Every call here
// is the transaction NanoMenu made itself before CU-OVERLAY-SEAM, moved verbatim: readyToRun's
// overlay branch (NanoMenu.cpp), overlayInit's, overlayShow's deferred and overlayHide's show and hide
// (NanoMenuOverlay.cpp, NanoMenuRender.cpp's render()), overlayApplyPresentMode's opacity, the
// overlay's eglSwapBuffers in render(), and the RG DS focus ring's and the parked banner's swap, show,
// crop and hide (NanoMenuRender.cpp). No behaviour change: each is still one transaction.
//
// The layer and its Surface are held here from create to destroy. NanoMenu keeps its own references
// (mFlingerSurfaceControl, mFlingerSurface) for the display follow's calls that stay in shared code
// (CU-OVERLAY-SEAM-3), and its teardown drops them, then calls destroy, so the last reference goes at
// the same point of the teardown as before (after eglDestroySurface, before eglTerminate).

#define LOG_TAG "GammaOSNano"   // NanoMenu's tag, so the moved log lines read as before

#include "platform/seams/OverlayLayer.h"

#include "NanoOverlayRaise.h"   // FocusedFor

#include <EGL/egl.h>
#include <cutils/properties.h>
#include <android/native_window.h>   // ANATIVEWINDOW_FRAME_RATE_* for setFrameRate
#include <gui/LayerState.h>
#include <gui/Surface.h>
#include <gui/SurfaceComposerClient.h>
#include <gui/SurfaceControl.h>
#include <ui/LayerStack.h>
#include <ui/PixelFormat.h>
#include <ui/Rect.h>
#include <utils/Log.h>
#include <utils/String8.h>
#include <utils/SystemClock.h>
#include <utils/StrongPointer.h>

namespace nanoseam {
namespace overlaylayer {

using android::layer_state_t;
using android::sp;
using android::String8;
using android::Surface;
using android::SurfaceComposerClient;
using android::SurfaceControl;

namespace {

// The overlay's layer and its Surface. Render thread only (OverlayLayer.h). Held by pointers that are
// never freed, so no SurfaceControl destructor runs among the static destructors at exit (the gralloc
// teardown order the threadLoop's cleanup comment describes); destroy() lets them go in the teardown.
sp<SurfaceControl>& gLayer = *new sp<SurfaceControl>();
sp<Surface>& gWindow = *new sp<Surface>();

}  // namespace

bool available() { return true; }

bool needsComposer() { return true; }

// SurfaceFlinger would have to be asked for the app's layers to know its picture: focus is told for nothing.
// Render thread only, as every call here.
AppBehind appBehind() {
    if (!property_get_bool("persist.gammaos.nano.raise.small_set", true)) return AppBehind::NotAsked;
    static android::overlayraise::FocusedFor focus;
    char app[PROPERTY_VALUE_MAX] = {}, launch[PROPERTY_VALUE_MAX] = {};
    if (property_get_bool("sys.gammaos.nano.app_launched", false)) property_get("sys.gammaos.gamepad.fg_pkg", app, "");
    property_get("sys.gammaos.nano.launch_begun", launch, "");   // set at each launch, before the old app closes
    return focus.up(android::uptimeMillis(), app, launch) ? AppBehind::Up : AppBehind::Starting;
}

bool endsWithApp() { return false; }

PressKeys pressKeys() { return {}; }   // PhoneWindowManager does not tell yet (TODO.md, CU-QUICK-RAISE-6)

bool create(const Spec& spec, Created* out) {
    if (out == nullptr) return false;
    *out = Created();
    if (gLayer != nullptr || spec.composer == nullptr) return false;
    sp<SurfaceComposerClient> session = static_cast<SurfaceComposerClient*>(spec.composer);

    // Overlay mode: a TRANSLUCENT layer (RGBA, no eOpaque) so the
    // SurfaceFlinger-blurred running app shows through the transparent
    // regions of the XMB. Home mode keeps the opaque RGBX fast path.
    sp<SurfaceControl> control = session->createSurface(
        String8("GammaOSNanoOverlay"),
        spec.width, spec.height,
        android::PIXEL_FORMAT_RGBA_8888,
        0u);
    if (control == nullptr) {
        ALOGE("overlay: createSurface failed (%dx%d)", spec.width, spec.height);
        return false;
    }

    SurfaceComposerClient::Transaction t;
    // Overlay must not retarget the display projection (the running app
    // owns it); only the home instance forces the projection/size.
    // A very high Z so the overlay sits above app + system windows.
    t.setLayer(control, 0x7FFFFFF0);
    t.setLayerStack(control, android::ui::LayerStack::fromValue(spec.layerStack));
    // Overlay starts HIDDEN (resident, shown on power-hold). The home
    // instance shows immediately.
    t.hide(control);
    // Universal perf hint: vote 60fps on the overlay layer so the vendor's
    // frame-deadline DVFS (e.g. MTK FPSGo) can boost for it like a foreground
    // app. Overlay only (the home is DRM-direct). No-op where unhonored.
    if (spec.voteFrameRate) {
        t.setFrameRate(control, 60.0f,
                       ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT,
                       ANATIVEWINDOW_CHANGE_FRAME_RATE_ONLY_IF_SEAMLESS);
        ALOGI("perf: setFrameRate(60) voted on overlay layer");
    }
    t.apply();

    sp<Surface> s = control->getSurface();
    // Overlay: one extra dequeueable buffer (quadruple buffering). With the
    // GammaOS color transform active, SF client-composites every frame and
    // releases the producer's buffer only when its GPU pass finishes, so
    // nano's dequeue is paced by that release. Traced on the Brick: the
    // pipeline has two stable phases - queue-ahead (presents 60fps) and
    // release-paced (~50fps, dequeueBuffer blocking 7-18ms mid-frame) - and
    // which one the post-game raise lands in was a per-run coin toss. The
    // extra buffer absorbs the phase offset so the queue-ahead state is the
    // only equilibrium. Costs one frame of input latency on the menu only.
    s->setMaxDequeuedBufferCount(3);

    gLayer = control;
    gWindow = s;
    out->window = static_cast<void*>(s.get());
    out->native = static_cast<void*>(control.get());
    out->width = spec.width;
    out->height = spec.height;
    return true;
}

bool ready() { return gLayer != nullptr; }

void show() {
    if (gLayer == nullptr) return;
    SurfaceComposerClient::Transaction t;
    t.show(gLayer);
    t.apply();
}

void hide(void* const* also, size_t alsoCount) {
    if (gLayer == nullptr) return;
    SurfaceComposerClient::Transaction t;
    t.hide(gLayer);
    // The other layers go in the same transaction, atomically with the overlay (overlayHide: the
    // Dual Screen bottom panel's, so its opaque RGBX panel never covers the resumed game's bottom
    // screen).
    for (size_t i = 0; also != nullptr && i < alsoCount; i++) {
        sp<SurfaceControl> sc = static_cast<SurfaceControl*>(also[i]);
        t.hide(sc);
    }
    t.apply();
}

// The parked banner's crop with its show or hide, one transaction as renderParkedBanner and
// bannerLayerRelease made it (NanoMenuRender.cpp). An empty rectangle is android::Rect(), no crop.
void setCrop(int left, int top, int right, int bottom, Visibility vis) {
    if (gLayer == nullptr) return;
    SurfaceComposerClient::Transaction t;
    t.setCrop(gLayer, right > left && bottom > top ? android::Rect(left, top, right, bottom) : android::Rect());
    if (vis == Visibility::Show) t.show(gLayer);
    else if (vis == Visibility::Hide) t.hide(gLayer);
    t.apply();
}

void setOpaque(bool opaque) {
    if (gLayer == nullptr) return;
    SurfaceComposerClient::Transaction()
        .setFlags(gLayer,
                  opaque ? layer_state_t::eLayerOpaque : 0u,
                  layer_state_t::eLayerOpaque)
        // Belt-and-braces: make sure no background blur is requested on
        // this layer (nano never sets one, but blur with nothing behind
        // the launcher wallpaper would be pure SF GPU waste).
        .setBackgroundBlurRadius(gLayer, 0)
        .apply();
}

bool present(void* eglDisplay, void* eglSurface) {
    return eglSwapBuffers(static_cast<EGLDisplay>(eglDisplay), static_cast<EGLSurface>(eglSurface)) == EGL_TRUE;
}

// Android's pause is the app freezer (GamePause's `appctl`), not a gate in the game.
Gate gamePauseGate() { return Gate(); }

void destroy() {
    gWindow.clear();
    gLayer.clear();
}

}  // namespace overlaylayer
}  // namespace nanoseam
