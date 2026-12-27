// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include <errno.h>
#include <signal.h>

#include "core/Protocol.h"
#include "gtest/gtest.h"

using namespace thimsy::stage;

TEST(Protocol, EveryStageSockVerbParses) {
    EXPECT_EQ(parseVerb("pause").kind, VerbKind::Pause);
    EXPECT_EQ(parseVerb("pause").reason, static_cast<unsigned>(kReasonMenu));
    EXPECT_EQ(parseVerb("pause menu").reason, static_cast<unsigned>(kReasonMenu));
    EXPECT_EQ(parseVerb("pause clock").reason, static_cast<unsigned>(kReasonClock));
    EXPECT_EQ(parseVerb("resume").kind, VerbKind::Resume);
    EXPECT_EQ(parseVerb("resume clock").reason, static_cast<unsigned>(kReasonClock));
    EXPECT_EQ(parseVerb("pause rescue").reason, static_cast<unsigned>(kReasonRescue));
    EXPECT_EQ(parseVerb("resume rescue").reason, static_cast<unsigned>(kReasonRescue));
    EXPECT_EQ(parseVerb("resume rescue").kind, VerbKind::Resume);
    EXPECT_EQ(parseVerb("close").kind, VerbKind::Close);
    EXPECT_EQ(parseVerb("close now").kind, VerbKind::CloseNow);
    EXPECT_EQ(parseVerb("close keep").kind, VerbKind::CloseKeep);
    EXPECT_EQ(parseChannel("next").kind, ChanKind::Verb);
    EXPECT_EQ(parseChannel("next").verb.kind, VerbKind::Next);
    EXPECT_EQ(parseVerb("next").kind, VerbKind::Invalid);
    EXPECT_EQ(parseVerb("heartbeat").kind, VerbKind::Heartbeat);
    EXPECT_EQ(parseVerb("heartbeat off").kind, VerbKind::HeartbeatOff);
    EXPECT_EQ(parseVerb("overlay-reset").kind, VerbKind::OverlayReset);
    EXPECT_EQ(parseVerb("card-free").kind, VerbKind::CardFree);
    EXPECT_EQ(parseVerb("card-free now").kind, VerbKind::Invalid);
    EXPECT_NE(parseChannel("card-free").kind, ChanKind::Verb);
    EXPECT_EQ(parseVerb("rescue-active 1").kind, VerbKind::RescueActive);
    EXPECT_EQ(parseVerb("rescue-active 1").arg, "1");
    EXPECT_EQ(parseVerb("rescue-active 0\n").arg, "0");
    EXPECT_EQ(parseVerb("rescue-active yes").kind, VerbKind::Invalid);
    EXPECT_EQ(parseVerb("status").kind, VerbKind::Status);
    Verb ra = parseVerb("ra SAVE_STATE");
    EXPECT_EQ(ra.kind, VerbKind::Ra);
    EXPECT_EQ(ra.arg, "SAVE_STATE");
    Verb p = parseVerb("path none static binary");
    EXPECT_EQ(p.kind, VerbKind::Path);
    EXPECT_EQ(p.arg, "none");
    EXPECT_EQ(p.why, "static binary");
    EXPECT_EQ(parseVerb("path a").why, "");
}

TEST(Protocol, GamePauseMessagesAreVerbs) {
    // nano/platform/linux/GamePause.cpp sends exactly these.
    for (const char* m : {"pause", "resume", "close now"}) {
        EXPECT_NE(parseVerb(m).kind, VerbKind::Invalid) << m;
    }
}

TEST(Protocol, TrailingNewlineAndSpacesAreIgnored) {
    EXPECT_EQ(parseVerb("close now\n").kind, VerbKind::CloseNow);
    EXPECT_EQ(parseVerb("  status \r\n").kind, VerbKind::Status);
}

TEST(Protocol, BadVerbsAreRefusedWithAReason) {
    EXPECT_EQ(parseVerb("").kind, VerbKind::Invalid);
    EXPECT_EQ(parseVerb("pause dinner").kind, VerbKind::Invalid);
    EXPECT_EQ(parseVerb("close later").kind, VerbKind::Invalid);
    EXPECT_EQ(parseVerb("path e").kind, VerbKind::Invalid);
    EXPECT_EQ(parseVerb("heartbeat on").kind, VerbKind::Invalid);
    EXPECT_EQ(parseVerb("ra quit").kind, VerbKind::Invalid);          // lower case is not a command
    EXPECT_EQ(parseVerb("ra QUIT\nSAVE_STATE").kind, VerbKind::Invalid);   // no second command
    EXPECT_EQ(parseVerb("launch").kind, VerbKind::Invalid);
    EXPECT_FALSE(parseVerb("launch").arg.empty());
}

TEST(Protocol, FreezeAndThawComeOnlyFromTheChannel) {
    EXPECT_EQ(parseVerb("freeze sleep").kind, VerbKind::Invalid);
    EXPECT_EQ(parseVerb("thaw sleep").kind, VerbKind::Invalid);
    ChanMsg f = parseChannel("freeze sleep");
    ASSERT_EQ(f.kind, ChanKind::Verb);
    EXPECT_EQ(f.verb.kind, VerbKind::FreezeSleep);
    ChanMsg t = parseChannel("thaw sleep");
    ASSERT_EQ(t.kind, ChanKind::Verb);
    EXPECT_EQ(t.verb.kind, VerbKind::ThawSleep);
}

TEST(Protocol, RaCommands) {
    EXPECT_TRUE(validRaCommand("QUIT"));
    EXPECT_TRUE(validRaCommand("PAUSE_TOGGLE"));
    EXPECT_TRUE(validRaCommand("SET_SHADER /storage/x.glslp"));
    EXPECT_FALSE(validRaCommand(""));
    EXPECT_FALSE(validRaCommand("Quit"));
    EXPECT_FALSE(validRaCommand(std::string(97, 'A')));
}

TEST(Protocol, ChannelMessagesFromTheSession) {
    ChanMsg s = parseChannel("spawned 1234");
    EXPECT_EQ(s.kind, ChanKind::Spawned);
    EXPECT_EQ(s.pid, 1234);
    EXPECT_EQ(parseChannel("spawned 0").kind, ChanKind::Invalid);
    EXPECT_EQ(parseChannel("spawned x").kind, ChanKind::Invalid);
    ChanMsg f = parseChannel("spawn-failed no such definition");
    EXPECT_EQ(f.kind, ChanKind::SpawnFailed);
    EXPECT_EQ(f.text, "no such definition");
    ChanMsg e = parseChannel("exited 1234 code 0");
    EXPECT_EQ(e.kind, ChanKind::Exited);
    EXPECT_EQ(e.pid, 1234);
    EXPECT_FALSE(e.signaled);
    EXPECT_EQ(e.code, 0);
    ChanMsg k = parseChannel("exited 1234 signal 9");
    EXPECT_TRUE(k.signaled);
    EXPECT_EQ(k.code, 9);
    EXPECT_EQ(parseChannel("exited 1234 stopped 9").kind, ChanKind::Invalid);
    ChanMsg c = parseChannel("close now");
    ASSERT_EQ(c.kind, ChanKind::Verb);
    EXPECT_EQ(c.verb.kind, VerbKind::CloseNow);
    EXPECT_EQ(parseChannel("pause").kind, ChanKind::Invalid);   // the session does not pause
}

TEST(Protocol, ClosedMessage) {
    EXPECT_EQ(closedMessage("graceful", false), "closed graceful");
    EXPECT_EQ(closedMessage("term", false), "closed term");
    EXPECT_EQ(closedMessage("killed", false), "closed killed");
    EXPECT_EQ(closedMessage("now", false), "");
    EXPECT_EQ(closedMessage("", false), "");
    EXPECT_EQ(closedMessage("graceful", true), "closed graceful saved");
    EXPECT_EQ(closedMessage("term", true), "closed term saved");
    EXPECT_EQ(closedMessage("now", true), "");
}

// Only the session knows that the machine goes off: the overlay and padd cannot ask for a state.
TEST(Protocol, CloseSaveComesOnlyFromTheChannel) {
    ChanMsg m = parseChannel("close save");
    EXPECT_EQ(m.kind, ChanKind::Verb);
    EXPECT_EQ(m.verb.kind, VerbKind::CloseSave);
    EXPECT_EQ(parseVerb("close save").kind, VerbKind::Invalid);
    EXPECT_EQ(parseChannel("close saved").kind, ChanKind::Invalid);
}

TEST(Protocol, SpawnMessageNamesItsFds) {
    EXPECT_EQ(spawnMessage(true, true, true), "spawn stdin stdout stderr");
    EXPECT_EQ(spawnMessage(false, false, true), "spawn stderr");
}

TEST(Protocol, ReasonsText) {
    EXPECT_EQ(reasonsText(0), "none");
    EXPECT_EQ(reasonsText(kReasonMenu), "menu");
    EXPECT_EQ(reasonsText(kReasonMenu | kReasonClock | kReasonSleep), "menu,clock,sleep");
    EXPECT_EQ(reasonsText(kReasonMenu | kReasonRescue), "menu,rescue");
}

// Keep Running (parity item 19): park and lease from stage.sock, unpark from the session only.
TEST(Protocol, ParkLeaseAndUnpark) {
    EXPECT_EQ(parseVerb("park").kind, VerbKind::Park);
    EXPECT_EQ(parseVerb("park\n").kind, VerbKind::Park);
    EXPECT_EQ(parseVerb("lease").kind, VerbKind::Lease);
    EXPECT_EQ(parseVerb("park now").kind, VerbKind::Invalid);
    EXPECT_EQ(parseVerb("lease 9").kind, VerbKind::Invalid);
    EXPECT_EQ(parseVerb("unpark").kind, VerbKind::Invalid);   // the session's only
    ChanMsg m = parseChannel("unpark");
    EXPECT_EQ(m.kind, ChanKind::Verb);
    EXPECT_EQ(m.verb.kind, VerbKind::Unpark);
    EXPECT_EQ(parseChannel("park").kind, ChanKind::Invalid);   // only the overlay parks
    EXPECT_EQ(m.verb.arg, "");   // the screen the game was on
    EXPECT_EQ(parseChannel("unpark x").kind, ChanKind::Invalid);
    m = parseChannel("unpark HDMI-A-1 0");
    EXPECT_EQ(m.verb.kind, VerbKind::Unpark);
    EXPECT_EQ(m.verb.arg, "HDMI-A-1");
    EXPECT_EQ(m.verb.rotation, 0);
    m = parseChannel("unpark - 270");   // the built-in screen
    EXPECT_EQ(m.verb.arg, "-");
    EXPECT_EQ(m.verb.rotation, 270);
    EXPECT_EQ(parseChannel("unpark - 45").kind, ChanKind::Invalid);
    EXPECT_EQ(parseChannel("unpark ../x 0").kind, ChanKind::Invalid);   // never a path
    EXPECT_EQ(parseVerb("lease").arg, "");
    EXPECT_EQ(parseVerb("lease shown").arg, "shown");
    EXPECT_EQ(parseVerb("lease refused\n").arg, "refused");
    EXPECT_EQ(parseVerb("lease x").kind, VerbKind::Invalid);
    EXPECT_EQ(parseChannel("lease shown").kind, ChanKind::Invalid);
    EXPECT_STREQ(toString(VerbKind::Park), "park");
    EXPECT_STREQ(toString(VerbKind::Lease), "lease");
    EXPECT_STREQ(toString(VerbKind::Unpark), "unpark");
    EXPECT_EQ(reasonsText(kReasonPark | kReasonSleep), "sleep,park");
}

// ROOT-ORDERS-1: the game is another user than the stage, so its signals go through the session.
TEST(Protocol, AGamesSignalGoesThroughTheSessionWhenTheStageMayNotSendIt) {
    for (int sig : {SIGTERM, SIGCONT, SIGKILL}) {
        EXPECT_EQ(routeSignal(0, sig, true), SignalRoute::Done);       // the stage's own kill worked
        EXPECT_EQ(routeSignal(ESRCH, sig, true), SignalRoute::Done);   // the game has gone
        EXPECT_EQ(routeSignal(EPERM, sig, true), SignalRoute::AskSession);
    }
    // The session is gone too: a close still ends the game, a thaw's SIGCONT has nothing to undo.
    EXPECT_EQ(routeSignal(EPERM, SIGTERM, false), SignalRoute::KillCgroup);
    EXPECT_EQ(routeSignal(EPERM, SIGKILL, false), SignalRoute::KillCgroup);
    EXPECT_EQ(routeSignal(EPERM, SIGCONT, false), SignalRoute::GiveUp);
    EXPECT_EQ(routeSignal(EPERM, SIGSTOP, true), SignalRoute::GiveUp);   // no message for it
}

TEST(Protocol, SignalMessages) {
    EXPECT_EQ(signalMessage(SIGTERM), "signal term");
    EXPECT_EQ(signalMessage(SIGCONT), "signal cont");
    EXPECT_EQ(signalMessage(SIGKILL), "signal kill");
    EXPECT_EQ(signalMessage(SIGSTOP), "");
    EXPECT_EQ(signalMessage(0), "");
}

TEST(Protocol, WhoIsOnStageSock) {
    EXPECT_EQ(classifyPeer(1000, 1000), PeerClass::Trusted);
    EXPECT_EQ(classifyPeer(0, 1000), PeerClass::Trusted);
    EXPECT_EQ(classifyPeer(1001, 1000), PeerClass::Launch);    // a game
    EXPECT_EQ(classifyPeer(1002, 1000), PeerClass::Launch);    // an app
    EXPECT_EQ(classifyPeer(1003, 1000), PeerClass::Refused);
    EXPECT_EQ(classifyPeer(65534, 1000), PeerClass::Refused);
}

TEST(Protocol, ALaunchedProgramMayOnlyAskForItsLease) {
    // Its lease, and whether its picture is on the screen that lease is of.
    for (const char* verb : {"lease", "lease shown", "lease refused"}) {
        EXPECT_EQ(parseVerb(verb).kind, VerbKind::Lease) << verb;
        EXPECT_TRUE(launchMaySend(parseVerb(verb).kind)) << verb;
    }
    for (const char* verb : {"lease shown now", "close", "close now", "close keep", "pause", "resume", "ra QUIT", "heartbeat",
                             "heartbeat off", "overlay-reset", "rescue-active 1", "path a", "status", "park", "x"}) {
        EXPECT_FALSE(launchMaySend(parseVerb(verb).kind)) << verb;
    }
}
