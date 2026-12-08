// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-stage's core (docs/linux/overlay.md sections 4.4, 6 and 8; IMPLEMENTATION.md F.3): one
// launch, from the spawn to the stage's exit. Pure: the shell (Stage.cpp) reports what happened,
// the core answers with actions, and time comes in as "now" (CLOCK_MONOTONIC milliseconds).
//
//   start         the overlay is started parked, then `spawn` goes to the session; the stage
//                 writes sys.thimsy.stage.display.
//   the game      Starting until the session answers `spawned`, then Running. Its main process
//                 ending kills what is left of its cgroup (Ladder.h); the cgroup emptying ends the
//                 launch: the overlay gets SIGTERM, then SIGKILL after overlayStopMs, and the stage
//                 exits 0 (1 when the spawn failed, 3 when the game would not die).
//   closing       `close` runs the ladder, `close now` kills at once (Ladder.h). A close that comes
//                 before `spawned` waits for it. Both drop the overlay's reasons first, with no
//                 PAUSE_TOGGLE back, and `close` also thaws a frozen game so it can read QUIT.
//   run state     `pause` and `resume` (menu, clock), and the session's `freeze sleep` and
//                 `thaw sleep` (RunState.h). The answer to freeze and thaw goes back on the channel.
//   the overlay   restarted by Respawn.h's rule; when it gives up, sys.thimsy.overlay.path=none, so
//                 padd's hotkey tap opens the emulator's own menu (4.5). Any exit of the overlay
//                 removes its reasons (menu, clock), so RetroArch gets its PAUSE_TOGGLE back.
//   heartbeat     Watchdog.h; when it fires, or at padd's `overlay-reset`, the overlay's reasons go,
//                 the overlay is killed and started again at once. The game keeps running.
//   path          the hook's path, kept for `status`; `path none` emits the miss record (Act Miss).
//   unplug        Output.h: an external output gone for 2 s runs `close`.
//   SIGTERM       the stage's own: `close`; a second one: `close now`.
#pragma once

#include <string>

#include "NanoRetroArchCmd.h"
#include "core/Ladder.h"
#include "core/LaunchInfo.h"
#include "core/Output.h"
#include "core/Protocol.h"
#include "core/Respawn.h"
#include "core/RunState.h"
#include "core/Types.h"
#include "core/Watchdog.h"

namespace thimsy {
namespace stage {

constexpr const char* kKeyStageDisplay = "sys.thimsy.stage.display";
constexpr const char* kKeyOverlayPath = "sys.thimsy.overlay.path";

constexpr int kExitDone = 0;
constexpr int kExitSpawnFailed = 1;
constexpr int kExitUnkillable = 3;

struct StageConfig {
    LadderConfig ladder;
    RespawnConfig respawn;
    RunStateConfig runState;
    Ms heartbeatMs = 2000;
    Ms overlayStopMs = 1000;
    Ms unplugMs = 2000;
};

struct StageSetup {
    LaunchInfo launch;          // retroarch(), the miss key
    bool haveCgroup = true;     // the game's cgroup is there (else signals to its group only)
    bool overlay = true;        // start and keep `nano --overlay`
    bool watchOutput = false;   // the launch's output is an external one (Output.h)
    std::string display = "kms";
};

class StageCore {
 public:
    enum class GameState { Starting, Running, Ending, Gone };

    StageCore(StageConfig config, StageSetup setup);

    Acts start(Ms now);
    Acts gameSpawned(Ms now, int pid);
    Acts spawnFailed(Ms now, const std::string& why);
    // The main process ended (its pidfd, or the session's `exited`; the second report is ignored).
    Acts gameExited(Ms now);
    // cgroup.events says populated 0.
    Acts cgroupEmptied(Ms now);
    // The overlay's fork: pid > 0, or a failure (pid <= 0).
    Acts overlayStarted(Ms now, int pid);
    Acts overlayExited(Ms now);

    struct Answer {
        Acts acts;
        std::string reply;   // stage.sock's answer packet (verbs from the channel answer with acts)
    };
    Answer verb(Ms now, const Verb& v, bool fromChannel);

    Acts raStatus(Ms now, thimsyra::RaStatus status);
    Acts outputChanged(Ms now, bool connected);
    // SIGTERM or SIGINT to the stage.
    Acts terminate(Ms now);

    Acts onTick(Ms now);
    Ms nextDeadline() const;

    std::string status() const;

    GameState state() const { return state_; }
    bool done() const { return done_; }
    int gamePid() const { return gamePid_; }
    const RunState& runState() const { return runState_; }
    const Ladder& ladder() const { return ladder_; }
    const Respawner& overlay() const { return overlay_; }
    const Watchdog& watchdog() const { return watchdog_; }
    const std::string& path() const { return path_; }

 private:
    enum class Pending { None, Close, CloseNow };

    Acts startOverlay(Ms now);
    Acts resetOverlay(Ms now, const std::string& why);
    Acts close(Ms now);
    Acts closeNow(Ms now);
    // The launch is over (or given up): stop the overlay, then exit with status.
    Acts finish(Ms now, int status);
    Acts exitNow();

    StageConfig config_;
    StageSetup setup_;
    Ladder ladder_;
    RunState runState_;
    Respawner overlay_;
    Watchdog watchdog_;
    UnplugWatch unplug_;
    GameState state_ = GameState::Starting;
    Pending pending_ = Pending::None;
    int gamePid_ = 0;
    bool mainExited_ = false;
    bool killPending_ = false;      // the stage killed the overlay to restart it
    bool stopping_ = false;         // finish(): waiting for the overlay to exit
    Ms overlayStopAt_ = kNever;     // SIGKILL to an overlay that ignored SIGTERM
    Ms exitAt_ = kNever;            // exit even if the overlay's exit never shows
    int exitStatus_ = kExitDone;
    int terminations_ = 0;
    bool done_ = false;
    std::string path_ = "unknown";
    std::string pathWhy_;
};

const char* toString(StageCore::GameState s);

}  // namespace stage
}  // namespace thimsy
