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
// the firmware never sets it, so Android's splash is as before.
//
// Written, not compiled here (NanoMenuDrm.h needs the EGL, GLES and libdrm headers): G10 runs
// -fsyntax-only on it against them.

#define LOG_TAG "ThimsyDisplay"

#include "Display.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <vector>

#include <log/log.h>

#include "NanoMenuDrm.h"

namespace nanolinux {
namespace display {

namespace {

int sysIoctl(int fd, unsigned long request, void* arg) { return ::ioctl(fd, request, arg); }

// sDrmOutputModePick (NanoMenuDrm.h): the platform's pick from the output connector's modes
// (pickOutputMode, Display.h). MONITOR-MODES puts the held mode and its Auto rule here.
int pickFromModeinfo(const struct drm_mode_modeinfo* modes, int count) {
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
    const int pick = pickOutputMode(list);
    if (pick >= 0) {
        ALOGI("output mode: %ux%u@%u%s of %d", list[(size_t)pick].width, list[(size_t)pick].height,
              list[(size_t)pick].refreshHz, list[(size_t)pick].preferred ? " (preferred)" : "", count);
    } else {
        ALOGW("output mode: none of %d fits %ux%u; the preferred one", count, kMaxOutputWidth, kMaxOutputHeight);
    }
    return pick;
}

class DrmKms : public Kms {
 public:
    DrmKms() {
        // The Linux platform names Nano's output (Display.h); the firmware never sets these.
        android::sDrmPlatformOutput = true;
        android::sDrmOutputModePick = pickFromModeinfo;
    }

    void earlySplash(int fd) override {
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
        android::drmEarlySplash(fd);
    }

    void useOutput(const std::string& connector) override { output_ = connector; }

    bool onOutput() const override { return android::drmOnPlatformOutput(); }

    void finishGpu() override { glFinish(); }  // GLES2/gl2.h, through NanoMenuDrm.h

    bool active() const override { return android::sDrmActive; }

    void setRotationDeg(int deg) override { android::sDrmRotationDeg = deg; }

    std::string panelOrientation() override {
        if (android::sDrmFd < 0 || android::sDrmDisplays.empty()) return "";
        int idx = android::sDrmPrimaryIdx;
        if (idx < 0 || idx >= (int)android::sDrmDisplays.size()) idx = 0;
        return readPanelOrientation(android::sDrmFd, android::sDrmDisplays[idx].connId, sysIoctl);
    }

    void waitForFlips() override { android::drmDrainPageFlipEvents(); }

    int disableOverlayPlanes() override {
        // The planes Nano adds over a CRTC's primary are the Cluster (AFBC) ones of sDrmAfbcMode.
        // drmStop() then clears sDrmDisplays, and the re-splash sets them up again.
        int n = 0;
        for (const android::DrmDisplay& d : android::sDrmDisplays) {
            if (d.clPlaneId == 0 || !d.clConfigured || android::sDrmFd < 0) continue;
            struct drm_mode_set_plane sp;
            memset(&sp, 0, sizeof(sp));
            sp.plane_id = d.clPlaneId;  // fb_id 0: the plane is turned off
            if (ioctl(android::sDrmFd, DRM_IOCTL_MODE_SETPLANE, &sp) == 0) {
                n++;
            } else {
                ALOGW("could not turn Cluster plane %u off: %s", d.clPlaneId, strerror(errno));
            }
        }
        return n;
    }

    void rememberInstallMatrix() override { android::drmRememberInstallMatrix(); }

    void stop() override { android::drmStop(); }

    bool takeBack(int timeoutMs) override {
        EGLDisplay dpy = eglGetCurrentDisplay();
        if (dpy == EGL_NO_DISPLAY) {
            ALOGE("takeBack: no current EGL display (not the render thread?)");
            return false;
        }
        // The output found at the splash stays named (sDrmOutputConnector): connector ids do not
        // change while the card is up.
        return android::drmReacquireForHome(dpy, timeoutMs);
    }

 private:
    std::string output_;  // useOutput's connector name; "" for the panels
};

}  // namespace

std::unique_ptr<Kms> createKms() { return std::unique_ptr<Kms>(new DrmKms); }

}  // namespace display
}  // namespace nanolinux
