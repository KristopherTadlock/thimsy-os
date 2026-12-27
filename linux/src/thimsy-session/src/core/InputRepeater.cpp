// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/InputRepeater.h"

#include <linux/input-event-codes.h>
#include <stdlib.h>

#include <vector>

namespace thimsy {
namespace session {
namespace {

const char* const kCapKeys[] = {"PROP", "EV", "KEY", "REL", "ABS"};

InputRepeater::Env capsOf(const InputRepeater::Env& device) {
    InputRepeater::Env out;
    for (const char* key : kCapKeys) {
        const auto it = device.find(key);
        if (it != device.end()) out[key] = it->second;
    }
    return out;
}

// One bit of the kernel's bitmap text: hexadecimal longs, the highest first, "7cdb 0 0 0 0".
bool bitSet(const InputRepeater::Env& device, const char* key, unsigned bit) {
    const auto it = device.find(key);
    if (it == device.end()) return false;
    std::vector<unsigned long> words;
    const char* p = it->second.c_str();
    for (;;) {
        char* end = nullptr;
        const unsigned long v = strtoul(p, &end, 16);
        if (end == p) break;
        words.push_back(v);
        p = end;
    }
    const unsigned perLong = 8 * sizeof(unsigned long);
    const size_t fromLow = bit / perLong;
    return fromLow < words.size() && ((words[words.size() - 1 - fromLow] >> (bit % perLong)) & 1) != 0;
}

void field(std::string* msg, const std::string& key, const std::string& value) {
    *msg += key + "=" + value;
    msg->push_back('\0');
}

// The kernel's form: "add@/devices/...", then each KEY=VALUE, every one ended by a NUL.
std::string message(const Uevent& ev, const InputRepeater::Env& caps) {
    std::string msg = ev.action + "@" + ev.devpath;
    msg.push_back('\0');
    InputRepeater::Env env = ev.env;
    env["ACTION"] = ev.action;     // libudev-zero refuses a message without these four
    env["DEVPATH"] = ev.devpath;
    env["SUBSYSTEM"] = ev.subsystem;
    env.emplace("SEQNUM", "0");
    for (const auto& c : caps) env[c.first] = c.second;
    for (const auto& e : env) field(&msg, e.first, e.second);
    return msg;
}

}  // namespace

bool InputRepeater::isEventNode(const std::string& devname) {
    static const std::string kPrefix = "input/event";
    return devname.size() > kPrefix.size() && devname.compare(0, kPrefix.size(), kPrefix) == 0 &&
           devname.find_first_not_of("0123456789", kPrefix.size()) == std::string::npos;
}

bool InputRepeater::isJoystick(const Env& device) {
    if (!bitSet(device, "EV", EV_ABS)) return false;
    const bool pad = bitSet(device, "KEY", BTN_SELECT) || bitSet(device, "KEY", BTN_START) ||
                     bitSet(device, "KEY", BTN_TL) || bitSet(device, "KEY", BTN_TR);
    return pad && !bitSet(device, "KEY", BTN_TOUCH);
}

void InputRepeater::present(const std::string& devname, const Env& device) {
    if (!isEventNode(devname) || isJoystick(device) || !device.count("EV")) return;
    nodes_.emplace(devname, Node{capsOf(device), std::string()});
}

void InputRepeater::added(const Uevent& ev, const Env& device) {
    if (ev.subsystem != "input" || !isEventNode(ev.devname)) return;
    nodes_.erase(ev.devname);   // a removal that was lost
    // No capabilities: the device has gone again before this was read.
    if (isJoystick(device) || !device.count("EV")) return;
    Node n{capsOf(device), std::string()};
    n.waiting = message(ev, n.caps);
    nodes_[ev.devname] = std::move(n);
}

std::string InputRepeater::ready(const std::string& devname) {
    const auto it = nodes_.find(devname);
    if (it == nodes_.end()) return {};
    std::string msg;
    msg.swap(it->second.waiting);
    return msg;
}

std::string InputRepeater::removed(const Uevent& ev) {
    const auto it = nodes_.find(ev.devname);
    if (ev.subsystem != "input" || it == nodes_.end()) return {};
    const std::string msg = message(ev, it->second.caps);
    nodes_.erase(it);
    return msg;
}

}  // namespace session
}  // namespace thimsy
