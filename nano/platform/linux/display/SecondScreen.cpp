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

// Dual Screen's second screen at the Linux home: the parts without a GPU (SecondScreen.h).

#define LOG_TAG "ThimsySecondScreen"

#include "SecondScreen.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <drm.h>
#include <drm_mode.h>

#include <functional>
#include <vector>

#include <log/log.h>

#include "Display.h"
#include "NanoCanvasTurn.h"

namespace nanolinux {
namespace secondscreen {

Mat outputMatrix(int turnDeg) {
    Mat r;
    android::canvasturn::rotationMatrix(turnDeg, r.m);   // initShaders' quarter turns
    // drmSetupZeroCopy's y-flip for a buffer flipped to the screen: the second row negated.
    r.m[1] = -r.m[1];
    r.m[3] = -r.m[3];
    return r;
}

Mat multiply(const Mat& a, const Mat& b) {
    Mat c;
    c.m[0] = a.m[0] * b.m[0] + a.m[2] * b.m[1];
    c.m[1] = a.m[1] * b.m[0] + a.m[3] * b.m[1];
    c.m[2] = a.m[0] * b.m[2] + a.m[2] * b.m[3];
    c.m[3] = a.m[1] * b.m[2] + a.m[3] * b.m[3];
    return c;
}

Mat transpose(const Mat& a) {
    Mat t;
    t.m[0] = a.m[0];
    t.m[1] = a.m[2];
    t.m[2] = a.m[1];
    t.m[3] = a.m[3];
    return t;
}

bool isIdentity(const Mat& a) { return a.m[0] == 1.0f && a.m[1] == 0.0f && a.m[2] == 0.0f && a.m[3] == 1.0f; }

bool swapsAxes(const Mat& a) { return a.m[0] == 0.0f && a.m[3] == 0.0f; }

Mat blitMatrix(const Mat& draw, const Mat& out) { return multiply(draw, transpose(out)); }

void logicalSize(uint32_t width, uint32_t height, int turnDeg, int* w, int* h) {
    const int t = ((turnDeg % 360) + 360) % 360;
    const bool swap = t == 90 || t == 270;
    *w = static_cast<int>(swap ? height : width);
    *h = static_cast<int>(swap ? width : height);
}

void canvasSize(int logicalW, int logicalH, const Mat& draw, int* w, int* h) {
    const bool swap = swapsAxes(draw);
    *w = swap ? logicalH : logicalW;
    *h = swap ? logicalW : logicalH;
}

bool isMonitor(const std::string& connector) {
    static const char* const kPanels[] = {"DSI-", "eDP-", "LVDS-", "DPI-", "SPI-"};
    for (const char* p : kPanels) {
        if (connector.compare(0, strlen(p), p) == 0) return false;
    }
    return true;
}

Want homeWant(const std::string& second, bool shown, bool onOutput, unsigned splashes) {
    Want w;
    // Never the screen the home shows now: while the session moves the main screen (Main Screen,
    // DisplayRoute's output) the two can name the same kind for a moment.
    w.on = !second.empty() && shown && isMonitor(second) != onOutput;
    w.id = w.on ? (std::hash<std::string>()(second) ^ (splashes * 0x9E3779B97F4A7C15ull)) | 1u : 0;
    w.mainIsMonitor = onOutput;
    return w;
}

Want overlayWant(const std::string& second, bool leased, const std::string& mainNow) {
    Want w;
    const bool arranged = mainNow == "monitor" || mainNow == "panel";
    w.on = !second.empty() && leased && arranged;
    w.id = w.on ? std::hash<std::string>()(second) | 1u : 0;
    w.mainIsMonitor = mainNow == "monitor";
    return w;
}

Want panelWant(const std::string& panelSecond, bool leased) {
    Want w;
    w.on = !panelSecond.empty() && leased;
    // Another id than Dual Screen's for the same connector: a move between the two is a new surface.
    w.id = w.on ? (std::hash<std::string>()("panel:" + panelSecond) | 1u) : 0;
    w.builtInPanel = w.on;
    return w;
}

Want overlayChoice(const Want& dual, const Want& panel) {
    if (dual.on || !panel.on) return dual;
    return panel;
}

int parseLeaseFd(const char* text) {
    if (!text || !*text) return -1;
    char* end = nullptr;
    errno = 0;
    const long n = strtol(text, &end, 10);
    if (errno != 0 || !end || *end != '\0' || n < 0 || n > 1023) return -1;
    return static_cast<int>(n);
}

int pickMode(const std::vector<thimsy::kms::Mode>& modes, bool monitor) {
    if (modes.empty()) return -1;
    if (monitor) {
        std::vector<nanolinux::display::OutputMode> list;
        for (const thimsy::kms::Mode& m : modes) {
            nanolinux::display::OutputMode o;
            o.width = m.width;
            o.height = m.height;
            o.refreshHz = m.refreshHz;
            o.preferred = m.preferred;
            o.interlaced = m.interlaced;
            list.push_back(o);
        }
        const int fits = nanolinux::display::pickOutputMode(list);
        if (fits >= 0) return fits;
        // None up to 1920x1080 (a portable 2560x1600 or an upright 1080x1920 screen can list its own size
        // alone): the monitor's own mode, as the splash lights the main output then (drmOutputMode).
    }
    for (size_t i = 0; i < modes.size(); ++i) {
        if (modes[i].preferred) return static_cast<int>(i);
    }
    return 0;
}

int panelTurn(const std::string& rotationSource, const std::string& panelOrientation, const std::string& fbcon,
              const std::string& deviceRotation) {
    return nanolinux::display::pickRotation(
            rotationSource, [&] { return panelOrientation; }, [&] { return fbcon; }, [&] { return deviceRotation; },
            nullptr);
}

bool plan(int fd, const thimsy::kms::IoctlFn& io, const std::string& connector, Plan* out, std::string* why,
          bool lease) {
    thimsy::kms::Card card;
    if (!thimsy::kms::readCard(fd, io, &card, why)) return false;
    const thimsy::kms::Connector* c = card.connector(connector);
    if (!c) {
        if (why) *why = connector + " is not on the card";
        return false;
    }
    if (!c->connected) {
        if (why) *why = connector + " is not connected";
        return false;
    }
    // The CRTCs the splash lit (the main screen) are taken. A lease lists only its own, and one of
    // those that is lit was lit by the overlay before this one.
    std::vector<uint32_t> lit;
    for (uint32_t crtc : lease ? std::vector<uint32_t>() : card.crtcs) {
        bool on = false;
        if (!thimsy::kms::crtcLit(fd, io, crtc, &on, why)) return false;
        if (on) lit.push_back(crtc);
    }
    const uint32_t crtc = thimsy::kms::freeCrtc(card, connector, lit, why);
    if (crtc == 0) return false;
    // A monitor's list is read from the monitor now, as the main output's is (drmOutputMode): one that was
    // plugged in while Nano holds the card has none yet, or the last monitor's. A panel's never changes.
    const bool monitor = isMonitor(connector);
    std::vector<thimsy::kms::Mode> modes;
    if (!thimsy::kms::readModes(fd, io, c->id, /*probe=*/monitor, &modes, why)) return false;
    const int pick = pickMode(modes, monitor);
    if (pick < 0) {
        if (why) *why = connector + " lists no mode";
        return false;
    }
    Plan p;
    p.connector = connector;
    p.connectorId = c->id;
    p.crtcId = crtc;
    p.mode = modes[static_cast<size_t>(pick)];
    p.monitor = monitor;
    *out = p;
    return true;
}

FlipChain::FlipChain(int fd, thimsy::kms::IoctlFn io, const Plan& plan, const uint32_t (&fbIds)[kSlots])
    : fd_(fd), io_(std::move(io)), plan_(plan) {
    for (int i = 0; i < kSlots; ++i) fbs_[i] = fbIds[i];
}

int FlipChain::target() const {
    if (waiting_ >= 0) return waiting_;
    for (int i = 0; i < kSlots; ++i) {
        if (i != shown_ && i != queued_) return i;
    }
    return 0;   // not reached: three slots, at most two in use
}

bool FlipChain::present(std::string* err) {
    const int slot = target();
    waitSeenMs_ = -1;
    if (!lit_) {
        if (!thimsy::kms::setCrtc(fd_, io_, plan_.crtcId, plan_.connectorId, fbs_[slot], plan_.mode, err)) return false;
        lit_ = true;
        shown_ = slot;
        queued_ = -1;
        waiting_ = -1;
        return true;
    }
    const int e = thimsy::kms::pageFlip(fd_, io_, plan_.crtcId, fbs_[slot]);
    if (e == EBUSY) {
        waiting_ = slot;   // the last flip is still queued: the next present or settle() sends it
        return true;
    }
    if (e != 0) {
        if (err) *err = std::string("PAGE_FLIP ") + std::to_string(plan_.crtcId) + ": " + strerror(e);
        waiting_ = -1;
        return false;
    }
    // Queued: the one queued before it is on the screen now, and the one shown before is free.
    if (queued_ >= 0) shown_ = queued_;
    queued_ = slot;
    waiting_ = -1;
    return true;
}

bool FlipChain::settle(int64_t nowMs, std::string* err) {
    if (waiting_ < 0) return true;
    if (waitSeenMs_ < 0) {
        waitSeenMs_ = nowMs;
        return true;
    }
    if (nowMs - waitSeenMs_ < kSettleMs) return true;
    return present(err);   // target() is the frame that waits
}

int removeFileFbs(int fd, const thimsy::kms::IoctlFn& io, std::string* err) {
    std::vector<uint32_t> ids;
    for (int tries = 0;; ++tries) {
        struct drm_mode_card_res res;
        memset(&res, 0, sizeof(res));
        if (io(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) != 0) {
            if (err) *err = std::string("GETRESOURCES: ") + strerror(errno);
            return -1;
        }
        if (res.count_fbs == 0) return 0;
        ids.assign(res.count_fbs, 0);
        struct drm_mode_card_res got;
        memset(&got, 0, sizeof(got));
        got.count_fbs = res.count_fbs;
        got.fb_id_ptr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(ids.data()));
        if (io(fd, DRM_IOCTL_MODE_GETRESOURCES, &got) != 0) {
            if (err) *err = std::string("GETRESOURCES: ") + strerror(errno);
            return -1;
        }
        if (got.count_fbs <= res.count_fbs) {
            ids.resize(got.count_fbs);
            break;
        }
        if (tries == 3) {
            if (err) *err = "GETRESOURCES: the framebuffer list kept changing";
            return -1;
        }
    }
    int removed = 0;
    bool failed = false;
    for (uint32_t id : ids) {
        std::string why;
        if (thimsy::kms::removeFb(fd, io, id, &why)) {
            removed++;
        } else if (!failed) {
            failed = true;
            if (err) *err = why;
        }
    }
    return removed;
}

void FlipChain::off() {
    if (!lit_) return;
    std::string err;
    if (!thimsy::kms::crtcOff(fd_, io_, plan_.crtcId, &err)) ALOGW("second screen: %s", err.c_str());
    lit_ = false;
    shown_ = queued_ = waiting_ = -1;
}

}  // namespace secondscreen
}  // namespace nanolinux
