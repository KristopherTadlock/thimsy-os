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

// The Linux overlay layer (platform/seams/OverlayLayer.h): not available yet (CU-OVERLAY-SEAM-4).
//
// The layer is the plane hook's (docs/linux/overlay.md 2A.3, 2A.4, 4.4, section 10): Nano renders with
// EGL on the render node into the hook's dumb buffers (or, on VOP2, its own AFBC buffers) imported as
// EGLImage render targets, waits for each frame's fence before `frame <idx>`, and sends `show` and
// `hide` on its connection to /run/thimsy/overlay.sock; the hook inside the game puts the buffer on a
// spare display plane in the game's own flip. That is OVERLAY-NANO's
// (nano/platform/linux/display/DisplayOverlayPlane.cpp), together with `main_linux --overlay`. Until
// then available() is false, create() refuses, and the other calls do nothing; main_linux refuses
// --overlay (G9-17), so no shared code reaches them on Linux today.
//
// What is written now, and stays: the layer's state (Book, the seam's rules) under one lock, and the
// gate's hand-over to the game pause. create() gives LinuxGamePause the layer's gate
// (LinuxGamePause::setGate, overlay.md 2A.8), destroy() opens the gate and takes it back. The hand-over
// runs outside this file's lock, because the gate is called with the game pause's lock held and takes
// this one (one lock order: the pause's, then the layer's).

#define LOG_TAG "ThimsyOverlay"

#include "platform/seams/OverlayLayer.h"

#include <EGL/egl.h>

#include <mutex>
#include <utility>

#include <log/log.h>

#include "GamePause.h"
#include "NanoPlatform.h"

namespace nanoseam {
namespace overlaylayer {

namespace {

std::mutex gMu;
Book gBook;  // guarded by gMu

// Sends one verb to the hook on the overlay's connection; false when it could not be sent.
// TODO(OVERLAY-NANO): DisplayOverlayPlane's overlay.sock connection (non-blocking, as the game
// pause's stage verbs are). There is none yet, so every verb is refused. The refusal is logged once
// per layer (create clears it), never per frame: present() sends `frame` on every overlay frame.
bool gLoggedNoHook = false;  // guarded by gMu

bool sendToHook(const char* verb) {
    if (!gLoggedNoHook) {
        gLoggedNoHook = true;
        ALOGI("overlay layer: no hook connection; `%s` not sent (and no later verb is logged)", verb);
    }
    return false;
}

// The gate's verbs: `pause on` and `pause off` (overlay.md 2A.5). Called with LinuxGamePause's lock
// held (GamePause.h), so it never waits and never calls back into the pause.
bool gateTo(bool on) {
    std::lock_guard<std::mutex> lock(gMu);
    if (!gBook.created()) return false;           // no layer, no connection to send it on
    if (!gBook.gate(on)) return true;             // already so
    if (sendToHook(on ? "pause on" : "pause off")) return true;
    gBook.gate(!on);                              // not sent: the hook's gate is as it was
    return false;
}

// Gives the platform's game pause the layer's gate, or takes it back with an empty one. Never with
// gMu held (the lock order above).
void handGateToGamePause(Gate gate) {
    nanoplat::GamePause* pause = nanoplat::get().pause.get();
    auto* linuxPause = dynamic_cast<nanolinux::gamepause::LinuxGamePause*>(pause);
    if (linuxPause == nullptr) {
        ALOGW("overlay layer: the platform's game pause is not Linux's; its gate is not handed over");
        return;
    }
    linuxPause->setGate(std::move(gate));
}

}  // namespace

// TODO(OVERLAY-NANO): true when the stage started this process with the hook's socket
// (THIMSY_STAGE_SOCK and THIMSY_OVERLAY_SOCK set, overlay.md 4.4) and EGL on the render node is up.
bool available() { return false; }

bool create(const Spec& /*spec*/, Created* out) {
    if (out == nullptr) return false;
    *out = Created();
    if (!available()) {
        ALOGI("overlay layer: not available on Linux yet (OVERLAY-NANO)");
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(gMu);
        if (!gBook.create()) return false;   // one layer per process
        gLoggedNoHook = false;
        // TODO(OVERLAY-NANO): connect to the hook, take its `buffers` (2A.3), import them into
        // spec.eglDisplay and spec.eglContext as EGLImage render targets, make the first current and
        // fill out->width and out->height from the game's CRTC. out->window stays null.
    }
    handGateToGamePause(gamePauseGate());
    return true;
}

bool ready() {
    std::lock_guard<std::mutex> lock(gMu);
    return gBook.created();
}

void show() {
    std::lock_guard<std::mutex> lock(gMu);
    if (gBook.show()) sendToHook("show");
}

void hide(void* const* /*also*/, size_t /*alsoCount*/) {
    std::lock_guard<std::mutex> lock(gMu);
    if (gBook.hide()) sendToHook("hide");   // the hook lifts its gate on `hide` too (2A.6)
}

// The crop is not the hook's: its plane shows the whole menu buffer, transparent around a banner
// (TODO(OVERLAY-QM): banners over a game on Linux). The visibility goes as show() and hide().
void setCrop(int /*left*/, int /*top*/, int /*right*/, int /*bottom*/, Visibility vis) {
    std::lock_guard<std::mutex> lock(gMu);
    if (vis == Visibility::Show && gBook.show()) sendToHook("show");
    else if (vis == Visibility::Hide && gBook.hide()) sendToHook("hide");
}

void setOpaque(bool opaque) {
    std::lock_guard<std::mutex> lock(gMu);
    // TODO(OVERLAY-NANO): the menu buffer's alpha form (2A.3 `buffers`): opaque lets the hook use a
    // plane format without alpha where the plane has one.
    gBook.setOpaque(opaque);
}

bool present(void* eglDisplay, void* eglSurface) {
    {
        std::lock_guard<std::mutex> lock(gMu);
        if (gBook.created()) {
            gBook.present();
            // TODO(OVERLAY-NANO): fence, `frame <idx>`, the next render target current.
            return sendToHook("frame");
        }
    }
    // No layer: the caller drew on its own window surface (OverlayLayer.h).
    return eglSwapBuffers(static_cast<EGLDisplay>(eglDisplay), static_cast<EGLSurface>(eglSurface)) == EGL_TRUE;
}

Gate gamePauseGate() {
    {
        std::lock_guard<std::mutex> lock(gMu);
        if (!gBook.created()) return Gate();
    }
    return [](bool on) { return gateTo(on); };
}

void destroy() {
    bool had = false;
    {
        std::lock_guard<std::mutex> lock(gMu);
        had = gBook.created();
        if (had && gBook.gateClosed()) sendToHook("pause off");   // the game is never left gated
        gBook.destroy();
    }
    if (had) handGateToGamePause(Gate());
}

}  // namespace overlaylayer
}  // namespace nanoseam
