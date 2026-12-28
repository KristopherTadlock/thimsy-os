// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The PlugWake module (SESSION-POWER; FEATURE-GAPS Y-1e; DECISIONS.md CU-SESSION-POWER): plugging in
// or pulling outside power wakes the screen, with Android's debounce (OWNER_DECISIONS_43
// fix-plugwake-1 and fix-plugwake-2, written again from their text, not from GammaosPlugWake.java):
//
//   - the charger is a wakeup source while the device sleeps: before the suspend the module turns on
//     power/wakeup of each charger supply (device.json power.charger_wakeup names the nodes, else
//     every supply that is not a battery), and puts each back after the wake;
//   - a plug-in wakes the screen only after the power was out for 20 s or more, or when it is the
//     first plug-in since boot;
//   - at 95 % or more, a plug-in does not wake it when the unplug before it was also at 95 % or more,
//     less than 5 minutes before, and a plug-in since boot already woke it (fix-review2-3: a power
//     bank or dock that switches itself off and on at a full battery's small current);
//   - an unplug wakes it only after the power was in for 20 s or more, never at 95 % or more, and
//     with the screen off only if the power is still out 10 s later (the device dozes meanwhile: the
//     screen off, a doze reason holding it up); a blip, the power back within 10 s, never wakes it,
//     and a screen lit meanwhile (Power, the lid) ends the check: the player has seen the unplug, and
//     a sleep after that is theirs;
//   - the times count deep sleep (CLOCK_BOOTTIME), so a device that slept unplugged for hours wakes
//     when it is plugged in.
//
// On Linux the session lights the screen at every wake, so a plug change that must not wake it is a
// wake kept dark (Services::keepScreenOff): the backlight stays off and the device sleeps again.
// Whether the charger woke the device is read from the charger's wakeup_active_count (it rose while the
// device slept; wakeup_count beside it stands still, since the session does not write
// /sys/power/wakeup_count). Only that positive sign keeps a wake dark, and only while Power was not
// pressed (Services::powerPressed): with no readable count, or a count that did not rise, something else
// woke the device (or it cannot be told), and the wake lights as usual, so the power key always lights
// the screen. A press during a dark wake, or in the sleep after it, lights it too (Session.cpp). The
// count and whether the charger can wake the SoC at all are Phase 0 checks per device (TODO.md,
// SESSION-POWER). While the screen is
// on a plug change does nothing here (Android's "user activity" has no Linux reader: Nano's idle
// timer is its own).
#pragma once

#include <memory>
#include <string>

#include "core/Module.h"
#include "core/Types.h"

namespace thimsy {
namespace session {

struct PlugWakeConfig {
    Ms windowMs = 20000;      // fix-plugwake-1's window
    Ms unplugWaitMs = 10000;  // fix-plugwake-2's wait (below the window)
    int fullPercent = 95;     // fix-plugwake-2's full battery
    Ms fullReplugMs = 300000; // fix-review2-3's FULL_REPLUG_MS; 0 turns that rule off
};

enum class PlugVerdict {
    None,        // the screen is on, or nothing changed: nothing to do
    Wake,        // light the screen
    StayOff,     // leave it off
    CheckLater,  // an unplug: look again at checkAt()
};

const char* toString(PlugVerdict v);

// The debounce, pure. Times are CLOCK_BOOTTIME milliseconds.
class PlugWakeRule {
 public:
    explicit PlugWakeRule(PlugWakeConfig config = {}) : config_(config) {}

    // The state at start (boot, or the session starting again).
    void start(bool online, Ms now);
    // Outside power is now `online` (a change from what the rule holds; the same value is
    // ignored). screenOff: the device sleeps or dozes; level: the battery, 0-100, -1 unknown.
    PlugVerdict change(bool online, Ms now, bool screenOff, int level);
    // At checkAt(): Wake when the power is still out, else StayOff. None when nothing waits.
    PlugVerdict check(bool online, Ms now);
    // The screen came on before checkAt(): the unplug has been seen, nothing waits any more.
    void cancelCheck() { pending_ = false; }
    bool checkPending() const { return pending_; }
    Ms checkAt() const { return pending_ ? unplugAt_ + config_.unplugWaitMs : kNever; }
    bool online() const { return online_; }
    const PlugWakeConfig& config() const { return config_; }

 private:
    PlugWakeConfig config_;
    bool online_ = false;
    Ms changedAt_ = 0;
    bool seenPlugIn_ = false;
    bool plugWoke_ = false;     // a plug-in since start met the wake rule (fix-review2-3)
    bool unplugFull_ = false;   // the last unplug came at fullPercent or more
    bool pending_ = false;
    Ms unplugAt_ = 0;
};

std::unique_ptr<Module> makePlugWakeModule();

}  // namespace session
}  // namespace thimsy
