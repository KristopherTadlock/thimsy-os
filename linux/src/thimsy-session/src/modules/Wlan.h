// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Wlan: whether the device has Wi-Fi, for Nano's menus (sys.thimsy.net.wifi, which Cap::Wifi reads):
// "1" with Wi-Fi, "0" without. Nano hides its Wi-Fi rows only on "0", so the key stays unset until
// this module is sure. Found at run time, never from the device's model: a USB Wi-Fi stick counts.
//
//   - At the start: a wlan interface, or a chip on the SDIO bus (handhelds' built-in Wi-Fi; a memory
//     card is never on it), is Wi-Fi, also while its driver loads or after it failed. With neither,
//     the module looks again after kSettleMs, twice as long as D30net waits for wlan0, and says "0"
//     only then.
//   - A wlan interface that appears later (a stick, a slow driver) is "1" at once.
//   - One that goes makes the key "0" again only where the first look found none, after kSettleMs (a
//     stick is off the bus for a moment on a wake). A device that had Wi-Fi at the start keeps "1" when
//     the interface goes: its driver crashed.
//
// Wi-Fi turned off (D30net stop) keeps the interface, so it keeps "1".
#pragma once

#include <memory>

#include "core/Module.h"

namespace thimsy {
namespace session {

namespace wlan {
constexpr const char* kKey = "sys.thimsy.net.wifi";
constexpr Ms kSettleMs = 10000;
}  // namespace wlan

std::unique_ptr<Module> makeWlanModule();

}  // namespace session
}  // namespace thimsy
