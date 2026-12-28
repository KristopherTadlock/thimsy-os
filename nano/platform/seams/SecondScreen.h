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

// The second screen seam (DUAL-1b2; DECISIONS.md CU-DUAL-9): Dual Screen's second screen for a
// platform where SurfaceFlinger does not give Nano one. nano-144's Dual Screen keeps its own logic
// (setDualPanel, the second screen's surfaces in mSecondaryEglSurfaces, the panel pass in render(),
// uiToPanel); this seam only answers what SurfaceFlinger answers on Android:
//   - NanoMenuOverlay.cpp's dualPanelTick asks once a frame whether Dual Screen is arranged and which
//     screen is the main one (poll), and turns Dual Screen on or off (setDualPanel), as followDisplay0
//     does on Android from DisplayManager's displays;
//   - NanoMenuRender.cpp's setupSecondaryEglSurfaces makes the second screen's surface (create) in
//     place of a SurfaceFlinger layer, and releaseSecondarySurfaces lets it go (release);
//   - render()'s panel pass, and its main pass while the UI is on the second screen (owns), draw into
//     it (bind) and show the frame (present) where they called eglSwapBuffers alone.
//
// The implementations:
//   - Android (platform/firmware/SecondScreen.cpp): none. SurfaceFlinger gives the second screen
//     (followDisplay0, setupSecondaryEglSurfaces' layer), so available() is false, poll() never
//     reports a change, and bind() and present() leave the surface to EGL. No behaviour change.
//   - Linux (platform/linux/SecondScreenSeam.cpp, display/SecondScreen.h): the home lights the second
//     screen itself, on a CRTC of the card it holds that the main screen does not use, with buffers
//     of its own (DECISIONS.md CU-DUAL-9 to CU-DUAL-11); the overlay process lights it on the
//     second screen's lease (CU-DUAL-12), and render()'s main pass draws the UI there (bind, present)
//     when nano-144's uiToPanel has made the seam's surface the UI's. thimsy-session names the second
//     screen (sys.thimsy.display.second) while Dual Screen is arranged, and the main one as the output.
//     On a two-panel device the overlay lights the bottom panel on its lease the same way, as the
//     built-in panel (State::builtInPanel), for the Control Center (CU-DUAL-PANEL-7).
//   - Host (platform/host/SecondScreen.cpp): none, as Android, unless a scenario arranges one.
//
// Every function is called on Nano's render thread with its EGL context current. No per-frame cost
// where the platform has no second screen: poll() is one call that returns false.
#pragma once

#include <stdint.h>

namespace nanoseam {
namespace secondscreen {

// What the platform shows now.
struct State {
    bool on = false;             // Dual Screen is arranged and the second screen can be lit
    uint64_t id = 0;             // the second screen as setDualPanel names it: changes when it is
                                 // another screen, or the same one lit again (its surface is made anew)
    bool mainIsMonitor = false;  // the main screen is a monitor (the panel is the second): NanoMenu's
                                 // mTargetMonitor, so secondIsMonitor() and the panel pass's choices
                                 // follow nano-144's rules for each arrangement
    bool builtInPanel = false;   // the second screen is the device's other built-in panel (a two-panel
                                 // device's bottom one, DUAL-PANEL-b3), not Dual Screen's: the overlay
                                 // draws the Control Center there as nano-144 does on the RG DS's own
                                 // bottom display, and Dual Screen stays off (CU-DUAL-PANEL-7)
};

// Whether this platform gives Nano its second screen through this seam. Android: false.
bool available();

// Once a frame (dualPanelTick): the platform's state into *out. true when it changed since the last
// call, so the caller turns Dual Screen on, off, or to the other screen. false, and *out untouched,
// while nothing changed and always where the seam is not available.
bool poll(State* out);

// The second screen's surface, made for the state poll() last reported.
struct Created {
    void* eglSurface = nullptr;  // an EGLSurface the caller makes current and presents as its own
    int width = 0;               // the size Nano lays the second screen out at (upright: a turned
    int height = 0;              // panel's is its landscape size)
};

// Makes the second screen's surface on eglDisplay with eglConfig, for eglContext (EGLDisplay,
// EGLConfig, EGLContext). false, *out cleared, when there is no second screen to light or it could
// not be lit; a failure is retried no more than once a second (setupSecondaryEglSurfaces asks every
// frame until it has one).
bool create(void* eglDisplay, void* eglConfig, void* eglContext, Created* out);

// Whether eglSurface is the second screen's surface that create() made.
bool owns(void* eglSurface);

// Called by the panel pass after it made eglSurface current and set its viewport: when the surface
// is the seam's, the frame goes into the second screen's own buffer, and the viewport is that buffer's.
// Nothing otherwise.
void bind(void* eglSurface);

// Shows the frame drawn since bind(). true when eglSurface is the seam's (the caller then does not
// call eglSwapBuffers on it); false otherwise.
bool present(void* eglDisplay, void* eglSurface);

// Lets the second screen go: it is turned off and its buffers freed. The caller destroys the EGL
// surface itself (eglDestroySurface), as it does SurfaceFlinger's.
void release();

}  // namespace secondscreen
}  // namespace nanoseam
