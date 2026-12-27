// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Where a sleep stopped (io/SleepLog.h): what each line says, that a line is on the card before the
// suspend goes on, and that a release image writes none.
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "io/SleepLog.h"
#include "session_sys_fake.h"

using namespace thimsy;
using namespace thimsy::session;
using sessionsys_test::FakeServices;

namespace {

const char kFile[] = "/storage/.bootlog/sleep.txt";

struct SleepLogTest : ::testing::Test {
    FakeServices svc;
    SleepLog log;

    void setUp(bool dev, bool folder = true) {
        svc.write("/sys/power/mem_sleep", "[s2idle] deep\n");
        svc.write("/sys/class/backlight/backlight/brightness", "128\n");
        if (folder) {
            svc.write("/storage/.bootlog/last", "1\n");
        }
        log.start(svc.sysfs(), dev);
    }
    // The lines without their times.
    std::vector<std::string> lines() {
        std::vector<std::string> out;
        const std::string text = svc.read(kFile);
        size_t at = 0;
        while (at < text.size()) {
            size_t nl = text.find('\n', at);
            if (nl == std::string::npos) nl = text.size();
            const std::string l = text.substr(at, nl - at);
            out.push_back(l.substr(l.find(' ') + 1));
            at = nl + 1;
        }
        return out;
    }
};

}  // namespace

TEST_F(SleepLogTest, ThreeLinesForASleepThatCameBack) {
    setUp(true);
    log.beforeSuspend("mem");
    ASSERT_EQ(lines(), std::vector<std::string>{"suspend: mem, mem_sleep [s2idle] deep"});   // before it sleeps
    svc.write("/sys/power/pm_wakeup_irq", "35\n");
    svc.write("/sys/kernel/irq/35/actions", "rk817\n");
    log.resumed("");
    log.screen("");
    ASSERT_EQ(lines().size(), 3u);   // the screen's line is written after the resume's
    // The time is not checked: on a busy machine it is not 0.0.
    EXPECT_EQ(lines()[1].compare(0, 14, "resumed after "), 0) << lines()[1];
    EXPECT_NE(lines()[1].find(" s: woken by irq 35 (rk817)"), std::string::npos) << lines()[1];
    EXPECT_EQ(lines()[2], "screen: backlight at 128");
    log.screen("");   // a doze's wake, or the end of the same one: no sleep is open
    EXPECT_EQ(lines().size(), 3u);
}

TEST_F(SleepLogTest, ASuspendTheKernelRefusedNamesTheDriver) {
    setUp(true);
    svc.write("/sys/power/suspend_stats/last_failed_dev", "mmc1:aaaa\n");
    svc.write("/sys/power/suspend_stats/last_failed_step", "suspend\n");
    log.beforeSuspend("mem");
    log.resumed("write: Device or resource busy");
    log.screen("");
    ASSERT_EQ(lines().size(), 3u);
    EXPECT_NE(lines()[1].find("it did not sleep, write: Device or resource busy, stopped at device "
                              "'mmc1:aaaa', step 'suspend'"),
              std::string::npos);
}

TEST_F(SleepLogTest, AWakeNobodyExplainsAndAScreenKeptDark) {
    setUp(true);
    log.beforeSuspend("freeze");
    log.resumed("");
    log.screen("kept dark");
    ASSERT_EQ(lines().size(), 3u);
    EXPECT_NE(lines()[1].find("the kernel does not say what woke it"), std::string::npos);
    EXPECT_EQ(lines()[2], "screen: kept dark");
}

TEST_F(SleepLogTest, AReleaseImageOrNoLogFolderWritesNothing) {
    setUp(false);
    log.beforeSuspend("mem");
    log.resumed("");
    log.screen("");
    EXPECT_FALSE(svc.sysfs().exists(kFile));
    FakeServices bare;
    SleepLog other;
    other.start(bare.sysfs(), true);
    other.beforeSuspend("mem");
    EXPECT_FALSE(bare.sysfs().exists("/storage/.bootlog"));
}

// The kernel's log has the lines too: pstore keeps it when the card is what did not come back.
TEST_F(SleepLogTest, TheKernelsLogHasEachLineAtOnce) {
    setUp(true);
    svc.write("/dev/kmsg", "");
    log.beforeSuspend("mem");
    EXPECT_EQ(svc.read("/dev/kmsg"), "thimsy-session: sleep: suspend: mem, mem_sleep [s2idle] deep\n");
    log.resumed("");
    EXPECT_NE(svc.read("/dev/kmsg").find("\nthimsy-session: sleep: resumed after "), std::string::npos);
    log.screen("");
    EXPECT_NE(svc.read("/dev/kmsg").find("\nthimsy-session: sleep: screen: backlight at 128\n"), std::string::npos);
}

// The card does not answer after the resume (here: opening the file never ends). The backlight waits
// for none of it.
TEST_F(SleepLogTest, ADeadCardDoesNotHoldTheBacklight) {
    setUp(true);
    log.beforeSuspend("mem");
    const std::string file = svc.sysfs().path(kFile);
    ASSERT_EQ(unlink(file.c_str()), 0);
    ASSERT_EQ(mkfifo(file.c_str(), 0600), 0);
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    log.resumed("");
    clock_gettime(CLOCK_MONOTONIC, &b);
    EXPECT_LT((b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000, 400);
    const int reader = open(file.c_str(), O_RDONLY | O_NONBLOCK);   // lets the child go
    log.screen("");
    close(reader);
}

TEST_F(SleepLogTest, TheLineIsNeverWrittenThroughALink) {
    setUp(true);
    svc.write("/victim", "root's\n");
    ASSERT_EQ(symlink(svc.sysfs().path("/victim").c_str(), svc.sysfs().path(kFile).c_str()), 0);
    log.beforeSuspend("mem");
    EXPECT_EQ(svc.read("/victim"), "root's\n");
}
