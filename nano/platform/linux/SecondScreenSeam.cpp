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

// Linux's side of the SecondScreen seam (platform/seams/SecondScreen.h; DUAL-1b2, CU-DUAL-9 to
// CU-DUAL-11): Dual Screen's second screen at the home, drawn by Nano's own Dual Screen pass.
//
// The session names the second screen in sys.thimsy.display.second while Dual Screen is arranged; the
// splash lit the main screen. Here the second connector is lit on a CRTC the splash left free, at its own
// mode, from three scanout buffers on the home's own card (drmAllocAhbTarget, as the main screen's).
// Nano's pass draws into a canvas the size it expects (its own turn, sDrmRotMat) and the copy turns it
// to the screen's (display/SecondScreen.h blitMatrix); when the two are the same turn the pass draws
// straight into the scanout buffer. The first frame is a modeset, the next ones legacy page flips with no
// event (FlipChain): the home drains its own events on the same card.
//
// Nano's surface for the screen is a 1x1 pbuffer: eglMakeCurrent needs one, and nothing draws into it.
// Every splash and take-back turns the other CRTCs off, so poll() names a new screen after each one
// (Display's splash count in the id) and Nano makes it again; drmStop frees the buffers first
// (sDrmPlatformStopHook) while the card is still open.
//
// The overlay process (`nano --overlay`, DUAL-1b3, CU-DUAL-12) draws the same way on its own card: the
// second screen's lease, which thimsy-stage hands it as descriptor 9 (THIMSY_DRM_LEASE_FD) while a
// game runs in Dual Screen. The lease holds only that screen's connector, CRTC and planes, and the
// overlay is its master, so the plan, the buffers and the flips are made on it; the main screen's
// lease is the game's. The Quick Menu, the button map and their pop-ups go there by nano-144's own
// rule (uiToPanel, panelUiWanted: a menu over a game is on the second screen, touch only), and so
// does the home's own menu when it opens beside its main screen. When the UI is on the second screen
// Nano's main pass draws into it (bind) and presents it (present) in place of the main screen.
//
// A device with two built-in panels (DUAL-PANEL-b3, CU-DUAL-PANEL-7): at a game's launch the session
// leases the panel Nano's menu was on to the game and the other to the overlay, and names that one in
// sys.thimsy.display.panel_second. The overlay lights it the same way (panelWant) and reports it as the
// built-in panel, not Dual Screen: nano-144's Control Center draws on it (renderControlCenterFrame),
// as the RG DS's overlay draws on its bottom display. The home never does; its own pass lights both
// panels (DUAL-PANEL-a).
//
// Needs EGL, GLES and a card: not built by the platform tests (G10 checks its syntax). Its plan and flips
// are display/SecondScreen.cpp, which secondscreen_test drives over a fake card.

#define LOG_TAG "ThimsySecondScreen"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#include <android/hardware_buffer.h>
#include <cutils/properties.h>
#include <drm.h>
#include <drm_mode.h>
#include <log/log.h>
#include <nanocompat/nanocompat.h>
#include <thimsy/kms.h>

#include "NanoMenuDrm.h"
#include "platform/linux/display/DrmBuffersGbm.h"
#include "platform/linux/display/Display.h"
#include "platform/linux/display/SecondScreen.h"
#include "NanoDockState.h"
#include "platform/seams/Dock.h"
#include "platform/seams/SecondScreen.h"

namespace ss = nanolinux::secondscreen;

namespace {

const char kDeviceRotationKey[] = "ro.thimsy.device.panel.rotation";
const char kRotationSourceKey[] = "ro.thimsy.device.panel.rotation_source";
const char kFbconRotate[] = "/sys/class/graphics/fbcon/rotate";
const char kPanelSecondKey[] = "sys.thimsy.display.panel_second";   // the overlay's panel (CU-DUAL-PANEL-5)

int sysIoctl(int fd, unsigned long request, void* arg) { return ::ioctl(fd, request, arg); }

const thimsy::kms::IoctlFn& io() {
    static const thimsy::kms::IoctlFn fn = [](int fd, unsigned long request, void* arg) {
        return ::ioctl(fd, request, arg);
    };
    return fn;
}

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

std::string trimmed(std::string s) {
    const char* ws = " \t\r\n";
    const size_t a = s.find_first_not_of(ws);
    if (a == std::string::npos) return "";
    return s.substr(a, s.find_last_not_of(ws) - a + 1);
}

std::string readFbcon() {
    const int fd = open(kFbconRotate, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return "";
    char buf[16] = {};
    const ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    return n > 0 ? std::string(buf, static_cast<size_t>(n)) : std::string();
}

int64_t nowMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

// The overlay process's Dual Screen lease (thimsy-stage's --lease-fd, kms::kLeaseFdEnv), -1 when none.
int leaseFd() {
    static int fd = -2;
    if (fd != -2) return fd;
    fd = -1;
    const int n = ss::parseLeaseFd(getenv(thimsy::kms::kLeaseFdEnv));
    if (n >= 0) {
        if (fcntl(n, F_GETFD) >= 0) {
            fd = n;
            fcntl(fd, F_SETFD, FD_CLOEXEC);   // a child Nano starts never takes the lease with it
            ALOGI("second screen: the overlay draws on its Dual Screen lease (fd %d)", fd);
            // Round 2's D1 (CU-REVIEW-46): the lease's file is thimsy-stage's for the whole launch, so
            // the buffers of an overlay that crashed are still on it. Their framebuffers are all it
            // holds (create's drmAllocAhbTargetOn with dropHandle), removed here, once, before this
            // overlay makes any.
            std::string err;
            const int removed = ss::removeFileFbs(fd, io(), &err);
            if (removed > 0)
                ALOGI("second screen: removed %d framebuffer(s) an earlier overlay left on the lease", removed);
            if (!err.empty()) ALOGW("second screen: the lease's leftover framebuffers: %s", err.c_str());
        }
    }
    return fd;
}

// The EGL image functions the targets need; the overlay process never ran drmSetupZeroCopy.
bool eglImageFunctions() {
    if (!android::sEglCreateImageKHR)
        android::sEglCreateImageKHR = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
    if (!android::sEglDestroyImageKHR)
        android::sEglDestroyImageKHR = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
    if (!android::sGlEGLImageTargetTexture2DOES)
        android::sGlEGLImageTargetTexture2DOES =
                (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)eglGetProcAddress("glEGLImageTargetTexture2DOES");
    return android::sEglCreateImageKHR && android::sEglDestroyImageKHR && android::sGlEGLImageTargetTexture2DOES;
}

// The session's name for the second screen: read again when the key changes.
std::atomic<bool> sKeyChanged{true};
int sObserver = -1;
std::string sName;
// The same for a two-panel device's bottom panel, and the connector poll() last chose (create's).
std::atomic<bool> sPanelKeyChanged{true};
int sPanelObserver = -1;
std::string sPanelName;
std::string sTarget;

// The screen lit here. Touched on the render thread only (Nano's loop and drmStop).
struct Screen {
    EGLDisplay dpy = EGL_NO_DISPLAY;
    int fd = -1;                           // the card: the home's (sDrmFd) or the overlay's lease
    bool overlay = false;                  // the overlay's: its main frames need their framebuffer back
    ss::MainTarget mainTarget;             // that framebuffer, from bind to present
    EGLSurface pbuffer = EGL_NO_SURFACE;   // Nano's surface for it (it destroys it)
    bool gpu = false;                      // the buffers below are made (false after drmStop's hook)
    ss::Plan plan;
    android::AhbRenderTarget slots[ss::FlipChain::kSlots] = {};
    std::unique_ptr<ss::FlipChain> chain;
    int nativeW = 0, nativeH = 0;          // the scanout buffers
    int logicalW = 0, logicalH = 0;        // what Nano lays the pass out in
    ss::Mat out;                           // the screen's own turn (outputMatrix)
    // Set at each bind from the matrix the pass draws with (sDrmRotMat), which the overlay changes
    // when its UI moves (nanoSetOverlayRenderRotation):
    int canvasW = 0, canvasH = 0;          // what the pass draws into
    bool direct = false;                   // the pass draws into the scanout buffer itself
    ss::Mat blit;
    GLuint canvasTex = 0, canvasFbo = 0, program = 0, vbo = 0;
    GLint uA = -1, uTex = -1, aPos = -1;
    int64_t lastErrorMs = 0;
};
Screen sScreen;
int64_t sLastFailMs = -1000000;

GLuint compile(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[256] = {};
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        ALOGW("second screen: shader: %s", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

// The copy: each scanout pixel at clip q samples the canvas at (A q + 1) / 2.
// The position is highp: mediump promises 10 bits, not enough to name one column of a 1920-wide canvas
// (linux/tests/test_second_screen_copy.py).
bool makeCopy(Screen* s) {
    static const char kVs[] =
            "attribute vec2 aPos;\n"
            "uniform mat2 uA;\n"
            "varying vec2 vUv;\n"
            "void main() {\n"
            "    vUv = (uA * aPos + 1.0) * 0.5;\n"
            "    gl_Position = vec4(aPos, 0.0, 1.0);\n"
            "}\n";
    static const char kFs[] =
            "precision mediump float;\n"
            "uniform sampler2D uTex;\n"
            "varying highp vec2 vUv;\n"
            "void main() { gl_FragColor = texture2D(uTex, vUv); }\n";
    const GLuint vs = compile(GL_VERTEX_SHADER, kVs);
    const GLuint fs = compile(GL_FRAGMENT_SHADER, kFs);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return false;
    }
    s->program = glCreateProgram();
    glAttachShader(s->program, vs);
    glAttachShader(s->program, fs);
    glLinkProgram(s->program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(s->program, GL_LINK_STATUS, &ok);
    if (!ok) {
        ALOGW("second screen: the copy's program did not link");
        return false;
    }
    s->uA = glGetUniformLocation(s->program, "uA");
    s->uTex = glGetUniformLocation(s->program, "uTex");
    s->aPos = glGetAttribLocation(s->program, "aPos");

    static const GLfloat kQuad[] = {-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f};
    GLint prevBuffer = 0;
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevBuffer);
    glGenBuffers(1, &s->vbo);
    glBindBuffer(GL_ARRAY_BUFFER, s->vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(kQuad), kQuad, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(prevBuffer));

    return true;
}

// The canvas at the size the pass draws now (bind); made again when that size changes.
bool makeCanvas(Screen* s, int w, int h) {
    if (s->canvasTex && s->canvasW == w && s->canvasH == h) return true;
    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    if (s->canvasFbo) {
        if (static_cast<GLuint>(prevFbo) == s->canvasFbo) prevFbo = 0;
        glDeleteFramebuffers(1, &s->canvasFbo);
    }
    if (s->canvasTex) glDeleteTextures(1, &s->canvasTex);
    s->canvasFbo = s->canvasTex = 0;
    s->canvasW = w;
    s->canvasH = h;
    GLint prevTex = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
    glGenTextures(1, &s->canvasTex);
    glBindTexture(GL_TEXTURE_2D, s->canvasTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, s->canvasW, s->canvasH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &s->canvasFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, s->canvasFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s->canvasTex, 0);
    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex));
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        ALOGW("second screen: the %dx%d canvas is incomplete (0x%x)", s->canvasW, s->canvasH, status);
        return false;
    }
    return true;
}

// As drmStop's releaseSlot: the FBO and texture, the EGL image, the framebuffer, the buffer.
void freeSlot(android::AhbRenderTarget* t, EGLDisplay dpy, int fd) {
    if (t->glFbo) glDeleteFramebuffers(1, &t->glFbo);
    if (t->glTexture) glDeleteTextures(1, &t->glTexture);
    if (t->eglImage != EGL_NO_IMAGE_KHR && dpy != EGL_NO_DISPLAY && android::sEglDestroyImageKHR)
        android::sEglDestroyImageKHR(dpy, t->eglImage);
    if (t->drmFbId != 0 && fd >= 0) ioctl(fd, DRM_IOCTL_MODE_RMFB, &t->drmFbId);
    if (t->ahb) AHardwareBuffer_release(t->ahb);
    *t = android::AhbRenderTarget{};
    t->eglImage = EGL_NO_IMAGE_KHR;
}

// The CRTC off and every buffer freed; Nano's pbuffer stays (it destroys it).
void freeGpu(Screen* s) {
    if (s->chain) {
        if (s->chain->lit()) s->chain->off();
        s->chain.reset();
    }
    GLint fbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo);
    for (android::AhbRenderTarget& t : s->slots) {
        if (fbo != 0 && static_cast<GLuint>(fbo) == t.glFbo) glBindFramebuffer(GL_FRAMEBUFFER, 0);
        freeSlot(&t, s->dpy, s->fd);
    }
    if (s->canvasFbo) {
        if (static_cast<GLuint>(fbo) == s->canvasFbo) glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteFramebuffers(1, &s->canvasFbo);
    }
    if (s->canvasTex) glDeleteTextures(1, &s->canvasTex);
    if (s->vbo) glDeleteBuffers(1, &s->vbo);
    if (s->program) glDeleteProgram(s->program);
    s->canvasFbo = s->canvasTex = s->vbo = s->program = 0;
    s->canvasW = s->canvasH = 0;
    s->gpu = false;
}

void (*sStopBefore)() = nullptr;  // the hook that was set before this one (the display's colour)
bool sStopChained = false;

// drmStop, with the card still open: the screen's buffers go before the splash turns its CRTC off.
void stopHook() {
    if (sScreen.gpu) {
        ALOGI("second screen: the home is leaving the screen, freeing %s's buffers", sScreen.plan.connector.c_str());
        freeGpu(&sScreen);
    }
    if (sStopBefore) sStopBefore();
}

// Whether fbo is one a pass on the second screen draws into.
bool ownFbo(const Screen& s, GLuint fbo) {
    if (fbo == 0) return false;
    for (const android::AhbRenderTarget& t : s.slots) {
        if (fbo == t.glFbo) return true;
    }
    return fbo == s.canvasFbo;
}

// Where the pass draws this frame, from the matrix it draws with now.
bool layout(Screen* s) {
    ss::Mat draw;
    for (int i = 0; i < 4; i++) draw.m[i] = android::sDrmRotMat[i];
    s->blit = ss::blitMatrix(draw, s->out);
    int w = 0, h = 0;
    ss::canvasSize(s->logicalW, s->logicalH, draw, &w, &h);
    s->direct = ss::isIdentity(s->blit) && w == s->nativeW && h == s->nativeH;
    if (s->direct) {
        s->canvasW = w;
        s->canvasH = h;
        return true;
    }
    return makeCanvas(s, w, h);
}

// A frame whose flip was refused, when no newer one follows it (FlipChain::settle): poll runs every loop
// turn, with the overlay parked over a game too, and never inside a pass.
void settleLastFrame() {
    Screen& s = sScreen;
    if (!s.chain || s.chain->waiting() < 0) return;
    std::string err;
    if (!s.chain->settle(nowMs(), &err)) ALOGW("second screen: the last frame: %s", err.c_str());
}

}  // namespace

namespace nanoseam {
namespace secondscreen {

bool available() { return true; }

bool poll(State* out) {
    settleLastFrame();
    if (sObserver < 0) {
        sObserver = nanocompat::addPropertyObserver(ss::kSecondKey,
                                                    [](std::string_view, std::string_view) { sKeyChanged = true; });
    }
    if (sKeyChanged.exchange(false)) {
        const std::string named = trimmed(prop(ss::kSecondKey));
        if (named != sName) ALOGI("second screen: the session names %s", named.empty() ? "none" : named.c_str());
        sName = named;
    }
    const nanolinux::display::HomeScreen home = nanolinux::display::homeScreen();
    ss::Want want = home.overlay ? ss::overlayWant(sName, leaseFd() >= 0,
                                                   trimmed(prop(nanolinux::display::kMainNowKey)))
                                 : ss::homeWant(sName, home.shown, home.onOutput, home.splashes);
    if (home.overlay && !want.on) {   // a two-panel device's bottom panel (CU-DUAL-PANEL-7)
        if (sPanelObserver < 0) {
            sPanelObserver = nanocompat::addPropertyObserver(
                    kPanelSecondKey, [](std::string_view, std::string_view) { sPanelKeyChanged = true; });
        }
        if (sPanelKeyChanged.exchange(false)) {
            const std::string named = trimmed(prop(kPanelSecondKey));
            if (named != sPanelName) ALOGI("second screen: the session names the bottom panel %s",
                                           named.empty() ? "none" : named.c_str());
            sPanelName = named;
        }
        // The bottom panel only while it is wanted: with neither, Dual Screen's answer stands, which
        // still says whether the main screen is the monitor (overlayChoice).
        want = ss::overlayChoice(want, ss::panelWant(sPanelName, leaseFd() >= 0));
    }
    // A monitor the session still names whose connector the DRM facts say is gone (the dock
    // removed while asleep, before the session's settle re-reads it): a ghost, and Dual Screen
    // is over (NanoDockState.h's shared rule; the session supplies the facts, Dock seam).
    // Asked only with such a monitor wanted: facts() reads four properties, and this runs every frame.
    if (want.on && !want.builtInPanel) {
        const nanoseam::dock::Facts f = nanoseam::dock::facts();
        const android::nanodock::WakeFacts wake{f.known, f.monitorNamed, f.monitorConnected};
        if (android::nanodock::ghostMonitor(wake)) {
            ALOGI("second screen: %s is named but not connected (a ghost): a single screen",
                  f.monitor.c_str());
            want.on = false;
            want.mainIsMonitor = false;
        }
    }
    sTarget = !want.on ? std::string() : want.builtInPanel ? sPanelName : sName;
    State now;
    now.on = want.on;
    now.id = want.id;
    now.mainIsMonitor = want.mainIsMonitor;
    now.builtInPanel = want.builtInPanel;
    static State sLast;
    static bool sHaveLast = false;
    const bool changed = !sHaveLast || now.on != sLast.on || now.id != sLast.id ||
                         now.mainIsMonitor != sLast.mainIsMonitor || now.builtInPanel != sLast.builtInPanel;
    sLast = now;
    sHaveLast = true;
    if (out && changed) *out = now;
    return changed;
}

bool create(void* eglDisplay, void* eglConfig, void* eglContext, Created* out) {
    (void)eglContext;
    if (out) *out = Created();
    if (sScreen.pbuffer != EGL_NO_SURFACE) release();
    const bool overlay = nanolinux::display::homeScreen().overlay;
    const int fd = overlay ? leaseFd() : android::sDrmFd;
    if (sTarget.empty() || fd < 0) return false;
    if (nowMs() - sLastFailMs < 1000) return false;   // one try a second while it fails

    Screen& s = sScreen;
    s = Screen();
    s.dpy = static_cast<EGLDisplay>(eglDisplay);
    s.fd = fd;
    s.overlay = overlay;
    std::string why;
    if (!eglImageFunctions()) {
        ALOGW("second screen: no EGL image functions");
        sLastFailMs = nowMs();
        return false;
    }
    if (!ss::plan(fd, io(), sTarget, &s.plan, &why, overlay)) {
        ALOGW("second screen: %s", why.c_str());
        sLastFailMs = nowMs();
        return false;
    }
    if (!s.plan.monitor) {
        s.plan.turnDeg = ss::panelTurn(prop(kRotationSourceKey),
                                       nanolinux::display::readPanelOrientation(fd, s.plan.connectorId,
                                                                                sysIoctl),
                                       readFbcon(), prop(kDeviceRotationKey));
    }
    s.nativeW = static_cast<int>(s.plan.mode.width);
    s.nativeH = static_cast<int>(s.plan.mode.height);
    ss::logicalSize(s.plan.mode.width, s.plan.mode.height, s.plan.turnDeg, &s.logicalW, &s.logicalH);
    s.out = ss::outputMatrix(s.plan.turnDeg);

    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    s.gpu = true;
    bool ok = true;
    uint32_t fbIds[ss::FlipChain::kSlots] = {};
    for (int i = 0; ok && i < ss::FlipChain::kSlots; i++) {
        s.slots[i].eglImage = EGL_NO_IMAGE_KHR;
        ok = android::drmAllocAhbTargetOn(fd, s.dpy, s.plan.mode.width, s.plan.mode.height, &s.slots[i],
                                          "second screen", overlay) &&
             s.slots[i].drmFbId != 0;
        fbIds[i] = s.slots[i].drmFbId;
    }
    if (ok) ok = makeCopy(&s) && layout(&s);
    if (ok) {
        const EGLint attrs[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
        s.pbuffer = eglCreatePbufferSurface(s.dpy, static_cast<EGLConfig>(eglConfig), attrs);
        if (s.pbuffer == EGL_NO_SURFACE) {
            ALOGW("second screen: eglCreatePbufferSurface failed: 0x%x", eglGetError());
            ok = false;
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
    if (!ok) {
        freeGpu(&s);
        s = Screen();
        sLastFailMs = nowMs();
        return false;
    }
    s.chain.reset(new ss::FlipChain(fd, io(), s.plan, fbIds));
    if (!overlay && !sStopChained) {
        sStopChained = true;
        sStopBefore = android::sDrmPlatformStopHook;
        android::sDrmPlatformStopHook = stopHook;
    }
    ALOGI("second screen: %s on CRTC %u at %dx%d%s, turned %d, drawn %dx%d%s", s.plan.connector.c_str(),
          s.plan.crtcId, s.nativeW, s.nativeH, overlay ? " (the overlay's lease)" : "", s.plan.turnDeg, s.canvasW,
          s.canvasH, s.direct ? " into the buffer itself" : "");
    if (out) {
        out->eglSurface = s.pbuffer;
        out->width = s.logicalW;
        out->height = s.logicalH;
    }
    return true;
}

bool owns(void* eglSurface) {
    return sScreen.pbuffer != EGL_NO_SURFACE && static_cast<EGLSurface>(eglSurface) == sScreen.pbuffer;
}

void bind(void* eglSurface) {
    Screen& s = sScreen;
    if (!owns(eglSurface) || !s.gpu || !s.chain) return;
    if (s.overlay) {   // before layout(), which may delete the canvas that is bound
        GLint bound = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &bound);
        s.mainTarget.left(static_cast<GLuint>(bound), ownFbo(s, static_cast<GLuint>(bound)));
    }
    if (!layout(&s)) return;
    glBindFramebuffer(GL_FRAMEBUFFER, s.direct ? s.slots[s.chain->target()].glFbo : s.canvasFbo);
    glViewport(0, 0, s.canvasW, s.canvasH);
}

bool present(void* eglDisplay, void* eglSurface) {
    (void)eglDisplay;
    if (!owns(eglSurface)) return false;
    Screen& s = sScreen;
    if (!s.gpu || !s.chain) return true;   // freed by drmStop: made again after the splash
    const int slot = s.chain->target();

    if (!s.direct) {
        // The canvas turned onto the scanout buffer, Nano's GL state kept.
        GLint prevProgram = 0, prevBuffer = 0, prevTex = 0, prevActive = 0, prevViewport[4] = {};
        GLint attribOn = 0;
        glGetIntegerv(GL_CURRENT_PROGRAM, &prevProgram);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevBuffer);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActive);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
        glGetIntegerv(GL_VIEWPORT, prevViewport);
        if (s.aPos >= 0) glGetVertexAttribiv(static_cast<GLuint>(s.aPos), GL_VERTEX_ATTRIB_ARRAY_ENABLED, &attribOn);
        const GLboolean blend = glIsEnabled(GL_BLEND);
        const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
        const GLboolean depth = glIsEnabled(GL_DEPTH_TEST);
        const GLboolean cull = glIsEnabled(GL_CULL_FACE);

        glBindFramebuffer(GL_FRAMEBUFFER, s.slots[slot].glFbo);
        glViewport(0, 0, s.nativeW, s.nativeH);
        glDisable(GL_BLEND);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glUseProgram(s.program);
        glUniformMatrix2fv(s.uA, 1, GL_FALSE, s.blit.m);
        glUniform1i(s.uTex, 0);
        glBindTexture(GL_TEXTURE_2D, s.canvasTex);
        glBindBuffer(GL_ARRAY_BUFFER, s.vbo);
        glEnableVertexAttribArray(static_cast<GLuint>(s.aPos));
        glVertexAttribPointer(static_cast<GLuint>(s.aPos), 2, GL_FLOAT, GL_FALSE, 0, nullptr);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

        if (!attribOn) glDisableVertexAttribArray(static_cast<GLuint>(s.aPos));
        glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(prevBuffer));
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex));
        glActiveTexture(static_cast<GLenum>(prevActive));
        glUseProgram(static_cast<GLuint>(prevProgram));
        glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);
        if (blend) glEnable(GL_BLEND);
        if (scissor) glEnable(GL_SCISSOR_TEST);
        if (depth) glEnable(GL_DEPTH_TEST);
        if (cull) glEnable(GL_CULL_FACE);
    }
    // The overlay's plane canvas again; 0 at the home, which binds its next buffer itself each frame.
    glBindFramebuffer(GL_FRAMEBUFFER, s.mainTarget.back());
    // The flip waits on the buffer's implicit fence (the dma-buf's reservation): the GPU's work is
    // only sent here.
    glFlush();

    std::string err;
    if (!s.chain->present(&err)) {
        const int64_t now = nowMs();
        if (now - s.lastErrorMs >= 1000) {
            ALOGW("second screen: %s", err.c_str());
            s.lastErrorMs = now;
        }
    }
    return true;
}

void release() {
    Screen& s = sScreen;
    if (s.gpu) {
        ALOGI("second screen: %s off", s.plan.connector.c_str());
        freeGpu(&s);
    }
    // Nano destroyed the pbuffer (releaseSecondarySurfaces, threadLoop's exit) before calling here.
    s = Screen();
}

}  // namespace secondscreen
}  // namespace nanoseam
