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
// EGL_ANDROID_get_native_client_buffer. Mesa has neither Android name, and on Linux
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
// Every process that links this file (the home and `nano --overlay`) has no window system, and draws
// into render targets of its own (CU-OVERLAY-NANO-2, CU-FIRST-BOOT-1):
// - eglGetDisplay(EGL_DEFAULT_DISPLAY) returns Mesa's surfaceless display (EGL_MESA_platform_surfaceless,
//   through eglGetPlatformDisplayEXT), named rather than left to EGL_PLATFORM or to the default Mesa was
//   built with. It opens the GPU's render node, never a display-only card, which has none. Any other
//   native display passes through.
// - eglChooseConfig with no EGL_SURFACE_TYPE in its list asks for EGL_PBUFFER_BIT: EGL's default,
//   EGL_WINDOW_BIT, matches no surfaceless config, and getEglConfig names none. NanoMenu's readyToRun
//   then makes its 16x16 pbuffer as it does on every path.
// - eglInitialize in the overlay process gives up the DRM master its card opens took. The game is the
//   card's master (docs/linux/overlay.md 2A.6) and the overlay starts before it. Only Mesa's software
//   driver opens the card (kms_swrast, which has no render node to use: QEMU's virtio-gpu,
//   CU-FIRST-BOOT-3); on a GPU no such descriptor is found. With that driver it then tells the stage
//   `card-free`, which holds the game back until then: a game that opened the card in between would
//   not be its master, and could never become it.
//
// tests/eglwraps_test.cpp runs it over a stand-in EGL and, where it is installed, over Mesa.

#define LOG_TAG "ThimsyEglWraps"

#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <drm.h>

#include <log/log.h>

#include "DisplayOverlayPlane.h"
#include "platform/linux/GamePause.h"

#ifndef EGL_PLATFORM_SURFACELESS_MESA
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD
#endif

extern "C" {
__eglMustCastToProperFunctionPointerType __real_eglGetProcAddress(const char* procname);
const char* __real_eglQueryString(EGLDisplay dpy, EGLint name);
EGLDisplay __real_eglGetDisplay(EGLNativeDisplayType display_id);
EGLBoolean __real_eglInitialize(EGLDisplay dpy, EGLint* major, EGLint* minor);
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

// This process's descriptors of /dev/dri/card*.
std::vector<int> cardFds() {
    std::vector<int> fds;
    DIR* d = opendir("/proc/self/fd");
    if (!d) return fds;
    while (const struct dirent* e = readdir(d)) {
        char target[64] = {};
        if (readlinkat(dirfd(d), e->d_name, target, sizeof target - 1) > 0 &&
            strncmp(target, "/dev/dri/card", strlen("/dev/dri/card")) == 0)
            fds.push_back(atoi(e->d_name));
    }
    closedir(d);
    return fds;
}

}  // namespace

extern "C" EGLDisplay __wrap_eglGetDisplay(EGLNativeDisplayType display_id) {
    if (display_id != EGL_DEFAULT_DISPLAY) return __real_eglGetDisplay(display_id);
    auto getPlatformDisplay =
        reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(__real_eglGetProcAddress("eglGetPlatformDisplayEXT"));
    const char* clientExts = __real_eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    if (getPlatformDisplay != nullptr && clientExts != nullptr &&
        hasExtension(clientExts, "EGL_MESA_platform_surfaceless")) {
        const EGLDisplay d = getPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, nullptr, nullptr);   // EGL_DEFAULT_DISPLAY
        if (d != EGL_NO_DISPLAY) return d;
    }
    // Mesa's own default could be the GBM platform on card0, which the overlay must not open and the
    // home holds itself.
    ALOGE("EGL has no surfaceless platform (EGL_MESA_platform_surfaceless): no display");
    return EGL_NO_DISPLAY;
}

extern "C" EGLBoolean __wrap_eglInitialize(EGLDisplay dpy, EGLint* major, EGLint* minor) {
    if (!nanolinux::overlayplane::overlayProcess()) return __real_eglInitialize(dpy, major, minor);
    const std::vector<int> before = cardFds();   // a Dual Screen lease is one, and stays its own master
    const EGLBoolean ok = __real_eglInitialize(dpy, major, minor);
    for (const int fd : cardFds()) {
        if (std::find(before.begin(), before.end(), fd) != before.end()) continue;
        const bool dropped = ioctl(fd, DRM_IOCTL_DROP_MASTER, 0) == 0;   // refused when it is not the master
        ALOGI("overlay: EGL opened the card (fd %d)%s", fd, dropped ? "; its DRM master is given up" : "");
    }
    const char* software = getenv("LIBGL_ALWAYS_SOFTWARE");
    if (software && strcmp(software, "1") == 0)
        nanolinux::gamepause::sendStageVerb(nanolinux::gamepause::stagePath(), "card-free");
    return ok;
}

extern "C" EGLBoolean __wrap_eglChooseConfig(EGLDisplay dpy, const EGLint* attrib_list, EGLConfig* configs,
                                             EGLint config_size, EGLint* num_config) {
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
        if (real) return real;   // a driver that has it (not Mesa): use it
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
