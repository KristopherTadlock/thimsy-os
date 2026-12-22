// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The close ladder (docs/linux/overlay.md section 8, "Game ignores the graceful close"). Pure.
//
//   close       Graceful: QUIT on RetroArch's stdin, or SIGTERM to the game's process group (SDL
//               turns it into SDL_QUIT; ports' scripts and their children get it too).
//               graceMs (3 s, or launch.json's close_grace_ms) later, Term: SIGCONT and SIGTERM to
//               the group (the session's old quit-game step, for a game that ignored QUIT).
//               termMs (3 s) later, Killed: cgroup.kill (SIGKILL to every process of the game's
//               cgroup, helpers that left the group included), or SIGKILL to the group when the
//               launch has no cgroup.
//   close now   Close Game / Close App (OA-80): Killed at once. No QUIT, exit key or SIGTERM, so the
//               game does not save.
//   main exit   the game's main process ended by itself: Killed at once, so helpers go with it.
//
// Killed waits unkillableMs (10 s) for the cgroup to empty, then GaveUp: the stage logs and exits,
// and the session's guard 4 takes over (section 8, "Game is unkillable"). The gate in the game's
// hook is lifted before `close` (nanoplat::GamePause's stopping or abandon, and the hook itself on
// the overlay's hide); the stage cannot reach the gate, so it never waits for it.
#pragma once

#include "core/Types.h"

namespace thimsy {
namespace stage {

struct LadderConfig {
    Ms graceMs = 3000;
    Ms termMs = 3000;
    Ms unkillableMs = 10000;
};

class Ladder {
 public:
    enum class Step { Idle, Graceful, Term, Killed, GaveUp, Done };

    Ladder(LadderConfig config, bool retroarchStdin, bool haveCgroup);

    // `close`: starts the ladder; a close while one runs changes nothing.
    Acts close(Ms now);
    // `close now`: straight to the kill, from any step before it.
    Acts closeNow(Ms now);
    // The game's main process ended: its leftovers are killed at once.
    Acts mainExited(Ms now);
    // The cgroup emptied (or, with no cgroup, the main process ended): the ladder is over.
    void finished();
    // A switch's next game: idle again, with its own graceful step and grace.
    void reset(bool retroarchStdin, Ms graceMs) {
        retroarchStdin_ = retroarchStdin;
        config_.graceMs = graceMs;
        step_ = Step::Idle;
        deadline_ = kNever;
    }
    // From a close to the kill, when the game answers neither step.
    Ms closeMs() const { return config_.graceMs + config_.termMs; }

    Acts onTick(Ms now);
    Ms nextDeadline() const { return deadline_; }
    Step step() const { return step_; }
    bool running() const { return step_ == Step::Graceful || step_ == Step::Term || step_ == Step::Killed; }

 private:
    Acts kill(Ms now, const char* why);

    LadderConfig config_;
    bool retroarchStdin_;
    bool haveCgroup_;
    Step step_ = Step::Idle;
    Ms deadline_ = kNever;
};

const char* toString(Ladder::Step s);

}  // namespace stage
}  // namespace thimsy
