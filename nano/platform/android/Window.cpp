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

// The Android app's window: the ANativeWindow its Kotlin side hands over. The seam's functions are
// WindowSurface.cpp's.
#define LOG_TAG "GammaOSNano"

#include "platform/android/Window.h"

#include <EGL/egl.h>
#include <android/native_window.h>
#include <log/log.h>

#include <chrono>
#include <memory>

#include "platform/android/WindowSurface.h"

namespace {

// How long surfaceDestroyed waits for Nano. Nano lets go within a frame; a frame that waits on storage may
// take longer. Android calls an app that does not answer for five seconds frozen.
constexpr auto kLetGo = std::chrono::milliseconds(3000);

}  // namespace

namespace nanoapp {

void windowReady(ANativeWindow* window, int width, int height) {
    if (window == nullptr) return;
    ANativeWindow_acquire(window);
    windowGate().given(std::shared_ptr<void>(window, [](void* w) {
        ANativeWindow_release(static_cast<ANativeWindow*>(w));
    }), width, height);
}

void windowGone() {
    if (!windowGate().taken(kLetGo)) ALOGW("window: Nano still draws on it after %d ms", (int)kLetGo.count());
}

EGLSurface surfaceOn(EGLDisplay display, EGLConfig config, const WindowGate::Held& held) {
    return eglCreateWindowSurface(display, config, static_cast<ANativeWindow*>(held.window.get()), nullptr);
}

Shown showFrame(EGLDisplay display, EGLSurface surface, int, int) { return swapFrame(display, surface); }

}  // namespace nanoapp
