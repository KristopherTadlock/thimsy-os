// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-stage's core end to end, with a fake clock (overlay.md section 11, O1's unit tests).
#include <signal.h>

#include <string>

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

// A stage at t=0 whose overlay runs as pid 50 and whose game runs as pid 100.
struct Running {
    explicit Running(bool retroarch, StageSetup setup = StageSetup(), bool useSetup = false)
        : core(StageConfig(), useSetup ? setup : setupFor(retroarch)) {
        core.start(0);
        core.overlayStarted(0, 50);
        core.gameSpawned(0, 100);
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
    EXPECT_EQ(count(a, ActKind::SpawnGame), 1);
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

TEST(StageCore, ARefusedVerbIsAnswered) {
    Running r(false);
    EXPECT_EQ(r.reply(0, "dance").compare(0, 6, "error "), 0);
}
