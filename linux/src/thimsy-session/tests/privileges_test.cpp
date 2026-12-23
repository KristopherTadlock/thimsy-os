// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Who Nano and its helpers become (OA-27's switch, W40-D14c): the shared credentials
// (core/Accounts.h) and, when the test runs as root, the drop itself in a forked child
// (io/Privileges.h).
#include <errno.h>
#include <grp.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "core/Accounts.h"
#include "gtest/gtest.h"
#include "io/Privileges.h"
#include "modules/Launch.h"

using namespace thimsy::session;

namespace {

Accounts accounts() {
    Accounts a;
    a.users = parsePasswdFile("root:x:0:0:root:/root:/bin/sh\nnano:x:1000:1000::/:/bin/false\n");
    a.groups = parseGroupFile("root:x:0:\nvideo:x:44:nano\nrender:x:105:nano\ninput:x:104:nano\n"
                              "audio:x:29:nano\nuinput:x:990:\nnano:x:1000:\n");
    return a;
}

// Runs fn in a forked child; its exit status (0 for every check passed, else the failed check's number).
int inChild(int (*fn)()) {
    const pid_t pid = fork();
    if (pid == 0) _exit(fn());
    int st = 0;
    if (pid < 0 || waitpid(pid, &st, 0) != pid || !WIFEXITED(st)) return -1;
    return WEXITSTATUS(st);
}

}  // namespace

TEST(NanoCreds, GroupsAndLimits) {
    EXPECT_EQ(nanoGroupNames(), (std::vector<std::string>{"video", "render", "input", "audio"}));
    EXPECT_EQ(nanoGroupNames(true), (std::vector<std::string>{"video", "render", "input", "audio", "uinput"}));
    EXPECT_EQ(kNanoLimits.rtprio, 80);          // SCHED_FIFO 80, the render thread's
    EXPECT_EQ(kNanoLimits.nice, 40);            // nice -20
    // No limit, not Android's 512 MiB: without CAP_IPC_LOCK that figure would refuse Nano's
    // mlockall (core/Accounts.h).
    EXPECT_EQ(kNanoLimits.memlockBytes, kNoLimit);
    std::vector<std::string> missing;
    UserCreds c = nanoCreds(accounts(), nanoGroupNames(), kNanoLimits, &missing);
    EXPECT_EQ(c.uid, 1000u);
    EXPECT_EQ(c.gid, 1000u);
    EXPECT_EQ(c.groups, (std::vector<gid_t>{44, 105, 104, 29, 1000}));
    EXPECT_EQ(c.limits.rtprio, 80);
    EXPECT_TRUE(missing.empty());
}

TEST(NanoCreds, AMissingGroupIsLeftOutAndNamed) {
    Accounts a = accounts();
    a.groups.erase("render");
    std::vector<std::string> missing;
    UserCreds c = nanoCreds(a, nanoGroupNames(true), UserLimits{}, &missing);
    EXPECT_EQ(c.groups, (std::vector<gid_t>{44, 104, 29, 990, 1000}));
    EXPECT_EQ(missing, (std::vector<std::string>{"render"}));
    EXPECT_EQ(c.limits.rtprio, -1);   // left as inherited
    // Named twice, or naming its own group: listed once.
    c = nanoCreds(a, {"video", "video", "nano"}, UserLimits{}, nullptr);
    EXPECT_EQ(c.groups, (std::vector<gid_t>{44, 1000}));
}

namespace {

// Whether this root may raise a hard limit (CAP_SYS_RESOURCE; a container's root may lack it).
bool gLimits = true;

int canRaiseLimits() {
    struct rlimit rl;
    rl.rlim_cur = rl.rlim_max = 80;
    return setrlimit(RLIMIT_RTPRIO, &rl) == 0 ? 0 : 1;
}

int dropAndCheck() {
    // Without CAP_SYS_RESOURCE the limits are skipped (written to stderr) and the drop goes on.
    UserCreds c = nanoCreds(accounts(), nanoGroupNames(), kNanoLimits, nullptr);
    std::string err;
    if (!dropToUser(c, &err)) return 1;
    uid_t r, e, s;
    gid_t rg, eg, sg;
    if (getresuid(&r, &e, &s) != 0 || r != 1000 || e != 1000 || s != 1000) return 2;
    if (getresgid(&rg, &eg, &sg) != 0 || rg != 1000 || eg != 1000 || sg != 1000) return 3;
    gid_t groups[32];
    const int n = getgroups(32, groups);
    std::vector<gid_t> got(groups, groups + std::max(n, 0));
    std::sort(got.begin(), got.end());
    if (got != std::vector<gid_t>({29, 44, 104, 105, 1000})) return 4;
    if (prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) != 1) return 8;
    if (setuid(0) == 0 || setgroups(0, nullptr) == 0) return 9;   // no way back
    if (!gLimits) return 0;
    struct rlimit rl;
    if (getrlimit(RLIMIT_RTPRIO, &rl) != 0 || rl.rlim_cur != 80 || rl.rlim_max != 80) return 5;
    if (getrlimit(RLIMIT_NICE, &rl) != 0 || rl.rlim_cur != 40) return 6;
    if (getrlimit(RLIMIT_MEMLOCK, &rl) != 0 || rl.rlim_cur != RLIM_INFINITY || rl.rlim_max != RLIM_INFINITY) return 7;
    if (setpriority(PRIO_PROCESS, 0, -20) != 0) return 10;        // RLIMIT_NICE allows nice -20
    return 0;
}

int becomeWithoutGroups() {
    std::string err;
    if (!becomeUser(1000, 1000, {}, &err)) return 1;
    const int n = getgroups(0, nullptr);
    return n == 0 ? 0 : 2;
}

// What modules/Launch.cpp's childSetup does for the stage: its own RLIMIT_RTPRIO, then dropToUser
// with stageLimits().
int stageDropAndCheck() {
    struct rlimit rl;
    rl.rlim_cur = rl.rlim_max = launch::kStageRtprio;
    if (setrlimit(RLIMIT_RTPRIO, &rl) != 0 && gLimits) return 1;
    UserCreds c = nanoCreds(accounts(), nanoGroupNames(), launch::stageLimits(), nullptr);
    std::string err;
    if (!dropToUser(c, &err)) return 2;
    if (geteuid() != 1000) return 3;
    if (prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) != 1) return 4;
    if (!gLimits) return 0;
    if (getrlimit(RLIMIT_RTPRIO, &rl) != 0 || rl.rlim_cur != 2 || rl.rlim_max != 2) return 5;   // kept
    if (getrlimit(RLIMIT_NICE, &rl) != 0 || rl.rlim_cur != 40) return 6;
    if (getrlimit(RLIMIT_MEMLOCK, &rl) != 0 || rl.rlim_cur != RLIM_INFINITY || rl.rlim_max != RLIM_INFINITY) return 7;
    if (setpriority(PRIO_PROCESS, 0, -4) != 0) return 8;   // the overlay's own priority
    return 0;
}

// And for the game: no limit of its own beyond the launch's RLIMIT_RTPRIO 0, and no_new_privs.
int gameDropAndCheck() {
    struct rlimit before;
    if (getrlimit(RLIMIT_NICE, &before) != 0) return 1;
    UserCreds c = nanoCreds(accounts(), nanoGroupNames(true), UserLimits{}, nullptr);
    std::string err;
    if (!dropToUser(c, &err)) return 2;
    if (prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) != 1) return 3;
    struct rlimit after;
    if (getrlimit(RLIMIT_NICE, &after) != 0 || after.rlim_cur != before.rlim_cur) return 4;
    if (before.rlim_cur < 21 && setpriority(PRIO_PROCESS, 0, -1) == 0) return 5;   // nano may not raise itself
    return 0;
}

}  // namespace

TEST(Privileges, TheStagesLimitsAreNanosNiceAndMemlockOnly) {
    EXPECT_EQ(launch::stageLimits().rtprio, -1);   // the launch sets kStageRtprio itself
    EXPECT_EQ(launch::stageLimits().nice, kNanoLimits.nice);
    EXPECT_EQ(launch::stageLimits().memlockBytes, kNanoLimits.memlockBytes);
    EXPECT_EQ(launch::stageLimits().memlockBytes, kNoLimit);   // the overlay's and the rescue's mlockall
}

TEST(Privileges, NoLimitIsRlimInfinity) {
    EXPECT_EQ(rlimitFor(kNoLimit), RLIM_INFINITY);
    EXPECT_EQ(rlimitFor(kNanoLimits.memlockBytes), RLIM_INFINITY);
    EXPECT_EQ(rlimitFor(512LL << 20), static_cast<rlim_t>(512) << 20);
    EXPECT_EQ(rlimitFor(0), static_cast<rlim_t>(0));
}

// kNoLimit is RLIM_INFINITY, soft and hard; a number is itself; a negative one changes nothing.
// Lowering needs no right, so this runs wherever the hard limit is unlimited already (or root may
// raise it).
TEST(Privileges, NoLimitIsApplied) {
    struct rlimit now;
    ASSERT_EQ(getrlimit(RLIMIT_MEMLOCK, &now), 0);
    if (now.rlim_max != RLIM_INFINITY && (geteuid() != 0 || inChild(canRaiseLimits) != 0)) {
        GTEST_SKIP() << "the hard limit is not unlimited and cannot be raised here";
    }
    EXPECT_EQ(inChild([]() -> int {
        std::string err;
        UserLimits l;
        l.memlockBytes = kNoLimit;
        struct rlimit rl;
        if (!applyLimits(l, &err)) return 1;
        if (getrlimit(RLIMIT_MEMLOCK, &rl) != 0 || rl.rlim_cur != RLIM_INFINITY || rl.rlim_max != RLIM_INFINITY) return 2;
        l.memlockBytes = 1 << 20;
        if (!applyLimits(l, &err)) return 3;
        if (getrlimit(RLIMIT_MEMLOCK, &rl) != 0 || rl.rlim_cur != (1u << 20) || rl.rlim_max != (1u << 20)) return 4;
        if (!applyLimits(UserLimits{}, &err)) return 5;
        if (getrlimit(RLIMIT_MEMLOCK, &rl) != 0 || rl.rlim_cur != (1u << 20)) return 6;
        return 0;
    }), 0);
}

TEST(Privileges, ALaunchedChildCannotGainPrivilegesAndTheStageKeepsItsLimits) {
    if (geteuid() != 0) GTEST_SKIP() << "needs root";
    gLimits = inChild(canRaiseLimits) == 0;
    if (!gLimits) std::printf("note: this root cannot raise a hard limit; the limits are not checked\n");
    EXPECT_EQ(inChild(stageDropAndCheck), 0);
    EXPECT_EQ(inChild(gameDropAndCheck), 0);
}

TEST(Privileges, DropToNanoInAChild) {
    if (geteuid() != 0) GTEST_SKIP() << "needs root";
    gLimits = inChild(canRaiseLimits) == 0;
    if (!gLimits) std::printf("note: this root cannot raise a hard limit; the limits are not checked\n");
    EXPECT_EQ(inChild(dropAndCheck), 0);
    EXPECT_EQ(inChild(becomeWithoutGroups), 0);
}

namespace {

// What a helper run with Nano's rights has left (Syncthing, thimsy-sharefs): nothing of root's.
int helperDropAndCheck() {
    std::string err;
    if (!dropPrivileges(true, 1000, 1000, &err)) return 1;
    uid_t r, e, s;
    gid_t rg, eg, sg;
    if (getresuid(&r, &e, &s) != 0 || r != 1000 || e != 1000 || s != 1000) return 2;
    if (getresgid(&rg, &eg, &sg) != 0 || rg != 1000 || eg != 1000 || sg != 1000) return 3;
    if (getgroups(0, nullptr) != 0) return 4;
    if (prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) != 1) return 5;
    if (setuid(0) == 0 || setgid(0) == 0 || setgroups(0, nullptr) == 0) return 6;   // no way back
    return 0;
}

}  // namespace

TEST(Privileges, AHelperIsNanoWithNoGroups) {
    if (geteuid() != 0) GTEST_SKIP() << "needs root";
    EXPECT_EQ(inChild(helperDropAndCheck), 0);
}
