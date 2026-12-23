// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The stage's half of the heartbeat watch (docs/linux/overlay.md section 8, guard 2). Pure.
//
// While the menu is shown the overlay sends `heartbeat` on stage.sock every 500 ms; the first one
// arms the watch, and `heartbeat off` (the menu hidden) disarms it. timeoutMs (2 s) without one
// while armed fires it: the stage removes the overlay's reasons (RetroArch gets its PAUSE_TOGGLE
// back), kills the overlay, which drops its intercept lease with its tap connection, and starts it
// again parked. Time is CLOCK_MONOTONIC, which does not advance in suspend; while the session's
// sleep holds the game the watch does not fire at all (the overlay idles with the panel off), and
// the thaw restarts it from zero, so a wake with the menu open never fires it. A park's wait holds it
// the same way: refused, the watch goes on from zero; done, the stage disarms it.
#pragma once

#include "core/Types.h"

namespace thimsy {
namespace stage {

class Watchdog {
 public:
    explicit Watchdog(Ms timeoutMs = 2000) : timeoutMs_(timeoutMs) {}

    void beat(Ms now) {
        armed_ = true;
        last_ = now;
    }
    void disarm() { armed_ = false; }
    // The session's sleep: no firing while asleep; the wake counts as a fresh beat.
    void setAsleep(bool asleep, Ms now) {
        asleep_ = asleep;
        if (!asleep) last_ = now;
    }

    // A park is awaited: no firing meanwhile, and its end counts as a fresh beat.
    void hold(bool on, Ms now) {
        held_ = on;
        if (!on) last_ = now;
    }

    bool armed() const { return armed_; }
    bool due(Ms now) const { return armed_ && !asleep_ && !held_ && now - last_ >= timeoutMs_; }
    Ms nextDeadline() const { return armed_ && !asleep_ && !held_ ? last_ + timeoutMs_ : kNever; }

 private:
    Ms timeoutMs_;
    bool armed_ = false;
    bool asleep_ = false;
    bool held_ = false;
    Ms last_ = 0;
};

}  // namespace stage
}  // namespace thimsy
