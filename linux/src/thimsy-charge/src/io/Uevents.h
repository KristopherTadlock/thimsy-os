// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The kernel's uevents (NETLINK_KOBJECT_UEVENT, group 1), parsed with libthimsy's parser
// (thimsy/uevent.h): a plug change or a level the driver reports wakes the loop at once, instead of
// waiting for the 30 s read. Without the socket (it could not be opened) the timed reads carry on.
#pragma once

#include <string>

namespace thimsy {
namespace charge {

class UeventSocket {
 public:
    UeventSocket() = default;
    ~UeventSocket();
    UeventSocket(const UeventSocket&) = delete;
    UeventSocket& operator=(const UeventSocket&) = delete;

    bool open(std::string* err);
    int fd() const { return fd_; }
    // Reads every pending message; true when one was of the power_supply subsystem.
    bool drainPowerSupply();

 private:
    int fd_ = -1;
};

}  // namespace charge
}  // namespace thimsy
