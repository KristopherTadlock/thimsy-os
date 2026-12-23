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

// NanoMenu on a window the system gives it (feature::kAppWindow, the Window seam). The Android app builds
// this, and the headless host when it has the app's features; the firmware and Linux do not.
#define LOG_TAG "GammaOSNano"

#include <EGL/egl.h>
#include <log/log.h>

#include "NanoMenu.h"
#include "NanoMenuDrm.h"
#include "platform/seams/Window.h"

namespace android {

// A config for the window, and for the small offscreen surface Nano starts on: the context has one config,
// so it must do for both.
EGLConfig getEglConfig(const EGLDisplay& display, bool wantAlpha) {
    for (const EGLint surfaces : {EGL_WINDOW_BIT | EGL_PBUFFER_BIT, EGL_PBUFFER_BIT}) {   // a host may have no windows
        const EGLint attribs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, surfaces,
                                  EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
                                  EGL_ALPHA_SIZE, wantAlpha ? 8 : 0, EGL_DEPTH_SIZE, 0, EGL_NONE};
        EGLint count = 0;
        EGLConfig config = nullptr;
        eglChooseConfig(display, attribs, &config, 1, &count);
        if (config != nullptr) return config;
    }
    return nullptr;
}

// The end of readyToRun: the window in place of the pbuffer the start was drawn on.
status_t NanoMenu::windowMake() {
    nanoseam::window::Options options;
    options.eglDisplay = mDisplay;
    options.eglConfig = getEglConfig(mDisplay, mOverlayMode);
    options.eglContext = mContext;
    nanoseam::window::Size size;
    if (!nanoseam::window::open(options, &size)) {
        ALOGE("NanoMenu: no window to draw on");
        return NO_INIT;
    }
    eglDestroySurface(mDisplay, mSurface);
    mSurface = nanoseam::window::surface();
    mWidth = size.width;
    mHeight = size.height;
    ALOGI("NanoMenu: drawing on the app's window, %dx%d", mWidth, mHeight);
    return NO_ERROR;
}

}  // namespace android
