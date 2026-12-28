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

// The Linux display's Kms (Display.h), bound to NanoMenuDrm.cpp's KMS code (NanoMenuDrm.h), which
// the Linux build compiles over the GBM back end (B.5). Every call is on the render thread with
// Nano's EGL context current, as drmStop() and drmReacquireForHome() need. The platform output
// switch (sDrmPlatformOutput, sDrmOutputConnector, sDrmOutputModePick; DISP-OUT) is set here only:
// the firmware never sets it, so Android's splash is as before. So are DISPLAY-2's panel refresh
// pick (sDrmPanelModePick, only while a lock is asked for) and frame hook (sDrmPlatformFrameHook).
//
// Not in the platform's tests (NanoMenuDrm.h needs the EGL, GLES and libdrm headers): CI compiles it
// with Nano's Linux program, and only a device runs it.

#define LOG_TAG "ThimsyDisplay"

#include "Display.h"
#include "BootPicture.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <vector>

#include <cutils/properties.h>
#include <log/log.h>

#include "NanoCanvasTurn.h"  // canvasturn::turnedFirst: the home turn in the rebuilt matrix
#include "NanoMenuDrm.h"
#include "platform/linux/MonitorModes.h"

namespace nanolinux {
namespace display {

namespace {

int sysIoctl(int fd, unsigned long request, void* arg) { return ::ioctl(fd, request, arg); }

// The refresh lock (S-25b; lockRefresh): the rate in Hz, 0 for none. Render thread only, as every
// splash and take-back that reads it.
uint32_t sLockedHz = 0;

std::vector<OutputMode> outputModes(const struct drm_mode_modeinfo* modes, int count) {
    std::vector<OutputMode> list;
    for (int i = 0; i < count; i++) {
        OutputMode m;
        m.width = modes[i].hdisplay;
        m.height = modes[i].vdisplay;
        m.refreshHz = modes[i].vrefresh;
        m.preferred = (modes[i].type & DRM_MODE_TYPE_PREFERRED) != 0;
        m.interlaced = (modes[i].flags & (DRM_MODE_FLAG_INTERLACE | DRM_MODE_FLAG_DBLSCAN)) != 0;
        list.push_back(m);
    }
    return list;
}

// sDrmPanelModePick (NanoMenuDrm.h; S-25b): a panel's mode of the same size at the locked rate, when
// its connector lists one. Set only while a lock is asked for.
int pickPanelFromModeinfo(const struct drm_mode_modeinfo* modes, int count, const struct drm_mode_modeinfo* current) {
    if (sLockedHz == 0 || current == nullptr) return -1;
    const std::vector<OutputMode> list = outputModes(modes, count);
    const int pick = pickLockedMode(list, current->hdisplay, current->vdisplay, sLockedHz);
    if (pick < 0) {
        ALOGI("refresh lock: the panel lists no %ux%u mode at %u Hz; it stays at %u Hz", current->hdisplay,
              current->vdisplay, sLockedHz, current->vrefresh);
    }
    return pick;
}

// sDrmOutputModePick (NanoMenuDrm.h): the platform's pick from the output connector's modes
// (pickOutputMode, Display.h), then the same size at the locked rate when the lock asks for one and
// the connector lists it (S-25b), when the monitor holds no mode (MonitorModes.h: none listed).
// The connector the splash lights (useOutput's name): the held mode's monitor.
std::string sOutputName;

int pickFromModeinfo(const struct drm_mode_modeinfo* modes, int count) {
    const std::vector<OutputMode> list = outputModes(modes, count);
    // The monitor's held mode (MONITOR-MODES, CU-W40-D7-2): a trial, the stored mode or nano-144's
    // Auto; it replaces CU-DISP-OUT-4's cap. The refresh lock doesn't move it.
    std::vector<nanolinux::monitormodes::DrmMode> drm;
    for (int i = 0; i < count; i++) {
        nanolinux::monitormodes::DrmMode d;
        d.width = modes[i].hdisplay;
        d.height = modes[i].vdisplay;
        d.vrefresh = modes[i].vrefresh;
        d.clockKhz = modes[i].clock;
        d.htotal = modes[i].htotal;
        d.vtotal = modes[i].vtotal;
        d.preferred = (modes[i].type & DRM_MODE_TYPE_PREFERRED) != 0;
        d.interlaced = (modes[i].flags & (DRM_MODE_FLAG_INTERLACE | DRM_MODE_FLAG_DBLSCAN)) != 0;
        drm.push_back(d);
    }
    const int held = nanolinux::monitormodes::output().pick(sOutputName, drm);
    if (held >= 0) {
        ALOGI("output mode: %ux%u@%u, the held mode, of %d", list[(size_t)held].width, list[(size_t)held].height,
              list[(size_t)held].refreshHz, count);
        return held;
    }
    int pick = pickOutputMode(list);
    if (pick >= 0 && sLockedHz != 0) {
        const int locked = pickLockedMode(list, list[(size_t)pick].width, list[(size_t)pick].height, sLockedHz);
        if (locked >= 0) pick = locked;
    }
    if (pick >= 0) {
        ALOGI("output mode: %ux%u@%u%s of %d", list[(size_t)pick].width, list[(size_t)pick].height,
              list[(size_t)pick].refreshHz, list[(size_t)pick].preferred ? " (preferred)" : "", count);
    } else {
        ALOGW("output mode: none of %d fits %ux%u; the preferred one", count, kMaxOutputWidth, kMaxOutputHeight);
    }
    return pick;
}

// The boot screen's picture (BootPicture.h), one per process as the splash is.
BootPicture& bootPicture() {
    static BootPicture picture;
    return picture;
}

nanoboot::Surface surfaceOf(const android::DrmBuffer& buffer, uint32_t w, uint32_t h) {
    nanoboot::Surface s;
    s.pixels = buffer.mapped;
    s.w = (int)w;
    s.h = (int)h;
    s.pitch = buffer.pitch;
    return s;
}

// The picture a launch left (Kms::expectPicture), and the planes it was found on over Nano's own.
bool sPictureLeft = false;
std::vector<LeftPlane> sPictureOver;

// sDrmPlatformSplashPaint (NanoMenuDrm.h).
void paintSplash(int fd, uint32_t crtcId, uint32_t connId, const android::DrmBuffer& buffer, uint32_t w, uint32_t h) {
    std::vector<LeftPlane> over = planesOver(fd, crtcId, sysIoctl);
    if (!sPictureLeft) {
        if (!over.empty()) ALOGW("%zu planes of an earlier program's are on CRTC %u: turned off", over.size(), crtcId);
        planesOff(fd, &over, sysIoctl);
    } else {
        // The one on the CRTC's own plane is replaced by the mode set: Nano's first buffer shows it on.
        const bool copied = copyPicture(fd, crtcId, buffer.mapped, w, h, buffer.pitch, sysIoctl);
        ALOGI("the launch left a picture: %s, %zu planes over it", copied ? "copied" : "none to copy", over.size());
    }
    sPictureOver.insert(sPictureOver.end(), over.begin(), over.end());   // those that refused with them
    bootPicture().paint(fd, connId, android::sDrmOutputConnector != 0 && connId == android::sDrmOutputConnector,
                        surfaceOf(buffer, w, h));
}

// sDrmPlatformLeavePictureHook: "Starting..." stays up while the program Nano starts gets to its first
// frame. The descriptor is duplicated because drmStop() closes sDrmFd, which would be the card's last
// until thimsy-session has its own; the copy goes with the process, as the launch is handed over.
bool leavePictureHook() {
    android::drmDrainPageFlipEvents();
    const int idx = android::sDrmPrimaryIdx;
    if (idx < 0 || idx >= (int)android::sDrmDisplays.size()) return false;
    if (!leavePicture(android::sDrmFd, android::sDrmDisplays[(size_t)idx].crtcId, sysIoctl)) return false;
    return fcntl(android::sDrmFd, F_DUPFD_CLOEXEC, 3) >= 0;
}

// The display's stop hook, and the one that was set before it: the second screen has its own
// (SecondScreenSeam.cpp, which keeps this one in turn).
void (*sStopHook)() = nullptr;
void (*sStopBefore)() = nullptr;
bool sStopChained = false;

void stopChain() {
    if (sStopHook) sStopHook();
    if (sStopBefore) sStopBefore();
}

class DrmKms : public Kms {
 public:
    DrmKms() {
        // The Linux platform names Nano's output (Display.h); the firmware never sets these.
        android::sDrmPlatformOutput = true;
        android::sDrmOutputModePick = pickFromModeinfo;
        // Two built-in panels (DUAL-PANEL): device.json names the main one and a turned mount.
        android::sDrmPanelMainPortHook = panelMainPortHook;
        android::sDrmPanelMountTurnHook = panelMountTurnHook;
        // A panel lit late in the boot window: panel_main follows it at once, not at the next
        // take-back (Display.h's publishPanelMainNow).
        android::sDrmDisplaysChangedHook = publishPanelMainNow;
        android::sDrmPlatformSplashPaint = paintSplash;
        android::sDrmPlatformLeavePictureHook = leavePictureHook;
    }

    void earlySplash(int fd) override {
        sPictureOver.clear();
        android::sDrmOutputConnector = 0;  // the panels, unless the named output is found below
        if (!output_.empty()) {
            // The connector's id is looked up on the card the splash uses, so the card is opened
            // here (as drmEarlySplash would open it) and handed over with master taken.
            if (fd < 0) {
                fd = ::open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
                if (fd >= 0) ioctl(fd, DRM_IOCTL_SET_MASTER, 0);  // try, as drmEarlySplash does
            }
            const uint32_t id = fd >= 0 ? findConnector(fd, output_, sysIoctl) : 0;
            if (id == 0) {
                ALOGW("output: no connector %s on card0; the panels", output_.c_str());
            } else {
                ALOGI("output: %s is connector %u", output_.c_str(), id);
            }
            android::sDrmOutputConnector = id;
        }
        lookedUp_ = output_;
        android::drmEarlySplash(fd);
        if (!android::sDrmActive) return;  // nothing lit: no news of a monitor (Display.cpp may try again)
        if (android::sDrmOutputConnector == 0) {
            nanolinux::monitormodes::output().panels();
        } else {
            nanolinux::monitormodes::output().lit(android::drmOnPlatformOutput());
        }
    }

    // The panel the menu is on, when two are lit (CU-DUAL-PANEL-5): the session leases it to a game.
    // Read from what the last drmEarlySplash lit, the take-back's included (drmReacquireForHome
    // runs it again); LinuxDisplay publishes it after both.
    std::string panelMain() const override {
        const int idx = android::sDrmPrimaryIdx;
        const bool valid = idx >= 0 && idx < (int)android::sDrmDisplays.size();
        return valid ? panelMainConnector(android::sDrmFd, android::sDrmDisplays[idx].connId,
                                          android::sDrmDisplays.size(), android::sDrmOutputConnector, sysIoctl)
                     : std::string();
    }

    void useOutput(const std::string& connector) override {
        output_ = connector;
        sOutputName = connector;
    }

    bool onOutput() const override { return android::drmOnPlatformOutput(); }

    // initShaders' matrix (drmBuildInstallMatrix mirrors it: the install rotation, the user flips,
    // the PRIME y-flip on a 0-degree install) with the Screen Orientation row's turn first, as
    // initShaders applies it; drmEarlySplash re-read the flips and clears them on a monitor, and
    // the display has set the rotation and the turn for what is lit.
    void rebuildMatrix() override {
        float m[4];
        android::drmBuildInstallMatrix(m, -1);
        if (!android::sDrmYFlipForPrime && android::sDrmRotationDeg == 0) {
            m[1] = -m[1];  // no PRIME ring: drmBuildInstallMatrix's y-flip is not this path's
            m[3] = -m[3];
        }
        if (android::sDrmHomeTurnDeg != 0) android::canvasturn::turnedFirst(m, android::sDrmHomeTurnDeg, m);
        for (int i = 0; i < 4; i++) android::sDrmRotMat[i] = m[i];
        android::sDrmGlRotation = !(m[0] == 1.0f && m[1] == 0.0f && m[2] == 0.0f && m[3] == 1.0f);
        ALOGI("output: GL matrix [%g %g %g %g] for rotation %d, turn %d", m[0], m[1], m[2], m[3],
              android::sDrmRotationDeg, android::sDrmHomeTurnDeg);
    }

    void finishGpu() override { glFinish(); }  // GLES2/gl2.h, through NanoMenuDrm.h

    bool active() const override { return android::sDrmActive; }

    void setRotationDeg(int deg) override { android::sDrmRotationDeg = deg; }
    void setHomeTurnDeg(int deg) override { android::sDrmHomeTurnDeg = deg; }
    void readPanelFlips(bool onPanel, int installDeg) override {
        // As drmEarlySplash: the flips correct the panel, never a monitor.
        if (onPanel) {
            android::drmReadFlipProps();
        } else {
            android::sDrmFlipH = android::sDrmFlipV = false;
        }
        // The frame is scanned out as it was drawn, its first row at the top, so it takes a y-flip at
        // every install. The shared matrix puts one in at 0 degrees only (canvasturn::installMatrix) and
        // a turned panel showed everything mirrored (the RG ARC-D's first start, CU-ARCD-1): here the
        // turned panel's is added to the flips, which every user of the matrix composes.
        if (onPanel && turnedPanelFlipsV(installDeg)) android::sDrmFlipV = !android::sDrmFlipV;
        android::sDrmSampleByMatrix = true;
    }

    std::string panelOrientation() override {
        if (android::sDrmFd < 0 || android::sDrmDisplays.empty()) return "";
        int idx = android::sDrmPrimaryIdx;
        if (idx < 0 || idx >= (int)android::sDrmDisplays.size()) idx = 0;
        return readPanelOrientation(android::sDrmFd, android::sDrmDisplays[idx].connId, sysIoctl);
    }

    void waitForFlips() override { android::drmDrainPageFlipEvents(); }

    void rememberInstallMatrix() override { android::drmRememberInstallMatrix(); }

    void stop() override { android::drmStop(); }

    bool takeBack(int timeoutMs) override {
        EGLDisplay dpy = eglGetCurrentDisplay();
        if (dpy == EGL_NO_DISPLAY) {
            ALOGE("takeBack: no current EGL display (not the render thread?)");
            return false;
        }
        // The output named now (useOutput: the one found at the splash, or another the session named
        // since, W40-D7c): looked up again on the card when it changed or was not found, as earlySplash does.
        if (output_ != lookedUp_ || (!output_.empty() && android::sDrmOutputConnector == 0)) {
            const int fd = ::open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
            const uint32_t id = output_.empty() || fd < 0 ? 0 : findConnector(fd, output_, sysIoctl);
            if (fd >= 0) ::close(fd);
            if (!output_.empty() && id == 0) ALOGW("output: no connector %s on card0; the panels", output_.c_str());
            android::sDrmOutputConnector = id;
            lookedUp_ = output_;
        }
        sPictureOver.clear();
        const bool ok = android::drmReacquireForHome(dpy, timeoutMs);
        if (ok) {
            if (android::sDrmOutputConnector != 0)
                nanolinux::monitormodes::output().lit(android::drmOnPlatformOutput());
            else
                nanolinux::monitormodes::output().panels();
        }
        return ok;
    }

    // DISPLAY-2.
    int fd() const override { return android::sDrmFd; }

    std::vector<LitCrtc> litCrtcs() const override {
        std::vector<LitCrtc> out;
        const size_t n = android::sDrmDisplays.size();
        int primary = android::sDrmPrimaryIdx;
        if (primary < 0 || primary >= (int)n) primary = 0;
        for (size_t k = 0; k < n; k++) {
            // The primary first, then the others in their order.
            const size_t i = k == 0 ? (size_t)primary : (k <= (size_t)primary ? k - 1 : k);
            const android::DrmDisplay& d = android::sDrmDisplays[i];
            LitCrtc c;
            c.crtcId = d.crtcId;
            c.panel = !(android::sDrmPlatformOutput && android::sDrmOutputConnector != 0 &&
                        d.connId == android::sDrmOutputConnector);
            out.push_back(c);
        }
        return out;
    }

    void lockRefresh(uint32_t hz) override {
        if (hz != sLockedHz) ALOGI("refresh lock: %u Hz%s", hz, hz == 0 ? " (none)" : "");
        sLockedHz = hz;
        // The panels' pick is asked for only while there is a lock: without one, no probe.
        android::sDrmPanelModePick = hz != 0 ? pickPanelFromModeinfo : nullptr;
    }

    void setFrameHook(void (*hook)()) override { android::sDrmPlatformFrameHook = hook; }

    void bootStatus(const char* key) override {
        std::vector<nanoboot::Surface> lit;  // drmTryAddDisplay paints a display's first buffer
        for (const android::DrmDisplay& d : android::sDrmDisplays) lit.push_back(surfaceOf(d.buffers[0], d.w, d.h));
        bootPicture().status(key, lit);
    }
    void bootPictureOver() override { bootPicture().finish(); }

    void expectPicture(bool left) override { sPictureLeft = left; }
    bool pictureOver() const override { return !sPictureOver.empty(); }
    bool pictureOff() override { return planesOff(android::sDrmFd, &sPictureOver, sysIoctl); }

    void setStopHook(void (*hook)()) override {
        sStopHook = hook;
        if (sStopChained) return;
        sStopChained = true;
        sStopBefore = android::sDrmPlatformStopHook;
        android::sDrmPlatformStopHook = stopChain;
    }

 private:
    std::string output_;    // useOutput's connector name; "" for the panels
    std::string lookedUp_;  // the name sDrmOutputConnector was looked up for
};

}  // namespace

std::unique_ptr<Kms> createKms() { return std::unique_ptr<Kms>(new DrmKms); }

}  // namespace display
}  // namespace nanolinux
