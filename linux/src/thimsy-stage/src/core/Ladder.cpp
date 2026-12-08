// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Ladder.h"

#include <signal.h>

namespace thimsy {
namespace stage {

const char* toString(Ladder::Step s) {
    switch (s) {
        case Ladder::Step::Idle: return "idle";
        case Ladder::Step::Graceful: return "graceful";
        case Ladder::Step::Term: return "term";
        case Ladder::Step::Killed: return "killed";
        case Ladder::Step::GaveUp: return "gave-up";
        case Ladder::Step::Done: return "done";
    }
    return "?";
}

Ladder::Ladder(LadderConfig config, bool retroarchStdin, bool haveCgroup)
    : config_(config), retroarchStdin_(retroarchStdin), haveCgroup_(haveCgroup) {}

Acts Ladder::close(Ms now) {
    if (step_ != Step::Idle) return {};
    Acts out;
    step_ = Step::Graceful;
    deadline_ = now + config_.graceMs;
    if (retroarchStdin_) {
        out.push_back(Act::log("close: QUIT on RetroArch's stdin"));
        out.push_back(Act::writeRa("QUIT"));
    } else {
        out.push_back(Act::log("close: SIGTERM to the game's process group"));
        out.push_back(Act::signalGame(SIGTERM));
    }
    return out;
}

Acts Ladder::kill(Ms now, const char* why) {
    Acts out;
    step_ = Step::Killed;
    deadline_ = now + config_.unkillableMs;
    if (haveCgroup_) {
        out.push_back(Act::log(std::string(why) + ": cgroup.kill"));
        out.push_back(Act::cgroupKill());
    } else {
        out.push_back(Act::log(std::string(why) + ": SIGKILL to the game's process group (no cgroup)"));
        out.push_back(Act::signalGame(SIGKILL));
    }
    return out;
}

Acts Ladder::closeNow(Ms now) {
    if (step_ == Step::Killed || step_ == Step::GaveUp || step_ == Step::Done) return {};
    return kill(now, "close now (Close Game: no QUIT, key or SIGTERM)");
}

Acts Ladder::mainExited(Ms now) {
    if (step_ == Step::Killed || step_ == Step::GaveUp || step_ == Step::Done) return {};
    if (!haveCgroup_) {
        // Nothing to sweep up without a cgroup: the group's other members get the same SIGKILL.
        step_ = Step::Killed;
        deadline_ = kNever;
        return {Act::log("the game's main process ended; SIGKILL to what is left of its group"),
                Act::signalGame(SIGKILL)};
    }
    return kill(now, "the game's main process ended");
}

void Ladder::finished() {
    step_ = Step::Done;
    deadline_ = kNever;
}

Acts Ladder::onTick(Ms now) {
    if (now < deadline_) return {};
    switch (step_) {
        case Step::Graceful: {
            step_ = Step::Term;
            deadline_ = now + config_.termMs;
            return {Act::log("close: no exit after the graceful step; SIGCONT and SIGTERM to the group"),
                    Act::signalGame(SIGCONT), Act::signalGame(SIGTERM)};
        }
        case Step::Term:
            return kill(now, "close: still running after SIGTERM");
        case Step::Killed:
            step_ = Step::GaveUp;
            deadline_ = kNever;
            return {Act::log("the game's cgroup did not empty after the kill: giving up (unkillable; the "
                             "session's guard 4 and the forced power hold take over)")};
        default:
            deadline_ = kNever;
            return {};
    }
}

}  // namespace stage
}  // namespace thimsy
