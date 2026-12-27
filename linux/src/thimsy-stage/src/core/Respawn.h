// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// When a child the stage keeps alive is started again (docs/linux/overlay.md section 8, "Overlay
// crashes while hidden"). Pure. One Respawner per slot: `nano --overlay` today; RESCUE adds
// thimsy-rescue's slot (overlay.md 8.1) with the same rule.
//
//   A crash (an exit the stage did not ask for, or a start that failed) is restarted after 1 s,
//   2 s, then 4 s for every further one, counting the crashes of the last 60 s. The 5th crash
//   within 60 s gives up: the slot is not started again for this launch.
//   An exit the stage asked for to restart the child (the heartbeat watchdog, overlay-reset) is
//   restarted at once, and counts toward the 5 in a minute, so a child that hangs again and again
//   gives up too.
//   An exit while stopping (the game has gone) is not restarted.
//   startNow() (overlay-reset, with no child to kill) ends a wait and takes a give-up back: the child
//   is due at once, and after a give-up the crashes count from none again.
//   hold(true) (thimsy-rescue's rescue_active, RESCUE) keeps a due restart waiting until hold(false).
//   park(true) (Keep Running, parity item 19): the stage stops the child for a parked launch; its
//   exit is no crash and nothing is restarted until park(false), when the stage starts it again.
#pragma once

#include <deque>
#include <vector>

#include "core/Types.h"

namespace thimsy {
namespace stage {

struct RespawnConfig {
    Ms windowMs = 60000;
    int maxCrashes = 5;
    std::vector<Ms> delays{1000, 2000, 4000};   // the last repeats
};

class Respawner {
 public:
    explicit Respawner(RespawnConfig config = {});

    // The shell is starting it now (start or restart).
    void starting(Ms now);
    // It runs as pid (> 0), or its start failed (pid <= 0, counted as a crash).
    void started(Ms now, int pid);
    // It exited. deliberate: the stage killed it to restart it. Returns true when it will be
    // started again (restartAt()), false when not (stopping, or it gave up just now).
    bool exited(Ms now, bool deliberate);
    // Somebody asked for a child that is not there: due at once. No effect on one that runs or starts, nor
    // while parked or stopped.
    void startNow(Ms now);
    // The game has gone: nothing is restarted from now on.
    void stop();
    void hold(bool on) { held_ = on; }
    void park(bool on) {
        parked_ = on;
        if (on) restartAt_ = kNever;
    }
    bool parked() const { return parked_; }

    // A restart is due at now (and not held).
    bool due(Ms now) const;
    Ms nextDeadline() const { return held_ || parked_ ? kNever : restartAt_; }

    int pid() const { return pid_; }
    bool running() const { return pid_ > 0; }
    bool isStarting() const { return starting_; }
    bool gaveUp() const { return gaveUp_; }
    bool stopped() const { return stopped_; }
    Ms restartAt() const { return restartAt_; }
    // The crashes counted in the window ending at now.
    int crashesInWindow(Ms now) const;

 private:
    bool crashed(Ms now, Ms delayOverride);

    RespawnConfig config_;
    std::deque<Ms> crashes_;
    int pid_ = 0;
    bool starting_ = false;
    bool gaveUp_ = false;
    bool stopped_ = false;
    bool held_ = false;
    bool parked_ = false;
    Ms restartAt_ = kNever;
};

}  // namespace stage
}  // namespace thimsy
