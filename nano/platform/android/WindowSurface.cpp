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

// The Window seam where a system gives the window and takes it away (WindowSurface.h). Everything here runs on
// the render thread; the system's side is WindowGate.h.
#define LOG_TAG "GammaOSNano"

#include "platform/android/WindowSurface.h"

#include <EGL/egl.h>
#include <log/log.h>

#include <chrono>

#include "platform/seams/Window.h"

#ifndef EGL_CONTEXT_LOST
#define EGL_CONTEXT_LOST 0x300E
#endif

nanoapp::Shown nanoapp::swapFrame(EGLDisplay display, EGLSurface surface) {
    if (eglSwapBuffers(display, surface) == EGL_TRUE) return Shown::Yes;
    const EGLint error = eglGetError();
    ALOGW("window: a frame was not shown (0x%x)", error);
    return error == EGL_CONTEXT_LOST ? Shown::ContextLost : Shown::No;
}

namespace nanoseam {
namespace window {

namespace {

// Nano starts before the system has laid the app out; a window comes well within this.
constexpr auto kFirstWindow = std::chrono::seconds(10);
// A loop that goes on drawing without a window (a preview, an animation) goes at about a frame's pace.
constexpr auto kNoWindowFrame = std::chrono::milliseconds(16);

EGLDisplay gDisplay = EGL_NO_DISPLAY;
EGLConfig gConfig = nullptr;
EGLSurface gSurface = EGL_NO_SURFACE;   // on the window
EGLSurface gSmall = EGL_NO_SURFACE;     // current while there is no window
int gWidth = 0, gHeight = 0;
bool gContextLost = false;

// The surface on the held window, current with the context. Lets the window go again when it cannot be.
bool makeSurface(EGLContext context, std::chrono::milliseconds limit, Size* size) {
    nanoapp::WindowGate::Held held;
    if (!nanoapp::windowGate().hold(&held, limit)) return false;
    gSurface = nanoapp::surfaceOn(gDisplay, gConfig, held);
    if (gSurface == EGL_NO_SURFACE || eglMakeCurrent(gDisplay, gSurface, gSurface, context) == EGL_FALSE) {
        const EGLint error = eglGetError();
        ALOGE("window: no surface on it (0x%x)", error);
        if (error == EGL_CONTEXT_LOST) gContextLost = true;
        if (gSurface != EGL_NO_SURFACE) eglDestroySurface(gDisplay, gSurface);
        gSurface = EGL_NO_SURFACE;
        nanoapp::windowGate().released();
        return false;
    }
    EGLint w = held.width, h = held.height;
    eglQuerySurface(gDisplay, gSurface, EGL_WIDTH, &w);
    eglQuerySurface(gDisplay, gSurface, EGL_HEIGHT, &h);
    size->width = gWidth = w;
    size->height = gHeight = h;
    size->turnDeg = 0;
    return true;
}

}  // namespace

bool open(const Options& options, Size* size) {
    gDisplay = static_cast<EGLDisplay>(options.eglDisplay);
    gConfig = static_cast<EGLConfig>(options.eglConfig);
    if (makeSurface(static_cast<EGLContext>(options.eglContext), kFirstWindow, size)) return true;
    ALOGE("window: none to draw on");
    return false;
}

void* surface() { return gSurface != EGL_NO_SURFACE ? gSurface : gSmall; }

Event poll() {
    if (gContextLost) return Event::ContextLost;
    if (gSurface == EGL_NO_SURFACE) return Event::SurfaceLost;
    switch (nanoapp::windowGate().change()) {
        case nanoapp::WindowGate::Change::None: return Event::None;
        case nanoapp::WindowGate::Change::Resized: return Event::Resized;
        default: return Event::SurfaceLost;
    }
}

bool present() {
    if (gSurface == EGL_NO_SURFACE) {
        nanoapp::windowGate().waitGiven(kNoWindowFrame);
        return false;
    }
    if (nanoapp::windowGate().change() == nanoapp::WindowGate::Change::Taken) {
        releaseSurface();   // at once: the system waits for it, and the main loop may be far
        return false;
    }
    switch (nanoapp::showFrame(gDisplay, gSurface, gWidth, gHeight)) {
        case nanoapp::Shown::Yes: return true;
        case nanoapp::Shown::No: releaseSurface(); break;   // a new surface on the same window may do
        case nanoapp::Shown::ContextLost: gContextLost = true; break;
    }
    return false;
}

void releaseSurface() {
    if (gSurface == EGL_NO_SURFACE) return;
    const EGLContext context = eglGetCurrentContext();
    if (gSmall == EGL_NO_SURFACE) {
        const EGLint attribs[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
        gSmall = eglCreatePbufferSurface(gDisplay, gConfig, attribs);
    }
    if (eglMakeCurrent(gDisplay, gSmall, gSmall, context) == EGL_FALSE) {
        if (eglGetError() == EGL_CONTEXT_LOST) gContextLost = true;
        eglMakeCurrent(gDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    }
    eglDestroySurface(gDisplay, gSurface);
    gSurface = EGL_NO_SURFACE;
    nanoapp::windowGate().released();
}

bool waitBack(int ms) { return nanoapp::windowGate().waitGiven(std::chrono::milliseconds(ms)); }

bool restoreSurface(const Options& options, Size* size) {
    releaseSurface();
    gContextLost = false;
    return makeSurface(static_cast<EGLContext>(options.eglContext), std::chrono::milliseconds(0), size);
}

void close() {
    if (gSurface != EGL_NO_SURFACE) eglDestroySurface(gDisplay, gSurface);
    if (gSmall != EGL_NO_SURFACE) eglDestroySurface(gDisplay, gSmall);
    gSurface = gSmall = EGL_NO_SURFACE;
    nanoapp::windowGate().released();
}

}  // namespace window
}  // namespace nanoseam
