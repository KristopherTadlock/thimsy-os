// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The long power-button hold (OA-17, FEATURE-GAPS Q-3; DECISIONS.md CU-SESSION-POWER). Written from
// the decision's text, not from Nano's nano-powerwatch (I5):
//
//   held 7 s     an orderly shutdown, whether Nano, a game or nothing is in front: the session sets
//                sys.thimsy.shutdown_started first, closes the game (the "close game" hook point:
//                the stage's ladder, STAGE-2; SIGCONT and SIGTERM to the game's group with no
//                stage), syncs and powers off (Session.cpp, power()).
//   held 12 s    still no shutdown under way (the orderly one never started, the flag never set):
//                forced, the power-off asked of init at once, without waiting for the game.
//   60 s later   a shutdown under way since the hold reached 7 s has not finished (a stuck driver,
//                storage or service): emergency sync, read-only remount, and power off from the
//                kernel. On a device a guard process forked when the shutdown is seen under way
//                does it (startShutdownGuard), so a session that is stuck, or stopped by init
//                before rcK ends, cannot keep it from happening; the session's own deadline is the
//                second line. A frozen kernel is left to the power chip's long-press cut-off.
//
// A shutdown is under way once the session started one (its own flag), Nano started one
// (sys.gammaos.shutdown_started, which Nano's shutdown writes before it saves and closes a game), or
// either power verb was taken. The 60 s count from then.
//
// Pure: the loop gives the key's events (their CLOCK_MONOTONIC stamps) and, at each deadline, the
// key's state read from the kernel (EVIOCGKEY: powerKeyState below) and whether a shutdown is under
// way. Nothing is read between deadlines: no added wake-ups while the key is up. The physical state
// covers a release the session missed; a node whose events the session never sees (one another
// process grabs) is a Phase 0 check per device (TODO.md, SESSION-POWER), since only thimsy-charge
// grabs the power key's node, while the charge screen runs (CU-CHARGE-SCREEN-3; Nano never grabs;
// thimsy-padd grabs only pads).
// After a resume a hold seen before the suspend is over (CLOCK_MONOTONIC stops while suspended), as
// nano-powerwatch treats a gap in its clock, unless a shutdown was already under way.
#pragma once

#include <sys/types.h>

#include <string>
#include <vector>

#include "core/Types.h"

namespace thimsy {
namespace session {

struct PowerWatchConfig {
    Ms orderlyMs = 7000;     // the orderly shutdown's hold
    Ms forcedMs = 12000;     // no shutdown under way by then: forced
    Ms emergencyMs = 60000;  // a shutdown under way this long: power off from the kernel
    Ms pollMs = 250;         // between the 7 s trigger and a shutdown seen under way only
};

// What EVIOCGKEY said about the power key: Down, Up, or Unknown (no node answered: fake hardware,
// or no power key node open).
enum class KeyState { Down, Up, Unknown };

enum class PowerStep {
    Orderly,    // the hold reached 7 s and nothing is under way: start the orderly shutdown
    Forced,     // 12 s, still nothing under way, the key held all along: power off at once
    Guard,      // a shutdown is under way after the trigger: start the 60 s guard
    Emergency,  // the guard's time is up and the session still runs: emergency power-off
};

const char* toString(PowerStep s);

class PowerWatch {
 public:
    explicit PowerWatch(PowerWatchConfig config = {});

    // A KEY_POWER press (down) or release from a node the session reads, stamped t. Autorepeat is
    // not passed.
    void onKey(bool down, Ms t);
    // The device resumed at now.
    void noteResumed(Ms now);

    // Call when now >= nextDeadline(). physical: the key's state from the kernel at now; underway: a
    // shutdown has started (any of the three signs above).
    std::vector<PowerStep> onTick(Ms now, KeyState physical, bool underway);
    // kNever while the key is up and nothing was triggered.
    Ms nextDeadline() const;

    bool held() const { return held_; }
    bool triggered() const { return triggered_; }
    Ms underwaySince() const { return underwaySince_; }
    const PowerWatchConfig& config() const { return config_; }

 private:
    PowerWatchConfig config_;
    bool held_ = false;
    Ms heldSince_ = 0;
    bool triggered_ = false;
    Ms triggerAt_ = 0;        // the start of the hold that reached orderlyMs
    Ms underwaySince_ = -1;
    bool emergencyDone_ = false;
    Ms lastTick_ = 0;
};

// What rcK reads to end the device itself and to say how long the shutdown took (CU-SHUTDOWN):
// "<verb> <asked> <closed>\n", the times (CLOCK_BOOTTIME, ms) as /proc/uptime writes them ("12.34").
std::string shutdownLine(const std::string& verb, Ms asked, Ms closed);

// ---- On the device -------------------------------------------------------------------------------
// The calls below act on the kernel; the tests do not run them.

// The power key's state on these evdev descriptors (EVIOCGKEY): Down when any node reports
// KEY_POWER down, Up when at least one answered and none did, Unknown when none answered.
KeyState powerKeyState(const std::vector<int>& fds);

// The emergency: sync, every block-backed mount remounted read-only (the innermost first, from
// /proc/self/mountinfo), sync again, then the kernel's power-off (or restart when reboot is true).
// Returns only if the last call fails.
void emergencyPowerOff(bool reboot);

// Forks the guard: a process that waits delayMs on CLOCK_MONOTONIC and then runs
// emergencyPowerOff(reboot). It ignores nothing: init's SIGTERM to every process at the end of a
// clean shutdown ends it. Returns its pid, or -1 when fork failed. The session does not reap it.
pid_t startShutdownGuard(Ms delayMs, bool reboot);

}  // namespace session
}  // namespace thimsy
