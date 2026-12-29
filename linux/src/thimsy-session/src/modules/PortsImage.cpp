// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/PortsImage.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <set>
#include <utility>
#include <vector>

#include "core/VolumePolicy.h"
#include "io/Loop.h"
#include "io/PortsImageIo.h"
#include "io/Proc.h"
#include "modules/Battery.h"
#include "modules/Launch.h"
#include "thimsy/atomic_file.h"
#include "thimsy/json.h"

namespace thimsy {
namespace session {
namespace portsimage {

bool needsPorts(const GameInfo& game, Goal* goal) {
    if (game.kind == "port") {
        *goal = Goal::Port;
        return true;
    }
    if (game.definition == kBrowserDefinition) {
        *goal = Goal::Browser;
        return true;
    }
    return false;
}

bool portsParked(const std::string& parkedJson) {
    json::Value list;
    if (!json::parse(parkedJson, &list) || !list.isArray()) return false;
    for (const json::Value& v : list.elements()) {
        const json::Value* d = v.find("definition");
        if (d && d->isString() && (d->asString() == kPortDefinition || d->asString() == kBrowserDefinition)) return true;
    }
    return false;
}

namespace {

// For a child that never executes a program: the session's descriptors (the display, the pads, the sockets)
// are its own to close, and a copy held here for minutes would keep them open.
void closeInherited() {
    DIR* d = opendir("/proc/self/fd");
    if (!d) return;
    std::vector<int> fds;
    while (struct dirent* e = readdir(d)) {
        const int fd = atoi(e->d_name);   // "." and "..": 0
        if (fd > 2 && fd != dirfd(d)) fds.push_back(fd);
    }
    closedir(d);
    for (int fd : fds) close(fd);
}

constexpr int kTimerJob = 1;
constexpr int kTimerAttach = 2;
constexpr int kTimerWaited = 3;

class DeviceSystem : public PortsSystem {
 public:
    explicit DeviceSystem(Context& ctx) : ctx_(ctx) {}

    std::string mountedImage() override { return imageAtPorts(); }

    bool hasImage(const Drive& d) override {
        struct stat st;
        return lstat(imageOn(d).c_str(), &st) == 0;   // whatever it is: a job says what is wrong with it
    }

    bool shouldGrow(const Drive& d) override {
        struct stat st;
        struct statvfs image, card;
        if (stat(imageOn(d).c_str(), &st) != 0 || statvfs(kPortsDir, &image) != 0 ||
            statvfs(d.path.c_str(), &card) != 0) {
            return false;
        }
        return grownImageSize(d.fs, static_cast<uint64_t>(st.st_size),
                              static_cast<uint64_t>(image.f_bavail) * image.f_frsize,
                              static_cast<uint64_t>(card.f_bavail) * card.f_frsize) != 0;
    }

    bool folderServes() override { return portsimage::folderServes(*io()); }

    pid_t startJob(const Job& job, std::function<void(Result)> done) override {
        SpawnSpec s;
        s.argv = {"thimsy-ports-image"};   // never executed: preExec does the job and ends the child
        s.logFile = kLogFile;
        if (job.goal == Goal::Attach) {    // nobody waits for it, until waitedFor
            s.nice = 10;
            s.ioprioIdle = true;
        }
        const auto ports = io();
        s.preExec = [ports, job](std::string*) -> bool {
            closeInherited();
            _exit(static_cast<int>(inChild(*ports, job)));
        };
        return ctx_.spawn(std::move(s), [done](pid_t, int status) {
            // A job that was killed while it filled a new image: the drive must not stay in use.
            detachImage(std::string(kWorkDir) + "/image");
            done(resultFrom(exitCodeOf(status)));
        });
    }

    void waitedFor(pid_t pid) override { setSessionNice(pid, 0); }
    void cancelJob(pid_t pid) override { kill(-pid, SIGKILL); }
    int unmount(int waitMs) override { return unmountImage(kPortsDir, waitMs); }
    int detach() override { return detachImage(kPortsDir); }

    void syncSoon() override {
        SpawnSpec s;
        s.argv = {"thimsy-ports-sync"};
        s.logFile = kLogFile;
        s.preExec = [](std::string*) -> bool {
            closeInherited();
            const int fd = open(kPortsDir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            _exit(fd >= 0 && syncfs(fd) == 0 ? 0 : 1);
        };
        ctx_.spawn(std::move(s));
    }

 private:
    static std::string imageAtPorts() {
        std::string text, file;
        if (!readFile("/proc/self/mountinfo", &text)) return "";
        for (const MountInfo& m : parseMountInfo(text)) {
            if (m.mountPoint == kPortsDir) file = loopFile("/sys/block", m.source);
        }
        const std::string gone = " (deleted)";   // the file was deleted over USB while it was mounted
        if (file.size() > gone.size() && file.compare(file.size() - gone.size(), gone.size(), gone) == 0) {
            file.resize(file.size() - gone.size());
        }
        return file;
    }

    static Result inChild(PortsIo& io, const Job& job) {
        // A session before this one may have left a job behind that still runs. Its end is waited for.
        const int lock = open(kLockFile, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (lock < 0 || flock(lock, LOCK_EX) != 0) return Result::Failed;
        detachImage(std::string(kWorkDir) + "/image");   // left by a job that was ended
        if (!job.mounted && !imageAtPorts().empty()) return Result::Mounted;
        io.log(std::string("job: ") + toString(job.goal) + (job.drive.id.empty() ? "" : " on " + job.drive.id));
        const Result r = runJob(io, job);
        io.log(std::string("result: ") + toString(r));
        return r;
    }

    std::shared_ptr<PortsIo> io() const {
        Context* c = &ctx_;
        return makeRealPortsIo([c](const std::string& name) { return c->tool(name); },
                               [](const std::string& line) {
                                   const std::string text = "ports-image: " + line + "\n";
                                   const ssize_t n = write(1, text.data(), text.size());
                                   (void)n;
                               },
                               kLogFile);
    }

    Context& ctx_;
};

class PortsImageModule : public Module {
 public:
    explicit PortsImageModule(std::unique_ptr<PortsSystem> sys) : sys_(std::move(sys)) {}

    const char* name() const override { return "PortsImage"; }

    void declare(Declarations& d) override { d.watch(kKeyVolumes).watch(kKeyFirstFrame); }

    bool start(Context& ctx) override {
        if (!sys_) {
            if (ctx.fakeHw()) return true;   // no loop device and no root there
            sys_.reset(new DeviceSystem(ctx));
        }
        // A session started again finds the image mounted, and leaves it so.
        const std::string drive = driveOfImage(sys_->mountedImage());
        mountedOn_ = drive.empty() ? "" : drive.substr(drive.rfind('/') + 1);
        if (!mountedOn_.empty()) ctx.log("the image on " + mountedOn_ + " is mounted already");
        publish(ctx);
        firstFrame_ = ctx.store().get(kKeyFirstFrame) == "1";
        look(ctx);
        return true;
    }

    void stop(Context&) override {
        if (sys_ && job_ > 0) sys_->cancelJob(job_);   // every step can be done again
        job_ = 0;
    }

    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override {
        if (!sys_) return;
        if (key == kKeyFirstFrame) firstFrame_ = firstFrame_ || value == "1";
        look(ctx);
    }

    void onTimer(Context& ctx, int id) override {
        if (id == kTimerJob && job_ > 0) {
            ctx.log("the job does not end: it is stopped");
            sys_->cancelJob(job_);
        } else if (id == kTimerAttach) {
            look(ctx);
        } else if (id == kTimerWaited && job_ > 0 && waiting_) {
            jobWaitedFor(ctx);
        }
    }

    bool launchFilesReady(Context&, const GameInfo& game) override {
        Goal goal;
        if (!sys_ || !needsPorts(game, &goal)) return true;
        return job_ <= 0 && ready(goal);
    }

    void prepareLaunchFiles(Context& ctx, const GameInfo& game) override {
        Goal goal;
        if (!needsPorts(game, &goal)) {
            ctx.launchFilesDone("");
            return;
        }
        waiting_ = true;
        goal_ = goal;
        if (job_ <= 0) {
            prepare(ctx);
        } else {   // the mount after the drive came is under way: its end goes on here
            jobWaitedFor(ctx);
        }
    }

    void onLaunchEnded(Context&) override {
        waiting_ = false;   // called off (a power-off), or over
        if (sys_ && !mountedOn_.empty() && job_ <= 0) sys_->syncSoon();
    }

    std::string releaseDrive(Context& ctx, const std::string& id) override {
        if (!sys_) return "";
        if (job_ > 0 && jobDrive_ == id) return "PortMaster's files on it are being prepared";
        if (mountedOn_ != id) return "";
        const int e = sys_->unmount(kEjectWaitMs);
        if (e != 0) {
            ctx.log(std::string("the image stays mounted: ") + strerror(e));
            return e == EBUSY ? "a port or PortMaster uses it" : "the ports' image could not be unmounted";
        }
        ctx.log("the image is unmounted: " + id + " is ejected");
        setMounted(ctx, "");
        ctx.setTimerIn(kTimerAttach, kAttachAgainMs);   // if the drive stays after all
        return "";
    }

    Ms closeGame(Context&, bool now, bool* /*running*/) override { return !now && job_ > 0 ? kCloseWaitMs : 0; }
    bool launchOpen(Context&) override { return job_ > 0; }

 private:
    // What changed about the drives.
    void look(Context& ctx) {
        std::string text;
        if (readFile(ctx.path(kVolumesFile), &text)) drives_ = parseDrives(text);
        if (!mountedOn_.empty() && !driveById(drives_, mountedOn_)) {
            const int e = sys_->detach();
            ctx.log("the drive " + mountedOn_ + " has gone, and the ports' image with it" +
                    (e == 0 ? std::string() : std::string(": ") + strerror(e)));
            setMounted(ctx, "");
        }
        for (auto it = left_.begin(); it != left_.end();) it = driveById(drives_, *it) ? std::next(it) : left_.erase(it);
        if (job_ > 0) {
            if (!jobDrive_.empty() && !driveById(drives_, jobDrive_)) {
                ctx.log("the drive " + jobDrive_ + " has gone: its job is stopped");
                sys_->cancelJob(job_);
            }
            return;
        }
        if (!firstFrame_ || waiting_ || !mountedOn_.empty() || ctx.store().get(kKeyShutdown) == "1") return;
        bool has = false;
        const Drive* d = choose(ctx, &has);
        if (has && !left_.count(d->id)) startJob(ctx, Goal::Attach, *d, false);
    }

    const Drive* choose(Context& ctx, bool* has) {
        emuCard_ = ctx.store().get(kKeyEmuCard);
        return choose(has);
    }
    const Drive* choose(bool* has) const {
        return chooseDrive(drives_, emuCard_, [this](const Drive& d) { return sys_->hasImage(d); }, has);
    }

    bool ready(Goal goal) const {
        if (!mountedOn_.empty()) {
            const Drive* on = driveById(drives_, mountedOn_);
            return goal != Goal::Browser || !on || !sys_->shouldGrow(*on);
        }
        bool has = false;
        const Drive* d = choose(&has);
        // No image, and no drive for one or one that did not get one: the port is in the plain folder.
        if (goal == Goal::Port) return !has && (!d || left_.count(d->id));
        return !d && sys_->folderServes();
    }

    // The write is lost when the child has not made its session yet, or lowers it right after.
    void jobWaitedFor(Context& ctx) {
        sys_->waitedFor(job_);
        ctx.setTimerIn(kTimerWaited, kWaitedAgainMs);
    }

    // The next step for the launch that waits.
    void prepare(Context& ctx) {
        if (ready(goal_)) {
            finish(ctx, "");
            return;
        }
        if (!mountedOn_.empty()) {
            startJob(ctx, goal_, *driveById(drives_, mountedOn_), true);
            return;
        }
        bool has = false;
        const Drive* d = choose(ctx, &has);
        if (!d) {
            told(ctx, Result::NoRoom);
            return;
        }
        startJob(ctx, goal_, *d, false);
    }

    void startJob(Context& ctx, Goal goal, const Drive& d, bool mounted) {
        Job job;
        job.goal = goal;
        job.drive = d;
        job.mounted = mounted;
        std::string parked;
        job.parked = readFile(ctx.path(launch::kParkedJson), &parked) && portsParked(parked);
        const std::string id = d.id;
        const bool parkedPort = job.parked;
        Context* c = &ctx;
        job_ = sys_->startJob(job, [this, c, goal, id, parkedPort](Result r) {
            jobEnded(*c, goal, id, r, parkedPort && r == Result::Folder);
        });
        if (job_ <= 0) {
            job_ = 0;
            ctx.log("the job for the ports' image could not start");
            if (goal != Goal::Attach) told(ctx, Result::Failed);
            return;
        }
        jobDrive_ = id;
        ctx.setTimerIn(kTimerJob, kJobLimitMs);
        ctx.log(std::string("ports' image, ") + toString(goal) + ": " + id);
    }

    // later: it only waits for a parked port to end, and the next start tries again.
    void jobEnded(Context& ctx, Goal goal, const std::string& id, Result r, bool later) {
        job_ = 0;
        jobDrive_.clear();
        ctx.cancelTimer(kTimerJob);
        ctx.cancelTimer(kTimerWaited);
        // What is mounted decides: a job that was stopped may have come so far, or have unmounted it.
        const std::string drive = driveOfImage(sys_->mountedImage());
        setMounted(ctx, drive.empty() ? "" : drive.substr(drive.rfind('/') + 1));
        ctx.log(std::string("ports' image, ") + toString(goal) + ": " + toString(r) + " (" + kLogFile + ")");
        if (r != Result::Mounted && !later) left_.insert(id);   // not again by itself while the drive stays
        if (waiting_ && goal == Goal::Attach) {
            prepare(ctx);
        } else if (waiting_) {
            told(ctx, mountedOn_.empty() ? r : Result::Mounted);
        }
        look(ctx);   // the drive may have gone while it ran
    }

    // The launch that waits goes on, or the home says why it does not.
    void told(Context& ctx, Result r) {
        if (r == Result::Mounted || r == Result::Folder) {
            finish(ctx, "");
            return;
        }
        const char* arg = r == Result::NoRoom    ? kNoticeRoom
                          : r == Result::Damaged ? kNoticeDamaged
                          : goal_ == Goal::Browser ? "app"
                                                   : "";
        writeNanoNotice(ctx, "launch_failed", arg, kNoticeMs);
        finish(ctx, std::string("the ports' files: ") + toString(r));
    }

    void finish(Context& ctx, const std::string& err) {
        waiting_ = false;
        ctx.launchFilesDone(err);
    }

    void setMounted(Context& ctx, const std::string& id) {
        if (id == mountedOn_) return;
        mountedOn_ = id;
        publish(ctx);
    }

    void publish(Context& ctx) {
        if (ctx.store().get(kKeyImage) != mountedOn_) ctx.store().set(kKeyImage, mountedOn_);
    }

    std::unique_ptr<PortsSystem> sys_;
    std::vector<Drive> drives_;
    std::string emuCard_;
    std::string mountedOn_;       // the drive's id; "" for the plain folder
    std::set<std::string> left_;  // drives whose image did not mount by itself, or could not be made
    bool firstFrame_ = false;
    pid_t job_ = 0;
    std::string jobDrive_;
    bool waiting_ = false;        // a launch waits for goal_
    Goal goal_ = Goal::Port;
};

}  // namespace
}  // namespace portsimage

std::unique_ptr<Module> makePortsImageModule() {
    return std::unique_ptr<Module>(new portsimage::PortsImageModule(nullptr));
}

std::unique_ptr<Module> makePortsImageModule(std::unique_ptr<portsimage::PortsSystem> system) {
    return std::unique_ptr<Module>(new portsimage::PortsImageModule(std::move(system)));
}

}  // namespace session
}  // namespace thimsy
