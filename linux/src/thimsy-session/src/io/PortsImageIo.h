// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The system calls and programs of the ports' image (core/PortsImage.h has the steps): the loop device,
// the mounts, the room, e2fsprogs. Everything here may block, so it runs in a child of the session; only
// unmountPorts is for the session itself, and bounded.
#pragma once

#include <functional>
#include <memory>
#include <string>

#include "core/PortsImage.h"

namespace thimsy {
namespace session {
namespace portsimage {

// tool: a program's path (Services::tool). log gets what the steps say, toolLog what the programs print.
std::unique_ptr<PortsIo> makeRealPortsIo(std::function<std::string(const std::string&)> tool,
                                         std::function<void(const std::string&)> log, std::string toolLog);

// umount2(at) with EBUSY tried again until waitMs have passed, then a wait (as long at most) for the loop
// device to be free: only then can the drive that holds the file go. 0 or an errno value; a folder where
// nothing is mounted is 0.
int unmountImage(const std::string& at, int waitMs);
// Gone at once, whoever has files open (the drive was pulled).
int detachImage(const std::string& at);

}  // namespace portsimage
}  // namespace session
}  // namespace thimsy
