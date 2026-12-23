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

// The Window seam on the host: an offscreen surface of the pretend display's size (HostControl.h's
// DisplayConfig). A frame shown on it is a present like DrmHost.cpp's: counted, captured when asked, paced
// and stopped at the barrier. Only the host with the app's features opens it (THIMSY_NANO_FEATURES=android).
#define LOG_TAG "NanoHost"

#include "platform/seams/Window.h"

#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <log/log.h>

#include <string>

#include "FrameCapture.h"
#include "HostControl.h"

// The GL stub's draw counter (nano/test/host/glstub), when the stub is what is linked.
extern "C" unsigned long glstub_draw_count(void) __attribute__((weak));

namespace nanoseam {
namespace window {

namespace {

EGLDisplay gDisplay = EGL_NO_DISPLAY;
EGLContext gContext = EGL_NO_CONTEXT;
EGLSurface gSurface = EGL_NO_SURFACE;
int gWidth = 0, gHeight = 0;

}  // namespace

bool open(const Options& options, Size* size) {
    const nanohost::DisplayConfig display = nanohost::displayConfig();
    gDisplay = static_cast<EGLDisplay>(options.eglDisplay);
    gContext = static_cast<EGLContext>(options.eglContext);
    const EGLint attribs[] = {EGL_WIDTH, display.width, EGL_HEIGHT, display.height, EGL_NONE};
    gSurface = eglCreatePbufferSurface(gDisplay, static_cast<EGLConfig>(options.eglConfig), attribs);
    if (gSurface == EGL_NO_SURFACE || eglMakeCurrent(gDisplay, gSurface, gSurface, gContext) == EGL_FALSE) {
        ALOGE("window: no surface (0x%x)", eglGetError());
        return false;
    }
    size->width = gWidth = display.width;
    size->height = gHeight = display.height;
    size->turnDeg = 0;
    nanohost::event("window", "\"op\":\"open\",\"w\":" + std::to_string(gWidth) + ",\"h\":" + std::to_string(gHeight));
    return true;
}

void* surface() { return gSurface; }

bool present() {
    nanohost::PresentInfo info;
    info.slot = -1;
    info.width = (uint32_t)gWidth;
    info.height = (uint32_t)gHeight;
    info.draws = glstub_draw_count ? (int64_t)glstub_draw_count() : -1;
    nanohost::present(info, [](const std::string& path) {
        return nanohost::captureFramebuffer(0, (uint32_t)gWidth, (uint32_t)gHeight, false, path);
    });
    return true;
}

void close() {
    if (gSurface != EGL_NO_SURFACE) eglDestroySurface(gDisplay, gSurface);
    gSurface = EGL_NO_SURFACE;
}

}  // namespace window
}  // namespace nanoseam
