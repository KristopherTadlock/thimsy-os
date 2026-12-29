// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Wlan: a USB Wi-Fi stick's driver, Wi-Fi on the interface that is there, and whether the device has
// Wi-Fi at all.
//
// The driver: nothing in the image loads a module for a device that is plugged in, so this module
// does it for USB Wi-Fi sticks and for nothing else (core/UsbWifi.h: a fixed list of drivers, found by
// the kernel's modules.alias). At the start, once the uevents are open, it looks at the USB
// interfaces that have no driver yet; from then on at each one that is plugged in.
//
// Wi-Fi itself: when a wlan interface comes or goes and Wi-Fi is on, it asks for "wifi:follow"
// (the Radios module: D30net follow) kFollowMs later, so a stick that drops off the bus and comes
// back asks once. That starts Wi-Fi on a stick just plugged in and stops it when the stick is
// pulled. During the boot D30net's own start does this, so what comes before rcD has finished is
// asked for when it has.
//
// And the key, for Nano's menus (sys.thimsy.net.wifi, which Cap::Wifi reads):
// "1" with Wi-Fi, "0" without. Nano hides its Wi-Fi rows only on "0", so the key stays unset until
// this module is sure. Found at run time, never from the device's model: a USB Wi-Fi stick counts.
//
//   - At the start: a wlan interface, or a chip on the SDIO bus (handhelds' built-in Wi-Fi; a memory
//     card is never on it), is Wi-Fi, also while its driver loads or after it failed. With neither,
//     the module looks again after kSettleMs, twice as long as D30net waits for wlan0, and says "0"
//     only then. While the drivers that load after the menu are still to come (core/LateDrivers.h) it
//     says nothing and looks again: one of them gives a built-in chip its power.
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
constexpr Ms kFollowMs = 500;
constexpr const char* kSwitchKey = "persist.thimsy.wifi.enabled";   // Nano's Wi-Fi switch
}  // namespace wlan

std::unique_ptr<Module> makeWlanModule();

}  // namespace session
}  // namespace thimsy
