// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The backlight's power and the suspend between refreshes, through sysfs under root.
//
//   backlight  bl_power of every /sys/class/backlight entry: 0 (on) with the screen, 4
//              (FB_BLANK_POWERDOWN) without it. The brightness level is left alone, so Nano starts at
//              the level it keeps. Always 0 again before the program exits for the boot.
//   suspend    (--suspend only) the RTC alarm pollMs ahead (/sys/class/rtc/rtc0/wakealarm, cleared
//              first), then "mem" to /sys/power/state, which returns after the wake: the alarm, the
//              power key, or the charger's own interrupt if it is a wakeup source. Guesses for the
//              ARCs, checked in Phase 0 before the session turns it on (modules/Charge.h,
//              kChargeSuspend): rtc0 is the RK817's and wakes the SoC from mem, and the RK817 keeps
//              charging in suspend.
#pragma once

#include <string>

namespace thimsy {
namespace charge {

void setBacklightPower(const std::string& root, bool on);
// False (with *err) when the alarm or the suspend could not be written.
bool suspendFor(const std::string& root, long seconds, std::string* err);

}  // namespace charge
}  // namespace thimsy
