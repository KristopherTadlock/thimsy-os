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

// The Linux overlay layer (platform/seams/OverlayLayer.h): the plane hook's menu plane
// (OVERLAY-NANO; docs/linux/overlay.md 2A.3, 2A.4, 4.4, section 10; DECISIONS.md CU-OVERLAY-NANO).
//
// Available only in `nano --overlay` started by thimsy-stage (main_linux.cpp: THIMSY_STAGE_SOCK and
// THIMSY_OVERLAY_SOCK set), whose plane (display/DisplayOverlayPlane.h) serves overlay.sock from the
// process's start. Everywhere else (the home, the platform tests) available() is false, create()
// refuses, and the other calls do nothing (CU-OVERLAY-SEAM-4).
//
// The layer's state is the seam's Book under one lock; each change is passed to the plane:
//   - create: the plane's canvas at the hook's buffers' size when they came already, else the size
//     a relayout carried from this launch's earlier overlay (sys.thimsy.overlay.layout), else the size
//     predicted from the output (DisplayOverlayPlane.h predictSize; Q-1-docked: the TV's mode when
//     docked). There is no window: Nano draws into the canvas, which stays bound over its pbuffer.
//     The turn is the panel's rotation the home published (ORIENT, NanoCanvasTurn.h).
//     The game pause gets the layer's gate (LinuxGamePause::setGate, overlay.md 2A.8);
//   - show, hide (and setCrop's visibility), the gate: `show`, `hide`, `pause on`, `pause off`, in
//     order with the frames; the heartbeat runs while the menu is shown or the gate holds;
//   - present: the canvas into a free menu buffer, fenced, then `frame <idx>` (the plane);
//   - setOpaque: the opaque form (the overlay as the launcher), whose picture stays on the screen after
//     the game (`keep on`, CU-ARCD-19);
//   - destroy: the gate opened, the plane's GL objects dropped, the gate taken back.
// The gate's hand-over runs outside this file's lock, because the gate is called with the game
// pause's lock held and takes this one (one lock order: the pause's, then the layer's, then the
// plane's). Each render-thread call first lets the plane do its GL work (pump), outside the lock.

#define LOG_TAG "ThimsyOverlay"

#include "platform/seams/OverlayLayer.h"

#include <EGL/egl.h>

#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

#include <cutils/properties.h>
#include <log/log.h>

#include "GamePause.h"
#include "MonitorModes.h"       // kMonitorModeProp: the mode the home holds the monitor at
#include "NanoCanvasTurn.h"
#include "NanoOrientToken.h"  // orienttoken::turnFor: Nano's own Screen Orientation, Auto too
#include "NanoPlatform.h"
#include "display/Display.h"
#include "display/DisplayOverlayPlane.h"
#include "thimsy/padd_protocol.h"   // the function button's keys

namespace nanoseam {
namespace overlaylayer {

namespace {

namespace plane = nanolinux::overlayplane;

constexpr const char* kDrmSysfs = "/sys/class/drm";

std::mutex gMu;
Book gBook;                   // guarded by gMu
bool gLoggedNoHook = false;   // guarded by gMu: a refused verb is logged once per layer

// The plane while this process is the overlay, else null.
plane::PlaneLayer* planeIfAny() { return plane::overlayProcess() ? plane::processPlane() : nullptr; }

// Sends one verb to the hook; false when it could not be sent. gMu held.
bool sendToHook(const char* verb) {
    plane::PlaneLayer* p = planeIfAny();
    if (p != nullptr && p->sendVerb(verb)) return true;
    if (!gLoggedNoHook) {
        gLoggedNoHook = true;
        ALOGI("overlay layer: no hook connection; `%s` not sent (and no later verb is logged)", verb);
    }
    return false;
}

// The Book's visibility and gate, for the plane's heartbeat. gMu held.
void tellActivity() {
    if (plane::PlaneLayer* p = planeIfAny()) p->setActivity(gBook.shown(), gBook.gateClosed());
}

// The render thread's GL work for the plane (OverlayLayer.h: every call but the gate is made there).
void pumpPlane() {
    if (plane::PlaneLayer* p = planeIfAny()) p->pump();
}

// The gate's verbs: `pause on` and `pause off` (overlay.md 2A.5). Called with LinuxGamePause's lock
// held (GamePause.h), on any thread, so it never waits and never calls back into the pause.
bool gateTo(bool on) {
    std::lock_guard<std::mutex> lock(gMu);
    if (!gBook.created()) return false;           // no layer, no connection to send it on
    if (!gBook.gate(on)) return true;             // already so
    // Not sent means no hook is connected (a game making its video again), and one that went lifted its
    // gate (2A.6). What was asked for stands, and the next hook is told it (CU-OVERLAY-NANO-11).
    const bool sent = sendToHook(on ? "pause on" : "pause off");
    tellActivity();
    return sent;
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
    // Parity item 20's turn/rotation lines go on the same connection, given and taken with the gate.
    // Read before the move: setGate takes the Gate by value, which leaves this one empty.
    const bool connected = static_cast<bool>(gate);
    linuxPause->setGate(std::move(gate));
    nanolinux::gamepause::setKeepPicture(connected ? +[](bool keep) {
        if (plane::PlaneLayer* p = planeIfAny()) p->keepPicture(keep);
    } : nullptr);
    if (connected) {
        linuxPause->setVerbSender([](const std::string& line) {
            std::lock_guard<std::mutex> lock(gMu);
            return gBook.created() && sendToHook(line.c_str());
        });
    } else {
        linuxPause->setVerbSender(nullptr);
    }
}

std::string storeValue(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

}  // namespace

// Only in `nano --overlay` with its plane serving overlay.sock (main_linux.cpp, overlay.md 4.4).
bool available() { return planeIfAny() != nullptr; }

bool needsComposer() { return false; }

// Each launch starts a new overlay process, so each game's first raise would build the whole menu.
AppBehind appBehind() {
    plane::PlaneLayer* p = planeIfAny();
    return p != nullptr && p->connected() && p->bufferSize().w > 0 ? AppBehind::Up : AppBehind::Starting;
}

bool endsWithApp() { return true; }   // thimsy-stage ends it with the game

PressKeys pressKeys() { return {thimsy::padd::kFnKey, thimsy::padd::kFnHoldKey}; }   // thimsy-padd's

bool create(const Spec& spec, Created* out) {
    if (out == nullptr) return false;
    *out = Created();
    plane::PlaneLayer* p = planeIfAny();
    if (p == nullptr) {
        ALOGI("overlay layer: not available (only `nano --overlay` started by thimsy-stage has one)");
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(gMu);
        if (!gBook.create()) return false;   // one layer per process
        gLoggedNoHook = false;
    }
    // The size: the hook's buffers (the game's CRTC mode) when they came already, else the hook's size
    // an earlier overlay of this launch was laid out again for (the hook retries its connection only
    // once a second, so its `buffers` often come after this layout; CU-OVERLAY-NANO-4), else the mode
    // of the output the game runs on (CU-OVERLAY-NANO-3). A later difference lays the overlay out again.
    plane::Size size = p->bufferSize();
    if (size.w <= 0 || size.h <= 0) size = p->carriedSize();
    if (size.w <= 0 || size.h <= 0) {
        const char* launch = getenv(plane::kLaunchJsonEnv);
        size = plane::predictSize(kDrmSysfs, storeValue(nanolinux::display::kOutputKey),
                                  storeValue(nanolinux::monitormodes::kMonitorModeProp),
                                  plane::launchTakesFirstMode(launch && *launch ? launch : plane::kLaunchJson));
    }
    plane::GpuFactory factory = plane::processGpuFactory();
    std::unique_ptr<plane::Gpu> gpu = factory ? factory(spec.eglDisplay, spec.eglContext) : nullptr;
    if (!gpu || !p->attach(std::move(gpu), size.w, size.h)) {
        ALOGE("overlay layer: no render target at %dx%d", size.w, size.h);
        std::lock_guard<std::mutex> lock(gMu);
        gBook.destroy();
        return false;
    }
    out->width = size.w;
    out->height = size.h;
    // ORIENT (W40-D4a) and parity item 20: the buffers are at the game's mode, the panel's own, so
    // the Quick Menu is drawn turned by the panel's rotation (Display.h kRotationKey; 0 on an
    // output) plus Nano's own Screen Orientation, independent of the game's turn, as Android's
    // rule 1 shows the overlay at Nano's orientation; Auto takes the accelerometer's turn now
    // (kAccelTurnKey, IIO-ACCEL), as Display.cpp turns the home. On a monitor neither turns it.
    {
        const int panel = android::canvasturn::normalized(
            atoi(storeValue(nanolinux::display::kRotationKey).c_str()));
        const std::string shown = storeValue(nanolinux::display::kShownKey);
        const bool onMonitor = !shown.empty() && shown != nanolinux::display::kPanelOutput;
        const int home = onMonitor ? 0
                                   : android::orienttoken::turnFor(
                                         storeValue(nanolinux::display::kHomeOrientationKey),
                                         atoi(storeValue(nanolinux::display::kAccelTurnKey).c_str()));
        out->homeTurnDeg = android::canvasturn::normalized(home);
        out->turnDeg = android::canvasturn::contentTurn(panel, home);
    }
    ALOGI("overlay layer: made, %dx%d, drawn into the plane's canvas turned %d degrees (%d of them Screen Orientation)",
          size.w, size.h, out->turnDeg, out->homeTurnDeg);
    handGateToGamePause(gamePauseGate());
    return true;
}

bool ready() {
    // overlayShow asks before it draws a raise's first frame, and dualPanelTick before each frame is
    // drawn: the buffers are in by then, and the frame starts on the canvas (CU-OVERLAY-NANO-1).
    if (plane::PlaneLayer* p = planeIfAny()) {
        p->pump();
        p->bindCanvas();
    }
    std::lock_guard<std::mutex> lock(gMu);
    return gBook.created();
}

void show() {
    pumpPlane();
    std::lock_guard<std::mutex> lock(gMu);
    if (gBook.show()) {
        sendToHook("show");
        tellActivity();
    }
}

void hide(void* const* /*also*/, size_t /*alsoCount*/) {
    pumpPlane();
    std::lock_guard<std::mutex> lock(gMu);
    if (gBook.hide()) {
        sendToHook("hide");   // the hook lifts its gate on `hide` too (2A.6)
        tellActivity();
    }
}

// The crop is not the hook's: its plane (or path (c)'s quad) shows the whole menu buffer, which the
// parked banner clears transparent around the banner, so the picture is Android's (CU-W40-D3-4: no
// banner-sized plane, the cost of a whole transparent plane for a banner's 2 to 4 s is Z6's device
// check). The visibility goes as show() and hide().
void setCrop(int /*left*/, int /*top*/, int /*right*/, int /*bottom*/, Visibility vis) {
    pumpPlane();
    std::lock_guard<std::mutex> lock(gMu);
    if (vis == Visibility::Show && gBook.show()) {
        sendToHook("show");
        tellActivity();
    } else if (vis == Visibility::Hide && gBook.hide()) {
        sendToHook("hide");
        tellActivity();
    }
}

void setOpaque(bool opaque) {
    pumpPlane();
    std::lock_guard<std::mutex> lock(gMu);
    if (gBook.setOpaque(opaque)) {
        // The overlay as the launcher draws the whole screen: the buffers go out opaque, on every path.
        if (plane::PlaneLayer* p = planeIfAny()) p->setOpaque(opaque);
    }
}

bool present(void* eglDisplay, void* eglSurface) {
    plane::PlaneLayer* p = nullptr;
    {
        std::lock_guard<std::mutex> lock(gMu);
        if (gBook.created()) {
            gBook.present();
            p = planeIfAny();
        }
    }
    // Outside gMu: present() may wait (kFreeWaitMs) for the hook to give a buffer back, and the gate
    // must not wait behind it.
    if (p != nullptr) return p->present();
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
        if (had) tellActivity();
    }
    if (!had) return;
    if (plane::PlaneLayer* p = planeIfAny()) p->detach();
    handGateToGamePause(Gate());
}

}  // namespace overlaylayer
}  // namespace nanoseam
