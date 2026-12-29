// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The ShaderCompile module (modules/ShaderCompile.h; SHADER-CUSTOM, W40-D6b): a job read and run
// with the session's own paths and limits, the result under the job's id, a newer job replacing a
// running one, the 60 s timeout, the RSS watch without a memory cgroup, a cgroup oom_kill,
// SCHED_IDLE and the least share while a game runs, a killed compile that does not go, one a crashed session left, and the helper cgroup itself (io/Cgroup.h) on the fake tree.
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include <memory>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "io/Cgroup.h"
#include "modules/ShaderCompile.h"
#include "session_sys_fake.h"

using namespace sessionsys_test;
using namespace thimsy::session::shadercompile;
namespace ls = thimsy::shade::linuxsession;
using thimsy::shade::CompileEnd;
using thimsy::shade::CompileJob;
using thimsy::shade::Ended;

namespace {

struct IoLog {
    std::string job = "id 7\npreset /data/media/0/RetroArch/shaders/crt.slangp\nroot /data/media/0/RetroArch/shaders\n";
    bool jobReadable = true;
    unsigned long long ram = 2ULL << 30;
    bool cgroupOk = true;
    bool limited = true;
    unsigned long long memoryMax = 0;
    long ooms = 0;
    long rss = 1000;
    pid_t nextPid = 900;
    bool failStart = false;
    std::vector<CompileJob> started;
    std::vector<bool> startedIdle;
    std::vector<Services::ExitFn> exits;
    std::vector<pid_t> killed;
    std::vector<std::pair<pid_t, bool>> idles;
    int cgroupsMade = 0;
    int cgroupsRemoved = 0;
};

class FakeIo : public ShaderCompileIo {
 public:
    explicit FakeIo(IoLog* l) : l_(l) {}
    bool prepare(std::string*) override { return true; }
    bool readJob(std::string* text) override {
        *text = l_->job;
        return l_->jobReadable;
    }
    unsigned long long ramBytes() override { return l_->ram; }
    std::string binary() override { return "/usr/bin/thimsy-shaderc"; }
    std::string path(const std::string& abs) override { return abs; }
    bool makeCgroup(unsigned long long memoryMax, bool* limited, std::string* err) override {
        l_->memoryMax = memoryMax;
        *limited = l_->cgroupOk && l_->limited;
        if (!l_->cgroupOk) {
            *err = "no cgroup";
            return false;
        }
        l_->cgroupsMade++;
        return true;
    }
    pid_t start(const CompileJob& job, bool idle, Services::ExitFn onExit) override {
        if (l_->failStart) return -1;
        l_->started.push_back(job);
        l_->startedIdle.push_back(idle);
        l_->exits.push_back(onExit);
        return l_->nextPid++;
    }
    void kill(pid_t pid) override { l_->killed.push_back(pid); }
    long oomKills() override { return l_->cgroupOk ? l_->ooms : -1; }
    long rssKb(pid_t) override { return l_->rss; }
    void setIdle(pid_t pid, bool idle) override { l_->idles.emplace_back(pid, idle); }
    void removeCgroup() override { l_->cgroupsRemoved++; }

 private:
    IoLog* l_;
};

struct ShadercRig : Rig {
    IoLog io;
    ShaderCompileModule* mod = nullptr;

    // io dies before Rig's host would stop the module, which still reaches it.
    ~ShadercRig() {
        if (host) host->stop();
        host.reset();
    }
    void begin() {
        std::unique_ptr<ShaderCompileModule> m(new ShaderCompileModule(std::unique_ptr<ShaderCompileIo>(new FakeIo(&io))));
        mod = m.get();
        start(std::move(m));
    }
    // The n-th started compile ends with this wait status.
    void end(size_t n, int waitStatus) {
        ASSERT_LT(n, io.exits.size());
        io.exits[n](900 + static_cast<pid_t>(n), waitStatus);
    }
    std::string result() { return svc.store().get(ls::kResultKey); }
};

// Only its context, for the system side.
struct CtxModule : Module {
    Context* ctx = nullptr;
    const char* name() const override { return "Ctx"; }
    bool start(Context& c) override {
        ctx = &c;
        return true;
    }
};

int signalled(int sig) { return sig & 0x7f; }   // WIFSIGNALED's encoding

}  // namespace

TEST(ShaderCompilePure, EndOfReadsTheWaitStatus) {
    EXPECT_EQ(endOf(exitStatus(0), Ended::Exited, false).how, Ended::Exited);
    EXPECT_EQ(endOf(exitStatus(2), Ended::Exited, false).code, 2);
    const CompileEnd s = endOf(signalled(SIGSEGV), Ended::Exited, false);
    EXPECT_EQ(s.how, Ended::Signalled);
    EXPECT_EQ(s.code, SIGSEGV);
    EXPECT_EQ(endOf(signalled(SIGKILL), Ended::TimedOut, false).how, Ended::TimedOut);
    EXPECT_EQ(endOf(signalled(SIGKILL), Ended::Exited, true).how, Ended::OutOfMemory);
    EXPECT_EQ(endOf(signalled(SIGKILL), Ended::OutOfMemory, false).how, Ended::OutOfMemory);
    EXPECT_EQ(endOf(exitStatus(126), Ended::Exited, false).how, Ended::NotStarted);
    EXPECT_EQ(endOf(exitStatus(127), Ended::Exited, false).how, Ended::NotStarted);
}

TEST(ShaderCompilePure, RssOfStatus) {
    EXPECT_EQ(rssKbOf("Name:\tthimsy-shaderc\nVmPeak:\t 9000 kB\nVmRSS:\t   12345 kB\n"), 12345);
    EXPECT_EQ(rssKbOf("Name:\tzombie\n"), -1);
}

TEST(ShaderCompile, RunsTheJobWithTheSessionsPathsAndLimits) {
    ShadercRig r;
    r.begin();
    ASSERT_TRUE(r.running("ShaderCompile"));
    EXPECT_EQ(r.result(), "");
    // A job that tries to choose the cache or a limit is refused: those are the session's.
    r.io.job += "cache /tmp/elsewhere\n";
    EXPECT_EQ(r.ask("3:shaderc"), "error:unknown line: cache");
    EXPECT_TRUE(r.io.started.empty());

    r.io.job = "id 7\npreset /data/media/0/RetroArch/shaders/crt.slangp\nroot /data/media/0/RetroArch/shaders\n"
               "panel 640x480\n";
    EXPECT_EQ(r.ask("4:shaderc"), "ok");
    ASSERT_EQ(r.io.started.size(), 1u);
    const CompileJob& j = r.io.started[0];
    EXPECT_EQ(j.binary, "/usr/bin/thimsy-shaderc");
    EXPECT_EQ(j.preset, "/data/media/0/RetroArch/shaders/crt.slangp");
    EXPECT_EQ(j.cacheDir, ls::kCacheDir);
    EXPECT_EQ(j.statusPath, ls::kStatusFile);
    EXPECT_EQ(j.memoryMb, 256);   // 2 GiB of RAM
    EXPECT_EQ(j.panelW, 640);
    EXPECT_EQ(r.io.memoryMax, 256ULL << 20);
    EXPECT_FALSE(r.io.startedIdle[0]);
    EXPECT_GT(r.mod->pid(), 0);

    r.end(0, exitStatus(0));
    EXPECT_EQ(r.result(), "7 exited 0");
    EXPECT_EQ(r.mod->pid(), -1);
    EXPECT_EQ(r.io.cgroupsRemoved, 1);
    r.advance(120000);   // no tick left to time out a compile that has gone
    EXPECT_TRUE(r.io.killed.empty());
}

TEST(ShaderCompile, SmallDevicesGetTheSmallerLimit) {
    ShadercRig r;
    r.io.ram = 1ULL << 30;
    r.begin();
    EXPECT_EQ(r.ask("shaderc"), "ok");
    EXPECT_EQ(r.io.started.at(0).memoryMb, 128);
    EXPECT_EQ(r.io.memoryMax, 128ULL << 20);
}

TEST(ShaderCompile, AnUnreadableJobOrArgumentIsRefused) {
    ShadercRig r;
    r.begin();
    EXPECT_EQ(r.ask("shaderc:x"), "error:shaderc takes no argument");
    r.io.jobReadable = false;
    EXPECT_EQ(r.ask("shaderc"), "error:no job");
    EXPECT_TRUE(r.io.started.empty());
}

// Nano's ids come from its clock and stay within nine digits (ShadeCompile.h jobId, kJobIdMax): the
// largest one runs and its result carries it; one digit more is not a job.
TEST(ShaderCompile, TheLargestJobIdRunsAndALongerOneIsRefused) {
    ShadercRig r;
    r.begin();
    r.io.job = "id " + std::to_string(ls::kJobIdMax) + "\npreset /data/media/0/RetroArch/shaders/crt.slangp\n";
    EXPECT_EQ(r.ask("shaderc"), "ok");
    ASSERT_EQ(r.io.started.size(), 1u);
    r.end(0, exitStatus(0));
    EXPECT_EQ(r.result(), "999999999 exited 0");
    r.io.job = "id 1036800000\npreset /data/media/0/RetroArch/shaders/crt.slangp\n";   // a clock's 12 days
    EXPECT_EQ(r.ask("shaderc"), "error:bad id");
    EXPECT_EQ(r.io.started.size(), 1u);
}

TEST(ShaderCompile, AFailedStartIsNotStarted) {
    ShadercRig r;
    r.io.failStart = true;
    r.begin();
    EXPECT_EQ(r.ask("shaderc"), "ok");
    EXPECT_EQ(r.result(), "7 not_started 0");
    EXPECT_EQ(r.mod->pid(), -1);
}

TEST(ShaderCompile, TimesOutAfterSixtySeconds) {
    ShadercRig r;
    r.begin();
    r.ask("shaderc");
    r.advance(59000);
    EXPECT_TRUE(r.io.killed.empty());
    r.advance(1000);
    ASSERT_EQ(r.io.killed.size(), 1u);
    r.advance(1000);
    EXPECT_EQ(r.io.killed.size(), 1u);   // once
    r.end(0, signalled(SIGKILL));
    EXPECT_EQ(r.result(), "7 timed_out 0");
}

TEST(ShaderCompile, WithoutAMemoryCgroupItWatchesTheRss) {
    ShadercRig r;
    r.io.limited = false;
    r.begin();
    r.ask("shaderc");
    EXPECT_FALSE(r.mod->limitedByCgroup());
    r.io.rss = 256 * 1024;   // at the limit: kept
    r.advance(1000);
    EXPECT_TRUE(r.io.killed.empty());
    r.io.rss = 256 * 1024 + 1;
    r.advance(1000);
    ASSERT_EQ(r.io.killed.size(), 1u);
    r.end(0, signalled(SIGKILL));
    EXPECT_EQ(r.result(), "7 out_of_memory 0");
}

TEST(ShaderCompile, NoCgroupAtAllStillRunsUnderTheRssWatch) {
    ShadercRig r;
    r.io.cgroupOk = false;
    r.begin();
    EXPECT_EQ(r.ask("shaderc"), "ok");
    EXPECT_EQ(r.io.started.size(), 1u);
    EXPECT_TRUE(r.svc.logged("watching its RSS"));
    r.io.rss = 1 << 30;
    r.advance(1000);
    EXPECT_EQ(r.io.killed.size(), 1u);
}

TEST(ShaderCompile, TheCgroupsOomKillIsOutOfMemory) {
    ShadercRig r;
    r.io.ooms = 2;   // from earlier runs
    r.begin();
    r.ask("shaderc");
    r.io.rss = 1 << 30;   // memory.max holds it: no RSS kill
    r.advance(1000);
    EXPECT_TRUE(r.io.killed.empty());
    r.io.ooms = 3;
    r.end(0, signalled(SIGKILL));
    EXPECT_EQ(r.result(), "7 out_of_memory 0");
}

TEST(ShaderCompile, IdleWhileAGameRuns) {
    ShadercRig r;
    r.begin();
    r.svc.gamePgidValue = 4321;
    r.ask("shaderc");
    EXPECT_TRUE(r.io.startedIdle.at(0));
    EXPECT_TRUE(r.mod->idle());
    r.svc.gamePgidValue = 0;
    r.advance(1000);
    ASSERT_EQ(r.io.idles.size(), 1u);
    EXPECT_FALSE(r.io.idles[0].second);
    r.svc.gamePgidValue = 4400;
    r.advance(1000);
    ASSERT_EQ(r.io.idles.size(), 2u);
    EXPECT_TRUE(r.io.idles[1].second);
}

// The system side: the least share for its session while a game runs, the job's own afterwards.
TEST(ShaderCompile, ItsSessionGivesWayToAGame) {
    EXPECT_EQ(sessionNice(true, 10), 19);
    EXPECT_EQ(sessionNice(false, 10), 10);
    // A process that leads a session of its own.
    SpawnSpec sleeper;
    sleeper.argv = {"sleep", "60"};
    const pid_t pid = spawn(sleeper);
    ASSERT_GT(pid, 0);
    for (int i = 0; i < 500 && getsid(pid) != pid; ++i) usleep(10000);
    Rig r;
    CtxModule* mod = new CtxModule;
    r.start(std::unique_ptr<Module>(mod));
    CompileJob job;
    job.binary = "/tools/thimsy-shaderc";
    job.nice = 10;
    const std::unique_ptr<ShaderCompileIo> io = makeShaderCompileIo(*mod->ctx);
    ASSERT_GT(io->start(job, true, nullptr), 0);
    EXPECT_EQ(r.svc.spawned.back().nice, 10);
    EXPECT_EQ(r.svc.spawned.back().sessionNice, 19);
    ASSERT_GT(io->start(job, false, nullptr), 0);
    EXPECT_EQ(r.svc.spawned.back().sessionNice, 10);
    const std::string file = "/proc/" + std::to_string(pid) + "/autogroup";
    r.svc.write(file, "");
    io->setIdle(pid, true);
    EXPECT_EQ(r.svc.read(file), "19");
    r.svc.write(file, "");
    io->setIdle(pid, false);
    EXPECT_EQ(r.svc.read(file), "10");
    kill(pid, SIGKILL);
    int st = 0;
    EXPECT_TRUE(waitChild(pid, 5000, &st));
}

TEST(ShaderCompile, ANewerJobReplacesTheRunningOne) {
    ShadercRig r;
    r.begin();
    r.ask("shaderc");
    r.io.job = "id 8\npreset /a.slangp\n";
    EXPECT_EQ(r.ask("shaderc"), "ok");
    EXPECT_TRUE(r.mod->queued());
    ASSERT_EQ(r.io.killed.size(), 1u);
    // A third before the first has gone: the second is dropped, under its own id.
    r.io.job = "id 9\npreset /b.slangp\n";
    EXPECT_EQ(r.ask("shaderc"), "ok");
    EXPECT_EQ(r.result(), "8 not_started 0");
    EXPECT_EQ(r.io.killed.size(), 1u);
    EXPECT_EQ(r.io.started.size(), 1u);

    r.end(0, signalled(SIGKILL));
    ASSERT_EQ(r.io.started.size(), 2u);
    EXPECT_EQ(r.io.started[1].preset, "/b.slangp");
    EXPECT_FALSE(r.mod->queued());
    r.end(1, exitStatus(1));
    EXPECT_EQ(r.result(), "9 exited 1");
}

// A preset on a drive or share that stops answering: shaderc waits in the kernel, where SIGKILL does
// not reach it. Its job still ends as timed out, and the next preset compiles.
TEST(ShaderCompile, AKilledCompileThatDoesNotGoStillEndsItsJob) {
    ShadercRig r;
    r.begin();
    r.ask("shaderc");
    r.advance(60000);
    ASSERT_EQ(r.io.killed.size(), 1u);
    r.advance(ShaderCompileModule::kKillWaitMs - 1);
    EXPECT_EQ(r.result(), "");
    r.advance(1000);
    EXPECT_EQ(r.result(), "7 timed_out 0");
    EXPECT_EQ(r.mod->pid(), -1);

    r.io.job = "id 8\npreset /a.slangp\n";
    EXPECT_EQ(r.ask("shaderc"), "ok");
    ASSERT_EQ(r.io.started.size(), 2u);
    EXPECT_EQ(r.mod->pid(), 901);
    // The first one goes at last: that says nothing about the job that runs now.
    r.end(0, signalled(SIGKILL));
    EXPECT_EQ(r.result(), "7 timed_out 0");
    EXPECT_EQ(r.mod->pid(), 901);
    r.end(1, exitStatus(0));
    EXPECT_EQ(r.result(), "8 exited 0");
}

// The same, with the next preset picked by a Nano that restarted while the first one hung.
TEST(ShaderCompile, AJobThatWaitsForAKilledCompileStartsWithoutIt) {
    ShadercRig r;
    r.begin();
    r.ask("shaderc");
    r.io.job = "id 8\npreset /a.slangp\n";
    EXPECT_EQ(r.ask("shaderc"), "ok");
    ASSERT_EQ(r.io.killed.size(), 1u);
    r.advance(1000);
    EXPECT_EQ(r.io.started.size(), 1u);
    r.advance(ShaderCompileModule::kKillWaitMs);
    ASSERT_EQ(r.io.started.size(), 2u);
    EXPECT_EQ(r.io.started[1].preset, "/a.slangp");
    EXPECT_FALSE(r.mod->queued());
    EXPECT_EQ(r.result(), "7 signalled 9");
    r.end(1, exitStatus(0));
    EXPECT_EQ(r.result(), "8 exited 0");
}

// Each one left keeps its memory: with two of them a job is refused at once, until one has gone.
TEST(ShaderCompile, WithTwoKilledCompilesLeftAJobIsNotStarted) {
    ShadercRig r;
    r.begin();
    for (int i = 0; i < 2; ++i) {
        EXPECT_EQ(r.ask("shaderc"), "ok");
        r.advance(60000);
        r.advance(ShaderCompileModule::kKillWaitMs);
    }
    ASSERT_EQ(r.io.started.size(), 2u);
    r.io.job = "id 9\npreset /a.slangp\n";
    EXPECT_EQ(r.ask("shaderc"), "ok");
    EXPECT_EQ(r.result(), "9 not_started 0");
    EXPECT_EQ(r.io.started.size(), 2u);
    r.end(0, signalled(SIGKILL));
    r.io.job = "id 10\npreset /a.slangp\n";
    EXPECT_EQ(r.ask("shaderc"), "ok");
    ASSERT_EQ(r.io.started.size(), 3u);
    r.end(2, exitStatus(0));
    EXPECT_EQ(r.result(), "10 exited 0");
}

// The module's own system side, on the fake tree. A session that crashed left a compile running,
// with nobody to end it after 60 s: the next session kills what is in its cgroup.
TEST(ShaderCompile, ACompileAnEarlierSessionLeftIsKilledAtStart) {
    Rig r;
    ASSERT_TRUE(r.svc.write("/sys/fs/cgroup/thimsy/shaderc/cgroup.kill", ""));
    r.start(makeShaderCompileModule());
    ASSERT_TRUE(r.running("ShaderCompile"));
    EXPECT_EQ(r.svc.read("/sys/fs/cgroup/thimsy/shaderc/cgroup.kill"), "1");
}

// While a killed compile still holds the first cgroup (here: a file that rmdir cannot remove), the
// next one gets the second, with its memory limit.
TEST(ShaderCompile, TheNextCompileKeepsItsMemoryLimitBesideAKilledOne) {
    Rig r;
    ASSERT_TRUE(r.svc.write("/sys/fs/cgroup/cgroup.controllers", "cpu io memory pids\n"));
    ASSERT_TRUE(r.svc.write("/sys/fs/cgroup/thimsy/shaderc", "in use"));
    r.start(makeShaderCompileModule());
    ASSERT_TRUE(r.svc.write(ls::kJobFile, "id 7\npreset /a.slangp\n"));
    EXPECT_EQ(r.ask("shaderc"), "ok");
    ASSERT_EQ(r.svc.spawned.size(), 1u);
    const std::string max = r.svc.read("/sys/fs/cgroup/thimsy/shaderc-2/memory.max");
    EXPECT_TRUE(max == std::to_string(256ULL << 20) || max == std::to_string(128ULL << 20)) << max;
    EXPECT_FALSE(r.svc.logged("watching its RSS"));
}

TEST(ShaderCompile, StopKillsTheRunningCompile) {
    ShadercRig r;
    r.begin();
    r.ask("shaderc");
    r.host->stop();
    EXPECT_EQ(r.io.killed.size(), 1u);
    r.host.reset();
}

TEST(ShaderCompile, AStaleResultIsClearedAtStart) {
    ShadercRig r;
    r.svc.store().set(ls::kResultKey, "3 exited 0");
    r.begin();
    EXPECT_EQ(r.result(), "");
}

// ---- The helper cgroup on the fake tree --------------------------------------------------------

TEST(HelperCgroup, MadeWithMemoryMaxWhenTheControllerIsThere) {
    FakeServices svc;
    const std::string mount = svc.root() + "/sys/fs/cgroup";
    CgroupTree tree(mount, true);
    std::string err;
    ASSERT_TRUE(tree.ensureMounted(svc.root() + "/proc/self/mounts", &err)) << err;
    bool limited = true;
    ASSERT_TRUE(tree.makeHelper("shaderc", 128ULL << 20, &limited, &err)) << err;
    EXPECT_FALSE(limited);   // no memory controller in cgroup.controllers
    EXPECT_EQ(tree.oomKills(tree.helperDir("shaderc")), 0);

    ASSERT_TRUE(svc.write("/sys/fs/cgroup/cgroup.controllers", "cpu io memory pids\n"));
    ASSERT_TRUE(tree.makeHelper("shaderc", 128ULL << 20, &limited, &err)) << err;   // the old one is replaced
    EXPECT_TRUE(limited);
    EXPECT_EQ(svc.read("/sys/fs/cgroup/thimsy/shaderc/memory.max"), std::to_string(128ULL << 20));
    ASSERT_TRUE(svc.write("/sys/fs/cgroup/thimsy/shaderc/memory.events", "low 0\nhigh 0\nmax 4\noom 1\noom_kill 1\n"));
    EXPECT_EQ(tree.oomKills(tree.helperDir("shaderc")), 1);
    // Not a launch.
    EXPECT_TRUE(tree.launches().empty());

    ASSERT_TRUE(tree.removeDir(tree.helperDir("shaderc"), &err)) << err;
    struct stat st;
    EXPECT_NE(stat(tree.helperDir("shaderc").c_str(), &st), 0);
    EXPECT_EQ(tree.oomKills(tree.helperDir("shaderc")), -1);
}

TEST(HelperCgroup, RefusesALaunchNameOrAPath) {
    FakeServices svc;
    CgroupTree tree(svc.root() + "/sys/fs/cgroup", true);
    std::string err;
    ASSERT_TRUE(tree.ensureMounted(svc.root() + "/proc/self/mounts", &err));
    bool limited = false;
    EXPECT_FALSE(tree.makeHelper("launch-3", 1, &limited, &err));
    EXPECT_FALSE(tree.makeHelper("a/b", 1, &limited, &err));
    EXPECT_FALSE(tree.makeHelper("", 1, &limited, &err));
}
