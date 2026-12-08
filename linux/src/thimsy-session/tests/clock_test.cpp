// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Clock module (modules/Clock.h) on the fake clocks (--fake-hw: files under the root): set-time
// sets the system clock and the RTC and refuses bad times; sync-time runs "D40time sync" and is
// answered when it ends, every waiting request at once, with the RTC written after a good sync;
// Set via Internet starts and stops the daemon one run at a time, the newest switch winning; the
// RTC is written at stop while NTP is on.
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "modules/Clock.h"
#include "session_sys_fake.h"

using namespace sessionsys_test;

namespace {

constexpr int64_t kNoonMs = 1767268800000LL;   // 2026-01-01 12:00:00 UTC

std::vector<std::string> scripts(const FakeServices& s) {
    std::vector<std::string> out;
    for (const SpawnSpec& sp : s.spawned) {
        std::string a = sp.argv.empty() ? std::string() : sp.argv[0];
        const size_t slash = a.rfind('/');
        if (slash != std::string::npos) a = a.substr(slash + 1);
        for (size_t i = 1; i < sp.argv.size(); ++i) a += " " + sp.argv[i];
        out.push_back(a);
    }
    return out;
}

}  // namespace

TEST(ClockRules, EpochMs) {
    int64_t v = 0;
    EXPECT_TRUE(systime::parseEpochMs("1767268800000", &v));
    EXPECT_EQ(v, kNoonMs);
    EXPECT_FALSE(systime::parseEpochMs("", &v));
    EXPECT_FALSE(systime::parseEpochMs("-1", &v));
    EXPECT_FALSE(systime::parseEpochMs("17672688000x0", &v));
    EXPECT_FALSE(systime::parseEpochMs("1000", &v));               // 1970: before the RTC's range
    EXPECT_FALSE(systime::parseEpochMs("4102444800000", &v));      // 2100
    EXPECT_TRUE(systime::parseEpochMs("946684800000", &v));        // 2000-01-01, the first
    EXPECT_FALSE(systime::parseEpochMs("1234567890123456", &v));   // too long
    EXPECT_EQ(systime::utcText(kNoonMs / 1000), "2026-01-01 12:00:00");
    EXPECT_EQ(systime::utcText(0), "1970-01-01 00:00:00");
}

TEST(Clock, SetTimeSetsTheSystemClockAndTheRtc) {
    Rig rig;
    rig.start(makeClockModule());
    ASSERT_TRUE(rig.running("Clock"));
    EXPECT_EQ(rig.ask("3:set-time:1767268800000"), "ok");
    EXPECT_EQ(rig.svc.read("/run/fake-hw/clock"), "1767268800000\n");
    EXPECT_EQ(rig.svc.read("/run/fake-hw/rtc"), "2026-01-01 12:00:00\n");
    EXPECT_TRUE(rig.svc.logged("clock set to 2026-01-01 12:00:00 UTC"));
    EXPECT_TRUE(rig.svc.spawned.empty());
}

TEST(Clock, SetTimeRefusesBadTimes) {
    Rig rig;
    rig.start(makeClockModule());
    EXPECT_EQ(rig.ask("set-time:yesterday"), "error:bad time 'yesterday'");
    EXPECT_EQ(rig.ask("set-time:"), "error:bad time ''");
    EXPECT_EQ(rig.ask("set-time:99"), "error:bad time '99'");
    EXPECT_FALSE(rig.svc.exists("/run/fake-hw/clock"));
    EXPECT_FALSE(rig.svc.exists("/run/fake-hw/rtc"));
}

TEST(Clock, SyncTimeAnswersWhenD40timeEnds) {
    Rig rig;
    rig.start(makeClockModule());
    EXPECT_EQ(rig.ask("5:sync-time"), "");
    EXPECT_EQ(rig.ask("6:sync-time"), "");   // joins the run already going
    ASSERT_EQ(scripts(rig.svc), (std::vector<std::string>{"D40time sync"}));
    EXPECT_EQ(rig.svc.spawned[0].argv[0], rig.svc.root() + "/etc/init.d/deferred/D40time");
    EXPECT_EQ(rig.svc.spawned[0].logFile, rig.svc.root() + "/run/thimsy/log/deferred.log");
    EXPECT_TRUE(rig.svc.answers.empty());
    ASSERT_TRUE(rig.svc.write("/run/fake-hw/clock", "1767268800000\n"));   // what ntpd set
    ASSERT_TRUE(rig.svc.finish(0, 0));
    EXPECT_EQ(rig.svc.answers, (std::vector<std::string>{"5:ok", "6:ok"}));
    EXPECT_EQ(rig.svc.read("/run/fake-hw/rtc"), "2026-01-01 12:00:00\n");
    // A failed exchange: no server answered (D40time sync exits 1); the RTC is left alone.
    ASSERT_TRUE(rig.svc.write("/run/fake-hw/rtc", "old\n"));
    EXPECT_EQ(rig.ask("7:sync-time"), "");
    ASSERT_TRUE(rig.svc.finish(1, 1));
    EXPECT_EQ(rig.svc.answers.back(), "7:error:no time server answered");
    EXPECT_EQ(rig.svc.read("/run/fake-hw/rtc"), "old\n");
    EXPECT_EQ(rig.ask("8:sync-time"), "");
    ASSERT_TRUE(rig.svc.finish(2, 2));
    EXPECT_EQ(rig.svc.answers.back(), "8:error:D40time sync exited 2");
    EXPECT_EQ(rig.ask("sync-time:now"), "error:sync-time takes no argument");
}

TEST(Clock, SyncTimeThatCannotStart) {
    Rig rig;
    rig.start(makeClockModule());
    rig.svc.failSpawn = true;
    EXPECT_EQ(rig.ask("1:sync-time"), "error:cannot run D40time");
    rig.svc.failSpawn = false;
    EXPECT_EQ(rig.ask("2:sync-time"), "");   // a later one runs
    EXPECT_EQ(scripts(rig.svc), (std::vector<std::string>{"D40time sync"}));
}

TEST(Clock, SetViaInternetStartsAndStopsTheDaemon) {
    Rig rig;
    rig.start(makeClockModule());
    // On by default (unset): turning it on changes nothing.
    rig.setKey(systime::kNtpKey, "1");
    EXPECT_TRUE(rig.svc.spawned.empty());
    rig.setKey(systime::kNtpKey, "0");
    ASSERT_EQ(scripts(rig.svc), (std::vector<std::string>{"D40time stop"}));
    // Flipped twice while the stop runs: one start afterwards, then nothing more.
    rig.setKey(systime::kNtpKey, "1");
    rig.setKey(systime::kNtpKey, "0");
    rig.setKey(systime::kNtpKey, "1");
    EXPECT_EQ(scripts(rig.svc).size(), 1u);
    ASSERT_TRUE(rig.svc.finish(0, 0));
    EXPECT_EQ(scripts(rig.svc), (std::vector<std::string>{"D40time stop", "D40time start"}));
    ASSERT_TRUE(rig.svc.finish(1, 0));
    EXPECT_EQ(scripts(rig.svc).size(), 2u);
    // Off, and on again while the stop runs: the start follows it, once.
    rig.setKey(systime::kNtpKey, "0");
    rig.setKey(systime::kNtpKey, "1");
    ASSERT_TRUE(rig.svc.finish(2, 0));
    EXPECT_EQ(scripts(rig.svc), (std::vector<std::string>{"D40time stop", "D40time start", "D40time stop", "D40time start"}));
    ASSERT_TRUE(rig.svc.finish(3, 0));
    EXPECT_EQ(scripts(rig.svc).size(), 4u);
}

TEST(Clock, TheRtcIsWrittenAtStopWhileNtpIsOn) {
    {
        Rig rig;
        rig.start(makeClockModule());
        ASSERT_TRUE(rig.svc.write("/run/fake-hw/clock", "1767268800000\n"));
        rig.host->stop();
        EXPECT_EQ(rig.svc.read("/run/fake-hw/rtc"), "2026-01-01 12:00:00\n");
    }
    {
        Rig rig;
        rig.svc.store().set(systime::kNtpKey, "0");
        rig.start(makeClockModule());
        ASSERT_TRUE(rig.svc.write("/run/fake-hw/clock", "1767268800000\n"));
        rig.host->stop();
        EXPECT_FALSE(rig.svc.exists("/run/fake-hw/rtc"));
    }
}
