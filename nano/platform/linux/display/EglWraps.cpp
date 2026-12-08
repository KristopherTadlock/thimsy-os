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

// The EGL gate of drmSetupZeroCopy() on Linux (docs/linux/IMPLEMENTATION.md B.8, "The EGL gate").
//
// NanoMenuDrm.cpp turns the zero-copy ring on only when eglGetProcAddress resolves
// eglCreateImageKHR, glEGLImageTargetTexture2DOES and eglGetNativeClientBufferANDROID, and
// eglQueryString(dpy, EGL_EXTENSIONS) lists EGL_ANDROID_image_native_buffer and
// EGL_ANDROID_get_native_client_buffer. Mesa's GBM platform has neither Android name, and on Linux
// the ring is the only way anything reaches the panel. thimsy-nano links with
// -Wl,--wrap=eglGetProcAddress,--wrap=eglQueryString (nano/platform/linux/linker-wraps.txt), so
// Nano's calls land here; Mesa's own calls do not (--wrap leaves shared libraries alone).
//
// - eglGetProcAddress("eglGetNativeClientBufferANDROID") returns a stand-in that hands back the
//   buffer pointer: only Android's drmAllocAhbTarget calls it, and Linux links DrmBuffersGbm.cpp in
//   its place, which never does. Every other name, eglCreateImageKHR and
//   glEGLImageTargetTexture2DOES included, is Mesa's own answer (null stays null: the gate then
//   fails honestly).
// - eglQueryString(dpy, EGL_EXTENSIONS) appends the two Android names to Mesa's list, but only when
//   the display really has what DrmBuffersGbm.cpp uses instead: EGL_EXT_image_dma_buf_import and
//   EGL_KHR_image_base. Every other query passes through.
//
// The overlay process (main_linux --overlay; OVERLAY-NANO, CU-OVERLAY-NANO-2) never opens the card:
// the game is its DRM master (docs/linux/overlay.md 2A.6). Mesa's GBM platform, given
// EGL_DEFAULT_DISPLAY, opens /dev/dri/card0, and the overlay starts before the game, so it would
// become master. With setSurfacelessDefault(true):
// - eglGetDisplay(EGL_DEFAULT_DISPLAY) returns Mesa's surfaceless display (EGL_MESA_platform_surfaceless,
//   through eglGetPlatformDisplayEXT): the render node only. Any other native display passes through.
// - eglChooseConfig with no EGL_SURFACE_TYPE in its list asks for EGL_PBUFFER_BIT, since the
//   default, EGL_WINDOW_BIT, matches no surfaceless config. NanoMenu's readyToRun then makes its
//   16x16 pbuffer as it does on every path, and the overlay layer draws into its own targets.
// Off (the home), both pass through untouched.
//
// Written, not compiled here (no EGL headers on this machine): G10 runs -fsyntax-only on it.

#define LOG_TAG "ThimsyEglWraps"

#include <string.h>

#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <log/log.h>

#include "DisplayOverlayPlane.h"

#ifndef EGL_PLATFORM_SURFACELESS_MESA
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD
#endif

extern "C" {
__eglMustCastToProperFunctionPointerType __real_eglGetProcAddress(const char* procname);
const char* __real_eglQueryString(EGLDisplay dpy, EGLint name);
EGLDisplay __real_eglGetDisplay(EGLNativeDisplayType display_id);
EGLBoolean __real_eglChooseConfig(EGLDisplay dpy, const EGLint* attrib_list, EGLConfig* configs, EGLint config_size,
                                  EGLint* num_config);
}

namespace {

constexpr const char* kAndroidExtensions[] = {
    "EGL_ANDROID_image_native_buffer",
    "EGL_ANDROID_get_native_client_buffer",
};

// Whether the space-separated LIST holds the extension NAME as a whole word.
bool hasExtension(const char* list, const char* name) {
    if (!list || !name) return false;
    const size_t n = strlen(name);
    for (const char* p = list; (p = strstr(p, name)) != nullptr; p += n) {
        const bool startOk = p == list || p[-1] == ' ';
        const bool endOk = p[n] == '\0' || p[n] == ' ';
        if (startOk && endOk) return true;
    }
    return false;
}

// The stand-in for eglGetNativeClientBufferANDROID (EGL_ANDROID_get_native_client_buffer).
EGLClientBuffer EGLAPIENTRY nativeClientBufferStandIn(const struct AHardwareBuffer* buffer) {
    return (EGLClientBuffer)buffer;
}

std::mutex gMu;
std::map<EGLDisplay, const std::string*>* gLists = nullptr;   // never freed: callers keep the pointers

std::atomic<bool> gSurfaceless{false};   // the overlay process (setSurfacelessDefault)

}  // namespace

namespace nanolinux {
namespace eglwraps {
void setSurfacelessDefault(bool on) { gSurfaceless.store(on, std::memory_order_relaxed); }
bool surfacelessDefault() { return gSurfaceless.load(std::memory_order_relaxed); }
}  // namespace eglwraps
}  // namespace nanolinux

extern "C" EGLDisplay __wrap_eglGetDisplay(EGLNativeDisplayType display_id) {
    if (!gSurfaceless.load(std::memory_order_relaxed) || display_id != EGL_DEFAULT_DISPLAY)
        return __real_eglGetDisplay(display_id);
    auto getPlatformDisplay =
        reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(__real_eglGetProcAddress("eglGetPlatformDisplayEXT"));
    const char* clientExts = __real_eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    if (getPlatformDisplay != nullptr && clientExts != nullptr &&
        hasExtension(clientExts, "EGL_MESA_platform_surfaceless")) {
        const EGLDisplay d = getPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, nullptr, nullptr);   // EGL_DEFAULT_DISPLAY
        if (d != EGL_NO_DISPLAY) return d;
    }
    // No surfaceless platform: EGL_DEFAULT_DISPLAY would be the GBM platform on card0, which must
    // not be opened here; the overlay has no display, and says so.
    ALOGE("overlay: EGL has no surfaceless platform (EGL_MESA_platform_surfaceless): no display without the card");
    return EGL_NO_DISPLAY;
}

extern "C" EGLBoolean __wrap_eglChooseConfig(EGLDisplay dpy, const EGLint* attrib_list, EGLConfig* configs,
                                             EGLint config_size, EGLint* num_config) {
    if (!gSurfaceless.load(std::memory_order_relaxed))
        return __real_eglChooseConfig(dpy, attrib_list, configs, config_size, num_config);
    std::vector<EGLint> attrs;
    bool hasSurfaceType = false;
    for (const EGLint* a = attrib_list; a != nullptr && a[0] != EGL_NONE; a += 2) {
        if (a[0] == EGL_SURFACE_TYPE) hasSurfaceType = true;
        attrs.push_back(a[0]);
        attrs.push_back(a[1]);
    }
    if (hasSurfaceType) return __real_eglChooseConfig(dpy, attrib_list, configs, config_size, num_config);
    attrs.push_back(EGL_SURFACE_TYPE);
    attrs.push_back(EGL_PBUFFER_BIT);
    attrs.push_back(EGL_NONE);
    return __real_eglChooseConfig(dpy, attrs.data(), configs, config_size, num_config);
}

extern "C" __eglMustCastToProperFunctionPointerType __wrap_eglGetProcAddress(const char* procname) {
    if (procname && strcmp(procname, "eglGetNativeClientBufferANDROID") == 0) {
        __eglMustCastToProperFunctionPointerType real = __real_eglGetProcAddress(procname);
        if (real) return real;   // a driver that has it (not Mesa on GBM): use it
        ALOGI("eglGetNativeClientBufferANDROID: the Linux stand-in (DrmBuffersGbm.cpp never calls it)");
        return (__eglMustCastToProperFunctionPointerType)nativeClientBufferStandIn;
    }
    return __real_eglGetProcAddress(procname);
}

extern "C" const char* __wrap_eglQueryString(EGLDisplay dpy, EGLint name) {
    const char* real = __real_eglQueryString(dpy, name);
    if (name != EGL_EXTENSIONS || dpy == EGL_NO_DISPLAY || !real) return real;
    if (!hasExtension(real, "EGL_EXT_image_dma_buf_import") || !hasExtension(real, "EGL_KHR_image_base")) {
        ALOGW("EGL display lacks EGL_EXT_image_dma_buf_import or EGL_KHR_image_base: "
              "the DRM zero-copy ring stays off, and nothing reaches the panel");
        return real;
    }
    std::lock_guard<std::mutex> l(gMu);
    if (!gLists) gLists = new std::map<EGLDisplay, const std::string*>();
    const std::string*& list = (*gLists)[dpy];
    std::string want = real;
    for (const char* ext : kAndroidExtensions) {
        if (!hasExtension(real, ext)) {
            if (!want.empty() && want.back() != ' ') want += ' ';
            want += ext;
        }
    }
    // One string per display, kept for good: a caller may hold the pointer. A changed list (not
    // expected) gets a new string and the old one stays valid.
    if (!list || *list != want) list = new std::string(want);
    return list->c_str();
}
