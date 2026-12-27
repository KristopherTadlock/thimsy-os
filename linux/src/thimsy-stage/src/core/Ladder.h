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
//               QUIT is sent again quitAgainMs (1 s) and twice that after the first, in Graceful alone:
//               with RetroArch's quit_press_twice on (its own default) the first press only shows
//               "press again" and quits nothing (CU-AUTOSAVE-OFF-3; Android repeats its key too).
//   close save  `close` at a power off with Quick Resume on (CU-AUTOSAVE-OFF-2): RetroArch gets
//               THIMSY_SAVE_ON_QUIT before the QUIT, so this quit writes the auto state. One that a
//               close asked to end already still gets it, once. As `close` for every other game.
//   close now   Close Game / Close App (OA-80): Killed at once. No QUIT, exit key or SIGTERM, so the
//               game does not save.
//               But a program that writes the end of a finished save only as it ends (launch.json's
//               close_clean: Flycast) is asked first, as Android's ThimsyCleanClose does (CU-CLOSE58-1):
//               Clean is SIGCONT and SIGTERM to the group, then the kill once the launch has used no
//               processor time worth a clock tick for idleMs (1.5 s), or totalMs (6 s) after it was
//               asked, whatever it does. A `close` already under way counts as the asking.
//   main exit   the game's main process ended by itself: Killed at once, so helpers go with it.
//
// While the game is frozen (hold: the session's sleep) none of these waits runs: the program cannot
// work, so the time does not count and nothing is killed for it. They go on at the thaw.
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
    Ms quitAgainMs = 1000;     // RetroArch: between one QUIT and the next, kQuits in all
    bool clean = false;        // `close now` asks first (LaunchInfo::closeClean)
    Ms cleanIdleMs = 1500;     // ThimsyCleanClose.IDLE_MS
    Ms cleanTotalMs = 6000;    // ThimsyCleanClose.MAX_WAIT_MS
    Ms cleanPollMs = 100;      // how often the processor time is read, in Clean alone
};

// The processor time that counts as work: one clock tick, what Android's /proc/<pid>/stat can show. A
// program that only idles in its loop does not reach it at every reading.
constexpr int64_t kWorkUsec = 10000;

constexpr int kQuits = 3;

class Ladder {
 public:
    enum class Step { Idle, Graceful, Term, Clean, Killed, GaveUp, Done };

    Ladder(LadderConfig config, bool retroarchStdin, bool haveCgroup);

    // `close`: starts the ladder; a close while one runs changes nothing.
    Acts close(Ms now);
    // `close save`: the same, and RetroArch writes its auto state at this quit.
    Acts closeSave(Ms now);
    // `close now`: straight to the kill, from any step before it; to Clean for a clean launch, where a
    // second one changes nothing.
    Acts closeNow(Ms now);
    // Clean's reading (Act ReadWork): the processor time the launch has used, in microseconds; negative
    // when it cannot be read, and then only the total limit ends the wait.
    Acts work(Ms now, int64_t cpuUsec);
    // The game is frozen (true) or runs again: the waits stand still meanwhile.
    void hold(Ms now, bool frozen);
    // The game's main process ended: its leftovers are killed at once.
    Acts mainExited(Ms now);
    // The cgroup emptied (or, with no cgroup, the main process ended): the ladder is over.
    void finished();
    // A switch's next game: idle again, with its own graceful step and grace.
    void reset(bool retroarchStdin, Ms graceMs, bool clean) {
        retroarchStdin_ = retroarchStdin;
        config_.graceMs = graceMs;
        config_.clean = clean;
        step_ = Step::Idle;
        deadline_ = kNever;
        quitAgainAt_ = kNever;
        saveAsked_ = false;
    }
    // From a close to the kill, when the game answers neither step.
    Ms closeMs() const { return config_.graceMs + config_.termMs; }

    Acts onTick(Ms now);
    Ms nextDeadline() const {
        if (held_ && waiting()) return kNever;
        return step_ == Step::Graceful && quitAgainAt_ < deadline_ ? quitAgainAt_ : deadline_;
    }
    Step step() const { return step_; }
    bool running() const { return waiting() || step_ == Step::Killed; }
    // The program was asked to end and may still be at it.
    bool waiting() const { return step_ == Step::Graceful || step_ == Step::Term || step_ == Step::Clean; }
    // `close now` asks the program first.
    bool clean() const { return config_.clean && !retroarchStdin_; }

 private:
    Acts kill(Ms now, const char* why);

    LadderConfig config_;
    bool retroarchStdin_;
    bool haveCgroup_;
    Step step_ = Step::Idle;
    Ms deadline_ = kNever;
    int quits_ = 0;             // how many QUITs were sent
    Ms quitAgainAt_ = kNever;   // Graceful: the next one
    bool saveAsked_ = false;    // THIMSY_SAVE_ON_QUIT was sent
    Ms askedAt_ = 0;            // when the program was first asked to end
    Ms workedAt_ = 0;           // Clean: when it last did some work
    int64_t workMark_ = -1;     // Clean: the processor time at workedAt_; -1: not read yet
    bool held_ = false;
    Ms heldAt_ = 0;
};

const char* toString(Ladder::Step s);

}  // namespace stage
}  // namespace thimsy
