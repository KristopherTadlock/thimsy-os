// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Processes: start (fork and exec, with a hook run in the child before exec), wait, signal, and
// watch a process that is not our child (pidfd).
#pragma once

#include <sys/types.h>

#include <functional>
#include <string>
#include <vector>

namespace thimsy {
namespace session {

struct SpawnSpec {
    std::vector<std::string> argv;   // argv[0] is the program: a path, or a name looked up in PATH
    std::vector<std::string> env;    // extra NAME=VALUE entries
    std::string logFile;             // stdout and stderr appended here; empty: /dev/null
    // logFile is opened without O_CREAT: one that is not there gives /dev/null. For a log in a
    // folder of another user's (Nano's log/nano), which the caller has just made as that user's
    // (io/RunPaths.h giveFileIn): the child opens it as root before preExec drops its rights, and
    // root must never make a file of its own there (a name removed between the two stays gone).
    bool logMustExist = false;
    bool newSession = true;          // setsid(): its own process group (pgid == pid)
    // For a newSession this is also the session's own nice value, unless sessionNice names another: the
    // kernel shares a core between sessions first, so nice alone gives way to nothing outside its own
    // (thimsy/session_weight.h; CU-KERNEL-CLEAN-3). A program that makes a session of its own later
    // has the usual share there. Written while the child still is root, before preExec.
    int nice = 0;
    int sessionNice = 0;
    std::string procRoot;            // before /proc, for the session's nice value (the tests')
    int oomScoreAdj = 0;             // written when non-zero
    bool ioprioIdle = false;         // best-effort class, lowest level (gammaos-nano.rc's ioprio be 7)
    // The idle class: its reads and writes come after everybody else's. mq-deadline tells only the classes
    // apart, so there the level above gives way to nothing.
    bool ioprioLast = false;
    // Runs in the child before exec; false (with *err) makes the child exit 126 without exec.
    std::function<bool(std::string* err)> preExec;
};

// Starts the program. Returns its pid, or -1 with *err (fork failed). An exec failure shows as
// the child exiting 127, with the reason in the log file.
pid_t spawn(const SpawnSpec& spec, std::string* err = nullptr);

// Waits up to timeoutMs for a child, on its pidfd, so its end is seen at once (without one, before
// Linux 5.3, it looks every 5 ms). False when it has not ended by then: it is still a child, and
// the session's reap collects it later. *status as waitpid gives it. True with *status -1 when it is
// no child (any more).
bool waitChild(pid_t pid, int timeoutMs, int* status);

// How long runWait waits for a child to go after its SIGKILL. One stuck in the kernel (a driver that
// did not wake up, a dead card) takes the signal only when its call returns, which may be never.
constexpr int kKillWaitMs = 1000;

// Starts and waits up to timeoutMs (then SIGKILL to its group, and kKillWaitMs at most for its end:
// this never blocks for ever). Returns the exit status, 128 + the signal for a signal death or a
// timeout, or -1 if it could not be started.
int runWait(const SpawnSpec& spec, int timeoutMs, std::string* err = nullptr);

// For a child that never execs (a preExec that does the work and ends with _exit): closes the
// session's descriptors, which O_CLOEXEC does not do there. 0 to 2 stay.
void closeInherited();

// The nice value of the session a spawned process leads, against the other sessions (SpawnSpec::nice); 0
// is the usual share. False when it leads none (yet), or this kernel has no such value.
bool setSessionNice(pid_t pid, int nice, const std::string& procRoot = "");

// An exit status from waitpid as one number: the exit code, or -1 for a death by signal.
int exitCodeOf(int waitStatus);

bool alive(pid_t pid);
// The last line with text in it of a log a child wrote (its end is read, 4 KiB at most), cut to 300
// characters and without control characters; "" when there is none.
std::string lastLogLine(const std::string& path);
// A log's length now, 0 without one; and what was written to it since it had that length, the last max
// bytes of it at most (all of it when the log is shorter now: it was started anew). Neither follows a
// link nor waits on a FIFO: the log may be in nano's own folder.
off_t logSize(const std::string& path);
std::string logSince(const std::string& path, off_t from, size_t max);
// A pid read from a file ("123\n"); 0 when missing or malformed.
pid_t readPidFile(const std::string& path);
// /proc/<pid>/cmdline with NULs as spaces; empty if gone.
std::string cmdline(pid_t pid, const std::string& procRoot = "");
// The real uid of a process, from /proc/<pid>/status's Uid: line; false if gone or unreadable.
bool processUid(pid_t pid, uid_t* uid, const std::string& procRoot = "");
// A pidfd for any process (Linux 5.3+); -1 if unavailable.
int pidfdOpen(pid_t pid);

}  // namespace session
}  // namespace thimsy
