// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/ShaderCompile.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <sys/wait.h>
#include <unistd.h>

#include <sstream>
#include <utility>
#include <vector>

#include "core/LaunchViews.h"
#include "io/Cgroup.h"
#include "io/Privileges.h"
#include "io/Proc.h"
#include "io/RunPaths.h"
#include "modules/Launch.h"
#include "thimsy/atomic_file.h"
#include "thimsy/session_weight.h"

namespace thimsy {
namespace session {

namespace ls = shade::linuxsession;
using shade::CompileEnd;
using shade::CompileJob;
using shade::Ended;

namespace shadercompile {

CompileEnd endOf(int waitStatus, Ended killedFor, bool oomKill) {
    CompileEnd e;
    if (killedFor == Ended::TimedOut || killedFor == Ended::OutOfMemory) {
        e.how = killedFor;
    } else if (oomKill) {
        e.how = Ended::OutOfMemory;
    } else if (WIFSIGNALED(waitStatus)) {
        e.how = Ended::Signalled;
        e.code = WTERMSIG(waitStatus);
    } else {
        const int code = WIFEXITED(waitStatus) ? WEXITSTATUS(waitStatus) : 0;
        // Proc.h: 126 is the child failing before exec (preExec), 127 the exec itself. shaderc's own
        // codes are 0, 1, 2 and 64.
        if (code == 126 || code == 127) {
            e.how = Ended::NotStarted;
            e.code = code;
        } else {
            e.how = Ended::Exited;
            e.code = code;
        }
    }
    return e;
}

int sessionNice(bool idle, int jobNice) { return idle ? kLeastSessionNice : jobNice; }

long rssKbOf(const std::string& text) {
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (line.compare(0, 6, "VmRSS:") != 0) continue;
        std::istringstream f(line.substr(6));
        long kb = -1;
        if (f >> kb) return kb;
    }
    return -1;
}

}  // namespace shadercompile

using namespace shadercompile;

namespace {

// ---- The system side -------------------------------------------------------------------------

class SystemShaderCompileIo : public ShaderCompileIo {
 public:
    explicit SystemShaderCompileIo(Context& ctx)
        : ctx_(ctx), fake_(ctx.fakeHw()), tree_(ctx.path(launch::kCgroupMount), ctx.fakeHw()) {}

    bool prepare(std::string* err) override {
        // A compile that a crashed session left has nobody to end it at its time limit.
        for (const char* name : kCgroupNames) {
            std::string ignored;   // no such cgroup, nearly always
            tree_.kill(tree_.helperDir(name), &ignored);
        }
        const std::string dir = ctx_.path(ls::kRunDir);
        if (!kRunAsNano || fake_) {
            if (makeDirs(dir, 0755)) return true;
            *err = "make " + dir + ": " + strerror(errno);
            return false;
        }
        // Nano's folder, in /run/thimsy where nano can replace a folder it owns: given through its
        // own descriptor at every start, so a link left in its place is refused (io/RunPaths.h).
        const std::string parent = dir.substr(0, dir.rfind('/'));
        if (!makeDirs(parent, 0755)) {
            *err = "make " + parent + ": " + strerror(errno);
            return false;
        }
        return ownDir(dir, kNanoUid, kNanoGid, 0755, err);
    }

    bool readJob(std::string* text) override {
        // Nano's folder and Nano's file: neither is followed when it is a link, and a FIFO or a
        // device in the job's place is refused without waiting on it, so nothing nano leaves there
        // holds the session's loop or makes root read another file. No job is 64 KiB long.
        std::string why;
        const std::string job = ls::kJobFile;
        const std::string dir = ls::kRunDir;
        return job.compare(0, dir.size() + 1, dir + "/") == 0 &&
               readRegularIn(ctx_.path(dir), job.substr(dir.size() + 1), 64 * 1024, text, &why);
    }

    unsigned long long ramBytes() override {
        struct sysinfo si;
        if (sysinfo(&si) != 0) return 0;   // the smaller limit
        return static_cast<unsigned long long>(si.totalram) * si.mem_unit;
    }

    std::string binary() override { return fake_ ? ctx_.tool("thimsy-shaderc") : ls::kBinary; }

    std::string path(const std::string& abs) override { return ctx_.path(abs); }

    bool makeCgroup(unsigned long long memoryMax, bool* limited, std::string* err) override {
        dir_.clear();
        *limited = false;
        if (!tree_.ensureMounted(ctx_.path("/proc/self/mounts"), err)) return false;
        for (const char* name : kCgroupNames) {
            if (!tree_.makeHelper(name, memoryMax, limited, err)) continue;   // a killed one is still in it
            dir_ = tree_.helperDir(name);
            return true;
        }
        return false;
    }

    pid_t start(const CompileJob& job, bool idle, Services::ExitFn onExit) override {
        SpawnSpec s;
        s.argv.push_back(job.binary);
        for (const std::string& a : shade::shadercArgs(job)) s.argv.push_back(a);
        s.env = nanoHomeEnvironment(ctx_.path(""));   // it runs as Nano's user
        s.newSession = true;   // its own process group, so a kill reaches all of it
        s.nice = nice_ = job.nice;
        s.sessionNice = sessionNice(idle, nice_);
        s.oomScoreAdj = kOomScoreAdj;
        s.ioprioIdle = true;
        const std::string stderrPath = ctx_.path(ls::kStderrFile);
        const std::string procs = dir_.empty() || fake_ ? std::string() : dir_ + "/cgroup.procs";
        const bool fake = fake_;
        s.preExec = [stderrPath, procs, idle, fake](std::string* err) -> bool {
            if (!procs.empty() && !CgroupTree::joinSelf(procs.c_str())) {
                *err = std::string("join the shaderc cgroup: ") + strerror(errno);
                return false;
            }
            if (idle) {
                struct sched_param p;
                memset(&p, 0, sizeof p);
                sched_setscheduler(0, SCHED_IDLE, &p);
            }
            if (!fake && !dropPrivileges(kRunAsNano, kNanoUid, kNanoGid, err)) return false;
            // As Nano's user, so a link Nano left there is followed with Nano's rights only.
            const int fd = open(stderrPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
            if (fd < 0) {
                *err = "open " + stderrPath + ": " + strerror(errno);
                return false;
            }
            if (dup2(fd, 2) < 0) {
                *err = std::string("dup2: ") + strerror(errno);
                close(fd);
                return false;
            }
            close(fd);
            return true;
        };
        return ctx_.spawn(std::move(s), std::move(onExit));
    }

    void kill(pid_t pid) override {
        if (!dir_.empty()) {
            std::string ignored;
            tree_.kill(dir_, &ignored);
            if (!fake_) {
                for (pid_t p : tree_.procs(dir_)) ::kill(p, SIGKILL);   // before 5.14's cgroup.kill
            }
        }
        if (pid > 1 && !fake_) ::kill(-pid, SIGKILL);
    }

    long oomKills() override { return dir_.empty() ? -1 : tree_.oomKills(dir_); }

    long rssKb(pid_t pid) override {
        std::string text;
        if (!readFile(ctx_.path("/proc/" + std::to_string(pid) + "/status"), &text)) return -1;
        return rssKbOf(text);
    }

    void setIdle(pid_t pid, bool idle) override {
        if (pid <= 1) return;
        setSessionNice(pid, sessionNice(idle, nice_), ctx_.path(""));
        if (fake_) return;
        // Every thread: a policy is per thread.
        const std::string taskDir = "/proc/" + std::to_string(pid) + "/task";
        DIR* d = opendir(taskDir.c_str());
        if (!d) return;
        struct sched_param p;
        memset(&p, 0, sizeof p);
        while (struct dirent* e = readdir(d)) {
            const int tid = atoi(e->d_name);
            if (tid > 0) sched_setscheduler(tid, idle ? SCHED_IDLE : SCHED_OTHER, &p);
        }
        closedir(d);
    }

    void removeCgroup() override {
        if (dir_.empty()) return;
        std::string why;
        if (!tree_.removeDir(dir_, &why)) ctx_.log("shaderc cgroup: " + why);
        dir_.clear();
    }

 private:
    Context& ctx_;
    const bool fake_;
    CgroupTree tree_;
    std::string dir_;
    int nice_ = 0;   // the running job's
};

}  // namespace

std::unique_ptr<ShaderCompileIo> makeShaderCompileIo(Context& ctx) {
    return std::unique_ptr<ShaderCompileIo>(new SystemShaderCompileIo(ctx));
}

// ---- The module --------------------------------------------------------------------------------

ShaderCompileModule::ShaderCompileModule(std::unique_ptr<ShaderCompileIo> io) : io_(std::move(io)) {}

void ShaderCompileModule::declare(Declarations& d) { d.verb(ls::kVerb); }

bool ShaderCompileModule::start(Context& ctx) {
    if (!io_) io_ = makeShaderCompileIo(ctx);
    std::string why;
    if (!io_->prepare(&why)) ctx.log(why);   // a request then fails on the job
    // A result from a session before names a job no Nano waits for now.
    ctx.store().set(ls::kResultKey, "");
    return true;
}

void ShaderCompileModule::stop(Context& ctx) {
    ctx.cancelTimer(kTick);
    haveNext_ = false;
    if (pid_ > 0) io_->kill(pid_);
}

std::string ShaderCompileModule::onRequest(Context& ctx, const Request& r) {
    if (!r.arg.empty()) return "error:shaderc takes no argument";
    std::string text;
    if (!io_->readJob(&text)) return "error:no job";
    CompileJob fromNano;
    unsigned long id = 0;
    std::string why;
    if (!ls::jobParse(text, &fromNano, &id, &why)) {
        ctx.log("refused a job: " + why);
        return "error:" + why;
    }
    CompileJob job = ls::linuxJob(fromNano, io_->binary(), io_->ramBytes());
    job.cacheDir = io_->path(job.cacheDir);
    job.metaPath = io_->path(job.metaPath);
    job.statusPath = io_->path(job.statusPath);
    if (pid_ > 0) {
        // The newer job wins; this one starts when the running one has gone.
        if (haveNext_) {
            CompileEnd dropped;
            dropped.how = Ended::NotStarted;
            publish(ctx, nextId_, dropped);
        }
        next_ = job;
        nextId_ = id;
        haveNext_ = true;
        if (!killSent_) {
            ctx.log("job " + std::to_string(id) + " replaces job " + std::to_string(id_));
            sendKill(ctx);
        }
        return "ok";
    }
    begin(ctx, job, id);
    return "ok";
}

void ShaderCompileModule::begin(Context& ctx, const CompileJob& job, unsigned long id) {
    if (stuck_ >= kStuckMax) {
        ctx.log("job " + std::to_string(id) + " not started: " + std::to_string(stuck_) +
                " killed shaderc processes have not gone");
        CompileEnd e;
        e.how = Ended::NotStarted;
        publish(ctx, id, e);
        return;
    }
    id_ = id;
    killedFor_ = Ended::Exited;
    killSent_ = false;
    timeoutMs_ = job.timeoutMs;
    memoryKb_ = static_cast<long>(job.memoryMb) * 1024;
    std::string why;
    if (!io_->makeCgroup(static_cast<unsigned long long>(job.memoryMb) * 1024ULL * 1024ULL, &limited_, &why)) {
        ctx.log("no cgroup for shaderc (" + why + "): watching its RSS instead");
        limited_ = false;
    }
    oomBase_ = io_->oomKills();
    idle_ = ctx.gamePgid() > 0;
    startedAt_ = ctx.now();
    pid_ = io_->start(job, idle_, [this, &ctx](pid_t pid, int status) { ended(ctx, pid, status); });
    if (pid_ <= 0) {
        pid_ = -1;
        io_->removeCgroup();
        ctx.log("could not start shaderc for job " + std::to_string(id));
        CompileEnd e;
        e.how = Ended::NotStarted;
        publish(ctx, id, e);
        return;
    }
    ctx.log("job " + std::to_string(id) + ": shaderc " + std::to_string(pid_) + " for " + job.preset +
            (limited_ ? "" : " (RSS watch)") + (idle_ ? " (idle: a game runs)" : ""));
    ctx.setTimerIn(kTick, kTickMs);
}

void ShaderCompileModule::sendKill(Context& ctx) {
    killSent_ = true;
    killedAt_ = ctx.now();
    io_->kill(pid_);
}

void ShaderCompileModule::onTimer(Context& ctx, int id) {
    if (id != kTick || pid_ <= 0) return;
    if (!killSent_) {
        if (ctx.now() - startedAt_ >= timeoutMs_) {
            ctx.log("job " + std::to_string(id_) + ": shaderc passed " + std::to_string(timeoutMs_ / 1000) + " s");
            killedFor_ = Ended::TimedOut;
            sendKill(ctx);
        } else if (!limited_) {
            const long kb = io_->rssKb(pid_);
            if (kb > memoryKb_) {
                ctx.log("job " + std::to_string(id_) + ": shaderc's RSS " + std::to_string(kb) + " KiB passed " +
                        std::to_string(memoryKb_) + " KiB");
                killedFor_ = Ended::OutOfMemory;
                sendKill(ctx);
            }
        }
    } else if (ctx.now() - killedAt_ >= kKillWaitMs) {
        // It waits in the kernel, for a failing drive or a share that does not answer. Nothing of
        // shaderc runs again, so its job ends here and the next one need not wait for the drive.
        ctx.log("job " + std::to_string(id_) + ": killed shaderc " + std::to_string(pid_) + " has not gone");
        stuck_++;
        finish(ctx, endOf(SIGKILL, killedFor_, false));
        return;
    }
    const bool idle = ctx.gamePgid() > 0;
    if (idle != idle_) {
        idle_ = idle;
        io_->setIdle(pid_, idle_);
    }
    ctx.setTimerIn(kTick, kTickMs);
}

void ShaderCompileModule::ended(Context& ctx, pid_t pid, int waitStatus) {
    if (pid != pid_) {   // one given up on: its job has its result already
        if (stuck_ > 0) stuck_--;
        ctx.log("killed shaderc " + std::to_string(pid) + " has gone");
        return;
    }
    const long ooms = io_->oomKills();
    const bool oom = oomBase_ >= 0 && ooms > oomBase_;
    // A replaced job reads as signalled: Nano no longer waits for its id.
    finish(ctx, endOf(waitStatus, killedFor_, oom));
}

// The running job has ended: its result, and the job that waited for it.
void ShaderCompileModule::finish(Context& ctx, const CompileEnd& end) {
    ctx.cancelTimer(kTick);
    pid_ = -1;
    io_->removeCgroup();
    publish(ctx, id_, end);
    if (haveNext_) {
        haveNext_ = false;
        begin(ctx, next_, nextId_);
    }
}

void ShaderCompileModule::publish(Context& ctx, unsigned long id, const CompileEnd& end) {
    const std::string value = ls::resultValue(id, end);
    ctx.log("result " + value);
    ctx.store().set(ls::kResultKey, value);
}

std::unique_ptr<Module> makeShaderCompileModule() {
    return std::unique_ptr<Module>(new ShaderCompileModule());
}

}  // namespace session
}  // namespace thimsy
