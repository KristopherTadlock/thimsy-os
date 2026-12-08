// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Fan: Quick Menu > Device > Fan Speed and the Toolbox's Fan Speed (FEATURE-GAPS S-5; DECISIONS.md
// CU-SESSION-SYS). persist.gammaos.fan_mode, Android's key, on a device whose device.json has a
// "fan" block (linux/schema/device.d/fan.schema.json; Cap::Fan is ro.thimsy.device.fan, which
// thimsy-prop derives from the block):
//
//   off    the PWM at 0
//   max    the PWM at the block's max
//   cool   the session's curve "cool" (device.json's, else kDefaultCool): the temperature read every
//          2 s and the PWM set from it
//   auto   (the default, and any other value) the kernel's own control: pwm_enable set to the
//          block's auto_enable; a device with no kernel control (no auto_enable) or with an "auto"
//          curve gets the session's loop with that curve (else kDefaultAuto)
//
// The loop runs only in a mode that needs it: off, max and kernel-controlled auto set the fan once
// and add no wake-up. A wake sets the fan again (a post-wake sleep step): some PWM drivers lose
// their state in a suspend. A temperature that cannot be read runs the fan at max.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/Module.h"
#include "io/Sysfs.h"
#include "thimsy/json.h"

namespace thimsy {
namespace session {
namespace fan {

constexpr const char* kModeKey = "persist.gammaos.fan_mode";
constexpr int kIntervalMs = 2000;
constexpr int kHysteresisMilliC = 3000;   // a falling temperature lowers the fan 3 °C late

struct Point {
    int tempC;
    int percent;   // 0 is off; otherwise a share of min..max
};

// Device facts. Defaults are guesses: no device Thimsy's Linux build supports today has a fan.
// TODO(Phase 0): fill device.json's fan block for the first device with a fan (the PWM node, its
// pwm_enable values, the lowest PWM that turns the fan, the CPU's thermal zone), and check that
// these curves keep it below its throttling point.
struct Config {
    std::string pwm;          // the PWM file, 0..255
    std::string enable;       // pwm<N>_enable, or "" when the driver has none
    int manualEnable = 1;     // the value that gives the session the PWM
    int autoEnable = -1;      // the value that gives it back to the kernel; -1: none
    int min = 0;              // the lowest PWM that turns the fan (a percent above 0 starts here)
    int max = 255;
    std::string sensor;       // a temperature file in millidegrees C
    std::map<std::string, std::vector<Point>> curves;   // by mode: "cool", "auto"
};

// The built-in curves (guesses, as above).
const std::vector<Point>& defaultCool();
const std::vector<Point>& defaultAuto();

// The block as device.json gives it; false with *err when the device has no usable fan. sysfs finds
// the hwmon and the thermal zone by name ("hwmon", "thermal_zone"); "pwm" and "sensor" may be
// absolute paths instead. With no sensor the top-level thermal.sensor (the importer's) is used.
bool parseConfig(const json::Value& device, const Sysfs& sysfs, Config* out, std::string* err);

// The PWM for a percent of the range (0 is off).
int pwmForPercent(const Config& c, int percent);
// The curve's percent at a temperature (millidegrees): linear between points, the first point's
// below it, the last's above it.
int percentAt(const std::vector<Point>& curve, int milliC);
// The PWM the loop sets: the curve's at milliC, except that a fall below lastPwm waits until the
// temperature is kHysteresisMilliC lower. lastPwm < 0: nothing set yet.
int loopPwm(const Config& c, const std::vector<Point>& curve, int milliC, int lastPwm);

}  // namespace fan

std::unique_ptr<Module> makeFanModule();

}  // namespace session
}  // namespace thimsy
