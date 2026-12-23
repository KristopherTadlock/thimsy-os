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

// The Window seam on the Android app: the window the app's Kotlin side hands over.
#define LOG_TAG "GammaOSNano"

#include "platform/seams/Window.h"

#include "platform/android/Window.h"

#include <EGL/egl.h>
#include <android/native_window.h>
#include <log/log.h>

#include <chrono>
#include <condition_variable>
#include <mutex>

namespace {

// Nano starts before Android has laid the app out; a window comes well within this.
constexpr auto kFirstWindow = std::chrono::seconds(10);

std::mutex gMu;
std::condition_variable gCv;
ANativeWindow* gWindow = nullptr;   // guarded by gMu; one reference is Nano's
int gWidth = 0, gHeight = 0;        // guarded by gMu

// The render thread's.
EGLDisplay gDisplay = EGL_NO_DISPLAY;
EGLContext gContext = EGL_NO_CONTEXT;
EGLSurface gSurface = EGL_NO_SURFACE;

}  // namespace

namespace nanoapp {

void windowReady(ANativeWindow* window, int width, int height) {
    if (window == nullptr) return;
    std::lock_guard<std::mutex> lock(gMu);
    if (window != gWindow) {
        ANativeWindow_acquire(window);
        if (gWindow != nullptr) ANativeWindow_release(gWindow);
        gWindow = window;
    }
    gWidth = width;
    gHeight = height;
    gCv.notify_all();
}

void windowGone() {
    std::lock_guard<std::mutex> lock(gMu);
    if (gWindow != nullptr) ANativeWindow_release(gWindow);
    gWindow = nullptr;
}

}  // namespace nanoapp

namespace nanoseam {
namespace window {

bool open(const Options& options, Size* size) {
    std::unique_lock<std::mutex> lock(gMu);
    if (!gCv.wait_for(lock, kFirstWindow, [] { return gWindow != nullptr; })) {
        ALOGE("window: Android gave none");
        return false;
    }
    gDisplay = static_cast<EGLDisplay>(options.eglDisplay);
    gContext = static_cast<EGLContext>(options.eglContext);
    gSurface = eglCreateWindowSurface(gDisplay, static_cast<EGLConfig>(options.eglConfig), gWindow, nullptr);
    if (gSurface == EGL_NO_SURFACE || eglMakeCurrent(gDisplay, gSurface, gSurface, gContext) == EGL_FALSE) {
        ALOGE("window: no surface on it (0x%x)", eglGetError());
        return false;
    }
    EGLint w = gWidth, h = gHeight;
    eglQuerySurface(gDisplay, gSurface, EGL_WIDTH, &w);
    eglQuerySurface(gDisplay, gSurface, EGL_HEIGHT, &h);
    size->width = w;
    size->height = h;
    size->turnDeg = 0;
    return true;
}

void* surface() { return gSurface; }

bool present() { return eglSwapBuffers(gDisplay, gSurface) == EGL_TRUE; }

void close() {
    if (gSurface != EGL_NO_SURFACE) eglDestroySurface(gDisplay, gSurface);
    gSurface = EGL_NO_SURFACE;
    nanoapp::windowGone();
}

}  // namespace window
}  // namespace nanoseam
