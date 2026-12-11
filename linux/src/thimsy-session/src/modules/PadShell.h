// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The PadShell module (PADD-ACTIONS, W40-D5c; linux/docs/session.md "Button actions"; DECISIONS.md
// CU-W40-D5-10): Custom Button Actions' Run Shell Command on Linux. On Android gammapad runs the
// command itself; on Linux padd runs as root, so it never does (OQ-ACTIONS): it writes the command
// to sys.thimsy.padd.shell and asks "pad-shell", and this module runs it.
//
//   - As an ordinary user, never root: uid and gid 1000 with no other group and no_new_privs
//     (io/Privileges.h's asNano form), whatever OA-27's switch says for Nano, since the command is
//     whatever the user typed on the pad's editor.
//   - Under the shell gate's rules (Nano's ShellGate, IMPLEMENTATION.md B.5): the program it starts
//     is thimsy-pad-shell, Nano's own small program linked with the gate, which runs the command
//     with system(); a command the gate refuses ends with 127, as a missing program does, and the
//     gate logs its shape. The session (MIT) reads the command as data and never parses it.
//   - Through a queue: one command at a time, in the order the presses came; up to kQueueMax wait,
//     and a press past that is refused ("error:busy"). Each is killed after kTimeoutMs (its process
//     group), nice 10, idle I/O, oom_score_adj 500.
//   - Its output goes to /run/thimsy/log/pad-shell.log; how it ended goes to the session's log.
//   - The command is read from the key when the request comes and the key is cleared, so a press
//     the key lost to a quicker one runs nothing rather than the other command twice.
//
// Fake hardware (--fake-hw): the tool directory's thimsy-pad-shell, as the session's user.
// Nothing per frame: a timer runs only while a command runs.
#pragma once

#include <sys/types.h>

#include <deque>
#include <functional>
#include <memory>
#include <string>

#include "core/Module.h"
#include "io/Proc.h"

namespace thimsy {
namespace session {

std::unique_ptr<Module> makePadShellModule();

namespace padshell {

constexpr const char* kBinary = "/usr/bin/thimsy-pad-shell";
constexpr const char* kLogFile = "/run/thimsy/log/pad-shell.log";
constexpr uid_t kUid = 1000;
constexpr gid_t kGid = 1000;
constexpr int kNice = 10;
constexpr int kOomScoreAdj = 500;
constexpr Ms kTimeoutMs = 30000;
constexpr size_t kQueueMax = 4;
// The store keeps at most 91 bytes for the key (config.h kMaxValueLength); the editor stores the
// command in a key of the same limit, so this only guards the module itself.
constexpr size_t kCommandMax = 91;

// How a command ended, for the log: "exit <n>", "refused or not found (127)", "signal <n>",
// "timed out", "could not drop to an ordinary user (126)".
std::string endText(int waitStatus, bool timedOut);

}  // namespace padshell

// The program's spawn for one command: argv, its log, nice, idle I/O, its own process group, and in
// the child the drop to the ordinary user (dropToUser false under --fake-hw, which runs as the
// session's own user).
SpawnSpec padShellSpec(const std::string& binary, const std::string& command, const std::string& logFile,
                       bool dropToUser);

class PadShellModule : public Module {
 public:
    // kill: SIGKILL to a command's process group; null for the real one (none under --fake-hw).
    explicit PadShellModule(std::function<void(pid_t)> kill = nullptr);
    const char* name() const override { return "PadShell"; }
    void declare(Declarations& d) override;
    bool start(Context& ctx) override;
    void stop(Context& ctx) override;
    std::string onRequest(Context& ctx, const Request& r) override;
    void onTimer(Context& ctx, int id) override;

    // For tests.
    pid_t pid() const { return pid_; }
    size_t waiting() const { return queue_.size(); }

 private:
    enum Timer { kTimeout = 1 };
    void runNext(Context& ctx);
    void ended(Context& ctx, pid_t pid, int waitStatus);

    std::function<void(pid_t)> kill_;
    std::deque<std::string> queue_;
    pid_t pid_ = -1;
    std::string running_;
    bool timedOut_ = false;
};

}  // namespace session
}  // namespace thimsy
