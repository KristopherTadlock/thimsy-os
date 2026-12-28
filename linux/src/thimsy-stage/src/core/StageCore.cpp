// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/StageCore.h"

#include <signal.h>

#include <utility>

#include "core/MissRecord.h"
#include "thimsy/padd_protocol.h"

namespace thimsy {
namespace stage {
namespace {

// The launch's own grace and clean close (its definition's close, in launch.json) in place of the default.
LadderConfig ladderFor(LadderConfig config, const LaunchInfo& launch) {
    config.graceMs = launch.closeGraceMs;
    config.clean = launch.closeClean;
    return config;
}

}  // namespace

const char* toString(ActKind k) {
    switch (k) {
        case ActKind::SpawnGame: return "spawn-game";
        case ActKind::WriteRa: return "write-ra";
        case ActKind::SignalGame: return "signal-game";
        case ActKind::CgroupKill: return "cgroup-kill";
        case ActKind::CgroupFreeze: return "cgroup-freeze";
        case ActKind::StartOverlay: return "start-overlay";
        case ActKind::SignalOverlay: return "signal-overlay";
        case ActKind::StartRescue: return "start-rescue";
        case ActKind::SignalRescue: return "signal-rescue";
        case ActKind::SetKey: return "set-key";
        case ActKind::ChannelSend: return "channel-send";
        case ActKind::Log: return "log";
        case ActKind::Miss: return "miss";
        case ActKind::Exit: return "exit";
        case ActKind::Reply: return "reply";
        case ActKind::CheckCgroup: return "check-cgroup";
        case ActKind::ReadWork: return "read-work";
        case ActKind::ServeSock: return "serve-sock";
        case ActKind::DropHeartbeat: return "drop-heartbeat";
    }
    return "?";
}

const char* toString(StageCore::GameState s) {
    switch (s) {
        case StageCore::GameState::Starting: return "starting";
        case StageCore::GameState::Running: return "running";
        case StageCore::GameState::Ending: return "ending";
        case StageCore::GameState::Between: return "between";
        case StageCore::GameState::Gone: return "gone";
    }
    return "?";
}

StageCore::StageCore(StageConfig config, StageSetup setup)
    : config_(config),
      setup_(std::move(setup)),
      ladder_(ladderFor(config_.ladder, setup_.launch), setup_.launch.retroarch(), setup_.haveCgroup),
      runState_(config_.runState, setup_.launch.retroarch()),
      overlay_(config_.respawn),
      rescue_(config_.respawn),
      watchdog_(config_.heartbeatMs),
      unplug_(setup_.watchOutput, config_.unplugMs) {}

Acts StageCore::start(Ms now) {
    Acts out;
    out.push_back(Act::log("launch of " + setup_.launch.definition + " (" + setup_.display +
                           (setup_.launch.retroarch() ? ", RetroArch commands on stdin" : "") +
                           (setup_.haveCgroup ? "" : ", no cgroup") + ")"));
    out.push_back(Act::setKey(kKeyStageDisplay, setup_.display));
    // The launch guard's start (C3): nothing drawn yet, and when this launch began.
    out.push_back(Act::setKey(kKeyGameDrawn, ""));
    // A "1" left by a stage that was killed would leave this game running under every menu.
    out.push_back(Act::setKey(kKeyGameClosing, ""));
    if (setup_.bootMs > 0) out.push_back(Act::setKey(kKeyGameStartMs, std::to_string(setup_.bootMs)));
    // overlay.md 4.4 step 4: the overlay first, parked, then the game.
    if (setup_.overlay) {
        // The overlay leaves a raise to the CPU Quick Menu only while this reads "running": a value
        // left by a stage that was killed would leave no menu at all.
        out.push_back(Act::setKey(kKeyRescueSvc, "stopped"));
        append(&out, startFirstOverlay(now));
    }
    if (rescueOn()) {
        // A key left at 1 (a stage that was killed with the CPU menu up) would keep the overlay down.
        out.push_back(Act::setKey(kKeyRescueActive, "0"));
        append(&out, startRescue(now));
    }
    if (setup_.overlay && setup_.overlayOpensCard) {
        gameHeldUntil_ = now + config_.cardFreeMs;
        out.push_back(Act::log("software driver: the game waits until the overlay has given up the card"));
        return out;
    }
    out.push_back(Act::spawnGame());
    return out;
}

Acts StageCore::startHeldGame(const std::string& why) {
    if (gameHeldUntil_ == kNever) return {};
    gameHeldUntil_ = kNever;
    return {Act::log(why + ": the game starts"), Act::spawnGame()};
}

Acts StageCore::startOverlay(Ms now) {
    overlay_.starting(now);
    return {Act::startOverlay()};
}

Acts StageCore::startFirstOverlay(Ms now) {
    Acts out{Act::dropHeartbeat()};
    append(&out, startOverlay(now));
    return out;
}

Acts StageCore::startRescue(Ms now) {
    rescue_.starting(now);
    return {Act::startRescue()};
}

bool StageCore::childrenGone() const {
    return !overlay_.running() && !overlay_.isStarting() && !rescue_.running() && !rescue_.isStarting();
}

bool StageCore::stopChildren(Ms now, Acts* out) {
    bool any = false;
    if (overlay_.running()) {
        out->push_back(Act::log("the launch is over: SIGTERM to the overlay"));
        out->push_back(Act::signalOverlay(SIGTERM));
        any = true;
    }
    if (rescue_.running()) {
        out->push_back(Act::log("the launch is over: SIGTERM to thimsy-rescue"));
        out->push_back(Act::signalRescue(SIGTERM));
        any = true;
    }
    if (any) {
        overlayStopAt_ = now + config_.overlayStopMs;
        exitAt_ = now + 2 * config_.overlayStopMs;
    }
    return any;
}

Acts StageCore::overlayStarted(Ms now, int pid) {
    if (done_) return {};
    overlay_.started(now, pid);
    if (pid > 0 && stopping_) {   // started while the launch ended (finish waited for the fork)
        Acts out;
        stopChildren(now, &out);
        return out;
    }
    if (pid > 0) return {Act::log("overlay started, pid " + std::to_string(pid))};
    Acts out{Act::log("the overlay could not be started")};
    if (overlay_.gaveUp()) {
        out.push_back(Act::log("the overlay failed 5 times in a minute: not started again; the hotkey opens "
                               "the emulator's own menu"));
        out.push_back(Act::setKey(kKeyOverlayPath, "none"));
        path_ = "none";
        append(&out, startHeldGame("no overlay"));
    }
    if (stopping_ && childrenGone()) append(&out, exitNow());
    return out;
}

Acts StageCore::overlayExited(Ms now) {
    if (done_) return {};
    const bool deliberate = killPending_;
    killPending_ = false;
    if (stopping_) {
        overlay_.exited(now, false);
        return childrenGone() ? exitNow() : Acts();
    }
    if (state_ == GameState::Between || (switched_ && state_ == GameState::Starting)) {
        // The switch's menu is gone: nothing can start the new game, so the launch ends and the
        // session starts the home with the launch_failed notice (status 4). No respawn.
        overlay_.exited(now, deliberate);
        Acts out{Act::log("the overlay exited between games: the switch failed")};
        append(&out, finish(now, kExitSwitchFailed));
        return out;
    }
    Acts out;
    if (keepOverlay_) {
        // It died while the old game was closing for its switch, and only that overlay knew the next one:
        // the game still ends by its ladder, then the launch does, not after 20 s of an empty Between.
        out.push_back(Act::log("the overlay exited while a switch was closing the game: no next game comes"));
        keepOverlay_ = false;
        exitStatus_ = kExitSwitchFailed;
    }
    watchdog_.disarm();
    // A dead overlay holds nothing: its hook lifts the gate when the socket closes, and padd drops
    // its intercept lease with its tap connection (guard 3). The stage drops its reasons, and
    // leaves thimsy-rescue's: its menu may be up over the game.
    append(&out, runState_.remove(now, kOverlayReasons));
    const bool again = overlay_.exited(now, deliberate);
    if (again) {
        out.push_back(Act::log(std::string(deliberate ? "overlay killed for a restart" : "overlay exited") +
                               "; started again in " + std::to_string(overlay_.restartAt() - now) + " ms"));
    } else if (overlay_.gaveUp()) {
        out.push_back(Act::log("the overlay exited 5 times in a minute: not started again; the hotkey opens "
                               "the emulator's own menu"));
        out.push_back(Act::setKey(kKeyOverlayPath, "none"));
        path_ = "none";
        append(&out, startHeldGame("no overlay"));
    }
    return out;
}

Acts StageCore::resetOverlay(Ms now, const std::string& why) {
    Acts out{Act::log(why + ": the overlay's reasons are dropped and it is started again")};
    watchdog_.disarm();
    append(&out, runState_.remove(now, kOverlayReasons));
    if (overlay_.running()) {
        killPending_ = true;
        out.push_back(Act::signalOverlay(SIGKILL));
    } else if (setup_.overlay) {
        // Between two crashes, or given up: a player who asks for the menu gets another try at once.
        overlay_.startNow(now);
    }
    return out;
}

Acts StageCore::rescueStarted(Ms now, int pid) {
    if (done_) return {};
    rescue_.started(now, pid);
    if (pid > 0 && stopping_) {   // started while the launch ended (finish waited for the fork)
        Acts out = setRescueSvc(true);
        stopChildren(now, &out);
        return out;
    }
    if (pid > 0) {
        Acts out = setRescueSvc(true);
        out.push_back(Act::log("thimsy-rescue started, pid " + std::to_string(pid)));
        return out;
    }
    Acts out{Act::log("thimsy-rescue could not be started")};
    if (rescue_.gaveUp()) {
        out.push_back(Act::log("thimsy-rescue failed 5 times in a minute: not started again; only the overlay's "
                               "Quick Menu is left"));
    }
    if (stopping_ && childrenGone()) append(&out, exitNow());
    return out;
}

Acts StageCore::rescueExited(Ms now) {
    if (done_) return {};
    // A rescue that died with its menu up left rescue_active at 1: nothing else clears it, and the
    // overlay never raises while it is set. Cleared whatever the stage heard: the rescue writes the key
    // before it sends `rescue-active 1`. After a park the key is the next launch's.
    Acts out = setRescueSvc(false);
    if (rescueActive_) {
        out.push_back(Act::log("thimsy-rescue exited with its menu up"));
        append(&out, setRescueActive(false));
    }
    if (!keysGivenUp_) out.push_back(Act::setKey(kKeyRescueActive, "0"));
    // A dead rescue holds nothing either: the game it paused under its menu would stay held with
    // no menu to resume it from.
    if (runState_.has(kReasonRescue)) {
        out.push_back(Act::log("thimsy-rescue exited holding the game: its hold is dropped"));
        append(&out, runState_.remove(now, kReasonRescue));
    }
    if (stopping_) {
        rescue_.exited(now, false);
        if (childrenGone()) append(&out, exitNow());
        return out;
    }
    if (rescue_.exited(now, false)) {
        out.push_back(Act::log("thimsy-rescue exited; started again in " + std::to_string(rescue_.restartAt() - now) +
                               " ms"));
    } else if (rescue_.gaveUp()) {
        out.push_back(Act::log("thimsy-rescue exited 5 times in a minute: not started again; only the overlay's "
                               "Quick Menu is left"));
    }
    return out;
}

Acts StageCore::setRescueSvc(bool running) {
    if (running == rescueSvcRunning_) return {};
    rescueSvcRunning_ = running;
    return {Act::setKey(kKeyRescueSvc, running ? "running" : "stopped")};
}

Acts StageCore::setRescueActive(bool on) {
    if (on == rescueActive_) return {};
    rescueActive_ = on;
    overlay_.hold(on);
    return {Act::log(on ? "the CPU Quick Menu is up: the overlay's restart waits for it"
                        : "the CPU Quick Menu is down")};
}

Acts StageCore::gameSpawned(Ms now, int pid) {
    if (done_ || state_ != GameState::Starting) return {};
    gamePid_ = pid;
    gameSince_ = now;
    state_ = GameState::Running;
    Acts out{Act::log("game running, pid " + std::to_string(pid))};
    const Pending p = pending_;
    pending_ = Pending::None;
    if (p == Pending::Close || p == Pending::CloseSave)
        append(&out, close(now, false, p == Pending::CloseSave));
    if (p == Pending::CloseNow) append(&out, closeNow(now));
    return out;
}

Acts StageCore::spawnFailed(Ms now, const std::string& why) {
    if (done_ || state_ != GameState::Starting) return {};
    Acts out{Act::log("the session could not start the game: " + why)};
    append(&out, finish(now, switched_ ? kExitSwitchFailed : kExitSpawnFailed));
    return out;
}

Acts StageCore::gameExited(Ms now) {
    if (done_ || mainExited_ || state_ == GameState::Starting || state_ == GameState::Gone) return {};
    if (state_ == GameState::Between) return {};
    if (moving()) exitStatus_ = kExitSwitchFailed;   // it ended itself over its new screen
    mainExited_ = true;
    // parity-07: the step the game's main process ended in, before mainExited() moves the ladder on
    // to sweep up what is left of the cgroup (that kill is not how the game ended).
    closedStep_ = ladder_.step();
    if (!setup_.haveCgroup) {
        Acts out = ladder_.mainExited(now);
        if (keepOverlay_) {
            append(&out, enterBetween(now));
            return out;
        }
        append(&out, finish(now, exitStatus_));
        return out;
    }
    state_ = GameState::Ending;
    return ladder_.mainExited(now);
}

Acts StageCore::cgroupPopulated(Ms) {
    // In Starting too: the game may be in before the session's `spawned` is read.
    if (done_ || inCgroup_) return {};
    inCgroup_ = true;
    if (state_ == GameState::Gone || ladder_.step() != Ladder::Step::Killed) return {};
    return {Act::log("the game joined its cgroup after the kill: cgroup.kill again"), Act::cgroupKill()};
}

Acts StageCore::cgroupEmptied(Ms now) {
    if (done_ || state_ == GameState::Starting || state_ == GameState::Gone ||
        state_ == GameState::Between)
        return {};
    if (!inCgroup_ && !mainExited_) return {};   // the game has not joined yet
    if (moving()) exitStatus_ = kExitSwitchFailed;   // as in gameExited, which may come second
    Acts out{Act::log("the game's cgroup is empty")};
    if (keepOverlay_) {
        append(&out, enterBetween(now));
        return out;
    }
    append(&out, finish(now, exitStatus_));
    return out;
}

Acts StageCore::enterBetween(Ms now) {
    keepOverlay_ = false;
    // The old game is gone (its cgroup emptied, or its main process ended with no cgroup): its
    // ladder is over. Left in Killed, its unkillable deadline (10 s) would fire in Between and end
    // the launch as unkillable (status 3) before the 20 s switch timer; nextGame resets it.
    ladder_.finished();
    state_ = GameState::Between;
    betweenUntil_ = now + config_.betweenMs;
    gamePid_ = 0;
    gameSince_ = kNever;
    mainExited_ = false;
    stateSaved_ = false;
    drawn_ = false;
    path_ = "unknown";
    pathWhy_.clear();
    Acts out = runState_.dropHolds(false);
    out.push_back(Act::log("between games: the overlay is kept for the switch"));
    out.push_back(Act::setKey(kKeyGameDrawn, ""));
    out.push_back(Act::setKey(kKeyGameStartMs, ""));
    out.push_back(Act::setKey(kKeyGameClosing, ""));
    out.push_back(Act::setKey(kKeyOverlayPath, ""));
    out.push_back(Act::setKey(kKeyOverlayLayout, ""));
    out.push_back(Act::channel("between"));
    return out;
}

Acts StageCore::nextGame(Ms now, const LaunchInfo& info, long long bootMs) {
    if (done_ || state_ != GameState::Between) return {Act::channel("next-failed not-between")};
    if (info.display != setup_.display) {
        return {Act::log("next refused: display " + info.display + ", the launch is " + setup_.display),
                Act::channel("next-failed display")};
    }
    setup_.launch = info;
    if (bootMs > 0) setup_.bootMs = bootMs;
    switched_ = true;
    moveLeft_ = 0;
    betweenUntil_ = kNever;
    state_ = GameState::Starting;
    gamePid_ = 0;
    mainExited_ = false;
    inCgroup_ = false;
    stateSaved_ = false;
    drawn_ = false;
    path_ = "unknown";
    pathWhy_.clear();
    ladder_.reset(info.retroarch(), info.closeGraceMs, info.closeClean);
    runState_.resetForNext(info.retroarch());
    unplug_.reset(isExternalConnector(info.output));
    Acts out{Act::log("next game: " + info.definition + " (rotation " + std::to_string(info.rotation) + ")")};
    out.push_back(Act::setKey(kKeyGameDrawn, ""));
    if (setup_.bootMs > 0) out.push_back(Act::setKey(kKeyGameStartMs, std::to_string(setup_.bootMs)));
    out.push_back(Act::setKey(kKeyOverlayPath, ""));
    out.push_back(Act::setKey(kKeyOverlayLayout, ""));
    if (rescue_.parked()) {   // ended with the old game (endMenus): the new one has its CPU Quick Menu too
        rescue_.park(false);
        if (rescueOn() && !rescue_.running() && !rescue_.isStarting() && !rescue_.gaveUp())
            append(&out, startRescue(now));
    }
    out.push_back(Act::spawnGame());
    return out;
}

void StageCore::endMenus(bool own, Acts* out) {
    const bool holds = runState_.has(kOverlayReasons);
    if (!rescueActive_ && !(own && holds)) return;
    out->push_back(Act::log("the game is asked to end: the menu that holds it goes first"));
    // The summon first: with the CPU Quick Menu gone the overlay would answer it, and hold the game again.
    out->push_back(Act::setKey(padd::kSummonKey, "0"));
    out->push_back(Act::setKey(padd::kShowOverlayKey, "0"));
    if (holds) {
        watchdog_.disarm();
        overlay_.park(true);   // no crash, and not started again
        if (overlay_.running()) out->push_back(Act::signalOverlay(SIGKILL));
    }
    if (rescueActive_) {
        rescue_.park(true);
        if (rescue_.running()) out->push_back(Act::signalRescue(SIGKILL));
    }
}

void StageCore::sayClosing(Acts* out) {
    // Since a park the keys are the next launch's, which is not the one that closes.
    if (!keysGivenUp_) out->push_back(Act::setKey(kKeyGameClosing, "1"));
}

Acts StageCore::close(Ms now, bool own, bool save) {
    if (state_ == GameState::Between) return finish(now, kExitSwitchFailed);
    keepOverlay_ = false;
    switch (state_) {
        case GameState::Starting:
            if (gameHeldUntil_ != kNever) return finish(now, kExitDone);
            if (pending_ == Pending::None || (save && pending_ == Pending::Close))
                pending_ = save ? Pending::CloseSave : Pending::Close;
            return {Act::log("close before the game started: done once it has")};
        case GameState::Running: {
            Acts out;
            if (parkPending_) append(&out, parkFailed(now, "error the game is closing"));
            sayClosing(&out);
            endMenus(own, &out);
            if (parked_) out.push_back(Act::log("a parked launch closes: thawed for its ladder"));
            parked_ = false;   // dropHolds thaws it: QUIT or SIGTERM must reach it
            append(&out, runState_.dropHolds(true));
            ladder_.hold(now, false);
            append(&out, save ? ladder_.closeSave(now) : ladder_.close(now));
            return out;
        }
        default:
            return {};
    }
}

Acts StageCore::closeNow(Ms now, bool own) {
    if (state_ == GameState::Between) return finish(now, kExitSwitchFailed);
    // giveUp after a switch start that never drew: home with the launch_failed notice (status 4).
    if (switched_ && !drawn_) exitStatus_ = kExitSwitchFailed;
    keepOverlay_ = false;
    switch (state_) {
        case GameState::Starting:
            if (gameHeldUntil_ != kNever) return finish(now, kExitDone);
            pending_ = Pending::CloseNow;
            return {Act::log("close now before the game started: done once it has")};
        case GameState::Running:
        case GameState::Ending: {
            Acts out;
            if (parkPending_) append(&out, parkFailed(now, "error the game is closing"));
            sayClosing(&out);
            if (ladder_.clean()) endMenus(own, &out);   // a kill needs nobody's leave
            parked_ = false;
            // cgroup.kill kills a frozen cgroup too; a program that is asked first must run to end itself.
            append(&out, runState_.dropHolds(ladder_.clean()));
            ladder_.hold(now, false);
            append(&out, ladder_.closeNow(now));
            return out;
        }
        default:
            return {};
    }
}

Acts StageCore::closeKeep(Ms now) {
    // Only a running game with no close already under way can be switched away from; one that Close Game
    // asked to end is waited for, and the switch goes on once it has.
    const bool joins = ladder_.step() == Ladder::Step::Clean;
    if (state_ != GameState::Running || (ladder_.running() && !joins)) return {};
    keepOverlay_ = true;
    if (joins) {
        exitStatus_ = kExitDone;
        return {Act::log("close keep: the game is ending itself; the next one starts once it has")};
    }
    Acts out;
    sayClosing(&out);
    append(&out, runState_.dropHolds(true));
    ladder_.hold(now, false);
    append(&out, ladder_.close(now));
    return out;
}

// The overlay reports the first frame (the hook talks to it), so without a running one nothing is known.
// It still waits for that frame while the path is unknown (first_frame_timeout_s, 60 s for PortMaster,
// which unpacks itself first); after its "no-hook" a program may have shown what no hook saw.
bool StageCore::neverDrew(Ms now) const {
    const bool starting = now - gameSince_ < config_.startWatchMs || path_ == "unknown";
    return gameSince_ != kNever && starting && !drawn_ && !parked_ && closedStep_ == Ladder::Step::Idle &&
           overlay_.running();
}

Acts StageCore::finish(Ms now, int status) {
    if (stopping_ || done_) return {};
    if (!mainExited_) closedStep_ = ladder_.step();   // else gameExited() kept it
    exitStatus_ = status == kExitDone && neverDrew(now) ? kExitNeverDrew : status;
    betweenUntil_ = kNever;
    gameHeldUntil_ = kNever;
    keepOverlay_ = false;
    state_ = GameState::Gone;
    stopping_ = true;
    if (status != kExitUnkillable) ladder_.finished();
    runState_.dropHolds(false);
    watchdog_.disarm();
    overlay_.stop();
    rescue_.stop();
    Acts out;
    if (sessionClose_) {
        // parity-07: report how the session's close ended (the ladder step the game's main process
        // ended in, read before the sweep-up kill and before finished() resets it): Graceful ->
        // graceful, Term -> term, Killed/GaveUp -> killed; Idle/Done send nothing.
        const char* how = nullptr;
        switch (closedStep_) {
            case Ladder::Step::Graceful: how = "graceful"; break;
            case Ladder::Step::Term: how = "term"; break;
            case Ladder::Step::Killed:
            case Ladder::Step::GaveUp: how = "killed"; break;
            default: break;
        }
        if (how) out.push_back(Act::channel(closedMessage(how, stateSaved_)));
        sessionClose_ = false;
    }
    if (stopChildren(now, &out)) return out;
    if (!childrenGone()) {   // a fork's result is still to come (overlayStarted, rescueStarted)
        exitAt_ = now + config_.overlayStopMs;
        return out;
    }
    append(&out, exitNow());
    return out;
}

Acts StageCore::exitNow() {
    if (done_) return {};
    done_ = true;
    overlayStopAt_ = kNever;
    exitAt_ = kNever;
    Acts out;
    // The launch is over (C3): no first frame or start stays behind for the next launch to read. Since a
    // park these keys are the next launch's: a parked launch that ends leaves them alone.
    if (!keysGivenUp_) {
        out.push_back(Act::setKey(kKeyStageDisplay, ""));
        out.push_back(Act::setKey(kKeyGameDrawn, ""));
        if (setup_.bootMs > 0) out.push_back(Act::setKey(kKeyGameStartMs, ""));
        out.push_back(Act::setKey(kKeyGameClosing, ""));
        // A menu that ended with its game (the way home: it stays up until then) leaves its request. The
        // home would take it for an app in front of it and wait, and the next game would start under it.
        if (setup_.overlay) {
            out.push_back(Act::setKey(padd::kSummonKey, "0"));
            out.push_back(Act::setKey(padd::kShowOverlayKey, "0"));
        }
    }
    if (rescueActive_) {   // the stage stopped waiting for the rescue to exit
        rescueActive_ = false;
        out.push_back(Act::setKey(kKeyRescueActive, "0"));
    }
    append(&out, setRescueSvc(false));
    out.push_back(Act::log("stage exits, status " + std::to_string(exitStatus_)));
    out.push_back(Act::exit(exitStatus_));
    return out;
}

StageCore::Answer StageCore::verb(Ms now, const Verb& v, bool fromChannel) {
    Answer a;
    a.reply = "ok";
    if (done_) {
        a.reply = "error the stage is exiting";
        return a;
    }
    switch (v.kind) {
        case VerbKind::Pause:
            if (state_ == GameState::Gone || state_ == GameState::Ending || state_ == GameState::Between) {
                a.reply = "error no game";
                break;
            }
            // Asked to end, RetroArch must not be toggled into its pause by a menu: it would not save.
            if ((v.reason & kOverlayReasons) && ladder_.running()) {
                a.reply = "error the game is closing";
                break;
            }
            a.acts = runState_.add(now, v.reason);
            break;
        case VerbKind::Resume:
            a.acts = runState_.remove(now, v.reason);
            break;
        case VerbKind::Close:
        case VerbKind::CloseSave:
            // parity-07: report how it ended. Not one Close Game asked for (Clean): it is no save to go on with.
            if (fromChannel && ladder_.step() != Ladder::Step::Clean) sessionClose_ = true;
            a.acts = close(now, false, v.kind == VerbKind::CloseSave);
            break;
        case VerbKind::CloseNow:
            sessionClose_ = false;   // `close now` sends no `closed` (it does not save)
            a.acts = closeNow(now);
            break;
        case VerbKind::CloseKeep:
            if (state_ != GameState::Running ||
                (ladder_.running() && ladder_.step() != Ladder::Step::Clean)) {
                a.reply = "error no game";
                break;
            }
            a.acts = closeKeep(now);
            break;
        case VerbKind::Next:
            // The shell re-reads launch.json and calls nextGame(); the verb alone starts nothing.
            a.reply = "error next needs launch.json";
            break;
        case VerbKind::Ra:
            if (!setup_.launch.retroarch()) {
                a.reply = "error the game is not RetroArch";
            } else if (state_ != GameState::Running) {
                a.reply = "error no game";
            } else {
                a.acts.push_back(Act::log("ra " + v.arg));
                a.acts.push_back(Act::writeRa(v.arg));
            }
            break;
        case VerbKind::Heartbeat:
            // The overlay beats on while it waits for the park's answer, and its `heartbeat off` finds no
            // stage.sock any more: a watch armed here would keep a parked stage awake and kill the
            // overlay of the unpark.
            if (parked_ || parkPending_) break;
            if (!watchdog_.armed()) a.acts.push_back(Act::log("heartbeat: the menu is shown, the watch is armed"));
            watchdog_.beat(now);
            break;
        case VerbKind::HeartbeatOff:
            if (watchdog_.armed()) a.acts.push_back(Act::log("heartbeat off: the menu is hidden"));
            watchdog_.disarm();
            break;
        case VerbKind::CardFree:
            a.acts = startHeldGame("the overlay has given up the card");
            break;
        case VerbKind::OverlayReset:
            if (state_ == GameState::Between || (switched_ && state_ == GameState::Starting)) {
                // No respawn between games (overlayExited): a reset ends the switch the same way.
                a.acts = finish(now, kExitSwitchFailed);
                break;
            }
            a.acts = resetOverlay(now, "overlay-reset");
            break;
        case VerbKind::RescueActive:
            if (v.arg == "1" && !rescue_.running()) {   // no rescue would ever say 0
                a.reply = "error no rescue";
                break;
            }
            a.acts = setRescueActive(v.arg == "1");
            // Opened over a game that was asked to end: it would hold it in the gate (endMenus).
            if (rescueActive_ && ladder_.waiting()) endMenus(false, &a.acts);
            break;
        case VerbKind::Path:
            if (state_ == GameState::Between) break;  // no game: nothing drew
            // The hook connects at the game's first flip, so its first `path` is the game's first
            // frame: the launch guard's "drew" (C3). The overlay's own no-hook report is not.
            if (!drawn_ && !(v.arg == "none" && v.why == kNoHookWhy)) {
                drawn_ = true;
                a.acts.push_back(Act::log("the game's first frame reached the hook"));
                a.acts.push_back(Act::setKey(kKeyGameDrawn, setup_.launch.definition));
            }
            if (v.arg != path_) {
                a.acts.push_back(Act::log("the menu's path: " + v.arg + (v.why.empty() ? std::string() : " (" + v.why + ")")));
                if (v.arg == "none") {
                    const std::string key = missKey(setup_.launch);
                    if (!key.empty()) a.acts.push_back(Act::miss(key, v.why.empty() ? "path none" : v.why));
                }
            }
            path_ = v.arg;
            pathWhy_ = v.why;
            break;
        case VerbKind::Status:
            a.reply = status();
            break;
        case VerbKind::Park:
            // Keep Running (parity item 19): the overlay's way home freezes the game. The answer
            // waits for the freezer (cgroupFrozen), so the overlay hides only over a frozen game.
            if (state_ != GameState::Running || ladder_.step() != Ladder::Step::Idle) {
                a.reply = "error no game";
            } else if (!setup_.haveCgroup) {
                a.reply = "error no cgroup";
            } else if (parked_ || parkPending_) {
                a.reply = "error already parked";
            } else {
                parkPending_ = true;
                parkDeadline_ = now + kParkFreezeMs;
                parkPollAt_ = now + kParkPollMs;
                watchdog_.hold(true, now);
                a.acts.push_back(Act::log("park: the game is frozen behind the home"));
                append(&a.acts, runState_.add(now, kReasonPark));
                a.acts.push_back(Act::checkCgroup());   // the fake tree, and a fast kernel, are frozen at once
                a.reply.clear();
                a.deferred = true;
            }
            break;
        case VerbKind::Lease:
            if (!hasLease_ || parked_) {
                a.reply = "error no lease";
            } else if (v.arg == "shown") {
                if (moveLeft_ > 0) a.acts.push_back(Act::log("the game shows on its new screen"));
                moveLeft_ = 0;
            } else if (v.arg == "refused") {
                if (state_ == GameState::Running && ladder_.step() == Ladder::Step::Idle)
                    a.acts = moveFailed(now, "the plane hook cannot show it there");
            } else {
                a.reply = "lease";
                if (leaseRotation_ >= 0) a.reply += " " + std::to_string(leaseRotation_);
                a.withLease = true;
            }
            break;
        case VerbKind::Unpark:
            if (!fromChannel) {
                a.reply = "error unpark comes from the session only";
                break;
            }
            if (!parked_) {
                a.acts.push_back(Act::channel("unpark-failed not parked"));
                break;
            }
            parked_ = false;
            keysGivenUp_ = false;
            parkKillAt_ = kNever;
            overlay_.park(false);
            rescue_.park(false);
            {
                // Still moving from an earlier unpark: parked again before the game had shown there.
                bool moved = moveLeft_ > 0;
                std::string& output = setup_.launch.output;
                if (!v.arg.empty()) {
                    const std::string to = v.arg == "-" ? std::string() : v.arg;
                    moved = moved || to != output;
                    output = to;
                    leaseRotation_ = v.rotation;
                }
                moveLeft_ = moved ? kMoveSteps : 0;
                moveTickAt_ = moved ? now + kMoveStepMs : kNever;
                if (moved)
                    a.acts.push_back(Act::log("the game moves to " + (output.empty() ? "the built-in screen" : output)));
            }
            unplug_.reset(isExternalConnector(setup_.launch.output));
            // stage.sock first: the game's hook asks it for the lease as soon as the game runs.
            a.acts.push_back(Act::serveSock(true));
            a.acts.push_back(Act::setKey(kKeyStageDisplay, setup_.display));
            if (drawn_) a.acts.push_back(Act::setKey(kKeyGameDrawn, setup_.launch.definition));
            // The sleep's hold too: a sleep that met the park left it here, and its thaw went to no launch (the
            // session wakes the one in front only). The device is awake, or nobody could start the game.
            append(&a.acts, runState_.remove(now, kReasonPark | kReasonSleep));
            watchdog_.setAsleep(false, now);
            if (setup_.overlay && !overlay_.running() && !overlay_.isStarting() && !overlay_.gaveUp())
                append(&a.acts, startFirstOverlay(now));
            if (rescueOn() && !rescue_.running() && !rescue_.isStarting() && !rescue_.gaveUp())
                append(&a.acts, startRescue(now));
            a.acts.push_back(Act::log("unpark: the game is thawed and its overlay started again"));
            a.acts.push_back(Act::channel("unparked"));
            break;
        case VerbKind::FreezeSleep:
            if (!fromChannel) {
                a.reply = "error freeze comes from the session only";
                break;
            }
            a.acts = runState_.add(now, kReasonSleep);
            ladder_.hold(now, true);
            watchdog_.setAsleep(true, now);
            a.acts.push_back(Act::channel("frozen sleep"));
            break;
        case VerbKind::ThawSleep:
            if (!fromChannel) {
                a.reply = "error thaw comes from the session only";
                break;
            }
            a.acts = runState_.remove(now, kReasonSleep);
            ladder_.hold(now, false);
            watchdog_.setAsleep(false, now);
            a.acts.push_back(Act::channel("thawed sleep"));
            break;
        case VerbKind::Invalid:
            a.reply = "error " + v.arg;
            break;
    }
    return a;
}

Acts StageCore::cgroupFrozen(Ms now, bool frozen) {
    if (done_ || !parkPending_ || !frozen) return {};
    return parkDone(now);
}

Acts StageCore::gameWork(Ms now, int64_t cpuUsec) {
    if (done_ || state_ != GameState::Running) return {};
    return ladder_.work(now, cpuUsec);
}

// The freeze took: the overlay hears `ok` and hides; the children are stopped, stage.sock is given
// up for the next launch's stage, the launch keys go, and the session is told.
Acts StageCore::parkDone(Ms now) {
    parkPending_ = false;
    parkDeadline_ = kNever;
    parkPollAt_ = kNever;
    parked_ = true;
    keysGivenUp_ = true;
    watchdog_.disarm();   // the overlay goes
    watchdog_.hold(false, now);
    unplug_.reset(false);   // nothing of it is on a screen: the unpark names the next one
    Acts out{Act::reply("ok"), Act::log("parked: the game's cgroup is frozen; the overlay and the rescue stop")};
    overlay_.park(true);
    rescue_.park(true);
    if (overlay_.running()) out.push_back(Act::signalOverlay(SIGTERM));
    if (rescue_.running()) out.push_back(Act::signalRescue(SIGTERM));
    if (overlay_.running() || rescue_.running()) parkKillAt_ = now + config_.overlayStopMs;
    out.push_back(Act::serveSock(false));
    out.push_back(Act::setKey(kKeyStageDisplay, ""));
    out.push_back(Act::setKey(kKeyGameDrawn, ""));
    if (setup_.bootMs > 0) out.push_back(Act::setKey(kKeyGameStartMs, ""));
    // The rescue's keys too, now: at its exit the next launch's rescue may run already.
    if (rescueActive_) {
        append(&out, setRescueActive(false));
        out.push_back(Act::setKey(kKeyRescueActive, "0"));
    }
    append(&out, setRescueSvc(false));
    out.push_back(Act::channel("parked"));
    return out;
}

Acts StageCore::parkFailed(Ms now, const std::string& why) {
    parkPending_ = false;
    parkDeadline_ = kNever;
    parkPollAt_ = kNever;
    // The menu is still up. What kept the game from freezing (the GPU's driver) may have hung the overlay too.
    watchdog_.hold(false, now);
    Acts out{Act::log("park failed (" + why + "): the game runs on")};
    append(&out, runState_.remove(now, kReasonPark));
    out.push_back(Act::reply(why));
    return out;
}

bool StageCore::moving() const {
    return moveLeft_ > 0 && state_ == GameState::Running && !parked_ && ladder_.step() == Ladder::Step::Idle;
}

// The game saves as at any close; status 4 has the session bring the home up with its notice. The stage's
// own close: the overlay does not know of it, and a menu it just opened would hold the game in the gate.
Acts StageCore::moveFailed(Ms now, const std::string& why) {
    moveLeft_ = 0;
    exitStatus_ = kExitSwitchFailed;
    Acts out{Act::log("the game cannot move to the other screen (" + why + "): closing it")};
    append(&out, close(now, true));
    return out;
}

Acts StageCore::raStatus(Ms now, thimsyra::RaStatus status) {
    if (done_) return {};
    return runState_.raStatus(now, status);
}

Acts StageCore::outputChanged(Ms now, bool connected) {
    if (done_ || state_ == GameState::Gone) return {};
    unplug_.changed(now, connected);
    return {};
}

Acts StageCore::terminate(Ms now) {
    if (done_) return {};
    ++terminations_;
    if (state_ == GameState::Starting) {
        Acts out{Act::log("SIGTERM before the game started: the stage exits (the session cleans the cgroup)")};
        append(&out, finish(now, exitStatus_));
        return out;
    }
    if (state_ == GameState::Between) {
        Acts out{Act::log("SIGTERM between games: the switch ends")};
        append(&out, finish(now, kExitSwitchFailed));
        return out;
    }
    if (terminations_ == 1) {
        Acts out{Act::log("SIGTERM: closing the game")};
        append(&out, close(now, true));
        return out;
    }
    Acts out{Act::log("SIGTERM again: closing the game now")};
    append(&out, closeNow(now, true));
    return out;
}

Acts StageCore::onTick(Ms now) {
    if (done_) return {};
    Acts out;
    if (stopping_) {
        if (now >= overlayStopAt_) {
            overlayStopAt_ = kNever;
            if (overlay_.running()) {
                out.push_back(Act::log("the overlay ignored SIGTERM: SIGKILL"));
                out.push_back(Act::signalOverlay(SIGKILL));
            }
            if (rescue_.running()) {
                out.push_back(Act::log("thimsy-rescue ignored SIGTERM: SIGKILL"));
                out.push_back(Act::signalRescue(SIGKILL));
            }
        }
        if (now >= exitAt_) append(&out, exitNow());
        return out;
    }
    const Ladder::Step before = ladder_.step();
    append(&out, ladder_.onTick(now));
    if (before != Ladder::Step::GaveUp && ladder_.step() == Ladder::Step::GaveUp) {
        append(&out, finish(now, kExitUnkillable));
        return out;
    }
    append(&out, runState_.onTick(now));
    if (now >= gameHeldUntil_)
        append(&out, startHeldGame("no card-free in " + std::to_string(config_.cardFreeMs / 1000) + " s"));
    if (state_ == GameState::Between && now >= betweenUntil_) {
        out.push_back(Act::log("between games for 20 s: the switch failed"));
        append(&out, finish(now, kExitSwitchFailed));
        return out;
    }
    if (parkPending_ && now >= parkDeadline_) {
        append(&out, parkFailed(now, "error frozen"));
    } else if (parkPending_ && now >= parkPollAt_) {
        parkPollAt_ = now + kParkPollMs;
        out.push_back(Act::checkCgroup());
    }
    if (now >= parkKillAt_) {
        parkKillAt_ = kNever;
        if (overlay_.running()) {
            out.push_back(Act::log("the overlay ignored the park's SIGTERM: SIGKILL"));
            out.push_back(Act::signalOverlay(SIGKILL));
        }
        if (rescue_.running()) {
            out.push_back(Act::log("thimsy-rescue ignored the park's SIGTERM: SIGKILL"));
            out.push_back(Act::signalRescue(SIGKILL));
        }
    }
    if (watchdog_.due(now)) {
        if (state_ == GameState::Between || (switched_ && state_ == GameState::Starting)) {
            append(&out, finish(now, kExitSwitchFailed));
            return out;
        }
        append(&out, resetOverlay(now, "no heartbeat for 2 s while the menu is shown"));
    }
    if (overlay_.due(now)) append(&out, startOverlay(now));
    if (rescue_.due(now)) append(&out, startRescue(now));
    if (moving() && now >= moveTickAt_) {
        moveTickAt_ = now + kMoveStepMs;
        // Held (a menu over it, a sleep, a park) it draws nothing: only its own time counts.
        if (runState_.reasons() == 0 && --moveLeft_ == 0) append(&out, moveFailed(now, "no picture in time"));
    }
    // Not while a park is awaited: done, it drops the watch; refused, the unplug closes the game then.
    if (state_ != GameState::Between && !parkPending_ && unplug_.fire(now)) {
        out.push_back(Act::log("the game's output has been disconnected for 2 s: closing the game"));
        append(&out, close(now, true));
    }
    return out;
}

Ms StageCore::nextDeadline() const {
    if (done_) return kNever;
    if (stopping_) return earliest(overlayStopAt_, exitAt_);
    Ms d = earliest(ladder_.nextDeadline(), betweenUntil_);
    d = earliest(d, gameHeldUntil_);
    d = earliest(d, runState_.nextDeadline());
    d = earliest(d, watchdog_.nextDeadline());
    d = earliest(d, overlay_.nextDeadline());
    d = earliest(d, rescue_.nextDeadline());
    if (state_ != GameState::Between && !parkPending_) d = earliest(d, unplug_.nextDeadline());   // as onTick
    if (moving()) d = earliest(d, moveTickAt_);
    if (parkPending_) d = earliest(d, earliest(parkDeadline_, parkPollAt_));
    d = earliest(d, parkKillAt_);
    return d;
}

std::string StageCore::status() const {
    std::string s = "status state=";
    s += toString(state_);
    s += " game=" + std::to_string(gamePid_);
    s += " reasons=" + reasonsText(runState_.reasons());
    s += std::string(" ra=") + (setup_.launch.retroarch() ? "1" : "0");
    s += std::string(" toggled=") + (runState_.raToggled() ? "1" : "0");
    s += std::string(" ladder=") + toString(ladder_.step());
    s += " close_ms=" + std::to_string(ladder_.closeMs());
    s += " overlay=" + std::to_string(overlay_.pid());
    if (overlay_.gaveUp()) s += " overlay-gave-up=1";
    if (rescueOn()) {
        s += " rescue=" + std::to_string(rescue_.pid());
        if (rescue_.gaveUp()) s += " rescue-gave-up=1";
        if (rescueActive_) s += " rescue-active=1";
    }
    s += " path=" + path_;
    s += std::string(" heartbeat=") + (watchdog_.armed() ? "armed" : "off");
    if (parked_ || parkPending_) s += parked_ ? " parked=1" : " parked=pending";
    return s;
}

}  // namespace stage
}  // namespace thimsy
