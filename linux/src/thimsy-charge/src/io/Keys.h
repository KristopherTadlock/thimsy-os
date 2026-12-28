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
    // Power was already down at open(): its press came before this program and is never read as an
    // event. Not a hold that began before the device went off (the one that shut it down, with a
    // charger in): the RK817's driver reports the key from its interrupts only, and the kernel clears
    // those from before it started, so such a hold reads as up. A key whose driver reports its level
    // at the start (gpio-keys) would read as down: a board with one needs a rule of its own here.
    bool downAtOpen() const { return downAtOpen_; }
    const std::vector<int>& fds() const { return fds_; }
    // Reads what fd has pending: onKey(true) for a press of KEY_POWER, onKey(false) for a release;
    // autorepeats are dropped. False when the device failed (read() gave an error other than EAGAIN
    // or EINTR, such as ENODEV once it went away): drop it.
    bool read(int fd, const std::function<void(bool down)>& onKey);
    // Gives fd back (ungrab, close) and forgets it, so poll() does not wake for it again.
    void drop(int fd);

 private:
    std::vector<int> fds_;
    bool downAtOpen_ = false;
};

}  // namespace charge
}  // namespace thimsy
