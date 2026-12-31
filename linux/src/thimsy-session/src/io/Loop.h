// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// A file on a free loop device, for a mount of it: Syncthing's pack and the ports' image of an older
// system (read-only, core/PortsFolder.h) and the programs on the games drive (io/ProgramMounts.h).
#pragma once

#include <string>

namespace thimsy {
namespace session {

// The loop device's descriptor with its node in *dev, or -1 with *err. The kernel frees the device once
// nothing uses it (LO_FLAGS_AUTOCLEAR): mount *dev, then close the descriptor; closing it without a mount
// frees the device at once. A writable file is read and written with direct I/O, so nothing of it is held
// in memory twice; the kernel goes through the page cache by itself where the file cannot do that. A link
// in its place is refused.
int attachLoop(const std::string& file, bool readOnly, std::string* dev, std::string* err);
// The same for a file that is open already, which stays the caller's to close; `file` names it in messages.
// directIo as above, also for a file that is only read.
int attachLoop(int backing, const std::string& file, bool readOnly, bool directIo, std::string* dev,
               std::string* err);

// The file behind the loop device `dev` ("/dev/loop0"), from sysfs; "" when it is free or no loop device.
std::string loopFile(const std::string& sysfsBlock, const std::string& dev);

}  // namespace session
}  // namespace thimsy
