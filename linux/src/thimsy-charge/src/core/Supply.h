// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The power supplies, read from <root>/sys/class/power_supply (root is "" on a device, a test tree
// otherwise). The rules thimsy-session's Battery module follows, written again here (a program of
// its own): a supply whose scope is Device (a pad's battery) is not the console's; the battery is the
// first present supply of type Battery by name; its level is capacity, else charge_now /
// charge_full, else energy_now / energy_full; outside power is any other supply online (1, or 2 for
// USB PD on some drivers), or, where no such supply says, the battery's status Charging or Full. Read
// again in full each time, so a battery whose driver loads after the start is found (Thimsy's "?" fix on Android).
#pragma once

#include <string>

#include "core/Charge.h"

namespace thimsy {
namespace charge {

Reading readSupply(const std::string& root);

}  // namespace charge
}  // namespace thimsy
