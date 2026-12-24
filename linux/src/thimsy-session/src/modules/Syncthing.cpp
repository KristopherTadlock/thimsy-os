// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Syncthing.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/loop.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "io/Idmap.h"
#include "io/LaunchViews.h"
#include "io/Privileges.h"
#include "io/Proc.h"
#include "io/RunPaths.h"
#include "thimsy/atomic_file.h"

namespace thimsy {
namespace session {

namespace syncthing {

bool switchOn(const std::string& v) {
    return v == "1" || v == "y" || v == "yes" || v == "true" || v == "on";
}

Ms restartDelay(int failures) {
    static const Ms kDelays[] = {2000, 5000, 10000, 30000, 60000};
    const int n = static_cast<int>(sizeof(kDelays) / sizeof(kDelays[0]));
    if (failures < 1) return kDelays[0];
    return failures > n ? kDelays[n - 1] : kDelays[failures - 1];
}

std::vector<std::string> daemonArgs(const std::string& binary, const std::string& home) {
    return {binary, "serve", "--home=" + home, "--no-browser", "--no-upgrade", "--no-port-probing",
            "--no-restart"};
}

std::vector<std::string> daemonEnv(const std::string& home) {
    return {"HOME=" + home, "STNODEFAULTFOLDER=1"};
}

std::string exitProblem(int code) {
    if (code == 126) {
        return "Syncthing could not be started: its pack did not mount or its sandbox failed (see its log).";
    }
    if (code == 127) return "The Syncthing pack has no syncthing program. Copy the pack again with the installer.";
    if (code < 0) return "Syncthing stopped unexpectedly (a signal). Starting it again.";
    return "Syncthing stopped unexpectedly (exit code " + std::to_string(code) + "). Starting it again.";
}

const char kNoPackProblem[] =
    "The Syncthing pack is not on this card. Add thimsy/packs/syncthing.erofs with the installer";
const char kNoStartProblem[] = "Syncthing could not be started. Trying again.";

std::string fitProblem(std::string text) {
    if (text.size() > kMaxValueLength) {
        text.resize(kMaxValueLength - 3);
        text += "...";
    }
    return text;
}

std::string folderProblem(const std::string& err) {
    const size_t at = err.rfind(": ");
    return fitProblem("Syncthing's folder could not be made: " + (at == std::string::npos ? err : err.substr(at + 2)));
}

bool plannedExit(int code) { return code == 0 || code == 3; }

UserCreds daemonCreds() {
    UserCreds c;
    c.uid = kSyncthingUid;
    c.gid = kSyncthingGid;
    c.groups = {kLibraryGid};
    return c;
}

const char* const kProgramFolders[5] = {"/bin", "/sbin", "/usr/bin", "/usr/sbin", "/usr/libexec"};

std::vector<std::string> driveNames(const std::vector<LaunchDrive>& drives) {
    std::vector<std::string> names;
    for (const LaunchDrive& d : drives) names.push_back(d.path + " " + d.device);
    return names;
}

bool newDrive(const std::vector<LaunchDrive>& now, std::vector<std::string>* known) {
    const std::vector<std::string> names = driveNames(now);
    auto has = [](const std::vector<std::string>& in, const std::string& name) {
        return std::find(in.begin(), in.end(), name) != in.end();
    };
    known->erase(std::remove_if(known->begin(), known->end(), [&](const std::string& k) { return !has(names, k); }),
                 known->end());
    return std::any_of(names.begin(), names.end(), [&](const std::string& n) { return !has(*known, n); });
}

}  // namespace syncthing

namespace {

using namespace syncthing;

// ---- The daemon's child: its namespace and its user (device only) -------------------------------

// One line to the log (the child's stdout). write(2): the child ends with _exit or execs.
void childSay(const std::string& s) {
    const std::string line = "syncthing-start: " + s + "\n";
    ssize_t n = write(1, line.data(), line.size());
    (void)n;
}

bool fail(std::string* err, const std::string& what) {
    *err = what + ": " + strerror(errno);
    return false;
}

bool makeDirs(const std::string& path, mode_t mode) {
    for (size_t i = 1; i <= path.size(); i++) {
        if (i < path.size() && path[i] != '/') continue;
        const std::string part = path.substr(0, i);
        if (mkdir(part.c_str(), mode) != 0 && errno != EEXIST) return false;
    }
    return true;
}

std::string fdPath(int fd) { return "/proc/self/fd/" + std::to_string(fd); }

// The image's name into a loop device's lo_file_name (for losetup -l), cut to fit, NUL-ended.
void setLoopName(__u8* dst, const std::string& name) {
    const size_t cap = static_cast<size_t>(LO_NAME_SIZE) - 1;
    const size_t n = name.size() < cap ? name.size() : cap;
    memcpy(dst, name.data(), n);
    dst[n] = 0;
}

// The pack's EROFS image on a free loop device (read-only, freed when the mount goes), mounted
// read-only at target.
bool loopMount(const std::string& image, const std::string& target, std::string* err) {
    const int backing = open(image.c_str(), O_RDONLY | O_CLOEXEC);
    if (backing < 0) return fail(err, "open " + image);
    const int ctl = open("/dev/loop-control", O_RDWR | O_CLOEXEC);
    if (ctl < 0) {
        close(backing);
        return fail(err, "open /dev/loop-control");
    }
    std::string dev;
    int loop = -1;
    // Another process may take the free device between the two calls: try a few times.
    for (int attempt = 0; attempt < 4 && loop < 0; attempt++) {
        const int n = ioctl(ctl, LOOP_CTL_GET_FREE);
        if (n < 0) break;
        dev = "/dev/loop" + std::to_string(n);
        const int fd = open(dev.c_str(), O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        struct loop_config cfg;
        memset(&cfg, 0, sizeof cfg);
        cfg.fd = static_cast<__u32>(backing);
        cfg.info.lo_flags = LO_FLAGS_READ_ONLY | LO_FLAGS_AUTOCLEAR;
        setLoopName(cfg.info.lo_file_name, image);
        if (ioctl(fd, LOOP_CONFIGURE, &cfg) == 0) {
            loop = fd;
            break;
        }
        if (errno == EINVAL || errno == ENOTTY) {
            // A kernel before 5.8: the two older calls.
            if (ioctl(fd, LOOP_SET_FD, backing) == 0) {
                struct loop_info64 info;
                memset(&info, 0, sizeof info);
                info.lo_flags = LO_FLAGS_AUTOCLEAR;   // read-only already: the backing fd is
                setLoopName(info.lo_file_name, image);
                if (ioctl(fd, LOOP_SET_STATUS64, &info) == 0) {
                    loop = fd;
                    break;
                }
                ioctl(fd, LOOP_CLR_FD, 0);
            }
        }
        close(fd);   // EBUSY: taken meanwhile; try the next free one
    }
    close(ctl);
    close(backing);   // the loop device holds the file now
    if (loop < 0) return fail(err, "no loop device for " + image);
    unsigned long flags = MS_RDONLY;
    flags |= MS_NODEV;
    flags |= MS_NOSUID;
    if (::mount(dev.c_str(), target.c_str(), "erofs", flags, nullptr) != 0) {
        const int e = errno;
        ioctl(loop, LOOP_CLR_FD, 0);
        close(loop);
        errno = e;
        return fail(err, "mount " + image + " (" + dev + ") at " + target);
    }
    close(loop);   // autoclear: the device is freed when the mount goes with the namespace
    return true;
}

// A path kept visible under a covered folder: opened (following links) before the cover, bound
// back over an empty folder or file of the same name after it.
struct Keep {
    std::string path;
    int fd = -1;
    bool dir = false;
};

// Covers dir with an empty tmpfs that shows only `keep` (absolute paths under dir; those that do
// not exist are skipped), then makes the tmpfs read-only. The kept paths keep their own mounts'
// flags (a bound folder stays writable).
bool coverKeeping(const std::string& dir, const std::vector<std::string>& keepPaths, std::string* err) {
    std::vector<Keep> keeps;
    for (const std::string& p : keepPaths) {
        Keep k;
        k.path = p;
        k.fd = open(p.c_str(), O_PATH | O_CLOEXEC);
        if (k.fd < 0) continue;
        struct stat st;
        if (fstat(k.fd, &st) != 0) {
            close(k.fd);
            continue;
        }
        k.dir = S_ISDIR(st.st_mode);
        keeps.push_back(k);
    }
    auto closeAll = [&keeps]() {
        for (Keep& k : keeps) {
            if (k.fd >= 0) close(k.fd);
            k.fd = -1;
        }
    };
    unsigned long flags = MS_NOSUID;
    flags |= MS_NODEV;
    flags |= MS_NOEXEC;
    const char* data = "mode=0755,size=64k";
    if (::mount("thimsy-syncthing", dir.c_str(), "tmpfs", flags, data) != 0) {
        const int e = errno;
        closeAll();
        errno = e;
        return fail(err, "tmpfs over " + dir);
    }
    for (const Keep& k : keeps) {
        const std::string parent = k.path.substr(0, k.path.rfind('/'));
        bool made = makeDirs(parent, 0755);
        if (made && k.dir) {
            made = mkdir(k.path.c_str(), 0755) == 0 || errno == EEXIST;
        } else if (made) {
            const int f = open(k.path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
            made = f >= 0;
            if (f >= 0) close(f);
        }
        if (!made || ::mount(fdPath(k.fd).c_str(), k.path.c_str(), nullptr, MS_BIND | MS_REC, nullptr) != 0) {
            const int e = errno;
            closeAll();
            errno = e;
            return fail(err, "keep " + k.path + " under " + dir);
        }
    }
    closeAll();
    unsigned long ro = MS_REMOUNT;
    ro |= MS_RDONLY;
    ro |= flags;
    if (::mount("thimsy-syncthing", dir.c_str(), "tmpfs", ro, data) != 0) return fail(err, "read-only " + dir);
    return true;
}

// The folder's (or file's) own mount, bound over itself read-only. The bind is not recursive, so
// what is mounted below it is hidden (for /sys: configfs, the cgroup tree, debugfs). The remount
// sets the bind's flags outright, so it states nosuid, nodev and noexec too (none of these places
// holds a program the daemon runs).
bool readOnlyBind(const std::string& dir, std::string* err) {
    struct stat st;
    if (stat(dir.c_str(), &st) != 0) return true;   // not there: nothing to protect
    if (::mount(dir.c_str(), dir.c_str(), nullptr, MS_BIND, nullptr) != 0) return fail(err, "bind " + dir);
    unsigned long ro = MS_REMOUNT;
    ro |= MS_BIND;
    ro |= MS_RDONLY;
    ro |= MS_NOSUID;
    ro |= MS_NODEV;
    ro |= MS_NOEXEC;
    if (::mount(nullptr, dir.c_str(), nullptr, ro, nullptr) != 0) return fail(err, "read-only " + dir);
    return true;
}

// /etc/resolv.conf's real path when it is under `dir` (so a cover of dir keeps name lookups
// working), else "".
std::string resolvConfUnder(const std::string& dir) {
    char real[4096];
    if (realpath("/etc/resolv.conf", real) == nullptr) return std::string();
    const std::string r = real;
    return r.compare(0, dir.size() + 1, dir + "/") == 0 ? r : std::string();
}

// The daemon's mount namespace (Syncthing.h): a slave of the session's, the pack mounted in it, its
// views of what it syncs (io/LaunchViews.h), /storage/.config showing only the home (and the time
// zone link's file), /run/thimsy only the pack (and resolv.conf if it lives there), /storage/thimsy
// read-only, no program of the system's. /dev shows only the few nodes a Go program needs, /sys is
// read-only without what is mounted under it, and /proc's kernel controls are read-only (the paths
// a container runtime makes read-only).
bool enterSandbox(const PreparedViews& views, std::string* err) {
    if (unshare(CLONE_NEWNS) != 0) return fail(err, "unshare");
    unsigned long slave = MS_REC;
    slave |= MS_SLAVE;
    if (::mount(nullptr, "/", nullptr, slave, nullptr) != 0) return fail(err, "make / a slave");
    if (!loopMount(kPackFile, kPackMount, err)) return false;
    if (!applyLaunchViews(views, /*inNamespace=*/true, err)) return false;
    if (!coverKeeping("/storage/.config", {kHome, "/storage/.config/thimsy/localtime"}, err)) return false;
    std::vector<std::string> runKeep = {kPackMount};
    const std::string resolv = resolvConfUnder("/run/thimsy");
    if (!resolv.empty()) runKeep.push_back(resolv);
    if (!coverKeeping("/run/thimsy", runKeep, err)) return false;
    if (!readOnlyBind("/storage/thimsy", err)) return false;
    // The launches' /tmp folders: nothing the daemon may write is left that a program could run from.
    if (!readOnlyBind(kLaunchTmpRoot, err)) return false;
    for (const char* dir : kProgramFolders) {
        struct stat st;
        if (stat(dir, &st) == 0 && !coverKeeping(dir, {}, err)) return false;
    }
    // The pack is mounted by now, so the loop device is no longer needed. The kept nodes are binds
    // of /dev's own, with its mount's flags, so they work under the nodev tmpfs; the disks,
    // /dev/loop-control and the rest are gone.
    if (!coverKeeping("/dev", {"/dev/null", "/dev/zero", "/dev/full", "/dev/random", "/dev/urandom"}, err)) {
        return false;
    }
    if (!readOnlyBind("/sys", err)) return false;
    for (const char* p : {"/proc/sys", "/proc/sysrq-trigger", "/proc/irq", "/proc/bus"}) {
        if (!readOnlyBind(p, err)) return false;
    }
    return true;
}

// ---- The system side -------------------------------------------------------------------------

class SystemSyncthingIo : public SyncthingIo {
 public:
    explicit SystemSyncthingIo(Context& ctx) : ctx_(ctx), fake_(ctx.fakeHw()) {}

    bool packPresent() override {
        struct stat st;
        return stat(ctx_.path(kPackFile).c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0;
    }

    bool prepare(std::string* err) override {
        // The home: nano's, 0700 (config.xml holds the API key, which Nano reads); the daemon's view
        // shows it as its own.
        // It sits in /storage/.config/thimsy, where Nano's user can make a name and can rename or
        // replace an entry it owns, as it does this one after the first start. So the session gives
        // the name to no path-based chmod or chown: ownDir opens it without following a link and
        // sets the owner and the mode on the descriptor, and a link there is refused
        // (io/RunPaths.h). Nothing below the home is touched: a new home is empty, and a home an
        // earlier image's root daemon filled is given to nano, whole, by S00base's nano_owner
        // before anything of nano's runs. The fake hardware's tree is the test's own user's.
        const std::string home = ctx_.path(kHome);
        const std::string config = home.substr(0, home.rfind('/'));
        if (!makeDirs(config, 0755)) return fail(err, "make " + config);
        const bool asNano = !fake_;
        if (!ownDir(home, asNano ? kNanoUid : geteuid(), asNano ? kNanoGid : getegid(), 0700, err)) return false;
        // The run folder holds the pid file root writes and the pack's mount point. /run/thimsy lets
        // nano make a name in it, and this runs long after Nano started (when the switch goes on),
        // so a folder nano made first, or a link, is refused rather than written into as root
        // (io/RunPaths.h). The fake hardware's root is the test's own.
        const std::string runDir = ctx_.path(kRunDir);
        if (!makeDirs(runDir.substr(0, runDir.rfind('/')), 0755)) return fail(err, "make " + runDir);
        if (!fake_ && !trustedDir(runDir, true, err)) return false;
        const std::string mountPoint = ctx_.path(kPackMount);
        if (!makeDirs(mountPoint, 0755)) return fail(err, "make " + mountPoint);
        const std::string logDir = ctx_.path("/run/thimsy/log");
        if (!makeDirs(logDir, 0755)) return fail(err, "make " + logDir);
        return true;
    }

    pid_t start(Services::ExitFn onExit) override {
        SpawnSpec s;
        const std::string home = ctx_.path(kHome);
        if (fake_) {
            // The fake hardware: the tool directory's syncthing, as the session's user, no sandbox
            // (Services::spawn adds THIMSY_ROOT, as for every child).
            s.argv = daemonArgs(ctx_.tool("syncthing"), home);
        } else {
            s.argv = daemonArgs(std::string(kPackMount) + kBinaryInPack, home);
            std::string whyNot;
            const std::shared_ptr<PreparedViews> views = prepareViews(&whyNot);
            if (!views) {
                ctx_.log(whyNot);
                return -1;
            }
            s.preExec = [views](std::string* err) -> bool {
                std::string why;
                if (!enterSandbox(*views, &why) || !dropToUser(daemonCreds(), &why)) {
                    childSay(why);
                    *err = why;
                    return false;   // the child exits 126
                }
                return true;
            };
        }
        for (const std::string& e : daemonEnv(home)) s.env.push_back(e);
        s.logFile = ctx_.path(kLogFile);
        s.newSession = true;   // its own process group, so a stop reaches all of it
        s.nice = kNice;
        s.oomScoreAdj = kOomScoreAdj;
        s.ioprioIdle = true;
        return ctx_.spawn(std::move(s), std::move(onExit));
    }

    void signal(pid_t pid, int sig) override {
        if (pid > 0) kill(-pid, sig);
    }

    bool alive(pid_t pid) override { return pid > 0 && session::alive(pid); }

    pid_t leftover() override {
        // Only root's own pid file names a daemon to signal: not one in a folder nano made.
        if (!runDirIsOurs()) return 0;
        const pid_t pid = readPidFile(ctx_.path(kPidFile));
        if (pid <= 0 || !session::alive(pid)) return 0;
        // A pid reused by another program is not ours.
        return cmdline(pid).find("syncthing") != std::string::npos ? pid : 0;
    }

    void recordPid(pid_t pid) override {
        const std::string path = ctx_.path(kPidFile);
        const std::string text = std::to_string(pid) + "\n";
        if (!runDirIsOurs()) return;   // prepare() made it; never a write through nano's folder
        const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
        if (fd < 0) return;
        ssize_t n = write(fd, text.data(), text.size());
        (void)n;
        close(fd);
    }

    void clearPid() override { unlink(ctx_.path(kPidFile).c_str()); }

    bool newDrive() override {
        std::vector<MountInfo> mounts;
        return !fake_ && readMounts(&mounts) &&
               syncthing::newDrive(launchDrives(mounts, planSyncthingViews()), &drives_);
    }

    void trimLog() override {
        const std::string path = ctx_.path(kLogFile);
        struct stat st;
        if (stat(path.c_str(), &st) == 0 && st.st_size > SyncthingModule::kLogCapBytes) {
            // The daemon appends (O_APPEND), so it goes on writing at the new end.
            if (truncate(path.c_str(), 0) == 0) ctx_.log("syncthing.log passed 1 MiB: cut back");
        }
    }

 private:
    bool runDirIsOurs() const { return fake_ || trustedDir(ctx_.path(kRunDir), false, nullptr); }

    bool readMounts(std::vector<MountInfo>* mounts) const {
        std::string text;
        if (!readFile("/proc/self/mountinfo", &text)) return false;
        *mounts = parseMountInfo(text);
        return true;
    }

    // What the daemon sees of /storage, made before the fork as a launch's is.
    std::shared_ptr<PreparedViews> prepareViews(std::string* err) {
        std::vector<MountInfo> mounts;
        if (!readMounts(&mounts)) {
            *err = "/proc/self/mountinfo cannot be read";
            return nullptr;
        }
        if (!mountSys_) {
            mountSys_ = makeRealMountSys();
            viewNs_.reset(new ViewNamespaces(*mountSys_));
        }
        const LaunchViewPlan plan = planSyncthingViews();
        drives_ = driveNames(launchDrives(mounts, plan));
        ViewContext vc{realViewSys(), *mountSys_, *viewNs_, mounts, ctx_.path(kPrivateStageDir),
                       [this](const std::string& line) { ctx_.log(line); }};
        return prepareLaunchViews(vc, plan, err);
    }

    Context& ctx_;
    const bool fake_;
    std::unique_ptr<MountSys> mountSys_;       // made at the first start
    std::unique_ptr<ViewNamespaces> viewNs_;   // uses mountSys_
    std::vector<std::string> drives_;          // the running daemon's
};

}  // namespace

std::unique_ptr<SyncthingIo> makeSyncthingIo(Context& ctx) {
    return std::unique_ptr<SyncthingIo>(new SystemSyncthingIo(ctx));
}

// ---- The module --------------------------------------------------------------------------------

using namespace syncthing;

SyncthingModule::SyncthingModule(std::unique_ptr<SyncthingIo> io) : io_(std::move(io)) {}

void SyncthingModule::declare(Declarations& d) {
    d.watch(kEnabledKey).watch(kRestartKey).watch(kDrivesKey);
}

bool SyncthingModule::start(Context& ctx) {
    if (!io_) io_ = makeSyncthingIo(ctx);
    // This boot's state starts clean (a session before may have left its keys).
    ctx.store().set(kErrorKey, "");
    error_.clear();
    wanted_ = switchOn(ctx.store().get(kEnabledKey));
    if (ctx.store().get(kRestartKey) == "1") ctx.store().set(kRestartKey, "0");
    const pid_t old = io_->leftover();
    if (old > 0) {
        // A session before this one started it; this one cannot reap it, and a second daemon would
        // find the database locked. Stop it, then start this session's own.
        ctx.log("stopping the daemon a session before left running (pid " + std::to_string(old) + ")");
        leftover_ = old;
        leftoverDeadline_ = ctx.now() + kStopTimeoutMs;
        leftoverKilled_ = false;
        io_->signal(old, SIGTERM);
        publish(ctx, "stopping", "");
        ctx.setTimerIn(kLeftoverTimer, kLeftoverPollMs);
        return true;
    }
    io_->clearPid();
    evaluate(ctx);
    return true;
}

void SyncthingModule::stop(Context& ctx) {
    ctx.cancelTimer(kStartTimer);
    ctx.cancelTimer(kKillTimer);
    ctx.cancelTimer(kLeftoverTimer);
    ctx.cancelTimer(kLogTimer);
    ctx.cancelTimer(kDriveTimer);
    if (pid_ > 0) {
        // The session is ending: the daemon shuts down on its own (it saves its state on SIGTERM).
        // Its pid file stays, so a session started again waits for it to end.
        io_->signal(pid_, SIGTERM);
        ctx.log("asked the daemon to stop: the session is ending");
    }
}

void SyncthingModule::onKeyChanged(Context& ctx, const std::string& key, const std::string& value) {
    if (key == kEnabledKey) {
        const bool on = switchOn(value);
        if (on == wanted_) return;
        wanted_ = on;
        ctx.log(on ? "switched on" : "switched off");
        failures_ = 0;
        if (!on) ctx.cancelTimer(kStartTimer);
        evaluate(ctx);
        return;
    }
    if (key == kDrivesKey) {
        // A daemon that is not running gets its views when it starts.
        if (pid_ > 0 && !stopping_ && io_->newDrive()) ctx.setTimerIn(kDriveTimer, kDriveRestartMs);
        return;
    }
    if (key == kRestartKey && value == "1") {
        ctx.store().set(kRestartKey, "0");   // so Nano's next 1 is a change again
        if (pid_ > 0 && !stopping_) {
            restartDaemon(ctx, "restart asked for");
        } else if (pid_ > 0) {
            restartAfterStop_ = wanted_;   // stopping already: start again once it has ended
        } else if (wanted_ && leftover_ == 0) {
            ctx.cancelTimer(kStartTimer);
            failures_ = 0;
            evaluate(ctx);
        }
    }
}

void SyncthingModule::onTimer(Context& ctx, int id) {
    switch (id) {
        case kStartTimer:
            evaluate(ctx);
            return;
        case kKillTimer:
            if (pid_ > 0 && stopping_) {
                ctx.log("the daemon did not stop within " + std::to_string(kStopTimeoutMs / 1000) + " s: SIGKILL");
                io_->signal(pid_, SIGKILL);
            }
            return;
        case kLogTimer:
            if (pid_ > 0) {
                io_->trimLog();
                ctx.setTimerIn(kLogTimer, kLogCheckMs);
            }
            return;
        case kDriveTimer:
            // Looked at again: the drive may have gone, or the daemon have been started since.
            if (pid_ > 0 && !stopping_ && io_->newDrive()) restartDaemon(ctx, "a drive was put in");
            return;
        case kLeftoverTimer:
            break;
        default:
            return;
    }
    // A session before's daemon, being stopped.
    if (leftover_ > 0 && io_->alive(leftover_)) {
        if (ctx.now() < leftoverDeadline_) {
            ctx.setTimerIn(kLeftoverTimer, kLeftoverPollMs);
            return;
        }
        if (!leftoverKilled_) {
            ctx.log("the earlier daemon did not stop: SIGKILL");
            io_->signal(leftover_, SIGKILL);
            leftoverKilled_ = true;
            leftoverDeadline_ = ctx.now() + kStopTimeoutMs;
            ctx.setTimerIn(kLeftoverTimer, kLeftoverPollMs);
            return;
        }
        ctx.log("the earlier daemon is still there after SIGKILL: starting anyway");
    }
    leftover_ = 0;
    io_->clearPid();
    evaluate(ctx);
}

void SyncthingModule::evaluate(Context& ctx) {
    if (leftover_ > 0 || stopping_) return;   // the step under way ends with evaluate again
    if (wanted_ && pid_ < 0) {
        if (!ctx.timerSet(kStartTimer)) startDaemon(ctx);
        return;
    }
    if (!wanted_ && pid_ > 0) {
        stopDaemon(ctx, "switched off");
        return;
    }
    if (!wanted_) publish(ctx, "off", "");
}

void SyncthingModule::startDaemon(Context& ctx) {
    if (!io_->packPresent()) {
        // Nothing to retry until the switch moves again (the installer adds the pack with the card
        // out of the device).
        ctx.log(std::string("not started: no ") + kPackFile);
        publish(ctx, "failed", kNoPackProblem);
        return;
    }
    std::string err;
    if (!io_->prepare(&err)) {
        ctx.log("not started: " + err);
        failures_++;
        publish(ctx, "starting", folderProblem(err));
        scheduleStart(ctx, restartDelay(failures_));
        return;
    }
    // Here too: the timer never fires for a daemon that keeps ending within kLogCheckMs, and /run is
    // memory.
    io_->trimLog();
    const pid_t pid = io_->start([this, &ctx](pid_t p, int st) { daemonEnded(ctx, p, st); });
    if (pid < 0) {
        ctx.log("the daemon could not be started");
        failures_++;
        publish(ctx, "starting", kNoStartProblem);
        scheduleStart(ctx, restartDelay(failures_));
        return;
    }
    pid_ = pid;
    startedAt_ = ctx.now();
    io_->recordPid(pid);
    ctx.log("started the daemon (pid " + std::to_string(pid) + ")");
    publish(ctx, "running", "");
    ctx.setTimerIn(kLogTimer, kLogCheckMs);
}

void SyncthingModule::restartDaemon(Context& ctx, const std::string& why) {
    restartAfterStop_ = true;
    stopDaemon(ctx, why);
}

void SyncthingModule::stopDaemon(Context& ctx, const std::string& why) {
    if (pid_ <= 0 || stopping_) return;
    stopping_ = true;
    ctx.log("stopping the daemon: " + why);
    io_->signal(pid_, SIGTERM);
    ctx.setTimerIn(kKillTimer, kStopTimeoutMs);
    publish(ctx, "stopping", "");
}

void SyncthingModule::daemonEnded(Context& ctx, pid_t pid, int waitStatus) {
    if (pid != pid_) return;
    pid_ = -1;
    io_->clearPid();
    ctx.cancelTimer(kKillTimer);
    ctx.cancelTimer(kLogTimer);
    const int code = exitCodeOf(waitStatus);
    if (stopping_) {
        stopping_ = false;
        ctx.log("the daemon stopped");
        if (restartAfterStop_) {
            restartAfterStop_ = false;
            failures_ = 0;
            if (wanted_) {
                startDaemon(ctx);
                return;
            }
        }
        evaluate(ctx);
        return;
    }
    if (!wanted_) {   // ended by itself just as it was switched off
        evaluate(ctx);
        return;
    }
    if (plannedExit(code)) {
        ctx.log("the daemon ended (exit code " + std::to_string(code) + "): starting it again");
        failures_ = 0;
        publish(ctx, "starting", "");
        scheduleStart(ctx, kQuickRestartMs);
        return;
    }
    if (ctx.now() - startedAt_ >= kStableRunMs) failures_ = 0;
    failures_++;
    const Ms delay = (code == 127) ? restartDelay(1000) : restartDelay(failures_);
    ctx.log("the daemon ended (" + (code < 0 ? std::string("a signal") : "exit code " + std::to_string(code)) +
            "): starting it again in " + std::to_string(delay / 1000) + " s");
    publish(ctx, "starting", exitProblem(code));
    scheduleStart(ctx, delay);
}

void SyncthingModule::scheduleStart(Context& ctx, Ms delay) { ctx.setTimerIn(kStartTimer, delay); }

void SyncthingModule::publish(Context& ctx, const std::string& state, const std::string& problem) {
    // The store refuses a value over 91 bytes (thimsy::kMaxValueLength), which would leave Nano with
    // no problem to show. Every message is written to fit (syncthing_test's MessagesFitTheStore);
    // the cut here is for one that is added later without that.
    const std::string error = fitProblem(problem);
    if (state != state_) {
        ctx.store().set(kStateKey, state);
        state_ = state;
    }
    if (error != error_) {
        // "" removes the key (the store's rule), which Nano reads as no problem.
        ctx.store().set(kErrorKey, error);
        error_ = error;
    }
}

std::unique_ptr<Module> makeSyncthingModule() {
    return std::unique_ptr<Module>(new SyncthingModule());
}

}  // namespace session
}  // namespace thimsy
