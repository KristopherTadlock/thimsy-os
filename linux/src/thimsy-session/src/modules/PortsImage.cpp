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
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <set>
#include <utility>
#include <vector>

#include "core/Accounts.h"
#include "core/LaunchViews.h"
#include "core/Programs.h"
#include "core/VolumePolicy.h"
#include "io/LaunchFiles.h"
#include "io/Loop.h"
#include "io/PortsImageIo.h"
#include "io/Privileges.h"
#include "io/Proc.h"
#include "io/ProgramMounts.h"
#include "modules/Battery.h"
#include "modules/Launch.h"
#include "modules/Syncthing.h"
#include "thimsy/atomic_file.h"
#include "thimsy/json.h"

namespace thimsy {
namespace session {
namespace portsimage {
namespace {
constexpr int kQuietNice = 19;
}  // namespace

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

void giveWay(Goal goal, bool setup, SpawnSpec* spec) {
    if (goal == Goal::Attach) {
        spec->nice = 10;
        spec->ioprioIdle = true;
    } else if (isQuiet(goal) && !setup) {
        spec->nice = kQuietNice;
        spec->ioprioLast = true;
    }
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
constexpr int kTimerShare = 3;
constexpr int kTimerStill = 4;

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
        giveWay(job.goal, job.setup, &s);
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

    pid_t startFiles(bool setup, std::function<void(Result)> done) override {
        std::string err;
        SpawnSpec s;
        s.argv = {kRunPort, "--prepare"};
        s.env = {std::string("HOME=") + kDataDir};   // the ports' (mods/emulators/portmaster.json)
        s.logFile = kLogFile;
        giveWay(Goal::Files, setup, &s);
        // As modules/Launch.cpp starts a port (io/LaunchFiles.h): the same folders with the same owners, the
        // same user.
        LaunchFiles files;
        files.views = prepareViews(&err);
        UserCreds creds;
        std::vector<std::string> missing;
        if (!files.views || !launchCreds(readAccounts(""), "port", &creds, &missing)) {
            ctx_.log("PortMaster's files are not prepared: " + (err.empty() ? std::string("no user") : err));
            return -1;
        }
        ctx_.launchJail(&files.jailMask, &files.jailDirs);
        programs_.reset();
        const std::string trouble = ctx_.mountPrograms(s.argv, &programs_);
        if (!trouble.empty()) {
            ctx_.log("PortMaster's files are not prepared: " + trouble);
            return -1;
        }
        files.programs = programs_;
        s.preExec = [files, creds](std::string* why) -> bool {
            // Kept open by the program: a session started again must not run a second one beside it.
            const int lock = open(kLockFile, O_RDWR | O_CREAT | O_NOFOLLOW, 0600);
            if (lock < 0 || flock(lock, LOCK_EX) != 0) {
                *why = std::string(kLockFile) + ": " + strerror(errno);
                return false;
            }
            return enterLaunchFiles(files, why) && dropToUser(creds, why);
        };
        const pid_t pid = ctx_.spawn(std::move(s), [this, done](pid_t, int status) {
            if (programs_) ctx_.programsDone(programs_);   // a block the card did not give back is said
            programs_.reset();
            done(resultFrom(exitCodeOf(status)));
        });
        if (programs_) programs_->dropMounts();   // the child's now
        if (pid <= 0) programs_.reset();
        return pid;
    }

    void setShare(pid_t pid, bool usual) override {
        const int nice = usual ? 0 : kQuietNice;
        setSessionNice(pid, nice);
        setpriority(PRIO_PGRP, static_cast<id_t>(pid), nice);   // its programs too: one group
#ifdef SYS_ioprio_set
        syscall(SYS_ioprio_set, 2 /* IOPRIO_WHO_PGRP */, pid, usual ? 0 : 3 << 13 /* IOPRIO_CLASS_IDLE */);
#endif
    }

    bool stopJob(pid_t pid, const std::string& drivePath, int waitMs) override {
        constexpr int kPollMs = 10;
        kill(-pid, SIGKILL);
        kill(pid, SIGKILL);   // one that has no group of its own yet
        siginfo_t si;
        for (int waited = 0;; waited += kPollMs) {
            memset(&si, 0, sizeof si);
            // WNOWAIT: the session's own reaping still finds it.
            if (waitid(P_PID, static_cast<id_t>(pid), &si, WEXITED | WNOHANG | WNOWAIT) != 0 || si.si_pid == pid) break;
            if (waited >= waitMs) return false;
            usleep(kPollMs * 1000);
        }
        programs_.reset();   // their loop devices hold the games drive
        const std::string filled = std::string(kWorkDir) + "/image";
        if (unmountImage(filled, waitMs) != 0) detachImage(filled);
        if (!drivePath.empty()) dropHalfImage(drivePath);
        return true;
    }
    void dropHalfImage(const std::string& drivePath) override { unlink((drivePath + "/" + kNewImageName).c_str()); }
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
    std::shared_ptr<PreparedViews> prepareViews(std::string* err) {
        LaunchViewPlan plan;
        if (!planLaunchViews("port", kPortDefinition, false, &plan)) {
            *err = "no view of the files";
            return nullptr;
        }
        plan.coverSystem = ctx_.sysfs().exists(programs::kListFile);
        return viewMaker_.make(plan, kPrivateStageDir, [this](const std::string& line) { ctx_.log(line); }, err);
    }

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
    LaunchViewMaker viewMaker_;
    std::shared_ptr<ProgramMounts> programs_;   // the running startFiles'
};

class PortsImageModule : public Module {
 public:
    explicit PortsImageModule(std::unique_ptr<PortsSystem> sys) : sys_(std::move(sys)) {}

    const char* name() const override { return "PortsImage"; }

    void declare(Declarations& d) override {
        d.watch(kKeyVolumes).watch(kKeyFirstFrame).watch(kKeyPrepare).watch(kKeySetup).watch(syncthing::kHeldKey);
    }

    bool start(Context& ctx) override {
        if (!sys_) {
            if (ctx.fakeHw()) return true;   // no loop device and no root there
            sys_.reset(new DeviceSystem(ctx));
        }
        // A session started again finds the image mounted, and leaves it so.
        mountedOn_ = idOf(sys_->mountedImage());
        if (!mountedOn_.empty()) ctx.log("the image on " + mountedOn_ + " is mounted already");
        publish(ctx);
        // Of a session that ended during a job. This module starts before Syncthing (by name).
        ctx.store().set(syncthing::kHoldKey, "");
        ctx.store().set(syncthing::kHeldKey, "");
        firstFrame_ = ctx.store().get(kKeyFirstFrame) == "1";
        // A question the session before this one did not get to answer.
        const std::string asked = ctx.store().get(kKeyPrepare);
        if (ctx.store().get(kKeyPrepared).compare(0, asked.size() + 1, asked + ":") != 0) asked_ = asked;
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
        if (key == kKeyPrepare) asked_ = value;
        if (key == syncthing::kHeldKey) {
            if (still(ctx)) startPending(ctx);
            return;
        }
        if (key == kKeySetup) {
            if (value != "1" && jobSetup_) setJobShare(ctx);   // the user is at the home, and may start a game
            return;
        }
        look(ctx);
    }

    void onTimer(Context& ctx, int id) override {
        if (id == kTimerJob && job_ > 0) {
            ctx.log("the job does not end: it is stopped");
            sys_->cancelJob(job_);
        } else if (id == kTimerAttach) {
            look(ctx);
        } else if (id == kTimerShare && job_ > 0 && (waiting_ || isQuiet(jobGoal_))) {
            setJobShare(ctx);
        } else if (id == kTimerStill && pending_.on) {
            if (still(ctx)) {
                startPending(ctx);
            } else if (ctx.now() < pending_.until) {
                ctx.setTimerIn(kTimerStill, kStillLookMs);
            } else {
                stillLate(ctx);
            }
        }
    }

    bool launchFilesReady(Context& ctx, const GameInfo& game) override {
        Goal goal;
        if (!sys_ || !needsPorts(game, &goal)) return true;
        return !busy() && ready(ctx, goal);
    }

    void prepareLaunchFiles(Context& ctx, const GameInfo& game) override {
        Goal goal;
        if (!needsPorts(game, &goal)) {
            ctx.launchFilesDone("");
            return;
        }
        waiting_ = true;
        goal_ = goal;
        pending_.on = false;   // the launch's own job does that work, and more
        if (job_ <= 0) {
            prepare(ctx);
        } else {   // the mount after the drive came, or a quiet job, is under way: its end goes on here
            setJobShare(ctx);
        }
    }

    void launchFds(Context& ctx, const GameInfo& game, LaunchFds&) override {
        Goal goal;
        if (!sys_ || !needsPorts(game, &goal)) return;
        portSeen_ = true;
        ahead(ctx);
    }

    void onLaunchEnded(Context& ctx) override {
        waiting_ = false;   // called off (a power-off), or over
        if (!sys_ || job_ > 0) return;
        if (pending_.on && !isQuiet(pending_.goal)) pending_.on = false;
        letGo(ctx);
        if (!mountedOn_.empty()) sys_->syncSoon();
        ahead(ctx);
    }

    std::string releaseDrive(Context& ctx, const std::string& id) override {
        if (!sys_) return "";
        const char* const kBeingPrepared = "PortMaster's files on it are being prepared";
        if (pending_.on && pending_.id == id) {
            if (waiting_) return kBeingPrepared;
            dropPending(ctx);
        }
        std::string mounted = mountedOn_;
        if (job_ > 0 && jobDrive_ == id) {
            const Drive* d = jobGoal_ == Goal::Ahead ? driveById(drives_, id) : nullptr;
            if (!isQuiet(jobGoal_) || waiting_ || !sys_->stopJob(job_, d ? d->path : "", kStopWaitMs)) {
                return kBeingPrepared;
            }
            mounted = idOf(sys_->mountedImage());   // it may have come so far, and its end is not handled yet
            ctx.log("the work ahead on " + id + " is ended for its eject");
        }
        if (mounted != id) return "";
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

    Ms closeGame(Context&, bool now, bool* /*running*/) override {
        return !now && launchOpen() ? kCloseWaitMs : 0;
    }
    bool launchOpen(Context&) override { return launchOpen(); }

 private:
    // The drive's id of an image file; "" for none.
    static std::string idOf(const std::string& image) {
        const std::string drive = driveOfImage(image);
        return drive.empty() ? "" : drive.substr(drive.rfind('/') + 1);
    }

    bool busy() const { return job_ > 0 || pending_.on; }

    // ---- Syncthing leaves the ports' folder alone while it moves or is unmounted to grow ----

    bool still(Context& ctx) const {
        return ctx.store().get(syncthing::kStateKey).empty() || ctx.store().get(syncthing::kHeldKey) == "1";
    }

    void hold(Context& ctx) {
        if (hold_) return;
        hold_ = true;
        ctx.store().set(syncthing::kHoldKey, "1");
    }

    // The daemon may run again, unless there is more to do.
    void letGo(Context& ctx) {
        if (busy()) return;
        ctx.cancelTimer(kTimerStill);
        if (!hold_) return;
        hold_ = false;
        ctx.store().set(syncthing::kHoldKey, "");
    }

    void startPending(Context& ctx) {
        if (!pending_.on) return;
        pending_.on = false;
        ctx.cancelTimer(kTimerStill);
        const Drive* d = driveById(drives_, pending_.id);
        if (!d || ctx.store().get(kKeyShutdown) == "1") {
            dropPending(ctx);
            if (!d && waiting_) prepare(ctx);
            return;
        }
        startJobNow(ctx, pending_.goal, *d, pending_.mounted);
        if (job_ <= 0 && !waiting_ && !asked_.empty()) answer(ctx, false);
        letGo(ctx);
    }

    // Not even SIGKILL ended the daemon. The user's own start goes on, as it did before there was a hold.
    void stillLate(Context& ctx) {
        ctx.log("Syncthing's daemon does not end");
        if (waiting_) {
            startPending(ctx);
        } else {
            dropPending(ctx);
        }
    }

    // Work ahead that will not be done now. For a launch that waits it is the caller's to go on.
    void dropPending(Context& ctx) {
        pending_.on = false;
        if (!waiting_ && !asked_.empty()) answer(ctx, false);
        letGo(ctx);
    }

    // A quiet job is not waited for at a power-off: init ends it with the other programs.
    bool launchOpen() const { return job_ > 0 && !isQuiet(jobGoal_); }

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
        if (pending_.on) {
            if (driveById(drives_, pending_.id)) return;
            dropPending(ctx);
            if (waiting_) prepare(ctx);   // on what is there now
            return;
        }
        if (!firstFrame_ || waiting_ || ctx.store().get(kKeyShutdown) == "1") return;
        if (mountedOn_.empty()) {
            bool has = false;
            const Drive* d = choose(ctx, &has);
            if (has && !left_.count(d->id)) startJob(ctx, Goal::Attach, *d, false);
        }
        ahead(ctx);
    }

    // What D61ports asked for. Once a port or PortMaster has started, its own start has done that, or could not:
    // it may be running, or be parked, in the plain folder, which must not move then.
    void ahead(Context& ctx) {
        if (asked_.empty() || busy() || !firstFrame_ || waiting_ || ctx.store().get(kKeyShutdown) == "1") return;
        const bool port = portSeen_ || portKept(ctx);
        if (asked_ == kAskImage && mountedOn_.empty() && !port) {
            emuCard_ = ctx.store().get(kKeyEmuCard);
            const Drive* d = aheadDrive(drives_, emuCard_, [this](const Drive& on) { return sys_->hasImage(on); });
            if (d) startJob(ctx, Goal::Ahead, *d, false);
        } else if (asked_ == kAskFiles && !mountedOn_.empty() && !port) {
            // Only in an image: the data partition is small, and most people never start a port there.
            const Drive* d = driveById(drives_, mountedOn_);
            if (d) startJob(ctx, Goal::Files, *d, true);
        }
        if (!busy()) answer(ctx, asked_ == kAskImage && !mountedOn_.empty());
    }

    void answer(Context& ctx, bool yes) {
        ctx.store().set(kKeyPrepared, asked_ + (yes ? ":yes" : ":none"));
        asked_.clear();
        letGo(ctx);
    }

    const Drive* choose(Context& ctx, bool* has) {
        emuCard_ = ctx.store().get(kKeyEmuCard);
        return choose(has);
    }
    const Drive* choose(bool* has) const {
        return chooseDrive(drives_, emuCard_, [this](const Drive& d) { return sys_->hasImage(d); }, has);
    }

    bool ready(Context& ctx, Goal goal) const {
        if (!mountedOn_.empty()) {
            const Drive* on = driveById(drives_, mountedOn_);
            // A port kept behind the home has its files open: the image cannot be unmounted to grow, and
            // trying would only cost its wait.
            return goal != Goal::Browser || !on || !sys_->shouldGrow(*on) || portKept(ctx);
        }
        bool has = false;
        const Drive* d = choose(&has);
        // No image, and no drive for one or one that did not get one: the port is in the plain folder.
        if (goal == Goal::Port) return !has && (!d || left_.count(d->id));
        return !d && sys_->folderServes();
    }

    // A launch waits for the running job, or setup has ended beside it. The write is lost when the child has
    // not made its session yet, or lowers it right after.
    void setJobShare(Context& ctx) {
        sys_->setShare(job_, waiting_);
        ctx.setTimerIn(kTimerShare, kShareAgainMs);
    }

    // The next step for the launch that waits.
    void prepare(Context& ctx) {
        if (ready(ctx, goal_)) {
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

    static bool portKept(Context& ctx) {
        std::string parked;
        return readFile(ctx.path(launch::kParkedJson), &parked) && portsParked(parked);
    }

    // Makes an image, which takes over the plain folder, or unmounts one to grow it: not beside Syncthing.
    bool needsStill(Goal goal, const Drive& d, bool mounted) const {
        if (goal == Goal::Attach || goal == Goal::Files) return false;
        return mounted || !sys_->hasImage(d);
    }

    void startJob(Context& ctx, Goal goal, const Drive& d, bool mounted) {
        if (needsStill(goal, d, mounted)) {
            hold(ctx);
            if (!still(ctx)) {
                pending_.on = true;
                pending_.goal = goal;
                pending_.id = d.id;
                pending_.mounted = mounted;
                pending_.until = ctx.now() + kStillWaitMs;
                ctx.setTimerIn(kTimerStill, kStillLookMs);
                ctx.log(std::string("ports' image, ") + toString(goal) + ": Syncthing's daemon ends first");
                return;
            }
        }
        startJobNow(ctx, goal, d, mounted);
    }

    void startJobNow(Context& ctx, Goal goal, const Drive& d, bool mounted) {
        Job job;
        job.goal = goal;
        job.drive = d;
        job.mounted = mounted;
        job.parked = portKept(ctx);
        job.setup = isQuiet(goal) && ctx.store().get(kKeySetup) == "1";
        const std::string id = d.id;
        const bool parkedPort = job.parked;
        Context* c = &ctx;
        const auto done = [this, c, goal, id, parkedPort](Result r) {
            jobEnded(*c, goal, id, r, parkedPort && r == Result::Folder);
        };
        jobGoal_ = goal;
        jobSetup_ = job.setup;
        job_ = goal == Goal::Files ? sys_->startFiles(job.setup, done) : sys_->startJob(job, done);
        if (job_ <= 0) {
            job_ = 0;
            ctx.log("the job for the ports' image could not start");
            if (waiting_) told(ctx, Result::Failed);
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
        jobSetup_ = false;
        ctx.cancelTimer(kTimerJob);
        ctx.cancelTimer(kTimerShare);
        // What is mounted decides: a job that was stopped may have come so far, or have unmounted it.
        setMounted(ctx, idOf(sys_->mountedImage()));
        ctx.log(std::string("ports' image, ") + toString(goal) + ": " + toString(r) + " (" + kLogFile + ")");
        // Ended by an eject that did not wait for it, or by its time: nothing half made stays on the card.
        const Drive* on = driveById(drives_, id);
        if (goal == Goal::Ahead && r != Result::Mounted && on) sys_->dropHalfImage(on->path);
        // Not again by itself while the drive stays. A quiet job says nothing about what a start can do.
        if (r != Result::Mounted && !later && !isQuiet(goal)) left_.insert(id);
        if (isQuiet(goal) && asked_ == (goal == Goal::Ahead ? kAskImage : kAskFiles)) {
            answer(ctx, goal == Goal::Ahead ? !mountedOn_.empty() : r == Result::Mounted);
        }
        if (waiting_ && (goal == Goal::Attach || isQuiet(goal))) {
            prepare(ctx);
        } else if (waiting_) {
            told(ctx, mountedOn_.empty() ? r : Result::Mounted);
        }
        look(ctx);   // the drive may have gone while it ran
        letGo(ctx);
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
        portSeen_ = portSeen_ || err.empty();
        letGo(ctx);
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
    Goal jobGoal_ = Goal::Attach;
    bool jobSetup_ = false;       // it started during setup, with the usual priority
    struct Pending {              // a job that starts once Syncthing's daemon has ended
        bool on = false;
        Goal goal = Goal::Port;
        std::string id;
        bool mounted = false;
        Ms until = 0;
    };
    Pending pending_;
    bool hold_ = false;           // syncthing::kHoldKey is set
    std::string asked_;           // D61ports' question that has no answer yet
    bool portSeen_ = false;       // a port or PortMaster has started since this session did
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
