// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// What runs, and when (IMPLEMENTATION F.1). Pure: the loop reports what happened, the supervisor
// answers with actions; time comes in as "now".
//
//   Nano      started at once. When it exits it is started again: at once if it ran for at least
//             minUptimeMs, else after a back-off that doubles from backoffStartMs to backoffMaxMs.
//             If it exits while the game it launched still runs (as Android's home exits when it
//             starts a game), it is started again when that game ends. If it says it exited for a
//             launch (exit status 0) and no game runs (the game ended at once, or the launch could
//             not start), it is started again at once, the back-off reset. Either way subject to
//             the launch-loop hold-back: a launch cycle is quick when it is shorter than
//             launchLoopWindowMs (Nano's start to the moment it is to start again, the game's run
//             included) and Nano's first frame was on screen less than launchLoopActMs before it
//             exited for the launch, or never (no one had time to choose: an auto-launch, not a
//             user trying games). After launchLoopFreeRestarts quick cycles in a row the next ones
//             wait the same back-off as crashes (backoffStartMs doubling to backoffMaxMs). A cycle
//             that is not quick, or a restart asked for (restartNano), ends the run of quick ones.
//             Crashes do not count. The loop tells firstFrame() each Nano's first frame (the
//             session sets sys.thimsy.nano.first_frame to 0 before each start).
//   deferred  "rcD start" once per boot: at Nano's first frame (sys.thimsy.nano.first_frame=1), or
//             deferredFallbackMs after Nano was first started if no first frame came, so a broken
//             Nano still gets SSH and the drives. Never twice: a respawned session that finds the
//             marker of an earlier run starts with it done.
//   padd      S02padd starts thimsy-padd once; if it is not running when the session starts, or
//             when it dies, the session starts it, with the same back-off rule.
//   scrape    thimsy-nano-scrape on request (sys.gammaos.nano.scrape_run, or "scrape"), as
//             gammaos-nano.rc's oneshot service: a request while it runs does nothing (it reads the
//             queue itself).
//   quit      the game's group gets SIGCONT (it may be stopped) and SIGTERM, then SIGKILL after
//             quitKillMs. Asked again meanwhile, the SIGKILL keeps its time.
//   restart   restart-nano sends Nano SIGTERM, and SIGKILL after restartKillMs if it is still there.
//   shutdown  after poweroff or reboot is asked for, nothing is started again.
//   launch    a launch the session starts itself (SESSION-LAUNCH; overlay.md 4.4; the Launch module).
//             Nano writes /run/thimsy/launch.json and the request "launch", then exits. The request
//             marks a launch pending (launchRequested); when Nano then exits, whatever its status,
//             Nano is held instead of started again and BeginLaunch tells the session that the card
//             is free, so the module starts the stage. If Nano has already gone when the request
//             is read, BeginLaunch comes at once. Nano is started again when the module says the
//             launch has ended (launchEnded), subject to the launch-loop hold-back as after a game
//             Nano left running. A pending launch is dropped (cancelLaunch, or Nano leaving a game
//             of its own, a shutdown) and Nano then restarts as it would have. A restart-nano asked
//             for while one is pending does not drop it: the launch starts, and the Nano after it is
//             the fresh one that was asked for.
//             A Nano that crashes before it could ask is started again by the back-off, as after any
//             crash; what it had queued is the next Nano's to ask for (core/LaunchAgain.h).
//             restart-nano while a launch runs is ignored: the launch's game holds the card.
//             A launch a module holds before start() (the Charge module's charge screen,
//             CU-CHARGE-SCREEN-3) keeps Nano from starting at all: start() spawns no Nano, and
//             neither the deferred services' fallback nor a first frame comes until the launch
//             ends and Nano starts.
#pragma once

#include <vector>

#include "core/Types.h"

namespace thimsy {
namespace session {

struct SupervisorConfig {
    Ms minUptimeMs = 30000;
    Ms backoffStartMs = 1000;
    Ms backoffMaxMs = 30000;
    Ms deferredFallbackMs = 30000;
    Ms quitKillMs = 3000;
    Ms restartKillMs = 5000;
    Ms launchLoopWindowMs = 10000;  // a launch cycle shorter than this is quick...
    Ms launchLoopActMs = 2000;      // ...when Nano was on screen less than this before the launch
    int launchLoopFreeRestarts = 3;  // quick cycles in a row started again at once
};

enum class SupKind {
    SpawnNano,
    SpawnPadd,
    SpawnScrape,
    RunDeferred,
    SignalGroup,  // pgid, sig
    WatchGame,    // pid: tell gameExited() when it ends
    BeginLaunch,  // Nano has gone and is held: the pending launch may start (launchEnded() ends it)
};

struct SupAction {
    SupAction(SupKind k, int p = 0, int s = 0) : kind(k), pid(p), sig(s) {}
    SupKind kind;
    int pid = 0;  // pgid for SignalGroup, pid for WatchGame
    int sig = 0;
};

const char* toString(SupKind k);

class Supervisor {
 public:
    explicit Supervisor(SupervisorConfig config = {});

    // deferredAlreadyRan: an earlier session of this boot ran rcD; paddAlive: thimsy-padd runs.
    std::vector<SupAction> start(Ms now, bool deferredAlreadyRan, bool paddAlive);

    // Results of the spawn actions (pid > 0) or their failure (pid <= 0, counted as a crash).
    std::vector<SupAction> nanoStarted(Ms now, int pid);
    std::vector<SupAction> paddStarted(Ms now, int pid);
    void scrapeStarted(int pid);

    // gamePid: the game Nano launched if it still runs, else 0. launchOver: Nano exited for a launch
    // (status 0), not a crash.
    std::vector<SupAction> nanoExited(Ms now, int gamePid, bool launchOver = false);
    std::vector<SupAction> gameExited(Ms now);
    std::vector<SupAction> paddExited(Ms now);
    void scrapeExited();

    // Nano's first frame: the deferred services (once), and when this Nano was first on screen.
    std::vector<SupAction> firstFrame(Ms now);
    std::vector<SupAction> scrapeRequested(Ms now);
    std::vector<SupAction> quitGame(Ms now, int pgid);
    std::vector<SupAction> restartNano(Ms now);  // Nano is stopped and started again at once
    void shutdown();

    // A launch request arrived (above). Nothing happens when shutting down, or when a launch is
    // already pending or running, or Nano left a game of its own running (the session refuses
    // those first). BeginLaunch at once when Nano has already gone, else when it exits.
    std::vector<SupAction> launchRequested(Ms now);
    // The pending launch will not start (refused, or a power-off came first): Nano's exit is handled as before.
    void cancelLaunch();
    // The launch BeginLaunch started is over: Nano is started again, as after a game ends.
    std::vector<SupAction> launchEnded(Ms now);
    bool launchPending() const { return launchPending_; }
    bool launchActive() const { return launchActive_; }

    std::vector<SupAction> onTick(Ms now);
    Ms nextDeadline() const;

    bool nanoRunning() const { return nano_.pid > 0; }
    // The scraper runs (started, not yet exited): a sleep dozes until it ends (W37-screen).
    bool scrapeRunning() const { return scrapePid_ > 0; }
    int nanoPid() const { return nano_.pid; }
    bool deferredDone() const { return deferredDone_; }
    bool shuttingDown() const { return shutdown_; }
    bool waitingForGame() const { return waitingForGame_; }
    Ms nanoBackoff() const { return nano_.backoff; }
    Ms nanoRestartAt() const { return nano_.restartAt; }
    int quickLaunches() const { return quickLaunches_; }

 private:
    struct Restartable {
        int pid = 0;
        Ms startedAt = 0;
        Ms backoff = 0;
        Ms restartAt = kNever;
    };
    // Schedules the next start of r after an exit at `now`.
    void scheduleRestart(Restartable* r, Ms now);
    // A launch cycle of Nano's ended at `now` with no game running: the delay before Nano starts
    // again (0, or the back-off once quick cycles repeat).
    Ms launchCycleDelay(Ms now);
    // Holds Nano for the pending launch.
    std::vector<SupAction> beginLaunch();
    // The game Nano waited for (its own, or the session's launch) has ended: Nano is started again.
    std::vector<SupAction> endWait(Ms now);

    SupervisorConfig config_;
    Restartable nano_;
    bool nanoStarting_ = false;
    bool waitingForGame_ = false;
    bool launchPending_ = false;   // a launch request waits for Nano's exit
    bool launchActive_ = false;    // Nano is held for a launch the session started (BeginLaunch)
    bool restartRequested_ = false;
    Ms restartKillAt_ = kNever;  // a Nano that ignores the restart's SIGTERM gets SIGKILL then
    int quickLaunches_ = 0;  // quick launch cycles in a row
    Ms nanoShownAt_ = kNever;  // the running Nano's first frame (kNever: none yet)
    Ms launchActMs_ = 0;  // how long the last Nano to exit was on screen before it did (0: never)
    Ms firstNanoStart_ = kNever;
    bool deferredDone_ = false;
    Restartable padd_;
    bool paddStarting_ = false;
    int scrapePid_ = 0;
    bool scrapeStarting_ = false;
    int quitPgid_ = 0;
    Ms quitKillAt_ = kNever;
    bool shutdown_ = false;
};

}  // namespace session
}  // namespace thimsy
