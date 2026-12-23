// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The list of the input devices thimsy-padd made, which thimsy-session reads to know them from a
// device somebody else made through /dev/uinput (ROOT-ORDERS-5; docs/linux/controls.md 4.14).
//
// /run/thimsy/input/devices, one line for each device: "<input name> <kind>", as "input37 pad". The
// input name is the kernel's own (UI_GET_SYSNAME): a counter that no two devices of one boot share,
// unlike the event node's number, and that no device can choose, unlike its name, its ids or its
// phys. The folder is root's, so only padd writes the list. Header only.
#pragma once

#include <map>
#include <string>
#include <string_view>

namespace thimsy {
namespace padd {

inline constexpr const char* kInputDevicesFile = "devices";   // in kInputDir (padd_protocol.h)

enum class DeviceKind {
    Pad,     // a player's device (Thimsy Gamepad, Thimsy Player 2 to 16): a game writes its force feedback to it
    Keys,    // Thimsy Keys
    Mouse,   // Thimsy Virtual Mouse
};

using InputDeviceList = std::map<std::string, DeviceKind>;

// "input" and digits: a device's own name in sysfs.
inline bool isInputName(std::string_view s) {
    return s.size() > 5 && s.size() <= 16 && s.substr(0, 5) == "input" &&
           s.find_first_not_of("0123456789", 5) == std::string_view::npos;
}

// Entries whose name is not an input name (a device whose name padd could not read) are left out.
inline std::string inputDevicesText(const InputDeviceList& devices) {
    std::string out;
    for (const auto& d : devices) {
        if (!isInputName(d.first)) continue;
        const char* kind = d.second == DeviceKind::Pad ? "pad" : d.second == DeviceKind::Keys ? "keys" : "mouse";
        out += d.first + " " + kind + "\n";
    }
    return out;
}

// A line that is not exactly the form above is not a device of padd's.
inline InputDeviceList parseInputDevices(std::string_view text) {
    InputDeviceList out;
    while (!text.empty()) {
        const size_t nl = text.find('\n');
        const std::string_view line = text.substr(0, nl);
        text = nl == std::string_view::npos ? std::string_view() : text.substr(nl + 1);
        const size_t sp = line.find(' ');
        if (sp == std::string_view::npos || !isInputName(line.substr(0, sp))) continue;
        const std::string_view kind = line.substr(sp + 1);
        const std::string name(line.substr(0, sp));
        if (kind == "pad") out[name] = DeviceKind::Pad;
        else if (kind == "keys") out[name] = DeviceKind::Keys;
        else if (kind == "mouse") out[name] = DeviceKind::Mouse;
    }
    return out;
}

}  // namespace padd
}  // namespace thimsy
