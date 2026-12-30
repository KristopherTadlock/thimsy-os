// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// What of the system's is on a drive, hidden from the programs that run on this device (linux/docs/programs.md
// 4.2): the folder Linux/, and PortMaster's image file, which a port could otherwise write under its own mount.
// A launch and Syncthing's daemon have a cover over each in their own mount namespace, so nobody else's view
// of the drive changes, and a folder in use by the session has none.
//
// A drive with a cover on it does not leave such a namespace when the session unmounts it, and the kernel
// does not say so: the unmount succeeds although a program still has a file open there. So the session takes
// the covers off before each unmount (Module::coverDrive), and puts them back when the drive stays. A drive that is
// mounted while programs run comes to them without covers, and gets them then.
#pragma once

#include <sys/types.h>

#include <string>
#include <vector>

namespace thimsy {
namespace session {

// In the caller's own mount namespace, as root. What is not there gets no cover. 0 or an errno value.
int coverDrive(const std::string& drive);
void uncoverDrive(const std::string& drive);

// The same in the mount namespaces these processes have, but never in the caller's own. It waits a second at most.
void coverDriveOf(const std::vector<pid_t>& pids, const std::string& drive, bool on);

}  // namespace session
}  // namespace thimsy
