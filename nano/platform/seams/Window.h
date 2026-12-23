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

// The window Nano draws in where a system gives it one and may take it away again: an Android app's
// (AL-05, docs/android-launcher/05-window-surface.md). The feature is app-window (nano/features.json).
//
//   - The Android app (platform/android/Window.cpp): the ANativeWindow its Kotlin side hands over.
//   - Host (platform/host/Window.cpp): a pretend window, for the headless build with the app's features;
//     a control line resizes it or takes it away at any frame.
//   - Both share platform/android/WindowSurface.cpp, which has the functions below.
//   - The firmware and Linux have no such window and no implementation. The firmware's home draws straight
//     to the display, else on a layer of SurfaceFlinger's (platform/firmware/SfWindow.cpp); Linux's draws
//     to the display, its overlay on the overlay layer.
//
// Every function is called on the render thread. The handles are EGL's own, passed as void*.
#pragma once

namespace nanoseam {
namespace window {

struct Size {
    int width = 0;
    int height = 0;
    int turnDeg = 0;   // how far the content is turned in the window: 0 where the system turns it
};

struct Options {
    void* eglDisplay = nullptr;
    void* eglConfig = nullptr;    // the context's
    void* eglContext = nullptr;
};

enum class Event {
    None,
    SurfaceLost,   // the system takes the window, or it can no longer be drawn on
    Resized,       // the window has another size
    ContextLost,   // the graphics chip forgot everything: a new context, and every object made again
};

// Waits for the window, makes an EGL surface on it and makes that current with the context. false when
// there is no window or no surface can be made on it.
bool open(const Options& options, Size* size);
// The EGL surface that is current: the window's, or a small one of no window after releaseSurface().
void* surface();
// What happened to the window since the last frame. While nothing did it is one atomic read.
Event poll();
// Shows the frame drawn on the surface; false when it could not be shown. A window the system is taking is
// let go here at once, so a loop inside a frame (a preview, an animation) never holds the system up.
bool present();
// Lets the window go: the context stays, current on a small surface of its own.
void releaseSurface();
// Waits up to `ms` for a window while there is none; false when none came.
bool waitBack(int ms);
// Makes the surface on the window the system has now, with the context in `options`. false when there is no
// window or it cannot be drawn on; poll() then says ContextLost if it is the context that failed.
bool restoreSurface(const Options& options, Size* size);
// Lets the surfaces and the window go: the end.
void close();

}  // namespace window
}  // namespace nanoseam
