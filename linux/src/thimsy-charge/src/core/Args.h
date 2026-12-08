// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-charge's command line and exit codes. thimsy-session's Charge module starts it with the
// device's facts and reads the exit code (modules/Charge.h, which writes the codes again).
//
//   thimsy-charge [--rotation 0|90|180|270] [--power-key NAME] [--card /dev/dri/cardN]
//                 [--screen-ms N] [--hold-ms N] [--unplug-ms N] [--poll-ms N] [--suspend]
//
// THIMSY_ROOT (the session passes it under --root) prefixes every path it opens.
#pragma once

#include <string>
#include <vector>

#include "core/Charge.h"

namespace thimsy {
namespace charge {

constexpr int kExitBoot = 0;       // Power held: the normal boot goes on
constexpr int kExitError = 1;      // no panel or no power key: the session boots on
constexpr int kExitUsage = 2;
constexpr int kExitPowerOff = 3;   // the charger stayed out: power off

struct Args {
    ChargeConfig config;
    int rotation = 0;
    std::string powerKey;   // the power key's input name (device.json power.key.match.name); "": any KEY_POWER
    std::string card;       // "": the first DRM card with a connected panel
};

// False with *err for an unknown option, a missing value, or a value out of range.
bool parseArgs(const std::vector<std::string>& argv, Args* out, std::string* err);

}  // namespace charge
}  // namespace thimsy
