// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Is there enough power to change the system? /sys/class/power_supply as the kernel has it, any driver:
// a battery by its type (one of a controller or a pen, scope Device, is not the handheld's), a charger by
// "online" of anything that is no battery.
#pragma once

#include <string>

namespace thimsy {
namespace update {

struct PowerState {
    int percent = -1;       // the battery's, -1 when there is none or it does not say
    bool charger = false;
    // Too little for what is to come: a battery under floorPercent and no charger. A device that says
    // nothing of its battery is not held up.
    bool tooLow(int floorPercent) const { return percent >= 0 && percent < floorPercent && !charger; }
};

PowerState readPower(const std::string& root);   // root: a prefix for /sys ("" on a unit)

}  // namespace update
}  // namespace thimsy
