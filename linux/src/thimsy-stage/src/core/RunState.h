// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The game's run state (docs/linux/overlay.md section 6, 2A.5): the stage is its only owner. Pure.
//
// A set of reasons to stop the game:
//   menu   a raise the user summoned over it (the Quick Menu, Applications, the button map, the
//          power-hold menu): the hook's gate holds the frame (the overlay closes it), and RetroArch
//          also gets PAUSE_TOGGLE. Never the cgroup freezer, which would freeze the hook's thread.
//   clock  the PSP clock's Freeze App Under Clock: held the same way as menu.
//   sleep  the session's sleep: the cgroup freezer (cgroup.freeze 1), thawed when it is removed.
//   rescue thimsy-rescue's CPU Quick Menu: held the same way as menu, in a reason of its own, so
//          the overlay's exit (which drops menu and clock) leaves it, and the rescue's exit drops it.
//
// RetroArch (the rule both builds share, nano/NanoRetroArchCmd.h, OA-73): when menu, clock or rescue is
// first held, GET_STATUS on stdin; PAUSE_TOGGLE only when it answers PLAYING (a game the player
// paused stays paused). When the last of them goes, GET_STATUS again; PAUSE_TOGGLE back only when
// the stage toggled it and it is still PAUSED. A question waits statusMs (500 ms) for its answer;
// no answer counts as "no answer" (kNoAnswer): no toggle at the pause, and at the resume the
// question is asked again up to resumeRetries times before the stage forgets its toggle. Answers
// are matched to questions in order, so a late answer to a question that timed out is dropped.
// While frozen nothing is asked (RetroArch cannot answer); the thaw asks what is still open.
//
// A wake from sleep with either overlay open leaves menu in place: the thaw touches only sleep.
// A close drops menu, clock and rescue with no PAUSE_TOGGLE back (RetroArch quits paused) and thaws.
#pragma once

#include <cstdint>

#include "NanoRetroArchCmd.h"
#include "core/Protocol.h"
#include "core/Types.h"

namespace thimsy {
namespace stage {

struct RunStateConfig {
    Ms statusMs = 500;
    int resumeRetries = 3;
};

class RunState {
 public:
    RunState(RunStateConfig config, bool retroarch);

    Acts add(Ms now, unsigned reason);
    Acts remove(Ms now, unsigned reason);
    // A close: menu, clock and rescue dropped with no PAUSE_TOGGLE back; thaw: also leave the freezer.
    Acts dropHolds(bool thaw);
    // A GET_STATUS answer from RetroArch's stdout.
    Acts raStatus(Ms now, thimsyra::RaStatus status);

    Acts onTick(Ms now);
    // A switch's next game: its own RetroArch-ness; holds and toggle state do not leak. Sleep stays
    // (the freezer is the cgroup's, and a sleep in Between must still thaw the new game).
    void resetForNext(bool retroarch) {
        retroarch_ = retroarch;
        reasons_ &= kReasonSleep;
        toggled_ = false; settled_ = false; querying_ = false; queryDeadline_ = kNever;
        sent_ = answered_ = active_ = 0; resumeTries_ = 0; playingAnswers_ = 0;
    }
    Ms nextDeadline() const { return queryDeadline_; }

    unsigned reasons() const { return reasons_; }
    bool has(unsigned reason) const { return (reasons_ & reason) != 0; }
    bool held() const { return (reasons_ & kHoldReasons) != 0; }
    bool frozen() const { return (reasons_ & (kReasonSleep|kReasonPark)) != 0; }
    bool parked() const { return (reasons_ & kReasonPark) != 0; }
    bool raToggled() const { return toggled_; }
    bool querying() const { return querying_; }

 private:
    Acts evaluate(Ms now);
    Acts decide(thimsyra::RaStatus status);

    RunStateConfig config_;
    bool retroarch_;
    unsigned reasons_ = 0;
    bool toggled_ = false;     // the stage sent PAUSE_TOGGLE and has not toggled back
    bool settled_ = false;     // the held() the last decision was made for
    bool querying_ = false;
    Ms queryDeadline_ = kNever;
    uint64_t sent_ = 0;        // GET_STATUS questions written
    uint64_t answered_ = 0;    // answers read
    uint64_t active_ = 0;      // the question being waited for (its number)
    int resumeTries_ = 0;
    int playingAnswers_ = 0;   // PLAYING answers in a row at the resume of a game the stage paused
};

}  // namespace stage
}  // namespace thimsy
