// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The swap file's folder on the games drive and its cover (DECISIONS.md CU-MEMORY): everything but
// thimsy-swap finds an empty, read-only folder there. thimsy-swap mounts it on the drive in the main
// system; the other views of the drive (a launch, Syncthing, a USB slot) follow what is mounted on it
// (io/LaunchViews.h). Before a file is made each view of each program is looked at. Pure.
#pragma once

#include <sys/mount.h>

#include <string>

namespace thimsy {
namespace session {

constexpr const char* kSwapFolder = ".thimsy-swap";
constexpr unsigned long kSwapCoverFlags = MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC;
constexpr const char* kSwapCoverOptions = "size=4k,nr_inodes=4,mode=0555";

inline std::string swapFolderOf(const std::string& drive) { return drive + "/" + kSwapFolder; }

// The drive that may hold the swap file, from volumes.json's text: the boot card's mounted, writable
// exFAT drive. "" when there is none.
std::string swapDriveOf(const std::string& volumesJson);

// The first mount of the drive in this mountinfo text (/proc/<pid>/mountinfo) through which the swap
// folder can be reached, "" when each has its cover. `device` is the drive's "major:minor".
std::string uncoveredMount(const std::string& mountinfo, const std::string& device);

}  // namespace session
}  // namespace thimsy
