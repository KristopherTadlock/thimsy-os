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

// The EGL calls of Nano on Linux (display/EglWraps.cpp, CU-FIRST-BOOT-1) with Nano's own config choices
// (getEglConfig, nanoContextConfig: mk.d/first-boot.mk cuts them out of nano/). The first image's home
// ended here: every config of Mesa's surfaceless platform is a pbuffer one, and Nano's choice names no
// surface type, which EGL reads as EGL_WINDOW_BIT. First over a stand-in EGL that has only such
// configs, then over the Mesa of this machine, when it has one with the surfaceless platform.

#include <dlfcn.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <map>
#include <string>
#include <vector>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <drm.h>
#include <gtest/gtest.h>

#include "GamePause.h"
#include "display/DisplayOverlayPlane.h"

namespace android {
EGLConfig getEglConfig(const EGLDisplay& display, bool wantAlpha);
EGLConfig nanoContextConfig(EGLDisplay display, EGLContext context);
}  // namespace android

extern "C" {
EGLDisplay __wrap_eglGetDisplay(EGLNativeDisplayType id);
EGLBoolean __wrap_eglInitialize(EGLDisplay dpy, EGLint* major, EGLint* minor);
EGLBoolean __wrap_eglChooseConfig(EGLDisplay dpy, const EGLint* attribs, EGLConfig* configs, EGLint size, EGLint* n);
}

namespace {

bool gOverlay = false;

// Mesa's libEGL, or null while the stand-in answers.
void* gMesa = nullptr;
template <typename F>
F mesa(const char* name) {
    return reinterpret_cast<F>(dlsym(gMesa, name));
}

struct Config {
    EGLint id, surfaceType, alpha;
};

struct FakeEgl {
    bool surfaceless = true;
    std::vector<Config> configs = {{11, EGL_PBUFFER_BIT, 8}, {12, EGL_PBUFFER_BIT, 0}};
    EGLint contextConfig = 0;
    std::vector<int> opens;            // what eglInitialize opens
    int defaultDisplays = 0;           // eglGetDisplay calls that reached EGL
} gEgl;

int gDefaultDisplay, gSurfacelessDisplay;

// /proc/self/fd's links, for descriptors the test calls cards; and the DROP_MASTER calls.
std::map<int, std::string> gLinks;
std::vector<int> gDropped;

// What the stage was told, with the masters given up by then.
std::vector<std::string> gStage;

EGLDisplay getPlatformDisplay(EGLenum platform, void* native, const EGLint*) {
    return platform == EGL_PLATFORM_SURFACELESS_MESA && native == nullptr ? &gSurfacelessDisplay : EGL_NO_DISPLAY;
}

}  // namespace

namespace nanolinux {
namespace overlayplane {
bool overlayProcess() { return gOverlay; }
}  // namespace overlayplane
namespace gamepause {
std::string stagePath(const std::string&) { return "stage"; }
bool sendStageVerb(const std::string& path, const char* verb, bool) {
    gStage.push_back(path + " " + verb + " " + std::to_string(gDropped.size()));
    return true;
}
}  // namespace gamepause
}  // namespace nanolinux

// ------------------------------------------------------------------ EGL, as EglWraps.cpp's __real_* reach it

extern "C" {

EGLDisplay eglGetDisplay(EGLNativeDisplayType id) {
    if (gMesa) return mesa<decltype(&eglGetDisplay)>("eglGetDisplay")(id);
    gEgl.defaultDisplays++;
    return &gDefaultDisplay;
}

const char* eglQueryString(EGLDisplay dpy, EGLint name) {
    if (gMesa) return mesa<decltype(&eglQueryString)>("eglQueryString")(dpy, name);
    if (dpy == EGL_NO_DISPLAY && gEgl.surfaceless) return "EGL_EXT_platform_base EGL_MESA_platform_surfaceless";
    return dpy == EGL_NO_DISPLAY ? "EGL_EXT_platform_base EGL_MESA_platform_surfaceless_not" : "";
}

__eglMustCastToProperFunctionPointerType eglGetProcAddress(const char* name) {
    if (gMesa) return mesa<decltype(&eglGetProcAddress)>("eglGetProcAddress")(name);
    if (strcmp(name, "eglGetPlatformDisplayEXT") == 0)
        return reinterpret_cast<__eglMustCastToProperFunctionPointerType>(getPlatformDisplay);
    return nullptr;
}

EGLBoolean eglInitialize(EGLDisplay dpy, EGLint* major, EGLint* minor) {
    if (gMesa) return mesa<decltype(&eglInitialize)>("eglInitialize")(dpy, major, minor);
    for (const int fd : gEgl.opens) gLinks[fd] = "/dev/dri/card0";
    return EGL_TRUE;
}

// EGL 1.5, 3.4.1.2: EGL_CONFIG_ID alone when it is given, else EGL_SURFACE_TYPE is a mask whose default
// is EGL_WINDOW_BIT.
EGLBoolean eglChooseConfig(EGLDisplay dpy, const EGLint* attribs, EGLConfig* configs, EGLint size, EGLint* n) {
    if (gMesa) return mesa<decltype(&eglChooseConfig)>("eglChooseConfig")(dpy, attribs, configs, size, n);
    EGLint type = EGL_WINDOW_BIT, id = EGL_DONT_CARE, alpha = 0;
    for (const EGLint* a = attribs; a && a[0] != EGL_NONE; a += 2) {
        if (a[0] == EGL_SURFACE_TYPE) type = a[1];
        if (a[0] == EGL_CONFIG_ID) id = a[1];
        if (a[0] == EGL_ALPHA_SIZE) alpha = a[1];
    }
    *n = 0;
    for (Config& c : gEgl.configs) {
        if (id != EGL_DONT_CARE ? c.id != id : ((c.surfaceType & type) != type || c.alpha < alpha)) continue;
        if (*n < size) configs[*n] = &c;
        ++*n;
    }
    if (*n > size) *n = size;
    return EGL_TRUE;
}

EGLBoolean eglQueryContext(EGLDisplay dpy, EGLContext ctx, EGLint attribute, EGLint* value) {
    if (gMesa) return mesa<decltype(&eglQueryContext)>("eglQueryContext")(dpy, ctx, attribute, value);
    *value = gEgl.contextConfig;
    return attribute == EGL_CONFIG_ID;
}

ssize_t __real_readlinkat(int dir, const char* name, char* out, size_t size);
ssize_t __wrap_readlinkat(int dir, const char* name, char* out, size_t size) {
    const auto it = gLinks.find(atoi(name));
    if (it == gLinks.end()) return __real_readlinkat(dir, name, out, size);
    const size_t n = std::min(size, it->second.size());
    memcpy(out, it->second.data(), n);
    return static_cast<ssize_t>(n);
}

int __real_ioctl(int fd, unsigned long request, ...);
int __wrap_ioctl(int fd, unsigned long request, ...) {
    if (request == DRM_IOCTL_DROP_MASTER) {
        gDropped.push_back(fd);
        return 0;
    }
    va_list ap;
    va_start(ap, request);
    void* arg = va_arg(ap, void*);
    va_end(ap);
    return __real_ioctl(fd, request, arg);
}

}  // extern "C"

namespace {

class EglWraps : public ::testing::Test {
protected:
    void SetUp() override {
        gEgl = FakeEgl();
        gOverlay = false;
        gLinks.clear();
        gDropped.clear();
        gStage.clear();
        unsetenv("LIBGL_ALWAYS_SOFTWARE");
    }
};

EGLint idOf(EGLConfig c) { return c ? static_cast<const Config*>(c)->id : 0; }

TEST_F(EglWraps, TheHomeAndTheOverlayGetTheSurfacelessDisplay) {
    for (const bool overlay : {false, true}) {
        gOverlay = overlay;
        EXPECT_EQ(__wrap_eglGetDisplay(EGL_DEFAULT_DISPLAY), static_cast<EGLDisplay>(&gSurfacelessDisplay));
    }
    EXPECT_EQ(gEgl.defaultDisplays, 0);
}

TEST_F(EglWraps, ANamedNativeDisplayIsPassedOn) {
    int native = 0;
    EXPECT_EQ(__wrap_eglGetDisplay((EGLNativeDisplayType)&native), static_cast<EGLDisplay>(&gDefaultDisplay));
}

TEST_F(EglWraps, WithoutTheSurfacelessPlatformThereIsNoDisplay) {
    gEgl.surfaceless = false;   // the name is there only as part of another
    EXPECT_EQ(__wrap_eglGetDisplay(EGL_DEFAULT_DISPLAY), EGL_NO_DISPLAY);
    EXPECT_EQ(gEgl.defaultDisplays, 0);
}

TEST_F(EglWraps, NanosChoiceFindsAConfigWhereAllArePbufferOnes) {
    // Without the wrap it finds none: what the first image did.
    const EGLint nanos[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE};
    EGLConfig config = nullptr;
    EGLint n = -1;
    ASSERT_TRUE(eglChooseConfig(&gSurfacelessDisplay, nanos, &config, 1, &n));
    ASSERT_EQ(n, 0);

    EXPECT_EQ(idOf(android::getEglConfig(&gSurfacelessDisplay, false)), 11);
    gEgl.configs = {{12, EGL_PBUFFER_BIT, 0}, {11, EGL_PBUFFER_BIT, 8}};
    EXPECT_EQ(idOf(android::getEglConfig(&gSurfacelessDisplay, true)), 11);
}

TEST_F(EglWraps, TheContextsConfigIsFoundById) {
    gEgl.contextConfig = 12;
    EXPECT_EQ(idOf(android::nanoContextConfig(&gSurfacelessDisplay, nullptr)), 12);
}

TEST_F(EglWraps, ANamedSurfaceTypeIsKept) {
    const EGLint window[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_NONE};
    EGLConfig config = nullptr;
    EGLint n = -1;
    ASSERT_TRUE(__wrap_eglChooseConfig(&gSurfacelessDisplay, window, &config, 1, &n));
    EXPECT_EQ(n, 0);
    n = -1;
    ASSERT_TRUE(__wrap_eglChooseConfig(&gSurfacelessDisplay, nullptr, &config, 1, &n));   // no list at all
    EXPECT_EQ(n, 1);
}

TEST_F(EglWraps, TheOverlayGivesUpTheMasterOfACardEglOpened) {
    const int lease = open("/dev/null", O_RDONLY), card = open("/dev/null", O_RDONLY);
    ASSERT_GE(lease, 0);
    ASSERT_GE(card, 0);
    gLinks[lease] = "/dev/dri/card0";   // the Dual Screen lease: open before EGL starts
    gEgl.opens = {card};
    gOverlay = true;
    EXPECT_TRUE(__wrap_eglInitialize(&gSurfacelessDisplay, nullptr, nullptr));
    EXPECT_EQ(gDropped, std::vector<int>{card});

    // The home is the card's master and stays it.
    gDropped.clear();
    gLinks.erase(card);
    gOverlay = false;
    EXPECT_TRUE(__wrap_eglInitialize(&gSurfacelessDisplay, nullptr, nullptr));
    EXPECT_TRUE(gDropped.empty());
    close(lease);
    close(card);
}

TEST_F(EglWraps, TheStageHearsThatASoftwareOverlayHasLeftTheCard) {
    const int card = open("/dev/null", O_RDONLY);
    ASSERT_GE(card, 0);
    gEgl.opens = {card};
    gOverlay = true;
    EXPECT_TRUE(__wrap_eglInitialize(&gSurfacelessDisplay, nullptr, nullptr));
    EXPECT_TRUE(gStage.empty());   // a GPU's driver: the stage does not wait

    gLinks.clear();
    gDropped.clear();
    setenv("LIBGL_ALWAYS_SOFTWARE", "1", 1);
    EXPECT_TRUE(__wrap_eglInitialize(&gSurfacelessDisplay, nullptr, nullptr));
    EXPECT_EQ(gStage, std::vector<std::string>{"stage card-free 1"});   // after the master was given up

    gStage.clear();
    gOverlay = false;
    EXPECT_TRUE(__wrap_eglInitialize(&gSurfacelessDisplay, nullptr, nullptr));
    EXPECT_TRUE(gStage.empty());
    unsetenv("LIBGL_ALWAYS_SOFTWARE");
    close(card);
}

TEST_F(EglWraps, ARenderNodeIsLeftAlone) {
    const int node = open("/dev/null", O_RDONLY);
    ASSERT_GE(node, 0);
    gLinks[node] = "/dev/dri/renderD128";
    gOverlay = true;
    EXPECT_TRUE(__wrap_eglInitialize(&gSurfacelessDisplay, nullptr, nullptr));
    EXPECT_TRUE(gDropped.empty());
    close(node);
}

// What readyToRun does on Mesa, up to a current context: 0 done, 2 no such Mesa here, else the step that
// failed. In a child: Mesa keeps memory for the process's life.
int readyToRunOnMesa() {
    gMesa = dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!gMesa) return 2;
    const char* exts = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    if (!exts || !strstr(exts, "EGL_MESA_platform_surfaceless")) return 2;
    setenv("LIBGL_ALWAYS_SOFTWARE", "1", 1);
    const EGLDisplay display = __wrap_eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (display == EGL_NO_DISPLAY) return 10;
    if (!__wrap_eglInitialize(display, nullptr, nullptr)) return 11;
    for (const bool alpha : {false, true}) {
        const EGLConfig config = android::getEglConfig(display, alpha);
        if (!config) return 12;
        const EGLint size[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
        const EGLSurface surface =
            mesa<decltype(&eglCreatePbufferSurface)>("eglCreatePbufferSurface")(display, config, size);
        if (surface == EGL_NO_SURFACE) return 13;
        const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
        const EGLContext context =
            mesa<decltype(&eglCreateContext)>("eglCreateContext")(display, config, EGL_NO_CONTEXT, version);
        if (context == EGL_NO_CONTEXT) return 14;
        if (!mesa<decltype(&eglMakeCurrent)>("eglMakeCurrent")(display, surface, surface, context)) return 15;
        if (android::nanoContextConfig(display, context) != config) return 16;
    }
    return 0;
}

TEST_F(EglWraps, OnThisMachinesMesa) {
    const pid_t child = fork();
    ASSERT_GE(child, 0);
    if (child == 0) _exit(readyToRunOnMesa());
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status)) << status;
    if (WEXITSTATUS(status) == 2) {
        printf("  skipped: no Mesa libEGL.so.1 with the surfaceless platform here\n");
        return;
    }
    EXPECT_EQ(WEXITSTATUS(status), 0);
}

}  // namespace
