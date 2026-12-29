// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include <string>
#include <vector>

#include "core/Requests.h"
#include "gtest/gtest.h"
#include "thimsy/padd_protocol.h"

using namespace thimsy::session;

TEST(Requests, PlainAndNumbered) {
    Request r;
    ASSERT_TRUE(parseRequest("sleep", &r));
    EXPECT_EQ(r.verb, Verb::Sleep);
    EXPECT_EQ(r.seq, "");
    ASSERT_TRUE(parseRequest("17:eject:9602-C755", &r));
    EXPECT_EQ(r.verb, Verb::Eject);
    EXPECT_EQ(r.seq, "17");
    EXPECT_EQ(r.arg, "9602-C755");
    ASSERT_TRUE(parseRequest("3:quit-game\n", &r));
    EXPECT_EQ(r.verb, Verb::QuitGame);
    ASSERT_TRUE(parseRequest("brightness:40", &r));
    EXPECT_EQ(r.arg, "40");
    ASSERT_TRUE(parseRequest("9:restart-nano", &r));
    EXPECT_EQ(r.verb, Verb::RestartNano);
    ASSERT_TRUE(parseRequest("scrape", &r));
    ASSERT_TRUE(parseRequest("poweroff", &r));
    ASSERT_TRUE(parseRequest("reboot", &r));
    ASSERT_TRUE(parseRequest("21:take-ownership:0b1c2d3e-0000-4000-8000-00000000abcd", &r));
    EXPECT_EQ(r.verb, Verb::TakeOwnership);
    EXPECT_EQ(r.seq, "21");
    EXPECT_EQ(r.arg, "0b1c2d3e-0000-4000-8000-00000000abcd");
    EXPECT_STREQ(toString(r.verb), "take-ownership");
    ASSERT_TRUE(parseRequest("22:keep-read-only:0b1c2d3e-0000-4000-8000-00000000abcd", &r));
    EXPECT_EQ(r.verb, Verb::KeepReadOnly);
    EXPECT_EQ(r.arg, "0b1c2d3e-0000-4000-8000-00000000abcd");
    EXPECT_STREQ(toString(r.verb), "keep-read-only");
    ASSERT_TRUE(parseRequest("23:volume:45", &r));
    EXPECT_EQ(r.verb, Verb::Volume);
    EXPECT_EQ(r.arg, "45");
    EXPECT_STREQ(toString(r.verb), "volume");
    ASSERT_TRUE(parseRequest("volume:0", &r));
    ASSERT_TRUE(parseRequest("volume:100", &r));
}

TEST(Requests, RefusesBadOnes) {
    Request r;
    std::string err;
    EXPECT_FALSE(parseRequest("dance", &r, &err));
    EXPECT_NE(err.find("unknown"), std::string::npos);
    EXPECT_FALSE(parseRequest("eject", &r, &err));
    EXPECT_FALSE(parseRequest("eject:", &r, &err));
    EXPECT_FALSE(parseRequest("sleep:now", &r, &err));
    EXPECT_FALSE(parseRequest("brightness:101", &r, &err));
    EXPECT_FALSE(parseRequest("brightness:-1", &r, &err));
    EXPECT_FALSE(parseRequest("volume", &r, &err));
    EXPECT_FALSE(parseRequest("volume:101", &r, &err));
    EXPECT_FALSE(parseRequest("volume:-5", &r, &err));
    EXPECT_FALSE(parseRequest("volume:loud", &r, &err));
    EXPECT_FALSE(parseRequest("eject:../../etc", &r, &err));
    EXPECT_FALSE(parseRequest("take-ownership", &r, &err));
    EXPECT_FALSE(parseRequest("take-ownership:", &r, &err));
    EXPECT_FALSE(parseRequest("take-ownership:../../etc", &r, &err));
    EXPECT_FALSE(parseRequest("take-ownership:a b", &r, &err));
    EXPECT_FALSE(parseRequest("keep-read-only", &r, &err));
    EXPECT_FALSE(parseRequest("keep-read-only:../x", &r, &err));
    EXPECT_FALSE(parseRequest("", &r, &err));
}

TEST(Requests, Powerctl) {
    Request r;
    ASSERT_TRUE(parsePowerctl("shutdown", &r));
    EXPECT_EQ(r.verb, Verb::PowerOff);
    ASSERT_TRUE(parsePowerctl("shutdown,userrequested", &r));
    EXPECT_EQ(r.verb, Verb::PowerOff);
    ASSERT_TRUE(parsePowerctl("reboot,recovery", &r));
    EXPECT_EQ(r.verb, Verb::Reboot);
    EXPECT_FALSE(parsePowerctl("sleep", &r));
}

TEST(Requests, DoneValues) {
    Request r;
    ASSERT_TRUE(parseRequest("17:eject:9602-C755", &r));
    EXPECT_EQ(doneValue(r, "ok"), "17:ok");
    ASSERT_TRUE(parseRequest("quit-game", &r));
    EXPECT_EQ(doneValue(r, "error:no game"), "quit-game:error:no game");
    EXPECT_EQ(doneValue(r, std::string(200, 'x')).size(), 91u);
}

TEST(Requests, ARepeatedSequenceNumberIsDropped) {
    RequestFilter f;
    Request a, b, c;
    ASSERT_TRUE(parseRequest("5:sleep", &a));
    ASSERT_TRUE(parseRequest("6:sleep", &b));
    ASSERT_TRUE(parseRequest("sleep", &c));
    EXPECT_TRUE(f.accept(a));
    EXPECT_FALSE(f.accept(a));
    EXPECT_TRUE(f.accept(b));
    EXPECT_TRUE(f.accept(c));
    EXPECT_TRUE(f.accept(c));
}

// Nano numbers a request from the key's value (ControlKeys.cpp nextRequest): after an unnumbered
// request, padd's pad-shell, quit-game or dock-wake, its next one is 1 again. That 1 is a new
// request, also when the last numbered one handled was a 1.
TEST(Requests, ANumberedRequestAfterAnUnnumberedOneIsNew) {
    VerbTable modules;
    ASSERT_TRUE(modules.add("pad-shell", 0));
    ASSERT_TRUE(modules.add("dock-wake", 1));
    ASSERT_TRUE(modules.add("launch", 2));
    for (const char* unnumbered : {"pad-shell", "quit-game", "dock-wake"}) {
        RequestFilter f;
        Request first, between, next;
        ASSERT_TRUE(parseRequest("1:sleep", &first, nullptr, &modules));
        ASSERT_TRUE(parseRequest(unnumbered, &between, nullptr, &modules)) << unnumbered;
        ASSERT_TRUE(parseRequest("1:launch", &next, nullptr, &modules));
        EXPECT_TRUE(f.accept(first));
        EXPECT_FALSE(f.accept(first));   // the same write seen twice
        EXPECT_TRUE(f.accept(between));
        EXPECT_TRUE(f.accept(next)) << "after " << unnumbered;
        EXPECT_FALSE(f.accept(next));    // and that one seen twice is still one request
        // The very same text as before the unnumbered one, too.
        EXPECT_TRUE(f.accept(between));
        EXPECT_TRUE(f.accept(first)) << "after " << unnumbered;
        EXPECT_FALSE(f.accept(first));
    }
}

// The same for a value that is no request (the session forgets at a value that does not parse and
// at an empty key): Nano's next number is 1 again.
TEST(Requests, ANumberedRequestAfterAForgottenOneIsNew) {
    RequestFilter f;
    Request a;
    ASSERT_TRUE(parseRequest("1:sleep", &a));
    EXPECT_TRUE(f.accept(a));
    EXPECT_FALSE(f.accept(a));
    f.forget();
    EXPECT_TRUE(f.accept(a));
    EXPECT_FALSE(f.accept(a));
}

// An unnumbered request the session never read (Nano's write came before the session woke) leaves
// the same number on another request: it is not a repeat.
TEST(Requests, TheSameNumberOnAnotherRequestIsNew) {
    VerbTable modules;
    ASSERT_TRUE(modules.add("perf:", 0));
    ASSERT_TRUE(modules.add("launch", 1));
    RequestFilter f;
    Request sleep, launch, ejectA, ejectB, perfMax, perfAuto;
    ASSERT_TRUE(parseRequest("1:sleep", &sleep, nullptr, &modules));
    ASSERT_TRUE(parseRequest("1:launch", &launch, nullptr, &modules));
    ASSERT_TRUE(parseRequest("1:eject:AAAA-0001", &ejectA, nullptr, &modules));
    ASSERT_TRUE(parseRequest("1:eject:BBBB-0002", &ejectB, nullptr, &modules));
    ASSERT_TRUE(parseRequest("1:perf:max", &perfMax, nullptr, &modules));
    ASSERT_TRUE(parseRequest("1:perf:auto", &perfAuto, nullptr, &modules));
    EXPECT_TRUE(f.accept(sleep));
    EXPECT_TRUE(f.accept(launch));
    EXPECT_FALSE(f.accept(launch));
    EXPECT_TRUE(f.accept(ejectA));
    EXPECT_TRUE(f.accept(ejectB));
    EXPECT_FALSE(f.accept(ejectB));
    EXPECT_TRUE(f.accept(perfMax));
    EXPECT_TRUE(f.accept(perfAuto));
    EXPECT_FALSE(f.accept(perfAuto));
}

// OA-27: the game pid Nano wrote is signalled only when it is the games' user's and none of the
// session, padd and Nano.
TEST(Requests, GamePidOwnerCheck) {
    const std::vector<uid_t> launches = {1001, 1002};   // game and app (ROOT-ORDERS-1)
    EXPECT_TRUE(gamePidAllowed(500, 1001, launches, 10, 20, 30));
    EXPECT_TRUE(gamePidAllowed(500, 1002, launches, 10, 20, 30));
    EXPECT_FALSE(gamePidAllowed(500, 1000, launches, 10, 20, 30));   // Nano's own process
    EXPECT_FALSE(gamePidAllowed(500, 1003, launches, 10, 20, 30));
    EXPECT_FALSE(gamePidAllowed(500, 0, launches, 10, 20, 30));      // a root process
    EXPECT_FALSE(gamePidAllowed(500, 1001, {}, 10, 20, 30));
    EXPECT_FALSE(gamePidAllowed(1, 1001, launches, 10, 20, 30));
    EXPECT_FALSE(gamePidAllowed(0, 1001, launches, 10, 20, 30));
    EXPECT_FALSE(gamePidAllowed(10, 1001, launches, 10, 20, 30));   // the session
    EXPECT_FALSE(gamePidAllowed(20, 1001, launches, 10, 20, 30));   // padd
    EXPECT_FALSE(gamePidAllowed(30, 1001, launches, 10, 20, 30));   // Nano
    EXPECT_TRUE(gamePidAllowed(20, 1001, launches, 10, 0, 0));      // no padd or Nano known
}

TEST(Requests, TheLaunchModulesNextVerb) {
    // Parity item 4: the Launch module claims "next" beside "launch" (Nano's overlay asks for the next
    // game of the running launch, with the shared sequence number, and waits for its answer).
    VerbTable modules;
    ASSERT_TRUE(modules.add("launch", 3));
    ASSERT_TRUE(modules.add("next", 3));
    Request r;
    ASSERT_TRUE(parseRequest("41:next", &r, nullptr, &modules));
    EXPECT_EQ(r.verb, Verb::Module);
    EXPECT_EQ(r.name, "next");
    EXPECT_EQ(r.module, 3);
    EXPECT_EQ(r.seq, "41");
    EXPECT_EQ(r.arg, "");
    EXPECT_EQ(doneValue(r, "ok"), "41:ok");
    EXPECT_EQ(doneValue(r, "error:not between games"), "41:error:not between games");
    // An argument reaches the module, which refuses it ("next takes no argument").
    ASSERT_TRUE(parseRequest("42:next:x", &r, nullptr, &modules));
    EXPECT_EQ(r.name, "next");
    EXPECT_EQ(r.arg, "x");
    // Not a prefix of another word.
    std::string err;
    EXPECT_FALSE(parseRequest("43:nextgame", &r, &err, &modules));
    // The same number on next after launch is another request.
    RequestFilter f;
    Request launch, next;
    ASSERT_TRUE(parseRequest("44:launch", &launch, nullptr, &modules));
    ASSERT_TRUE(parseRequest("44:next", &next, nullptr, &modules));
    EXPECT_TRUE(f.accept(launch));
    EXPECT_TRUE(f.accept(next));
}

// Several requests in the key: Nano wrote them while the session was away from it (a wake, a mount).
TEST(Requests, SeveralWaitingRequestsAreTakenInOrderAndOnce) {
    using Lines = std::vector<std::string>;
    const std::string waking = "14:wake\n15:perf:stock\n16:launch";
    EXPECT_EQ(newRequests(waking, "13:sleep"), (Lines{"14:wake", "15:perf:stock", "16:launch"}));
    EXPECT_EQ(takenValue(waking), "16");
    EXPECT_EQ(newRequests(waking, lastRequest(waking)), Lines());   // the same write seen twice
    // Nano had not seen yet that 14 and 15 were read.
    EXPECT_EQ(newRequests(waking, "15:perf:stock"), (Lines{"16:launch"}));
    // Nor that 15 was, which a newer one has replaced since.
    EXPECT_EQ(newRequests("14:wake\n16:perf:max", "15:perf:stock"), (Lines{"16:perf:max"}));
    // After an unnumbered request, read or not, the numbers begin again.
    EXPECT_EQ(newRequests("1:perf:max\n2:launch", "pad-shell"), (Lines{"1:perf:max", "2:launch"}));
    EXPECT_EQ(newRequests("1:perf:max\n2:launch", "16:launch"), (Lines{"1:perf:max", "2:launch"}));
}

// Power pressed again while the session still stops Wi-Fi for the sleep: Nano's home is awake.
TEST(Requests, AWakeAskedDuringTheSleepsStepsIsSeen) {
    EXPECT_TRUE(wakeWaits("14:wake", "13:sleep"));
    EXPECT_TRUE(wakeWaits("14:wake\n15:perf:stock", "13:sleep"));
    EXPECT_FALSE(wakeWaits("13:sleep", "13:sleep"));
    EXPECT_FALSE(wakeWaits("14:volume:40", "13:sleep"));
    // The wake of the last sleep, read then: the Power key's own sleep leaves the key as it is.
    EXPECT_FALSE(wakeWaits("14:wake", "14:wake"));
    EXPECT_FALSE(wakeWaits("14:wake\n15:perf:stock", "15:perf:stock"));
    EXPECT_FALSE(wakeWaits("", ""));
}

// padd's key: what was read stays in it, in front of what is new (padd_protocol.h's paddRequestValue).
TEST(Requests, PaddsLinesAreTakenOnce) {
    using Lines = std::vector<std::string>;
    namespace pp = thimsy::padd;
    const std::string two = pp::paddRequestValue(pp::paddRequestValue("", "pad-shell"), "quit-game");
    EXPECT_EQ(newRequests(two, ""), (Lines{"1:pad-shell", "2:quit-game"}));
    EXPECT_EQ(newRequests(pp::paddRequestValue(two, "wake"), lastRequest(two)), (Lines{"3:wake"}));
}

// One request in the key is RequestFilter's to judge, as ever.
TEST(Requests, ASingleRequestIsGivenAsItIs) {
    using Lines = std::vector<std::string>;
    EXPECT_EQ(newRequests("5:sleep", "5:sleep"), (Lines{"5:sleep"}));
    EXPECT_EQ(newRequests("3:quit-game\n", "5:sleep"), (Lines{"3:quit-game"}));
    EXPECT_EQ(newRequests("", "5:sleep"), Lines());
    EXPECT_EQ(takenValue("5:sleep"), "5");
    EXPECT_EQ(takenValue("quit-game"), "0");
    EXPECT_EQ(takenValue("brightness:40"), "0");
    EXPECT_EQ(takenValue(""), "0");
}
