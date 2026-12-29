// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The way back from a deep sleep that does not wake (io/DeepSleepGuard.h): what the note says, what a
// start makes of it, and that no deep sleep begins without one on the card.
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>

#include "gtest/gtest.h"
#include "io/DeepSleepGuard.h"
#include "session_sys_fake.h"

using namespace thimsy;
using namespace thimsy::session;
using sessionsys_test::FakeServices;
using Kind = DeepNote::Kind;

namespace {

const char kImage[] = "v0.3-12-gabc 1700000000";

struct DeepSleepGuardTest : ::testing::Test {
    FakeServices svc;
    DeepSleepGuard guard;
    std::string log;

    DeepSleepGuardTest() {
        svc.write(kDeepSleepNote, "x");
        unlink(svc.sysfs().path(kDeepSleepNote).c_str());
        const std::string dir = svc.sysfs().path("/storage/.config/thimsy/root");
        chmod(dir.c_str(), 0700);
        battery(80);
        clock(1000000);
        boot("boot-1");
    }
    void battery(int percent) {
        svc.write("/sys/class/power_supply/battery/type", "Battery\n");
        svc.write("/sys/class/power_supply/battery/capacity", std::to_string(percent) + "\n");
    }
    void clock(long s) { svc.write("/sys/class/rtc/rtc0/since_epoch", std::to_string(s) + "\n"); }
    void boot(const std::string& id) { svc.write("/proc/sys/kernel/random/boot_id", id + "\n"); }
    // The device starts: a new kernel, a new session.
    void restart(const std::string& id, const std::string& image = kImage) {
        boot(id);
        guard = DeepSleepGuard();
        log = guard.start(svc.sysfs(), image, 60000);
    }
    bool arm() {
        std::string why;
        const bool ok = guard.arm(&why);
        EXPECT_EQ(ok, why.empty()) << why;
        return ok;
    }
    void wake() {
        guard.woke();
        while (waitpid(-1, nullptr, 0) > 0) {
        }
    }
    void refused() {
        guard.woke(false);
        while (waitpid(-1, nullptr, 0) > 0) {
        }
    }
    void wokenBefore() {
        svc.write(kDeepSleepProof, std::string(kImage) + "\n");
        restart("boot-1");
    }
    std::string note() { return svc.read(kDeepSleepNote); }
    std::string proof() { return svc.read(kDeepSleepProof); }
};

DeepNote asleep(int percent, int64_t rtc, bool doubted = false) {
    DeepNote n;
    n.kind = Kind::Asleep;
    n.image = kImage;
    n.boot = "boot-1";
    n.percent = percent;
    n.rtc = rtc;
    n.doubted = doubted;
    return n;
}

DeepNote now(int percent, int64_t rtc, const std::string& image = kImage, const std::string& boot = "boot-2") {
    DeepNote n;
    n.image = image;
    n.boot = boot;
    n.percent = percent;
    n.rtc = rtc;
    return n;
}

}  // namespace

TEST(DeepNote, EachKindReadsBackAsItWasWritten) {
    const DeepNote a = parseDeepNote(deepNoteText(asleep(73, 1766000000, true)));
    EXPECT_EQ(a.kind, Kind::Asleep);
    EXPECT_EQ(a.image, kImage);
    EXPECT_EQ(a.boot, "boot-1");
    EXPECT_EQ(a.percent, 73);
    EXPECT_EQ(a.rtc, 1766000000);
    EXPECT_TRUE(a.doubted);
    DeepNote b = asleep(-1, -1);   // no battery, no clock, no boot id, an image without a name
    b.boot = b.image = "";
    const DeepNote c = parseDeepNote(deepNoteText(b));
    EXPECT_EQ(c.kind, Kind::Asleep);
    EXPECT_EQ(c.percent, -1);
    EXPECT_EQ(c.rtc, -1);
    EXPECT_EQ(c.boot, "");
    EXPECT_EQ(c.image, "");
    for (Kind k : {Kind::Doubt, Kind::Off}) {
        DeepNote n;
        n.kind = k;
        n.image = kImage;
        EXPECT_EQ(parseDeepNote(deepNoteText(n)).kind, k);
        EXPECT_EQ(parseDeepNote(deepNoteText(n)).image, kImage);
    }
    EXPECT_EQ(deepNoteText(DeepNote()), "");
    EXPECT_EQ(parseDeepNote("").kind, Kind::None);
}

// This image has woken the device before, but where a test says otherwise.
DeepNote judge(const DeepNote& found, const DeepNote& at, bool proven = true) { return judgeDeepNote(found, at, proven); }

TEST(DeepNote, ADamagedNoteMeansNoDeep) {
    for (const char* text : {"asleep 73 17", "asleep 73 1766 0 b image", "asleep x 1766 0 b image\n",
                             "asleep 101 1766 0 b image\n", "asleep 73 1766 2 b image\n", "asleep\n", "\n", "on image\n"}) {
        EXPECT_EQ(parseDeepNote(text).kind, Kind::Damaged) << text;
        EXPECT_EQ(judge(parseDeepNote(text), now(80, 1766)).kind, Kind::Off) << text;
    }
}

TEST(DeepNote, ASleepThatDidNotWakeTurnsDeepOff) {
    EXPECT_EQ(judge(asleep(80, 1000), now(79, 1300)).kind, Kind::Off);
    EXPECT_EQ(judge(asleep(80, 1000), now(79, 1000 + 24 * 3600)).kind, Kind::Off);   // found the next day
    EXPECT_EQ(judge(asleep(-1, -1), now(-1, -1)).kind, Kind::Off);   // nothing known: the safe side
    EXPECT_EQ(judge(asleep(11, 1000), now(11, 1300)).kind, Kind::Off);
}

TEST(DeepNote, ABatteryThatMayHaveRunOutIsADoubtOnce) {
    EXPECT_EQ(judge(asleep(10, 1000), now(60, 1300)).kind, Kind::Doubt);   // low before
    EXPECT_EQ(judge(asleep(80, 1000), now(3, 1300)).kind, Kind::Doubt);    // low now
    EXPECT_EQ(judge(asleep(80, 1000), now(60, 1001 + 24 * 3600)).kind, Kind::Doubt);   // weeks in a drawer
    EXPECT_EQ(judge(asleep(80, 1000), now(60, 5)).kind, Kind::Doubt);      // the clock lost its power
    EXPECT_EQ(judge(asleep(10, 1000, true), now(3, 1300)).kind, Kind::Off);   // the second in a row
}

// Never seen to wake: a hang runs the battery down too, and the second try would go dark as well.
TEST(DeepNote, NoDoubtForADeviceThatHasNeverWokenFromDeep) {
    EXPECT_EQ(judge(asleep(10, 1000), now(60, 1300), false).kind, Kind::Off);
    EXPECT_EQ(judge(asleep(80, 1000), now(3, 1300), false).kind, Kind::Off);
    EXPECT_EQ(judge(asleep(80, 1000), now(60, 5), false).kind, Kind::Off);
    EXPECT_EQ(judge(asleep(80, 1000), now(79, 1300, kImage, "boot-1"), false).kind, Kind::None);   // it did wake
}

TEST(DeepNote, AnotherImageAndTheSameBoot) {
    EXPECT_EQ(judge(asleep(80, 1000), now(79, 1300, "v0.4 1800000000")).kind, Kind::None);
    DeepNote off;
    off.kind = Kind::Off;
    off.image = kImage;
    EXPECT_EQ(judge(off, now(80, 1)).kind, Kind::Off);
    EXPECT_EQ(judge(off, now(80, 1, "v0.4 1800000000")).kind, Kind::None);
    // The session ended in the wake's last steps and started again: the device did wake.
    EXPECT_EQ(judge(asleep(80, 1000), now(79, 1300, kImage, "boot-1")).kind, Kind::None);
    EXPECT_EQ(judge(asleep(80, 1000, true), now(79, 1300, kImage, "boot-1")).kind, Kind::Doubt);
}

// The case it is for: the device hangs in deep, a person holds Power, and the next start is in s2idle.
TEST_F(DeepSleepGuardTest, AFailedWakeReturnsTheDeviceToS2idleAtTheNextStart) {
    restart("boot-1");
    EXPECT_EQ(log, "");
    ASSERT_TRUE(guard.allowed());
    ASSERT_TRUE(arm());
    EXPECT_EQ(note(), std::string("asleep 80 1000000 0 boot-1 ") + kImage + "\n");   // before the suspend
    clock(1000300);
    restart("boot-2");   // no wake
    EXPECT_FALSE(guard.allowed());
    EXPECT_NE(log.find("did not end in a wake: s2idle"), std::string::npos) << log;
    EXPECT_EQ(note(), std::string("off ") + kImage + "\n");
    EXPECT_TRUE(guard.turnedOff());   // the player is told
    restart("boot-3");   // and it stays so
    EXPECT_FALSE(guard.allowed());
    EXPECT_FALSE(guard.turnedOff());   // once
    restart("boot-4", "v0.4 1800000000");   // until another image is installed
    EXPECT_TRUE(guard.allowed());
    EXPECT_EQ(note(), "");
}

TEST_F(DeepSleepGuardTest, AWakeTakesTheNoteAway) {
    restart("boot-1");
    for (int i = 0; i < 3; ++i) {
        ASSERT_TRUE(arm());
        wake();
        EXPECT_FALSE(svc.sysfs().exists(kDeepSleepNote));
    }
    restart("boot-2");
    EXPECT_TRUE(guard.allowed());
    guard.woke();   // the wake of an s2idle: there is no note, and none is made
    EXPECT_FALSE(svc.sysfs().exists(kDeepSleepNote));
}

// Asleep again before the last removal is through: the removal goes first, never after the new note.
TEST_F(DeepSleepGuardTest, TheNoteOfASecondSleepOutlastsTheFirstOnesRemoval) {
    restart("boot-1");
    for (int i = 0; i < 20; ++i) {
        ASSERT_TRUE(arm());
        guard.woke();
        ASSERT_TRUE(arm());
        EXPECT_NE(note(), "");
        guard.woke();
    }
}

TEST_F(DeepSleepGuardTest, AnEmptyBatteryIsForgivenOnceAndAGoodWakeClearsIt) {
    wokenBefore();
    ASSERT_TRUE(arm());
    battery(2);
    restart("boot-2");
    EXPECT_TRUE(guard.allowed());
    EXPECT_NE(log.find("tried once more"), std::string::npos) << log;
    EXPECT_FALSE(guard.turnedOff());
    ASSERT_TRUE(arm());
    restart("boot-3");   // again, and the battery is low still
    EXPECT_FALSE(guard.allowed());

    unlink(svc.sysfs().path(kDeepSleepNote).c_str());
    restart("boot-4");
    ASSERT_TRUE(arm());
    restart("boot-5");
    ASSERT_TRUE(arm());
    wake();
    ASSERT_TRUE(arm());
    restart("boot-6");
    EXPECT_TRUE(guard.allowed());   // the first doubt again
}

// The first deep sleep of all hangs until the battery is empty: dark once, not twice.
TEST_F(DeepSleepGuardTest, AFirstDeepSleepThatDrainsTheBatteryIsNotForgiven) {
    restart("boot-1");
    ASSERT_TRUE(arm());
    battery(2);
    restart("boot-2");
    EXPECT_FALSE(guard.allowed());
    EXPECT_TRUE(guard.turnedOff());
}

// One wake is enough, and it is this image's own.
TEST_F(DeepSleepGuardTest, OnlyAWakeFromDeepProvesIt) {
    restart("boot-1");
    ASSERT_TRUE(arm());
    refused();
    EXPECT_EQ(proof(), "");
    ASSERT_TRUE(arm());
    wake();
    EXPECT_EQ(proof(), std::string(kImage) + "\n");
    EXPECT_FALSE(svc.sysfs().exists(kDeepSleepNote));
    unlink(svc.sysfs().path(kDeepSleepProof).c_str());
    ASSERT_TRUE(arm());
    wake();
    EXPECT_EQ(proof(), "");   // written once, not at each sleep
    wokenBefore();
    restart("boot-2", "v0.4 1800000000");
    ASSERT_TRUE(arm());
    battery(2);
    restart("boot-3", "v0.4 1800000000");
    EXPECT_FALSE(guard.allowed());
}

// The kernel refused the suspend, or the last try was an s2idle: nothing was learnt about deep.
TEST_F(DeepSleepGuardTest, ASleepThatWasRefusedLeavesTheDoubt) {
    wokenBefore();
    ASSERT_TRUE(arm());
    battery(2);
    restart("boot-2");
    const std::string doubt = note();
    ASSERT_EQ(doubt, std::string("doubt ") + kImage + "\n");
    ASSERT_TRUE(arm());
    refused();
    EXPECT_EQ(note(), doubt);
}

TEST_F(DeepSleepGuardTest, NoNoteNoDeep) {
    restart("boot-1");
    const std::string dir = svc.sysfs().path("/storage/.config/thimsy/root");
    std::string why;
    ASSERT_EQ(rmdir(dir.c_str()), 0);
    EXPECT_FALSE(guard.arm(&why));
    EXPECT_EQ(why, "the card does not take it");
    wake();
    ASSERT_EQ(mkdir(dir.c_str(), 0777), 0);
    ASSERT_EQ(chmod(dir.c_str(), 0777), 0);   // a folder others can make names in is not trusted
    EXPECT_FALSE(guard.arm(&why));
    ASSERT_EQ(chmod(dir.c_str(), 0700), 0);
    EXPECT_TRUE(guard.arm(&why));
}

TEST_F(DeepSleepGuardTest, AFailedNoteLeavesTheDoubtAsItWas) {
    wokenBefore();
    ASSERT_TRUE(arm());
    battery(2);
    restart("boot-2");
    const std::string doubt = note();
    ASSERT_EQ(doubt, std::string("doubt ") + kImage + "\n");
    // Something is in the way of the new note: this sleep is an s2idle, which proves nothing.
    ASSERT_EQ(mkdir((svc.sysfs().path(kDeepSleepNote) + ".new").c_str(), 0700), 0);
    std::string why;
    EXPECT_FALSE(guard.arm(&why));
    ASSERT_EQ(rmdir((svc.sysfs().path(kDeepSleepNote) + ".new").c_str()), 0);
    wake();
    EXPECT_EQ(note(), doubt);
}

TEST_F(DeepSleepGuardTest, AStorageThatIsNotKeptHasNoDeep) {
    svc.write("/proc/mounts", "tmpfs /storage tmpfs rw 0 0\n");
    restart("boot-1");
    EXPECT_FALSE(guard.allowed());
    EXPECT_NE(log.find("s2idle"), std::string::npos);
    svc.write("/proc/mounts", "/dev/mmcblk1p4 /storage ext4 rw 0 0\n");
    restart("boot-1");
    EXPECT_TRUE(guard.allowed());
}

TEST_F(DeepSleepGuardTest, ANoteThatIsNoFileIsDamage) {
    ASSERT_EQ(symlink("/etc/hostname", svc.sysfs().path(kDeepSleepNote).c_str()), 0);
    restart("boot-1");
    EXPECT_FALSE(guard.allowed());
    EXPECT_EQ(note(), std::string("off ") + kImage + "\n");   // the link is replaced, not followed
}
