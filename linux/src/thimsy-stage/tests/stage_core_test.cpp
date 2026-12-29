// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-stage's core end to end, with a fake clock (overlay.md section 11, O1's unit tests).
#include <signal.h>

#include <functional>
#include <string>
#include <vector>

#include "NanoLaunchGuard.h"
#include "core/StageCore.h"
#include "gtest/gtest.h"
#include "stage_test_util.h"

using namespace thimsy::stage;
using stagetest::count;
using stagetest::indexOf;
using thimsyra::RaStatus;

namespace {

StageSetup setupFor(bool retroarch, bool overlay = true) {
    StageSetup s;
    s.launch.definition = retroarch ? "retroarch" : "ppsspp";
    s.launch.kind = retroarch ? "retroarch" : "standalone";
    s.launch.rom = "/storage/roms/psp/a.iso";
    s.overlay = overlay;
    return s;
}

// A stage at t=0 whose overlay runs as pid 50 and whose game runs as pid 100 in its cgroup.
struct Running {
    explicit Running(bool retroarch, StageSetup setup = StageSetup(), bool useSetup = false)
        : core(StageConfig(), useSetup ? setup : setupFor(retroarch)) {
        core.start(0);
        core.overlayStarted(0, 50);
        core.gameSpawned(0, 100);
        core.cgroupPopulated(0);
    }
    Acts verb(Ms now, const std::string& packet) { return core.verb(now, parseVerb(packet), false).acts; }
    std::string reply(Ms now, const std::string& packet) { return core.verb(now, parseVerb(packet), false).reply; }
    Acts channel(Ms now, const std::string& packet) {
        ChanMsg m = parseChannel(packet);
        return core.verb(now, m.verb, true).acts;
    }
    StageCore core;
};

}  // namespace

TEST(StageCore, StartsTheOverlayParkedThenAsksForTheGame) {
    StageCore c(StageConfig(), setupFor(false));
    Acts a = c.start(0);
    const int overlay = indexOf(a, ActKind::StartOverlay);
    const int spawn = indexOf(a, ActKind::SpawnGame);
    ASSERT_GE(overlay, 0);
    ASSERT_GE(spawn, 0);
    EXPECT_LT(overlay, spawn);
    EXPECT_EQ(count(a, ActKind::SetKey, kKeyStageDisplay), 1);
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey)].value, "kms");
    EXPECT_EQ(c.state(), StageCore::GameState::Starting);
    c.gameSpawned(10, 100);
    EXPECT_EQ(c.state(), StageCore::GameState::Running);
    EXPECT_EQ(c.gamePid(), 100);
}

TEST(StageCore, NoOverlayWhenTheLaunchHasNone) {
    StageCore c(StageConfig(), setupFor(false, false));
    Acts a = c.start(0);
    EXPECT_EQ(count(a, ActKind::StartOverlay), 0);
    EXPECT_EQ(count(a, ActKind::DropHeartbeat), 0);
    EXPECT_EQ(count(a, ActKind::SpawnGame), 1);
}

namespace {

StageSetup softwareSetup() {
    StageSetup s = setupFor(false);
    s.overlayOpensCard = true;
    return s;
}

}  // namespace

TEST(StageCore, WithASoftwareDriverTheGameStartsOnceTheOverlayHasLeftTheCard) {
    StageCore c(StageConfig(), softwareSetup());
    Acts a = c.start(0);
    EXPECT_EQ(count(a, ActKind::StartOverlay), 1);
    EXPECT_EQ(count(a, ActKind::SpawnGame), 0);
    EXPECT_EQ(count(c.overlayStarted(5, 50), ActKind::SpawnGame), 0);
    EXPECT_EQ(count(c.onTick(5000), ActKind::SpawnGame), 0);
    EXPECT_EQ(count(c.verb(5000, parseVerb("card-free"), false).acts, ActKind::SpawnGame), 1);
    // Each later overlay says it too.
    EXPECT_EQ(count(c.verb(5001, parseVerb("card-free"), false).acts, ActKind::SpawnGame), 0);
    c.gameSpawned(5010, 100);
    EXPECT_EQ(count(c.onTick(30000), ActKind::SpawnGame), 0);
    EXPECT_EQ(count(c.verb(30001, parseVerb("card-free"), false).acts, ActKind::SpawnGame), 0);
}

TEST(StageCore, TheGameDoesNotWaitForeverForASoftwareOverlay) {
    StageCore c(StageConfig(), softwareSetup());
    c.start(0);
    c.overlayStarted(0, 50);
    EXPECT_EQ(c.nextDeadline(), 20000);
    EXPECT_EQ(count(c.onTick(20000), ActKind::SpawnGame), 1);
    EXPECT_EQ(count(c.onTick(20001), ActKind::SpawnGame), 0);
}

TEST(StageCore, AnOverlayThatGivesUpLetsTheHeldGameStart) {
    StageCore c(StageConfig(), softwareSetup());
    c.start(0);
    Ms t = 0;
    int spawns = 0;
    for (int i = 0; i < 5; ++i) {
        c.overlayStarted(t, 50 + i);
        spawns += count(c.overlayExited(++t), ActKind::SpawnGame);
        EXPECT_EQ(spawns, i == 4 ? 1 : 0) << i;
        t += 4000;
        c.onTick(t);
    }
}

TEST(StageCore, ACloseWhileTheGameWaitsStartsNoGame) {
    for (const char* close : {"close", "close now"}) {
        StageCore c(StageConfig(), softwareSetup());
        c.start(0);
        c.overlayStarted(0, 50);
        Acts a = c.verb(100, parseVerb(close), false).acts;
        EXPECT_EQ(count(a, ActKind::SignalOverlay), 1) << close;
        EXPECT_EQ(count(a, ActKind::SpawnGame), 0) << close;
        EXPECT_EQ(count(c.verb(150, parseVerb("card-free"), false).acts, ActKind::SpawnGame), 0) << close;
        a = c.overlayExited(200);
        ASSERT_GE(indexOf(a, ActKind::Exit), 0) << close;
        EXPECT_EQ(c.state(), StageCore::GameState::Gone) << close;
    }
}

TEST(StageCore, GamePauseMessagesAreAllAnswered) {
    // nano/platform/linux/GamePause.cpp's verbs: pause, resume, close now.
    Running r(true);
    EXPECT_EQ(r.reply(0, "pause"), "ok");
    EXPECT_TRUE(r.core.runState().has(kReasonMenu));
    EXPECT_EQ(r.reply(100, "resume"), "ok");
    EXPECT_FALSE(r.core.runState().held());
    EXPECT_EQ(r.reply(200, "close now"), "ok");
}

TEST(StageCore, PauseOnRetroArchAsksThenToggles) {
    Running r(true);
    Acts a = r.verb(0, "pause");
    EXPECT_EQ(count(a, ActKind::WriteRa, "GET_STATUS"), 1);
    EXPECT_EQ(count(a, ActKind::CgroupFreeze), 0);   // never the freezer for the menu
    a = r.core.raStatus(30, RaStatus::kPlaying);
    EXPECT_EQ(count(a, ActKind::WriteRa, "PAUSE_TOGGLE"), 1);
    a = r.verb(5000, "resume");
    EXPECT_EQ(count(a, ActKind::WriteRa, "GET_STATUS"), 1);
    a = r.core.raStatus(5030, RaStatus::kPaused);
    EXPECT_EQ(count(a, ActKind::WriteRa, "PAUSE_TOGGLE"), 1);
}

TEST(StageCore, CloseNowGoesStraightToTheKillWithNoQuitKeyOrSigterm) {
    Running r(true);
    r.verb(0, "pause");
    r.core.raStatus(30, RaStatus::kPlaying);
    Acts a = r.verb(1000, "close now");
    EXPECT_EQ(count(a, ActKind::CgroupKill), 1);
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);        // no QUIT, no PAUSE_TOGGLE back
    EXPECT_EQ(count(a, ActKind::SignalGame), 0);     // no SIGTERM
    EXPECT_FALSE(r.core.runState().held());
    // Nothing else is sent to the game while the cgroup empties.
    for (Ms t = 1000; t < 10000; t += 500) {
        Acts more = r.core.onTick(t);
        EXPECT_EQ(count(more, ActKind::WriteRa), 0);
        EXPECT_EQ(count(more, ActKind::SignalGame), 0);
    }
}

TEST(StageCore, CloseRunsTheLadderAndThawsASleepingGameFirst) {
    Running r(false);
    r.channel(0, "freeze sleep");
    Acts a = r.verb(100, "close");
    const int thaw = indexOf(a, ActKind::CgroupFreeze);
    const int term = indexOf(a, ActKind::SignalGame);
    ASSERT_GE(thaw, 0);
    ASSERT_GE(term, 0);
    EXPECT_EQ(a[thaw].num, 0);
    EXPECT_LT(thaw, term);
    EXPECT_EQ(a[term].num, SIGTERM);
    a = r.core.onTick(3100);
    EXPECT_EQ(count(a, ActKind::SignalGame, SIGTERM), 1);
    a = r.core.onTick(6100);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 1);
}

// parity-07: a `close` from the session reports how it ended, before the stage exits.
TEST(StageCore, SessionCloseReportsClosedGracefulTermKilled) {
    {   // ended in the Graceful step
        Running r(true);
        r.channel(0, "close");
        Acts a = r.core.cgroupEmptied(100);
        EXPECT_EQ(count(a, ActKind::ChannelSend, "closed graceful"), 1);
    }
    {   // ended after SIGTERM
        Running r(true);
        r.channel(0, "close");
        r.core.onTick(3100);
        Acts a = r.core.cgroupEmptied(3200);
        EXPECT_EQ(count(a, ActKind::ChannelSend, "closed term"), 1);
    }
    {   // ended after the kill
        Running r(true);
        r.channel(0, "close");
        r.core.onTick(3100);
        r.core.onTick(6200);
        Acts a = r.core.cgroupEmptied(6300);
        EXPECT_EQ(count(a, ActKind::ChannelSend, "closed killed"), 1);
    }
    {   // close now sends none, from the session or not
        Running r(true);
        r.channel(0, "close now");
        Acts a = r.core.cgroupEmptied(100);
        EXPECT_EQ(count(a, ActKind::ChannelSend), 0);
    }
    {   // a close not from the session sends none
        Running r(true);
        r.verb(0, "close");
        Acts a = r.core.cgroupEmptied(100);
        EXPECT_EQ(count(a, ActKind::ChannelSend), 0);
    }
}

// parity-07: RetroArch quits on QUIT. Its main process's exit (the pidfd) comes before the cgroup
// empties, and the ladder then kills what is left of the cgroup: the report is still the step the
// game ended in, not that sweep-up kill.
// The launch's own close_grace_ms (launch.json): a game that needs 12 s to save ends in the graceful step,
// and the status line gives the ladder's length to the overlay's switch.
TEST(StageCore, TheLaunchsGraceIsTheLadders) {
    StageSetup setup = setupFor(false);
    setup.launch.closeGraceMs = 15000;
    Running r(false, setup, true);
    EXPECT_NE(r.reply(0, "status").find(" close_ms=18000 "), std::string::npos);
    Acts a = r.channel(0, "close");
    EXPECT_EQ(count(a, ActKind::SignalGame, SIGTERM), 1);
    a = r.core.onTick(12000);
    EXPECT_EQ(count(a, ActKind::SignalGame), 0);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 0);
    r.core.gameExited(12100);
    a = r.core.cgroupEmptied(12150);
    EXPECT_EQ(count(a, ActKind::ChannelSend, "closed graceful"), 1);
    Running plain(false);
    EXPECT_NE(plain.reply(0, "status").find(" close_ms=6000 "), std::string::npos);
}

TEST(StageCore, SessionCloseReportsTheStepTheMainProcessEndedIn) {
    {   // ended on QUIT
        Running r(true);
        r.channel(0, "close");
        Acts k = r.core.gameExited(100);
        EXPECT_EQ(count(k, ActKind::CgroupKill), 1);   // the sweep-up
        EXPECT_EQ(count(k, ActKind::ChannelSend), 0);   // nothing until the cgroup is empty
        Acts a = r.core.cgroupEmptied(150);
        EXPECT_EQ(count(a, ActKind::ChannelSend, "closed graceful"), 1);
        EXPECT_EQ(count(a, ActKind::ChannelSend, "closed killed"), 0);
    }
    {   // ended on the SIGTERM
        Running r(true);
        r.channel(0, "close");
        r.core.onTick(3100);
        r.core.gameExited(3200);
        Acts a = r.core.cgroupEmptied(3250);
        EXPECT_EQ(count(a, ActKind::ChannelSend, "closed term"), 1);
    }
    {   // no cgroup: the main process's exit ends the launch at once
        StageSetup setup = setupFor(true);
        setup.haveCgroup = false;
        Running r(true, setup, true);
        r.channel(0, "close");
        Acts a = r.core.gameExited(100);
        EXPECT_EQ(count(a, ActKind::ChannelSend, "closed graceful"), 1);
    }
    {   // the game had ended before the session's close: nothing to report
        Running r(true);
        r.core.gameExited(50);
        r.channel(60, "close");
        Acts a = r.core.cgroupEmptied(100);
        EXPECT_EQ(count(a, ActKind::ChannelSend), 0);
    }
}

// ---- Quick Resume with Auto Save State off (CU-AUTOSAVE-OFF-2) ----

namespace {
constexpr const char* kSaveOnQuit = "THIMSY_SAVE_ON_QUIT";
}

TEST(StageCore, CloseSaveReportsSavedOnlyWhenRetroArchSaidSo) {
    for (const bool saved : {true, false}) {
        SCOPED_TRACE(saved);
        Running r(true);
        Acts a = r.channel(0, "close save");
        ASSERT_EQ(count(a, ActKind::WriteRa, kSaveOnQuit), 1);
        EXPECT_LT(indexOf(a, ActKind::WriteRa, kSaveOnQuit), indexOf(a, ActKind::WriteRa, "QUIT"));
        r.core.raState(saved);
        r.core.gameExited(400);
        a = r.core.cgroupEmptied(450);
        EXPECT_EQ(count(a, ActKind::ChannelSend, saved ? "closed graceful saved" : "closed graceful"), 1);
    }
    {   // an older RetroArch, or one that crashed at its quit: it says nothing
        Running r(true);
        r.channel(0, "close save");
        r.core.gameExited(400);
        EXPECT_EQ(count(r.core.cgroupEmptied(450), ActKind::ChannelSend, "closed graceful"), 1);
    }
    {   // the state was written, and RetroArch then hung as it ended
        Running r(true);
        r.channel(0, "close save");
        r.core.raState(true);
        r.core.onTick(3000);
        r.core.onTick(6000);
        r.core.gameExited(6050);
        EXPECT_EQ(count(r.core.cgroupEmptied(6100), ActKind::ChannelSend, "closed killed saved"), 1);
    }
}

// Quick Menu, CPU Quick Menu, sleep: RetroArch is held, and the request still goes out, with no toggle back.
TEST(StageCore, CloseSaveReachesAHeldGame) {
    for (const char* hold : {"pause", "pause clock", "pause rescue"}) {
        SCOPED_TRACE(hold);
        Running r(true);
        r.verb(0, hold);
        r.core.raStatus(30, RaStatus::kPlaying);
        Acts a = r.channel(1000, "close save");
        EXPECT_EQ(count(a, ActKind::WriteRa, kSaveOnQuit), 1);
        EXPECT_EQ(count(a, ActKind::WriteRa, "PAUSE_TOGGLE"), 0);
    }
    Running r(true);
    r.channel(0, "freeze sleep");
    Acts a = r.channel(1000, "close save");
    EXPECT_LT(indexOf(a, ActKind::CgroupFreeze), indexOf(a, ActKind::WriteRa, kSaveOnQuit));
}

TEST(StageCore, NoOtherCloseAsksForAState) {
    for (const char* verb : {"close", "close now", "close keep"}) {
        SCOPED_TRACE(verb);
        Running r(true);
        EXPECT_EQ(count(r.verb(0, verb), ActKind::WriteRa, kSaveOnQuit), 0);
    }
    Running session(true);
    EXPECT_EQ(count(session.channel(0, "close"), ActKind::WriteRa, kSaveOnQuit), 0);
    Running term(true);
    EXPECT_EQ(count(term.core.terminate(0), ActKind::WriteRa, kSaveOnQuit), 0);
    StageSetup s = setupFor(true);
    s.watchOutput = true;
    Running unplugged(true, s, true);
    unplugged.core.outputChanged(0, true);
    unplugged.core.outputChanged(1000, false);
    Acts a = unplugged.core.onTick(3000);
    ASSERT_EQ(count(a, ActKind::WriteRa, "QUIT"), 1);
    EXPECT_EQ(count(a, ActKind::WriteRa, kSaveOnQuit), 0);
}

// Power held while the game closes already: a switch, an unplugged screen, the session's own close.
TEST(StageCore, CloseSaveDuringAnotherCloseStillGetsTheState) {
    for (const char* first : {"close", "close keep"}) {
        SCOPED_TRACE(first);
        Running r(true);
        r.verb(0, first);
        Acts a = r.channel(100, "close save");
        EXPECT_EQ(count(a, ActKind::WriteRa, kSaveOnQuit), 1);
        r.core.raState(true);
        r.core.gameExited(1200);
        a = r.core.cgroupEmptied(1250);
        EXPECT_EQ(count(a, ActKind::ChannelSend, "closed graceful saved"), 1);
        EXPECT_EQ(r.core.state(), StageCore::GameState::Gone);
    }
}

TEST(StageCore, CloseSaveBeforeTheSpawnWaitsForIt) {
    for (const bool closeFirst : {false, true}) {
        SCOPED_TRACE(closeFirst);
        StageCore c(StageConfig(), setupFor(true));
        c.start(0);
        if (closeFirst) c.verb(5, parseVerb("close"), false);
        EXPECT_EQ(count(c.verb(10, parseChannel("close save").verb, true).acts, ActKind::WriteRa), 0);
        Acts a = c.gameSpawned(20, 100);
        EXPECT_EQ(count(a, ActKind::WriteRa, kSaveOnQuit), 1);
        EXPECT_EQ(count(a, ActKind::WriteRa, "QUIT"), 1);
    }
}

// The user's own Auto Save State writes one at the switch: the next game must not count it as its own.
TEST(StageCore, ASavedLineIsTheOldGamesAlone) {
    Running r(true);
    r.verb(0, "close keep");
    r.core.raState(true);
    r.core.gameExited(200);
    r.core.cgroupEmptied(300);
    ASSERT_EQ(r.core.state(), StageCore::GameState::Between);
    LaunchInfo next;
    next.definition = "retroarch";
    next.kind = "retroarch";
    r.core.nextGame(1000, next, 0);
    r.core.gameSpawned(1100, 200);
    r.channel(2000, "close save");
    r.core.gameExited(2500);
    EXPECT_EQ(count(r.core.cgroupEmptied(2600), ActKind::ChannelSend, "closed graceful"), 1);
}

TEST(StageCore, CloseSaveOfAnotherProgramIsAPlainClose) {
    Running r(false);
    Acts a = r.channel(0, "close save");
    EXPECT_EQ(count(a, ActKind::SignalGame, SIGTERM), 1);
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);
}

TEST(StageCore, ACloseBeforeTheSpawnWaitsForIt) {
    StageCore c(StageConfig(), setupFor(false));
    c.start(0);
    Acts a = c.verb(10, parseVerb("close now"), false).acts;
    EXPECT_EQ(count(a, ActKind::CgroupKill), 0);
    a = c.gameSpawned(20, 100);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 1);
}

TEST(StageCore, TheGameEndingEndsTheLaunch) {
    Running r(false);
    r.verb(100, "path a");
    Acts a = r.core.gameExited(1000);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 1);   // its helpers go with it
    EXPECT_EQ(r.core.state(), StageCore::GameState::Ending);
    EXPECT_TRUE(r.core.gameExited(1001).empty());   // the session's `exited` after the pidfd
    a = r.core.cgroupEmptied(1100);
    EXPECT_EQ(count(a, ActKind::SignalOverlay, SIGTERM), 1);
    EXPECT_EQ(count(a, ActKind::Exit), 0);
    a = r.core.overlayExited(1200);
    EXPECT_EQ(count(a, ActKind::Exit, kExitDone), 1);
    EXPECT_EQ(count(a, ActKind::SetKey, kKeyStageDisplay), 1);
    EXPECT_TRUE(r.core.done());
}

// The session moves the game into its cgroup before it tells the stage the pid; where that write failed, the
// child joins only once its jail is set up. The empty cgroup read in between is not the game's end.
TEST(StageCore, AGameThatHasNotJoinedItsCgroupYetHasNotEnded) {
    StageCore c(StageConfig(), setupFor(false, false));
    c.start(0);
    c.gameSpawned(10, 100);
    EXPECT_TRUE(c.cgroupEmptied(10).empty());
    EXPECT_EQ(c.state(), StageCore::GameState::Running);
    c.cgroupPopulated(40);
    EXPECT_EQ(count(c.cgroupEmptied(5000), ActKind::Exit, kExitDone), 1);

    // One that joined before `spawned` was read, and one that ended without ever joining.
    StageCore early(StageConfig(), setupFor(false, false));
    early.start(0);
    early.cgroupPopulated(5);
    early.gameSpawned(10, 100);
    EXPECT_EQ(count(early.cgroupEmptied(20), ActKind::Exit, kExitDone), 1);
    StageCore never(StageConfig(), setupFor(false, false));
    never.start(0);
    never.gameSpawned(10, 100);
    never.gameExited(20);
    EXPECT_EQ(count(never.cgroupEmptied(20), ActKind::Exit, kExitDone), 1);
}

TEST(StageCore, ASwitchsNextGameMayJoinLateToo) {
    Running r(false);
    r.verb(0, "close keep");
    r.core.gameExited(100);
    r.core.cgroupEmptied(100);
    LaunchInfo info;
    info.definition = "ppsspp";
    info.kind = "standalone";
    r.core.nextGame(200, info, 0);
    r.core.gameSpawned(210, 200);
    EXPECT_TRUE(r.core.cgroupEmptied(210).empty());
    EXPECT_EQ(r.core.state(), StageCore::GameState::Running);
}

// Close Game before the game is in its cgroup: that cgroup.kill met nobody, so it is written again.
TEST(StageCore, AGameThatJoinsAfterTheKillIsKilledToo) {
    StageCore c(StageConfig(), setupFor(false));
    c.start(0);
    c.overlayStarted(0, 50);
    c.gameSpawned(10, 100);
    EXPECT_EQ(count(c.verb(20, parseVerb("close now"), false).acts, ActKind::CgroupKill), 1);
    EXPECT_EQ(count(c.cgroupPopulated(40), ActKind::CgroupKill), 1);
    EXPECT_TRUE(c.cgroupPopulated(41).empty());
}

TEST(StageCore, AnOverlayThatIgnoresSigtermIsKilledAndTheStageStillExits) {
    Running r(false);
    r.core.cgroupEmptied(0);
    Acts a = r.core.onTick(1000);
    EXPECT_EQ(count(a, ActKind::SignalOverlay, SIGKILL), 1);
    a = r.core.onTick(2000);
    EXPECT_EQ(count(a, ActKind::Exit), 1);
}

TEST(StageCore, AnUnkillableGameIsGivenUpWithStatus3) {
    Running r(false);
    r.verb(0, "close now");
    Acts a = r.core.onTick(10000);
    EXPECT_EQ(count(a, ActKind::SignalOverlay, SIGTERM), 1);
    a = r.core.overlayExited(10100);
    EXPECT_EQ(count(a, ActKind::Exit, kExitUnkillable), 1);
}

TEST(StageCore, ASpawnThatFailsEndsTheStage) {
    StageCore c(StageConfig(), setupFor(false, false));
    c.start(0);
    Acts a = c.spawnFailed(10, "no such definition");
    EXPECT_EQ(count(a, ActKind::Exit, kExitSpawnFailed), 1);
}

TEST(StageCore, TheWatchdogFiresAfterTwoSecondsWithoutAHeartbeat) {
    Running r(true);
    r.verb(0, "pause");
    r.core.raStatus(30, RaStatus::kPlaying);
    r.verb(100, "heartbeat");
    r.verb(600, "heartbeat");
    EXPECT_TRUE(stagetest::effects(r.core.onTick(2599)).empty());
    Acts a = r.core.onTick(2600);
    EXPECT_EQ(count(a, ActKind::SignalOverlay, SIGKILL), 1);
    EXPECT_FALSE(r.core.runState().held());
    EXPECT_EQ(count(a, ActKind::WriteRa, "GET_STATUS"), 1);   // RetroArch gets its PAUSE_TOGGLE back
    EXPECT_FALSE(r.core.watchdog().armed());
    // The overlay's death was asked for: started again at once.
    a = r.core.overlayExited(2650);
    a = r.core.onTick(2650);
    EXPECT_EQ(count(a, ActKind::StartOverlay), 1);
    EXPECT_EQ(r.core.state(), StageCore::GameState::Running);   // the game keeps running
}

TEST(StageCore, HeartbeatOffStopsTheWatch) {
    Running r(false);
    r.verb(0, "heartbeat");
    r.verb(400, "heartbeat off");
    EXPECT_EQ(count(r.core.onTick(10000), ActKind::SignalOverlay), 0);
}

TEST(StageCore, TheWatchdogDoesNotFireAcrossASleepAndTheWakeKeepsTheMenu) {
    Running r(true);
    r.verb(0, "pause");
    r.core.raStatus(30, RaStatus::kPlaying);
    r.verb(500, "heartbeat");
    Acts a = r.channel(1000, "freeze sleep");
    EXPECT_EQ(count(a, ActKind::CgroupFreeze, 1), 1);
    EXPECT_EQ(count(a, ActKind::ChannelSend, "frozen sleep"), 1);
    // Long after the 2 s, still asleep: nothing fires.
    EXPECT_EQ(count(r.core.onTick(500000), ActKind::SignalOverlay), 0);
    a = r.channel(500000, "thaw sleep");
    EXPECT_EQ(count(a, ActKind::CgroupFreeze, 0), 1);
    EXPECT_EQ(count(a, ActKind::ChannelSend, "thawed sleep"), 1);
    EXPECT_TRUE(r.core.runState().has(kReasonMenu));     // the gate stays until the menu closes
    EXPECT_EQ(count(a, ActKind::WriteRa), 0);           // no PAUSE_TOGGLE at the wake
    EXPECT_EQ(count(r.core.onTick(501999), ActKind::SignalOverlay), 0);   // restarted from zero
    r.verb(501500, "heartbeat");
    EXPECT_EQ(count(r.core.onTick(503000), ActKind::SignalOverlay), 0);
}

TEST(StageCore, FreezeAndThawFromStageSockAreRefused) {
    Running r(false);
    // parseVerb refuses them already; a forged Verb is refused by the core too.
    Verb v;
    v.kind = VerbKind::FreezeSleep;
    StageCore::Answer a = r.core.verb(0, v, false);
    EXPECT_EQ(a.reply.compare(0, 5, "error"), 0);
    EXPECT_EQ(count(a.acts, ActKind::CgroupFreeze), 0);
}

TEST(StageCore, OverlayResetIsTheWatchdogsActionAndKeepsTheGame) {
    Running r(false);
    r.verb(0, "pause");
    Acts a = r.verb(100, "overlay-reset");
    EXPECT_EQ(count(a, ActKind::SignalOverlay, SIGKILL), 1);
    EXPECT_FALSE(r.core.runState().held());
    EXPECT_EQ(count(a, ActKind::SignalGame), 0);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 0);
}

TEST(StageCore, ACrashedOverlayDropsItsReasonsAndIsRestartedAfterASecond) {
    Running r(true);
    r.verb(0, "pause");
    r.core.raStatus(30, RaStatus::kPlaying);
    Acts a = r.core.overlayExited(1000);
    EXPECT_FALSE(r.core.runState().held());
    EXPECT_EQ(count(a, ActKind::WriteRa, "GET_STATUS"), 1);
    EXPECT_EQ(count(r.core.onTick(1999), ActKind::StartOverlay), 0);
    EXPECT_EQ(count(r.core.onTick(2000), ActKind::StartOverlay), 1);
}

TEST(StageCore, AnOverlayThatKeepsCrashingIsGivenUpAndThePathIsNone) {
    Running r(false);
    Ms t = 1000;
    Acts a;
    for (int i = 0; i < 5; ++i) {
        a = r.core.overlayExited(t);
        if (i < 4) {
            t = r.core.overlay().restartAt();
            ASSERT_EQ(count(r.core.onTick(t), ActKind::StartOverlay), 1) << i;
            r.core.overlayStarted(t, 60 + i);
            t += 100;
        }
    }
    EXPECT_TRUE(r.core.overlay().gaveUp());
    ASSERT_EQ(count(a, ActKind::SetKey, kKeyOverlayPath), 1);
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey, kKeyOverlayPath)].value, "none");
    EXPECT_EQ(count(r.core.onTick(t + 100000), ActKind::StartOverlay), 0);
    EXPECT_EQ(r.core.state(), StageCore::GameState::Running);
}

TEST(StageCore, PathNoneEmitsTheMissRecordOnce) {
    Running r(false);
    Acts a = r.verb(0, "path none static binary");
    ASSERT_EQ(count(a, ActKind::Miss), 1);
    const Act& m = a[indexOf(a, ActKind::Miss)];
    EXPECT_EQ(m.text.compare(0, 35, "persist.thimsy.overlay.miss.ppsspp."), 0) << m.text;
    EXPECT_EQ(m.value, "static binary");
    EXPECT_EQ(count(r.verb(10, "path none static binary"), ActKind::Miss), 0);
    EXPECT_EQ(r.core.path(), "none");
    EXPECT_EQ(count(r.verb(20, "path a"), ActKind::Miss), 0);
}

TEST(StageCore, RaCommandsOnlyForRetroArch) {
    Running ra(true);
    Acts a = ra.verb(0, "ra SAVE_STATE");
    EXPECT_EQ(count(a, ActKind::WriteRa, "SAVE_STATE"), 1);
    Running other(false);
    EXPECT_EQ(other.reply(0, "ra SAVE_STATE").compare(0, 5, "error"), 0);
}

TEST(StageCore, AnUnpluggedExternalOutputClosesTheGameAfterTwoSeconds) {
    StageSetup s = setupFor(false);
    s.watchOutput = true;
    Running r(false, s, true);
    r.core.outputChanged(0, true);
    r.core.outputChanged(1000, false);
    EXPECT_EQ(count(r.core.onTick(2999), ActKind::SignalGame), 0);
    Acts a = r.core.onTick(3000);
    EXPECT_EQ(count(a, ActKind::SignalGame, SIGTERM), 1);
}

TEST(StageCore, SigtermClosesThenASecondClosesNow) {
    Running r(true);
    Acts a = r.core.terminate(0);
    EXPECT_EQ(count(a, ActKind::WriteRa, "QUIT"), 1);
    a = r.core.terminate(100);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 1);
}

TEST(StageCore, StatusLine) {
    Running r(true);
    r.verb(0, "pause");
    const std::string s = r.reply(10, "status");
    EXPECT_EQ(s.compare(0, 7, "status "), 0);
    EXPECT_NE(s.find("state=running"), std::string::npos) << s;
    EXPECT_NE(s.find("game=100"), std::string::npos) << s;
    EXPECT_NE(s.find("reasons=menu"), std::string::npos) << s;
    EXPECT_NE(s.find("ra=1"), std::string::npos) << s;
    EXPECT_NE(s.find("overlay=50"), std::string::npos) << s;
}

TEST(StageCore, NoTimerWhileNothingIsPending) {
    Running r(false);
    EXPECT_EQ(r.core.nextDeadline(), kNever);   // no per-frame or idle wake-ups
}

// The shell sleeps until nextDeadline(): a timer missing there never fires, and one that stays due after its
// tick keeps the stage spinning. Each timer the core has, alone: reported for its moment, nothing done a
// millisecond earlier, done then, and no longer due.
TEST(StageCore, EveryTimerWakesTheStageOnceAtItsMoment) {
    struct Timer {
        const char* name;
        bool retroarch;
        std::function<void(StageCore&)> setUp;
        Ms at;
        ActKind does;
        int num;   // the signal, 0 for the rest
    };
    const auto verb = [](StageCore& c, Ms now, const char* packet) { c.verb(now, parseVerb(packet), false); };
    const auto parked = [&verb](StageCore& c) {
        verb(c, 100, "park");
        c.cgroupFrozen(100, true);
    };
    const std::vector<Timer> timers = {
        {"the ladder's grace", false, [&](StageCore& c) { verb(c, 100, "close"); }, 3100, ActKind::SignalGame, SIGTERM},
        {"the ladder's SIGTERM", false,
         [&](StageCore& c) {
             verb(c, 100, "close");
             c.onTick(3100);
         },
         6100, ActKind::CgroupKill, 0},
        {"an unkillable game", false, [&](StageCore& c) { verb(c, 100, "close now"); }, 10100, ActKind::SignalOverlay,
         SIGTERM},
        {"a switch that never comes", false,
         [&](StageCore& c) {
             verb(c, 0, "close keep");
             c.gameExited(100);
             c.cgroupEmptied(100);
         },
         20100, ActKind::SignalOverlay, SIGTERM},
        {"a hung menu", false, [&](StageCore& c) { verb(c, 100, "heartbeat"); }, 2100, ActKind::SignalOverlay, SIGKILL},
        {"the overlay's restart", false, [](StageCore& c) { c.overlayExited(100); }, 1100, ActKind::StartOverlay, 0},
        {"the rescue's restart", false, [](StageCore& c) { c.rescueExited(100); }, 1100, ActKind::StartRescue, 0},
        {"an unplugged screen", false, [](StageCore& c) { c.outputChanged(100, false); }, 2100, ActKind::SignalGame,
         SIGTERM},
        {"RetroArch's answer at the resume", true,
         [&](StageCore& c) {
             verb(c, 100, "pause");
             c.raStatus(130, RaStatus::kPlaying);
             verb(c, 5000, "resume");
         },
         5500, ActKind::WriteRa, 0},
        {"the next look at a park's freeze", false, [&](StageCore& c) { verb(c, 100, "park"); }, 150,
         ActKind::CheckCgroup, 0},
        {"a park that does not freeze", false,
         [&](StageCore& c) {
             verb(c, 100, "park");
             c.onTick(590);
         },
         600, ActKind::Reply, 0},
        {"a child that outlives the park", false, parked, 1100, ActKind::SignalOverlay, SIGKILL},
        {"a child that outlives the launch", false, [](StageCore& c) { c.cgroupEmptied(100); }, 1100,
         ActKind::SignalOverlay, SIGKILL},
        {"a child that never goes", false,
         [&](StageCore& c) {
             verb(c, 50, "path a");   // it drew, or its end would be a start that failed
             c.cgroupEmptied(100);
             c.onTick(1100);
         },
         2100, ActKind::Exit, 0},
    };
    for (const Timer& t : timers) {
        SCOPED_TRACE(t.name);
        StageSetup s = setupFor(t.retroarch);
        s.rescue = true;
        s.watchOutput = true;
        Running r(t.retroarch, s, true);
        r.core.rescueStarted(0, 70);
        ASSERT_EQ(r.core.nextDeadline(), kNever);
        t.setUp(r.core);
        EXPECT_EQ(r.core.nextDeadline(), t.at);
        EXPECT_TRUE(stagetest::effects(r.core.onTick(t.at - 1)).empty());
        EXPECT_EQ(count(r.core.onTick(t.at), t.does, t.num), 1);
        EXPECT_GT(r.core.nextDeadline(), t.at);
    }
}

// The screen comes back or goes for good with the next game (nextGame reads it again): between games the
// unplug closes nothing, and the time it was due must not keep the stage awake until the switch.
TEST(StageCore, AnUnplugBetweenGamesNeitherClosesNorSpins) {
    StageSetup s = setupFor(false);
    s.watchOutput = true;
    Running r(false, s, true);
    r.verb(0, "close keep");
    r.core.gameExited(100);
    r.core.cgroupEmptied(100);
    r.core.outputChanged(1000, false);
    EXPECT_TRUE(stagetest::effects(r.core.onTick(3000)).empty());
    EXPECT_EQ(r.core.nextDeadline(), 20100);
}

TEST(StageCore, ARefusedVerbIsAnswered) {
    Running r(false);
    EXPECT_EQ(r.reply(0, "dance").compare(0, 6, "error "), 0);
}

// RESCUE (overlay.md 8.1, D13c): thimsy-rescue beside the overlay.
namespace {

StageSetup withRescue(bool overlay = true) {
    StageSetup s = setupFor(false, overlay);
    s.rescue = true;
    return s;
}

// A stage at t=0 with the overlay as pid 50, thimsy-rescue as pid 70 and the game as pid 100.
struct Rescued {
    Rescued() : r(false, withRescue(), true) { r.core.rescueStarted(0, 70); }
    Running r;
};

}  // namespace

TEST(StageCore, TheRescueStartsBesideTheOverlayAndClearsAStaleKey) {
    StageCore c(StageConfig(), withRescue());
    Acts a = c.start(0);
    const int overlay = indexOf(a, ActKind::StartOverlay);
    const int rescue = indexOf(a, ActKind::StartRescue);
    const int spawn = indexOf(a, ActKind::SpawnGame);
    ASSERT_GE(rescue, 0);
    EXPECT_LT(overlay, rescue);
    EXPECT_LT(rescue, spawn);
    ASSERT_EQ(count(a, ActKind::SetKey, kKeyRescueActive), 1);
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey, kKeyRescueActive)].value, "0");
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey)].text, kKeyStageDisplay);   // still the first key
}

// The last game's overlay left its heartbeat: thimsy-rescue would call the new one, still starting, dead.
TEST(StageCore, ALaunchStartsWithoutTheLastOverlaysHeartbeat) {
    StageCore c(StageConfig(), withRescue());
    Acts a = c.start(0);
    ASSERT_EQ(count(a, ActKind::DropHeartbeat), 1);
    EXPECT_LT(indexOf(a, ActKind::DropHeartbeat), indexOf(a, ActKind::StartOverlay));
    EXPECT_LT(indexOf(a, ActKind::DropHeartbeat), indexOf(a, ActKind::StartRescue));
}

// One of the two started again: a crashed overlay still reads as dead, and a new rescue finds the heartbeat
// of the overlay that runs.
TEST(StageCore, AChildStartedAgainLeavesTheHeartbeat) {
    Rescued x;
    Running& r = x.r;
    Acts all = r.core.overlayExited(1000);
    Acts tick = r.core.onTick(2000);
    ASSERT_EQ(count(tick, ActKind::StartOverlay), 1);
    append(&all, tick);
    append(&all, r.core.overlayStarted(2000, 51));
    append(&all, r.verb(3000, "overlay-reset"));
    append(&all, r.core.overlayExited(3010));
    tick = r.core.onTick(3010);
    ASSERT_EQ(count(tick, ActKind::StartOverlay), 1);
    append(&all, tick);
    append(&all, r.core.overlayStarted(3010, 52));
    append(&all, r.core.rescueExited(4000));
    tick = r.core.onTick(5000);
    ASSERT_EQ(count(tick, ActKind::StartRescue), 1);
    append(&all, tick);
    EXPECT_EQ(count(all, ActKind::DropHeartbeat), 0);
}

TEST(StageCore, NoRescueWithoutTheOverlayOrWhenTheLaunchHasNone) {
    StageCore none(StageConfig(), setupFor(false));
    EXPECT_EQ(count(none.start(0), ActKind::StartRescue), 0);
    StageCore noOverlay(StageConfig(), withRescue(false));
    Acts a = noOverlay.start(0);
    EXPECT_EQ(count(a, ActKind::StartRescue), 0);
    EXPECT_EQ(count(a, ActKind::SetKey, kKeyRescueActive), 0);
}

TEST(StageCore, TheOverlaysRestartWaitsWhileTheCpuMenuIsUp) {
    Rescued x;
    Running& r = x.r;
    EXPECT_EQ(r.reply(0, "rescue-active 1"), "ok");
    EXPECT_TRUE(r.core.rescueActive());
    r.core.overlayExited(100);                         // a crash: due at 1100, held
    EXPECT_EQ(count(r.core.onTick(1100), ActKind::StartOverlay), 0);
    EXPECT_EQ(count(r.core.onTick(60000), ActKind::StartOverlay), 0);
    EXPECT_EQ(r.core.nextDeadline(), kNever);          // no timer while it waits
    r.verb(60500, "rescue-active 0");
    EXPECT_FALSE(r.core.rescueActive());
    EXPECT_EQ(count(r.core.onTick(60500), ActKind::StartOverlay), 1);
}

TEST(StageCore, AKillTheRescueAskedForAlsoWaitsForItsMenuToClose) {
    Rescued x;
    Running& r = x.r;
    r.verb(0, "rescue-active 1");
    Acts a = r.verb(10, "overlay-reset");                // Actions::restartOverlay
    EXPECT_EQ(count(a, ActKind::SignalOverlay, SIGKILL), 1);
    r.core.overlayExited(20);
    EXPECT_EQ(count(r.core.onTick(20), ActKind::StartOverlay), 0);
    r.verb(5000, "rescue-active 0");
    EXPECT_EQ(count(r.core.onTick(5000), ActKind::StartOverlay), 1);
}

TEST(StageCore, ARescueThatDiesWithItsMenuUpClearsTheKeyAndTheHold) {
    Rescued x;
    Running& r = x.r;
    r.verb(0, "rescue-active 1");
    r.core.overlayExited(10);                           // held
    Acts a = r.core.rescueExited(500);
    ASSERT_EQ(count(a, ActKind::SetKey, kKeyRescueActive), 1);
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey, kKeyRescueActive)].value, "0");
    EXPECT_FALSE(r.core.rescueActive());
    a = r.core.onTick(1010);
    EXPECT_EQ(count(a, ActKind::StartOverlay), 1);      // the overlay's restart goes on
    EXPECT_EQ(count(a, ActKind::StartRescue), 0);       // the rescue's comes 1 s after its exit
    EXPECT_EQ(count(r.core.onTick(1500), ActKind::StartRescue), 1);
}

// The rescue writes rescue_active=1 before it tells the stage. One that dies in between leaves the key at 1,
// and with it the overlay would leave every raise to a menu that is not there.
TEST(StageCore, ARescueThatDiesBeforeItSaidItsMenuIsUpLeavesNoKeyEither) {
    Rescued x;
    Acts a = x.r.core.rescueExited(500);
    ASSERT_EQ(count(a, ActKind::SetKey, kKeyRescueActive), 1);
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey, kKeyRescueActive)].value, "0");
    EXPECT_EQ(count(x.r.core.onTick(1500), ActKind::StartRescue), 1);
}

// With no rescue to say 0 again, a 1 would keep the overlay from ever starting again.
TEST(StageCore, NoRescueNoHoldOnTheOverlaysRestart) {
    Rescued x;
    Running& r = x.r;
    r.core.rescueExited(100);
    EXPECT_EQ(r.reply(110, "rescue-active 1"), "error no rescue");
    r.core.overlayExited(200);
    EXPECT_EQ(count(r.core.onTick(1200), ActKind::StartOverlay), 1);
}

// The stage is thimsy-rescue's init: it keeps the service state the overlay reads before it leaves
// a raise to the CPU Quick Menu (init.svc.nano-rescue, Android init's key).
TEST(StageCore, TheRescuesServiceStateFollowsItsProcess) {
    StageCore c(StageConfig(), withRescue());
    Acts a = c.start(0);
    ASSERT_EQ(count(a, ActKind::SetKey, kKeyRescueSvc), 1);      // a stale "running" is cleared
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey, kKeyRescueSvc)].value, "stopped");
    EXPECT_LT(indexOf(a, ActKind::SetKey, kKeyRescueSvc), indexOf(a, ActKind::StartOverlay));
    c.overlayStarted(0, 50);
    a = c.rescueStarted(5, 70);
    ASSERT_EQ(count(a, ActKind::SetKey, kKeyRescueSvc), 1);
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey, kKeyRescueSvc)].value, "running");
    c.gameSpawned(10, 100);
    a = c.rescueExited(500);
    ASSERT_EQ(count(a, ActKind::SetKey, kKeyRescueSvc), 1);
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey, kKeyRescueSvc)].value, "stopped");
    a = c.onTick(1500);                                          // the restart
    EXPECT_EQ(count(a, ActKind::SetKey, kKeyRescueSvc), 0);      // not running until it is forked
    a = c.rescueStarted(1510, 71);
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey, kKeyRescueSvc)].value, "running");
}

TEST(StageCore, ARescueThatCouldNotStartIsNotCalledRunning) {
    StageCore c(StageConfig(), withRescue());
    c.start(0);
    c.overlayStarted(0, 50);
    EXPECT_EQ(count(c.rescueStarted(5, -1), ActKind::SetKey, kKeyRescueSvc), 0);
}

TEST(StageCore, TheServiceStateIsStoppedWithoutARescueAndUnwrittenWithoutAnOverlay) {
    StageCore none(StageConfig(), setupFor(false));              // the overlay, no rescue
    Acts a = none.start(0);
    ASSERT_EQ(count(a, ActKind::SetKey, kKeyRescueSvc), 1);
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey, kKeyRescueSvc)].value, "stopped");
    StageCore noOverlay(StageConfig(), withRescue(false));       // nothing reads it
    EXPECT_EQ(count(noOverlay.start(0), ActKind::SetKey, kKeyRescueSvc), 0);
}

TEST(StageCore, AStageThatStopsWaitingForTheRescueWritesItStopped) {
    Rescued x;
    Running& r = x.r;
    r.verb(0, "close now");
    r.core.gameExited(10);
    r.core.overlayExited(20);
    Acts a;
    for (Ms t = 100; t <= 20000 && !r.core.done(); t += 100) append(&a, r.core.onTick(t));   // the rescue never exits
    ASSERT_TRUE(r.core.done());
    ASSERT_EQ(count(a, ActKind::SetKey, kKeyRescueSvc), 1);
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey, kKeyRescueSvc)].value, "stopped");
}

// The rescue's hold is a reason of its own (`pause rescue`): the overlay's reasons go with the
// overlay, the rescue's with the rescue.
TEST(StageCore, TheOverlaysExitLeavesTheRescuesHold) {
    Rescued x;
    Running& r = x.r;
    r.verb(0, "rescue-active 1");
    EXPECT_EQ(r.reply(0, "pause rescue"), "ok");
    r.verb(0, "pause");                                 // the hung overlay's own menu
    r.core.overlayExited(10);
    EXPECT_FALSE(r.core.runState().has(kReasonMenu));
    EXPECT_TRUE(r.core.runState().has(kReasonRescue));
    EXPECT_TRUE(r.core.runState().held());              // the game stays held under the CPU menu
    EXPECT_EQ(r.reply(600, "resume rescue"), "ok");
    EXPECT_FALSE(r.core.runState().held());
}

TEST(StageCore, AnOverlayResetLeavesTheRescuesHold) {
    Rescued x;
    Running& r = x.r;
    r.verb(0, "rescue-active 1");
    r.verb(0, "pause rescue");
    r.verb(0, "pause clock");
    Acts a = r.verb(10, "overlay-reset");
    EXPECT_EQ(count(a, ActKind::SignalOverlay, SIGKILL), 1);
    EXPECT_FALSE(r.core.runState().has(kReasonClock));
    EXPECT_TRUE(r.core.runState().has(kReasonRescue));
}

TEST(StageCore, TheRescuesResumeLeavesTheOverlaysHold) {
    Rescued x;
    Running& r = x.r;
    r.verb(0, "pause");
    r.verb(0, "pause rescue");
    r.verb(100, "resume rescue");
    EXPECT_TRUE(r.core.runState().has(kReasonMenu));
    r.verb(200, "resume");
    EXPECT_FALSE(r.core.runState().held());
}

TEST(StageCore, ARescueThatDiesHoldingTheGameDropsItsHoldOnly) {
    Rescued x;
    Running& r = x.r;
    r.verb(0, "rescue-active 1");
    r.verb(0, "pause rescue");
    r.verb(0, "pause clock");
    r.core.rescueExited(500);
    EXPECT_FALSE(r.core.runState().has(kReasonRescue));
    EXPECT_TRUE(r.core.runState().has(kReasonClock));   // the overlay's stays
    r.verb(600, "resume clock");
    EXPECT_FALSE(r.core.runState().held());
}

TEST(StageCore, RetroArchGetsItsToggleBackWhenTheRescueDiesHoldingIt) {
    Running r(true, [] {
        StageSetup s = withRescue();
        s.launch.definition = "retroarch";
        s.launch.kind = "retroarch";
        return s;
    }(), true);
    r.core.rescueStarted(0, 70);
    Acts a = r.verb(0, "pause rescue");
    EXPECT_EQ(count(a, ActKind::WriteRa, "GET_STATUS"), 1);
    a = r.core.raStatus(30, RaStatus::kPlaying);
    EXPECT_EQ(count(a, ActKind::WriteRa, "PAUSE_TOGGLE"), 1);
    a = r.core.rescueExited(5000);
    EXPECT_EQ(count(a, ActKind::WriteRa, "GET_STATUS"), 1);
    a = r.core.raStatus(5030, RaStatus::kPaused);
    EXPECT_EQ(count(a, ActKind::WriteRa, "PAUSE_TOGGLE"), 1);
}

TEST(StageCore, ARescueThatKeepsCrashingIsGivenUpAndTheOverlayStays) {
    Rescued x;
    Running& r = x.r;
    Ms t = 1000;
    for (int i = 0; i < 5; ++i) {
        r.core.rescueExited(t);
        if (i < 4) {
            t = r.core.rescue().restartAt();
            ASSERT_EQ(count(r.core.onTick(t), ActKind::StartRescue), 1) << i;
            r.core.rescueStarted(t, 80 + i);
            t += 100;
        }
    }
    EXPECT_TRUE(r.core.rescue().gaveUp());
    EXPECT_EQ(count(r.core.onTick(t + 100000), ActKind::StartRescue), 0);
    EXPECT_EQ(r.core.overlay().pid(), 50);
    EXPECT_EQ(r.core.path(), "unknown");                // the GPU menu's path is untouched
    EXPECT_NE(r.reply(t, "status").find("rescue-gave-up=1"), std::string::npos);
}

TEST(StageCore, TheLaunchsEndStopsBothAndWaitsForBoth) {
    Rescued x;
    Running& r = x.r;
    r.verb(0, "path a");
    Acts a = r.core.cgroupEmptied(0);
    EXPECT_EQ(count(a, ActKind::SignalOverlay, SIGTERM), 1);
    EXPECT_EQ(count(a, ActKind::SignalRescue, SIGTERM), 1);
    EXPECT_EQ(count(r.core.overlayExited(100), ActKind::Exit), 0);
    EXPECT_EQ(count(r.core.onTick(200), ActKind::StartRescue), 0);   // nothing restarts now
    a = r.core.rescueExited(300);
    EXPECT_EQ(count(a, ActKind::Exit, kExitDone), 1);
}

TEST(StageCore, ARescueThatIgnoresSigtermIsKilledAndTheKeyIsClearedAtTheExit) {
    Rescued x;
    Running& r = x.r;
    r.verb(0, "rescue-active 1");
    r.core.cgroupEmptied(0);
    r.core.overlayExited(10);
    Acts a = r.core.onTick(1000);
    EXPECT_EQ(count(a, ActKind::SignalRescue, SIGKILL), 1);
    a = r.core.onTick(2000);                            // its exit never showed
    ASSERT_EQ(count(a, ActKind::Exit), 1);
    EXPECT_EQ(count(a, ActKind::SetKey, kKeyRescueActive), 1);
}

TEST(StageCore, ARescueForkThatEndsAfterTheLaunchIsStopped) {
    StageCore c(StageConfig(), withRescue());
    c.start(0);
    c.overlayStarted(0, 50);
    c.gameSpawned(0, 100);
    c.cgroupPopulated(5);
    Acts a = c.cgroupEmptied(10);                       // the rescue's fork result is still to come
    EXPECT_EQ(count(a, ActKind::SignalRescue), 0);
    EXPECT_EQ(count(a, ActKind::Exit), 0);
    a = c.rescueStarted(20, 70);
    EXPECT_EQ(count(a, ActKind::SignalRescue, SIGTERM), 1);
    c.overlayExited(30);
    EXPECT_EQ(count(c.rescueExited(40), ActKind::Exit), 1);
}

TEST(StageCore, RescueActiveTakesOnlyZeroOrOne) {
    Rescued x;
    Running& r = x.r;
    EXPECT_EQ(r.reply(0, "rescue-active").compare(0, 6, "error "), 0);
    EXPECT_EQ(r.reply(0, "rescue-active 2").compare(0, 6, "error "), 0);
    EXPECT_EQ(r.reply(0, "rescue-active 1"), "ok");
    EXPECT_EQ(r.reply(0, "rescue-active 0"), "ok");
}

TEST(StageCore, StatusNamesTheRescue) {
    Rescued x;
    x.r.verb(0, "rescue-active 1");
    const std::string s = x.r.reply(10, "status");
    EXPECT_NE(s.find("rescue=70"), std::string::npos) << s;
    EXPECT_NE(s.find("rescue-active=1"), std::string::npos) << s;
    Running plain(false);
    EXPECT_EQ(plain.reply(10, "status").find("rescue="), std::string::npos);
}

// ---- The launch guard's Linux signal (nano-144 launchhang-7, C3; DECISIONS.md CU-W40-C3) ----

TEST(StageCore, TheLaunchGuardKeysAreTheOnesNanoReads) {
    // nano/platform/linux/LaunchWatch.cpp reads these names; a rename on one side alone breaks the guard.
    EXPECT_STREQ(kKeyGameDrawn, "sys.thimsy.game.drawn");
    EXPECT_STREQ(kKeyGameStartMs, "sys.thimsy.game.start_ms");
    EXPECT_STREQ(kKeyGameClosing, "sys.thimsy.game.closing");   // GamePause.h's kClosingKey, padd's kGameClosingKey
    EXPECT_STREQ(kNoHookWhy, "no-hook");
}

TEST(StageCore, StartClearsTheFirstFrameAndWritesTheStart) {
    StageSetup s = setupFor(false);
    s.bootMs = 123456;
    StageCore c(StageConfig(), s);
    Acts a = c.start(0);
    ASSERT_EQ(count(a, ActKind::SetKey, kKeyGameDrawn), 1);
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey, kKeyGameDrawn)].value, "");
    ASSERT_EQ(count(a, ActKind::SetKey, kKeyGameStartMs), 1);
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey, kKeyGameStartMs)].value, "123456");
    EXPECT_LT(indexOf(a, ActKind::SetKey, kKeyGameStartMs), indexOf(a, ActKind::SpawnGame));
    EXPECT_FALSE(c.drawn());
}

TEST(StageCore, NoStartIsWrittenWithoutABootClock) {
    StageCore c(StageConfig(), setupFor(false));   // bootMs 0
    Acts a = c.start(0);
    EXPECT_EQ(count(a, ActKind::SetKey, kKeyGameStartMs), 0);
    EXPECT_EQ(count(a, ActKind::SetKey, kKeyGameDrawn), 1);
}

TEST(StageCore, TheHooksFirstPathIsTheGamesFirstFrameOnce) {
    Running r(false);
    Acts a = r.verb(100, "path a");
    ASSERT_EQ(count(a, ActKind::SetKey, kKeyGameDrawn), 1);
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey, kKeyGameDrawn)].value, "ppsspp");   // the launch's definition
    EXPECT_TRUE(r.core.drawn());
    EXPECT_EQ(count(r.verb(200, "path b"), ActKind::SetKey, kKeyGameDrawn), 0);
    EXPECT_EQ(count(r.verb(300, "path a"), ActKind::SetKey, kKeyGameDrawn), 0);
}

TEST(StageCore, TheHooksPathNoneStillMeansItDrew) {
    // The hook connects only after it attached at a flip, so even its `path none` follows a frame.
    Running r(false);
    Acts a = r.verb(100, "path none static binary");
    EXPECT_EQ(count(a, ActKind::SetKey, kKeyGameDrawn), 1);
    EXPECT_TRUE(r.core.drawn());
}

TEST(StageCore, TheOverlaysNoHookReportIsNotAFrame) {
    Running r(false);
    Acts a = r.verb(10000, "path none no-hook");
    EXPECT_EQ(count(a, ActKind::SetKey, kKeyGameDrawn), 0);
    EXPECT_FALSE(r.core.drawn());
    // A hook that connects late still counts.
    a = r.verb(12000, "path a");
    EXPECT_EQ(count(a, ActKind::SetKey, kKeyGameDrawn), 1);
    EXPECT_TRUE(r.core.drawn());
}

TEST(StageCore, TheExitClearsTheLaunchGuardKeys) {
    StageSetup s = setupFor(false);
    s.bootMs = 5000;
    Running r(false, s, true);
    r.verb(100, "path a");
    r.core.gameExited(1000);
    r.core.cgroupEmptied(1100);
    Acts a = r.core.overlayExited(1200);
    ASSERT_EQ(count(a, ActKind::Exit, kExitDone), 1);
    ASSERT_EQ(count(a, ActKind::SetKey, kKeyGameDrawn), 1);
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey, kKeyGameDrawn)].value, "");
    ASSERT_EQ(count(a, ActKind::SetKey, kKeyGameStartMs), 1);
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey, kKeyGameStartMs)].value, "");
}

// CU-ARCD-APPS-PM-2: the user is told of a program that ended by itself and never showed anything.
namespace {

int statusAfterTheEnd(Running& r, Ms ended) {
    r.core.gameExited(ended);
    r.core.cgroupEmptied(ended + 10);
    const Acts a = r.core.overlayExited(ended + 20);
    const int i = indexOf(a, ActKind::Exit);
    return i < 0 ? -1 : a[static_cast<size_t>(i)].num;
}

}  // namespace

TEST(StageCore, AGameThatEndsWithoutAFrameDidNotStart) {
    EXPECT_EQ(StageConfig().startWatchMs, nanolaunchguard::kStartWatchMs);
    for (const bool ra : {false, true}) {
        Running r(ra);
        EXPECT_EQ(statusAfterTheEnd(r, 2000), kExitNeverDrew);
    }
    // The overlay's own word that no hook came is no frame.
    Running none(false);
    none.verb(20000, "path none no-hook");
    EXPECT_EQ(statusAfterTheEnd(none, 21000), kExitNeverDrew);
    // A slow start whose frame the overlay still waits for.
    Running slow(false);
    EXPECT_EQ(statusAfterTheEnd(slow, 45000), kExitNeverDrew);
}

TEST(StageCore, AGameThatDrewWasAskedOrRanAWhileDidStart) {
    Running drew(false);
    drew.verb(100, "path a");
    EXPECT_EQ(statusAfterTheEnd(drew, 2000), kExitDone);
    Running closed(false);
    closed.verb(1500, "close");
    EXPECT_EQ(statusAfterTheEnd(closed, 2000), kExitDone);
    Running killed(false);
    killed.verb(1500, "close now");
    EXPECT_EQ(statusAfterTheEnd(killed, 2000), kExitDone);
    Running power(false);
    power.channel(1500, "close");
    EXPECT_EQ(statusAfterTheEnd(power, 2000), kExitDone);
    Running unseen(false);   // a program with no hook, played and closed in its own menu
    unseen.verb(20000, "path none no-hook");
    EXPECT_EQ(statusAfterTheEnd(unseen, 30000), kExitDone);
}

// The overlay reports the frame, so without one the stage does not know.
TEST(StageCore, WithoutAnOverlayAnEndSaysNothingOfAFrame) {
    StageCore c(StageConfig(), setupFor(false, false));
    c.start(0);
    c.gameSpawned(0, 100);
    c.gameExited(1000);
    EXPECT_EQ(count(c.cgroupEmptied(1010), ActKind::Exit, kExitDone), 1);
}

// ---- Parity item 4: close keep, Between, next ----

namespace {
Running betweenStage(bool retroarch = true) {
    Running r(retroarch);
    r.verb(0, "pause");
    r.verb(100, "close keep");
    r.core.gameExited(200);
    r.core.cgroupEmptied(300);
    return r;
}
}  // namespace

TEST(StageCore, CloseKeepRunsTheSaveLadderAndKeepsTheOverlay) {
    Running r(true);
    Acts a = r.verb(0, "close keep");
    EXPECT_EQ(count(a, ActKind::WriteRa, "QUIT"), 1);
    EXPECT_EQ(count(a, ActKind::SignalOverlay), 0);
    a = r.core.onTick(3000);
    EXPECT_EQ(count(a, ActKind::SignalGame, SIGTERM), 1);
    a = r.core.onTick(6000);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 1);
    r.core.gameExited(6100);
    a = r.core.cgroupEmptied(6200);
    EXPECT_EQ(r.core.state(), StageCore::GameState::Between);
    EXPECT_EQ(count(a, ActKind::SignalOverlay), 0);
    EXPECT_EQ(count(a, ActKind::ChannelSend, "between"), 1);
}

TEST(StageCore, BetweenClearsDrawnAndStartMs) {
    Running r(true);
    r.verb(0, "path a");
    EXPECT_TRUE(r.core.drawn());
    r.verb(100, "close keep");
    r.core.gameExited(200);
    Acts a = r.core.cgroupEmptied(300);
    EXPECT_FALSE(r.core.drawn());
    ASSERT_EQ(count(a, ActKind::SetKey, kKeyGameDrawn), 1);
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey, kKeyGameDrawn)].value, "");
    ASSERT_EQ(count(a, ActKind::SetKey, kKeyGameStartMs), 1);
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey, kKeyGameStartMs)].value, "");
    EXPECT_EQ(count(a, ActKind::SetKey, kKeyOverlayPath), 1);
    EXPECT_EQ(count(a, ActKind::SetKey, kKeyOverlayLayout), 1);
    EXPECT_NE(r.reply(400, "status").find("state=between"), std::string::npos);
}

TEST(StageCore, NextReadsTheNewLaunchAndSpawns) {
    Running r = betweenStage(true);
    LaunchInfo info;
    info.definition = "ppsspp";
    info.kind = "standalone";
    info.display = "kms";
    info.closeGraceMs = 15000;
    Acts a = r.core.nextGame(1000, info, 9999);
    EXPECT_EQ(r.core.state(), StageCore::GameState::Starting);
    EXPECT_EQ(count(a, ActKind::SpawnGame), 1);
    ASSERT_EQ(count(a, ActKind::SetKey, kKeyGameStartMs), 1);
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey, kKeyGameStartMs)].value, "9999");
    EXPECT_EQ(r.core.ladder().step(), Ladder::Step::Idle);
    r.core.gameSpawned(1100, 200);
    EXPECT_EQ(r.core.state(), StageCore::GameState::Running);
    // The new game's close is SIGTERM, not RetroArch QUIT: ladder/runstate were reset.
    a = r.verb(1200, "close");
    EXPECT_EQ(count(a, ActKind::SignalGame, SIGTERM), 1);
    EXPECT_EQ(count(a, ActKind::WriteRa, "QUIT"), 0);
    // Its own grace too.
    EXPECT_EQ(r.core.ladder().nextDeadline(), 1200 + 15000);
}

// A port started over a game that no hook reaches: played and ended in its own menu, it did start.
TEST(StageCore, ASwitchsProgramThatNoHookReachesDidStart) {
    for (const bool reported : {true, false}) {
        Running r = betweenStage(false);
        LaunchInfo info;
        info.definition = "portmaster";
        info.kind = "port";
        r.core.nextGame(1000, info, 0);
        r.core.gameSpawned(1100, 200);
        r.core.cgroupPopulated(1100);
        if (reported) r.verb(61000, "path none no-hook");
        EXPECT_EQ(statusAfterTheEnd(r, 600000), reported ? kExitDone : kExitNeverDrew);
    }
}

TEST(StageCore, NextTakesTheNewRotation) {
    Running r = betweenStage(false);
    LaunchInfo info;
    info.definition = "ppsspp";
    info.kind = "standalone";
    info.rotation = 90;
    r.core.nextGame(1000, info, 0);
    EXPECT_EQ(r.core.launch().rotation, 90);
}

TEST(StageCore, NextWithAnotherDisplayModeIsRefused) {
    Running r = betweenStage(false);
    LaunchInfo info;
    info.definition = "x";
    info.display = "wayland";
    Acts a = r.core.nextGame(1000, info, 0);
    EXPECT_EQ(r.core.state(), StageCore::GameState::Between);
    EXPECT_EQ(count(a, ActKind::ChannelSend, "next-failed display"), 1);
    EXPECT_EQ(count(a, ActKind::SpawnGame), 0);
}

TEST(StageCore, OverlayExitInBetweenEndsTheLaunchWithStatus4) {
    Running r = betweenStage(false);
    Acts a = r.core.overlayExited(1000);
    EXPECT_EQ(count(a, ActKind::Exit, kExitSwitchFailed), 1);
    EXPECT_EQ(count(a, ActKind::StartOverlay), 0);
}

// The old game's ladder ended with it: its unkillable deadline (Killed + 10 s) does not fire in
// Between, so only the 20 s switch timer ends a switch that never got its next game.
TEST(StageCore, BetweenOutlivesTheOldGamesKillDeadline) {
    Running r = betweenStage(false);
    Acts a = r.core.onTick(200 + 10000 + 1);
    EXPECT_EQ(count(a, ActKind::Exit), 0);
    EXPECT_EQ(count(a, ActKind::SignalOverlay), 0);
    EXPECT_EQ(r.core.state(), StageCore::GameState::Between);
    a = r.core.onTick(300 + 15000);
    EXPECT_EQ(r.core.state(), StageCore::GameState::Between);
}

TEST(StageCore, BetweenTimerEndsTheLaunch) {
    Running r = betweenStage(false);
    Acts a = r.core.onTick(300 + 20000);
    // Overlay still runs: SIGTERM first, exit after it goes.
    EXPECT_EQ(count(a, ActKind::SignalOverlay, SIGTERM), 1);
    a = r.core.overlayExited(300 + 20100);
    EXPECT_EQ(count(a, ActKind::Exit, kExitSwitchFailed), 1);
}

// The overlay that asked for the switch dies while the old game is still saving: no `next` can come, so the
// launch ends with that game, not after 20 s of a black screen.
TEST(StageCore, AnOverlayThatDiesDuringCloseKeepEndsTheLaunchWithTheOldGame) {
    Running r(false);
    r.verb(0, "close keep");
    Acts a = r.core.overlayExited(50);
    EXPECT_EQ(count(a, ActKind::SignalGame), 0);   // the game keeps its time to save
    EXPECT_EQ(count(a, ActKind::CgroupKill), 0);
    r.core.gameExited(100);
    a = r.core.cgroupEmptied(150);
    EXPECT_EQ(count(a, ActKind::ChannelSend, "between"), 0);
    EXPECT_EQ(count(a, ActKind::Exit, kExitSwitchFailed), 1);
}

TEST(StageCore, CloseKeepWithNoGameIsRefused) {
    StageCore c(StageConfig(), setupFor(false));
    c.start(0);
    EXPECT_EQ(c.verb(0, parseVerb("close keep"), false).reply, "error no game");
    Running r = betweenStage(false);
    EXPECT_EQ(r.reply(1000, "close keep"), "error no game");
    EXPECT_EQ(r.reply(1000, "pause"), "error no game");
}

// Power held while a switch closes the old game: the session's `close` ends the switch, and reports how
// that game ended. Quick Resume's prime is still that game's (Nano primes the next one as it starts).
TEST(StageCore, ASessionCloseDuringCloseKeepReportsTheOldGame) {
    {   // before the old game has quit
        Running r(true);
        r.verb(0, "close keep");
        r.channel(100, "close");
        r.core.gameExited(200);
        Acts a = r.core.cgroupEmptied(300);
        EXPECT_EQ(r.core.state(), StageCore::GameState::Gone);
        EXPECT_EQ(count(a, ActKind::ChannelSend, "between"), 0);
        EXPECT_EQ(count(a, ActKind::ChannelSend, "closed graceful"), 1);
        EXPECT_EQ(count(a, ActKind::SignalOverlay, SIGTERM), 1);
    }
    {   // between its main process's exit and its cgroup emptying
        Running r(true);
        r.verb(0, "close keep");
        r.core.gameExited(200);
        r.channel(250, "close");
        Acts a = r.core.cgroupEmptied(300);
        EXPECT_EQ(r.core.state(), StageCore::GameState::Gone);
        EXPECT_EQ(count(a, ActKind::ChannelSend, "closed graceful"), 1);
    }
    {   // the old game needed SIGTERM: not a saved close
        Running r(true);
        r.verb(0, "close keep");
        r.core.onTick(3100);
        r.channel(3150, "close");
        r.core.gameExited(3200);
        Acts a = r.core.cgroupEmptied(3300);
        EXPECT_EQ(count(a, ActKind::ChannelSend, "closed graceful"), 0);
        EXPECT_EQ(count(a, ActKind::ChannelSend, "closed term"), 1);
    }
}

// Between games none is running: the session's `close` ends the launch and there is no end to report.
TEST(StageCore, ASessionCloseInBetweenReportsNothing) {
    Running r = betweenStage(true);
    Acts a = r.channel(1000, "close");
    EXPECT_EQ(r.core.state(), StageCore::GameState::Gone);
    for (const char* m : {"closed graceful", "closed term", "closed killed"})
        EXPECT_EQ(count(a, ActKind::ChannelSend, m), 0) << m;
}

// After the switch the report is the new game's own.
TEST(StageCore, ASessionCloseAfterASwitchReportsTheNewGame) {
    Running r = betweenStage(true);
    LaunchInfo info;
    info.definition = "retroarch";
    info.kind = "retroarch";
    info.display = "kms";
    r.core.nextGame(1000, info, 0);
    r.core.gameSpawned(1100, 200);
    r.channel(1200, "close");
    r.core.onTick(1200 + 3100);
    r.core.gameExited(4400);
    Acts a = r.core.cgroupEmptied(4500);
    EXPECT_EQ(count(a, ActKind::ChannelSend, "closed term"), 1);
    EXPECT_EQ(count(a, ActKind::ChannelSend, "closed graceful"), 0);
}

TEST(StageCore, NextWhileRunningIsRefusedAndLeavesTheGame) {
    // The shell asks the core first (Stage::onNext): a `next` outside Between reads no launch.json and
    // touches neither the game's pipes nor its ladder.
    Running r(true);
    LaunchInfo info;
    info.definition = "ppsspp";
    info.kind = "standalone";
    Acts a = r.core.nextGame(100, info, 0);
    EXPECT_EQ(count(a, ActKind::ChannelSend, "next-failed not-between"), 1);
    EXPECT_EQ(count(a, ActKind::SpawnGame), 0);
    EXPECT_EQ(r.core.state(), StageCore::GameState::Running);
    EXPECT_EQ(r.core.launch().definition, "retroarch");
    EXPECT_FALSE(r.core.between());
    // The running game still closes as RetroArch, with QUIT.
    a = r.verb(200, "close");
    EXPECT_EQ(count(a, ActKind::WriteRa, "QUIT"), 1);
}

TEST(StageCore, CloseKeepSendsQuitAndHoldsNoReasonForTheGate) {
    // The overlay opens the hook's gate (GamePause::stopping) once the stage took `close keep`: the
    // stage's part is the save ladder's QUIT with the menu's reason dropped, and no PAUSE_TOGGLE back
    // (RetroArch quits paused), so the QUIT queued on its stdin is read as soon as the gate opens.
    Running r(true);
    r.verb(0, "pause");
    Acts a = r.verb(100, "close keep");
    ASSERT_EQ(count(a, ActKind::WriteRa, "QUIT"), 1);
    EXPECT_EQ(count(a, ActKind::WriteRa, "PAUSE_TOGGLE"), 0);
    EXPECT_EQ(r.reply(150, "status").find("reasons=menu"), std::string::npos);
    EXPECT_EQ(r.reply(160, "close keep"), "error no game");   // a second one while the ladder runs
}

// ---- A menu raised while the game is asked to end (the 3 s way home) ---------------------------------

namespace {

// The last value a list of acts gives a key; "-" when it sets none.
std::string lastValue(const Acts& acts, const char* key) {
    std::string v = "-";
    for (const Act& a : acts)
        if (a.kind == ActKind::SetKey && a.text == key) v = a.value;
    return v;
}

}  // namespace

TEST(StageCore, EveryCloseSaysSoFirst) {
    for (const char* how : {"close", "close save", "close now", "close keep"}) {
        for (const bool retroarch : {true, false}) {
            Running r(retroarch);
            // `close save` is the session's alone, on the channel.
            const Acts a = std::string(how) == "close save" ? r.channel(100, how) : r.verb(100, how);
            EXPECT_EQ(lastValue(a, kKeyGameClosing), "1") << how;
            for (const ActKind asks : {ActKind::WriteRa, ActKind::SignalGame, ActKind::CgroupKill}) {
                if (indexOf(a, asks) < 0) continue;
                EXPECT_LT(indexOf(a, ActKind::SetKey, kKeyGameClosing), indexOf(a, asks)) << how;
            }
        }
    }
    StageCore c(StageConfig(), setupFor(true));
    EXPECT_EQ(lastValue(c.start(0), kKeyGameClosing), "");
}

TEST(StageCore, AMenuRaisedWhileTheGameClosesDoesNotPauseIt) {
    Running r(true);
    ASSERT_EQ(count(r.verb(100, "close"), ActKind::WriteRa, "QUIT"), 1);
    EXPECT_EQ(r.reply(150, "pause"), "error the game is closing");
    EXPECT_EQ(count(r.verb(160, "pause clock"), ActKind::WriteRa, "PAUSE_TOGGLE"), 0);
    EXPECT_FALSE(r.core.runState().held());
    // Once it has gone the keys are clean for the home and the next launch: the menu that stayed up as the
    // home would else be raised over them.
    Acts end = r.core.gameExited(400);
    const auto add = [&end](const Acts& a) { end.insert(end.end(), a.begin(), a.end()); };
    add(r.core.cgroupEmptied(410));
    add(r.core.overlayExited(450));
    ASSERT_EQ(count(end, ActKind::Exit), 1);
    EXPECT_EQ(lastValue(end, kKeyGameClosing), "");
    EXPECT_EQ(lastValue(end, "sys.gammaos.nano.show_overlay"), "0");
    EXPECT_EQ(lastValue(end, "sys.gammaos.nano.qs_summon"), "0");
}

// ---- Keep Running (parity item 19): the park --------------------------------------------------------

namespace {

// A stage with the overlay (pid 50), thimsy-rescue (pid 70) and the game (pid 100) running.
struct Parkable {
    Parkable() : r(false, withRescue(), true) { r.core.rescueStarted(0, 70); }
    StageCore::Answer park(Ms now) { return r.core.verb(now, parseVerb("park"), false); }
    Acts unpark(Ms now) { return r.channel(now, "unpark"); }
    Running r;
};

}  // namespace

TEST(StageCore, AParkIsAnsweredOnlyOnceTheGameIsFrozen) {
    Parkable p;
    StageCore& c = p.r.core;
    StageCore::Answer a = p.park(10);
    EXPECT_TRUE(a.deferred);   // the overlay waits for the freezer
    EXPECT_EQ(count(a.acts, ActKind::CgroupFreeze, 1), 1);
    EXPECT_EQ(count(a.acts, ActKind::CheckCgroup), 1);
    EXPECT_EQ(count(a.acts, ActKind::Reply), 0);
    EXPECT_EQ(count(a.acts, ActKind::SignalOverlay), 0);
    EXPECT_TRUE(c.parkPending());
    EXPECT_EQ(c.nextDeadline(), 10 + kParkPollMs);
    EXPECT_EQ(count(c.onTick(10 + kParkPollMs), ActKind::CheckCgroup), 1);
    EXPECT_TRUE(c.cgroupFrozen(70, false).empty());   // not yet
    Acts f = c.cgroupFrozen(80, true);
    ASSERT_EQ(count(f, ActKind::Reply, "ok"), 1);
    // Answered first, then the children stopped, stage.sock given up, the keys cleared, the session told.
    EXPECT_LT(indexOf(f, ActKind::Reply), indexOf(f, ActKind::SignalOverlay));
    EXPECT_EQ(count(f, ActKind::SignalOverlay, SIGTERM), 1);
    EXPECT_EQ(count(f, ActKind::SignalRescue, SIGTERM), 1);
    EXPECT_EQ(count(f, ActKind::ServeSock, 0), 1);
    EXPECT_EQ(count(f, ActKind::SetKey, kKeyStageDisplay), 1);
    EXPECT_EQ(count(f, ActKind::ChannelSend, "parked"), 1);
    EXPECT_TRUE(c.parked());
    EXPECT_FALSE(c.parkPending());
    EXPECT_EQ(p.r.reply(90, "park"), "error already parked");
    // The children exit: no crash, nothing restarted, the watchdog silent while parked.
    c.overlayExited(100);
    c.rescueExited(100);
    EXPECT_EQ(c.overlay().crashesInWindow(100), 0);
    Acts t = c.onTick(80 + StageConfig().overlayStopMs);
    EXPECT_EQ(count(t, ActKind::SignalOverlay), 0);   // gone already: nothing to kill
    EXPECT_EQ(c.nextDeadline(), kNever);
    t = c.onTick(60000);
    EXPECT_EQ(count(t, ActKind::StartOverlay), 0);
    EXPECT_EQ(count(t, ActKind::StartRescue), 0);
    EXPECT_EQ(count(t, ActKind::SignalOverlay), 0);
    EXPECT_EQ(p.r.reply(60000, "lease"), "error no lease");
    // A sleep and a wake leave it frozen.
    EXPECT_EQ(count(p.r.channel(61000, "freeze sleep"), ActKind::CgroupFreeze), 0);
    EXPECT_EQ(count(p.r.channel(62000, "thaw sleep"), ActKind::CgroupFreeze), 0);
    EXPECT_TRUE(c.runState().frozen());

    // The unpark: stage.sock first, then the thaw, the children started again, the session told.
    c.setHasLease(true);
    Acts u = p.unpark(70000);
    ASSERT_EQ(count(u, ActKind::ServeSock, 1), 1);
    EXPECT_LT(indexOf(u, ActKind::ServeSock), indexOf(u, ActKind::CgroupFreeze));
    EXPECT_EQ(count(u, ActKind::CgroupFreeze, 0), 1);
    EXPECT_EQ(count(u, ActKind::StartOverlay), 1);
    EXPECT_EQ(count(u, ActKind::StartRescue), 1);
    // Another game's overlay, or this one's before the park, left its heartbeat.
    ASSERT_EQ(count(u, ActKind::DropHeartbeat), 1);
    EXPECT_LT(indexOf(u, ActKind::DropHeartbeat), indexOf(u, ActKind::StartOverlay));
    EXPECT_LT(indexOf(u, ActKind::DropHeartbeat), indexOf(u, ActKind::StartRescue));
    EXPECT_EQ(count(u, ActKind::ChannelSend, "unparked"), 1);
    EXPECT_FALSE(c.parked());
    StageCore::Answer l = c.verb(70010, parseVerb("lease"), false);
    EXPECT_EQ(l.reply, "lease");
    EXPECT_TRUE(l.withLease);
    EXPECT_EQ(count(p.unpark(70020), ActKind::ChannelSend, "unpark-failed not parked"), 1);
}

// The menu is still up while the overlay waits for the park's answer, so its heartbeats go on, one of them
// perhaps read just after the freeze. Its `heartbeat off` never comes: stage.sock is given up.
TEST(StageCore, HeartbeatsAroundAParkArmNothing) {
    Parkable p;
    StageCore& c = p.r.core;
    p.r.verb(0, "heartbeat");
    p.park(100);
    EXPECT_EQ(p.r.reply(120, "heartbeat"), "ok");
    c.cgroupFrozen(150, true);
    EXPECT_EQ(p.r.reply(151, "heartbeat"), "ok");
    c.overlayExited(200);
    c.rescueExited(200);
    c.onTick(1150);
    EXPECT_EQ(c.nextDeadline(), kNever);   // the parked stage sleeps
    p.unpark(60000);
    c.overlayStarted(60000, 51);
    c.rescueStarted(60000, 71);
    EXPECT_TRUE(stagetest::effects(c.onTick(60000)).empty());   // the new overlay is left alone
    EXPECT_EQ(c.nextDeadline(), kNever);
    p.r.verb(61000, "heartbeat");   // its own menu is watched again
    EXPECT_EQ(count(c.onTick(63000), ActKind::SignalOverlay, SIGKILL), 1);
}

TEST(StageCore, AParkThatDoesNotFreezeIn500MsIsRefusedAndTheGameRunsOn) {
    Parkable p;
    StageCore& c = p.r.core;
    p.park(10);
    Acts t = c.onTick(10 + kParkFreezeMs);
    EXPECT_EQ(count(t, ActKind::Reply, "error frozen"), 1);
    EXPECT_EQ(count(t, ActKind::CgroupFreeze, 0), 1);
    EXPECT_EQ(count(t, ActKind::ChannelSend, "parked"), 0);
    EXPECT_EQ(count(t, ActKind::SignalOverlay), 0);   // the overlay stays: the way home closes the game
    EXPECT_FALSE(c.parkPending());
    EXPECT_FALSE(c.parked());
    EXPECT_FALSE(c.runState().frozen());
}

// The next launch's stage may run before the parked one's rescue has gone (`next:park`): the rescue's keys are
// the next launch's by then, and its overlay reads them to know whether a CPU menu can take a raise.
TEST(StageCore, AParkedLaunchsRescueLeavesTheNextLaunchsKeys) {
    Parkable p;
    StageCore& c = p.r.core;
    p.r.verb(0, "rescue-active 1");
    p.park(10);
    Acts f = c.cgroupFrozen(20, true);
    ASSERT_EQ(count(f, ActKind::SetKey, kKeyRescueSvc), 1);
    EXPECT_EQ(f[indexOf(f, ActKind::SetKey, kKeyRescueSvc)].value, "stopped");
    ASSERT_EQ(count(f, ActKind::SetKey, kKeyRescueActive), 1);
    EXPECT_EQ(f[indexOf(f, ActKind::SetKey, kKeyRescueActive)].value, "0");
    EXPECT_LT(indexOf(f, ActKind::SetKey, kKeyRescueSvc), indexOf(f, ActKind::ChannelSend, "parked"));
    EXPECT_EQ(count(c.rescueExited(100), ActKind::SetKey), 0);
}

TEST(StageCore, AChildThatIgnoresTheParksSigtermIsKilledAfterASecond) {
    Parkable p;
    StageCore& c = p.r.core;
    p.park(0);
    c.cgroupFrozen(20, true);
    EXPECT_EQ(c.nextDeadline(), 20 + StageConfig().overlayStopMs);
    Acts t = c.onTick(20 + StageConfig().overlayStopMs);
    EXPECT_EQ(count(t, ActKind::SignalOverlay, SIGKILL), 1);
    EXPECT_EQ(count(t, ActKind::SignalRescue, SIGKILL), 1);
}

TEST(StageCore, AParkIsRefusedWithoutARunningGameOrACgroup) {
    StageCore starting(StageConfig(), setupFor(false));
    starting.start(0);
    EXPECT_EQ(starting.verb(5, parseVerb("park"), false).reply, "error no game");
    StageSetup noCg = setupFor(false);
    noCg.haveCgroup = false;
    Running r(false, noCg, true);
    StageCore::Answer a = r.core.verb(5, parseVerb("park"), false);
    EXPECT_EQ(a.reply, "error no cgroup");
    EXPECT_FALSE(a.deferred);
}

TEST(StageCore, AParkedLaunchClosesThawedThroughItsLadder) {
    Parkable p;
    StageCore& c = p.r.core;
    p.park(0);
    c.cgroupFrozen(10, true);
    Acts a = p.r.channel(100, "close");
    EXPECT_EQ(count(a, ActKind::CgroupFreeze, 0), 1);   // thawed so QUIT or SIGTERM reaches it
    EXPECT_FALSE(c.parked());
    EXPECT_NE(c.ladder().step(), Ladder::Step::Idle);
}

// The launch keys go with the park and are the next launch's from then on: a parked launch that ends (its
// game killed for want of memory, or closed for a replace) clears none of them, or the running game's
// display, first frame and start would be gone. After an unpark they are its own again.
TEST(StageCore, AParkedLaunchThatEndsLeavesTheNextLaunchsKeys) {
    enum class Way { Dies, Closes, ComesBack };
    for (const Way way : {Way::Dies, Way::Closes, Way::ComesBack}) {
        SCOPED_TRACE(static_cast<int>(way));
        StageSetup s = withRescue();
        s.bootMs = 5000;
        Running r(false, s, true);
        StageCore& c = r.core;
        c.rescueStarted(0, 70);
        c.verb(0, parseVerb("park"), false);
        Acts p = c.cgroupFrozen(10, true);
        EXPECT_EQ(count(p, ActKind::SetKey, kKeyStageDisplay), 1);   // cleared once, at the park
        EXPECT_EQ(count(p, ActKind::SetKey, kKeyGameDrawn), 1);
        EXPECT_EQ(count(p, ActKind::SetKey, kKeyGameStartMs), 1);
        EXPECT_EQ(count(p, ActKind::SetKey, kKeyGameClosing), 0);
        c.overlayExited(20);
        c.rescueExited(20);
        Acts end;
        const auto add = [&end](const Acts& a) { end.insert(end.end(), a.begin(), a.end()); };
        if (way == Way::Closes) add(r.channel(100, "close"));
        if (way == Way::ComesBack) {
            r.channel(100, "unpark");
            c.overlayStarted(110, 51);
            c.rescueStarted(110, 71);
        }
        add(c.gameExited(200));
        add(c.cgroupEmptied(210));
        if (way == Way::ComesBack) {
            add(c.overlayExited(220));
            add(c.rescueExited(220));
        }
        ASSERT_EQ(count(end, ActKind::Exit), 1);
        const int cleared = way == Way::ComesBack ? 1 : 0;
        EXPECT_EQ(count(end, ActKind::SetKey, kKeyStageDisplay), cleared);
        EXPECT_EQ(count(end, ActKind::SetKey, kKeyGameDrawn), cleared);
        EXPECT_EQ(count(end, ActKind::SetKey, kKeyGameStartMs), cleared);
    }
}

// ---- How a launch ends, and what each verb does to whom ----------------------------------------------

TEST(StageCore, TheExitStatusesAreTheOnesTheSessionReads) {
    // thimsy-session's Launch.cpp reads the numbers (4: the home with the launch_failed notice).
    EXPECT_EQ(kExitDone, 0);
    EXPECT_EQ(kExitSpawnFailed, 1);
    EXPECT_EQ(kExitUnkillable, 3);
    EXPECT_EQ(kExitSwitchFailed, 4);
}

// Once the old game of a switch is gone the player sees nothing until the next one draws: every way the
// switch can fail ends the launch with status 4, so the home comes back and says so.
TEST(StageCore, EveryFailedSwitchEndsTheLaunchWithStatus4) {
    struct Way {
        const char* name;
        std::function<void(StageCore&)> fail;
    };
    const auto verb = [](StageCore& c, Ms now, const char* packet) { c.verb(now, parseVerb(packet), false); };
    const auto next = [](StageCore& c) {
        LaunchInfo info;
        info.definition = "ppsspp";
        info.kind = "standalone";
        c.nextGame(1000, info, 0);
    };
    const std::vector<Way> ways = {
        {"close", [&](StageCore& c) { verb(c, 1000, "close"); }},
        {"close now", [&](StageCore& c) { verb(c, 1000, "close now"); }},
        {"SIGTERM", [](StageCore& c) { c.terminate(1000); }},
        {"overlay-reset", [&](StageCore& c) { verb(c, 1000, "overlay-reset"); }},
        {"a hung menu",
         [&](StageCore& c) {
             verb(c, 1000, "heartbeat");
             c.onTick(3000);
         }},
        {"the next game does not start",
         [&](StageCore& c) {
             next(c);
             c.spawnFailed(1100, "no such definition");
         }},
        {"overlay-reset before the next game started",
         [&](StageCore& c) {
             next(c);
             verb(c, 1100, "overlay-reset");
         }},
        {"close now before the next game drew",
         [&](StageCore& c) {
             next(c);
             c.gameSpawned(1100, 200);
             c.cgroupPopulated(1110);
             verb(c, 8000, "close now");
             c.gameExited(8010);
             c.cgroupEmptied(8020);
         }},
    };
    for (const Way& w : ways) {
        SCOPED_TRACE(w.name);
        Running r = betweenStage(false);
        w.fail(r.core);
        EXPECT_EQ(r.core.state(), StageCore::GameState::Gone);
        EXPECT_EQ(count(r.core.overlayExited(9000), ActKind::Exit, kExitSwitchFailed), 1);
    }
}

TEST(StageCore, APathInBetweenIsNotTheNextGamesFrame) {
    Running r = betweenStage(false);
    EXPECT_EQ(count(r.verb(1000, "path a"), ActKind::SetKey), 0);
    EXPECT_FALSE(r.core.drawn());
}

TEST(StageCore, AFailedSpawnWaitsForTheOverlayToGo) {
    StageCore c(StageConfig(), setupFor(false));
    c.start(0);
    c.overlayStarted(0, 50);
    Acts a = c.spawnFailed(10, "no such definition");
    EXPECT_EQ(count(a, ActKind::SignalOverlay, SIGTERM), 1);
    EXPECT_EQ(count(a, ActKind::Exit), 0);
    EXPECT_EQ(count(c.overlayExited(20), ActKind::Exit, kExitSpawnFailed), 1);
}

TEST(StageCore, SigtermBeforeTheGameStartedEndsTheLaunch) {
    StageCore c(StageConfig(), setupFor(false));
    c.start(0);
    c.overlayStarted(0, 50);
    EXPECT_EQ(count(c.terminate(10), ActKind::SignalOverlay, SIGTERM), 1);
    EXPECT_EQ(count(c.overlayExited(20), ActKind::Exit, kExitDone), 1);
}

// A program that is missing or cannot run is given up like one that crashes, and the hotkey then opens the
// emulator's own menu (path none).
TEST(StageCore, ChildrenThatNeverStartAreGivenUp) {
    StageCore c(StageConfig(), withRescue());
    c.start(0);
    Acts a;
    Ms t = 0;
    for (int i = 0; i < 5; ++i) {
        a = c.overlayStarted(t, -1);
        c.rescueStarted(t, -1);
        if (i == 4) break;
        t = c.overlay().restartAt();
        Acts again = c.onTick(t);
        ASSERT_EQ(count(again, ActKind::StartOverlay), 1) << i;
        ASSERT_EQ(count(again, ActKind::StartRescue), 1) << i;
    }
    EXPECT_TRUE(c.overlay().gaveUp());
    EXPECT_TRUE(c.rescue().gaveUp());
    ASSERT_EQ(count(a, ActKind::SetKey, kKeyOverlayPath), 1);
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey, kKeyOverlayPath)].value, "none");
    EXPECT_EQ(c.nextDeadline(), kNever);
}

TEST(StageCore, ACloseBeforeTheGameStartedIsDoneOnceItHas) {
    StageCore c(StageConfig(), setupFor(false));
    c.start(0);
    c.overlayStarted(0, 50);
    EXPECT_EQ(count(c.verb(5, parseVerb("close"), false).acts, ActKind::SignalGame), 0);
    EXPECT_EQ(count(c.gameSpawned(10, 100), ActKind::SignalGame, SIGTERM), 1);
}

// The one signal or kill each close is meant to send, and nothing beside it but the word to Nano.
TEST(StageCore, ACloseDoesOneThingToTheGame) {
    Running gentle(false);
    Acts a = stagetest::effects(gentle.verb(0, "close"));
    ASSERT_EQ(a.size(), 2u);
    EXPECT_EQ(count(a, ActKind::SetKey, kKeyGameClosing), 1);
    EXPECT_EQ(count(a, ActKind::SignalGame, SIGTERM), 1);
    Running hard(false);
    a = stagetest::effects(hard.verb(0, "close now"));
    ASSERT_EQ(a.size(), 2u);
    EXPECT_EQ(count(a, ActKind::SetKey, kKeyGameClosing), 1);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 1);
}

// `close now` does not save, so a session `close` it cuts short is not reported as one that ended.
TEST(StageCore, ACloseNowAfterTheSessionsCloseReportsNothing) {
    Running r(true);
    r.channel(0, "close");
    r.verb(100, "close now");
    r.core.gameExited(200);
    Acts a = r.core.cgroupEmptied(300);
    EXPECT_EQ(r.core.state(), StageCore::GameState::Gone);
    EXPECT_EQ(count(a, ActKind::ChannelSend), 0);
}

// The overlay sits in its wait for the park's answer: a close that overtakes the freeze gives it one, and
// the game is thawed before its SIGTERM.
TEST(StageCore, ACloseDuringAParksWaitAnswersThePark) {
    Parkable p;
    StageCore& c = p.r.core;
    p.park(10);
    Acts a = p.r.channel(20, "close");
    EXPECT_EQ(count(a, ActKind::Reply, "error the game is closing"), 1);
    ASSERT_EQ(count(a, ActKind::CgroupFreeze, 0), 1);
    ASSERT_EQ(count(a, ActKind::SignalGame, SIGTERM), 1);
    EXPECT_LT(indexOf(a, ActKind::CgroupFreeze), indexOf(a, ActKind::SignalGame));
    EXPECT_TRUE(c.cgroupFrozen(30, true).empty());   // the freeze it no longer waits for
    EXPECT_FALSE(c.parked());
    EXPECT_EQ(count(c.onTick(600), ActKind::Reply), 0);
}

TEST(StageCore, AnUnparkFromStageSockIsRefused) {
    Parkable p;
    StageCore& c = p.r.core;
    p.park(0);
    c.cgroupFrozen(10, true);
    Verb v;   // forged: parseVerb knows no such verb
    v.kind = VerbKind::Unpark;
    StageCore::Answer a = c.verb(100, v, false);
    EXPECT_EQ(a.reply.compare(0, 5, "error"), 0);
    EXPECT_TRUE(a.acts.empty());
    EXPECT_TRUE(c.parked());
}

// ---- Keep Running and the TV: the launch comes back on another screen -------------------------------

namespace {

// A kept game on `output` ("" for the built-in screen) that has drawn, parked at 0 and its children gone.
struct Moved {
    explicit Moved(const std::string& output) : r(false, on(output), true) {
        r.core.rescueStarted(0, 70);
        r.verb(0, "path a");
        r.verb(0, "park");
        r.core.cgroupFrozen(0, true);
        r.core.overlayExited(0);
        r.core.rescueExited(0);
        r.core.onTick(1000);   // the look at whether they went
        r.core.setHasLease(true);
    }
    static StageSetup on(const std::string& output) {
        StageSetup s = withRescue();
        s.launch.output = output;
        s.watchOutput = isExternalConnector(output);
        return s;
    }
    // Every tick until `until`, as the shell's loop makes them; what they did.
    Acts run(Ms until) {
        Acts all;
        while (r.core.nextDeadline() <= until) {
            for (Act& a : r.core.onTick(r.core.nextDeadline())) all.push_back(a);
        }
        return all;
    }
    // The children of an unpark at `now` are up, so no timer but the move's and the unplug's is left.
    void unpark(Ms now, const std::string& packet) {
        r.channel(now, packet);
        r.core.overlayStarted(now, 51);
        r.core.rescueStarted(now, 71);
    }
    Running r;
};

}  // namespace

TEST(StageCore, AnUnplugWhileParkedClosesNothing) {
    Moved m("HDMI-A-1");
    m.r.core.outputChanged(2000, false);
    EXPECT_EQ(m.r.core.nextDeadline(), kNever);
    EXPECT_TRUE(stagetest::effects(m.r.core.onTick(60000)).empty());
    EXPECT_TRUE(m.r.core.parked());
}

TEST(StageCore, AnUnplugJustBeforeTheParkIsForgottenByIt) {
    StageSetup s = setupFor(false);
    s.launch.output = "HDMI-A-1";
    s.watchOutput = true;
    Running r(false, s, true);
    r.core.outputChanged(100, false);   // due at 2100
    r.verb(2090, "park");
    EXPECT_EQ(count(r.core.onTick(2100), ActKind::SignalGame), 0);   // the freeze is awaited
    r.core.cgroupFrozen(2110, true);
    r.core.overlayExited(2120);
    r.core.onTick(3110);
    EXPECT_EQ(r.core.nextDeadline(), kNever);
    EXPECT_TRUE(r.core.parked());
}

TEST(StageCore, AnUnplugIsStillDueAfterAParkThatFailed) {
    StageSetup s = setupFor(false);
    s.launch.output = "HDMI-A-1";
    s.watchOutput = true;
    Running r(false, s, true);
    r.core.outputChanged(100, false);
    r.verb(2000, "park");
    Acts a = r.core.onTick(2000 + kParkFreezeMs);   // the game is on the gone screen still
    EXPECT_EQ(count(a, ActKind::Reply, "error frozen"), 1);
    EXPECT_EQ(count(a, ActKind::SignalGame, SIGTERM), 1);
}

TEST(StageCore, AGameFromTheTvComesBackOnTheBuiltInScreenUnwatched) {
    Moved m("HDMI-A-1");
    m.unpark(1000, "unpark - 90");
    EXPECT_FALSE(m.r.core.parked());
    StageCore::Answer a = m.r.core.verb(1010, parseVerb("lease"), false);
    EXPECT_EQ(a.reply, "lease 90");
    EXPECT_TRUE(a.withLease);
    EXPECT_EQ(m.r.reply(1050, "lease shown"), "ok");
    m.r.core.outputChanged(1100, false);   // the TV's state says nothing about it any more
    EXPECT_EQ(m.r.core.nextDeadline(), kNever);
}

TEST(StageCore, AGameFromTheBuiltInScreenIsWatchedOnTheTv) {
    Moved m("");
    m.unpark(1000, "unpark HDMI-A-1 0");
    m.r.verb(1050, "lease shown");
    m.r.core.outputChanged(1060, true);
    EXPECT_EQ(m.r.core.nextDeadline(), kNever);
    m.r.core.outputChanged(5000, false);
    EXPECT_EQ(m.r.core.nextDeadline(), 7000);
    EXPECT_EQ(count(m.r.core.onTick(7000), ActKind::SignalGame, SIGTERM), 1);
    m.r.core.gameExited(7100);
    m.r.core.cgroupEmptied(7100);
    m.r.core.overlayExited(7110);
    EXPECT_EQ(count(m.r.core.rescueExited(7120), ActKind::Exit, kExitDone), 1);   // as at any unplug
}

TEST(StageCore, ATvThatGoesAsTheGameComesBackIsAnUnplug) {
    Moved m("");
    m.unpark(1000, "unpark HDMI-A-1 0");
    m.r.core.outputChanged(1000, false);   // the shell's first look
    EXPECT_EQ(count(m.run(2999), ActKind::SignalGame), 0);
    EXPECT_EQ(count(m.r.core.onTick(3000), ActKind::SignalGame, SIGTERM), 1);
}

TEST(StageCore, AGameTheHookCannotMoveIsClosedWithItsSaveAndTheNotice) {
    Moved m("HDMI-A-1");
    m.unpark(1000, "unpark - 0");
    EXPECT_EQ(count(m.r.verb(1100, "lease refused"), ActKind::SignalGame, SIGTERM), 1);   // the ladder's first step
    m.r.core.gameExited(1500);
    m.r.core.cgroupEmptied(1500);
    m.r.core.overlayExited(1510);
    EXPECT_EQ(count(m.r.core.rescueExited(1520), ActKind::Exit, kExitSwitchFailed), 1);
}

TEST(StageCore, AMovedGameThatShowsNothingIsClosedAfterItsTime) {
    Moved m("HDMI-A-1");
    m.unpark(1000, "unpark - 0");
    EXPECT_EQ(count(m.run(1000 + kMoveSteps * kMoveStepMs - 1), ActKind::SignalGame), 0);
    EXPECT_EQ(count(m.r.core.onTick(1000 + kMoveSteps * kMoveStepMs), ActKind::SignalGame, SIGTERM), 1);
}

TEST(StageCore, AMovedGameHeldUnderAMenuLosesNoTime) {
    Moved m("HDMI-A-1");
    m.unpark(1000, "unpark - 0");
    m.run(3000);   // two of its steps
    m.r.verb(3100, "pause menu");
    EXPECT_EQ(count(m.run(60000), ActKind::SignalGame), 0);
    m.r.verb(60500, "resume menu");
    EXPECT_EQ(count(m.run(60000 + (kMoveSteps - 2) * kMoveStepMs - 1), ActKind::SignalGame), 0);
    EXPECT_EQ(count(m.run(60000 + (kMoveSteps - 2) * kMoveStepMs), ActKind::SignalGame, SIGTERM), 1);
}

TEST(StageCore, AMovedGameThatEndsBeforeItShowsLeavesTheNotice) {
    Moved m("HDMI-A-1");
    m.unpark(1000, "unpark - 0");
    m.r.core.gameExited(1500);
    m.r.core.cgroupEmptied(1500);
    m.r.core.overlayExited(1510);
    EXPECT_EQ(count(m.r.core.rescueExited(1520), ActKind::Exit, kExitSwitchFailed), 1);
}

TEST(StageCore, AMoveCutShortByAParkIsStillAMoveAtTheNextUnpark) {
    Moved m("HDMI-A-1");
    m.unpark(1000, "unpark - 0");
    m.r.verb(1100, "park");
    m.r.core.cgroupFrozen(1100, true);
    m.r.core.overlayExited(1110);
    m.r.core.rescueExited(1110);
    m.run(2100);
    EXPECT_EQ(m.r.core.nextDeadline(), kNever);   // no time runs while it is parked
    m.unpark(50000, "unpark");   // the same screen as the last time
    EXPECT_EQ(m.r.core.verb(50010, parseVerb("lease"), false).reply, "lease 0");
    EXPECT_EQ(count(m.run(50000 + kMoveSteps * kMoveStepMs), ActKind::SignalGame, SIGTERM), 1);
}

TEST(StageCore, AGameThatStaysOnItsScreenIsNotTimed) {
    Moved m("HDMI-A-1");
    m.unpark(1000, "unpark HDMI-A-1 0");
    EXPECT_EQ(m.r.core.nextDeadline(), kNever);
    m.r.core.gameExited(1500);
    m.r.core.cgroupEmptied(1500);
    m.r.core.overlayExited(1510);
    EXPECT_EQ(count(m.r.core.rescueExited(1520), ActKind::Exit, kExitDone), 1);
}

// ---- A reset with no overlay to kill ----------------------------------------------------------------

// The 10 s hold is the player's last way to the Quick Menu: it must work above all when the overlay is not
// there, in the wait after a crash and once it was given up.
TEST(StageCore, AnOverlayResetStartsAnOverlayThatWaitsAfterACrash) {
    Running r(false);
    r.core.overlayExited(1000);   // due at 2000
    Acts a = r.verb(1200, "overlay-reset");
    EXPECT_EQ(count(a, ActKind::SignalOverlay), 0);
    EXPECT_EQ(r.core.nextDeadline(), 1200);
    EXPECT_EQ(count(r.core.onTick(1200), ActKind::StartOverlay), 1);
}

TEST(StageCore, AnOverlayResetStartsAnOverlayThatWasGivenUp) {
    Running r(false);
    Ms t = 1000;
    for (int i = 0; i < 5; ++i) {
        r.core.overlayExited(t);
        if (i == 4) break;
        t = r.core.overlay().restartAt();
        ASSERT_EQ(count(r.core.onTick(t), ActKind::StartOverlay), 1) << i;
        r.core.overlayStarted(t, 60 + i);
        t += 100;
    }
    ASSERT_TRUE(r.core.overlay().gaveUp());
    r.verb(t + 100, "overlay-reset");
    EXPECT_EQ(count(r.core.onTick(t + 100), ActKind::StartOverlay), 1);
    r.core.overlayStarted(t + 100, 70);
    EXPECT_TRUE(r.core.overlay().running());
    EXPECT_FALSE(r.core.overlay().gaveUp());
}

TEST(StageCore, AnOverlayResetStartsNoneForALaunchWithoutOne) {
    StageCore c(StageConfig(), setupFor(false, false));
    c.start(0);
    c.gameSpawned(0, 100);
    c.cgroupPopulated(0);
    c.verb(100, parseVerb("overlay-reset"), false);
    EXPECT_EQ(c.nextDeadline(), kNever);
    EXPECT_EQ(count(c.onTick(100), ActKind::StartOverlay), 0);
}

// ---- A sleep that meets a park ----------------------------------------------------------------------

// Power pressed just as the player goes home: `freeze sleep` reaches the stage around its park, and the wake
// finds no launch in front, so its thaw never comes. Started again, the game must run and its menu be watched.
TEST(StageCore, AKeptGameThatSleptAsItWasParkedComesBackThawed) {
    for (const bool sleepFirst : {true, false}) {
        SCOPED_TRACE(sleepFirst);
        Parkable p;
        StageCore& c = p.r.core;
        p.park(10);
        if (sleepFirst) p.r.channel(20, "freeze sleep");
        c.cgroupFrozen(30, true);
        if (!sleepFirst) p.r.channel(40, "freeze sleep");
        ASSERT_TRUE(c.parked());
        c.overlayExited(100);
        c.rescueExited(100);
        EXPECT_EQ(count(p.unpark(60000), ActKind::CgroupFreeze, 0), 1);
        EXPECT_FALSE(c.runState().frozen());
        c.overlayStarted(60000, 51);
        c.rescueStarted(60000, 71);
        p.r.verb(61000, "heartbeat");
        EXPECT_EQ(count(c.onTick(63000), ActKind::SignalOverlay, SIGKILL), 1);
    }
}

// ---- The menu's watch after a park that failed ------------------------------------------------------

// A GPU that hangs keeps the game from freezing and stops the overlay's heartbeat: the park is refused and
// no beat arms the watch again, so the watch from before it must go on.
TEST(StageCore, AMenuThatHangsInAFailedParkIsStillReset) {
    Parkable p;
    StageCore& c = p.r.core;
    p.r.verb(0, "heartbeat");
    p.park(100);
    EXPECT_EQ(count(c.onTick(600), ActKind::Reply, "error frozen"), 1);
    EXPECT_EQ(c.nextDeadline(), 2600);   // from zero
    EXPECT_EQ(count(c.onTick(2600), ActKind::SignalOverlay, SIGKILL), 1);
}

TEST(StageCore, AMenuThatClosesInAFailedParkIsNotWatched) {
    Parkable p;
    StageCore& c = p.r.core;
    p.r.verb(0, "heartbeat");
    p.park(100);
    p.r.verb(200, "heartbeat off");
    EXPECT_EQ(count(c.onTick(600), ActKind::Reply, "error frozen"), 1);
    EXPECT_EQ(c.nextDeadline(), kNever);
}

// ---- The clean close (CU-CLOSE58-1): Close Game over a program that writes a save's end as it ends ----

namespace {

StageSetup flycast() {
    StageSetup s = setupFor(false);
    s.launch.definition = "flycast";
    s.launch.closeGraceMs = 5000;
    s.launch.closeClean = true;
    return s;
}

struct Flycast : Running {
    Flycast() : Running(false, flycast(), true) {}
};

}  // namespace

TEST(StageCoreClean, CloseNowAsksAndTheGamesEndEndsTheLaunch) {
    Flycast r;
    r.verb(0, "pause");
    Acts a = r.verb(1000, "close now");
    EXPECT_EQ(count(a, ActKind::SignalGame, SIGTERM), 1);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 0);
    EXPECT_FALSE(r.core.runState().held());
    EXPECT_NE(r.reply(1100, "status").find("ladder=clean"), std::string::npos);
    a = r.core.gameExited(1200);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 1);   // a child it forked goes with it
    r.core.cgroupEmptied(1210);
    a = r.core.overlayExited(1300);
    EXPECT_EQ(count(a, ActKind::Exit, kExitDone), 1);
}

TEST(StageCoreClean, ItIsKilledOnceItDoesNothing) {
    Flycast r;
    r.verb(0, "close now");
    r.core.gameWork(0, 1000000);
    EXPECT_LE(r.core.nextDeadline(), 100);
    int reads = 0;
    Ms killed = -1;
    for (Ms t = 100; t <= 7000 && killed < 0; t += 100) {
        reads += count(r.core.onTick(t), ActKind::ReadWork);
        if (count(r.core.gameWork(t, 1000000), ActKind::CgroupKill) > 0) killed = t;
    }
    EXPECT_EQ(killed, 1500);
    EXPECT_EQ(reads, 15);
    // The readings stop with it.
    EXPECT_EQ(count(r.core.onTick(2000), ActKind::ReadWork), 0);
}

TEST(StageCoreClean, NothingIsReadBeforeAClose) {
    Flycast r;
    EXPECT_EQ(r.core.nextDeadline(), kNever);
    r.verb(0, "close");   // nor in the ladder every program has
    EXPECT_EQ(count(r.core.onTick(5000), ActKind::ReadWork), 0);
}

TEST(StageCoreClean, AFrozenGameIsThawedBeforeItIsAsked) {
    Flycast r;
    r.channel(0, "freeze sleep");
    Acts a = r.verb(100, "close now");
    const int thaw = indexOf(a, ActKind::CgroupFreeze);
    const int term = indexOf(a, ActKind::SignalGame);
    ASSERT_GE(thaw, 0);
    ASSERT_GE(term, 0);
    EXPECT_EQ(a[thaw].num, 0);
    EXPECT_LT(thaw, term);
}

TEST(StageCoreClean, AParkedOneIsThawedBeforeItIsAsked) {
    for (const char* verb : {"close", "close now"}) {
        SCOPED_TRACE(verb);
        Flycast r;
        r.core.verb(0, parseVerb("park"), false);
        r.core.cgroupFrozen(10, true);
        ASSERT_TRUE(r.core.parked());
        Acts a = r.channel(100, verb);
        const int thaw = indexOf(a, ActKind::CgroupFreeze);
        const int term = indexOf(a, ActKind::SignalGame);
        ASSERT_GE(thaw, 0);
        ASSERT_GE(term, 0);
        EXPECT_EQ(a[thaw].num, 0);
        EXPECT_LT(thaw, term);
        EXPECT_EQ(count(a, ActKind::CgroupKill), 0);
        EXPECT_FALSE(r.core.parked());
    }
}

TEST(StageCoreClean, ASleepDuringTheCloseDoesNotCount) {
    Flycast r;
    r.verb(0, "close now");
    r.core.gameWork(0, 0);
    r.channel(1000, "freeze sleep");
    EXPECT_EQ(count(r.core.onTick(500000), ActKind::CgroupKill), 0);
    r.channel(500000, "thaw sleep");
    r.core.onTick(500400);
    EXPECT_EQ(count(r.core.gameWork(500400, 0), ActKind::CgroupKill), 0);
    r.core.onTick(500500);
    EXPECT_EQ(count(r.core.gameWork(500500, 0), ActKind::CgroupKill), 1);
}

TEST(StageCoreClean, ALaunchAskedForDuringTheCloseWaitsForItAndThenStarts) {
    Flycast r;
    r.verb(0, "close now");
    EXPECT_EQ(r.reply(500, "close keep"), "ok");
    EXPECT_EQ(r.core.ladder().step(), Ladder::Step::Clean);   // the same close goes on
    EXPECT_EQ(r.core.state(), StageCore::GameState::Running);
    r.core.gameExited(900);
    Acts a = r.core.cgroupEmptied(910);
    EXPECT_EQ(r.core.state(), StageCore::GameState::Between);
    EXPECT_EQ(count(a, ActKind::ChannelSend, "between"), 1);
    LaunchInfo next;
    next.definition = "ppsspp";
    next.kind = "standalone";
    EXPECT_EQ(count(r.core.nextGame(1000, next, 0), ActKind::SpawnGame), 1);
    r.core.gameSpawned(1100, 200);
    // The next one is stopped at once: the clean close was Flycast's.
    EXPECT_EQ(count(r.verb(1200, "close now"), ActKind::CgroupKill), 1);
}

TEST(StageCoreClean, APowerOffDuringTheCloseWaitsForItAndReportsNoSave) {
    Flycast r;
    r.verb(0, "close now");
    Acts a = r.channel(500, "close");   // Session::power()
    EXPECT_EQ(count(a, ActKind::SignalGame), 0);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 0);
    r.core.gameExited(900);
    a = r.core.cgroupEmptied(910);
    for (const Act& x : a) {
        if (x.kind == ActKind::ChannelSend) {
            EXPECT_NE(x.text.compare(0, 6, "closed"), 0) << x.text;
        }
    }
}

TEST(StageCoreClean, ACloseNowBeforeTheSpawnIsTheCleanOne) {
    StageCore c(StageConfig(), flycast());
    c.start(0);
    c.verb(10, parseVerb("close now"), false);
    Acts a = c.gameSpawned(20, 100);
    EXPECT_EQ(count(a, ActKind::SignalGame, SIGTERM), 1);
    EXPECT_EQ(count(a, ActKind::CgroupKill), 0);
}

// ---- A menu over a game that is asked to end (CU-CLOSE58-6): the plane hook holds the game in its swap
// until the menu's socket closes, so the menus end before the request is sent. ----

namespace {

struct Menus : Running {
    explicit Menus(bool retroarch, bool clean) : Running(retroarch, setup(retroarch, clean), true) {
        core.rescueStarted(0, 70);
    }
    static StageSetup setup(bool retroarch, bool clean) {
        StageSetup s = clean ? flycast() : setupFor(retroarch);
        s.rescue = true;
        return s;
    }
    // The CPU Quick Menu opens as thimsy-rescue's core opens it; stuck: over an overlay that holds the game.
    void open(bool stuck) {
        if (stuck) verb(0, "pause");
        verb(10, "rescue-active 1");
        verb(10, "pause rescue");
    }
};

// Both menus' ends and the summon's come before the request; what is `ask` is the request.
void expectMenusEndFirst(const Acts& a, bool overlayToo, ActKind ask, const std::string& askText = "") {
    const int rescue = indexOf(a, ActKind::SignalRescue);
    const int asked = indexOf(a, ask, askText);
    const int show = indexOf(a, ActKind::SetKey, "sys.gammaos.nano.show_overlay");
    const int summon = indexOf(a, ActKind::SetKey, "sys.gammaos.nano.qs_summon");
    ASSERT_GE(rescue, 0);
    ASSERT_GE(asked, 0);
    ASSERT_GE(show, 0);
    ASSERT_GE(summon, 0);
    EXPECT_EQ(count(a, ActKind::SignalRescue, SIGKILL), 1);
    EXPECT_EQ(count(a, ActKind::SignalOverlay, SIGKILL), overlayToo ? 1 : 0);
    EXPECT_EQ(count(a, ActKind::SignalOverlay), overlayToo ? 1 : 0);
    EXPECT_EQ(a[show].value, "0");
    EXPECT_EQ(a[summon].value, "0");
    EXPECT_LT(show, rescue);
    EXPECT_LT(rescue, asked);
    if (overlayToo) {
        EXPECT_LT(show, indexOf(a, ActKind::SignalOverlay));
        EXPECT_LT(indexOf(a, ActKind::SignalOverlay), asked);
    }
    EXPECT_EQ(count(a, ActKind::CgroupKill), 0);
}

}  // namespace

// Power Off and Restart in the CPU Quick Menu, power held for 7 s and an empty battery: Session::power()'s
// `close`. The menu stays up by itself, and RetroArch and Flycast behind it could not read the request.
TEST(StageCoreMenus, APowerActionEndsTheCpuMenuBeforeTheGameIsAsked) {
    for (const bool stuck : {false, true}) {
        SCOPED_TRACE(stuck ? "over a stuck overlay" : "the setting");
        Menus fly(false, true);
        fly.open(stuck);
        expectMenusEndFirst(fly.channel(1000, "close"), stuck, ActKind::SignalGame);
        Menus ra(true, false);
        ra.open(stuck);
        expectMenusEndFirst(ra.channel(1000, "close"), stuck, ActKind::WriteRa, "QUIT");
    }
}

TEST(StageCoreMenus, CloseGameInTheCpuMenuAsksFlycastWithNoMenuLeft) {
    for (const bool stuck : {false, true}) {
        SCOPED_TRACE(stuck ? "over a stuck overlay" : "the setting");
        Menus r(false, true);
        r.open(stuck);
        expectMenusEndFirst(r.verb(1000, "close now"), stuck, ActKind::SignalGame);
        EXPECT_EQ(r.core.ladder().step(), Ladder::Step::Clean);
    }
}

// OA-80: every other program is stopped at once, whatever holds it; the menus go with the launch.
TEST(StageCoreMenus, AKillAtOnceLeavesTheMenusToTheLaunchsEnd) {
    for (const bool retroarch : {false, true}) {
        Menus r(retroarch, false);
        r.open(true);
        Acts a = r.verb(1000, "close now");
        EXPECT_EQ(count(a, ActKind::CgroupKill), 1);
        EXPECT_EQ(count(a, ActKind::SignalOverlay), 0);
        EXPECT_EQ(count(a, ActKind::SignalRescue), 0);
        EXPECT_EQ(count(a, ActKind::SetKey), 1);   // the closing key alone: no menu key is touched
        EXPECT_EQ(count(a, ActKind::SetKey, kKeyGameClosing), 1);
    }
}

// The overlay lets the game go itself before its Close Game and at a shutdown, where it still saves.
TEST(StageCoreMenus, TheOverlaysOwnMenuIsLeftToTheOverlay) {
    for (const char* verb : {"close", "close now", "close keep"}) {
        SCOPED_TRACE(verb);
        Menus r(false, true);
        r.verb(0, "pause");
        Acts a = r.verb(1000, verb);
        EXPECT_EQ(count(a, ActKind::SignalGame, SIGTERM), 1);
        EXPECT_EQ(count(a, ActKind::SignalOverlay), 0);
        EXPECT_EQ(count(a, ActKind::SignalRescue), 0);
        EXPECT_EQ(count(a, ActKind::SetKey), 1);   // the closing key alone: no menu key is touched
        EXPECT_EQ(count(a, ActKind::SetKey, kKeyGameClosing), 1);
    }
}

// The cable pulled, or SIGTERM to the stage, with the Quick Menu open: nobody told the overlay.
TEST(StageCoreMenus, AnOutputUnpluggedUnderTheQuickMenuEndsIt) {
    StageSetup s = setupFor(true);
    s.watchOutput = true;
    for (const bool menu : {false, true}) {
        Running r(true, s, true);
        r.core.outputChanged(0, true);
        if (menu) r.verb(500, "pause");
        r.core.outputChanged(1000, false);
        Acts a = r.core.onTick(3000);
        ASSERT_EQ(count(a, ActKind::WriteRa, "QUIT"), 1);
        EXPECT_EQ(count(a, ActKind::SignalOverlay, SIGKILL), menu ? 1 : 0);
        if (menu) {
            EXPECT_LT(indexOf(a, ActKind::SignalOverlay), indexOf(a, ActKind::WriteRa, "QUIT"));
        }
    }
}

TEST(StageCoreMenus, ASigtermToTheStageUnderTheQuickMenuEndsIt) {
    Flycast r;
    r.verb(0, "pause");
    Acts a = r.core.terminate(100);
    EXPECT_EQ(count(a, ActKind::SignalOverlay, SIGKILL), 1);
    EXPECT_LT(indexOf(a, ActKind::SignalOverlay), indexOf(a, ActKind::SignalGame));
}

// Neither comes back over the game that is ending, and the launch ends as ever.
TEST(StageCoreMenus, TheEndedMenusStayAwayUntilTheLaunchEnds) {
    Menus r(false, true);
    r.open(true);
    r.verb(1000, "close now");
    r.core.gameWork(1000, 0);
    Acts all = r.core.overlayExited(1010);
    for (const Act& x : r.core.rescueExited(1010)) all.push_back(x);
    EXPECT_EQ(count(all, ActKind::SetKey, kKeyRescueActive), 1);
    EXPECT_FALSE(r.core.rescueActive());
    for (Ms t = 1100; t <= 6900; t += 100) {
        for (const Act& x : r.core.onTick(t)) all.push_back(x);
        r.core.gameWork(t, t * 1000);   // it is writing
    }
    EXPECT_EQ(count(all, ActKind::StartOverlay), 0);
    EXPECT_EQ(count(all, ActKind::StartRescue), 0);
    EXPECT_EQ(count(all, ActKind::CgroupKill), 0);
    r.core.gameExited(6950);
    EXPECT_EQ(count(r.core.cgroupEmptied(6960), ActKind::Exit, kExitDone), 1);
}

// A game started from the overlay while Flycast ends: the next game has a CPU Quick Menu again.
TEST(StageCoreMenus, TheNextGameOfASwitchGetsTheCpuMenuBack) {
    Menus r(false, true);
    r.open(false);
    r.verb(1000, "close now");
    r.core.rescueExited(1010);
    EXPECT_EQ(r.reply(1100, "close keep"), "ok");
    r.core.gameExited(1200);
    r.core.cgroupEmptied(1210);
    ASSERT_EQ(r.core.state(), StageCore::GameState::Between);
    LaunchInfo next;
    next.definition = "ppsspp";
    next.kind = "standalone";
    EXPECT_EQ(count(r.core.nextGame(1300, next, 0), ActKind::StartRescue), 1);
}

// The Quick Menu opened just as the hook refuses the move: the game must still read the request to end.
TEST(StageCoreMenus, AMoveThatFailsUnderTheQuickMenuEndsIt) {
    Moved m("HDMI-A-1");
    m.unpark(1000, "unpark - 0");
    m.r.verb(1050, "pause menu");
    Acts a = m.r.verb(1100, "lease refused");
    ASSERT_EQ(count(a, ActKind::SignalGame, SIGTERM), 1);
    ASSERT_EQ(count(a, ActKind::SignalOverlay, SIGKILL), 1);
    EXPECT_LT(indexOf(a, ActKind::SignalOverlay), indexOf(a, ActKind::SignalGame));
}

// The Quick Menu opened while the game saves: Nano holds no game whose key says that it is closing.
TEST(StageCoreMenus, NanoIsToldBeforeAProgramThatIsWaitedForIsAsked) {
    for (const char* verb : {"close", "close now", "close keep"}) {
        SCOPED_TRACE(verb);
        Flycast r;
        Acts a = r.verb(0, verb);
        const int told = indexOf(a, ActKind::SetKey, kKeyGameClosing);
        ASSERT_GE(told, 0);
        EXPECT_EQ(a[told].value, "1");
        EXPECT_LT(told, indexOf(a, ActKind::SignalGame));
    }
}

// Left at 1, the next game would run on under every menu.
TEST(StageCoreMenus, TheClosingKeyGoesOnceASwitchsOldGameIsGone) {
    Running r(false);
    EXPECT_EQ(lastValue(r.verb(0, "close keep"), kKeyGameClosing), "1");
    r.core.gameExited(100);
    const Acts a = r.core.cgroupEmptied(110);
    ASSERT_EQ(r.core.state(), StageCore::GameState::Between);
    EXPECT_EQ(lastValue(a, kKeyGameClosing), "");
}

// A kept game closed behind another: the key is the front game's, which goes on being held.
TEST(StageCoreMenus, AParkedGamesCloseLeavesTheClosingKeyAlone) {
    Flycast r;
    r.core.verb(0, parseVerb("park"), false);
    r.core.cgroupFrozen(10, true);
    ASSERT_TRUE(r.core.parked());
    r.core.overlayExited(20);
    Acts all = r.channel(100, "close");
    EXPECT_EQ(count(all, ActKind::SignalGame, SIGTERM), 1);
    for (const Act& x : r.core.gameExited(200)) all.push_back(x);
    for (const Act& x : r.core.cgroupEmptied(210)) all.push_back(x);
    EXPECT_EQ(count(all, ActKind::Exit, kExitDone), 1);
    EXPECT_EQ(count(all, ActKind::SetKey, kKeyGameClosing), 0);
}

// The CPU Quick Menu holds the game by being shown, so one opened after the request ends as one that was
// open before it; the Quick Menu, which does not hold it, is what the next press opens.
TEST(StageCoreMenus, ACpuMenuOpenedOverAGameThatIsEndingIsEnded) {
    Menus r(false, true);
    r.verb(0, "close now");
    Acts a = r.verb(500, "rescue-active 1");
    EXPECT_EQ(count(a, ActKind::SignalRescue, SIGKILL), 1);
    EXPECT_EQ(count(a, ActKind::SignalOverlay), 0);
    a = r.core.rescueExited(510);
    ASSERT_EQ(count(a, ActKind::SetKey, kKeyRescueSvc), 1);
    EXPECT_EQ(a[indexOf(a, ActKind::SetKey, kKeyRescueSvc)].value, "stopped");
    EXPECT_FALSE(r.core.rescueActive());
    Menus open(false, true);   // no close: the menu stays
    EXPECT_EQ(count(open.verb(500, "rescue-active 1"), ActKind::SignalRescue), 0);
}
