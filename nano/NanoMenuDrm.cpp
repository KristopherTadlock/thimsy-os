/*
 * Copyright (C) 2026 GammaOS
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

#define LOG_TAG "GammaOSNano"

#include <algorithm>
#include <vector>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

#include <cutils/properties.h>
#include <utils/Log.h>
#include <utils/SystemClock.h>
#include <utils/Timers.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#include <drm.h>
#include <drm_mode.h>
#include <drm_fourcc.h>

#include <android/hardware_buffer.h>

// Include NanoMenuDrm.h BEFORE arm_neon.h so GAMMAOS_NANO_HAVE_NEON is defined
#include "NanoMenuDrm.h"
#include "NanoPlatform.h"   // nanoplat::get().power: countsGivenUpSuspends
#include "NanoCanvasTurn.h"
#include "NanoDrmRing.h"    // the first picture before the ring's other buffers (host-tested)

#if GAMMAOS_NANO_HAVE_NEON
#include <arm_neon.h>
#endif

namespace android {

// ---------------------------------------------------------------------------
// DRM variable definitions
// ---------------------------------------------------------------------------

int sDrmFd = -1;
std::vector<DrmDisplay> sDrmDisplays;
bool sDrmActive = false;
int sDrmRotationDeg = 0;
int sDrmHomeTurnDeg = 0;   // the Screen Orientation row's turn of the home (NanoMenuDrm.h; ORIENT W40-D4b)
int drmContentTurnDeg() { return android::canvasturn::contentTurn(sDrmRotationDeg, sDrmHomeTurnDeg); }
bool sDrmZeroCopy = false;
bool sDrmGlRotation = false;
bool sDrmYFlipForPrime = false;
bool sDrmFlipH = false;
bool sDrmFlipV = false;
bool sDrmSampleByMatrix = false;
bool sDrmVblankBroken = false;
int sPendingFlipEvents = 0;
int sDrmSecondaryRotDeg = 0;       // mount rotation of the VOP port 1 panel (persist.gsf.rot.1 / persist.gsf.sec_rot)
int sDrmVp1DisplayIdx = -1;        // index in sDrmDisplays of the panel on VOP video port 1, -1 if none
                                   // (both: of the port the platform's mount-turn hook names, where it names another)
bool sDrmPrimaryTurned = false;    // nano home: the primary ring's panel is the turned (port 1) one
bool sDrmSecondaryTurned = false;  // nano home: the secondary ring's panel is the turned one

// Turned-panel resolve. The passes keep rendering exactly as on an untouched
// panel (every matrix, flip and glyph path unchanged) into a shared scratch FBO;
// right before the slot's fence / flip the scratch image is drawn into the real
// scanout AHB with its texture coordinates turned 180 degrees. One fullscreen
// textured quad per turned panel per frame, well under a millisecond on the G52.
struct TurnScratch { GLuint fbo = 0, tex = 0; uint32_t w = 0, h = 0; };
static TurnScratch sTurnPrimary, sTurnSecondary;
static GLuint sTurnProg = 0;
static GLint sTurnPosLoc = -1, sTurnUvLoc = -1, sTurnTexLoc = -1;

static GLuint drmTurnCompile(GLenum type, const char* src) {
    GLuint sh = glCreateShader(type);
    glShaderSource(sh, 1, &src, nullptr);
    glCompileShader(sh);
    GLint ok = GL_FALSE;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) { glDeleteShader(sh); return 0; }
    return sh;
}

static bool drmTurnEnsureProgram() {
    if (sTurnProg) return true;
    static const char* kVs =
        "attribute vec2 aPos; attribute vec2 aUv; varying vec2 vUv;\n"
        "void main() { gl_Position = vec4(aPos, 0.0, 1.0); vUv = aUv; }\n";
    static const char* kFs =
        "precision mediump float; varying vec2 vUv; uniform sampler2D uTex;\n"
        "void main() { gl_FragColor = texture2D(uTex, vUv); }\n";
    GLuint vs = drmTurnCompile(GL_VERTEX_SHADER, kVs);
    GLuint fs = drmTurnCompile(GL_FRAGMENT_SHADER, kFs);
    if (!vs || !fs) { if (vs) glDeleteShader(vs); if (fs) glDeleteShader(fs); return false; }
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs); glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs); glDeleteShader(fs);
    GLint ok = GL_FALSE;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) { glDeleteProgram(prog); ALOGW("NanoMenu DRM turn: blit program failed to link"); return false; }
    sTurnProg = prog;
    sTurnPosLoc = glGetAttribLocation(prog, "aPos");
    sTurnUvLoc  = glGetAttribLocation(prog, "aUv");
    sTurnTexLoc = glGetUniformLocation(prog, "uTex");
    return true;
}

// Redirect a ring slot's rendering into the (shared, lazily created) scratch FBO
// and remember the real scanout FBO for the resolve.
static void drmTurnAttach(AhbRenderTarget* t, TurnScratch* s, const char* label) {
    if (!t->glFbo || t->scanFbo) return;
    if (!drmTurnEnsureProgram()) return;
    if (!s->fbo) {
        GLint prevFbo = 0, prevTex = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
        glGenTextures(1, &s->tex);
        glBindTexture(GL_TEXTURE_2D, s->tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)t->w, (GLsizei)t->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenFramebuffers(1, &s->fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, s->fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s->tex, 0);
        const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
        glBindTexture(GL_TEXTURE_2D, (GLuint)prevTex);
        if (status != GL_FRAMEBUFFER_COMPLETE) {
            ALOGW("NanoMenu DRM turn: scratch FBO(%s) incomplete 0x%x", label, status);
            glDeleteFramebuffers(1, &s->fbo); glDeleteTextures(1, &s->tex);
            s->fbo = s->tex = 0;
            return;
        }
        s->w = t->w; s->h = t->h;
        ALOGW("NanoMenu DRM turn: %s renders into a %ux%u scratch, resolved 180 into scanout", label, s->w, s->h);
    }
    t->scanFbo = t->glFbo;
    t->glFbo = s->fbo;
}

static void drmTurnBlit(AhbRenderTarget& t, const TurnScratch& s) {
    if (!t.scanFbo || !s.tex || !sTurnProg) return;
    GLint prevFbo = 0, prevProg = 0, prevTex = 0, prevActive = 0, prevArray = 0, prevVp[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    glGetIntegerv(GL_CURRENT_PROGRAM, &prevProg);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActive);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevArray);
    glGetIntegerv(GL_VIEWPORT, prevVp);
    const GLboolean blend = glIsEnabled(GL_BLEND), scissor = glIsEnabled(GL_SCISSOR_TEST);
    const GLboolean depth = glIsEnabled(GL_DEPTH_TEST), cull = glIsEnabled(GL_CULL_FACE);
    GLint posWas = 0, uvWas = 0;
    if (sTurnPosLoc >= 0) glGetVertexAttribiv((GLuint)sTurnPosLoc, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &posWas);
    if (sTurnUvLoc >= 0)  glGetVertexAttribiv((GLuint)sTurnUvLoc,  GL_VERTEX_ATTRIB_ARRAY_ENABLED, &uvWas);

    glBindFramebuffer(GL_FRAMEBUFFER, t.scanFbo);
    glViewport(0, 0, (GLsizei)t.w, (GLsizei)t.h);
    glDisable(GL_BLEND); glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE);
    glUseProgram(sTurnProg);
    glBindTexture(GL_TEXTURE_2D, s.tex);
    glUniform1i(sTurnTexLoc, 0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    // Fullscreen strip; texture coordinates turned 180 degrees (u,v) -> (1-u,1-v).
    static const GLfloat kPos[8] = { -1.f, -1.f,  1.f, -1.f,  -1.f, 1.f,  1.f, 1.f };
    static const GLfloat kUv[8]  = {  1.f,  1.f,  0.f,  1.f,   1.f, 0.f,  0.f, 0.f };
    glVertexAttribPointer((GLuint)sTurnPosLoc, 2, GL_FLOAT, GL_FALSE, 0, kPos);
    glEnableVertexAttribArray((GLuint)sTurnPosLoc);
    glVertexAttribPointer((GLuint)sTurnUvLoc, 2, GL_FLOAT, GL_FALSE, 0, kUv);
    glEnableVertexAttribArray((GLuint)sTurnUvLoc);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    if (!posWas) glDisableVertexAttribArray((GLuint)sTurnPosLoc);
    if (!uvWas)  glDisableVertexAttribArray((GLuint)sTurnUvLoc);
    glBindBuffer(GL_ARRAY_BUFFER, (GLuint)prevArray);
    glBindTexture(GL_TEXTURE_2D, (GLuint)prevTex);
    glActiveTexture((GLenum)prevActive);
    glUseProgram((GLuint)prevProg);
    if (blend) glEnable(GL_BLEND);
    if (scissor) glEnable(GL_SCISSOR_TEST);
    if (depth) glEnable(GL_DEPTH_TEST);
    if (cull) glEnable(GL_CULL_FACE);
    glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
}

void drmResolveTurnedTargets(int idx) {
    if (idx < 0 || idx >= AHB_RING_DEPTH) return;
    if (sDrmPrimaryTurned)   drmTurnBlit(sAhbRingPrimary[idx],   sTurnPrimary);
    if (sDrmSecondaryTurned) drmTurnBlit(sAhbRingSecondary[idx], sTurnSecondary);
}

int drmPanelMountRotationDeg(int port) {
    // The platform's (DUAL-PANEL): it names any port's turn itself, port 0's included.
    if (sDrmPanelMountTurnHook) return port >= 0 ? sDrmPanelMountTurnHook(port) : 0;
    if (port <= 0) return 0;   // port 0 is SurfaceFlinger's primary: ro.surface_flinger.primary_display_orientation
    auto toDeg = [](const char* s) -> int {
        if (!strcmp(s, "ORIENTATION_90")  || !strcmp(s, "90"))  return 90;
        if (!strcmp(s, "ORIENTATION_180") || !strcmp(s, "180")) return 180;
        if (!strcmp(s, "ORIENTATION_270") || !strcmp(s, "270")) return 270;
        return 0;
    };
    char key[PROPERTY_KEY_MAX];
    char val[PROPERTY_VALUE_MAX];
    snprintf(key, sizeof(key), "persist.gsf.rot.%d", port);
    if (property_get(key, val, "") > 0) return toDeg(val);
    if (property_get("persist.gsf.sec_rot", val, "") > 0) return toDeg(val);
    return 0;
}
uint32_t sCrtcIds[kMaxCrtcTrack] = {0};
int sCrtcPending[kMaxCrtcTrack] = {0};
int sCrtcTrackCount = 0;
int sVsyncEnabled = -1;
float sDrmRotMat[4] = {1.0f, 0.0f, 0.0f, 1.0f}; // identity

// EGL extension function pointers
PFNEGLCREATEIMAGEKHRPROC sEglCreateImageKHR = nullptr;
PFNEGLDESTROYIMAGEKHRPROC sEglDestroyImageKHR = nullptr;
PFNGLEGLIMAGETARGETTEXTURE2DOESPROC sGlEGLImageTargetTexture2DOES = nullptr;
PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC sEglGetNativeClientBufferANDROID = nullptr;
PFNEGLCREATESYNCKHRPROC_LOCAL sEglCreateSyncKHR = nullptr;
PFNEGLDESTROYSYNCKHRPROC_LOCAL sEglDestroySyncKHR = nullptr;
PFNEGLCLIENTWAITSYNCKHRPROC_LOCAL sEglClientWaitSyncKHR = nullptr;
PFNEGLDUPNATIVEFENCEFDANDROIDPROC_LOCAL sEglDupNativeFenceFDANDROID = nullptr;
EGLDisplay sRingEglDpy = EGL_NO_DISPLAY;

// AHB ring arrays
AhbRenderTarget sAhbRingPrimary[AHB_RING_DEPTH] = {};
AhbRenderTarget sAhbRingSecondary[AHB_RING_DEPTH] = {};
// Explicit default-init to EGL_NO_SYNC_KHR (typedef'd to void* 0) for
// every ring slot. Zero-init is fine but the explicit per-slot default
// is harmless and clarifies intent. Sized off AHB_RING_DEPTH so bumping
// the ring does not silently leave uninitialized entries.
EGLSyncKHR sAhbRingSyncPrimary[AHB_RING_DEPTH] = {};
int sRingRenderIdx = 0;
int sRingPresentIdx = 0;
int sRingPrimedCount = 0;
bool sDrmPlatformLateRing = false;
bool sDrmRingPending = false;

int sDrmPrimaryIdx = 0;
int64_t sDrmRescanDeadlineNs = 0;

// The platform's output (NanoMenuDrm.h; DISP-OUT). The firmware leaves all three as they are here.
bool sDrmPlatformOutput = false;
uint32_t sDrmOutputConnector = 0;
int (*sDrmOutputModePick)(const struct drm_mode_modeinfo* modes, int count) = nullptr;
// The platform's panel refresh pick and frame hook (NanoMenuDrm.h; DISPLAY-2). The firmware leaves
// both null, so its splash and its presents are as before.
int (*sDrmPanelModePick)(const struct drm_mode_modeinfo* modes, int count,
                         const struct drm_mode_modeinfo* current) = nullptr;
void (*sDrmPlatformFrameHook)() = nullptr;
void (*sDrmPlatformStopHook)() = nullptr;
int (*sDrmPanelMainPortHook)() = nullptr;
int (*sDrmPanelMountTurnHook)(int port) = nullptr;
void (*sDrmDisplaysChangedHook)() = nullptr;
void (*sDrmPlatformSplashPaint)(int fd, uint32_t crtcId, uint32_t connId, const DrmBuffer& buffer, uint32_t w,
                                uint32_t h) = nullptr;

// ---------------------------------------------------------------------------
// EGL setup
// ---------------------------------------------------------------------------

EGLConfig getEglConfig(const EGLDisplay& display, bool wantAlpha) {
    EGLint attribs[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, wantAlpha ? 8 : 0, EGL_DEPTH_SIZE, 0, EGL_NONE
    };
    EGLint numConfigs = 0;
    EGLConfig config = nullptr;
    eglChooseConfig(display, attribs, &config, 1, &numConfigs);
    return config;
}

// ---------------------------------------------------------------------------
// Per-CRTC tracking
// ---------------------------------------------------------------------------

int drmCrtcSlot(uint32_t crtcId) {
    for (int i = 0; i < sCrtcTrackCount; i++) {
        if (sCrtcIds[i] == crtcId) return i;
    }
    if (sCrtcTrackCount < kMaxCrtcTrack) {
        sCrtcIds[sCrtcTrackCount] = crtcId;
        return sCrtcTrackCount++;
    }
    return -1;
}

// What a page flip with an event is tagged with (its user_data): the top bit and a number that moves
// on when the wait for its event is given up. An event that comes after that is then known for what it
// is, and does not pass for the next flip's, which would put every later wait one flip behind.
static constexpr uint64_t kFlipTagBit = 1ULL << 63;
static uint64_t sFlipTag = kFlipTagBit;

static bool drmFlipEventGivenUp(const struct drm_event* ev) {
    if (ev->length < sizeof(struct drm_event_vblank)) return false;
    const uint64_t tag = ((const struct drm_event_vblank*)ev)->user_data;
    return (tag & kFlipTagBit) != 0 && tag != sFlipTag;
}

static void drmGiveUpPendingFlips() {
    sPendingFlipEvents = 0;
    for (int i = 0; i < sCrtcTrackCount; i++) sCrtcPending[i] = 0;
    sFlipTag++;
}

// Helper: when vsync is disabled, cap iter rate at 60 fps via usleep on a
// monotonic deadline. Same call site as the vsync gate so the loop runs at
// the same effective rate -- only the pacing source changes.
void drmPaceWithoutVsync() {
    static int64_t sNextDeadlineUs = 0;
    constexpr int64_t kFrameUs = 16667;  // ~60 Hz
    int64_t nowUs = systemTime(SYSTEM_TIME_MONOTONIC) / 1000LL;
    if (sNextDeadlineUs == 0) {
        sNextDeadlineUs = nowUs + kFrameUs;
        return;
    }
    if (nowUs < sNextDeadlineUs) {
        usleep((useconds_t)(sNextDeadlineUs - nowUs));
        nowUs = systemTime(SYSTEM_TIME_MONOTONIC) / 1000LL;
    }
    // If we were already past the deadline (slow frame), reset to "now" so
    // we don't try to catch up by submitting back-to-back -- just keep
    // pacing at 60 fps from the current moment.
    if (nowUs > sNextDeadlineUs + kFrameUs) {
        sNextDeadlineUs = nowUs + kFrameUs;
    } else {
        sNextDeadlineUs += kFrameUs;
    }
}

// ---------------------------------------------------------------------------
// DRM buffer and display setup
// ---------------------------------------------------------------------------

// Create and map a double-buffered dumb buffer pair for a DRM CRTC. Shared
// by drmEarlySplash (first-pass enumeration) and drmRescanDisplays (late
// re-probe for displays that weren't ready at splash time).
bool drmCreateDumbBuffer(int fd, uint32_t w, uint32_t h, DrmBuffer* out) {
    struct drm_mode_create_dumb create = {};
    create.width = w; create.height = h; create.bpp = 32;
    if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &create) != 0) return false;

    struct drm_gem_close gc = {};
    gc.handle = create.handle;
    struct drm_mode_map_dumb mapReq = {};
    mapReq.handle = create.handle;
    if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &mapReq) != 0) {
        ioctl(fd, DRM_IOCTL_GEM_CLOSE, &gc); return false;
    }

    void* mapped = mmap(nullptr, create.size, PROT_READ | PROT_WRITE,
                       MAP_SHARED, fd, mapReq.offset);
    if (mapped == MAP_FAILED) {
        ioctl(fd, DRM_IOCTL_GEM_CLOSE, &gc); return false;
    }

    // Fill with dark background so the display isn't garbage on first scanout
    uint32_t* px = (uint32_t*)mapped;
    for (uint32_t i = 0; i < w * h; i++) px[i] = 0xFF1A0D0D;

    struct drm_mode_fb_cmd fbCmd = {};
    fbCmd.width = w; fbCmd.height = h;
    fbCmd.pitch = create.pitch; fbCmd.bpp = 32; fbCmd.depth = 24;
    fbCmd.handle = create.handle;
    if (ioctl(fd, DRM_IOCTL_MODE_ADDFB, &fbCmd) != 0) {
        munmap(mapped, create.size); ioctl(fd, DRM_IOCTL_GEM_CLOSE, &gc); return false;
    }
    out->handle = create.handle;
    out->fbId = fbCmd.fb_id;
    out->pitch = create.pitch;
    out->size = create.size;
    out->mapped = mapped;
    out->dmaFd = -1;
    out->eglImage = EGL_NO_IMAGE_KHR;
    out->glTexture = 0;
    out->glFbo = 0;
    return true;
}

static int drmCrtcIndex(int fd, uint32_t crtcId);   // below, with the page flips

// Atomic ALLOW_MODESET fallback for drivers whose legacy SETCRTC returns
// EINVAL (Qualcomm SDE with cont_splash). Shared by the boot splash
// (drmTryAddDisplay) and the wake-time recommit (drmResumeRecommit) so the
// two paths cannot drift. Do NOT disable the CRTC first - that tears down
// the DSI backlight controller permanently on SDE.
static int drmAtomicModesetFallback(int fd, uint32_t crtcId, uint32_t connId,
                                    const struct drm_mode_modeinfo& mode,
                                    uint32_t fbId, uint32_t w, uint32_t h) {
    struct drm_set_client_cap cap = {};
    cap.capability = DRM_CLIENT_CAP_UNIVERSAL_PLANES; cap.value = 1;
    ioctl(fd, DRM_IOCTL_SET_CLIENT_CAP, &cap);
    cap.capability = DRM_CLIENT_CAP_ATOMIC; cap.value = 1;
    ioctl(fd, DRM_IOCTL_SET_CLIENT_CAP, &cap);

    // The kernel writes the object's own count back, however much room it was given: read only what
    // was asked for (a Qualcomm plane has more than 64 properties).
    auto findProp = [&](uint32_t objId, uint32_t objType, const char* name, uint64_t* value = nullptr) -> uint32_t {
        struct drm_mode_obj_get_properties p = {};
        p.obj_id = objId; p.obj_type = objType;
        if (ioctl(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &p) != 0 || p.count_props == 0) return 0;
        std::vector<uint32_t> pids(p.count_props);
        std::vector<uint64_t> pvals(p.count_props);
        struct drm_mode_obj_get_properties p2x = {};
        p2x.obj_id = objId; p2x.obj_type = objType;
        p2x.count_props = p.count_props;
        p2x.props_ptr = (uint64_t)(uintptr_t)pids.data();
        p2x.prop_values_ptr = (uint64_t)(uintptr_t)pvals.data();
        if (ioctl(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &p2x) != 0) return 0;
        const uint32_t count = std::min(p.count_props, p2x.count_props);
        for (uint32_t i = 0; i < count; i++) {
            struct drm_mode_get_property gp = {};
            gp.prop_id = pids[i];
            if (ioctl(fd, DRM_IOCTL_MODE_GETPROPERTY, &gp) != 0) continue;
            if (strcmp(gp.name, name) == 0) {
                if (value) *value = pvals[i];
                return pids[i];
            }
        }
        return 0;
    };

    // The plane: the first primary one that can show on this CRTC and is not another CRTC's; the
    // card's first plane when none says so.
    uint32_t planeId = 0;
    {
        uint32_t crtcBit = 0;
        const int crtcIdx = drmCrtcIndex(fd, crtcId);
        if (crtcIdx >= 0 && crtcIdx < 32) crtcBit = 1u << crtcIdx;
        struct drm_mode_get_plane_res pr = {};
        ioctl(fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &pr);
        std::vector<uint32_t> planeIds(pr.count_planes);
        struct drm_mode_get_plane_res pr2 = {};
        pr2.count_planes = pr.count_planes;
        pr2.plane_id_ptr = (uint64_t)(uintptr_t)planeIds.data();
        if (pr.count_planes > 0 && ioctl(fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &pr2) == 0) {
            planeIds.resize(std::min(pr.count_planes, pr2.count_planes));
            if (!planeIds.empty()) planeId = planeIds[0];
            for (uint32_t id : planeIds) {
                struct drm_mode_get_plane gp = {};
                gp.plane_id = id;
                if (ioctl(fd, DRM_IOCTL_MODE_GETPLANE, &gp) != 0 || !(gp.possible_crtcs & crtcBit) ||
                    (gp.crtc_id != 0 && gp.crtc_id != crtcId))
                    continue;
                uint64_t type = 0;
                if (findProp(id, DRM_MODE_OBJECT_PLANE, "type", &type) != 0 && type == 1 /* primary */) {
                    planeId = id;
                    break;
                }
            }
        }
    }

    struct drm_mode_create_blob blob = {};
    blob.data = (uint64_t)(uintptr_t)&mode;
    blob.length = sizeof(mode);
    ioctl(fd, DRM_IOCTL_MODE_CREATEPROPBLOB, &blob);

    uint32_t objs[] = { crtcId, connId, planeId };
    uint32_t counts[] = { 2, 1, 10 };
    uint32_t aprops[] = {
        findProp(crtcId, DRM_MODE_OBJECT_CRTC, "ACTIVE"),
        findProp(crtcId, DRM_MODE_OBJECT_CRTC, "MODE_ID"),
        findProp(connId, DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID"),
        findProp(planeId, DRM_MODE_OBJECT_PLANE, "FB_ID"),
        findProp(planeId, DRM_MODE_OBJECT_PLANE, "CRTC_ID"),
        findProp(planeId, DRM_MODE_OBJECT_PLANE, "SRC_X"),
        findProp(planeId, DRM_MODE_OBJECT_PLANE, "SRC_Y"),
        findProp(planeId, DRM_MODE_OBJECT_PLANE, "SRC_W"),
        findProp(planeId, DRM_MODE_OBJECT_PLANE, "SRC_H"),
        findProp(planeId, DRM_MODE_OBJECT_PLANE, "CRTC_X"),
        findProp(planeId, DRM_MODE_OBJECT_PLANE, "CRTC_Y"),
        findProp(planeId, DRM_MODE_OBJECT_PLANE, "CRTC_W"),
        findProp(planeId, DRM_MODE_OBJECT_PLANE, "CRTC_H"),
    };
    uint64_t values[] = {
        1, blob.blob_id,
        crtcId,
        fbId, crtcId,
        0, 0, (uint64_t)w << 16, (uint64_t)h << 16,
        0, 0, w, h,
    };

    struct drm_mode_atomic atomic = {};
    atomic.flags = DRM_MODE_ATOMIC_ALLOW_MODESET;
    atomic.count_objs = 3;
    atomic.objs_ptr = (uint64_t)(uintptr_t)objs;
    atomic.count_props_ptr = (uint64_t)(uintptr_t)counts;
    atomic.props_ptr = (uint64_t)(uintptr_t)aprops;
    atomic.prop_values_ptr = (uint64_t)(uintptr_t)values;

    const int rc = ioctl(fd, DRM_IOCTL_MODE_ATOMIC, &atomic);
    const int err = errno;
    // The CRTC holds its own reference to the mode: this process's goes now, not with the fd.
    if (blob.blob_id != 0) {
        struct drm_mode_destroy_blob gone = {};
        gone.blob_id = blob.blob_id;
        ioctl(fd, DRM_IOCTL_MODE_DESTROYPROPBLOB, &gone);
    }
    errno = err;   // the callers report it
    return rc;
}

// Whether a connector is DisplayPort or HDMI, and the encoder driving it. Asks for one mode so the
// kernel does not probe the connector (an EDID read) as it does when asked for none.
static bool drmConnectorExternal(int fd, uint32_t connId, uint32_t* encoderId) {
    struct drm_mode_modeinfo mode;
    struct drm_mode_get_connector conn = {};
    conn.connector_id = connId;
    conn.count_modes = 1;
    conn.modes_ptr = (uint64_t)(uintptr_t)&mode;
    if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) != 0) return false;
    if (encoderId) *encoderId = conn.encoder_id;
    return conn.connector_type == DRM_MODE_CONNECTOR_DisplayPort ||
           conn.connector_type == DRM_MODE_CONNECTOR_HDMIA ||
           conn.connector_type == DRM_MODE_CONNECTOR_HDMIB;
}

// The card's connector and CRTC ids.
static bool drmResources(int fd, std::vector<uint32_t>* conns, std::vector<uint32_t>* crtcs) {
    struct drm_mode_card_res res = {};
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) != 0) return false;
    conns->resize(res.count_connectors);
    crtcs->resize(res.count_crtcs);
    struct drm_mode_card_res res2 = {};
    res2.count_connectors = res.count_connectors;
    res2.connector_id_ptr = (uint64_t)(uintptr_t)conns->data();
    res2.count_crtcs = res.count_crtcs;
    res2.crtc_id_ptr = (uint64_t)(uintptr_t)crtcs->data();
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res2) != 0) return false;
    conns->resize(std::min(res.count_connectors, res2.count_connectors));
    crtcs->resize(std::min(res.count_crtcs, res2.count_crtcs));
    return true;
}

// The connector driving this CRTC, 0 if none; *external says whether it is DisplayPort or HDMI.
static uint32_t drmCrtcConnector(int fd, uint32_t crtcId, bool* external) {
    std::vector<uint32_t> conns, crtcs;
    if (!drmResources(fd, &conns, &crtcs)) return 0;
    for (uint32_t connId : conns) {
        uint32_t encoderId = 0;
        const bool ext = drmConnectorExternal(fd, connId, &encoderId);
        if (encoderId == 0) continue;
        struct drm_mode_get_encoder enc = {};
        enc.encoder_id = encoderId;
        if (ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &enc) == 0 && enc.crtc_id == crtcId) {
            *external = ext;
            return connId;
        }
    }
    return 0;
}

// Built-in panel connectors that could light this unlit CRTC, best first: not DisplayPort or HDMI,
// with an encoder that lists the CRTC, and not driven by another CRTC. A panel the callers pair (by
// index) with another CRTC it can drive is left for that CRTC unless this one has no other. The
// caller's connector leads, and may also be taken from a CRTC Nano has not added (lit by the
// bootloader), as when it was used alone, so panels keep their order, but only while a free panel
// can still light that CRTC. Ahead of all that, a choice that leaves the callers' other unlit CRTC
// a panel comes first. Others already known to be disconnected are skipped; whether a candidate is
// connected is left to the probe that reads its modes.
static std::vector<uint32_t> drmPanelConnectorsFor(int fd, uint32_t crtcId, uint32_t preferred) {
    std::vector<uint32_t> out;
    std::vector<uint32_t> conns, crtcs;
    if (!drmResources(fd, &conns, &crtcs)) return out;
    auto bitOf = [&](uint32_t id) -> uint32_t {
        const size_t i = std::find(crtcs.begin(), crtcs.end(), id) - crtcs.begin();
        return i < crtcs.size() && i < 32 ? 1u << i : 0;
    };
    const uint32_t crtcBit = bitOf(crtcId);
    if (!crtcBit) return out;

    struct Panel { uint32_t id, mask, drivenBy, connection; };
    std::vector<Panel> panels;
    for (uint32_t connId : conns) {
        uint32_t current = 0;
        if (drmConnectorExternal(fd, connId, &current)) continue;
        Panel p = {connId, 0, 0, 0};
        if (current != 0) {
            struct drm_mode_get_encoder enc = {};
            enc.encoder_id = current;
            if (ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &enc) == 0 && enc.crtc_id != crtcId)
                p.drivenBy = enc.crtc_id;
        }
        struct drm_mode_modeinfo mode;
        struct drm_mode_get_connector conn = {};
        conn.connector_id = connId;
        conn.count_modes = 1;   // no probe, as in drmConnectorExternal
        conn.modes_ptr = (uint64_t)(uintptr_t)&mode;
        if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) != 0 || conn.count_encoders == 0) continue;
        p.connection = conn.connection;
        std::vector<uint32_t> encoders(conn.count_encoders);
        struct drm_mode_get_connector conn2 = {};
        conn2.connector_id = connId;
        conn2.count_modes = 1;
        conn2.modes_ptr = (uint64_t)(uintptr_t)&mode;
        conn2.count_encoders = conn.count_encoders;
        conn2.encoders_ptr = (uint64_t)(uintptr_t)encoders.data();
        if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn2) != 0) continue;
        encoders.resize(std::min(conn.count_encoders, conn2.count_encoders));
        for (uint32_t encoderId : encoders) {
            struct drm_mode_get_encoder enc = {};
            enc.encoder_id = encoderId;
            if (ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &enc) == 0) p.mask |= enc.possible_crtcs;
        }
        panels.push_back(p);
    }
    auto panelOf = [&](uint32_t id) {
        return std::find_if(panels.begin(), panels.end(), [&](const Panel& p) { return p.id == id; });
    };
    // The callers pair connectors[c] with crtcs[c] for the first two CRTCs; a CRTC Nano has added
    // or that a panel already drives is not waiting for its pair.
    auto taken = [&](uint32_t crtc) {
        return std::any_of(sDrmDisplays.begin(), sDrmDisplays.end(),
                           [&](const DrmDisplay& d) { return d.crtcId == crtc; }) ||
               std::any_of(panels.begin(), panels.end(),
                           [&](const Panel& p) { return p.drivenBy == crtc; });
    };
    auto reserved = [&](uint32_t id) {
        for (size_t c = 0; c < 2 && c < crtcs.size() && c < conns.size(); c++) {
            if (crtcs[c] == crtcId || conns[c] != id || taken(crtcs[c])) continue;
            const auto p = panelOf(id);
            if (p != panels.end() && (p->mask & (1u << c))) return true;
        }
        return false;
    };

    const auto pref = panelOf(preferred);
    if (pref != panels.end() && (pref->mask & crtcBit)) {
        if (!pref->drivenBy) {
            out.push_back(pref->id);
        } else {
            // Lit on a CRTC Nano has not added: taken only if another free panel fits that CRTC.
            const bool ours = std::any_of(sDrmDisplays.begin(), sDrmDisplays.end(),
                                          [&](const DrmDisplay& d) { return d.crtcId == pref->drivenBy; });
            const uint32_t theirBit = bitOf(pref->drivenBy);
            const bool replaceable = std::any_of(panels.begin(), panels.end(), [&](const Panel& q) {
                return q.id != pref->id && !q.drivenBy && (q.mask & theirBit) &&
                       q.connection != 2 /* disconnected */;
            });
            if (!ours && replaceable) out.push_back(pref->id);
        }
    }
    std::vector<uint32_t> others;   // paired with another CRTC: only when this CRTC has nothing else
    for (const Panel& p : panels) {
        if (p.id == preferred || p.drivenBy || !(p.mask & crtcBit) ||
            p.connection == 2 /* disconnected */)
            continue;
        (reserved(p.id) ? others : out).push_back(p.id);
    }
    if (out.empty()) out = others;

    // The other of the callers' two CRTCs, still waiting for a panel: a choice that leaves it one
    // goes first, so both light when some assignment lights both.
    for (size_t j = 0; j < 2 && j < crtcs.size(); j++) {
        if (crtcs[j] == crtcId || taken(crtcs[j])) continue;
        const uint32_t pairOfJ = j < conns.size() ? conns[j] : 0;
        auto leavesJ = [&](uint32_t chosen) {
            return std::any_of(panels.begin(), panels.end(), [&](const Panel& q) {
                return q.id != chosen && !q.drivenBy && (q.mask & (1u << j)) &&
                       (q.connection != 2 || q.id == pairOfJ);
            });
        };
        std::stable_partition(out.begin(), out.end(), leavesJ);
    }
    return out;
}

// A connected connector's preferred mode, probing it.
static bool drmConnectorMode(int fd, uint32_t connId, struct drm_mode_modeinfo* mode) {
    struct drm_mode_get_connector conn = {};
    conn.connector_id = connId;
    if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) != 0 || conn.count_modes == 0 ||
        conn.connection != 1 /* connected */)
        return false;
    std::vector<struct drm_mode_modeinfo> modes(conn.count_modes);
    struct drm_mode_get_connector conn2 = {};
    conn2.connector_id = connId;
    conn2.count_modes = conn.count_modes;
    conn2.modes_ptr = (uint64_t)(uintptr_t)modes.data();
    if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn2) != 0 || conn2.count_modes == 0) return false;
    *mode = modes[0];   // first mode is preferred
    return true;
}

// The platform output's mode (NanoMenuDrm.h; DISP-OUT), probing the connector (an EDID read): the
// platform's pick from its list (sDrmOutputModePick), else the mode it marks preferred, else its
// first. False when it is not connected or lists no mode.
static bool drmOutputMode(int fd, uint32_t connId, struct drm_mode_modeinfo* mode) {
    struct drm_mode_get_connector conn = {};
    conn.connector_id = connId;
    if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) != 0 || conn.count_modes == 0 ||
        conn.connection != 1 /* connected */)
        return false;
    std::vector<struct drm_mode_modeinfo> modes(conn.count_modes);
    struct drm_mode_get_connector conn2 = {};
    conn2.connector_id = connId;
    conn2.count_modes = conn.count_modes;
    conn2.modes_ptr = (uint64_t)(uintptr_t)modes.data();
    // More modes than room (the list grew between the calls): the kernel copied none.
    if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn2) != 0 || conn2.count_modes == 0 ||
        conn2.count_modes > conn.count_modes)
        return false;
    const int n = (int)conn2.count_modes;
    int pick = sDrmOutputModePick ? sDrmOutputModePick(modes.data(), n) : -1;
    if (pick < 0 || pick >= n) {
        pick = 0;
        for (int i = 0; i < n; i++) {
            if (modes[i].type & DRM_MODE_TYPE_PREFERRED) {
                pick = i;
                break;
            }
        }
    }
    *mode = modes[pick];
    return true;
}

// The platform's mode for a panel (NanoMenuDrm.h, sDrmPanelModePick; DISPLAY-2, S-25b; never
// on the firmware): the connector's modes (a probe, made only when the platform has a pick)
// go to the platform's pick with the mode about to be lit, and its choice replaces that mode. The
// mode stays as it is when the connector cannot be read or the pick finds nothing.
static void drmPlatformPanelMode(int fd, uint32_t connId, struct drm_mode_modeinfo* mode, const char* stage) {
    if (!sDrmPanelModePick || connId == 0) return;
    struct drm_mode_get_connector conn = {};
    conn.connector_id = connId;
    if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) != 0 || conn.count_modes == 0) return;
    std::vector<struct drm_mode_modeinfo> modes(conn.count_modes);
    struct drm_mode_get_connector conn2 = {};
    conn2.connector_id = connId;
    conn2.count_modes = conn.count_modes;
    conn2.modes_ptr = (uint64_t)(uintptr_t)modes.data();
    if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn2) != 0 || conn2.count_modes == 0 ||
        conn2.count_modes > conn.count_modes)
        return;
    const int n = (int)conn2.count_modes;
    const int pick = sDrmPanelModePick(modes.data(), n, mode);
    if (pick < 0 || pick >= n) return;
    if (memcmp(&modes[pick], mode, sizeof(*mode)) == 0) return;
    ALOGW("NanoMenu DRM %s: connector %u set to %ux%u@%u (was %ux%u@%u)", stage, connId,
          modes[pick].hdisplay, modes[pick].vdisplay, modes[pick].vrefresh, mode->hdisplay, mode->vdisplay,
          mode->vrefresh);
    *mode = modes[pick];
}

static void drmFreeDumbBuffer(int fd, DrmBuffer& b) {
    ioctl(fd, DRM_IOCTL_MODE_RMFB, &b.fbId);
    munmap(b.mapped, b.size);
    struct drm_gem_close gc = {};
    gc.handle = b.handle;
    ioctl(fd, DRM_IOCTL_GEM_CLOSE, &gc);
}

// Try to bring up a single DRM CRTC with the given connector. Returns true
// if the CRTC was added to sDrmDisplays. Non-blocking: if the mode is not
// valid (display not ready), returns false immediately -- caller can retry
// later via drmRescanDisplays().
bool drmTryAddDisplay(int fd, uint32_t crtcId, uint32_t connId, const char* stage) {
    struct drm_mode_crtc crtc = {};
    crtc.crtc_id = crtcId;
    ioctl(fd, DRM_IOCTL_MODE_GETCRTC, &crtc);

    // External monitors (DisplayPort / HDMI) are Android's, not panels: a lit CRTC one of them
    // drives is left alone, and an unlit one is lit from a panel connector that can drive it, never
    // a monitor's. Either uses the connector that really goes with it, not just the caller's pairing.
    // The one exception is the output a platform names (sDrmOutputConnector, DISP-OUT; never on the
    // firmware), and only on its own call (stage "output", drmSplashOnOutput): it is modeset afresh at
    // its own mode, whatever the CRTC showed. The panel fallback and the rescans pair CRTCs with
    // connectors by index, so a pairing that happens to name the output takes the paths above.
    if (sDrmPlatformOutput && sDrmOutputConnector != 0 && connId == sDrmOutputConnector &&
        strcmp(stage, "output") == 0) {
        if (!drmOutputMode(fd, connId, &crtc.mode)) {
            ALOGW("NanoMenu DRM %s: output connector %u is not connected or has no mode", stage, connId);
            return false;
        }
        crtc.mode_valid = 1;
        ALOGW("NanoMenu DRM %s: output connector %u on CRTC %u at %ux%u@%u", stage, connId, crtcId,
              crtc.mode.hdisplay, crtc.mode.vdisplay, crtc.mode.vrefresh);
    } else if (crtc.mode_valid) {
        bool external = false;
        const uint32_t driving = drmCrtcConnector(fd, crtcId, &external);
        if (external) return false;
        if (driving) connId = driving;
    } else {
        // No active mode (e.g. early boot before cont_splash is read by the driver): the first
        // candidate panel that probes connected lends its preferred mode.
        const std::vector<uint32_t> candidates = drmPanelConnectorsFor(fd, crtcId, connId);
        for (uint32_t candidate : candidates) {
            if (!drmConnectorMode(fd, candidate, &crtc.mode)) continue;
            connId = candidate;
            crtc.mode_valid = 1;
            ALOGW("NanoMenu DRM %s: CRTC %u had no mode, using connector %u "
                  "preferred mode %ux%u", stage, crtcId, connId,
                  crtc.mode.hdisplay, crtc.mode.vdisplay);
            break;
        }
    }

    if (!crtc.mode_valid) return false;

    // The platform's mode for a panel (sDrmPanelModePick; S-25b), not what a game left on the CRTC.
    // Not on the output's own call: its pick (sDrmOutputModePick) has the lock already. The mode
    // before the pick is kept: a picked mode the driver refuses falls back to it below (same size, so
    // the same buffers).
    const struct drm_mode_modeinfo unlocked = crtc.mode;
    if (sDrmPlatformOutput && sDrmPanelModePick && strcmp(stage, "output") != 0)
        drmPlatformPanelMode(fd, connId, &crtc.mode, stage);

    uint32_t w = crtc.mode.hdisplay, h = crtc.mode.vdisplay;
    DrmBuffer buf0, buf1;
    if (!drmCreateDumbBuffer(fd, w, h, &buf0)) return false;
    if (!drmCreateDumbBuffer(fd, w, h, &buf1)) {
        drmFreeDumbBuffer(fd, buf0);
        return false;
    }

    if (sDrmPlatformSplashPaint) sDrmPlatformSplashPaint(fd, crtcId, connId, buf0, w, h);

    crtc.fb_id = buf0.fbId;
    crtc.set_connectors_ptr = (uint64_t)(uintptr_t)&connId;
    crtc.count_connectors = 1;
    int ret = 0;
    int setcrtc_errno = 0;
    // Twice at most: the second time only when the platform's pick changed the mode and the driver
    // refused it; the panel is then lit at the mode it had (CU-DISPLAY-2-9).
    for (int attempt = 0; attempt < 2; ++attempt) {
        ret = ioctl(fd, DRM_IOCTL_MODE_SETCRTC, &crtc);
        setcrtc_errno = errno;

        // If SETCRTC fails with EINVAL (Qualcomm SDE cont_splash), use
        // atomic modeset (shared helper, also used by the wake recommit).
        if (ret != 0 && setcrtc_errno == EINVAL) {
            ret = drmAtomicModesetFallback(fd, crtcId, connId, crtc.mode,
                                           buf0.fbId, w, h);
            setcrtc_errno = errno;
            if (ret == 0) {
                ALOGW("NanoMenu DRM %s: atomic modeset OK (legacy SETCRTC was EINVAL)",
                      stage);
            }
        }
        if (ret == 0 || attempt != 0 || memcmp(&unlocked, &crtc.mode, sizeof(unlocked)) == 0) break;
        ALOGW("NanoMenu DRM %s: connector %u refused the picked %ux%u@%u (%s); back to %ux%u@%u", stage,
              connId, crtc.mode.hdisplay, crtc.mode.vdisplay, crtc.mode.vrefresh, strerror(setcrtc_errno),
              unlocked.hdisplay, unlocked.vdisplay, unlocked.vrefresh);
        crtc.mode = unlocked;
    }

    int64_t now = systemTime(SYSTEM_TIME_MONOTONIC) / 1000000LL;
    ALOGW("NanoMenu DRM %s: crtc %u (%ux%u) conn %u fb %u → %s at T+%lldms",
          stage, crtcId, w, h, connId, buf0.fbId,
          ret == 0 ? "OK" : strerror(setcrtc_errno), now);

    {
        char buf[PROPERTY_VALUE_MAX];
        snprintf(buf, sizeof(buf), "crtc%u_%ux%u_fb%u_%s_e%d_T%lld",
                 crtcId, w, h, buf0.fbId,
                 ret == 0 ? "OK" : "FAIL", setcrtc_errno, now);
        property_set("sys.gammaos.nano.drm_setcrtc", buf);
    }

    if (ret != 0) {
        drmFreeDumbBuffer(fd, buf0);
        drmFreeDumbBuffer(fd, buf1);
        return false;
    }

    DrmDisplay d = {};
    d.crtcId = crtcId; d.connId = connId;
    d.w = w; d.h = h;
    d.buffers[0] = buf0;
    d.buffers[1] = buf1;
    d.activeBuffer = 0;
    d.mode = crtc.mode;
    sDrmDisplays.push_back(d);
    return true;
}

// --- The platform's output (NanoMenuDrm.h; DISP-OUT). The firmware never reaches these. ----------

// Turns a CRTC off: the planes still showing on it first (an atomic driver refuses to disable a CRTC
// with a plane left on it), then the CRTC itself (no mode, no framebuffer, no connector). A refusal
// is logged and left: the output is lit already.
static void drmCrtcOff(int fd, uint32_t crtcId, const char* why) {
    struct drm_mode_crtc cur = {};
    cur.crtc_id = crtcId;
    if (ioctl(fd, DRM_IOCTL_MODE_GETCRTC, &cur) != 0 || !cur.mode_valid) return;   // off already
    struct drm_mode_get_plane_res pres = {};
    if (ioctl(fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &pres) == 0 && pres.count_planes > 0) {
        std::vector<uint32_t> planes(pres.count_planes);
        struct drm_mode_get_plane_res pres2 = {};
        pres2.count_planes = pres.count_planes;
        pres2.plane_id_ptr = (uint64_t)(uintptr_t)planes.data();
        if (ioctl(fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &pres2) == 0) {
            planes.resize(std::min(pres.count_planes, pres2.count_planes));
            for (uint32_t planeId : planes) {
                struct drm_mode_get_plane gp = {};
                gp.plane_id = planeId;
                if (ioctl(fd, DRM_IOCTL_MODE_GETPLANE, &gp) != 0 || gp.crtc_id != crtcId || gp.fb_id == 0)
                    continue;
                struct drm_mode_set_plane sp = {};
                sp.plane_id = planeId;   // fb_id 0: the plane is turned off (a primary may refuse; SETCRTC takes it)
                ioctl(fd, DRM_IOCTL_MODE_SETPLANE, &sp);
            }
        }
    }
    struct drm_mode_crtc off = {};
    off.crtc_id = crtcId;   // mode_valid 0, fb_id 0, count_connectors 0: the CRTC is turned off
    if (ioctl(fd, DRM_IOCTL_MODE_SETCRTC, &off) == 0) {
        ALOGW("NanoMenu DRM output: CRTC %u off (%s)", crtcId, why);
    } else {
        ALOGW("NanoMenu DRM output: could not turn CRTC %u off (%s): %s", crtcId, why, strerror(errno));
    }
}

// The CRTC for the output connector: the one driving it now, else one its encoders can drive, an
// unlit one first. 0 when none can. `crtcs` is the card's list, whose order possible_crtcs indexes.
static uint32_t drmOutputCrtc(int fd, uint32_t connId, const std::vector<uint32_t>& crtcs) {
    struct drm_mode_modeinfo mode;
    struct drm_mode_get_connector conn = {};
    conn.connector_id = connId;
    conn.count_modes = 1;   // no probe, as in drmConnectorExternal
    conn.modes_ptr = (uint64_t)(uintptr_t)&mode;
    if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) != 0 || conn.count_encoders == 0) return 0;
    if (conn.encoder_id != 0) {
        struct drm_mode_get_encoder enc = {};
        enc.encoder_id = conn.encoder_id;
        if (ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &enc) == 0 && enc.crtc_id != 0 &&
            std::find(crtcs.begin(), crtcs.end(), enc.crtc_id) != crtcs.end())
            return enc.crtc_id;
    }
    std::vector<uint32_t> encoders(conn.count_encoders);
    struct drm_mode_get_connector conn2 = {};
    conn2.connector_id = connId;
    conn2.count_modes = 1;
    conn2.modes_ptr = (uint64_t)(uintptr_t)&mode;
    conn2.count_encoders = conn.count_encoders;
    conn2.encoders_ptr = (uint64_t)(uintptr_t)encoders.data();
    if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn2) != 0) return 0;
    encoders.resize(std::min(conn.count_encoders, conn2.count_encoders));
    uint32_t mask = 0;
    for (uint32_t encoderId : encoders) {
        struct drm_mode_get_encoder enc = {};
        enc.encoder_id = encoderId;
        if (ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &enc) == 0) mask |= enc.possible_crtcs;
    }
    uint32_t lit = 0;
    for (size_t i = 0; i < crtcs.size() && i < 32; i++) {
        if (!(mask & (1u << i))) continue;
        struct drm_mode_crtc c = {};
        c.crtc_id = crtcs[i];
        if (ioctl(fd, DRM_IOCTL_MODE_GETCRTC, &c) == 0 && !c.mode_valid) return crtcs[i];
        if (lit == 0) lit = crtcs[i];
    }
    return lit;
}

// drmEarlySplash with the platform naming an output: lights it alone, then turns every other CRTC
// off (the panel's too: Docked has the panel off). False when it cannot (no CRTC for it, not
// connected, no mode, the modeset refused): nothing has been turned off then, and the caller lights
// the panels as usual, so Nano is never left without a picture.
static bool drmSplashOnOutput(int fd, const std::vector<uint32_t>& crtcs) {
    const uint32_t crtcId = drmOutputCrtc(fd, sDrmOutputConnector, crtcs);
    if (crtcId == 0) {
        ALOGW("NanoMenu DRM output: no CRTC can drive connector %u", sDrmOutputConnector);
        return false;
    }
    if (!drmTryAddDisplay(fd, crtcId, sDrmOutputConnector, "output")) return false;
    for (uint32_t c : crtcs) {
        if (c != crtcId) drmCrtcOff(fd, c, "Nano shows on the output alone");
    }
    return true;
}

// The platform names the panels: a CRTC an external connector still drives (Nano's docked picture
// from before, the monitor since unplugged or the mode changed) is turned off before they light.
static void drmExternalCrtcsOff(int fd, const std::vector<uint32_t>& crtcs) {
    for (uint32_t c : crtcs) {
        struct drm_mode_crtc cur = {};
        cur.crtc_id = c;
        if (ioctl(fd, DRM_IOCTL_MODE_GETCRTC, &cur) != 0 || !cur.mode_valid) continue;
        bool external = false;
        drmCrtcConnector(fd, c, &external);
        if (external) drmCrtcOff(fd, c, "the panels are Nano's output");
    }
}

bool drmOnPlatformOutput() {
    if (!sDrmPlatformOutput || sDrmOutputConnector == 0 || !sDrmActive || sDrmDisplays.empty()) return false;
    int idx = sDrmPrimaryIdx;
    if (idx < 0 || idx >= (int)sDrmDisplays.size()) idx = 0;
    return sDrmDisplays[idx].connId == sDrmOutputConnector;
}

// Re-probe DRM CRTCs that weren't ready at drmEarlySplash() time. Called
// periodically from the main loop so a slow-to-come-up display can be
// brought in without blocking the fast path. Bounded by sDrmRescanDeadlineNs
// so we stop burning ioctls after the boot window.
void drmRescanDisplays() {
    if (sDrmFd < 0) return;
    if (sDrmRescanDeadlineNs == 0) return;
    const int64_t nowNs = systemTime(SYSTEM_TIME_MONOTONIC);
    if (nowNs > sDrmRescanDeadlineNs) {
        sDrmRescanDeadlineNs = 0; // disable further scans
        return;
    }
    // Ten times a second, not every frame: a panel that lists a mode but refuses it costs two
    // buffers and two modeset attempts a try.
    static int64_t sNextTryNs = 0;
    if (nowNs < sNextTryNs) return;
    sNextTryNs = nowNs + 100000000LL;

    struct drm_mode_card_res res = {};
    if (ioctl(sDrmFd, DRM_IOCTL_MODE_GETRESOURCES, &res) != 0 || res.count_crtcs == 0) {
        return;
    }
    uint32_t numCrtcs = res.count_crtcs, numConns = res.count_connectors;
    std::vector<uint32_t> crtcs(numCrtcs), connectors(numConns);
    struct drm_mode_card_res res2 = {};
    res2.count_crtcs = numCrtcs;
    res2.count_connectors = numConns;
    res2.crtc_id_ptr = (uint64_t)(uintptr_t)crtcs.data();
    res2.connector_id_ptr = (uint64_t)(uintptr_t)connectors.data();
    if (ioctl(sDrmFd, DRM_IOCTL_MODE_GETRESOURCES, &res2) != 0) return;

    for (uint32_t c = 0; c < numCrtcs && c < 2; c++) {
        // Skip CRTCs already in our display list.
        bool already = false;
        for (const auto& d : sDrmDisplays) {
            if (d.crtcId == crtcs[c]) { already = true; break; }
        }
        if (already) continue;

        uint32_t connId = (c < numConns) ? connectors[c] : 0;
        if (drmTryAddDisplay(sDrmFd, crtcs[c], connId, "rescan")) {
            ALOGW("NanoMenu DRM rescan: brought up late CRTC %u (now %zu displays)",
                  crtcs[c], sDrmDisplays.size());
            if (sDrmDisplaysChangedHook) sDrmDisplaysChangedHook();
            // A new display came up. We don't re-allocate the secondary AHB
            // here because the GL context for AHB allocation lives on the
            // render thread and drmRescanDisplays is called from the main
            // loop, which IS the render thread -- but drmSetupZeroCopy uses
            // the EGL display. The simplest behavior: leave AHB setup alone.
            // The new display will mirror the primary (sAhbTarget) via the
            // fallback path in drmFlipAll. Good enough for the edge case.
        }
    }
}

// Tear down everything drmEarlySplash() set up: RMFB the dumb buffer fb_ids,
// GEM_CLOSE the handles, munmap the mappings, DROP_MASTER, close the DRM fd,
// clear sDrmActive / sDrmDisplays / sDrmZeroCopy, and publish
// sys.gammaos.nano.drm_active=0. Called by readyToRun() to abandon the
// DRM-direct boot path when the headless EGL setup fails (observed on EX8
// Mali-G57 + MTK MT6789 where libEGL Mali only returns a usable EGL config
// after SurfaceFlinger has registered its binder service) so the SF
// window-surface fallback path can take over without leaking master.
void drmReleaseEarly() {
    if (sDrmFd >= 0) {
        for (const auto& d : sDrmDisplays) {
            for (int b = 0; b < 2; b++) {
                if (d.buffers[b].fbId) {
                    uint32_t fbId = d.buffers[b].fbId;
                    ioctl(sDrmFd, DRM_IOCTL_MODE_RMFB, &fbId);
                }
                if (d.buffers[b].mapped && d.buffers[b].size) {
                    munmap(d.buffers[b].mapped, d.buffers[b].size);
                }
                if (d.buffers[b].handle) {
                    struct drm_gem_close gc = {};
                    gc.handle = d.buffers[b].handle;
                    ioctl(sDrmFd, DRM_IOCTL_GEM_CLOSE, &gc);
                }
            }
        }
        ioctl(sDrmFd, DRM_IOCTL_DROP_MASTER, 0);
        close(sDrmFd);
        sDrmFd = -1;
    }
    sDrmDisplays.clear();
    sDrmActive = false;
    sDrmZeroCopy = false;
    sDrmRescanDeadlineNs = 0;
    property_set("sys.gammaos.nano.drm_active", "0");
    ALOGW("NanoMenu DRM: released master and torn down dumb buffers, "
          "falling back to SurfaceFlinger window-surface path");
}

static int drmCrtcIndex(int fd, uint32_t crtcId);   // below (drmSetupZeroCopy's)

// GammaOS: Read user-requested flip props. Some panels scan out mirrored
// relative to the logical image and need a software correction that
// SurfaceFlinger's install-orientation string can't express. These props
// are applied on top of sDrmRotationDeg in initShaders() (the home) and in
// nanoSetCanvasTurn() (the overlay's canvas over a game, which starts no
// splash: Linux's Display calls this at its startScanout), and their state
// is surfaced to fragment-space procedural shaders so wallpaper FX stay
// consistent with the corrected vertex orientation.
//   persist.gammaos.nano.drm_flip_h : 1 → mirror horizontally (left <-> right)
//   persist.gammaos.nano.drm_flip_v : 1 → mirror vertically   (top  <-> bottom)
void drmReadFlipProps() {
    char flipProp[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.nano.drm_flip_h", flipProp, "0");
    sDrmFlipH = android::canvasturn::panelFlipOn(flipProp);
    flipProp[0] = 0;
    property_get("persist.gammaos.nano.drm_flip_v", flipProp, "0");
    sDrmFlipV = android::canvasturn::panelFlipOn(flipProp);
    if (sDrmFlipH || sDrmFlipV) {
        ALOGI("NanoMenu DRM: user flip correction flip_h=%d flip_v=%d",
              sDrmFlipH ? 1 : 0, sDrmFlipV ? 1 : 0);
    }
}

void drmEarlySplash(int existingFd) {
    int64_t t0 = systemTime(SYSTEM_TIME_MONOTONIC) / 1000000LL;
    int fd;
    if (existingFd >= 0) {
        fd = existingFd;
    } else {
        fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
        if (fd < 0) return;
        ioctl(fd, DRM_IOCTL_SET_MASTER, 0); // try, OK if fails
    }

    // Get DRM resources
    struct drm_mode_card_res res = {};
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) != 0 || res.count_crtcs == 0) {
        close(fd); return;
    }
    uint32_t numCrtcs = res.count_crtcs, numConns = res.count_connectors;
    std::vector<uint32_t> crtcs(numCrtcs), connectors(numConns);
    struct drm_mode_card_res res2 = {};
    res2.count_crtcs = numCrtcs;
    res2.count_connectors = numConns;
    res2.crtc_id_ptr = (uint64_t)(uintptr_t)crtcs.data();
    res2.connector_id_ptr = (uint64_t)(uintptr_t)connectors.data();
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res2) != 0) { close(fd); return; }

    sDrmFd = fd;

    // Enumerate CRTCs independently -- a slow display does NOT hold back a
    // fast one. Any CRTC that isn't ready here is retried by drmRescanDisplays().
    int attempted = 0, addedCount = 0;
    // A platform that names Nano's output (DISP-OUT; never the firmware): that output alone when
    // it lights, else the panels below, with a CRTC still on a monitor turned off first.
    bool outputLit = false;
    if (sDrmPlatformOutput) {
        if (sDrmOutputConnector != 0) {
            attempted++;
            outputLit = drmSplashOnOutput(fd, crtcs);
            if (outputLit) addedCount++;
        }
        if (!outputLit) drmExternalCrtcsOff(fd, crtcs);
    }
    for (uint32_t c = 0; !outputLit && c < numCrtcs && c < 2; c++) {
        attempted++;
        uint32_t connId = (c < numConns) ? connectors[c] : 0;
        if (drmTryAddDisplay(fd, crtcs[c], connId, "splash")) addedCount++;
    }
    // Nothing on the first two: a card with more (RK3588) may have its panel on a later one. Only
    // where a platform names the output; the firmware goes on through SurfaceFlinger instead.
    for (uint32_t c = 2; sDrmPlatformOutput && addedCount == 0 && c < numCrtcs; c++) {
        attempted++;
        if (drmTryAddDisplay(fd, crtcs[c], c < numConns ? connectors[c] : 0, "splash")) addedCount++;
    }
    sDrmActive = !sDrmDisplays.empty();
    if (!sDrmActive && sDrmFd >= 0) {
        // No displays added - release DRM master so HWC can use it.
        ioctl(sDrmFd, DRM_IOCTL_DROP_MASTER, 0);
        close(sDrmFd);
        sDrmFd = -1;
        ALOGW("NanoMenu DRM splash: no displays, released DRM master");
    }
    property_set("sys.gammaos.nano.drm_active", sDrmActive ? "1" : "0");
    if (sDrmActive) {
        ALOGW("NanoMenu DRM splash: %d/%d CRTCs active for direct rendering",
              addedCount, attempted);
    }

    // Enable late-display re-probe for the first 5 seconds of the process.
    // This is a bounded window: if a panel hasn't come up by then, it is
    // either broken or never going to, so we stop spending ioctls on it.
    sDrmRescanDeadlineNs = systemTime(SYSTEM_TIME_MONOTONIC) + 5000000000LL;
    // Shown on the platform's output alone: no panel is brought in late beside it.
    if (outputLit) sDrmRescanDeadlineNs = 0;

    // GammaOS: Read persist.gammaos.nano.primary_display to choose which
    // enumerated CRTC receives the XMB/menu AHB. All other displays receive
    // wallpaper-only output via sAhbTargetSecondary. The property value is a
    // CRTC enumeration index (0 = first, 1 = second, ...). Invalid values
    // fall back to 0. This mirrors the same property used post-boot to pick
    // the physical display port for the EGL/SurfaceFlinger path.
    {
        char primaryProp[PROPERTY_VALUE_MAX] = {};
        property_get("persist.gammaos.nano.primary_display", primaryProp, "0");
        int wantIdx = atoi(primaryProp);
        // The platform names the main panel by its video port (DUAL-PANEL): the display on that CRTC,
        // also when the panels are lit in place of an output that could not be.
        if (sDrmPanelMainPortHook && !outputLit) {
            const int port = sDrmPanelMainPortHook();
            wantIdx = 0;
            for (size_t i = 0; port >= 0 && i < sDrmDisplays.size(); i++)
                if (drmCrtcIndex(fd, sDrmDisplays[i].crtcId) == port) wantIdx = (int)i;
            snprintf(primaryProp, sizeof(primaryProp), "port %d", port);
        }
        if (wantIdx < 0 || wantIdx >= (int)sDrmDisplays.size()) {
            wantIdx = 0;
        }
        sDrmPrimaryIdx = wantIdx;
        if (sDrmDisplays.size() > 1) {
            ALOGW("NanoMenu DRM: primary_display prop='%s' → CRTC index %d (of %zu)",
                  primaryProp, sDrmPrimaryIdx, sDrmDisplays.size());
        }
    }

    // GammaOS: Read the install orientation so DRM direct rendering can rotate
    // content to match the physical panel orientation. Without this, DRM direct
    // rendering outputs unrotated content and the menu appears sideways on devices
    // with a rotated install orientation (e.g. portrait panel used landscape).
    {
        char orient[PROPERTY_VALUE_MAX] = {};
        property_get("ro.surface_flinger.primary_display_orientation", orient, "");
        if (!strcmp(orient, "ORIENTATION_90")) sDrmRotationDeg = 90;
        else if (!strcmp(orient, "ORIENTATION_180")) sDrmRotationDeg = 180;
        else if (!strcmp(orient, "ORIENTATION_270")) sDrmRotationDeg = 270;
        else sDrmRotationDeg = 0;
        if (sDrmRotationDeg != 0) {
            ALOGI("NanoMenu DRM: installOrientation=%s → rotate %d°",
                  orient, sDrmRotationDeg);
        }
    }

    // The panel's flip correction (drmReadFlipProps above; the overlay reads it at its startScanout).
    drmReadFlipProps();

    // The platform's output is a monitor (DISP-OUT): the install orientation and the flips correct
    // the built-in panel, never a monitor, which is shown as it is.
    if (outputLit) {
        sDrmRotationDeg = 0;
        sDrmHomeTurnDeg = 0;
        sDrmFlipH = sDrmFlipV = false;
    }
}

// ---------------------------------------------------------------------------
// AHB zero-copy setup
// ---------------------------------------------------------------------------

// Takes a target's DRM framebuffer and imported GEM handle away; it is then shown by copying.
static void drmDropScanoutFb(AhbRenderTarget& t) {
    if (t.drmFbId != 0 && sDrmFd >= 0) ioctl(sDrmFd, DRM_IOCTL_MODE_RMFB, &t.drmFbId);
    t.drmFbId = 0;
    if (t.drmGemHandle != 0 && sDrmFd >= 0) {
        struct drm_gem_close gc = {};
        gc.handle = t.drmGemHandle;
        ioctl(sDrmFd, DRM_IOCTL_GEM_CLOSE, &gc);
    }
    t.drmGemHandle = 0;
}

// Frees everything one render target holds and clears it.
static void drmReleaseTarget(EGLDisplay eglDpy, AhbRenderTarget& t) {
    if (t.scanFbo) t.glFbo = t.scanFbo;   // glFbo was the shared scratch, freed by its owner
    if (t.glFbo) glDeleteFramebuffers(1, &t.glFbo);
    if (t.glTexture) glDeleteTextures(1, &t.glTexture);
    if (t.eglImage != EGL_NO_IMAGE_KHR && eglDpy != EGL_NO_DISPLAY && sEglDestroyImageKHR)
        sEglDestroyImageKHR(eglDpy, t.eglImage);
    drmDropScanoutFb(t);
    if (t.ahb) AHardwareBuffer_release(t.ahb);
    t = {};
}

// Set up fast GPU->DRM rendering via AHardwareBuffer.
// GPU renders into an AHB-backed FBO, then we lock the AHB for CPU read
// (fast, no driver format conversion) and memcpy to DRM dumb buffer.
// This avoids glReadPixels (~170ms on Mali G52) entirely.
//
// Allocates two targets: PRIMARY (wallpaper + menu) and SECONDARY (wallpaper
// only). The secondary is only created if sDrmDisplays has more than one
// entry. Secondary allocation is best-effort: if it fails, the secondary
// display simply mirrors the primary (same behavior as before this patch).
static int drmCrtcIndex(int fd, uint32_t crtcId);

void drmSetupZeroCopy(EGLDisplay eglDpy) {
    if (!sDrmActive) return;

    // Resolve extension functions
    sEglCreateImageKHR = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
    sEglDestroyImageKHR = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
    sGlEGLImageTargetTexture2DOES = (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)
            eglGetProcAddress("glEGLImageTargetTexture2DOES");
    sEglGetNativeClientBufferANDROID = (PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC)
            eglGetProcAddress("eglGetNativeClientBufferANDROID");
    // EGL_ANDROID_native_fence_sync: used by the triple-buffer ring to
    // pass a per-slot dma-fence fd to AHardwareBuffer_lock so the wait
    // is scoped to ONE slot's GPU work, not the whole kbase queue.
    sEglCreateSyncKHR = (PFNEGLCREATESYNCKHRPROC_LOCAL)
            eglGetProcAddress("eglCreateSyncKHR");
    sEglDestroySyncKHR = (PFNEGLDESTROYSYNCKHRPROC_LOCAL)
            eglGetProcAddress("eglDestroySyncKHR");
    sEglClientWaitSyncKHR = (PFNEGLCLIENTWAITSYNCKHRPROC_LOCAL)
            eglGetProcAddress("eglClientWaitSyncKHR");
    sEglDupNativeFenceFDANDROID = (PFNEGLDUPNATIVEFENCEFDANDROIDPROC_LOCAL)
            eglGetProcAddress("eglDupNativeFenceFDANDROID");
    sRingEglDpy = eglDpy;

    if (!sEglCreateImageKHR || !sGlEGLImageTargetTexture2DOES || !sEglGetNativeClientBufferANDROID) {
        ALOGW("NanoMenu DRM zero-copy: EGL/GL ext functions not available");
        return;
    }
    const bool haveFenceSync = sEglCreateSyncKHR && sEglDestroySyncKHR &&
                               sEglDupNativeFenceFDANDROID;
    ALOGW("NanoMenu DRM zero-copy: EGL native fence sync %s",
          haveFenceSync ? "ENABLED" : "NOT AVAILABLE (ring will fall back to glFinish)");

    const char* exts = eglQueryString(eglDpy, EGL_EXTENSIONS);
    if (!exts || !strstr(exts, "EGL_ANDROID_image_native_buffer") ||
        !strstr(exts, "EGL_ANDROID_get_native_client_buffer")) {
        ALOGW("NanoMenu DRM zero-copy: AHB EGL extensions not supported");
        return;
    }

    {
        // RG DS: the panel on VOP2 video port 1 (DSI-2, the physical top
        // screen) is driven with its gate scan starting at the hinge, which
        // turns its image 180 degrees; the home compensates for that
        // CRTC. Keyed on the port index so it does not depend on CRTC ids.
        // Physical mount of the panel on VOP video port 1 (the second DSI, the
        // physical top screen on the RG DS and RG DS Plus). Its controller scans
        // like the bottom panel so both latch in step; SurfaceFlinger turns it by
        // persist.gsf.rot.1 as that display's physical orientation, and the
        // DRM-direct producers apply the same prop here. Only 180 is supported on
        // this path (a quarter turn would need the panel dimensions swapped).
        // The firmware's turned panel is port 1's. A platform that names the mount turn itself
        // (sDrmPanelMountTurnHook; Linux: device.json's panels.mount_rotation, ports 0 to 3) may
        // name another port: this path half-turns one panel, the lowest port it names.
        // The choice is canvasturn::mountTurnedPort (NanoCanvasTurn.h), tested on the host.
        int named = 0;
        const int turnedPort = android::canvasturn::mountTurnedPort(sDrmPanelMountTurnHook, &named);
        if (named > 1)
            ALOGW("NanoMenu DRM: %d ports name a mount rotation, only port %d's is drawn", named, turnedPort);
        sDrmSecondaryRotDeg = drmPanelMountRotationDeg(turnedPort);
        if (sDrmSecondaryRotDeg != 0 && sDrmSecondaryRotDeg != 180)
            ALOGW("NanoMenu DRM: port %d mount rotation %d not supported on the DRM path, ignoring", turnedPort, sDrmSecondaryRotDeg);
        sDrmVp1DisplayIdx = -1;
        for (size_t i = 0; i < sDrmDisplays.size(); i++)
            if (drmCrtcIndex(sDrmFd, sDrmDisplays[i].crtcId) == turnedPort) sDrmVp1DisplayIdx = (int)i;
        // The ring whose panel is the turned one renders into a scratch FBO and is
        // resolved 180 degrees into its scanout AHB (drmResolveTurnedTargets), so
        // no matrix, flip or glyph path changes. Attached after the rings exist.
        {
            const bool primIsVp1 = (sDrmVp1DisplayIdx == sDrmPrimaryIdx);
            const bool rot = (sDrmSecondaryRotDeg == 180 && sDrmVp1DisplayIdx >= 0 && sDrmDisplays.size() > 1);
            sDrmPrimaryTurned   = rot && primIsVp1;
            sDrmSecondaryTurned = rot && !primIsVp1;
            if (sDrmSecondaryRotDeg)
                ALOGW("NanoMenu DRM: port %d mount rotation=%d vp1 display idx %d primary idx %d, turned primary=%d secondary=%d",
                      turnedPort, sDrmSecondaryRotDeg, sDrmVp1DisplayIdx, sDrmPrimaryIdx,
                      sDrmPrimaryTurned ? 1 : 0, sDrmSecondaryTurned ? 1 : 0);
        }
    }

    // AHB is always at PANEL NATIVE dimensions of the selected primary display.
    // When the install orientation is non-zero, GL rotation (via uRotation mat2
    // in vertex shaders) maps logical coords to the panel-native AHB -- so the
    // blit is always a fast straight copy with no per-pixel rotation.
    const uint32_t primaryW = sDrmDisplays[sDrmPrimaryIdx].w;
    const uint32_t primaryH = sDrmDisplays[sDrmPrimaryIdx].h;

    // The first setup of a platform that asked for it makes slot 0 alone (NanoDrmRing.h).
    const int depth = sDrmPlatformLateRing ? 1 : AHB_RING_DEPTH;
    sDrmPlatformLateRing = false;
    sDrmRingPending = false;

    // Allocate all AHB_RING_DEPTH primary slots. Slot 0 is the "classic"
    // single-buffered target used by XMB and the default QR path;
    // slots 1..2 only get used when the QR loop opts into the triple-
    // buffer ring path (Step 4). We pay the +30 MB up-front so the ring
    // can be enabled/disabled at runtime via a prop without reallocating.
    for (int i = 0; i < depth; i++) {
        char label[32];
        snprintf(label, sizeof(label), "primary[%d]", i);
        if (!drmAllocAhbTarget(eglDpy, primaryW, primaryH,
                               &sAhbRingPrimary[i], label)) {
            // Release any previously-allocated slots and bail. We stay
            // in the pre-AHB path (readback via glReadPixels) because
            // the ring has to be "all or nothing" -- a partially-allocated
            // ring would corrupt any attempt to advance renderIdx.
            for (int j = 0; j < i; j++) drmReleaseTarget(eglDpy, sAhbRingPrimary[j]);
            return;
        }
    }

    sDrmZeroCopy = true;
    sDrmRingPending = depth < AHB_RING_DEPTH;

    // Allocate a secondary AHB for wallpaper-only rendering when more than
    // one display is active. Use the first non-primary display's dimensions;
    // if other non-primary displays have different resolutions the blit
    // tolerates mismatch (clips/pads in blitAhbToDrmBuffer).
    if (sDrmDisplays.size() > 1) {
        uint32_t secW = 0, secH = 0;
        for (size_t i = 0; i < sDrmDisplays.size(); i++) {
            if ((int)i == sDrmPrimaryIdx) continue;
            secW = sDrmDisplays[i].w;
            secH = sDrmDisplays[i].h;
            break;
        }
        if (secW > 0 && secH > 0) {
            for (int i = 0; i < depth; i++) {
                char label[48];
                snprintf(label, sizeof(label), "secondary-wallpaper[%d]", i);
                if (!drmAllocAhbTarget(eglDpy, secW, secH,
                                       &sAhbRingSecondary[i], label)) {
                    // Partial secondary allocation. Roll back so either
                    // all secondary slots exist or none do -- matches the
                    // primary-ring policy. Secondary displays then mirror
                    // the primary AHB (same as single-display fallback).
                    ALOGW("NanoMenu DRM: secondary AHB slot %d alloc failed, "
                          "rolling back to mirror", i);
                    for (int j = 0; j < i; j++) drmReleaseTarget(eglDpy, sAhbRingSecondary[j]);
                    break;
                }
            }
        }
    }

    // Direct scanout needs the Y-flip below and the copy path must not have it, so it is all or
    // nothing: with one target the card refused, every frame is copied. (Linux's back end gives
    // every target a framebuffer or fails.)
    bool allScanout = true;
    for (int i = 0; i < depth; i++) {
        if (sAhbRingPrimary[i].drmFbId == 0 || (sAhbRingSecondary[i].ahb && sAhbRingSecondary[i].drmFbId == 0))
            allScanout = false;
    }
    for (int i = 0; i < AHB_RING_DEPTH && !allScanout; i++) {
        drmDropScanoutFb(sAhbRingPrimary[i]);
        drmDropScanoutFb(sAhbRingSecondary[i]);
    }

    // GammaOS: DRM PRIME path requires Y-flip in the vertex shader.
    // The legacy blit path was implicitly Y-flipping while copying
    // (srcRow = ahbPtr + (srcH - 1 - dy) * ahbStride). With PRIME we
    // page-flip the AHB directly to scanout, so the GL-y-up output
    // displays upside-down unless we pre-flip Y in clip space. Apply
    // the flip to sDrmRotMat (multiply by [1,0,0,-1] on the left =
    // negate row-1 of the post-rotation matrix) and force the vertex
    // shader's matrix path on (sDrmGlRotation = true) even at 0
    // install rotation.
    // Turned panel: redirect every slot of that ring into the scratch FBO now that
    // the rings exist (the resolve copies it into the real AHB before each flip).
    for (int i = 0; i < AHB_RING_DEPTH; i++) {
        if (sDrmPrimaryTurned)   drmTurnAttach(&sAhbRingPrimary[i],   &sTurnPrimary,   "primary");
        if (sDrmSecondaryTurned) drmTurnAttach(&sAhbRingSecondary[i], &sTurnSecondary, "secondary");
    }

    if (sAhbRingPrimary[0].drmFbId != 0 && !sDrmYFlipForPrime) {
        sDrmRotMat[1] = -sDrmRotMat[1];
        sDrmRotMat[3] = -sDrmRotMat[3];
        sDrmGlRotation = true;
        sDrmYFlipForPrime = true;
        ALOGW("NanoMenu DRM PRIME: applied Y-flip to rotation matrix "
              "(rotMat=[%g %g %g %g], glRotation forced ON)",
              sDrmRotMat[0], sDrmRotMat[1], sDrmRotMat[2], sDrmRotMat[3]);
    }
}

bool drmFinishRing(EGLDisplay eglDpy) {
    if (!sDrmRingPending) return sDrmZeroCopy;
    sDrmRingPending = false;
    if (!sDrmActive || !sDrmZeroCopy) return false;
    // In the middle of the render loop, unlike the setup: what it had bound stays bound.
    GLint prevTex = 0, prevFbo = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    const AhbRenderTarget& prim0 = sAhbRingPrimary[0];
    const AhbRenderTarget& sec0 = sAhbRingSecondary[0];
    const bool ok = drmring::allocRest(
            sAhbRingPrimary, sec0.ahb ? sAhbRingSecondary : nullptr, 1, AHB_RING_DEPTH,
            [&](AhbRenderTarget* t, bool primary, int i) {
                const AhbRenderTarget& like = primary ? prim0 : sec0;
                char label[48];
                snprintf(label, sizeof(label), primary ? "primary[%d]" : "secondary-wallpaper[%d]", i);
                if (!drmAllocAhbTarget(eglDpy, like.w, like.h, t, label)) return false;
                if (like.drmFbId == 0) drmDropScanoutFb(*t);   // every frame is copied (drmSetupZeroCopy)
                return true;
            },
            [&](AhbRenderTarget& t) { drmReleaseTarget(eglDpy, t); });
    for (int i = 1; ok && i < AHB_RING_DEPTH; i++) {
        if (sDrmPrimaryTurned)   drmTurnAttach(&sAhbRingPrimary[i],   &sTurnPrimary,   "primary");
        if (sDrmSecondaryTurned) drmTurnAttach(&sAhbRingSecondary[i], &sTurnSecondary, "secondary");
    }
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
    glBindTexture(GL_TEXTURE_2D, (GLuint)prevTex);
    if (!ok) ALOGE("NanoMenu DRM: the ring's other buffers could not be made; the home goes on with one");
    return ok;
}

// Reproduce the logical->panel "install" matrix that NanoMenu::initShaders()
// computes from the DRM orientation + flip props, for callers that draw
// DRM-direct before or without a NanoMenu's shaders. The arithmetic is canvasturn::installMatrix:
// the rotated cases bake the GL y-up correction into the matrix, the 0-degree case applies the same
// PRIME Y-flip that
// drmSetupZeroCopy does, and the user flips negate row 0 (H) / row 1 (V).
void drmBuildInstallMatrix(float out[4], int degrees) {
    // degrees < 0 means "use the panel install orientation". A caller can pass
    // an effective rotation (install + a user Display Rotation) so the whole
    // single-panel output can be turned for portrait play.
    android::canvasturn::installMatrix((degrees < 0) ? sDrmRotationDeg : degrees, sDrmRotationDeg,
                                       sDrmFlipH, sDrmFlipV, out);
}

// GammaOS hardware rotation key (force-SF home): nano's own SurfaceFlinger layer is NOT turned
// by the WMS display rotation (WMS rotates app windows, not nano's raw layer), and on a square
// panel the logical size never changes so overlayUpdateSurfaceSize's re-land path doesn't run.
// So rotate nano's OWN rendering to follow the logical display rotation. touchMapRaw already
// un-rotates touch by the same mOverlayRotation, so render + touch stay in lockstep. rot is the
// ui::Rotation from the display state: 0..3 = 0/90/180/270. Pure rotation - no PRIME Y-flip (the
// SF window path is not the AHB scanout path). Only meaningful when nano is NOT DRM-direct.
void nanoSetOverlayRenderRotation(int rot) {
    if (sDrmActive) return;   // DRM-direct home bakes rotation into the install matrix already
    android::canvasturn::rotationMatrix((rot & 3) * 90, sDrmRotMat);
    sDrmGlRotation = (rot & 3) != 0;
}

// A canvas Nano draws turned (NanoCanvasTurn.h, ORIENT W40-D4a).
static int sCanvasPanelDeg = 0;      // the panel's rotation
static int sCanvasHomeTurnDeg = 0;   // the Screen Orientation row's turn, as sDrmHomeTurnDeg is the home's
static int sCanvasW = 0;             // 0: no canvas of Nano's own
static int sCanvasH = 0;

void nanoSetCanvasTurn(int panelDeg, int homeTurnDeg, int canvasW, int canvasH) {
    if (sDrmActive) return;   // the DRM-direct home turns by its install matrix already
    sCanvasPanelDeg = android::canvasturn::normalized(panelDeg);
    sCanvasHomeTurnDeg = android::canvasturn::normalized(homeTurnDeg);
    sCanvasW = canvasW;
    sCanvasH = canvasH;
    // The scissors key off sDrmGlRotation too, so a flip alone sets it as a turn does.
    if (android::canvasturn::canvasMatrixFor(sCanvasPanelDeg, sCanvasHomeTurnDeg, sDrmFlipH, sDrmFlipV,
                                             sDrmRotMat))
        sDrmGlRotation = true;
}

bool nanoCanvasOwn() { return !sDrmActive && sCanvasW > 0; }

int nanoTargetTurnDeg() {
    return sDrmActive ? drmContentTurnDeg()
                      : android::canvasturn::contentTurn(sCanvasPanelDeg, sCanvasHomeTurnDeg);
}

int nanoTargetHomeTurnDeg() { return sDrmActive ? sDrmHomeTurnDeg : sCanvasHomeTurnDeg; }

bool nanoTargetEffectHalfTurn() {
    return sDrmActive ? android::canvasturn::effectHalfTurnForHomeTurn(
                                sDrmRotationDeg, sDrmHomeTurnDeg, sDrmYFlipForPrime, sDrmFlipH, sDrmFlipV)
                      : android::canvasturn::effectHalfTurnForCanvas(sCanvasPanelDeg, sCanvasHomeTurnDeg,
                                                                     sDrmFlipH, sDrmFlipV);
}

static bool canvasTurned() { return sCanvasPanelDeg != 0 || sCanvasHomeTurnDeg != 0; }

bool nanoTargetTurned() { return (sDrmActive && sDrmGlRotation) || canvasTurned(); }

void nanoTargetViewport(int logicalW, int logicalH) {
    if (sDrmGlRotation && sDrmZeroCopy) {
        glViewport(0, 0, sAhbTarget.w, sAhbTarget.h);
    } else if (canvasTurned() && sCanvasW > 0 && sCanvasH > 0) {
        glViewport(0, 0, sCanvasW, sCanvasH);
    } else {
        glViewport(0, 0, logicalW, logicalH);
    }
}

// ---------------------------------------------------------------------------
// Rendering helpers
// ---------------------------------------------------------------------------

// Bind the AHB-backed FBO for rendering. Call before render().
void drmBindNextFbo() {
    if (!sDrmZeroCopy) return;
    glBindFramebuffer(GL_FRAMEBUFFER, sAhbTarget.glFbo);
    glViewport(0, 0, sAhbTarget.w, sAhbTarget.h);
}

// NEON-accelerated row blit: AHB (R8G8B8A8, memory order [R,G,B,A]) ->
// DRM dumb buffer (XRGB8888, memory order [B,G,R,X=0xFF]). Processes 16
// pixels per vector iteration using vld4q/vst4q for a zero-shuffle channel
// swap. Scalar tail handles any sub-16-pixel remainder.
//
// Cortex-A55 characteristics: 128-bit NEON, 64-byte cache line, in-order.
// vld4q_u8 de-interleaves 16 RGBA pixels into 4x16 byte planes in ~4 cycles.
// Channel swap is free -- we just re-interleave in a different order.
// Prefetch hint at +128 bytes (32 pixels ahead) keeps the L2 fed on A55.
inline void blitRowRgbaToXrgbNeon(const uint32_t* __restrict src,
                                   uint32_t* __restrict dst,
                                   uint32_t count) {
#if GAMMAOS_NANO_HAVE_NEON
    const uint32_t vecPixels = count & ~15u; // round down to multiple of 16
    const uint8x16_t alphaMask = vdupq_n_u8(0xFF);
    const uint8_t* s8 = (const uint8_t*)src;
    uint8_t* d8 = (uint8_t*)dst;
    for (uint32_t i = 0; i < vecPixels; i += 16) {
        __builtin_prefetch(s8 + 128, 0, 0); // next-next cache line read
        uint8x16x4_t p = vld4q_u8(s8);
        // p.val[0]=R, [1]=G, [2]=B, [3]=A (from memory order R,G,B,A)
        // DRM XRGB8888 little-endian stores [B,G,R,X] in memory.
        uint8x16x4_t q;
        q.val[0] = p.val[2]; // B
        q.val[1] = p.val[1]; // G
        q.val[2] = p.val[0]; // R
        q.val[3] = alphaMask; // X=0xFF
        vst4q_u8(d8, q);
        s8 += 64; d8 += 64;
    }
    for (uint32_t i = vecPixels; i < count; i++) {
        uint32_t rgba = src[i];
        dst[i] = 0xFF000000u |
                 ((rgba >> 16) & 0xFFu) |
                 (rgba & 0xFF00u) |
                 ((rgba & 0xFFu) << 16);
    }
#else
    for (uint32_t i = 0; i < count; i++) {
        uint32_t rgba = src[i];
        dst[i] = 0xFF000000u |
                 ((rgba >> 16) & 0xFFu) |
                 (rgba & 0xFF00u) |
                 ((rgba & 0xFFu) << 16);
    }
#endif
}

// Blit a single AHB into a single DRM dumb buffer, handling Y-flip and
// optional 90/180/270 rotation. The 0 degree case uses the NEON row helper above.
void blitAhbToDrmBuffer(const void* ahbPtr, uint32_t ahbStride,
                         uint32_t srcW, uint32_t srcH,
                         void* dstMapped, uint32_t dstPitch,
                         uint32_t dstW, uint32_t dstH,
                         int blitRotation) {
    uint8_t* dst = (uint8_t*)dstMapped;
    if (blitRotation == 0) {
        const uint32_t copyW = std::min(srcW, dstW);
        const uint32_t copyH = std::min(srcH, dstH);
        for (uint32_t dy = 0; dy < copyH; dy++) {
            uint32_t* dstRow = (uint32_t*)(dst + dy * dstPitch);
            const uint32_t* srcRow = (const uint32_t*)((const uint8_t*)ahbPtr
                                     + (srcH - 1 - dy) * ahbStride);
            blitRowRgbaToXrgbNeon(srcRow, dstRow, copyW);
            // If dst is wider than src, clear the right margin.
            if (dstW > copyW) {
                memset(dstRow + copyW, 0, (dstW - copyW) * 4);
            }
        }
        // If dst is taller than src, clear the bottom margin.
        for (uint32_t dy = copyH; dy < dstH; dy++) {
            memset(dst + dy * dstPitch, 0, dstW * 4);
        }
        return;
    }
    // Rotated paths: scalar per-pixel (rare -- only used if GL rotation fallback).
    //
    // blitRotation is constant for the whole blit, so resolve it ONCE instead of
    // re-running the switch on each of the ~300k pixels. For the orientations
    // whose source row depends only on dy (180, and the default that a
    // non-90/180/270 value would take), the row address and its bounds test
    // hoist out of the inner loop too, and the destination span is clamped up
    // front rather than tested per pixel -- an out-of-range sx used to `continue`
    // and leave that destination pixel untouched, which is exactly what not
    // visiting it does. Pixel mapping, the wrap-around behaviour of the unsigned
    // arithmetic and the leave-untouched semantics are all unchanged.
    if (blitRotation == 90 || blitRotation == 270) {
        // sy varies with dx here, so the source row genuinely has to be
        // recomputed per pixel; only the switch comes out of the loop.
        const bool rot90 = (blitRotation == 90);
        for (uint32_t dy = 0; dy < dstH; dy++) {
            uint32_t* dstRow = (uint32_t*)(dst + dy * dstPitch);
            for (uint32_t dx = 0; dx < dstW; dx++) {
                const uint32_t sx = rot90 ? dy : (srcW - 1 - dy);
                const uint32_t sy = rot90 ? dx : (srcH - 1 - dx);
                if (sx >= srcW || sy >= srcH) continue;
                const uint32_t* srcRow = (const uint32_t*)((const uint8_t*)ahbPtr
                                         + sy * ahbStride);
                uint32_t rgba = srcRow[sx];
                dstRow[dx] = 0xFF000000u |
                             ((rgba >> 16) & 0xFFu) |
                             (rgba & 0xFF00u) |
                             ((rgba & 0xFFu) << 16);
            }
        }
        return;
    }
    const uint32_t rotCopyW = std::min(srcW, dstW);
    for (uint32_t dy = 0; dy < dstH; dy++) {
        const uint32_t sy = (blitRotation == 180) ? dy : (srcH - 1 - dy);
        if (sy >= srcH) continue;
        uint32_t* dstRow = (uint32_t*)(dst + dy * dstPitch);
        const uint32_t* srcRow = (const uint32_t*)((const uint8_t*)ahbPtr
                                 + sy * ahbStride);
        if (blitRotation == 180) {
            for (uint32_t dx = 0; dx < rotCopyW; dx++) {
                uint32_t rgba = srcRow[srcW - 1 - dx];
                dstRow[dx] = 0xFF000000u |
                             ((rgba >> 16) & 0xFFu) |
                             (rgba & 0xFF00u) |
                             ((rgba & 0xFFu) << 16);
            }
        } else {
            // sx == dx: a straight row copy, so this is exactly what the NEON
            // helper above does -- reuse it rather than re-walking pixel by pixel.
            blitRowRgbaToXrgbNeon(srcRow, dstRow, rotCopyW);
        }
    }
}

// ---------------------------------------------------------------------------
// Page flip and presentation
// ---------------------------------------------------------------------------

// Present one ring slot to all DRM displays. Each display reads from its
// assigned AHB in the given ring slot:
// - sDrmPrimaryIdx -> sAhbRingPrimary[idx] (wallpaper + menu)
// - every other display -> sAhbRingSecondary[idx] (wallpaper only)
// If the secondary AHB isn't allocated (single-display hardware, or allocation
// failed), every display falls back to the primary AHB (mirrored).
// Non-blocking page flip per display: displays are independent -- if one fails
// to flip, the others still present.
//
// When called with idx=0, this is exactly the classic single-buffered path
// (drmFlipAll). The triple-buffer QR path calls it with idx=0,1,2 on a
// rolling 2-frame-old schedule so glFinish() observes mostly-complete GPU
// work.
//
// skipNonPrimary: when true, page flip is only submitted to the primary
// CRTC. Used by the QR loop to flip the secondary at half the rate
// (~30 fps) since on the dual-display RG DS roughly half of the
// secondary flips were getting EBUSY'd anyway due to cross-CRTC vblank
// drift, and the secondary's bottom-DS-screen content rarely changes
// fast enough that 30 fps is visible. AHB locks are skipped too so
// the CPU blit cost goes away on those iters.
// Per-display consecutive-EBUSY streak for the dead-display self-heal in
// drmFlipRingSlot. Reset on every successful flip; a long unbroken streak
// means the CRTC lost its primary plane (an external commit stomped it)
// and needs a SETCRTC to come back.
static uint32_t sEbusyStreak[8] = {0};
static int64_t sEbusyRecoverMs[8] = {0};

// Index of crtcId within the DRM crtc resource list -- possible_crtcs is a
// bitmask over that ordering. Returns -1 if not found.
static int drmCrtcIndex(int fd, uint32_t crtcId) {
    struct drm_mode_card_res res = {};
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) != 0) return -1;
    uint32_t crtcs[16] = {};
    struct drm_mode_card_res res2 = {};
    res2.count_crtcs = res.count_crtcs < 16 ? res.count_crtcs : 16;
    res2.crtc_id_ptr = (uint64_t)(uintptr_t)crtcs;
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res2) != 0) return -1;
    for (uint32_t i = 0; i < 16 && i < res2.count_crtcs; i++)
        if (crtcs[i] == crtcId) return (int)i;
    return -1;
}

void drmWaitPrimaryVblank() {
    if (sDrmFd < 0 || sDrmPrimaryIdx < 0 || (size_t)sDrmPrimaryIdx >= sDrmDisplays.size()) return;
    // The kernel counts CRTCs, not Nano's displays: on the RK3566 handhelds the only panel is on the
    // second CRTC, and a wait on the first (HDMI, off) returns at once with an error.
    static uint32_t sCrtc = 0;
    static int sPipe = -1;
    const uint32_t crtc = sDrmDisplays[sDrmPrimaryIdx].crtcId;
    if (crtc != sCrtc || sPipe < 0) {
        sPipe = drmCrtcIndex(sDrmFd, crtc);
        sCrtc = crtc;
    }
    if (sPipe < 0) { drmPaceWithoutVsync(); return; }
    const int64_t t0 = systemTime(SYSTEM_TIME_MONOTONIC) / 1000LL;
    union drm_wait_vblank vbl = {};
    vbl.request.type = (drm_vblank_seq_type)(
            _DRM_VBLANK_RELATIVE | (((uint32_t)sPipe << _DRM_VBLANK_HIGH_CRTC_SHIFT) & _DRM_VBLANK_HIGH_CRTC_MASK));
    vbl.request.sequence = 1;
    const int rc = ioctl(sDrmFd, DRM_IOCTL_WAIT_VBLANK, &vbl);
    const int err = rc != 0 ? errno : 0;
    const int64_t took = systemTime(SYSTEM_TIME_MONOTONIC) / 1000LL - t0;
    if (took > 100000 || err == EOPNOTSUPP || err == ENOTTY) {
        sDrmVblankBroken = true;
        ALOGW("NanoMenu: DRM_IOCTL_WAIT_VBLANK on CRTC %d took %lld us (errno %d) -- "
              "switching to page-flip-event pacing", sPipe, (long long)took, err);
    } else if (err != 0 && err != EINTR) {
        // The display is off for now (EINVAL): keep the loop at 60 a second until it is back.
        drmPaceWithoutVsync();
    }
}

void drmFlipRingSlot(int idx, bool skipNonPrimary) {
    if (idx < 0 || idx >= AHB_RING_DEPTH) return;
    AhbRenderTarget& prim = sAhbRingPrimary[idx];
    AhbRenderTarget& sec  = sAhbRingSecondary[idx];
    if (!sDrmZeroCopy || !prim.ahb) return;
    // A flip the caller has not drained yet is collected here: a second one while it is
    // pending would be EBUSY.
    if (sPendingFlipEvents > 0 || drmAnyCrtcPending()) drmDrainPageFlipEvents();

    // The platform's frame hook (NanoMenuDrm.h; DISPLAY-2): here, with the last flip landed and the
    // next commit not yet made, a blocking property commit of its own meets no flip in flight. The
    // firmware never sets it.
    if (sDrmPlatformFrameHook) sDrmPlatformFrameHook();

    // Frame sync: delay the SECONDARY CRTC's flip by one refresh so
    // its logical content matches what the PRIMARY CRTC is showing at
    // the same wall-clock moment.
    //
    // Rationale: on RK3568 dual-DSI (RG DS), VP0 and VP1 each scan out
    // on independent clocks with no phase lock. The existing flip order
    // (secondaries submitted first, primary last -- see comment at the
    // per-display loop) biases the primary to take the worst-case
    // vblank miss, so the primary (bottom) panel consistently lands
    // about one refresh AFTER the secondary (top) panel. Without frame
    // sync the user sees the top screen update first and the bottom
    // screen update ~16 ms later, which reads as a subtle tearing /
    // rolling between the two screens when content changes quickly.
    // Holding the secondary back by one userspace iter lines up the
    // logical frame each panel shows at any given instant.
    //
    // Implementation: the secondary CRTC flips to the AHB slot that was
    // the current-iter slot on the PREVIOUS call. That slot's GPU work
    // is already complete (its fence was consumed then), and nothing
    // has touched the slot between then and now because the render
    // cursor moved forward and the ring is sized to keep the hold slot
    // free (AHB_RING_DEPTH=5 gives: render N, fence N-1, primary
    // scanout N-2, secondary scanout N-3, spare).
    //
    // First iter: no previous slot exists -- fall back to flipping both
    // CRTCs from the same slot. This produces one frame of unsynced
    // output at startup; subsequent frames are phase-aligned.
    //
    // Caveats:
    //   - skipNonPrimary (libretro QR half-rate) disables the delay
    //     since the secondary isn't being flipped anyway.
    //   - Single-display boxes disable the delay (no secondary, no
    //     point deferring anything).
    static int sFrameSyncHoldSlot = -1;
    AhbRenderTarget* secSrcForSecondaryCrtc = &sec;
    bool frameSyncUsingHoldSlot = false;
    if (!skipNonPrimary && sDrmDisplays.size() > 1 && sec.ahb) {
        if (sFrameSyncHoldSlot >= 0 &&
            sFrameSyncHoldSlot < AHB_RING_DEPTH &&
            sAhbRingSecondary[sFrameSyncHoldSlot].ahb) {
            secSrcForSecondaryCrtc = &sAhbRingSecondary[sFrameSyncHoldSlot];
            frameSyncUsingHoldSlot = true;
        }
        sFrameSyncHoldSlot = idx;
    } else {
        // Half-rate or single-display: reset hold so a later full-rate
        // flip starts clean instead of flipping to a stale slot.
        sFrameSyncHoldSlot = -1;
    }

    static int sFlipCount = 0;
    // Log timing for the first 5 flips (boot window) then once per
    // second thereafter so we can observe steady-state latency
    // without flooding logcat. A "slow" flip (total > 10 ms) also
    // emits unconditionally so microhitches are captured, but
    // rate-limited to once per second to keep logs clean.
    bool periodic = (sFlipCount < 5) || (sFlipCount % 60 == 0);
    bool verbose = true; // always capture timing; filter at print time
    int64_t t0 = (systemTime(SYSTEM_TIME_MONOTONIC) / 1000LL);

    // Unbind FBO so subsequent GL calls don't mess with AHB
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    const bool primeActive = (prim.drmFbId != 0) &&
                             (!sec.ahb || sec.drmFbId != 0);
    const bool haveSecondary = (sec.ahb != nullptr);
    const int blitRotation = sDrmGlRotation ? 0 : drmContentTurnDeg();

    // GPU fence wait. Two paths:
    //
    // 1. PRIME: DRM page-flips directly to the AHB -- no CPU read, so
    //    AHardwareBuffer_lock is unnecessary. Use eglClientWaitSyncKHR
    //    on the slot's fence directly. Saves ~500 us of lock + 20 us
    //    of unlock per iter on RG DS -- these add up to ~3 % CPU.
    //
    // 2. Legacy blit: need a CPU mapping to memcpy AHB -> dumb buffer,
    //    so AHB_lock is unavoidable. Pass the fence fd so the lock
    //    waits on it (rather than letting AHB's broken implicit
    //    dma-fence sync on RK3568 lead to tearing).
    //
    // 3. No fence + non-PRIME: fallback to glFinish() (global drain).
    int primaryFenceFd = -1;
    bool fenceUsed = false;
    if (sAhbRingSyncPrimary[idx] != EGL_NO_SYNC_KHR &&
        sEglDupNativeFenceFDANDROID && sEglDestroySyncKHR &&
        sRingEglDpy != EGL_NO_DISPLAY) {
        if (primeActive && sEglClientWaitSyncKHR) {
            // PRIME path: sync via eglClientWaitSyncKHR, no fd needed.
            sEglClientWaitSyncKHR(sRingEglDpy,
                                  sAhbRingSyncPrimary[idx],
                                  EGL_SYNC_FLUSH_COMMANDS_BIT_KHR,
                                  100000000);  // 100 ms timeout
            fenceUsed = true;
        } else {
            primaryFenceFd = sEglDupNativeFenceFDANDROID(
                    sRingEglDpy, sAhbRingSyncPrimary[idx]);
            if (primaryFenceFd >= 0) fenceUsed = true;
        }
        sEglDestroySyncKHR(sRingEglDpy, sAhbRingSyncPrimary[idx]);
        sAhbRingSyncPrimary[idx] = EGL_NO_SYNC_KHR;
    }
    if (!fenceUsed && !primeActive) {
        // Legacy blit path needs a pre-flip barrier since the AHB lock
        // below is passing fence_fd=-1. PRIME path doesn't need this --
        // if there was no fence, the GPU must already be idle (nothing
        // to sync for a slot that was never rendered).
        glFinish();
    }

    int64_t tFinish = verbose ? (systemTime(SYSTEM_TIME_MONOTONIC) / 1000LL) : 0;

    // Pre-query strides once per AHB (may be padded beyond width).
    // Only needed for the legacy blit path; PRIME flips use fb_id alone.
    AHardwareBuffer_Desc descPrimary = {};
    uint32_t primaryStride = 0;
    AHardwareBuffer_Desc descSecondary = {};
    uint32_t secondaryStride = 0;
    void* primaryPtr = nullptr;
    void* secondaryPtr = nullptr;

    if (!primeActive) {
        AHardwareBuffer_describe(prim.ahb, &descPrimary);
        primaryStride = descPrimary.stride * 4;
        if (haveSecondary) {
            AHardwareBuffer_describe(sec.ahb, &descSecondary);
            secondaryStride = descSecondary.stride * 4;
        }

        // Lock primary AHB for CPU read. fenceUsed means we have a
        // dup'd fence fd; AHB_lock will wait on it and take ownership.
        int lockErr = AHardwareBuffer_lock(prim.ahb,
                                            AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN,
                                            fenceUsed ? primaryFenceFd : -1,
                                            nullptr, &primaryPtr);
        if (lockErr != 0 || !primaryPtr) {
            // The fence fd is closed already: the lock owns it, on failure too.
            if (verbose) ALOGW("NanoMenu DRM: primary AHB lock failed %d (slot=%d)",
                               lockErr, idx);
            return;
        }
    } else if (primaryFenceFd >= 0) {
        // PRIME path already waited via eglClientWaitSyncKHR, but we
        // never actually used the fence_fd -- close it to avoid a fd leak.
        close(primaryFenceFd);
    }

    // Lock secondary AHB (legacy blit path only). Same slot's fence
    // covers both primary and secondary renders (they're done in
    // sequence, fence inserted after both). Since the fence fd was
    // consumed by the primary lock, pass -1 here -- the primary's wait
    // has already guaranteed both surfaces' GPU work is complete. PRIME
    // path skips this: no CPU read of secondary AHB is needed, the
    // page flip reads from the dma-buf directly.
    if (!primeActive && haveSecondary && !skipNonPrimary) {
        int serr = AHardwareBuffer_lock(sec.ahb,
                                         AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN,
                                         -1, nullptr, &secondaryPtr);
        if (serr != 0 || !secondaryPtr) {
            if (verbose) ALOGW("NanoMenu DRM: secondary AHB lock failed %d (slot=%d)",
                               serr, idx);
            secondaryPtr = nullptr;
        }
    }

    int64_t tLock = verbose ? (systemTime(SYSTEM_TIME_MONOTONIC) / 1000LL) : 0;

    // Blit + flip each display independently. Order matters on dual-DSI
    // (RG DS): the two panels run on independent vblank clocks with no
    // phase lock, so whichever CRTC we ioctl first has the shorter queue
    // time and tends to latch its flip one vblank earlier. Submitting
    // secondaries FIRST puts the worst-case phase lag on the primary
    // instead of the top screen, which is where users actually notice
    // motion (HUD / gameplay).
    //
    // A failure on one display does not prevent the others from
    // presenting; both flips are non-blocking ioctls.
    for (size_t outer = 0; outer < sDrmDisplays.size(); outer++) {
        // Iterate secondaries first, primary last: map outer index
        // to the real display index so primary lands in the final
        // slot of the loop.
        size_t i;
        if (sDrmDisplays.size() == 1) {
            i = outer;
        } else if ((int)outer == (int)sDrmDisplays.size() - 1) {
            i = (size_t)sDrmPrimaryIdx;
        } else {
            // Pick the next non-primary index in order.
            size_t count = 0;
            i = 0;
            for (size_t j = 0; j < sDrmDisplays.size(); j++) {
                if ((int)j == sDrmPrimaryIdx) continue;
                if (count == outer) { i = j; break; }
                count++;
            }
        }
        auto& d = sDrmDisplays[i];
        const bool isPrimary = ((int)i == sDrmPrimaryIdx);

        // Skip non-primary CRTCs when caller asked us to (QR loop's
        // secondary-rate-halving optimization). Secondary keeps the
        // pixels it had on its last successful flip; visually that's
        // a 30 fps update on the bottom screen which is below DS
        // perception threshold for typical content.
        if (!isPrimary && skipNonPrimary) continue;

        // Select source AHB. Secondary displays use sec AHB if available
        // (PRIME: always, legacy: only if lock succeeded); else fall
        // back to primary (mirror mode).
        const bool useSecondaryAhb = !isPrimary && haveSecondary &&
                (primeActive || secondaryPtr != nullptr);
        // Frame-sync secondary routing: the secondary
        // CRTC flips to the secondary-AHB slot that was the current
        // iter's slot on the PREVIOUS call, delaying its visible
        // content by one userspace iter so it matches what the
        // primary panel is showing at the same wall-clock moment.
        // Restricted to the PRIME path because the legacy blit path
        // relies on the secondary AHB being CPU-locked for the
        // current slot, and we don't want to add a second lock on the
        // hot path when RG DS runs PRIME 100 % of the time.
        const bool useFrameSyncSecondary = !isPrimary && useSecondaryAhb &&
                frameSyncUsingHoldSlot &&
                secSrcForSecondaryCrtc->drmFbId != 0;
        const AhbRenderTarget& srcAhb = useFrameSyncSecondary
                ? *secSrcForSecondaryCrtc
                : (useSecondaryAhb ? sec : prim);

        int bufIdx = 1 - d.activeBuffer;
        DrmBuffer& buf = d.buffers[bufIdx];

        // DRM PRIME zero-copy path: when the source AHB was successfully
        // imported as a DRM scanout fb at allocation time, we skip the
        // CPU memcpy entirely and page flip straight to the AHB's
        // fb_id. Saves ~2-3 ms CPU per iter per display on RG DS.
        const bool primePath = (srcAhb.drmFbId != 0);
        uint32_t targetFbId = primePath ? srcAhb.drmFbId : buf.fbId;

        if (!primePath) {
            const void* srcPtr = useSecondaryAhb ? secondaryPtr : primaryPtr;
            uint32_t srcStride = useSecondaryAhb ? secondaryStride : primaryStride;
            uint32_t srcW = useSecondaryAhb ? sec.w : prim.w;
            uint32_t srcH = useSecondaryAhb ? sec.h : prim.h;
            blitAhbToDrmBuffer(srcPtr, srcStride, srcW, srcH,
                                buf.mapped, buf.pitch, d.w, d.h, blitRotation);
        }

        // Page flip -- non-blocking. flags=0 means no vblank event is
        // requested, just swap the buffer on next vsync.
        //
        // Error handling (2026-04-13):
        //   -EBUSY: previous page flip for this CRTC has not landed
        //     yet. Previously we fell through to drmModeSetCrtc here,
        //     which is SYNCHRONOUS and blocks until the modeset takes
        //     effect on the next vblank. Per-frame timing showed the
        //     fallback hitting 13-32 ms on microhitch frames, driving
        //     the occasional 30-50 ms stall. On -EBUSY the correct
        //     action is to drop this flip -- the still-pending flip
        //     already has a newer buffer queued than what is on
        //     screen, so we simply keep the current active buffer
        //     index and let the next iteration try again.
        //   Other errors: fall back to drmModeSetCrtc, which handles
        //     the one-time "CRTC not enabled yet" case at the
        //     startup splash where the CRTC needs to be primed.
        // Page flip submission. Two pacing modes:
        //
        // - Working vblank (default, RG DS / RK3568): flags=0. The render
        //   loop sync's via DRM_IOCTL_WAIT_VBLANK. No page-flip events
        //   requested -> nothing to drain, and on dual-display setups we
        //   avoid waiting for cross-CRTC event timing skew (which on RG DS
        //   was adding ~8ms to the drain on top of WAIT_VBLANK -> dropping
        //   us into 30-fps pacing). This preserves the 60-fps behavior
        //   that landed in commit 10885f101d7.
        //
        // - Broken vblank (RK3576 / RGVITA, DSI command-mode): flags=
        //   DRM_MODE_PAGE_FLIP_EVENT. The render loop sync's via
        //   drmDrainPageFlipEvents which reads the events the kernel posts
        //   when the flip latches. WAIT_VBLANK on these panels never fires
        //   so it's skipped after detection (sDrmVblankBroken=true).
        //
        // sDrmVblankBroken flips true the first time WAIT_VBLANK exceeds
        // 100ms, after which all flips request the EVENT flag.
        struct drm_mode_crtc_page_flip flip = {};
        flip.crtc_id = d.crtcId;
        flip.fb_id = targetFbId;
        // Only request EVENT when we're going to drain it (vsync gate ON
        // and broken-vblank path active). When vsync is disabled at runtime
        // we'd never call the drainer, and unread events would pile up in
        // the DRM fd's queue until the kernel drops them.
        // Request page-flip completion events on:
        //  - broken-vblank panels (RK3576 DSI command-mode): kernel's vblank
        //    queue never wakes so WAIT_VBLANK is useless.
        //  - multi-CRTC setups (RG DS dual DSI): the two panels have separate
        //    vblank clocks that drift relative to each other. WAIT_VBLANK on
        //    the primary CRTC alone mis-paces the secondary CRTC's flips,
        //    producing EBUSY storms on the non-primary display whenever the
        //    phase drifts into alignment. drmDrainPageFlipEvents waits for
        //    every submitted flip to latch, giving correct cross-CRTC sync.
        const bool wantEvent =
                (sDrmVblankBroken || sDrmDisplays.size() > 1) &&
                (sVsyncEnabled != 0);
        flip.flags = wantEvent ? DRM_MODE_PAGE_FLIP_EVENT : 0;
        if (wantEvent) flip.user_data = sFlipTag;
        // Pre-check: if this CRTC still has a pending flip from a prior
        // iteration, don't submit another one. The kernel would EBUSY us
        // anyway, and submitting too early is what caused the tearing
        // storm after the 60Hz panel retiming (EBUSY count climbed ~200/min).
        // The previous iteration's drain should have consumed the event, but
        // on multi-CRTC setups with phase skew, stale events can decrement
        // sPendingFlipEvents for a flip that hasn't actually landed yet.
        // Per-CRTC tracking fixes this: wait until this specific CRTC's
        // event has arrived before submitting a new flip to it.
        int crtcSlot = wantEvent ? drmCrtcSlot(d.crtcId) : -1;
        if (crtcSlot >= 0 && sCrtcPending[crtcSlot] > 0) {
            if (!primePath) d.activeBuffer = bufIdx;
            continue;
        }
        int flipRc = ioctl(sDrmFd, DRM_IOCTL_MODE_PAGE_FLIP, &flip);
        if (flipRc == 0) {
            if (i < 8) sEbusyStreak[i] = 0;
            if (wantEvent) {
                sPendingFlipEvents++;
                if (crtcSlot >= 0) sCrtcPending[crtcSlot]++;
            }
        }
        if (flipRc != 0) {
            if (errno == EBUSY) {
                // Drop this flip. Keep the previous buffer as active
                // so the next iteration's page flip targets the
                // correct slot for the double-buffer rotation.
                //
                // Rate-limited diagnostic: EBUSY means the last flip
                // for this CRTC has not landed yet. Visible as a
                // stutter on the affected display. Counts accumulate
                // per CRTC so cross-display correlation is possible.
                static int64_t sLastEbusyLogMs = 0;
                static uint32_t sEbusyCount[8] = {0};
                if (i < 8) sEbusyCount[i]++;
                int64_t nowMs = systemTime(SYSTEM_TIME_MONOTONIC) / 1000000LL;
                if (nowMs - sLastEbusyLogMs >= 500) {
                    sLastEbusyLogMs = nowMs;
                    ALOGW("NanoMenu DRM flip EBUSY: display=%zu primary=%d "
                          "flipCount=%d ebusy=[%u/%u/%u/%u]",
                          i, (int)(isPrimary ? 1 : 0), sFlipCount,
                          sEbusyCount[0], sEbusyCount[1],
                          sEbusyCount[2], sEbusyCount[3]);
                }
                // Self-heal a DEAD display. A transient EBUSY (cross-CRTC
                // vblank drift) clears within a frame or two; ~90
                // consecutive EBUSYs (about 1.5 s) means the CRTC's
                // primary plane is gone - something committed over us
                // (a framework overlay window through the hardware
                // composer, e.g. the old volume indicator) and disabled
                // the plane on dismiss, and a plane-less CRTC EBUSYs
                // every legacy page flip forever. One synchronous
                // SETCRTC re-attaches the plane; the 13-32 ms it costs
                // is irrelevant on a display that has shown nothing for
                // 1.5 s. Rate-limited per display so a genuinely wedged
                // driver cannot turn this into a modeset storm.
                if (i < 8) {
                    sEbusyStreak[i]++;
                    if (sEbusyStreak[i] >= 90 &&
                        nowMs - sEbusyRecoverMs[i] >= 2000) {
                        sEbusyRecoverMs[i] = nowMs;
                        sEbusyStreak[i] = 0;
                        struct drm_mode_crtc rec = {};
                        rec.crtc_id = d.crtcId;
                        rec.fb_id = targetFbId;
                        rec.set_connectors_ptr = (uint64_t)(uintptr_t)&d.connId;
                        rec.count_connectors = 1;
                        rec.mode = d.mode;
                        rec.mode_valid = 1;
                        int rrc = ioctl(sDrmFd, DRM_IOCTL_MODE_SETCRTC, &rec);
                        ALOGW("NanoMenu DRM: display=%zu EBUSY-dead, "
                              "SETCRTC recover fb %u -> %s",
                              i, targetFbId, rrc == 0 ? "OK" : strerror(errno));
                    }
                }
                continue;
            }
            struct drm_mode_crtc crtc = {};
            crtc.crtc_id = d.crtcId;
            crtc.fb_id = targetFbId;
            crtc.set_connectors_ptr = (uint64_t)(uintptr_t)&d.connId;
            crtc.count_connectors = 1;
            crtc.mode = d.mode;
            crtc.mode_valid = 1;
            if (ioctl(sDrmFd, DRM_IOCTL_MODE_SETCRTC, &crtc) != 0) {
                // Neither the flip nor the mode set was taken: the screen stays as it was, or black.
                const int err = errno;
                static int64_t sRefusedLogMs = 0;
                const int64_t atMs = systemTime(SYSTEM_TIME_MONOTONIC) / 1000000LL;
                if (atMs - sRefusedLogMs >= 1000) {
                    sRefusedLogMs = atMs;
                    ALOGW("NanoMenu DRM: display=%zu fb %u refused by the flip and by SETCRTC: %s",
                          i, targetFbId, strerror(err));
                }
            }
        }
        // Track activeBuffer only when we used a dumb buffer; PRIME path
        // doesn't have alternating buffers (the AHB IS the framebuffer).
        if (!primePath) d.activeBuffer = bufIdx;
    }

    int64_t tCopy = verbose ? (systemTime(SYSTEM_TIME_MONOTONIC) / 1000LL) : 0;

    // Unlock AHBs only if we locked them (legacy blit path).
    if (!primeActive && primaryPtr) {
        AHardwareBuffer_unlock(prim.ahb, nullptr);
    }
    if (secondaryPtr) {
        AHardwareBuffer_unlock(sec.ahb, nullptr);
    }

    {
        int64_t tEnd = systemTime(SYSTEM_TIME_MONOTONIC) / 1000LL;
        int64_t tot = tEnd - t0;
        // Rate-limit slow-flip logging to once per second so a burst
        // does not flood logcat. Periodic samples always emit.
        static int64_t sLastSlowLogMs = 0;
        // Derived from tEnd (already microseconds) instead of a second
        // systemTime() read: this ran on every flip purely to rate-limit a
        // log line, and the two reads are the same instant for that purpose.
        int64_t nowMs = tEnd / 1000LL;
        bool logSlow = (tot > 10000) &&
                       (nowMs - sLastSlowLogMs >= 1000);
        if (periodic || logSlow) {
            if (logSlow) sLastSlowLogMs = nowMs;
            ALOGW("NanoMenu AHB flip #%d slot=%d sync=%s: wait=%lldus "
                  "lock=%lldus blit+flip=%lldus unlock=%lldus "
                  "total=%lldus displays=%zu primary=%d sec=%d",
                  sFlipCount, idx, fenceUsed ? "fence" : "glFinish",
                  tFinish - t0, tLock - tFinish,
                  tCopy - tLock, tEnd - tCopy, tot,
                  sDrmDisplays.size(), sDrmPrimaryIdx,
                  haveSecondary ? 1 : 0);
        }
    }
    sFlipCount++;
}

// Legacy single-buffered path. Preserves XMB behavior and default QR flow
// (triple_buffer=0). Flips slot 0, which is exactly what every non-ring
// caller was doing before the ring landed.
void drmFlipAll() {
    drmFlipRingSlot(0);
}

// ---------------------------------------------------------------------------
// Vsync / page flip drain
// ---------------------------------------------------------------------------

// Drain all pending page-flip completion events from the DRM fd. Called
// once per render iteration AFTER the page flips have been submitted --
// blocks until every submitted flip has latched, giving us vsync-accurate
// pacing on both video-mode and command-mode panels.
//
// Replaces DRM_IOCTL_WAIT_VBLANK on panels where the kernel doesn't
// generate periodic vblank interrupts (RK3576 DSI command-mode). Works
// uniformly on all DRM drivers because every DRM driver that implements
// page flipping also implements the flip-complete event.
//
// Uses poll() with a 100 ms timeout per event so a dropped/missing event
// (driver bug) doesn't wedge the render thread forever. If an event is
// lost we log once and give the pending flips up (drmGiveUpPendingFlips).
bool drmAnyCrtcPending() {
    for (int i = 0; i < sCrtcTrackCount; i++) {
        if (sCrtcPending[i] > 0) return true;
    }
    return false;
}

void drmDrainPageFlipEvents() {
    if (sDrmFd < 0) return;
    if (sPendingFlipEvents <= 0 && !drmAnyCrtcPending()) return;
    char buf[4096];
    static int64_t sLastTimeoutLogMs = 0;
    // Per-CRTC arrival tracking for slow-drain diagnostics. On multi-CRTC
    // setups we want to know WHICH display's flip event is arriving late.
    const int64_t drainT0 = systemTime(SYSTEM_TIME_MONOTONIC) / 1000LL;
    int64_t crtcArrivalUs[4] = {-1, -1, -1, -1};
    uint32_t crtcIds[4] = {0, 0, 0, 0};
    int numCrtcs = 0;
    // Loop until every CRTC we submitted to has received its event. The
    // per-CRTC gate is authoritative -- the global counter exists only for
    // legacy single-CRTC pacing. On multi-CRTC setups stale events can
    // decrement the global without matching any tracked CRTC, so waiting
    // on per-CRTC ensures we don't return until the flips we actually
    // submitted have all landed.
    while (sPendingFlipEvents > 0 || drmAnyCrtcPending()) {
        struct pollfd pfd = {};
        pfd.fd = sDrmFd;
        pfd.events = POLLIN;
        int pr = poll(&pfd, 1, 100);
        if (pr < 0) {
            if (errno == EINTR) continue;
            // fd broken -- abandon the drain so we don't spin
            drmGiveUpPendingFlips();
            return;
        }
        if (pr == 0) {
            // Timeout. Rate-limit the log to once per second so a panel
            // that never posts events doesn't flood logcat.
            int64_t nowMs = systemTime(SYSTEM_TIME_MONOTONIC) / 1000000LL;
            if (nowMs - sLastTimeoutLogMs >= 1000) {
                sLastTimeoutLogMs = nowMs;
                ALOGW("NanoMenu: page-flip event drain timeout, "
                      "pending=%d -- resyncing",
                      sPendingFlipEvents);
            }
            // Reset so we don't accumulate stale debt.
            drmGiveUpPendingFlips();
            return;
        }
        ssize_t n = read(sDrmFd, buf, sizeof(buf));
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            drmGiveUpPendingFlips();
            return;
        }
        // Walk the event records. Each one starts with a drm_event header
        // (type + length). Events of type DRM_EVENT_FLIP_COMPLETE match
        // the flips we just issued; other event types (rare) are ignored.
        char* p = buf;
        char* end = buf + n;
        while (p + sizeof(struct drm_event) <= end) {
            struct drm_event* ev = (struct drm_event*)p;
            if (ev->length == 0 || p + ev->length > end) break;
            if (ev->type == DRM_EVENT_FLIP_COMPLETE &&
                sPendingFlipEvents > 0 && !drmFlipEventGivenUp(ev)) {
                sPendingFlipEvents--;
                // Decrement per-CRTC pending count for this specific
                // CRTC so the next iteration's submit for the same CRTC
                // will only proceed when its previous flip has landed.
                if (ev->length >= sizeof(struct drm_event_vblank)) {
                    struct drm_event_vblank* vb =
                            (struct drm_event_vblank*)p;
                    int slot = drmCrtcSlot(vb->crtc_id);
                    if (slot >= 0 && sCrtcPending[slot] > 0) {
                        sCrtcPending[slot]--;
                    }
                    {
                        static int sSeqLog = 0;
                        if (sSeqLog < 40) {
                            ALOGW("NanoMenu flipdone: crtc=%u seq=%u tv=%u.%06u",
                                  vb->crtc_id, vb->sequence,
                                  vb->tv_sec, vb->tv_usec);
                            sSeqLog++;
                        }
                    }
                    // Capture per-CRTC arrival time for the slow-drain log.
                    if (numCrtcs < 4) {
                        int64_t arrivalUs =
                                systemTime(SYSTEM_TIME_MONOTONIC) / 1000LL -
                                drainT0;
                        crtcIds[numCrtcs] = vb->crtc_id;
                        crtcArrivalUs[numCrtcs] = arrivalUs;
                        numCrtcs++;
                    }
                }
            }
            p += ev->length;
        }
    }
    // If the drain was slow, log per-CRTC arrivals so we can tell which
    // display is dragging. Rate-limited to once per second.
    const int64_t drainTotalUs =
            systemTime(SYSTEM_TIME_MONOTONIC) / 1000LL - drainT0;
    if (drainTotalUs > 15000 && numCrtcs > 1) {
        static int64_t sLastSlowDrainMs = 0;
        int64_t nowMs = systemTime(SYSTEM_TIME_MONOTONIC) / 1000000LL;
        if (nowMs - sLastSlowDrainMs >= 1000) {
            sLastSlowDrainMs = nowMs;
            ALOGW("NanoMenu slow drain: total=%lldus "
                  "crtc[0]=%u@%lldus crtc[1]=%u@%lldus",
                  (long long)drainTotalUs,
                  crtcIds[0], (long long)crtcArrivalUs[0],
                  crtcIds[1], (long long)crtcArrivalUs[1]);
        }
    }
}

// ---------------------------------------------------------------------------
// Frame helpers
// ---------------------------------------------------------------------------

// Helper: bind AHB FBO before rendering a frame (no-op if DRM inactive).
// Use this INSTEAD of glViewport at the start of ad-hoc render blocks
// (quick resume screens, loading screens, libretro overlays).
// Push GL framebuffer to DRM dumb buffers.
// Optimized for 60fps: GL_BGRA readback + NEON copy + double-buffered page flip.
void drmPushFrame(uint32_t glWidth, uint32_t glHeight) {
    if (!sDrmActive || sDrmDisplays.empty()) return;

    static int sPushCount = 0;
    static bool sBgraSupported = true; // try BGRA first, fall back to RGBA
    bool verbose = (sPushCount < 3);

    int64_t tStart = verbose ? (systemTime(SYSTEM_TIME_MONOTONIC) / 1000LL) : 0;
    if (verbose) glFinish();
    int64_t tFinish = verbose ? (systemTime(SYSTEM_TIME_MONOTONIC) / 1000LL) : 0;

    // Determine target buffer for first display; we'll reuse the readback for both
    DrmDisplay& d0 = sDrmDisplays[0];
    int targetIdx = 1 - d0.activeBuffer;
    uint8_t* dst0 = (uint8_t*)d0.buffers[targetIdx].mapped;
    uint32_t dstStride0 = d0.buffers[targetIdx].pitch;

    // glReadPixels directly into the DRM mmap'd buffer (avoids intermediate copy).
    // Use GL_BGRA_EXT if supported -- matches DRM's XRGB8888 natively (no swap needed).
    // GL reads bottom-up; we'll flip with a vertical y-inversion via pitch trick below.
    // Actually glReadPixels doesn't support negative stride, so read into linear buf,
    // then flip+copy to DRM. But we can read directly into the DRM buffer if we're OK
    // with upside-down output, OR read upside-down and flip during blit to display 2.
    //
    // Simplest fast path: read into a reusable static scratch buffer, then memcpy rows
    // in reverse order into each DRM buffer. This is ~1.2MB read + 2x1.2MB memcpy.
    static std::vector<uint8_t> scratch;
    size_t pixelBytes = glWidth * glHeight * 4;
    if (scratch.size() != pixelBytes) scratch.resize(pixelBytes);

    GLenum fmt = sBgraSupported ? GL_BGRA_EXT : GL_RGBA;
    glReadPixels(0, 0, glWidth, glHeight, fmt, GL_UNSIGNED_BYTE, scratch.data());
    if (glGetError() != GL_NO_ERROR && sBgraSupported) {
        // Fall back to RGBA if BGRA not supported
        sBgraSupported = false;
        glReadPixels(0, 0, glWidth, glHeight, GL_RGBA, GL_UNSIGNED_BYTE, scratch.data());
    }

    int64_t tReadback = verbose ? (systemTime(SYSTEM_TIME_MONOTONIC) / 1000LL) : 0;

    // Row-by-row flipped copy into each display's inactive buffer.
    uint32_t rowBytes = glWidth * 4;
    for (auto& d : sDrmDisplays) {
        int idx = 1 - d.activeBuffer;
        DrmBuffer& buf = d.buffers[idx];
        uint8_t* dst = (uint8_t*)buf.mapped;
        uint32_t copyH = std::min(glHeight, d.h);
        uint32_t copyRowBytes = std::min(rowBytes, buf.pitch);

        if (sBgraSupported) {
            // Direct row copy (BGRA matches XRGB8888)
            for (uint32_t y = 0; y < copyH; y++) {
                uint8_t* srcRow = scratch.data() + (glHeight - 1 - y) * rowBytes;
                memcpy(dst + y * buf.pitch, srcRow, copyRowBytes);
            }
        } else {
            // RGBA -> BGRA swap via manual loop
            for (uint32_t y = 0; y < copyH; y++) {
                uint32_t* srcRow = (uint32_t*)(scratch.data() + (glHeight - 1 - y) * rowBytes);
                uint32_t* dstRow = (uint32_t*)(dst + y * buf.pitch);
                uint32_t cw = std::min(glWidth, d.w);
                for (uint32_t x = 0; x < cw; x++) {
                    uint32_t rgba = srcRow[x];
                    dstRow[x] = 0xFF000000 |
                                ((rgba >> 16) & 0xFF) |          // R -> B
                                ((rgba & 0xFF00)) |              // G
                                ((rgba & 0xFF) << 16);           // B -> R
                }
            }
        }
    }

    int64_t tCopy = verbose ? (systemTime(SYSTEM_TIME_MONOTONIC) / 1000LL) : 0;

    // The platform's frame hook (sDrmPlatformFrameHook; never set by the firmware), as in
    // drmFlipRingSlot: the last legacy flip was queued a frame ago, and a blocking property commit
    // the hook makes waits for it.
    if (sDrmPlatformFrameHook) sDrmPlatformFrameHook();

    // Page flip each display
    for (auto& d : sDrmDisplays) {
        int idx = 1 - d.activeBuffer;
        struct drm_mode_crtc_page_flip flip = {};
        flip.crtc_id = d.crtcId;
        flip.fb_id = d.buffers[idx].fbId;
        flip.flags = 0;
        if (ioctl(sDrmFd, DRM_IOCTL_MODE_PAGE_FLIP, &flip) != 0) {
            // Fallback to setCrtc
            struct drm_mode_crtc crtc = {};
            crtc.crtc_id = d.crtcId;
            crtc.fb_id = d.buffers[idx].fbId;
            crtc.set_connectors_ptr = (uint64_t)(uintptr_t)&d.connId;
            crtc.count_connectors = 1;
            crtc.mode = d.mode;
            crtc.mode_valid = 1;
            ioctl(sDrmFd, DRM_IOCTL_MODE_SETCRTC, &crtc);
        }
        d.activeBuffer = idx;
    }

    if (verbose) {
        int64_t tEnd = systemTime(SYSTEM_TIME_MONOTONIC) / 1000LL;
        ALOGW("NanoMenu DRM push #%d: bgra=%d glFinish=%lldus readback=%lldus copy=%lldus flip=%lldus total=%lldus",
              sPushCount, sBgraSupported ? 1 : 0,
              tFinish - tStart, tReadback - tFinish, tCopy - tReadback, tEnd - tCopy, tEnd - tStart);
    }
    (void)dst0; (void)dstStride0;
    sPushCount++;
}

// ---------------------------------------------------------------------------
// Teardown
// ---------------------------------------------------------------------------

// Stop DRM direct rendering (HWC has taken over)
void drmStop() {
    if (!sDrmActive) return;
    // The platform's stop hook (NanoMenuDrm.h; never set by the firmware): what it lit on sDrmFd goes
    // before the rings and the card do.
    if (sDrmPlatformStopHook) sDrmPlatformStopHook();
    sDrmActive = false;
    // GammaOS: release the SurfaceFlinger composition gate now that HWC
    // owns the display again. Mirrors the set at drmEarlySplash().
    property_set("sys.gammaos.nano.drm_active", "0");
    sDrmZeroCopy = false;
    sDrmRingPending = false;
    // Reset GL rotation to identity for the SF EGL path. SurfaceFlinger applies the
    // port 1 panel's physical orientation itself, so drop the DRM-only fold too.
    sDrmPrimaryTurned = sDrmSecondaryTurned = false;
    for (TurnScratch* s : { &sTurnPrimary, &sTurnSecondary }) {
        if (s->fbo) glDeleteFramebuffers(1, &s->fbo);
        if (s->tex) glDeleteTextures(1, &s->tex);
        s->fbo = s->tex = 0; s->w = s->h = 0;
    }
    if (sTurnProg) { glDeleteProgram(sTurnProg); sTurnProg = 0; }
    sDrmGlRotation = false;
    sDrmRotMat[0] = 1.0f; sDrmRotMat[1] = 0.0f;
    sDrmRotMat[2] = 0.0f; sDrmRotMat[3] = 1.0f;
    ALOGW("NanoMenu DRM splash: stopping direct rendering, HWC has taken over");

    // Rebind default framebuffer before destroying FBOs
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    // Release all ring slots. sAhbTarget / sAhbTargetSecondary are refs to
    // slot 0 so they tear down with the ring. The EGLDisplay is retrieved
    // once and reused for every slot's eglDestroyImageKHR.
    EGLDisplay eglDpy = eglGetCurrentDisplay();
    for (int i = 0; i < AHB_RING_DEPTH; i++) {
        drmReleaseTarget(eglDpy, sAhbRingPrimary[i]);
        drmReleaseTarget(eglDpy, sAhbRingSecondary[i]);
        // Release any lingering EGL fence for this slot. These normally
        // get destroyed when drmFlipRingSlot consumes them, but a
        // pending fence can outlive the loop if QR was interrupted
        // mid-render.
        if (sAhbRingSyncPrimary[i] != EGL_NO_SYNC_KHR &&
            sEglDestroySyncKHR && sRingEglDpy != EGL_NO_DISPLAY) {
            sEglDestroySyncKHR(sRingEglDpy, sAhbRingSyncPrimary[i]);
        }
        sAhbRingSyncPrimary[i] = EGL_NO_SYNC_KHR;
    }
    // Reset ring cursors so a subsequent drmSetupZeroCopy starts fresh.
    sRingRenderIdx = 0;
    sRingPresentIdx = 0;
    sRingPrimedCount = 0;
    sRingEglDpy = EGL_NO_DISPLAY;
    // Drain any outstanding page flip events before handing the DRM fd
    // back (or closing it). Otherwise the kernel holds buffers hostage
    // and the next CRTC user (SurfaceFlinger on restart, for instance)
    // gets stuck because its first commit is blocked on our unconsumed
    // flip. 50 ms is plenty -- events arrive at panel refresh rate.
    drmDrainPageFlipEvents();
    sPendingFlipEvents = 0;
    for (int i = 0; i < sCrtcTrackCount; i++) sCrtcPending[i] = 0;

    for (auto& d : sDrmDisplays) {
        for (int i = 0; i < 2; i++) {
            DrmBuffer& buf = d.buffers[i];
            if (buf.mapped) { munmap(buf.mapped, buf.size); buf.mapped = nullptr; }
        }
    }
    sDrmDisplays.clear();
    if (sDrmFd >= 0) {
        ioctl(sDrmFd, DRM_IOCTL_DROP_MASTER, 0);
        close(sDrmFd);
        sDrmFd = -1;
    }
}

// Take the panel back for a home that PARKED in-process while a child
// session ran. drmStop() dropped master, freed the AHB ring and closed the
// fd; the child has since exited and released its own master. Re-open card0
// and become master (retrying while the old master's fd is still being
// reaped), re-enumerate the CRTCs with the splash
// modeset, rebuild the zero-copy ring on the SAME EGL context, and put back
// the install matrix drmStop() reset. Returns false when the panel could not
// be reclaimed; the caller then falls back to a fresh home process.
static float sParkRot[4] = {1.0f, 0.0f, 0.0f, 1.0f};
static bool  sParkGlRot = false, sParkYFlip = false, sParkSaved = false;

void drmRememberInstallMatrix() {
    for (int i = 0; i < 4; i++) sParkRot[i] = sDrmRotMat[i];
    sParkGlRot = sDrmGlRotation;
    sParkYFlip = sDrmYFlipForPrime;
    sParkSaved = true;
}

bool drmReacquireForHome(EGLDisplay eglDpy, int timeoutMs) {
    // The matrix initShaders() computed (rotation + user flips + the PRIME
    // Y-flip drmSetupZeroCopy() folded in) is what this context draws with.
    // drmStop() resets it to identity, so the caller records it with
    // drmRememberInstallMatrix() BEFORE stopping and it is put back after the
    // re-setup. sDrmYFlipForPrime stays true so the flip is not applied twice.
    if (!sParkSaved) {
        ALOGE("NanoMenu DRM: drmReacquireForHome without drmRememberInstallMatrix");
        return false;
    }
    float rot[4] = { sParkRot[0], sParkRot[1], sParkRot[2], sParkRot[3] };
    const bool glRot = sParkGlRot;
    const bool yFlip = sParkYFlip;
    const int64_t t0 = systemTime(SYSTEM_TIME_MONOTONIC) / 1000000LL;
    int fd = -1;
    for (;;) {
        fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
        if (fd >= 0) {
            if (ioctl(fd, DRM_IOCTL_SET_MASTER, 0) == 0) break;
            close(fd);
            fd = -1;
        }
        if (systemTime(SYSTEM_TIME_MONOTONIC) / 1000000LL - t0 > timeoutMs) {
            ALOGE("NanoMenu DRM: could not take master back within %d ms", timeoutMs);
            return false;
        }
        usleep(20000);
    }
    sDrmRotMat[0] = rot[0]; sDrmRotMat[1] = rot[1]; sDrmRotMat[2] = rot[2]; sDrmRotMat[3] = rot[3];
    sDrmGlRotation = glRot;
    sDrmYFlipForPrime = yFlip;
    drmEarlySplash(fd);
    if (!sDrmActive) {
        ALOGE("NanoMenu DRM: re-splash found no displays after the child session");
        return false;
    }
    drmSetupZeroCopy(eglDpy);
    // drmSetupZeroCopy only touches the matrix when it applies the PRIME flip
    // for the first time; restore explicitly in case anything reset it.
    sDrmRotMat[0] = rot[0]; sDrmRotMat[1] = rot[1]; sDrmRotMat[2] = rot[2]; sDrmRotMat[3] = rot[3];
    sDrmGlRotation = glRot;
    sDrmYFlipForPrime = yFlip;
    drmSuspendMarkSeen();
    ALOGW("NanoMenu DRM: master re-acquired for the parked home in %lld ms (zc=%d rot=[%g %g %g %g] glRot=%d yFlip=%d)",
          (long long)(systemTime(SYSTEM_TIME_MONOTONIC) / 1000000LL - t0), sDrmZeroCopy ? 1 : 0,
          sDrmRotMat[0], sDrmRotMat[1], sDrmRotMat[2], sDrmRotMat[3], sDrmGlRotation ? 1 : 0, sDrmYFlipForPrime ? 1 : 0);
    return true;
}

// Re-commit the DRM output state after a kernel suspend/resume cycle.
//
// Suspend runs vop2_crtc_atomic_disable on every CRTC; resume re-enables the
// CRTCs with their mode but with NO planes attached (verified on RG DS via
// /sys/kernel/debug/dri/0/summary: both VPs ACTIVE, zero window sections).
// A CRTC without a primary-plane framebuffer makes every subsequent legacy
// DRM_IOCTL_MODE_PAGE_FLIP return EBUSY, and the flip path deliberately
// DROPS EBUSY flips (re-routing them into a synchronous SETCRTC caused
// 13-32 ms stalls on normal microhitch frames, see the 2026-04-13 note in
// drmFlipRingSlot), so nothing ever re-attaches a plane: backlight on,
// panels black, endless "DRM flip EBUSY" log storm.
//
// Called once at the wake point (the render thread, which owns all flip
// state), with the backlight still off so the modeset is invisible:
//  1. Defensive SET_MASTER (no-op when we already are).
//  2. Discard stale page-flip events non-blocking. The pre-sleep flip's
//     event may have been lost across suspend, so the blocking drain
//     (100 ms/event) is wrong here.
//  3. Zero the flip bookkeeping. A lost event otherwise leaves
//     sCrtcPending > 0 and the pre-submit gate skips that CRTC forever.
//  4. Reset the AHB ring cursors; both ring consumers re-prime cleanly.
//  5. Full SETCRTC per display with the same fb the flip path would use
//     (PRIME ring slot 0, or the dumb buffer on the legacy blit path),
//     with the atomic ALLOW_MODESET fallback for SDE-class drivers.
//
// Each process recommits its own master after its own sleep block.
static long drmReadSuspendStat(const char* path) {
    FILE* f = fopen(path, "r");
    if (!f) return -1;
    long v = -1;
    if (fscanf(f, "%ld", &v) != 1) v = -1;
    fclose(f);
    return v;
}
static long drmReadSuspendCount() {
    const long slept = drmReadSuspendStat("/sys/power/suspend_stats/success");
    if (slept < 0) return -1;
    // One given up half way too, where the platform says so (NanoPlatform.h).
    static const bool givenUp = nanoplat::get().power->countsGivenUpSuspends();
    const long failed = givenUp ? drmReadSuspendStat("/sys/power/suspend_stats/fail") : 0;
    return slept + (failed > 0 ? failed : 0);
}
static long sSuspendSeen = -1;
static int64_t sSuspendCheckUs = 0;

bool drmSuspendCycleDetected() {
    const int64_t now = systemTime(SYSTEM_TIME_MONOTONIC) / 1000LL;
    if (now - sSuspendCheckUs < 500000) return false;
    sSuspendCheckUs = now;
    const long c = drmReadSuspendCount();
    if (c < 0) return false;
    if (sSuspendSeen < 0) { sSuspendSeen = c; return false; }
    if (c == sSuspendSeen) return false;
    sSuspendSeen = c;
    return true;
}

void drmSuspendMarkSeen() {
    const long c = drmReadSuspendCount();
    if (c >= 0) sSuspendSeen = c;
    sSuspendCheckUs = systemTime(SYSTEM_TIME_MONOTONIC) / 1000LL;
}

void drmResumeRecommit() {
    if (sDrmFd < 0 || !sDrmActive || sDrmDisplays.empty()) return;

    ioctl(sDrmFd, DRM_IOCTL_SET_MASTER, 0);

    // Discard whatever flip events accumulated across the suspend without
    // blocking the wake path.
    for (;;) {
        struct pollfd pfd = { sDrmFd, POLLIN, 0 };
        if (poll(&pfd, 1, 0) <= 0 || !(pfd.revents & POLLIN)) break;
        char buf[4096];
        if (read(sDrmFd, buf, sizeof(buf)) <= 0) break;
    }
    drmGiveUpPendingFlips();
    sRingRenderIdx = 0;
    sRingPresentIdx = 0;
    sRingPrimedCount = 0;

    for (size_t i = 0; i < sDrmDisplays.size(); i++) {
        auto& d = sDrmDisplays[i];
        const bool isPrimary = ((int)i == sDrmPrimaryIdx);
        // Same source routing as drmFlipRingSlot: primary CRTC scans the
        // primary AHB, every other CRTC the secondary AHB (primary as the
        // mirror fallback), dumb buffer when PRIME import is unavailable.
        uint32_t fbId = 0;
        if (sDrmZeroCopy) {
            if (!isPrimary && sAhbRingSecondary[0].drmFbId != 0)
                fbId = sAhbRingSecondary[0].drmFbId;
            else
                fbId = sAhbRingPrimary[0].drmFbId;
        }
        if (fbId == 0) fbId = d.buffers[d.activeBuffer].fbId;

        struct drm_mode_crtc crtc = {};
        crtc.crtc_id = d.crtcId;
        crtc.fb_id = fbId;
        crtc.set_connectors_ptr = (uint64_t)(uintptr_t)&d.connId;
        crtc.count_connectors = 1;
        crtc.mode = d.mode;
        crtc.mode_valid = 1;
        int rc = ioctl(sDrmFd, DRM_IOCTL_MODE_SETCRTC, &crtc);
        if (rc != 0 && errno == EINVAL) {
            rc = drmAtomicModesetFallback(sDrmFd, d.crtcId, d.connId, d.mode,
                                          fbId, d.w, d.h);
        }
        ALOGW("NanoMenu DRM resume recommit: crtc %u conn %u fb %u -> %s",
              d.crtcId, d.connId, fbId, rc == 0 ? "OK" : strerror(errno));
    }
}

} // namespace android
