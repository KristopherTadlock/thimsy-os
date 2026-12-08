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

// The Linux display (Display.h): the hand-off, the rotation contract and the output over Kms.

#define LOG_TAG "ThimsyDisplay"

#include "Display.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <cutils/properties.h>
#include <drm.h>
#include <drm_mode.h>
#include <log/log.h>

#include "NanoDisplayTarget.h"  // nanodisplay::kArrangedProp

namespace nanolinux {
namespace display {

namespace {

const char kSfOrientationKey[] = "ro.surface_flinger.primary_display_orientation";
const char kDeviceRotationKey[] = "ro.thimsy.device.panel.rotation";
const char kRotationSourceKey[] = "ro.thimsy.device.panel.rotation_source";

std::string trimmed(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\n' || s[b] == '\r')) b++;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\n' || s[e - 1] == '\r')) e--;
    return s.substr(b, e - b);
}

// A small sysfs file's text; false when it can't be read.
bool readSmallFile(const std::string& path, std::string* out) {
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char buf[64];
    ssize_t n;
    do {
        n = ::read(fd, buf, sizeof(buf));
    } while (n < 0 && errno == EINTR);
    ::close(fd);
    if (n < 0) return false;
    out->assign(buf, (size_t)n);
    return true;
}

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

// Writes a key only when its value changes (each write wakes the store's observers).
void setProp(const char* key, const std::string& value) {
    if (prop(key) != value) property_set(key, value.c_str());
}

class LinuxDisplay : public nanoplat::Display {
 public:
    LinuxDisplay(std::unique_ptr<Kms> kms, Options options) : kms_(std::move(kms)), options_(std::move(options)) {}

    int startScanout(int earlyDrmFd, bool overlayMode, bool (*)()) override {
        // `nano --overlay` (OVERLAY-NANO, CU-OVERLAY-NANO-2): the game is DRM master and the overlay
        // never opens the card (overlay.md 2A.6); its menu reaches the screen through the plane hook.
        // No splash, no output keys: those are the home's.
        if (overlayMode) {
            if (earlyDrmFd >= 0) ::close(earlyDrmFd);
            ALOGI("startScanout: the overlay process leaves the card to the game");
            return -1;
        }
        // No SurfaceFlinger: the home's screen is always Nano's.
        // What an earlier Nano showed is no longer shown: the session waits for this one's.
        setProp(kShownKey, "");
        // An ask an earlier Nano left (it stopped with a dock notice up): still asked (Display.h).
        panelAsked_ = prop(kPanelNoticeKey) == "1";
        // The output the session names (Display.h): read once; a change starts Nano again.
        const std::string named = trimmed(prop(kOutputKey));
        output_ = named == kPanelOutput ? std::string() : named;
        if (!output_.empty()) ALOGI("output: the session names %s", output_.c_str());
        kms_->useOutput(output_);
        kms_->earlySplash(earlyDrmFd);  // owns earlyDrmFd from here (main_linux.cpp's is -1)
        if (!kms_->active()) {
            ALOGE("startScanout: drmEarlySplash found no display");
            return -1;
        }
        scannedOut_ = true;
        followOutput();
        return -1;
    }

    bool releaseForChild() override {
        if (released_) {
            ALOGW("releaseForChild: the panel is already released");
            return false;
        }
        if (!kms_->active()) {
            // The usual case at a launch: threadLoop's exit path ran drmStop, so the panel is
            // already free and there is nothing to release or take back.
            if (scannedOut_)
                ALOGI("releaseForChild: the panel is already free (Nano's menu stopped the display)");
            else
                ALOGW("releaseForChild: the panel is not Nano's (no display was found at start)");
            return false;
        }
        kms_->finishGpu();  // before drmStop frees the ring the GPU may still be drawing into
        kms_->waitForFlips();
        const int planes = kms_->disableOverlayPlanes();
        kms_->rememberInstallMatrix();
        kms_->stop();
        released_ = true;
        ALOGI("released the panel for a child (%d overlay plane(s) off)", planes);
        return true;
    }

    bool reacquire() override {
        if (!released_) return kms_->active();
        if (!kms_->takeBack(options_.reacquireTimeoutMs)) {
            ALOGE("reacquire: could not take the panel back within %d ms", options_.reacquireTimeoutMs);
            return false;  // still released: the caller may try again
        }
        released_ = false;
        followOutput();  // the same output, or the panels when it could not be lit again
        ALOGI("took the screen back");
        return true;
    }

    // The dock notice's ask (Display.h): kept here and in kPanelNoticeKey, which the session's
    // DisplayRoute reads (it names the panel while the ask stands, and Nano starts again there).
    bool panelAskedForNotice() override { return panelAsked_; }
    void askPanelForNotice(bool want) override {
        if (want == panelAsked_) return;
        panelAsked_ = want;
        setProp(kPanelNoticeKey, want ? "1" : "");
        ALOGI("dock notice: %s the built-in screen", want ? "asking for" : "giving back");
    }

 private:
    // The rotation contract (Display.h). Once per process: the sources don't change while it runs.
    void chooseRotation() {
        if (chosen_) return;
        chosen_ = true;
        const std::string sf = prop(kSfOrientationKey);
        if (!sf.empty()) {
            rotation_ = -1;  // drmEarlySplash applied it, and applies it again on every re-splash
            ALOGI("rotation: %s=%s (drmEarlySplash applied it)", kSfOrientationKey, sf.c_str());
            return;
        }
        // The order, from device.json's rotation_source (Display.h).
        enum Source { kDrm, kFbcon, kDeviceJson };
        const std::string wanted = prop(kRotationSourceKey);
        Source order[3] = {kDrm, kDeviceJson, kFbcon};
        if (wanted == "device-json" || wanted == "device-tree") {
            order[0] = kDeviceJson;
            order[1] = kDrm;
            order[2] = kFbcon;
        } else if (wanted == "fbcon") {
            order[0] = kFbcon;
            order[1] = kDeviceJson;
            order[2] = kDrm;
        } else if (!wanted.empty() && wanted != "drm-panel-orientation") {
            ALOGW("rotation: unknown %s=%s; using the DRM property first", kRotationSourceKey, wanted.c_str());
        }
        const char* source = "no source";
        int deg = -1;
        for (int i = 0; i < 3 && deg < 0; i++) {
            switch (order[i]) {
                case kDrm:
                    source = "the DRM panel orientation";
                    deg = rotationFromPanelOrientation(kms_->panelOrientation());
                    break;
                case kFbcon: {
                    source = "fbcon";
                    std::string text;
                    if (readSmallFile(options_.fbconRotatePath, &text)) deg = rotationFromFbcon(text);
                    break;
                }
                case kDeviceJson:
                    source = "device.json";
                    deg = rotationFromDegrees(prop(kDeviceRotationKey));
                    break;
            }
        }
        if (deg < 0) {
            source = "no source";
            deg = 0;
        }
        rotation_ = deg;
        ALOGI("rotation: %d degrees (from %s)", deg, source);
    }

    // After a splash or a take-back: which output is lit, its rotation, and what Nano publishes.
    void followOutput() {
        onOutput_ = !output_.empty() && kms_->onOutput();
        if (!output_.empty() && !onOutput_)
            ALOGW("output: %s could not be lit; Nano shows on the panel", output_.c_str());
        if (!onOutput_) chooseRotation();  // the panel's; a monitor is never turned
        applyRotation();
        publish();
    }

    void applyRotation() {
        if (onOutput_) {
            kms_->setRotationDeg(0);
        } else if (rotation_ >= 0) {
            kms_->setRotationDeg(rotation_);
        }
    }

    // What Nano shows (Display.h): the session compares it with what it named; arranged is the key
    // dockArrangeWaiting reads (nanodisplay::arrangedAsAsked).
    void publish() {
        setProp(kShownKey, onOutput_ ? output_ : std::string(kPanelOutput));
        std::string arranged;
        if (onOutput_) {
            arranged = "docked";
        } else if (panelAsked_ && prop(kDockedKey) == "1") {
            arranged = "mirror";  // Android arranges a docked notice as mirror mode (kPanelNoticeProp)
        }
        setProp(android::nanodisplay::kArrangedProp, arranged);
        ALOGI("output: showing on %s (arranged \"%s\")", onOutput_ ? output_.c_str() : kPanelOutput,
              arranged.c_str());
    }

    std::unique_ptr<Kms> kms_;
    const Options options_;
    bool released_ = false;
    bool scannedOut_ = false;  // startScanout found a display (so an inactive one was stopped since)
    bool chosen_ = false;
    int rotation_ = -1;  // degrees, or -1: leave what drmEarlySplash set
    bool panelAsked_ = false;  // the panel asked for a dock notice (askPanelForNotice)
    std::string output_;       // the connector the session named at start; "" for the panels
    bool onOutput_ = false;    // that connector is lit (else the panels are)
};

}  // namespace

int rotationFromPanelOrientation(const std::string& enumName) {
    // The kernel's names (drm_connector.c), from the device tree's rotation by
    // of_drm_get_panel_orientation: 0 Normal, 90 Right Side Up, 180 Upside Down, 270 Left Side Up.
    if (enumName == "Normal") return 0;
    if (enumName == "Right Side Up") return 90;
    if (enumName == "Upside Down") return 180;
    if (enumName == "Left Side Up") return 270;
    return -1;
}

int rotationFromFbcon(const std::string& text) {
    // FB_ROTATE_UR, _CW, _UD, _CCW. The DRM fbdev helper turns the console against the panel's
    // orientation: Right Side Up (90) gives CW, Left Side Up (270) gives CCW.
    const std::string t = trimmed(text);
    if (t == "0") return 0;
    if (t == "1") return 90;
    if (t == "2") return 180;
    if (t == "3") return 270;
    return -1;
}

int rotationFromDegrees(const std::string& text) {
    const std::string t = trimmed(text);
    if (t == "0") return 0;
    if (t == "90") return 90;
    if (t == "180") return 180;
    if (t == "270") return 270;
    return -1;
}

const char* connectorTypeName(uint32_t type) {
    // drm_connector.c's drm_connector_enum_list, by DRM_MODE_CONNECTOR_* value.
    static const char* const kNames[] = {
        "Unknown",    // 0
        "VGA",        // DRM_MODE_CONNECTOR_VGA
        "DVI-I",      // DVII
        "DVI-D",      // DVID
        "DVI-A",      // DVIA
        "Composite",  // Composite
        "SVIDEO",     // SVIDEO
        "LVDS",       // LVDS
        "Component",  // Component
        "DIN",        // 9PinDIN
        "DP",         // DisplayPort
        "HDMI-A",     // HDMIA
        "HDMI-B",     // HDMIB
        "TV",         // TV
        "eDP",        // eDP
        "Virtual",    // VIRTUAL
        "DSI",        // DSI
        "DPI",        // DPI
        "Writeback",  // WRITEBACK
        "SPI",        // SPI
        "USB",        // USB
    };
    return type < sizeof(kNames) / sizeof(kNames[0]) ? kNames[type] : "Unknown";
}

std::string connectorName(uint32_t type, uint32_t typeId) {
    return std::string(connectorTypeName(type)) + "-" + std::to_string(typeId);
}

uint32_t findConnector(int drmFd, const std::string& name, IoctlFn ioctlFn) {
    if (drmFd < 0 || name.empty() || ioctlFn == nullptr) return 0;
    struct drm_mode_card_res res;
    memset(&res, 0, sizeof(res));
    if (ioctlFn(drmFd, DRM_IOCTL_MODE_GETRESOURCES, &res) != 0 || res.count_connectors == 0) return 0;
    const uint32_t count = res.count_connectors;
    std::vector<uint32_t> ids(count);
    struct drm_mode_card_res res2;
    memset(&res2, 0, sizeof(res2));
    res2.count_connectors = count;
    res2.connector_id_ptr = (uint64_t)(uintptr_t)ids.data();
    if (ioctlFn(drmFd, DRM_IOCTL_MODE_GETRESOURCES, &res2) != 0 || res2.count_connectors > count) return 0;
    for (uint32_t i = 0; i < res2.count_connectors; i++) {
        // One mode asked for: the kernel reads the connector as it is, without probing it.
        struct drm_mode_modeinfo mode;
        struct drm_mode_get_connector conn;
        memset(&conn, 0, sizeof(conn));
        conn.connector_id = ids[i];
        conn.count_modes = 1;
        conn.modes_ptr = (uint64_t)(uintptr_t)&mode;
        if (ioctlFn(drmFd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) != 0) continue;
        if (connectorName(conn.connector_type, conn.connector_type_id) == name) return ids[i];
    }
    return 0;
}

int pickOutputMode(const std::vector<OutputMode>& modes) {
    auto fits = [](const OutputMode& m) {
        return !m.interlaced && m.width > 0 && m.height > 0 && m.width <= kMaxOutputWidth &&
               m.height <= kMaxOutputHeight;
    };
    for (size_t i = 0; i < modes.size(); i++) {
        if (modes[i].preferred && fits(modes[i])) return (int)i;
    }
    // Refresh rank: up to 60 Hz the higher the better, above it the lower the better.
    auto refreshBetter = [](uint32_t a, uint32_t b) {
        const bool aOk = a <= 60, bOk = b <= 60;
        if (aOk != bOk) return aOk;
        return aOk ? a > b : a < b;
    };
    int best = -1;
    for (size_t i = 0; i < modes.size(); i++) {
        const OutputMode& m = modes[i];
        if (!fits(m)) continue;
        if (best < 0) {
            best = (int)i;
            continue;
        }
        const OutputMode& b = modes[(size_t)best];
        const uint64_t pixels = (uint64_t)m.width * m.height, bestPixels = (uint64_t)b.width * b.height;
        if (pixels > bestPixels || (pixels == bestPixels && refreshBetter(m.refreshHz, b.refreshHz)))
            best = (int)i;
    }
    return best;
}

std::unique_ptr<nanoplat::Display> create(std::unique_ptr<Kms> kms, const Options& options) {
    if (!kms) return nullptr;
    return std::unique_ptr<nanoplat::Display>(new LinuxDisplay(std::move(kms), options));
}

}  // namespace display
}  // namespace nanolinux
