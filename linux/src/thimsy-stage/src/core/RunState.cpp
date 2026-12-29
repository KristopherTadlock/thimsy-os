// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/RunState.h"

namespace thimsy {
namespace stage {
namespace {

const char* statusName(thimsyra::RaStatus s) {
    switch (s) {
        case thimsyra::RaStatus::kNoAnswer: return "no answer";
        case thimsyra::RaStatus::kPlaying: return "PLAYING";
        case thimsyra::RaStatus::kPaused: return "PAUSED";
        case thimsyra::RaStatus::kContentless: return "CONTENTLESS";
    }
    return "?";
}

}  // namespace

RunState::RunState(RunStateConfig config, bool retroarch) : config_(config), retroarch_(retroarch) {}

Acts RunState::add(Ms now, unsigned reason) {
    Acts out;
    const unsigned before = reasons_;
    reasons_ |= reason;
    if ((reason & (kReasonSleep|kReasonPark)) && !(before & (kReasonSleep|kReasonPark))) {
        out.push_back(Act::log((reason & kReasonPark) ? "run state: park, the game's cgroup is frozen" : "run state: sleep, the game's cgroup is frozen"));
        out.push_back(Act::cgroupFreeze(true));
        // A frozen RetroArch cannot answer: the question is asked again at the thaw.
        querying_ = false;
        queryDeadline_ = kNever;
    }
    if ((reason & kHoldReasons) && !(before & kHoldReasons))
        out.push_back(Act::log("run state: " + reasonsText(reason & kHoldReasons) + ", the game is held"));
    append(&out, evaluate(now));
    return out;
}

Acts RunState::remove(Ms now, unsigned reason) {
    Acts out;
    const unsigned before = reasons_;
    reasons_ &= ~reason;
    if ((reason & (kReasonSleep|kReasonPark)) && (before & (kReasonSleep|kReasonPark)) && !(reasons_ & (kReasonSleep|kReasonPark))) {
        out.push_back(Act::log("run state: thawed"));
        out.push_back(Act::cgroupFreeze(false));
    }
    if ((before & kHoldReasons) && !(reasons_ & kHoldReasons))
        out.push_back(Act::log("run state: no longer held"));
    resumeTries_ = 0;
    append(&out, evaluate(now));
    return out;
}

Acts RunState::dropHolds(bool thaw) {
    Acts out;
    if (reasons_ & kHoldReasons) out.push_back(Act::log("run state: holds dropped for the close (no PAUSE_TOGGLE back)"));
    reasons_ &= ~kHoldReasons;
    toggled_ = false;
    settled_ = false;
    querying_ = false;
    queryDeadline_ = kNever;
    if (thaw && (reasons_ & (kReasonSleep|kReasonPark))) {
        reasons_ &= ~(kReasonSleep|kReasonPark);
        out.push_back(Act::log("run state: thawed for the close"));
        out.push_back(Act::cgroupFreeze(false));
    }
    return out;
}

Acts RunState::evaluate(Ms now) {
    if (!retroarch_ || frozen() || querying_) return {};
    const bool want = held();
    if (want == settled_) return {};
    if (!want && !toggled_) {   // nothing of the stage's to undo
        settled_ = false;
        return {};
    }
    querying_ = true;
    active_ = ++sent_;
    queryDeadline_ = now + config_.statusMs;
    return {Act::writeRa("GET_STATUS")};
}

Acts RunState::decide(thimsyra::RaStatus status) {
    Acts out;
    const bool want = held();
    if (want && !toggled_) {
        if (thimsyra::raToggleAtPause(status)) {
            out.push_back(Act::log(std::string("RetroArch ") + statusName(status) + ": PAUSE_TOGGLE"));
            out.push_back(Act::writeRa("PAUSE_TOGGLE"));
            toggled_ = true;
        } else {
            out.push_back(Act::log(std::string("RetroArch ") + statusName(status) + ": not toggled"));
        }
    } else if (!want && toggled_) {
        if (thimsyra::raToggleAtResume(true, status)) {
            out.push_back(Act::log("RetroArch PAUSED by the stage: PAUSE_TOGGLE back"));
            out.push_back(Act::writeRa("PAUSE_TOGGLE"));
        } else {
            out.push_back(Act::log(std::string("RetroArch ") + statusName(status) +
                                   " at the resume: not toggled back (the player changed it)"));
        }
        toggled_ = false;
    }
    settled_ = want;
    return out;
}

Acts RunState::raStatus(Ms now, thimsyra::RaStatus status) {
    ++answered_;
    if (!querying_ || answered_ != active_) return {};   // a late answer to an older question
    querying_ = false;
    queryDeadline_ = kNever;
    resumeTries_ = 0;
    if (!held() && toggled_ && status == thimsyra::RaStatus::kPlaying &&
        ++playingAnswers_ < thimsyra::kRaPlayingAnswers) {
        return evaluate(now);   // it may not have acted on the stage's PAUSE_TOGGLE yet: asked again
    }
    playingAnswers_ = 0;
    Acts out = decide(status);
    append(&out, evaluate(now));
    return out;
}

Acts RunState::onTick(Ms now) {
    if (!querying_ || now < queryDeadline_) return {};
    querying_ = false;
    queryDeadline_ = kNever;
    Acts out;
    if (!held() && toggled_ && ++resumeTries_ < config_.resumeRetries) {
        // RetroArch may be busy (loading, or still behind the gate): ask again rather than leave it
        // paused.
        out.push_back(Act::log("RetroArch did not answer GET_STATUS at the resume; asking again"));
        append(&out, evaluate(now));
        return out;
    }
    resumeTries_ = 0;
    out.push_back(Act::log("RetroArch did not answer GET_STATUS within the wait"));
    append(&out, decide(thimsyra::RaStatus::kNoAnswer));
    append(&out, evaluate(now));
    return out;
}

}  // namespace stage
}  // namespace thimsy
