// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The driver of a USB Wi-Fi stick (DECISIONS.md REFACTORING, "a USB Wi-Fi stick works when it is
// plugged in"). The image runs no udev and no mdev, so nothing loads a module for a device that is
// plugged in; modules/Wlan.cpp does it for Wi-Fi sticks, by these rules.
//
// A USB device can claim to be anything, so its word alone loads nothing: drivers() is the whole list
// of modules a plugged-in device can bring in, and only a line of the kernel's own modules.alias that
// gives the device's id to one of them does. The module is then loaded by its name from the list; no
// text the device sent is given to a program.
//
// Pure: tests/usb_wifi_test.cpp.
#pragma once

#include <string>
#include <vector>

namespace thimsy {
namespace session {
namespace usbwifi {

// The USB Wi-Fi drivers, by module name: those the image has firmware for (the Wi-Fi components of
// the catalog's usb-adapters pack, catalog/components.json) and those that need none. One a family's
// kernel does not build has no line in its modules.alias, and one built in needs no loading.
// linux/tests/test_usb_wifi.py holds the list to the catalog.
const std::vector<std::string>& drivers();

struct Alias {
    std::string pattern;   // "usb:v0BDApC811d*dc*dsc*dp*icFFiscFFipFFin*"
    std::string module;    // "rtw88_8821cu"
};

// The lines of a modules.alias that give a USB id to one of drivers(); every other line is dropped.
std::vector<Alias> parseAliases(const std::string& text);

// What the kernel gives a USB interface as its MODALIAS: "usb:v", then letters, digits and ':' only.
bool isUsbModalias(const std::string& s);

// The drivers for an interface's modalias, each once, in modules.alias's order. Empty for one that is
// no Wi-Fi stick of drivers().
std::vector<std::string> driversFor(const std::vector<Alias>& aliases, const std::string& modalias);

}  // namespace usbwifi
}  // namespace session
}  // namespace thimsy
