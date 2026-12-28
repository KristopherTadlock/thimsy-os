// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-stage's core (docs/linux/overlay.md sections 4.4, 6 and 8; IMPLEMENTATION.md F.3): one
// launch, from the spawn to the stage's exit. Pure: the shell (Stage.cpp) reports what happened,
// the core answers with actions, and time comes in as "now" (CLOCK_MONOTONIC milliseconds).
//
//   start         the overlay is started parked, then `spawn` goes to the session; the stage
//                 writes sys.thimsy.stage.display. With Mesa's software driver (QEMU) the overlay's
//                 EGL opens the card itself and is its DRM master for a moment, and a game that opens
//                 it then can never be: `spawn` waits for the overlay's `card-free`, for the overlay
//                 being given up, or for cardFreeMs (CU-FIRST-BOOT-3).
//   the game      Starting until the session answers `spawned`, then Running. Its main process
//                 ending kills what is left of its cgroup (Ladder.h); the cgroup emptying ends the
//                 launch: the overlay gets SIGTERM, then SIGKILL after overlayStopMs, and the stage
//                 exits 0 (1 when the spawn failed, 3 when the game would not die, 5 when it ended by
//                 itself as it started, without a frame: neverDrew, CU-ARCD-APPS-PM-2).
//   closing       `close` runs the ladder, `close now` kills at once (Ladder.h), or asks first and waits
//                 while the program works where launch.json says close_clean (CU-CLOSE58-1). A close
//                 that comes before `spawned` waits for it. Both drop the overlay's reasons first,
//                 with no PAUSE_TOGGLE back, and one that asks also thaws a frozen game so it can read
//                 QUIT or SIGTERM. A `close keep` during that asking joins it: a launch asked for
//                 meanwhile waits for the end and then starts.
//   run state     `pause` and `resume` (menu, clock), and the session's `freeze sleep` and
//                 `thaw sleep` (RunState.h). The answer to freeze and thaw goes back on the channel.
//   the overlay   restarted by Respawn.h's rule; when it gives up, sys.thimsy.overlay.path=none, so
//                 padd's hotkey tap opens the emulator's own menu (4.5). Any exit of the overlay
//                 removes its reasons (menu, clock), so RetroArch gets its PAUSE_TOGGLE back.
//   the rescue    thimsy-rescue, the CPU Quick Menu (overlay.md 8.1, RESCUE), started beside the
//                 overlay and restarted by the same rule in a slot of its own. While it says its
//                 menu is up (`rescue-active 1`, as it sets sys.gammaos.nano.rescue_active) the
//                 overlay's restart waits; at the rescue's exit the stage clears the key, which
//                 nothing else would do for one that died with its menu up. The launch's end stops
//                 it with the overlay.
//                 Its hold on the game is its own reason (`pause rescue`): the overlay's exit or
//                 reset leaves it, and the rescue's exit drops it. The stage is the rescue's init,
//                 so it keeps the service state the overlay reads (kKeyRescueSvc).
//   heartbeat     Watchdog.h; when it fires, or at padd's `overlay-reset`, the overlay's reasons go,
//                 the overlay is killed and started again at once. The game keeps running. An overlay-reset
//                 also starts one that waits after a crash or was given up.
//   path          the hook's path, kept for `status`; `path none` emits the miss record (Act Miss).
//   unplug        Output.h: an external output gone for 2 s runs `close`. Not while parked: the game
//                 is on no screen then, and its unpark names the one it comes back on.
//   park          Keep Running (parity item 19): the overlay's `park` adds the run-state reason park
//                 (the cgroup freezer) and is answered `ok` once cgroup.events reads frozen 1, or
//                 `error frozen` after kParkFreezeMs (the reason is dropped, the game thaws). Parked:
//                 the overlay and thimsy-rescue are stopped (SIGTERM, SIGKILL after overlayStopMs),
//                 the watchdog is off, stage.sock is not served (another launch's stage serves it),
//                 the session is told `parked`. `thaw sleep` leaves the game frozen; `close` thaws
//                 it for its ladder. The session's `unpark` (with the game's new lease) serves
//                 stage.sock again, thaws the game, restarts both children and answers `unparked`;
//                 the game's plane hook asks `lease` for the lease and moves the game onto it.
//   a move        an `unpark` that names another output than the one the game was on. The hook says
//                 `lease shown` once the game's picture is there. `lease refused`, no word within
//                 kMoveSteps seconds of the game running, or the game ending meanwhile: the launch
//                 closes by its ladder (the game saves) and ends with status 4, the home's notice.
//   the gate      a program that is asked to end must run to do it, and the plane hook holds it
//                 under a menu. The overlay lets it go itself before its Close Game and at a
//                 shutdown. The CPU Quick Menu stays up at a power action, and the stuck overlay
//                 under it keeps its own hold; at the stage's own closes (an unplugged output,
//                 SIGTERM) nobody told the overlay. There the stage ends the menu, and the hook
//                 lets the game go with the menu's socket (endMenus, CU-CLOSE58-6). A Quick Menu
//                 opened after the game was asked opens without holding it: the overlay reads
//                 kKeyGameClosing. The CPU Quick Menu always holds the game, so it is ended again.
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
constexpr const char* kKeyOverlayLayout = "sys.thimsy.overlay.layout";
// Written by thimsy-rescue (NanoRescueCore's setRescueActive) and read by the overlay; the stage only
// clears it when no rescue can (at start, and when the rescue exits).
constexpr const char* kKeyRescueActive = "sys.gammaos.nano.rescue_active";
// Android init's state of the nano-rescue service, which the overlay reads before it leaves a raise
// to the CPU Quick Menu (NanoMenuOverlay.cpp, overlayRescueRunning). The stage is thimsy-rescue's
// init on Linux, so it keeps the key, as thimsy-session keeps the scraper's (W37-docs-1): "stopped"
// at its own start and at the rescue's exit, "running" from the fork.
constexpr const char* kKeyRescueSvc = "init.svc.nano-rescue";
// The launch guard's Linux signal (nano-144 launchhang-7, C3; DECISIONS.md CU-W40-C3): the
// stage's start on CLOCK_BOOTTIME (the clock Nano's elapsedRealtime reads), and the launch's
// definition once the game's first frame reached the plane hook ("" until then). Nano's Linux
// LaunchWatch (nano/platform/linux/LaunchWatch.cpp) reads them with sys.thimsy.game.definition.
constexpr const char* kKeyGameStartMs = "sys.thimsy.game.start_ms";
constexpr const char* kKeyGameDrawn = "sys.thimsy.game.drawn";
// "1" from when the game is asked to end until it is gone: a menu raised meanwhile leaves the game running
// (nano/platform/linux/GamePause.cpp), or it could not save before the ladder kills it.
constexpr const char* kKeyGameClosing = "sys.thimsy.game.closing";
// The overlay's own `path none no-hook`: no hook connected by first_frame_timeout_s, so no frame.
// Any other `path` comes from the hook, which connects at the game's first flip.
constexpr const char* kNoHookWhy = "no-hook";

// The park's wait for cgroup.events to read frozen 1 (the design's 500 ms).
constexpr Ms kParkFreezeMs = 500;
// How often the freeze is read while it is awaited, beside cgroup.events' inotify.
constexpr Ms kParkPollMs = 50;
// How long a game that comes back on another screen has to show there, in steps of its own running time.
constexpr Ms kMoveStepMs = 1000;
constexpr int kMoveSteps = 10;

constexpr int kExitDone = 0;
constexpr int kExitSpawnFailed = 1;
constexpr int kExitUnkillable = 3;
constexpr int kExitSwitchFailed = 4;  // a switch after the old game closed did not start the new one, or a
                                      // game that came back could not move to the other screen
constexpr int kExitNeverDrew = 5;     // the game ended by itself, soon after its start, without one frame

struct StageConfig {
    LadderConfig ladder;
    RespawnConfig respawn;
    RunStateConfig runState;
    Ms heartbeatMs = 2000;
    Ms overlayStopMs = 1000;
    Ms unplugMs = 2000;
    Ms cardFreeMs = 20000;  // the longest wait for `card-free` (softpipe under TCG is slow to start);
                            // the session waits longer (modules/Launch.h, kSpawnWaitSoftwareMs)
    Ms betweenMs = 20000;  // Between: how long a switch may take before the launch ends (status 4)
    // A game that ends by itself within this time without a frame did not start (status 5), or later while
    // the overlay still waits for that frame: the time after which Nano gives up a start that still runs
    // (nano/NanoLaunchGuard.h, kStartWatchMs).
    Ms startWatchMs = 30000;
};

struct StageSetup {
    LaunchInfo launch;          // retroarch(), the miss key
    bool haveCgroup = true;     // the game's cgroup is there (else signals to its group only)
    bool overlay = true;        // start and keep `nano --overlay`
    bool rescue = false;        // start and keep `thimsy-rescue` beside it (only with the overlay)
    bool overlayOpensCard = false;  // Mesa's software driver: the overlay's EGL opens the card
    bool watchOutput = false;   // the launch's output is an external one (Output.h)
    std::string display = "kms";
    long long bootMs = 0;       // the stage's start on CLOCK_BOOTTIME (kKeyGameStartMs); 0: not written
};

class StageCore {
 public:
    enum class GameState { Starting, Running, Ending, Between, Gone };

    StageCore(StageConfig config, StageSetup setup);

    Acts start(Ms now);
    Acts gameSpawned(Ms now, int pid);
    Acts spawnFailed(Ms now, const std::string& why);
    // The main process ended (its pidfd, or the session's `exited`; the second report is ignored).
    Acts gameExited(Ms now);
    // cgroup.events says populated 1: the game has joined its cgroup. The session moves it in before it
    // tells the stage the game's pid (CU-FIRST-BOOT-13); where that write failed, the child joins by
    // itself, after its own set-up (the jail's mounts).
    Acts cgroupPopulated(Ms now);
    // cgroup.events says populated 0. Before cgroupPopulated and with the game's main process alive
    // that is a game still on its way in, not one that ended.
    Acts cgroupEmptied(Ms now);
    // The session's `next` in Between, with launch.json re-read by the shell (bootMs: its start
    // time for kKeyGameStartMs, 0 to leave it). Refuses only a different display mode.
    Acts nextGame(Ms now, const LaunchInfo& info, long long bootMs);
    bool between() const { return state_ == GameState::Between; }
    const LaunchInfo& launch() const { return setup_.launch; }
    // cgroup.events' frozen value, each time the shell reads it (a park waits for 1).
    Acts cgroupFrozen(Ms now, bool frozen);
    // The answer to Act ReadWork: the processor time the launch has used (Ladder::work).
    Acts gameWork(Ms now, int64_t cpuUsec);
    // The overlay's fork: pid > 0, or a failure (pid <= 0).
    Acts overlayStarted(Ms now, int pid);
    Acts overlayExited(Ms now);
    // thimsy-rescue's fork (pid > 0, or a failure) and its exit.
    Acts rescueStarted(Ms now, int pid);
    Acts rescueExited(Ms now);

    struct Answer {
        Acts acts;
        std::string reply;       // stage.sock's answer packet (verbs from the channel answer with acts)
        bool deferred = false;   // park: no answer now; the shell keeps the connection for Act Reply
        bool withLease = false;  // lease: the reply carries the game's lease (the shell's descriptor)
    };
    Answer verb(Ms now, const Verb& v, bool fromChannel);

    Acts raStatus(Ms now, thimsyra::RaStatus status);
    // What RetroArch said of the state its quit wrote (thimsyra::parseRaState). Before gameExited().
    void raState(bool saved) { stateSaved_ = saved; }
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
    const Respawner& rescue() const { return rescue_; }
    bool rescueActive() const { return rescueActive_; }
    // The game's first frame reached the plane hook (the first `path` from it).
    bool drawn() const { return drawn_; }
    const Watchdog& watchdog() const { return watchdog_; }
    const std::string& path() const { return path_; }
    bool parked() const { return parked_; }
    bool parkPending() const { return parkPending_; }
    // The game's display lease the session passed with `unpark` (Keep Running): the shell holds it.
    void setHasLease(bool on) { hasLease_ = on; }

 private:
    enum class Pending { None, Close, CloseSave, CloseNow };

    Acts startOverlay(Ms now);
    // The overlay of a launch's start or an unpark. The heartbeat file is still the last overlay's, whose
    // process has ended: thimsy-rescue would take this one, still starting, for dead and open the CPU Quick
    // Menu at a summon. Not for an overlay started again after a crash: until it is up it is dead.
    Acts startFirstOverlay(Ms now);
    // The game, when it was waiting for the overlay (gameHeldUntil_).
    Acts startHeldGame(const std::string& why);
    Acts resetOverlay(Ms now, const std::string& why);
    Acts startRescue(Ms now);
    bool rescueOn() const { return setup_.overlay && setup_.rescue; }
    // The CPU Quick Menu is up (rescue-active) or down: the overlay's restart waits while it is up.
    Acts setRescueActive(bool on);
    // kKeyRescueSvc follows the rescue's process; written only when it changes.
    Acts setRescueSvc(bool running);
    // Neither child runs or is being forked (finish() waits for that).
    bool childrenGone() const;
    // finish(): SIGTERM to every child that runs; true when one does.
    bool stopChildren(Ms now, Acts* out);
    // own: the stage closes the game by itself, so the overlay does not know (an unplugged output,
    // a move to another screen that failed, SIGTERM).
    // save: `close save`.
    Acts close(Ms now, bool own = false, bool save = false);
    Acts closeNow(Ms now, bool own = false);
    // Before the program is asked to end: kills the menus that hold it in the hook's gate (the CPU Quick
    // Menu, and the overlay when it holds the game under that or at a close of the stage's own). They are
    // not started again for this game. Call it before the holds are dropped.
    void endMenus(bool own, Acts* out);
    // kKeyGameClosing, before anything else of a close.
    void sayClosing(Acts* out);
    Acts closeKeep(Ms now);
    Acts enterBetween(Ms now);
    // The launch is over (or given up): stop the overlay and the rescue, then exit with status.
    Acts finish(Ms now, int status);
    Acts exitNow();

    StageConfig config_;
    StageSetup setup_;
    Ladder ladder_;
    RunState runState_;
    Respawner overlay_;
    Respawner rescue_;
    Watchdog watchdog_;
    UnplugWatch unplug_;
    GameState state_ = GameState::Starting;
    Pending pending_ = Pending::None;
    Ms gameHeldUntil_ = kNever;     // the game waits for `card-free`, until then
    int gamePid_ = 0;
    bool mainExited_ = false;
    Ms gameSince_ = kNever;         // this game's `spawned`
    // The game ended by itself (nobody asked) without a frame, soon after its start.
    bool neverDrew(Ms now) const;
    bool inCgroup_ = false;         // the game has been seen in its cgroup (cgroupPopulated)
    bool killPending_ = false;      // the stage killed the overlay to restart it
    bool rescueActive_ = false;     // thimsy-rescue said its menu is up
    bool rescueSvcRunning_ = false; // kKeyRescueSvc reads "running"
    bool drawn_ = false;            // the game's first frame was reported (kKeyGameDrawn)
    bool keepOverlay_ = false;      // close keep: enter Between when the game is gone, not finish()
    bool switched_ = false;         // a switch's next game: its spawn failure is status 4
    Ms betweenUntil_ = kNever;      // Between's deadline
    // A `close` or `close save` from the session: finish() reports `closed <how>`. During a switch's
    // `close keep` too: the game that is closing is the one Quick Resume's prime still names (Nano primes the next game only as it
    // starts), so its graceful end is what the session records. In Between no game ends: nothing is reported.
    bool sessionClose_ = false;
    bool stateSaved_ = false;       // this game's RetroArch said its auto state is written
    // The ladder step the game ended in: at its main process's exit (gameExited, before the sweep-up
    // kill), else when the cgroup emptied (finish).
    Ladder::Step closedStep_ = Ladder::Step::Idle;
    // Keep Running (parity item 19).
    Acts parkDone(Ms now);
    Acts parkFailed(Ms now, const std::string& why);
    // The game came back on another screen, runs, and has not shown there yet.
    bool moving() const;
    Acts moveFailed(Ms now, const std::string& why);
    bool parked_ = false;        // frozen behind the home, the children stopped
    // The launch keys (stage display, first frame, start) went at a park and are another launch's until
    // the unpark, through a parked launch's close too: its exit clears none of them.
    bool keysGivenUp_ = false;
    bool parkPending_ = false;   // `park` asked, waiting for frozen 1
    Ms parkDeadline_ = kNever;   // `error frozen` then
    Ms parkPollAt_ = kNever;     // the next read of cgroup.events while the freeze is awaited
    Ms parkKillAt_ = kNever;     // SIGKILL to a child that ignored the park's SIGTERM
    bool hasLease_ = false;
    int leaseRotation_ = -1;     // the last unpark's rotation, for the hook's `lease`; -1: none named
    int moveLeft_ = 0;           // the steps a move has left; kept through a park
    Ms moveTickAt_ = kNever;
    bool stopping_ = false;         // finish(): waiting for the overlay and the rescue to exit
    Ms overlayStopAt_ = kNever;     // SIGKILL to a child (overlay, rescue) that ignored SIGTERM
    Ms exitAt_ = kNever;            // exit even if a child's exit never shows
    int exitStatus_ = kExitDone;
    int terminations_ = 0;
    bool done_ = false;
    std::string path_ = "unknown";
    std::string pathWhy_;
};

const char* toString(StageCore::GameState s);

}  // namespace stage
}  // namespace thimsy
