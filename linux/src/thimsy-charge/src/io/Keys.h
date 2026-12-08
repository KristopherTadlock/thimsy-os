// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The power key, taken from the session while the charge screen runs (DECISIONS.md
// CU-CHARGE-SCREEN-3): every input device whose name is device.json's power.key.match.name (or,
// with no name given, every one that reports KEY_POWER) is opened and grabbed (EVIOCGRAB), so
// thimsy-session's key handling sees no press (a short press would otherwise put the device to
// sleep) and its 7 s hold does not run. Closing the descriptors at exit gives the key back; the
// session ignores the release of a press it did not see (core/KeyMachine.h).
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace thimsy {
namespace charge {

class PowerKeys {
 public:
    PowerKeys() = default;
    ~PowerKeys();
    PowerKeys(const PowerKeys&) = delete;
    PowerKeys& operator=(const PowerKeys&) = delete;

    // Opens <root>/dev/input/event*; false (with *err) when no device matched.
    bool open(const std::string& root, const std::string& name, std::string* err);
    const std::vector<int>& fds() const { return fds_; }
    // Reads what fd has pending: onKey(true) for a press of KEY_POWER, onKey(false) for a release;
    // autorepeats are dropped.
    void read(int fd, const std::function<void(bool down)>& onKey);
    // True while KEY_POWER is held on any device (EVIOCGKEY).
    bool anyDown() const;

 private:
    std::vector<int> fds_;
};

}  // namespace charge
}  // namespace thimsy
