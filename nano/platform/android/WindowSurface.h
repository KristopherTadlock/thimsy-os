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

// The Window seam where a system gives the window (WindowSurface.cpp): what the Android app and the host with
// the app's features share. Each has its own few lines for the window itself: Window.cpp here, and
// platform/host/Window.cpp.
#pragma once

#include <EGL/egl.h>

#include "platform/android/WindowGate.h"

#ifndef EGL_CONTEXT_LOST
#define EGL_CONTEXT_LOST 0x300E
#endif

namespace nanoapp {

// The one window of the process.
inline WindowGate& windowGate() {
    static WindowGate gate;
    return gate;
}

// The platform's own: an EGL surface on the window the gate holds, EGL_NO_SURFACE when there can be none.
EGLSurface surfaceOn(EGLDisplay display, EGLConfig config, const WindowGate::Held& held);
// The platform's own: shows the frame drawn on it.
enum class Shown { Yes, No, ContextLost };
Shown showFrame(EGLDisplay display, EGLSurface surface, int width, int height);
// eglSwapBuffers, and what it failed with.
inline Shown swapFrame(EGLDisplay display, EGLSurface surface) {
    if (eglSwapBuffers(display, surface) == EGL_TRUE) return Shown::Yes;
    return eglGetError() == EGL_CONTEXT_LOST ? Shown::ContextLost : Shown::No;
}

}  // namespace nanoapp
