// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The PadShell module (modules/PadShell.h; PADD-ACTIONS, W40-D5c): Run Shell Command's command read
// from padd's key and cleared, run through thimsy-pad-shell one at a time in its own process group
// with its log, nice and idle I/O, the queue's bound, the 30 s timeout, how each run ended in the
// log, and the spawn's drop to the ordinary user off under fake hardware only.
#include <signal.h>

#include <memory>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "modules/PadShell.h"
#include "session_sys_fake.h"
#include "thimsy/padd_protocol.h"

using namespace sessionsys_test;
namespace pp = thimsy::padd;
namespace ps = thimsy::session::padshell;

namespace {

struct ShellRig : Rig {
    std::vector<pid_t> killed;
    PadShellModule* mod = nullptr;

    // killed dies before Rig's host would stop the module, which still reaches it.
    ~ShellRig() {
        if (host) host->stop();
        host.reset();
    }
    void begin() {
        std::unique_ptr<PadShellModule> m(new PadShellModule([this](pid_t p) { killed.push_back(p); }));
        mod = m.get();
        start(std::move(m));
    }
    // As padd does: the command in its request's key, then the request.
    std::string press(const std::string& command) {
        svc.store().set(pp::padShellKey(++number), command);
        return askNumber(number);
    }
    std::string askNumber(unsigned long long n) { return ask(std::to_string(n) + ":" + pp::kPadShellVerb); }
    unsigned long long number = 0;
};

int signalled(int sig) { return sig & 0x7f; }

}  // namespace

TEST(PadShellPure, EndText) {
    EXPECT_EQ(ps::endText(exitStatus(0), false), "exit 0");
    EXPECT_EQ(ps::endText(exitStatus(3), false), "exit 3");
    EXPECT_EQ(ps::endText(exitStatus(127), false), "refused by the shell gate or not found (127)");
    EXPECT_EQ(ps::endText(exitStatus(126), false), "could not drop to an ordinary user (126)");
    EXPECT_EQ(ps::endText(signalled(SIGSEGV), false), "signal 11");
    EXPECT_EQ(ps::endText(signalled(SIGKILL), true), "timed out after 30 s");
}

TEST(PadShellPure, TheSpawnDropsToTheOrdinaryUser) {
    SpawnSpec s = padShellSpec("/usr/bin/thimsy-pad-shell", "uptime", "/run/thimsy/log/pad-shell.log", true);
    EXPECT_EQ(s.env, std::vector<std::string>{"HOME=/storage"});   // "~" in the user's text
    ASSERT_EQ(s.argv.size(), 2u);
    EXPECT_EQ(s.argv[0], "/usr/bin/thimsy-pad-shell");
    EXPECT_EQ(s.argv[1], "uptime");   // one argument: the program hands it to the gate whole
    EXPECT_EQ(s.logFile, "/run/thimsy/log/pad-shell.log");
    EXPECT_TRUE(s.newSession);
    EXPECT_EQ(s.nice, 10);
    EXPECT_TRUE(s.ioprioIdle);
    EXPECT_EQ(s.oomScoreAdj, 500);
    EXPECT_TRUE(static_cast<bool>(s.preExec));
    EXPECT_FALSE(static_cast<bool>(padShellSpec("x", "y", "z", false).preExec));
}

TEST(PadShell, RunsTheCommandAndClearsTheKey) {
    ShellRig r;
    r.begin();
    ASSERT_TRUE(r.running("PadShell"));
    EXPECT_EQ(r.press("date +%s; ls /storage"), "ok");
    EXPECT_EQ(r.svc.store().get(pp::padShellKey(1)), "");
    ASSERT_EQ(r.svc.spawned.size(), 1u);
    const SpawnSpec& s = r.svc.spawned[0];
    EXPECT_EQ(s.argv[0], "/tools/thimsy-pad-shell");   // fake hardware: the tool directory's
    EXPECT_EQ(s.argv[1], "date +%s; ls /storage");
    EXPECT_FALSE(static_cast<bool>(s.preExec));         // and the session's own user
    EXPECT_EQ(s.logFile, r.svc.root() + "/run/thimsy/log/pad-shell.log");
    EXPECT_FALSE(r.svc.logged("ls /storage"));          // the user's text is not logged
    EXPECT_GT(r.mod->pid(), 0);

    r.svc.finish(0, 0);
    EXPECT_TRUE(r.svc.logged("ended: exit 0"));
    EXPECT_EQ(r.mod->pid(), -1);
    r.advance(60000);   // no timeout left for a command that has ended
    EXPECT_TRUE(r.killed.empty());
}

// Two presses while the session was away (a wake): the second does not take the first one's command.
TEST(PadShell, TwoPressesThatWaitedRunTheirOwnCommands) {
    ShellRig r;
    r.begin();
    r.svc.store().set(pp::padShellKey(8), "uptime");
    r.svc.store().set(pp::padShellKey(9), "date");
    EXPECT_EQ(r.askNumber(8), "ok");
    EXPECT_EQ(r.askNumber(9), "ok");
    r.svc.finish(0, 0);
    ASSERT_EQ(r.svc.spawned.size(), 2u);
    EXPECT_EQ(r.svc.spawned[0].argv[1], "uptime");
    EXPECT_EQ(r.svc.spawned[1].argv[1], "date");
}

TEST(PadShell, ACommandFromBeforeTheSessionIsForgotten) {
    ShellRig r;
    r.svc.store().set(pp::padShellKey(7), "uptime");
    r.begin();
    EXPECT_EQ(r.askNumber(7), "error:no command");
    EXPECT_TRUE(r.svc.spawned.empty());
}

TEST(PadShell, AnEmptyKeyRunsNothing) {
    ShellRig r;
    r.begin();
    EXPECT_EQ(r.ask(pp::kPadShellVerb), "error:no command");
    EXPECT_EQ(r.press("uptime"), "ok");
    EXPECT_EQ(r.askNumber(r.number), "error:no command");   // nothing twice
    EXPECT_EQ(r.svc.spawned.size(), 1u);
    EXPECT_EQ(r.ask(std::string(pp::kPadShellVerb) + ":x"), "error:pad-shell takes no argument");
}

TEST(PadShell, OneAtATimeInOrderWithABound) {
    ShellRig r;
    r.begin();
    EXPECT_EQ(r.press("a"), "ok");
    for (const char* c : {"b", "c", "d", "e"}) EXPECT_EQ(r.press(c), "ok") << c;
    EXPECT_EQ(r.press("f"), "error:busy");   // one running and four waiting
    EXPECT_EQ(r.mod->waiting(), 4u);
    ASSERT_EQ(r.svc.spawned.size(), 1u);
    r.svc.finish(0, 127);
    EXPECT_TRUE(r.svc.logged("refused by the shell gate or not found (127)"));
    ASSERT_EQ(r.svc.spawned.size(), 2u);
    EXPECT_EQ(r.svc.spawned[1].argv[1], "b");
    r.svc.finish(1, 0);
    EXPECT_EQ(r.svc.spawned.back().argv[1], "c");
}

TEST(PadShell, KilledAfterThirtySeconds) {
    ShellRig r;
    r.begin();
    r.press("sleep 999");
    r.press("uptime");
    const pid_t first = r.mod->pid();
    r.advance(29000);
    EXPECT_TRUE(r.killed.empty());
    r.advance(1000);
    ASSERT_EQ(r.killed.size(), 1u);
    EXPECT_EQ(r.killed[0], first);
    r.svc.finish(0, 0);   // the fake's kill does nothing; the child's end is what the module waits on
    EXPECT_TRUE(r.svc.logged("ended: timed out after 30 s"));
    EXPECT_EQ(r.svc.spawned.back().argv[1], "uptime");
    r.advance(1000);
    EXPECT_EQ(r.killed.size(), 1u);   // the next has its own 30 s
}

TEST(PadShell, AFailedStartGoesOnToTheNext) {
    ShellRig r;
    r.begin();
    r.svc.failSpawn = true;
    EXPECT_EQ(r.press("a"), "ok");
    EXPECT_TRUE(r.svc.logged("could not start"));
    EXPECT_EQ(r.mod->pid(), -1);
    r.svc.failSpawn = false;
    EXPECT_EQ(r.press("b"), "ok");
    EXPECT_GT(r.mod->pid(), 0);
}

TEST(PadShell, StopKillsTheRunningCommand) {
    ShellRig r;
    r.begin();
    r.press("a");
    const pid_t pid = r.mod->pid();
    r.host->stop();
    r.host.reset();
    ASSERT_EQ(r.killed.size(), 1u);
    EXPECT_EQ(r.killed[0], pid);
}
