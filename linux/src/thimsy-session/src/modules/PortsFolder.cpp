// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/PortsFolder.h"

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
#include "io/LaunchFiles.h"
#include "io/PortsFolderIo.h"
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
namespace portsfolder {
namespace {
constexpr int kQuietNice = 19;
}  // namespace

bool needsPorts(const GameInfo& game, bool* browser) {
    *browser = game.definition == kPortMasterDefinition;
    return *browser || game.kind == "port";
}

bool portsParked(const std::string& parkedJson) {
    json::Value list;
    if (!json::parse(parkedJson, &list) || !list.isArray()) return false;
    for (const json::Value& v : list.elements()) {
        const json::Value* d = v.find("definition");
        if (d && d->isString() && (d->asString() == kPortDefinition || d->asString() == kPortMasterDefinition)) {
            return true;
        }
    }
    return false;
}

void giveWay(SpawnSpec* spec) {
    spec->nice = kQuietNice;
    spec->ioprioLast = true;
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

// A session before this one may have left a job behind that still runs. Its end is waited for.
bool takeLock(int flags) {
    const int lock = open(kLockFile, O_RDWR | O_CREAT | O_NOFOLLOW | flags, 0600);
    return lock >= 0 && flock(lock, LOCK_EX) == 0;
}

constexpr int kTimerJob = 1;
constexpr int kTimerAgain = 2;
constexpr int kTimerShare = 3;
constexpr int kTimerStill = 4;

class DeviceSystem : public PortsSystem {
 public:
    explicit DeviceSystem(Context& ctx) : ctx_(ctx) {}

    std::string boundDrive(const std::vector<Drive>& drives) override {
        for (const Drive& d : drives) {
            if (isCurrent(d)) return d.id;
        }
        detach();
        return "";
    }

    bool isCurrent(const Drive& d) override {
        const int fd = openPortsFolder(d.path, false);
        const bool same = fd >= 0 && isFolder(fd, kPortsDir);
        if (fd >= 0) close(fd);
        return same;
    }

    int bind(const Drive& d) override {
        struct stat st;
        if (lstat(kPortsDir, &st) != 0 && (mkdir(kPortsDir, 0755) != 0 || lchown(kPortsDir, kNanoUid, kNanoGid) != 0)) {
            return errno;
        }
        const int fd = openPortsFolder(d.path, true);
        if (fd < 0) return errno;
        const int e = bindFolder(fd, kPortsDir);
        close(fd);
        return e;
    }

    int unbind(int waitMs) override { return unbindFolder(kPortsDir, waitMs); }
    int detach() override { return detachFolder(kPortsDir); }

    bool hasImage(const Drive& d) override {
        struct stat st;
        return lstat(imageOn(d).c_str(), &st) == 0;   // whatever it is: a job says what is wrong with it
    }
    bool hasScripts(const Drive& d) override { return portsfolder::hasScripts(d.path); }

    bool plainHasContents() override {
        const auto files = io();
        if (files->mountPlain() != 0) return false;
        const bool any = hasContents(kPlainAt);
        detachFolder(kPlainAt);
        return any;
    }

    bool folderServes() override {
        struct stat st;
        if (lstat((std::string(kPortsDir) + "/PortMaster/PortMaster.sh").c_str(), &st) == 0) return true;
        struct statvfs fs;
        return statvfs(kDataDir, &fs) == 0 && static_cast<uint64_t>(fs.f_bavail) * fs.f_frsize >= kFolderNeeds;
    }

    pid_t startOpen(Source source, const Drive& d, SpawnSpec s, std::function<void(Result)> done) override {
        return startStep(std::move(s), [source, d](MoveIo& io) { return openSource(io, source, d); }, std::move(done));
    }
    pid_t startClose(Source source, const Drive& d, Result moved, SpawnSpec s,
                     std::function<void(Result)> done) override {
        return startStep(std::move(s), [source, d, moved](MoveIo& io) { return closeSource(io, source, d, moved); },
                         std::move(done));
    }

    pid_t startCopy(Source source, const Drive& d, SpawnSpec s, std::function<void(Result)> done) override {
        const std::string key = keyOf(source, d);
        s.argv = {kRunPort, "--move", mountedAt(source), moveName(source), key};
        LaunchView view;
        view.path = mountedAt(source);
        view.access = ViewAccess::ReadOnly;
        view.exec = ViewExec::No;
        return startRunPort(std::move(s), &view, std::move(done));
    }

    pid_t startFiles(SpawnSpec s, std::function<void(Result)> done) override {
        s.argv = {kRunPort, "--prepare"};
        return startRunPort(std::move(s), nullptr, std::move(done));
    }

    void setShare(pid_t pid, bool usual) override {
        const int nice = usual ? 0 : kQuietNice;
        setSessionNice(pid, nice);
        setpriority(PRIO_PGRP, static_cast<id_t>(pid), nice);   // its programs too: one group
#ifdef SYS_ioprio_set
        syscall(SYS_ioprio_set, 2 /* IOPRIO_WHO_PGRP */, pid, usual ? 0 : 3 << 13 /* IOPRIO_CLASS_IDLE */);
#endif
    }

    bool stopJob(pid_t pid, int waitMs) override {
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
        for (const char* at : {kImageAt, kPlainAt, kDataAt}) detachFolder(at);
        return true;
    }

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
    pid_t startStep(SpawnSpec s, std::function<Result(MoveIo&)> step, std::function<void(Result)> done) {
        s.argv = {"thimsy-ports"};   // never executed: preExec does the step and ends the child
        s.logFile = kLogFile;
        const auto files = io();
        s.preExec = [files, step](std::string*) -> bool {
            closeInherited();
            _exit(static_cast<int>(takeLock(O_CLOEXEC) ? step(*files) : Result::Failed));
        };
        return ctx_.spawn(std::move(s), [done](pid_t, int status) { done(resultFrom(exitCodeOf(status))); });
    }

    // run-port as modules/Launch.cpp starts a port (io/LaunchFiles.h): the same folders with the same owners, the
    // same user. `more`: a view beside them.
    pid_t startRunPort(SpawnSpec s, const LaunchView* more, std::function<void(Result)> done) {
        std::string err;
        s.env = {std::string("HOME=") + kDataDir};   // the ports' (mods/emulators/portmaster.json)
        s.logFile = kLogFile;
        LaunchFiles files;
        LaunchViewPlan plan;
        if (planLaunchViews("port", kPortDefinition, false, &plan)) {
            plan.coverSystem = ctx_.sysfs().exists(programs::kListFile);
            if (more) plan.views.push_back(*more);
            files.views = viewMaker_.make(plan, kPrivateStageDir, [this](const std::string& l) { ctx_.log(l); }, &err);
        }
        UserCreds creds;
        std::vector<std::string> missing;
        if (!files.views || !launchCreds(readAccounts(""), "port", &creds, &missing)) {
            ctx_.log("run-port does not start: " + (err.empty() ? std::string("no user") : err));
            return -1;
        }
        ctx_.launchJail(&files.jailMask, &files.jailDirs);
        programs_.reset();
        const std::string trouble = ctx_.mountPrograms(s.argv, &programs_);
        if (!trouble.empty()) {
            ctx_.log("run-port does not start: " + trouble);
            return -1;
        }
        files.programs = programs_;
        s.preExec = [files, creds](std::string* why) -> bool {
            if (!takeLock(0)) {   // kept open by the program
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

    std::string keyOf(Source source, const Drive& d) const {
        struct stat st;
        std::string head;
        uint64_t size = 0;
        Ext4Super super;
        if (source == Source::Plain) {
            if (stat(kPlainAt, &st) != 0) return "";
            return std::to_string(st.st_ino) + ":" + std::to_string(st.st_mtim.tv_sec) + "." +
                   std::to_string(st.st_mtim.tv_nsec);
        }
        return io()->readHead(imageOn(d), &head, &size) && parseExt4Super(head, &super) ? imageKey(super) : "";
    }

    std::shared_ptr<MoveIo> io() const {
        Context* c = &ctx_;
        return makeRealMoveIo([c](const std::string& name) { return c->tool(name); },
                              [](const std::string& line) {
                                  const std::string text = "ports: " + line + "\n";
                                  const ssize_t n = write(1, text.data(), text.size());
                                  (void)n;
                              },
                              kLogFile);
    }

    Context& ctx_;
    LaunchViewMaker viewMaker_;
    std::shared_ptr<ProgramMounts> programs_;   // the running run-port's
};

class PortsFolderModule : public Module {
 public:
    explicit PortsFolderModule(std::unique_ptr<PortsSystem> sys) : sys_(std::move(sys)) {}

    const char* name() const override { return "PortsFolder"; }

    void declare(Declarations& d) override {
        d.watch(kKeyVolumes).watch(kKeyPrepare).watch(kKeySetup).watch(kKeyShutdown).watch(syncthing::kHeldKey);
    }

    bool start(Context& ctx) override {
        if (!sys_) {
            if (ctx.fakeHw()) return true;   // no root there
            sys_.reset(new DeviceSystem(ctx));
        }
        readDrives(ctx);
        // A session started again finds the folder mounted, and leaves it so.
        bound_ = sys_->boundDrive(drives_);
        plain_ = sys_->plainHasContents();
        publish(ctx);
        // Of a session that ended during a move. This module starts before Syncthing (by name).
        ctx.store().set(syncthing::kHoldKey, "");
        ctx.store().set(syncthing::kHeldKey, "");
        // A question the session before this one did not get to answer.
        const std::string asked = ctx.store().get(kKeyPrepare);
        const std::string answered = ctx.store().get(kKeyPrepared);
        if (answered.compare(0, asked.size() + 1, asked + ":") != 0) asked_ = asked;
        began_ = asked == kAskFiles || !answered.empty();
        look(ctx);
        return true;
    }

    void stop(Context&) override {
        if (sys_ && job_ > 0) sys_->stopJob(job_, kStopWaitMs);   // every step can be done again
        job_ = 0;
    }

    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override {
        if (!sys_) return;
        if (key == kKeyShutdown) {
            if (value == "1") endWork(ctx);   // what it has mounted would keep the drive from being unmounted
            return;
        }
        if (key == syncthing::kHeldKey) {
            if (pending_ && still(ctx)) startPending(ctx);
            return;
        }
        if (key == kKeySetup) {
            if (value != "1" && job_ > 0) setJobShare(ctx);   // the user is at the home, and may start a game
            return;
        }
        if (key == kKeyPrepare) {
            asked_ = value;
            ahead(ctx);
            return;
        }
        look(ctx);
    }

    void onTimer(Context& ctx, int id) override {
        if (id == kTimerJob && job_ > 0) {
            ctx.log("the job does not end: it is stopped");
            sys_->stopJob(job_, 0);
        } else if (id == kTimerAgain) {
            released_.clear();
            look(ctx);
        } else if (id == kTimerShare && job_ > 0) {
            setJobShare(ctx);
        } else if (id == kTimerStill && pending_) {
            if (still(ctx)) {
                startPending(ctx);
            } else if (ctx.now() < stillUntil_) {
                ctx.setTimerIn(kTimerStill, kStillLookMs);
            } else {   // not even SIGKILL ended it
                ctx.log("Syncthing's daemon does not end: nothing moves now");
                pending_ = false;
                movesEnded(ctx, false);
            }
        }
    }

    bool launchFilesReady(Context& ctx, const GameInfo& game) override {
        bool browser = false;
        if (!sys_ || !needsPorts(game, &browser)) return true;
        if (busy()) return false;
        place(ctx, browser);
        Source source;
        return !nextMove(ctx, &source) && canStart(browser);
    }

    void prepareLaunchFiles(Context& ctx, const GameInfo& game) override {
        bool browser = false;
        if (!needsPorts(game, &browser)) {
            ctx.launchFilesDone("");
            return;
        }
        waiting_ = true;
        browser_ = browser;
        if (job_ > 0) {
            setJobShare(ctx);
        } else if (!pending_) {
            goOn(ctx);
        }
    }

    void launchFds(Context&, const GameInfo& game, LaunchFds&) override {
        bool browser = false;
        if (sys_ && needsPorts(game, &browser)) running_ = true;
    }

    void onLaunchEnded(Context& ctx) override {
        const bool ran = running_;
        waiting_ = false;   // called off (a power-off), or over
        running_ = false;
        if (!sys_ || busy()) return;
        if (!bound_.empty()) sys_->syncSoon();
        if (ran) look(ctx);
        ahead(ctx);
    }

    std::string releaseDrive(Context& ctx, const std::string& id) override {
        if (!sys_ || id != bound_) return "";
        if (busy()) {
            if (waiting_ || !endWork(ctx)) return "PortMaster's files on it are being prepared";
            ctx.log("the work on " + id + " is ended for its eject");
        }
        int e = sys_->unbind(kEjectWaitMs);
        // Syncthing's daemon, or a program a port left behind: the drive's own unmount treats them so too.
        if (e == EBUSY && !inUse(ctx)) e = sys_->detach();
        if (e != 0) {
            ctx.log(std::string("the ports' folder stays mounted: ") + strerror(e));
            return e == EBUSY ? "a port or PortMaster uses it" : "the ports' folder could not be unmounted";
        }
        setBound(ctx, "");
        released_ = id;
        ctx.setTimerIn(kTimerAgain, kAgainMs);   // if the drive stays after all
        return "";
    }

 private:
    bool busy() const { return job_ > 0 || pending_; }

    static bool shuttingDown(Context& ctx) { return ctx.store().get(kKeyShutdown) == "1"; }

    // A port or PortMaster runs, or is kept behind the home with its files open.
    bool inUse(Context& ctx) const {
        std::string parked;
        return running_ || (readFile(ctx.path(launch::kParkedJson), &parked) && portsParked(parked));
    }

    void readDrives(Context& ctx) {
        std::string text;
        if (readFile(ctx.path(kVolumesFile), &text)) drives_ = parseDrives(text);
    }

    // ---- Which folder ----

    // What changed about the drives.
    void look(Context& ctx) {
        readDrives(ctx);
        if (!driveById(drives_, released_)) released_.clear();   // ejected; it may be put in again
        if (!bound_.empty() && !driveById(drives_, bound_)) {
            ctx.log("the drive " + bound_ + " has gone, and its ports with it");
            const bool worked = busy();
            if (worked) endWork(ctx);
            sys_->detach();
            setBound(ctx, "");
            if (worked && waiting_ && job_ <= 0) goOn(ctx);   // a job's own end does it otherwise
        }
        if (busy() || shuttingDown(ctx)) return;
        place(ctx, false);
        ahead(ctx);
    }

    // The folder of the drive meant for the ports. any: PortMaster starts, and takes a drive no one chose where the
    // device has no room for it.
    void place(Context& ctx, bool any) {
        if (busy() || shuttingDown(ctx)) return;
        std::vector<Drive> there;
        for (const Drive& d : drives_) {
            if (d.id != released_) there.push_back(d);
        }
        const std::string emuCard = ctx.store().get(kKeyEmuCard);
        const auto has = [this](const Drive& d) { return sys_->hasImage(d) || sys_->hasScripts(d); };
        const Drive* want = chooseDrive(there, emuCard, has, false);
        const Drive* now = driveById(there, bound_);
        if (!want) want = now;   // the one PortMaster took
        if (!want && any && !sys_->folderServes()) want = chooseDrive(there, emuCard, has, true);
        if (!want || (now && now->id == want->id && sys_->isCurrent(*now))) return;
        if (inUse(ctx)) return;
        if (now) {
            if (sys_->unbind(0) != 0) sys_->detach();   // no port has it: Syncthing's daemon, which starts again
            setBound(ctx, "");
        } else {
            plain_ = sys_->plainHasContents();
        }
        const int e = sys_->bind(*want);
        if (e != 0) {
            ctx.log("the ports' folder on " + want->id + " cannot be used: " + strerror(e));
            return;
        }
        ctx.log("the ports are on " + want->id);
        setBound(ctx, want->id);
    }

    bool canStart(bool browser) const { return !browser || !bound_.empty() || sys_->folderServes(); }

    void setBound(Context& ctx, const std::string& id) {
        if (id == bound_) return;
        bound_ = id;
        tried_.clear();
        publish(ctx);
    }

    void publish(Context& ctx) {
        if (ctx.store().get(kKeyDrive) != bound_) ctx.store().set(kKeyDrive, bound_);
    }

    // ---- What moves there ----

    // What waits to be moved into the drive's folder and was not tried since the drive came.
    bool nextMove(Context& ctx, Source* source) const {
        const Drive* d = driveById(drives_, bound_);
        if (!d || inUse(ctx)) return false;
        for (Source s : {Source::Image, Source::Plain}) {
            if (tried_.count(s) == 0 && (s == Source::Image ? sys_->hasImage(*d) : plain_)) {
                *source = s;
                return true;
            }
        }
        return false;
    }

    // D61ports' question, or what a drive that came since has.
    void ahead(Context& ctx) {
        if (busy() || waiting_ || shuttingDown(ctx)) return;
        if (asked_ == kAskMove) began_ = true;
        if (asked_ == kAskFiles && !inUse(ctx) && (!bound_.empty() || sys_->folderServes())) {
            begin(ctx, sys_->startFiles(spec(ctx), [this, &ctx](Result r) {
                jobEnded(ctx);
                if (asked_ == kAskFiles) answer(ctx, r == Result::Done ? "yes" : "none");
                if (waiting_) goOn(ctx);
                look(ctx);
            }), kStepLimitMs);
            if (job_ > 0) return;
        }
        Source source;
        if (began_ && nextMove(ctx, &source)) {
            startMove(ctx);
            return;
        }
        if (asked_ == kAskMove) {
            const Drive* d = driveById(drives_, bound_);
            const bool left = d && (plain_ || sys_->hasImage(*d));
            answer(ctx, left ? "left" : moved_ ? "yes" : "none");
        } else if (!asked_.empty()) {
            answer(ctx, "none");
        }
    }

    void answer(Context& ctx, const char* what) {
        ctx.store().set(kKeyPrepared, asked_ + ":" + what);
        asked_.clear();
    }

    // The next step for the launch that waits.
    void goOn(Context& ctx) {
        Source source;
        place(ctx, browser_);
        if (nextMove(ctx, &source)) {
            startMove(ctx);
            return;
        }
        waiting_ = false;
        std::string err;
        if (!canStart(browser_)) {
            writeNanoNotice(ctx, "launch_failed", kNoticeRoom, kNoticeMs);
            err = "no room for PortMaster";
        }
        ctx.launchFilesDone(err);
        ahead(ctx);
    }

    // ---- Syncthing leaves the ports' folder alone meanwhile ----

    static bool still(Context& ctx) {
        return ctx.store().get(syncthing::kStateKey).empty() || ctx.store().get(syncthing::kHeldKey) == "1";
    }

    void startMove(Context& ctx) {
        if (!hold_) {
            hold_ = true;
            ctx.store().set(syncthing::kHoldKey, "1");
        }
        pending_ = true;
        if (still(ctx)) {
            startPending(ctx);
            return;
        }
        ctx.log("before the ports move, Syncthing's daemon ends");
        stillUntil_ = ctx.now() + kStillWaitMs;
        ctx.setTimerIn(kTimerStill, kStillLookMs);
    }

    void startPending(Context& ctx) {
        pending_ = false;
        ctx.cancelTimer(kTimerStill);
        const Drive* d = driveById(drives_, bound_);
        if (!d || shuttingDown(ctx) || !nextMove(ctx, &source_)) {
            movesEnded(ctx, true);
            return;
        }
        tried_.insert(source_);
        drive_ = *d;
        ctx.log(std::string("the ports of ") + toString(source_) + " move to " + d->id + " (" + kLogFile + ")");
        begin(ctx, sys_->startOpen(source_, drive_, spec(ctx), [this, &ctx](Result r) { opened(ctx, r); }), kStepLimitMs);
        if (job_ <= 0) moveEnded(ctx, Result::Failed);
    }

    void opened(Context& ctx, Result r) {
        jobEnded(ctx);
        if (r != Result::Done || !stillThere(ctx)) {
            moveEnded(ctx, r == Result::Done ? Result::Failed : r);
            return;
        }
        begin(ctx, sys_->startCopy(source_, drive_, spec(ctx), [this, &ctx](Result c) {
            jobEnded(ctx);
            copied(ctx, c);
        }), kMoveLimitMs);
        if (job_ <= 0) copied(ctx, Result::Failed);
    }

    void copied(Context& ctx, Result r) {
        if (!stillThere(ctx)) {
            moveEnded(ctx, Result::Failed);
            return;
        }
        begin(ctx, sys_->startClose(source_, drive_, r, spec(ctx), [this, &ctx](Result c) {
            jobEnded(ctx);
            moveEnded(ctx, c);
        }), kStepLimitMs);
        if (job_ <= 0) moveEnded(ctx, Result::Failed);
    }

    // The drive is there and nobody ended the work (an eject, a power-off): what comes next may use them.
    bool stillThere(Context& ctx) const { return bound_ == drive_.id && !shuttingDown(ctx); }

    void moveEnded(Context& ctx, Result r) {
        ctx.log(std::string("the ports of ") + toString(source_) + ": " + toString(r));
        if (r == Result::Done) {
            moved_ = true;
            if (source_ == Source::Plain) plain_ = false;
        } else {
            notice(ctx, r);
        }
        movesEnded(ctx, true);
    }

    // more: another one may be waiting.
    void movesEnded(Context& ctx, bool more) {
        Source source;
        if (more && !shuttingDown(ctx) && nextMove(ctx, &source)) {
            startMove(ctx);
            return;
        }
        if (!more) tried_ = {Source::Image, Source::Plain};
        if (hold_) {
            hold_ = false;
            ctx.store().set(syncthing::kHoldKey, "");
        }
        if (waiting_) {
            goOn(ctx);
        } else {
            look(ctx);
        }
    }

    // Once since the start: the home shows it, after the port where one is starting.
    void notice(Context& ctx, Result r) {
        const char* arg = r == Result::NoRoom ? kNoticeRoom : r == Result::Damaged ? kNoticeDamaged : nullptr;
        if (arg && said_.insert(r).second) writeNanoNotice(ctx, "launch_failed", arg, kNoticeMs);
    }

    // ---- Jobs ----

    SpawnSpec spec(Context& ctx) const {
        SpawnSpec s;
        if (!waiting_ && ctx.store().get(kKeySetup) != "1") giveWay(&s);
        return s;
    }

    void begin(Context& ctx, pid_t pid, Ms limit) {
        job_ = pid > 0 ? pid : 0;
        if (job_ > 0) {
            ctx.setTimerIn(kTimerJob, limit);
        } else {
            ctx.log("a job for the ports could not start");
        }
    }

    void jobEnded(Context& ctx) {
        job_ = 0;
        ctx.cancelTimer(kTimerJob);
        ctx.cancelTimer(kTimerShare);
    }

    // A launch waits for the running job, or setup has ended beside it. The write is lost when the child has not
    // made its session yet, or lowers it right after.
    void setJobShare(Context& ctx) {
        sys_->setShare(job_, waiting_);
        ctx.setTimerIn(kTimerShare, kShareAgainMs);
    }

    // For an eject, a drive that has gone and a power-off. The job's own end still comes, and finds bound_ or the
    // shutdown changed. False when it goes on.
    bool endWork(Context& ctx) {
        if (pending_) {
            pending_ = false;
            ctx.cancelTimer(kTimerStill);
        }
        if (job_ > 0 && !sys_->stopJob(job_, kStopWaitMs)) return false;
        tried_.clear();
        if (hold_) {
            hold_ = false;
            ctx.store().set(syncthing::kHoldKey, "");
        }
        if (!asked_.empty() && !waiting_) answer(ctx, asked_ == kAskMove ? "left" : "none");
        return true;
    }

    std::unique_ptr<PortsSystem> sys_;
    std::vector<Drive> drives_;
    std::string bound_;           // the drive's id; "" for the plain folder
    std::string released_;        // a drive that is being ejected
    bool plain_ = false;          // the plain folder has something in it
    std::set<Source> tried_;      // since bound_ came
    std::set<Result> said_;
    bool began_ = false;          // D61ports has asked: later drives move by themselves
    bool moved_ = false;
    std::string asked_;           // D61ports' question that has no answer yet
    pid_t job_ = 0;
    Source source_ = Source::Image;   // what moves
    Drive drive_;                     // and where to
    bool pending_ = false;        // a move starts once Syncthing's daemon has ended
    Ms stillUntil_ = 0;
    bool hold_ = false;           // syncthing::kHoldKey is set
    bool waiting_ = false;        // a launch waits
    bool browser_ = false;        // and is PortMaster's
    bool running_ = false;        // a port or PortMaster runs
};

}  // namespace
}  // namespace portsfolder

std::unique_ptr<Module> makePortsFolderModule() {
    return std::unique_ptr<Module>(new portsfolder::PortsFolderModule(nullptr));
}

std::unique_ptr<Module> makePortsFolderModule(std::unique_ptr<portsfolder::PortsSystem> system) {
    return std::unique_ptr<Module>(new portsfolder::PortsFolderModule(std::move(system)));
}

}  // namespace session
}  // namespace thimsy
