// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The HDMI unplug during a docked game (docs/linux/overlay.md section 8, "HDMI is unplugged during
// a docked game"). Pure.
//
// The game owns the display it was launched on, so when that output is an external one and it is
// disconnected, the stage runs the close ladder after delayMs (2 s) without it connected, and the
// session brings the home back on the panel. A reconnect within the 2 s cancels it (a loose cable,
// a monitor that renegotiates). A plug during a game changes nothing in v1. A launch on the panel
// (DSI, eDP, LVDS, DPI) is never watched, so the stage opens no uevent socket for it. A game kept
// behind the home (Keep Running) is on no screen: the watch is off until its unpark, which names the
// screen it comes back on, the panel or a TV, and sets the watch by it (reset).
#pragma once

#include <string>

#include "core/Types.h"

namespace thimsy {
namespace stage {

// HDMI-A-1, DP-1, DVI-D-1, VGA-1, ... (not eDP, DSI, LVDS, DPI, SPI or Unknown).
bool isExternalConnector(const std::string& name);

class UnplugWatch {
 public:
    UnplugWatch(bool enabled, Ms delayMs = 2000) : enabled_(enabled), delayMs_(delayMs) {}

    bool enabled() const { return enabled_; }
    void reset(bool enabled) { enabled_ = enabled; deadline_ = kNever; fired_ = false; }
    // The output's state, read at start and at each drm uevent.
    void changed(Ms now, bool connected) {
        if (!enabled_ || fired_) return;
        if (connected) {
            deadline_ = kNever;
        } else if (deadline_ == kNever) {
            deadline_ = now + delayMs_;
        }
    }
    // True once, when the output has been gone for delayMs.
    bool fire(Ms now) {
        if (!enabled_ || fired_ || now < deadline_) return false;
        fired_ = true;
        deadline_ = kNever;
        return true;
    }
    Ms nextDeadline() const { return deadline_; }

 private:
    bool enabled_;
    Ms delayMs_;
    Ms deadline_ = kNever;
    bool fired_ = false;
};

}  // namespace stage
}  // namespace thimsy
