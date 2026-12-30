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

// The overlay layer seam (CU-OVERLAY-SEAM; docs/linux/overlay.md 3.2 and section 10, phase O2): the
// layer the overlay process (Android's `gammaos-nano --overlay`, Linux's `nano --overlay`) draws the
// Quick Menu, the button map and its pop-ups on, over a running game or app. Shared code calls these
// functions for the layer's life, its visibility, its crop, its opacity and its frames, and never the
// platform's compositor itself:
//   - NanoMenu.cpp's readyToRun creates it (create) and its teardown lets it go (destroy);
//   - NanoMenuOverlay.cpp's overlayInit, overlayShow, overlayHide, overlayApplyPresentMode and the
//     Dual Screen monitor layer's show and hide (dualPanelTick) call ready, hide, show and setOpaque;
//   - NanoMenuRender.cpp's render() presents each overlay frame (present) and shows the layer after
//     the first frame of a raise is on it (show; the "A2" deferred show);
//   - NanoMenuRender.cpp's RG DS focus ring over the top app (renderTopFocusRing, hideTopFocusRing)
//     and the parked banner over an app (renderParkedBanner, bannerLayerRelease) present their frame
//     and show, crop and hide the same layer (present, show, hide, setCrop).
//
// The implementations:
//   - Android (platform/firmware/OverlayLayerSf.cpp): a SurfaceFlinger layer. The transactions
//     NanoMenu made before are moved there verbatim: a translucent RGBA layer at Z 0x7FFFFFF0 on the
//     chosen display's layer stack, created hidden, with the 60 fps vote and one extra dequeueable
//     buffer. No behaviour change.
//   - Linux (platform/linux/OverlayLayer.cpp): the plane hook's layer (OVERLAY-NANO,
//     platform/linux/display/DisplayOverlayPlane.h), available only in `nano --overlay` started by
//     thimsy-stage. Nano renders with EGL on the render node into a canvas, copied into buffers shared
//     over /run/thimsy/overlay.sock with the plane hook inside the game (libthimsy-plane), which puts
//     them on a spare display plane (overlay.md 2A.3, 2A.4, 4.4). create() reports the layer's own
//     size and no window.
//   - Host (platform/host/FakeOverlayLayer.cpp): a fake that records each call as an event.
//
// One layer per process. Every function is called from Nano's render thread (the thread that runs
// readyToRun and threadLoop) and returns without waiting for the compositor: Android's transactions
// are applied without waiting, and Linux's verbs go out on a non-blocking socket. A call before
// create, or after destroy, does nothing. No platform type appears here; the void* members below are
// documented per platform.
//
// No per-frame cost while the layer is hidden: present() is called only for frames the overlay draws,
// and it reads no key or file.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <functional>

namespace nanoseam {
namespace overlaylayer {

// What the layer is made with.
struct Spec {
    int width = 0;               // the layer's size in pixels (Android: the chosen display's mode)
    int height = 0;
    uint32_t layerStack = 0;     // Android: the chosen display's layer stack; ignored elsewhere
    bool voteFrameRate = false;  // vote 60 fps on the layer for the vendor's frame-deadline DVFS
                                 // (Android: setFrameRate; persist.gammaos.nano.perf.framerate,
                                 // read by the caller); ignored elsewhere
    void* composer = nullptr;    // Android: the process's android::SurfaceComposerClient*
                                 // (NanoMenu::mSession), which owns the layer; ignored elsewhere
    void* eglDisplay = nullptr;  // the overlay's EGLDisplay and EGLContext: Linux imports its render
    void* eglContext = nullptr;  // targets into them (OVERLAY-NANO); ignored on Android
};

// What create made. Every pointer stays valid until destroy(); the caller may hold its own references.
struct Created {
    void* window = nullptr;  // the native window the caller makes its EGL window surface on (Android:
                             // the layer's android::Surface*). Null where the layer has its own render
                             // targets (Linux): present() then makes the next one current.
    void* native = nullptr;  // Android: the layer's android::SurfaceControl*, for the Android-only
                             // calls shared code still makes on it (the layer stack and buffer size
                             // moves of the display follow, the PSP clock's mirror flags;
                             // CU-OVERLAY-SEAM-3). Null elsewhere.
    int width = 0;           // the layer's size (Linux: the game's CRTC, the TV's when docked)
    int height = 0;
    int turnDeg = 0;         // the quarter turn (0, 90, 180, 270) the layer's pixels reach the screen
                             // at: Nano lays out on the turned size and draws turned, as the DRM-direct
                             // home draws its panel (NanoCanvasTurn.h). Linux: the panel's rotation,
                             // since the hook's buffers are at the panel's own mode (ORIENT), and
                             // homeTurnDeg. Android and the host: 0 (SurfaceFlinger turns the layer).
    int homeTurnDeg = 0;     // the part of turnDeg that is the Screen Orientation row's: the matrix,
                             // the touch and the effects take it apart from the panel's, as the home
                             // does (CU-GROUP-W40-7). 0 where turnDeg is.
};

// Whether this platform can make the layer at all. Android: true. Linux: true only in
// `nano --overlay` with its plane started.
// Host: the fake's setting, true by default.
bool available();

// Whether the layer is made by the platform's compositor (Spec::composer): Android true, so a create()
// without one is only early and NanoMenu goes on to wait for SurfaceFlinger. Linux and the host false: a
// create() that fails there leaves nothing to draw on, and the overlay instance ends (CU-FIRST-IMAGE-6).
bool needsComposer();

// The app the parked layer waits behind, for the menu built ahead of its first raise
// (NanoOverlayRaise.h's Ahead). Render thread, at each pass of the parked loop: it never waits.
//   - NotAsked: this platform does not build ahead; the overlay warms at its start and keeps or drops
//     the menu by the device's RAM alone (the host; Android with persist.gammaos.nano.raise.small_set 0).
//   - Starting: it does, but the app has no picture yet, so it is still loading.
//   - Up: the app's picture is on the screen (Linux: the hook in the game has sent its buffers, which
//     it makes once the game has set its video mode; Android: it has had focus for a while since its launch, FocusedFor).
enum class AppBehind { NotAsked, Starting, Up };
AppBehind appBehind();

// Whether this overlay ends with its app, and a new home takes over then (Linux). Android's lives across
// launches and becomes the home itself.
bool endsWithApp();

// The function button as the platform tells it at the press, before the release that opens the menu
// (NanoMenuMemory.h's Press). Names of properties, each null where nobody tells (Android, until
// PhoneWindowManager does; TODO.md).
struct PressKeys {
    const char* down = nullptr;    // "1" while the button is down
    const char* clean = nullptr;   // above 0 while it is held on its own; back to 0 at another hotkey
};
PressKeys pressKeys();

// Makes the layer, hidden and translucent. false (and *out cleared) when the platform has no layer,
// when it could not be made, or when this process already has one.
bool create(const Spec& spec, Created* out);

// Whether the layer exists (create succeeded, destroy not called).
bool ready();

// Shows the layer. Call it once a frame drawn for this raise has been presented (overlay.md 2A.4 step
// 4; Android's deferred show), never over a stale buffer.
void show();

// Hides the layer. Android: `also` are other layers of this process (android::SurfaceControl*, the
// Dual Screen bottom panel's, none of them null) hidden in the same transaction, so they go
// atomically with the overlay. Linux and the host ignore them (one layer). A hide always leaves the game
// ungated: the hook lifts its pause gate on `hide` (overlay.md 2A.6).
void hide(void* const* also = nullptr, size_t alsoCount = 0);

// What setCrop does to the layer's visibility in the same compositor update.
enum class Visibility { Keep, Show, Hide };

// Crops the layer to the rectangle [left, right) x [top, bottom) of its buffer, or lifts the crop when
// the rectangle is empty (right <= left or bottom <= top; pass 0, 0, 0, 0), and in the same update
// shows the layer (Show), hides it (Hide) or leaves it as it is (Keep). The parked banner over an app
// (NanoMenuRender.cpp's renderParkedBanner and bannerLayerRelease): the compositor blends only the
// banner's box. Android: one transaction, the crop then the show or hide, as the banner made before.
// Linux and the host: the visibility goes as show() and hide() go (the Book's rules); Linux ignores
// the crop (the hook's plane shows the whole buffer, transparent around a banner), the host records
// it. A Show here, like show(), comes after the banner's frame was presented.
void setCrop(int left, int top, int right, int bottom, Visibility vis = Visibility::Keep);

// Marks the layer opaque (the overlay as the launcher, with the wave wallpaper over the whole screen)
// or translucent (the scrim over a game). Android: the layer's eLayerOpaque flag, with no background
// blur, so SurfaceFlinger can cull what is beneath. Linux: the menu buffer's alpha form (OVERLAY-NANO).
void setOpaque(bool opaque);

// Presents the frame just drawn. eglDisplay and eglSurface are the caller's EGLDisplay and
// EGLSurface. Android: eglSwapBuffers on them, as render() did. Linux (OVERLAY-NANO): waits for the
// frame's fence, sends `frame <idx>` to the hook and makes the next render target current. With no
// layer (not created, or a platform without one) it swaps eglSurface as eglSwapBuffers does, so a
// frame the caller drew on its own window surface is never dropped. true when the frame went out.
bool present(void* eglDisplay, void* eglSurface);

// The game pause's gate (overlay.md 2A.5, 2A.8): Gate(true) closes the gate in the game under the
// layer (`pause on` to the hook), Gate(false) opens it (`pause off`). It returns false when the verb
// could not be sent. It is called with the game pause's lock held, so it never waits and never calls
// back into the pause. The platform hands it to its game pause itself (Linux: create gives it to
// LinuxGamePause::setGate and destroy takes it back); shared code never calls it. Empty when there is
// no gate: Android (its pause is the app freezer, nanoplat GamePause's `appctl`), a platform without
// a layer, or before create.
using Gate = std::function<bool(bool on)>;
Gate gamePauseGate();

// Lets the layer go (the process is ending). The gate is opened first and taken back.
void destroy();

// The layer's state under the rules above, kept by the implementations that have no compositor to
// ask (Linux, the host) and unit-tested (test/unit/OverlayLayer_test.cpp). Android's implementation
// applies each transaction as before and keeps none of this. Each call returns whether there is
// something to tell the compositor or the hook. Pure: no I/O, no locks (the caller holds its own).
class Book {
 public:
    // A new layer: hidden, translucent, no frame, the gate open. false while one exists.
    bool create() {
        if (created_) return false;
        *this = Book();
        created_ = true;
        return true;
    }

    // Shown, from hidden. A show with no frame presented since create or the last hide shows a
    // stale buffer: counted in staleShows(), and still carried out (the caller asked for it).
    bool show() {
        if (!created_ || shown_) return false;
        if (framesSinceHide_ == 0) staleShows_++;
        shown_ = true;
        return true;
    }

    // Hidden. Also tells the hook when the gate is closed while hidden, so a hide always leaves the
    // game ungated.
    bool hide() {
        if (!created_) return false;
        const bool tell = shown_ || gateClosed_;
        shown_ = false;
        gateClosed_ = false;
        framesSinceHide_ = 0;
        return tell;
    }

    bool setOpaque(bool opaque) {
        if (!created_ || opaque_ == opaque) return false;
        opaque_ = opaque;
        return true;
    }

    // One frame presented on the layer (shown or not: the first frame of a raise goes out hidden).
    bool present() {
        if (!created_) return false;
        frames_++;
        framesSinceHide_++;
        return true;
    }

    // The gate closed (true) or opened (false). false when there is no layer (nothing to send it
    // through) or no change.
    bool gate(bool on) {
        if (!created_ || gateClosed_ == on) return false;
        gateClosed_ = on;
        return true;
    }

    // No layer. true when there was one.
    bool destroy() {
        if (!created_) return false;
        *this = Book();
        return true;
    }

    bool created() const { return created_; }
    bool shown() const { return shown_; }
    bool opaque() const { return opaque_; }
    bool gateClosed() const { return gateClosed_; }
    uint64_t frames() const { return frames_; }                    // since create
    uint64_t framesSinceHide() const { return framesSinceHide_; }  // since create or the last hide
    uint64_t staleShows() const { return staleShows_; }            // since create

 private:
    bool created_ = false;
    bool shown_ = false;
    bool opaque_ = false;
    bool gateClosed_ = false;
    uint64_t frames_ = 0;
    uint64_t framesSinceHide_ = 0;
    uint64_t staleShows_ = 0;
};

}  // namespace overlaylayer
}  // namespace nanoseam
