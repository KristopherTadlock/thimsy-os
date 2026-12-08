// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/Uevents.h"

#include <errno.h>
#include <linux/netlink.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <string>

#include "thimsy/uevent.h"

namespace thimsy {
namespace charge {

UeventSocket::~UeventSocket() {
    if (fd_ >= 0) close(fd_);
}

bool UeventSocket::open(std::string* err) {
    fd_ = socket(AF_NETLINK, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
    if (fd_ < 0) {
        if (err) *err = std::string("uevent socket: ") + strerror(errno);
        return false;
    }
    struct sockaddr_nl addr;
    memset(&addr, 0, sizeof addr);
    addr.nl_family = AF_NETLINK;
    addr.nl_groups = 1;   // the kernel's own messages
    if (bind(fd_, reinterpret_cast<struct sockaddr*>(&addr), sizeof addr) != 0) {
        if (err) *err = std::string("uevent bind: ") + strerror(errno);
        close(fd_);
        fd_ = -1;
        return false;
    }
    return true;
}

bool UeventSocket::drainPowerSupply() {
    bool power = false;
    char buf[8192];
    for (;;) {
        const ssize_t n = recv(fd_, buf, sizeof buf, 0);
        if (n <= 0) break;   // EAGAIN: all read
        Uevent ev;
        if (parseUevent(buf, static_cast<size_t>(n), &ev) && ev.subsystem == "power_supply") power = true;
    }
    return power;
}

}  // namespace charge
}  // namespace thimsy
