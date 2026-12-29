// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The ShaderCompile module (SHADER-CUSTOM, W40-D6b; docs/linux/slang-global-shaders.md 4.10;
// linux/docs/session.md "Shader compiles"; DECISIONS.md CU-W40-D6-2): runs thimsy-shaderc for Nano's
// Custom shader rows. The policy (when to compile, the cache lookup, what the result means) is
// Nano's shared nano/shade/ShadeCompile.h, the same on every build; this module is only the Linux
// spawn behind it, nanoplat's spawnShaderCompiler.
//
//   - Nano writes /run/thimsy/shaderc/job (ShadeCompile.h's linuxsession::jobText: an id, the
//     preset, the roots, the built-in bundles, the panel) and sends the request "shaderc". The job
//     carries only what Nano chooses; the cache, the files it writes and every limit are fixed here
//     (linuxJob), so a job cannot point shaderc at another cache or lift a limit.
//   - The answer is "ok" once the job is read and started (or queued, below), "error:<why>" for a
//     job that cannot be read. Every job Nano can name by its id ends with
//     sys.thimsy.shaderc.result = "<id> <how> <code>" (resultValue), which Nano polls for its id;
//     shaderc's stderr is in /run/thimsy/shaderc/stderr and its status file beside it, both for Nano
//     to read (the session reads neither).
//   - One compile at a time. A job while one runs replaces it: the running one is killed (its
//     result is still published under its own id, which Nano no longer waits for) and the new one
//     starts when it has gone. Nano's launcher sends one at a time anyway; this covers a Nano that
//     restarted mid-compile.
//   - A kill that does not take: a shaderc waiting in the kernel for a failing drive or a share that
//     does not answer dies only when that wait ends. kKillWaitMs after the kill its job gets its
//     result all the same and the next one may start, in the second cgroup name while the first is
//     held. With kStuckMax such processes left, a job is answered not_started at once.
//   - Limits (4.10): its own cgroup /sys/fs/cgroup/thimsy/shaderc with memory.max 256 MiB (128 MiB
//     on a device with 1.5 GiB of RAM or less) and memory.swap.max 0; without the memory
//     controller, its RSS is looked at every second instead and it is killed past the same limit
//     (shaderc's own --max-mem, RLIMIT_DATA, is there in both cases). Killed after 60 s. nice 10,
//     idle I/O, oom_score_adj 500, and whenever a game runs SCHED_IDLE and the least share for its
//     session (sessionNice; looked at on start and every second).
//   - It runs as Nano's user, as Syncthing does (io/Privileges.h): uid 0 without any capability
//     until OA-27's switch, then nano. /run/thimsy/shaderc is given to nano then.
//   - How it ended: exited with its code; killed at 60 s: timed_out; a memory.events oom_kill, or
//     the RSS watch: out_of_memory; another signal: signalled with the signal; 126 or 127 (the
//     sandbox or the exec failed before shaderc ran) and a spawn that failed: not_started.
//
// Fake hardware (--fake-hw): the tool directory's thimsy-shaderc, as the session's user, no cgroup
// join and no privilege drop; the cgroup is still made under the fake root so the tests see it.
//
// Nothing per frame: a 1 s timer runs only while a compile runs. The module includes the
// linuxsession part of ShadeCompile.h (Apache-2.0 OR MIT, used here under MIT; the session's I5).
#pragma once

#include <sys/types.h>

#include <memory>
#include <string>

#include "core/Accounts.h"
#include "core/Module.h"
#include "shade/ShadeCompile.h"

namespace thimsy {
namespace session {

std::unique_ptr<Module> makeShaderCompileModule();

namespace shadercompile {

// The helper cgroup's names under /sys/fs/cgroup/thimsy: the second is for a compile that starts
// while a killed one still holds the first (kStuckMax).
constexpr const char* kCgroupNames[] = {"shaderc", "shaderc-2"};
// Nano's user (OA-27; core/Accounts.h), as Syncthing's.
using session::kNanoGid;
using session::kNanoUid;
constexpr bool kRunAsNano = true;   // OA-27's switch (W40-D14c)
constexpr int kOomScoreAdj = 500;

// How a child's end reads: waitStatus from waitpid; killedFor is Ended::TimedOut or
// Ended::OutOfMemory when the module killed it for that, else Ended::Exited; oomKill: the cgroup's
// oom_kill count went up while it ran.
shade::CompileEnd endOf(int waitStatus, shade::Ended killedFor, bool oomKill);

// The nice value of shaderc's session (io/Proc.h): the least there is while a game runs, else the job's.
int sessionNice(bool idle, int jobNice);

// VmRSS in KiB from /proc/<pid>/status text; -1 when it has none.
long rssKbOf(const std::string& statusText);

}  // namespace shadercompile

// The system side, so the tests can give a fake.
class ShaderCompileIo {
 public:
    virtual ~ShaderCompileIo() = default;
    // Kills a compile that an earlier session left (one that crashed), and makes the run folder
    // (Nano's once OA-27's switch is on). False with *err when the folder cannot be made.
    virtual bool prepare(std::string* err) = 0;
    // The job file's text, not through a link; false when it cannot be read.
    virtual bool readJob(std::string* text) = 0;
    virtual unsigned long long ramBytes() = 0;
    virtual std::string binary() = 0;
    // A path the session chooses, as it is seen from here (the fake hardware's root before it).
    virtual std::string path(const std::string& abs) = 0;
    // The cgroup for one compile: *limited when memory.max holds the limit. False (with *err) when
    // no cgroup could be made (the compile then runs without one, under the RSS watch).
    virtual bool makeCgroup(unsigned long long memoryMax, bool* limited, std::string* err) = 0;
    // Starts shaderc for job (argv: binary, then shadercArgs), in the cgroup when one was made,
    // at the lowest priority from the start when idle. Its pid, or -1.
    virtual pid_t start(const shade::CompileJob& job, bool idle, Services::ExitFn onExit) = 0;
    // SIGKILL to all of it: the cgroup's processes and its process group.
    virtual void kill(pid_t pid) = 0;
    // memory.events' oom_kill of the cgroup; -1 without one.
    virtual long oomKills() = 0;
    // Its RSS in KiB; -1 when it has gone.
    virtual long rssKb(pid_t pid) = 0;
    // The lowest priority, or the job's again.
    virtual void setIdle(pid_t pid, bool idle) = 0;
    // Removes the cgroup once its processes have gone.
    virtual void removeCgroup() = 0;
};

// The device's or, with ctx.fakeHw(), the fake hardware's. ctx must outlive it.
std::unique_ptr<ShaderCompileIo> makeShaderCompileIo(Context& ctx);

class ShaderCompileModule : public Module {
 public:
    static constexpr Ms kTickMs = 1000;
    static constexpr Ms kKillWaitMs = 5000;   // for a killed shaderc to go, before its job ends without it
    static constexpr int kStuckMax = 2;       // killed ones still there: no compile starts beside them

    // io: nullptr makes the device's (or the fake hardware's) at start; tests give their own.
    explicit ShaderCompileModule(std::unique_ptr<ShaderCompileIo> io = nullptr);

    const char* name() const override { return "ShaderCompile"; }
    void declare(Declarations& d) override;
    bool start(Context& ctx) override;
    void stop(Context& ctx) override;
    std::string onRequest(Context& ctx, const Request& r) override;
    void onTimer(Context& ctx, int id) override;

    // For tests.
    pid_t pid() const { return pid_; }
    bool idle() const { return idle_; }
    bool queued() const { return haveNext_; }
    bool limitedByCgroup() const { return limited_; }

 private:
    enum Timer { kTick = 1 };

    void begin(Context& ctx, const shade::CompileJob& job, unsigned long id);
    void sendKill(Context& ctx);
    void ended(Context& ctx, pid_t pid, int waitStatus);
    void finish(Context& ctx, const shade::CompileEnd& end);
    void publish(Context& ctx, unsigned long id, const shade::CompileEnd& end);

    std::unique_ptr<ShaderCompileIo> io_;
    pid_t pid_ = -1;
    unsigned long id_ = 0;
    Ms startedAt_ = 0;
    int timeoutMs_ = 0;
    long memoryKb_ = 0;
    bool limited_ = false;       // memory.max holds the limit (else the RSS watch)
    long oomBase_ = 0;           // oom_kill at the start
    bool idle_ = false;
    shade::Ended killedFor_ = shade::Ended::Exited;
    bool killSent_ = false;
    Ms killedAt_ = 0;
    int stuck_ = 0;              // killed, given up on (kKillWaitMs), and not gone yet
    // The job that replaces the running one, started when it has gone.
    bool haveNext_ = false;
    shade::CompileJob next_;
    unsigned long nextId_ = 0;
};

}  // namespace session
}  // namespace thimsy
