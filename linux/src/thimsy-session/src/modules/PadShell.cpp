// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/PadShell.h"

#include <signal.h>
#include <sys/wait.h>

#include <string>
#include <utility>

#include "core/LaunchViews.h"
#include "io/Privileges.h"
#include "thimsy/padd_protocol.h"

namespace thimsy {
namespace session {

namespace pp = thimsy::padd;

namespace padshell {

std::string endText(int waitStatus, bool timedOut) {
    if (timedOut) return "timed out after " + std::to_string(kTimeoutMs / 1000) + " s";
    if (WIFSIGNALED(waitStatus)) return "signal " + std::to_string(WTERMSIG(waitStatus));
    const int code = WIFEXITED(waitStatus) ? WEXITSTATUS(waitStatus) : -1;
    // Proc.h: 126 is the child failing before exec (here the drop to the ordinary user); 127 the
    // exec failing, or the shell gate refusing the command (its system() answers 127).
    if (code == 126) return "could not drop to an ordinary user (126)";
    if (code == 127) return "refused by the shell gate or not found (127)";
    return "exit " + std::to_string(code);
}

}  // namespace padshell

SpawnSpec padShellSpec(const std::string& binary, const std::string& command, const std::string& logFile,
                       bool dropToUser) {
    SpawnSpec s;
    s.argv = {binary, command};
    s.env = {std::string("HOME=") + kStorageDir};   // init's "/" is read-only
    s.logFile = logFile;
    s.newSession = true;   // its own process group, so the timeout's kill reaches all of it
    s.nice = padshell::kNice;
    s.oomScoreAdj = padshell::kOomScoreAdj;
    s.ioprioIdle = true;
    if (dropToUser) {
        s.preExec = [](std::string* err) -> bool {
            // An ordinary user whatever OA-27's switch says for Nano: the command is the user's text.
            return dropPrivileges(true, padshell::kUid, padshell::kGid, err);
        };
    }
    return s;
}

PadShellModule::PadShellModule(std::function<void(pid_t)> kill) : kill_(std::move(kill)) {}

void PadShellModule::declare(Declarations& d) { d.verb(pp::kPadShellVerb); }

bool PadShellModule::start(Context& ctx) {
    if (!kill_) {
        const bool fake = ctx.fakeHw();
        kill_ = [fake](pid_t pid) {
            if (pid > 1 && !fake) ::kill(-pid, SIGKILL);
        };
    }
    for (unsigned long long n = 0; n < pp::kPadShellKeys; ++n) ctx.store().set(pp::padShellKey(n), "");
    return true;
}

void PadShellModule::stop(Context& ctx) {
    ctx.cancelTimer(kTimeout);
    queue_.clear();
    if (pid_ > 0) kill_(pid_);
}

std::string PadShellModule::onRequest(Context& ctx, const Request& r) {
    if (!r.arg.empty()) return "error:pad-shell takes no argument";
    const std::string key = pp::padShellKey(pp::paddRequestNumber(r.seq + ":"));
    const std::string command = ctx.store().get(key);
    ctx.store().set(key, "");
    if (command.empty()) return "error:no command";
    if (command.size() > padshell::kCommandMax || command.find('\0') != std::string::npos) {
        ctx.log("refused a button action's command: too long or not text");
        return "error:bad command";
    }
    const size_t waiting = queue_.size() + (pid_ > 0 ? 1 : 0);
    if (waiting > padshell::kQueueMax) {
        ctx.log("refused a button action's command: " + std::to_string(waiting) + " already waiting");
        return "error:busy";
    }
    queue_.push_back(command);
    if (pid_ <= 0) runNext(ctx);
    return "ok";
}

void PadShellModule::runNext(Context& ctx) {
    while (pid_ <= 0 && !queue_.empty()) {
        running_ = std::move(queue_.front());
        queue_.pop_front();
        const bool fake = ctx.fakeHw();
        const std::string binary = fake ? ctx.tool("thimsy-pad-shell") : padshell::kBinary;
        timedOut_ = false;
        pid_ = ctx.spawn(padShellSpec(binary, running_, ctx.path(padshell::kLogFile), !fake),
                         [this, &ctx](pid_t pid, int status) { ended(ctx, pid, status); });
        if (pid_ <= 0) {
            pid_ = -1;
            ctx.log("could not start a button action's command");
            continue;
        }
        // The command is the user's own text from the pad's editor: logged by its length only.
        ctx.log("button action's command started (" + std::to_string(running_.size()) + " bytes), pid " +
                std::to_string(pid_));
        ctx.setTimerIn(kTimeout, padshell::kTimeoutMs);
    }
}

void PadShellModule::onTimer(Context& ctx, int id) {
    if (id != kTimeout || pid_ <= 0) return;
    timedOut_ = true;
    ctx.log("button action's command passed " + std::to_string(padshell::kTimeoutMs / 1000) + " s: killed");
    kill_(pid_);
}

void PadShellModule::ended(Context& ctx, pid_t pid, int waitStatus) {
    if (pid != pid_) return;
    ctx.cancelTimer(kTimeout);
    ctx.log("button action's command ended: " + padshell::endText(waitStatus, timedOut_));
    pid_ = -1;
    running_.clear();
    runNext(ctx);
}

std::unique_ptr<Module> makePadShellModule() { return std::unique_ptr<Module>(new PadShellModule()); }

}  // namespace session
}  // namespace thimsy
