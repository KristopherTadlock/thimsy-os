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

// The host's second screen seam (platform/seams/SecondScreen.h): none, as Android's, unless a scenario
// arranges Dual Screen with sys.thimsy.host.second_screen "panel" (test/host/scenarios/overlay_dual_*):
// the main screen is a monitor then and the second one the handheld's panel, a surface nobody shows.
// Linux's is tested in platform/linux/tests/secondscreen_test.cpp.

#include "platform/seams/SecondScreen.h"

#include <EGL/egl.h>
#include <cutils/properties.h>

#include <string>

namespace nanoseam {
namespace secondscreen {

namespace {

constexpr int kPanelSize = 720;   // the RG Cube's

EGLSurface sSurface = EGL_NO_SURFACE;
bool sOn = false;   // what poll() last reported

bool arranged() {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get("sys.thimsy.host.second_screen", v, "");
    return std::string(v) == "panel";
}

}  // namespace

bool available() { return arranged(); }

bool poll(State* out) {
    const bool on = arranged();
    if (on == sOn) return false;
    sOn = on;
    *out = State();
    out->on = on;
    out->id = on ? 1 : 0;
    out->mainIsMonitor = on;
    return true;
}

bool create(void* eglDisplay, void* eglConfig, void* /*eglContext*/, Created* out) {
    *out = Created();
    const EGLint attrs[] = {EGL_WIDTH, kPanelSize, EGL_HEIGHT, kPanelSize, EGL_NONE};
    sSurface = eglCreatePbufferSurface(static_cast<EGLDisplay>(eglDisplay), static_cast<EGLConfig>(eglConfig), attrs);
    if (sSurface == EGL_NO_SURFACE) return false;
    out->eglSurface = sSurface;
    out->width = kPanelSize;
    out->height = kPanelSize;
    return true;
}

bool owns(void* eglSurface) {
    return sSurface != EGL_NO_SURFACE && static_cast<EGLSurface>(eglSurface) == sSurface;
}

void bind(void*) {}   // drawn into the surface itself

bool present(void* eglDisplay, void* eglSurface) {
    if (!owns(eglSurface)) return false;
    eglSwapBuffers(static_cast<EGLDisplay>(eglDisplay), static_cast<EGLSurface>(eglSurface));
    return true;
}

void release() { sSurface = EGL_NO_SURFACE; }   // the caller destroyed it

}  // namespace secondscreen
}  // namespace nanoseam
