// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Processes the stage starts itself (the overlay; RESCUE's thimsy-rescue later) and the pidfd it
// watches the game through. The game itself is forked by the session (overlay.md 4.1: only the
// session can give a port the uinput group), never here.
#pragma once

#include <sys/types.h>

#include <cstdint>
#include <string>
#include <vector>

namespace thimsy {
namespace stage {

struct ChildSpec {
    std::vector<std::string> argv;   // argv[0]: a path, or a name looked up in PATH
    std::vector<std::string> env;    // NAME=VALUE entries added to (or replacing) the stage's own
    std::string logFile;             // stdout and stderr appended here; "" = /dev/null
    int keepFd = -1;                 // a descriptor of the stage's the child inherits ...
    int keepAs = -1;                 // ... as this number (DUAL-1's lease for the overlay); -1: none
};

// fork and exec in a new session (its own process group, so a signal to -pid reaches its helpers).
// The child's signal mask and dispositions are reset (the stage reads signals through signalfd).
// It inherits the stage's RLIMIT_RTPRIO (the session gives the stage 2, for the overlay's
// SCHED_FIFO 2, overlay.md 4.1). Returns the pid, or -1 with *err.
pid_t spawnChild(const ChildSpec& spec, std::string* err);

// A pidfd (Linux 5.3); -1 when the kernel has none.
int pidfdOpen(pid_t pid);

// /proc/<pid>/stat's text: utime + stime, in clock ticks; -1 when it cannot be read as one. The name in
// brackets may hold spaces and brackets.
int64_t parseStatTicks(const std::string& text);
// The processor time a process has used, in microseconds; -1 when it cannot be read. For a launch with no
// cgroup (Cgroup::cpuUsec has the whole launch's).
int64_t processCpuUsec(pid_t pid);

// "HDMI-A-1" -> the first <sysfsRoot>/class/drm/card<N>-HDMI-A-1/status; "" when none.
std::string connectorStatusPath(const std::string& sysfsRoot, const std::string& connector);
// The status file's first word is "connected"; false when it is not or cannot be read.
bool connectorConnected(const std::string& statusPath);

// Splits a command line on spaces (no quoting: the stage's own --overlay value).
std::vector<std::string> splitWords(const std::string& line);

// Today's date as YYYY-MM-DD (local time).
std::string todayDate();

}  // namespace stage
}  // namespace thimsy
