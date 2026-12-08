// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The charge screen's rules (FEATURE-GAPS Y-10; DECISIONS.md CU-CHARGE-SCREEN), written from what
// Android's off-mode charger does in Thimsy's build (healthd's charger mode with Thimsy's "?" fix,
// README "Charging while off"), not from its code. Pure: readings, key presses and "now" come in;
// what to show and when to end come out. main.cpp does the drawing, the panel and the waiting.
//
//   screen   on at the start, at a Power press, when the charger is plugged in or pulled, and when
//            the battery is first read after it could not be (its driver loads late: Thimsy's "?"
//            fix on the RG Cube). Off screenOnMs after the last of those, or after Power is let go.
//            While on, a reading that changes what is drawn (level, status, plugged) redraws it.
//   boot     Power held holdMs (Android's charger: 2 s): exit Boot, and the session starts Nano.
//   unplug   the charger out: the screen comes on, and if it is still out unplugMs later (Android's
//            charger: 10 s) exit PowerOff. Plugged back in before then: charging goes on.
//   reads    the supplies are read at each power_supply uevent (main.cpp) and every pollMs (30 s;
//            readSupplies in the output), every searchMs (1 s) while the battery is not found yet,
//            for searchForMs at most; and once more when the unplug deadline comes.
//   suspend  with suspend on, the device may suspend while the screen is off, Power is up, the
//            charger is in and no deadline but the poll is pending (shouldSuspend; main.cpp sets
//            the RTC alarm for the poll). Off by default (the session's kChargeSuspend).
//
// Time is CLOCK_BOOTTIME in ms (main.cpp), so a suspend counts.
#pragma once

#include <cstdint>
#include <string>

namespace thimsy {
namespace charge {

using Ms = int64_t;
constexpr Ms kNever = INT64_MAX;

struct ChargeConfig {
    Ms screenOnMs = 8000;   // a guess at Android's animation length; Phase 0 compares (CU-CHARGE-SCREEN-5)
    Ms holdMs = 2000;       // Android's POWER_ON_KEY_TIME
    Ms unplugMs = 10000;    // Android's UNPLUGGED_SHUTDOWN_TIME
    Ms pollMs = 30000;      // the plan's refresh
    Ms searchMs = 1000;     // the battery's read while it is not found
    Ms searchForMs = 60000; // how long the fast read goes on
    bool suspend = false;
};

// What the power supplies say (core/Supply.h reads it).
struct Reading {
    bool batteryFound = false;  // a present battery
    int percent = -1;           // 0-100; -1 unknown
    std::string status;         // the battery's status ("Charging", "Full", "Discharging", ...)
    bool online = false;        // outside power: a charger supply online, or the battery charging

    bool known() const { return batteryFound && percent >= 0; }
    bool operator==(const Reading& o) const {
        return batteryFound == o.batteryFound && percent == o.percent && status == o.status && online == o.online;
    }
    bool operator!=(const Reading& o) const { return !(*this == o); }
};

enum class Exit { None, Boot, PowerOff };
const char* toString(Exit e);

// What a call asks of main.cpp, in this order: end (exit), switch the screen (screenChanged:
// screenOn says to what; draw first when it comes on), redraw a screen that stays on, and read the
// supplies again (then call supply()).
struct Output {
    Exit exit = Exit::None;
    bool screenChanged = false;
    bool screenOn = false;
    bool redraw = false;
    bool readSupplies = false;
};

class ChargeCore {
 public:
    explicit ChargeCore(ChargeConfig config = ChargeConfig()) : config_(config) {}

    Output start(Ms now, const Reading& r);
    // A Power press (down true) or release. Autorepeats are main.cpp's to drop.
    Output powerKey(Ms now, bool down);
    // A fresh reading (after a uevent, or when an output asked for one).
    Output supply(Ms now, const Reading& r);
    // The time moved on: the deadlines that are due.
    Output tick(Ms now);
    // The earliest deadline (kNever: none).
    Ms nextDeadline() const;
    bool shouldSuspend() const;
    // The kernel refused a suspend: stay up from now on.
    void disableSuspend() { config_.suspend = false; }

    const Reading& reading() const { return reading_; }
    bool screenOn() const { return screenOn_; }
    bool keyDown() const { return keyDown_; }
    Exit exited() const { return exit_; }
    const ChargeConfig& config() const { return config_; }

 private:
    // The screen on (or kept on) until now + screenOnMs.
    void light(Ms now, Output* out);
    Ms pollPeriod(Ms now) const;
    Output end(Exit e);

    ChargeConfig config_;
    Reading reading_;
    bool started_ = false;
    bool knownSeen_ = false;   // the battery was read once: a later unknown reading does not relight
    bool screenOn_ = false;
    bool keyDown_ = false;
    Ms startAt_ = 0;
    Ms offAt_ = kNever;
    Ms holdAt_ = kNever;
    Ms unplugAt_ = kNever;
    Ms pollAt_ = kNever;
    Exit exit_ = Exit::None;
};

}  // namespace charge
}  // namespace thimsy
