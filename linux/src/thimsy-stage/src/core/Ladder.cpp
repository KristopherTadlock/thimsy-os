// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Ladder.h"

#include <signal.h>

#include <utility>

#include "NanoRetroArchCmd.h"

namespace thimsy {
namespace stage {

const char* toString(Ladder::Step s) {
    switch (s) {
        case Ladder::Step::Idle: return "idle";
        case Ladder::Step::Graceful: return "graceful";
        case Ladder::Step::Term: return "term";
        case Ladder::Step::Clean: return "clean";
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
    askedAt_ = now;
    deadline_ = now + config_.graceMs;
    if (retroarchStdin_) {
        out.push_back(Act::log("close: QUIT on RetroArch's stdin"));
        out.push_back(Act::writeRa("QUIT"));
        quits_ = 1;
        quitAgainAt_ = now + config_.quitAgainMs;
    } else {
        out.push_back(Act::log("close: SIGTERM to the game's process group"));
        out.push_back(Act::signalGame(SIGTERM));
    }
    return out;
}

Acts Ladder::closeSave(Ms now) {
    Acts out;
    const bool reads = step_ == Step::Idle || step_ == Step::Graceful || step_ == Step::Term;
    if (retroarchStdin_ && reads && !saveAsked_) {
        saveAsked_ = true;
        out.push_back(Act::log("close save: RetroArch writes its auto state at this quit"));
        out.push_back(Act::writeRa(thimsyra::kRaSaveOnQuit));   // before the QUIT: read in order
    }
    for (Act& a : close(now)) out.push_back(std::move(a));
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
    if (!clean()) return kill(now, "close now (Close Game: no QUIT, key or SIGTERM)");
    if (step_ == Step::Clean) return {};
    const bool asked = step_ != Step::Idle;   // `close` sent its SIGTERM already
    if (!asked) askedAt_ = now;
    if (now - askedAt_ >= config_.cleanTotalMs) return kill(now, "close now: still running after its SIGTERM");
    step_ = Step::Clean;
    workedAt_ = now;
    workMark_ = -1;
    deadline_ = now + config_.cleanPollMs;
    Acts out{Act::readWork()};   // the mark, before the program starts to end
    if (asked) {
        out.push_back(Act::log("close now: the game was asked to end already; waited for while it works"));
        return out;
    }
    out.push_back(Act::log("close now: it writes the end of a save as it ends; SIGCONT and SIGTERM to the group, "
                           "waited for while it works"));
    out.push_back(Act::signalGame(SIGCONT));
    out.push_back(Act::signalGame(SIGTERM));
    return out;
}

Acts Ladder::work(Ms now, int64_t cpuUsec) {
    if (step_ != Step::Clean || held_) return {};
    if (cpuUsec < 0) {
        workMark_ = -1;
        workedAt_ = now;   // nothing says it is idle
        return {};
    }
    if (workMark_ < 0) {
        workMark_ = cpuUsec;
    } else if (cpuUsec - workMark_ >= kWorkUsec) {
        workMark_ = cpuUsec;
        workedAt_ = now;
    }
    if (now - workedAt_ >= config_.cleanIdleMs) return kill(now, "close now: asked to end, and it does nothing");
    return {};
}

void Ladder::hold(Ms now, bool frozen) {
    if (frozen == held_) return;
    held_ = frozen;
    if (frozen) {
        heldAt_ = now;
        return;
    }
    if (!waiting()) return;
    const Ms stood = now - heldAt_;
    askedAt_ += stood;
    workedAt_ += stood;
    deadline_ += stood;
    if (quitAgainAt_ != kNever) quitAgainAt_ += stood;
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
    if (now < nextDeadline()) return {};
    switch (step_) {
        case Step::Graceful: {
            if (now < deadline_) {
                quitAgainAt_ = ++quits_ < kQuits ? now + config_.quitAgainMs : kNever;
                return {Act::log("close: still there; QUIT again"), Act::writeRa("QUIT")};
            }
            step_ = Step::Term;
            deadline_ = now + config_.termMs;
            return {Act::log("close: no exit after the graceful step; SIGCONT and SIGTERM to the group"),
                    Act::signalGame(SIGCONT), Act::signalGame(SIGTERM)};
        }
        case Step::Term:
            return kill(now, "close: still running after SIGTERM");
        case Step::Clean:
            if (now - askedAt_ >= config_.cleanTotalMs) return kill(now, "close now: still running after its SIGTERM");
            deadline_ = now + config_.cleanPollMs;
            return {Act::readWork()};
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
