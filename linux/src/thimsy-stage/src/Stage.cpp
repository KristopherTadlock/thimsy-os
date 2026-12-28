// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "Stage.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/netlink.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <cstdio>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "NanoRetroArchCmd.h"
#include "core/LaunchInfo.h"
#include "core/MissRecord.h"
#include "core/Output.h"
#include "core/Protocol.h"
#include "core/StageCore.h"
#include "io/Cgroup.h"
#include "io/Proc.h"
#include "io/Seqpacket.h"
#include "thimsy/atomic_file.h"
#include "thimsy/config.h"
#include "thimsy/kms.h"
#include "thimsy/uevent.h"

namespace thimsy {
namespace stage {
namespace {

constexpr size_t kMaxConnections = 16;
constexpr size_t kMaxLaunchConnections = 4;   // of those, the game's own (its hook's `lease`, `lease shown`...)
constexpr size_t kMaxLine = 4096;
// Reads, packets or connections one event takes at most. epoll tells what is left again, after the other
// descriptors and onTick had their turn: a game that never stops writing or asking cannot keep the close
// ladder, SIGTERM or the overlay waiting. More than a full pipe or a full listen queue holds.
constexpr int kMaxPerWake = 32;
// game.log is in RAM (/run): at this size it becomes game.log.1, in place of the one before.
constexpr off_t kGameLogHalf = 1024 * 1024;

Ms monotonicMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<Ms>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

// Nano's launch guard measures against elapsedRealtime, which is CLOCK_BOOTTIME
// (CU-W40-C3), so the start time the stage writes is on that clock too.
long long bootMs() {
    struct timespec ts;
    if (clock_gettime(CLOCK_BOOTTIME, &ts) != 0) return 0;
    return static_cast<long long>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

enum class FdKind { Channel, Listen, Conn, Signal, Pidfd, Cgroup, RaOut, GameErr, Uevent };

class Stage {
 public:
    explicit Stage(const Options& o) : opts_(o) {}
    ~Stage();
    int run();

 private:
    void log(const std::string& line);
    bool setUp();
    void addFd(int fd, FdKind kind);
    void delFd(int fd);

    // Carries out actions in order; follow-up actions from the core join the queue.
    void execute(Acts acts);
    void act(const Act& a, std::deque<Act>* more);
    void spawnGame(std::deque<Act>* more);
    void writeRa(const std::string& cmd);
    int signalGroup(pid_t pid, int sig, const char* what);
    void signalGame(int sig);

    void onChannel();
    void onListen();
    void onConn(int fd, uint32_t events);
    void onSignal();
    void drainSock();
    void onPidfd();
    void onCgroup();
    void onRaOut();
    void onGameErr();
    void onUevent();
    // The unplug watch's uevent socket, open only while the launch is on an external output, and the
    // output's state now, told to the core.
    void watchOutput();
    void reportOutput();
    void checkCgroup();
    void onNext();
    void resetGamePipes();
    void closeConn(int fd);
    // Keep Running (parity item 19): stage.sock given up while the launch is parked, served again at
    // its unpark (another launch's stage binds the same path meanwhile).
    void serveSock(bool on);
    void openGameLog();
    void gameLog(const char* data, size_t len);
    void handleRaLine(const std::string& line);
    void takeContentless();

    Options opts_;
    std::unique_ptr<StageCore> core_;
    std::unique_ptr<ConfigStore> store_;
    std::unique_ptr<Cgroup> cgroup_;
    LaunchInfo launch_;
    std::string sockPath_;
    std::string statusPath_;
    std::map<int, FdKind> fds_;
    int epfd_ = -1;
    int sigfd_ = -1;
    int channelFd_ = -1;
    int listenFd_ = -1;
    int pidfd_ = -1;
    int raIn_ = -1;      // RetroArch's stdin: the stage writes commands
    int raOut_ = -1;     // RetroArch's stdout: GET_STATUS answers (and anything else it prints)
    int errFd_ = -1;     // the game's stderr (and stdout, for games that are not RetroArch)
    int ueventFd_ = -1;
    int gameLogFd_ = -1;
    off_t gameLogSize_ = 0;
    int leaseFd_ = -1;   // DUAL-1: the second screen's lease, for every overlay this launch starts
    int gameLeaseFd_ = -1;   // Keep Running: the game's lease since its last unpark, for its hook's `lease`
    int parkConn_ = -1;      // the stage.sock connection waiting for `park`'s answer
    std::set<int> launchConns_;   // stage.sock connections of the game or app: `lease` and its reports
    Ms deniedAt_ = -1000;
    ino_t sockIno_ = 0;      // the socket file this stage bound (unlinked only while it is still ours)
    bool ownSocketFile_ = false;
    pid_t gamePid_ = 0;
    pid_t overlayPid_ = 0;
    pid_t rescuePid_ = 0;
    std::string raBuf_;
    std::string freezeErr_;   // the latest cgroup.freeze write's failure (empty: it worked), for the channel's answer
    bool exit_ = false;
    int exitStatus_ = 0;
};

Stage::~Stage() {
    for (auto& kv : fds_) {
        // The channel stays open until exit (the session reads our end's close as the stage's
        // end); the cgroup's inotify fd belongs to Cgroup.
        if (kv.first != channelFd_ && kv.second != FdKind::Cgroup) ::close(kv.first);
    }
    if (raIn_ >= 0) ::close(raIn_);
    if (leaseFd_ >= 0) ::close(leaseFd_);
    if (gameLeaseFd_ >= 0) ::close(gameLeaseFd_);
    if (gameLogFd_ >= 0) ::close(gameLogFd_);
    if (epfd_ >= 0) ::close(epfd_);
    struct stat st;
    if (ownSocketFile_ && !sockPath_.empty() && lstat(sockPath_.c_str(), &st) == 0 && st.st_ino == sockIno_)
        unlink(sockPath_.c_str());   // not another launch's (a parked launch's stage gave the path up)
}

void Stage::log(const std::string& line) {
    std::string s = "thimsy-stage: " + line + "\n";
    ssize_t n = write(2, s.data(), s.size());
    (void)n;
}

void Stage::addFd(int fd, FdKind kind) {
    if (fd < 0) return;
    struct epoll_event e;
    memset(&e, 0, sizeof e);
    e.events = EPOLLIN | EPOLLRDHUP;
    e.data.fd = fd;
    if (epoll_ctl(epfd_, EPOLL_CTL_ADD, fd, &e) != 0) {
        log("epoll add: " + std::string(strerror(errno)));
        return;
    }
    fds_[fd] = kind;
}

void Stage::delFd(int fd) {
    if (fd < 0) return;
    epoll_ctl(epfd_, EPOLL_CTL_DEL, fd, nullptr);
    fds_.erase(fd);
}

bool Stage::setUp() {
    // Signals through signalfd; SIGPIPE ignored (a dead reader of RetroArch's stdin is an EPIPE).
    sigset_t mask;
    sigemptyset(&mask);
    for (int s : {SIGTERM, SIGINT, SIGCHLD, SIGHUP}) sigaddset(&mask, s);
    sigprocmask(SIG_BLOCK, &mask, nullptr);
    signal(SIGPIPE, SIG_IGN);
    sigfd_ = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
    epfd_ = epoll_create1(EPOLL_CLOEXEC);
    if (sigfd_ < 0 || epfd_ < 0) {
        log("signalfd or epoll failed: " + std::string(strerror(errno)));
        return false;
    }
    addFd(sigfd_, FdKind::Signal);

    if (opts_.display != "kms") {
        // O7 (WL-1, WL-2) adds the Wayland stage; v1 runs every game on KMS.
        log("display " + opts_.display + " is not built (O7); refusing the launch");
        return false;
    }

    // The launch: launch.json, or --def alone when it cannot be read.
    std::string text, err;
    if (readFile(opts_.launchFile, &text) && parseLaunchInfo(text, &launch_, &err)) {
        if (!opts_.def.empty() && opts_.def != launch_.definition)
            log("--def " + opts_.def + " differs from launch.json's " + launch_.definition + "; launch.json wins");
    } else {
        if (err.empty()) err = opts_.launchFile + ": " + strerror(errno);
        log("launch.json not read (" + err + "); the launch is --def " + opts_.def + " alone");
        launch_ = LaunchInfo();
        launch_.definition = opts_.def;
    }
    if (launch_.output.empty()) launch_.output = opts_.output;

    // The game's cgroup.
    std::string cgdir = opts_.cgroupDir;
    if (cgdir.empty()) {
        std::string self;
        if (readFile("/proc/self/cgroup", &self)) cgdir = gameCgroupFromSelf(self);
    }
    cgroup_.reset(new Cgroup(cgdir));
    const bool haveCgroup = cgroup_->present();
    if (haveCgroup) {
        std::string werr;
        int w = cgroup_->watch(&werr);
        if (w >= 0) {
            addFd(w, FdKind::Cgroup);
        } else {
            log("cgroup.events not watched: " + werr + "; the game's end is seen through its pidfd only");
        }
    } else {
        log("no game cgroup (" + (cgdir.empty() ? std::string("not in a launch's stage cgroup") : cgdir) +
            "): the close kills the game's process group instead");
    }

    // The store, for sys.thimsy.stage.display, sys.thimsy.overlay.path and rescue_active.
    std::string serr;
    store_ = ConfigStore::open(ConfigStore::defaultRoots(), &serr);
    if (!store_) log("the config store did not open: " + serr);

    // stage.sock: a socket the session bound for us, else our own.
    if (opts_.sockPath.empty()) {
        const char* env = getenv(kStageSockEnv);
        sockPath_ = (env && *env) ? env : kDefaultStageSock;
    } else {
        sockPath_ = opts_.sockPath;
    }
    if (opts_.sockFd >= 0) {
        listenFd_ = opts_.sockFd;
        fcntl(listenFd_, F_SETFD, FD_CLOEXEC);
        fcntl(listenFd_, F_SETFL, fcntl(listenFd_, F_GETFL) | O_NONBLOCK);
    } else {
        std::string lerr;
        listenFd_ = listenSeqpacket(sockPath_, &lerr);
        if (listenFd_ < 0) {
            // The game still runs and closes; only the overlay's and padd's verbs are lost.
            log("stage.sock not served: " + lerr);
        } else {
            ownSocketFile_ = true;
            struct stat st;
            if (lstat(sockPath_.c_str(), &st) == 0) sockIno_ = st.st_ino;
        }
    }
    addFd(listenFd_, FdKind::Listen);

    // The launch channel.
    channelFd_ = opts_.channelFd;
    if (fcntl(channelFd_, F_GETFD) < 0) {
        log("no launch channel on fd " + std::to_string(channelFd_) + ": the session must start the stage");
        return false;
    }
    fcntl(channelFd_, F_SETFD, FD_CLOEXEC);
    addFd(channelFd_, FdKind::Channel);
    if (!sendPacket(channelFd_, kHello)) log("hello not sent: " + std::string(strerror(errno)));

    // DUAL-1: the second screen's lease, which the session made for the overlay. Kept for the whole
    // launch: a respawned overlay gets it again. No lease: the overlay draws through the game's hook.
    if (opts_.leaseFd >= 0) {
        if (fcntl(opts_.leaseFd, F_GETFD) < 0) {
            log("no display lease on fd " + std::to_string(opts_.leaseFd) + ": the overlay shares the game's screen");
        } else {
            leaseFd_ = opts_.leaseFd;
            fcntl(leaseFd_, F_SETFD, FD_CLOEXEC);
            log("the overlay draws on its own screen's lease (fd " + std::to_string(leaseFd_) + ")");
        }
    }

    makeDirs(opts_.logDir);
    openGameLog();

    watchOutput();

    StageSetup setup;
    setup.launch = launch_;
    setup.haveCgroup = haveCgroup;
    setup.overlay = opts_.overlayCmd != "none" && !opts_.overlayCmd.empty();
    setup.rescue = opts_.rescueCmd != "none" && !opts_.rescueCmd.empty();
    // The GPU pack's environment, which the session gives this process for the overlay.
    const char* software = getenv("LIBGL_ALWAYS_SOFTWARE");
    setup.overlayOpensCard = software && strcmp(software, "1") == 0;
    setup.watchOutput = ueventFd_ >= 0;
    setup.display = opts_.display;
    setup.bootMs = bootMs();
    core_.reset(new StageCore(StageConfig(), std::move(setup)));
    if (opts_.rotation) log("panel rotation " + std::to_string(opts_.rotation) + " (the game rotates in its last pass)");
    return true;
}

void Stage::watchOutput() {
    if (!isExternalConnector(launch_.output) || !opts_.uevents) {
        statusPath_.clear();
        if (ueventFd_ < 0) return;
        delFd(ueventFd_);
        ::close(ueventFd_);
        ueventFd_ = -1;
        return;
    }
    statusPath_ = connectorStatusPath(opts_.sysfsRoot, launch_.output);
    if (ueventFd_ >= 0) return;
    ueventFd_ = socket(AF_NETLINK, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
    struct sockaddr_nl sa;
    memset(&sa, 0, sizeof sa);
    sa.nl_family = AF_NETLINK;
    sa.nl_groups = 1;   // the kernel's uevents
    if (ueventFd_ >= 0 && bind(ueventFd_, reinterpret_cast<struct sockaddr*>(&sa), sizeof sa) == 0) {
        addFd(ueventFd_, FdKind::Uevent);
    } else {
        log("drm uevents not watched (" + std::string(strerror(errno)) + "): no unplug ladder");
        if (ueventFd_ >= 0) ::close(ueventFd_);
        ueventFd_ = -1;
    }
}

void Stage::reportOutput() {
    if (ueventFd_ >= 0) execute(core_->outputChanged(monotonicMs(), connectorConnected(statusPath_)));
}

int Stage::run() {
    if (!setUp()) return 2;
    const Ms t0 = monotonicMs();
    execute(core_->start(t0));
    reportOutput();
    while (!exit_) {
        const Ms now = monotonicMs();
        execute(core_->onTick(now));
        if (exit_) break;
        const Ms deadline = core_->nextDeadline();
        int timeout = -1;
        if (deadline != kNever) {
            Ms wait = deadline - monotonicMs();
            if (wait < 0) wait = 0;
            timeout = wait > 60000 ? 60000 : static_cast<int>(wait);
        }
        struct epoll_event evs[16];
        int n = epoll_wait(epfd_, evs, 16, timeout);
        if (n < 0) {
            if (errno == EINTR) continue;
            log("epoll_wait: " + std::string(strerror(errno)));
            return 2;
        }
        for (int i = 0; i < n && !exit_; ++i) {
            const int fd = evs[i].data.fd;
            auto it = fds_.find(fd);
            if (it == fds_.end()) continue;   // closed by an earlier event of this round
            switch (it->second) {
                case FdKind::Channel: onChannel(); break;
                case FdKind::Listen: onListen(); break;
                case FdKind::Conn: onConn(fd, evs[i].events); break;
                case FdKind::Signal:
                    onSignal();
                    i = n;   // it may have closed a descriptor of this round: epoll tells the rest again
                    break;
                case FdKind::Pidfd: onPidfd(); break;
                case FdKind::Cgroup: onCgroup(); break;
                case FdKind::RaOut: onRaOut(); break;
                case FdKind::GameErr: onGameErr(); break;
                case FdKind::Uevent: onUevent(); break;
            }
        }
    }
    return exitStatus_;
}

void Stage::execute(Acts acts) {
    std::deque<Act> queue(std::make_move_iterator(acts.begin()), std::make_move_iterator(acts.end()));
    while (!queue.empty()) {
        Act a = std::move(queue.front());
        queue.pop_front();
        act(a, &queue);
    }
}

void Stage::act(const Act& a, std::deque<Act>* more) {
    auto follow = [more](Acts next) {
        for (Act& x : next) more->push_back(std::move(x));
    };
    switch (a.kind) {
        case ActKind::SpawnGame:
            spawnGame(more);
            break;
        case ActKind::WriteRa:
            writeRa(a.text);
            break;
        case ActKind::SignalGame:
            signalGame(a.num);
            break;
        case ActKind::CgroupKill: {
            std::string err;
            if (!cgroup_->kill(&err)) {
                log("cgroup.kill failed (" + err + "): SIGKILL to the game's process group");
                signalGame(SIGKILL);
            }
            break;
        }
        case ActKind::CgroupFreeze: {
            // freezeErr_ describes the latest write only: an old failure (say the close's thaw,
            // which has no answer) must not turn a later write that worked into a failed answer.
            freezeErr_.clear();
            std::string err;
            if (!cgroup_->freeze(a.num != 0, &err)) {
                log(std::string(a.num ? "freeze" : "thaw") + " failed: " + err);
                freezeErr_ = err.empty() ? std::string("cgroup.freeze not written") : err;
            }
            break;
        }
        case ActKind::StartOverlay: {
            ChildSpec spec;
            spec.argv = splitWords(opts_.overlayCmd);
            spec.env = {std::string(kStageSockEnv) + "=" + sockPath_,
                        std::string(kOverlaySockEnv) + "=" + opts_.overlaySock};
            spec.logFile = opts_.logDir + "/overlay.log";
            if (leaseFd_ >= 0) {
                spec.keepFd = leaseFd_;
                spec.keepAs = kms::kLeaseFdNumber;
                spec.env.push_back(std::string(kms::kLeaseFdEnv) + "=" + std::to_string(kms::kLeaseFdNumber));
            }
            std::string err;
            pid_t pid = spawnChild(spec, &err);
            if (pid < 0) log("overlay: " + err);
            overlayPid_ = pid > 0 ? pid : 0;
            follow(core_->overlayStarted(monotonicMs(), pid));
            break;
        }
        case ActKind::SignalOverlay:
            signalGroup(overlayPid_, a.num, "overlay");
            break;
        case ActKind::StartRescue: {
            // overlay.md 8.1: it reaches the stage by THIMSY_STAGE_SOCK and serves rescue.sock, whose
            // path the session gives the game (THIMSY_RESCUE_SOCK).
            ChildSpec spec;
            spec.argv = splitWords(opts_.rescueCmd);
            spec.env = {std::string(kStageSockEnv) + "=" + sockPath_};
            spec.logFile = opts_.logDir + "/rescue.log";
            std::string err;
            pid_t pid = spawnChild(spec, &err);
            if (pid < 0) log("thimsy-rescue: " + err);
            rescuePid_ = pid > 0 ? pid : 0;
            follow(core_->rescueStarted(monotonicMs(), pid));
            break;
        }
        case ActKind::SignalRescue:
            signalGroup(rescuePid_, a.num, "thimsy-rescue");
            break;
        case ActKind::SetKey:
            if (!store_) {
                log("store closed: " + a.text + " not set");
            } else if (store_->trySet(a.text, a.value) != ConfigStore::SetResult::Ok) {
                log("could not set " + a.text);
            }
            break;
        case ActKind::ChannelSend: {
            std::string text = a.text;
            if (!freezeErr_.empty() && (text == "frozen sleep" || text == "thawed sleep")) {
                text = (text == "frozen sleep" ? "freeze-failed sleep " : "thaw-failed sleep ") + freezeErr_;
                freezeErr_.clear();
            }
            if (channelFd_ < 0 || !sendPacket(channelFd_, text)) log("not sent to the session: " + text);
            break;
        }
        case ActKind::Log:
            log(a.text);
            break;
        case ActKind::Miss:
            // The record itself is written by STAGE-2 (MissRecord.h); the stage logs what it would be.
            log("hook miss: " + a.text + "=" + missValue(todayDate(), a.value));
            break;
        case ActKind::Exit:
            exit_ = true;
            exitStatus_ = a.num;
            break;
        case ActKind::Reply:
            if (parkConn_ >= 0) {
                sendPacket(parkConn_, a.text);   // the overlay may have gone: nothing is lost
                parkConn_ = -1;                   // its own close (onConn) closes it
            }
            break;
        case ActKind::CheckCgroup:
            checkCgroup();
            break;
        case ActKind::ReadWork: {
            int64_t used = cgroup_->cpuUsec();
            if (used < 0) used = processCpuUsec(gamePid_);
            follow(core_->gameWork(monotonicMs(), used));
            break;
        }
        case ActKind::ServeSock:
            serveSock(a.num != 0);
            break;
        case ActKind::DropHeartbeat:
            if (unlink(opts_.overlayHb.c_str()) != 0 && errno != ENOENT)
                log("the last overlay's heartbeat stays: " + opts_.overlayHb + ": " + strerror(errno));
            break;
    }
}

void Stage::serveSock(bool on) {
    if (!ownSocketFile_) return;   // a socket the session bound for us: not ours to give up
    if (!on) {
        if (listenFd_ < 0) return;
        delFd(listenFd_);
        ::close(listenFd_);
        listenFd_ = -1;
        struct stat st;
        if (lstat(sockPath_.c_str(), &st) == 0 && st.st_ino == sockIno_) unlink(sockPath_.c_str());
        sockIno_ = 0;   // the number may come back with the next stage's socket, which is not ours to unlink
        log("parked: stage.sock is left to the next launch's stage");
        return;
    }
    if (listenFd_ >= 0) return;
    std::string err;
    listenFd_ = listenSeqpacket(sockPath_, &err);
    if (listenFd_ < 0) {
        log("stage.sock not served again: " + err);
        return;
    }
    struct stat st;
    if (lstat(sockPath_.c_str(), &st) == 0) sockIno_ = st.st_ino;
    addFd(listenFd_, FdKind::Listen);
    log("unparked: stage.sock is served again");
}

void Stage::resetGamePipes() {
    if (raIn_ >= 0) { ::close(raIn_); raIn_ = -1; }
    if (raOut_ >= 0) { delFd(raOut_); ::close(raOut_); raOut_ = -1; }
    if (errFd_ >= 0) { delFd(errFd_); ::close(errFd_); errFd_ = -1; }
    if (pidfd_ >= 0) { delFd(pidfd_); ::close(pidfd_); pidfd_ = -1; }
    raBuf_.clear();
    gamePid_ = 0;
}

void Stage::onNext() {
    // Only in Between: a `next` while a game runs (or ends) must not touch the running game's pipes,
    // pidfd or launch, so the core answers it (next-failed not-between) before anything is read.
    if (!core_->between()) {
        execute(core_->nextGame(monotonicMs(), LaunchInfo(), bootMs()));
        return;
    }
    std::string text, err;
    LaunchInfo info;
    if (!readFile(opts_.launchFile, &text) || !parseLaunchInfo(text, &info, &err)) {
        if (err.empty()) err = opts_.launchFile + ": " + strerror(errno);
        log("next: launch.json not read (" + err + ")");
        if (channelFd_ >= 0) sendPacket(channelFd_, "next-failed launch.json");
        return;
    }
    if (info.display != opts_.display) {
        execute(core_->nextGame(monotonicMs(), info, bootMs()));  // sends next-failed display
        return;
    }
    launch_ = info;
    opts_.output = info.output;
    opts_.rotation = info.rotation;
    watchOutput();
    resetGamePipes();
    execute(core_->nextGame(monotonicMs(), info, bootMs()));
    reportOutput();
}

void Stage::spawnGame(std::deque<Act>* more) {
    resetGamePipes();
    const bool ra = launch_.retroarch();
    int inPipe[2] = {-1, -1}, outPipe[2] = {-1, -1}, errPipe[2] = {-1, -1};
    bool ok = pipe2(errPipe, O_CLOEXEC) == 0;
    if (ok && ra) ok = pipe2(inPipe, O_CLOEXEC) == 0 && pipe2(outPipe, O_CLOEXEC) == 0;
    std::string why = ok ? std::string() : std::string("pipe: ") + strerror(errno);
    std::vector<int> send;
    if (ok) {
        if (ra) {
            send.push_back(inPipe[0]);
            send.push_back(outPipe[1]);
        }
        send.push_back(errPipe[1]);
        if (channelFd_ < 0 || !sendPacket(channelFd_, spawnMessage(ra, ra, true), send)) {
            ok = false;
            why = "the launch channel: " + std::string(channelFd_ < 0 ? "closed" : strerror(errno));
        }
    }
    // The ends the session got are its now; the stage keeps the others.
    for (int fd : {inPipe[0], outPipe[1], errPipe[1]}) {
        if (fd >= 0) ::close(fd);
    }
    if (!ok) {
        for (int fd : {inPipe[1], outPipe[0], errPipe[0]}) {
            if (fd >= 0) ::close(fd);
        }
        for (Act& x : core_->spawnFailed(monotonicMs(), why)) more->push_back(std::move(x));
        return;
    }
    if (ra) {
        raIn_ = inPipe[1];
        fcntl(raIn_, F_SETFL, fcntl(raIn_, F_GETFL) | O_NONBLOCK);
        raOut_ = outPipe[0];
        fcntl(raOut_, F_SETFL, fcntl(raOut_, F_GETFL) | O_NONBLOCK);
        addFd(raOut_, FdKind::RaOut);
    }
    errFd_ = errPipe[0];
    fcntl(errFd_, F_SETFL, fcntl(errFd_, F_GETFL) | O_NONBLOCK);
    addFd(errFd_, FdKind::GameErr);
}

void Stage::writeRa(const std::string& cmd) {
    if (raIn_ < 0) {
        log("no RetroArch command pipe: " + cmd + " dropped");
        return;
    }
    const std::string line = cmd + "\n";
    ssize_t n = write(raIn_, line.data(), line.size());
    if (n != static_cast<ssize_t>(line.size()))
        log("RetroArch command " + cmd + " not written: " + (n < 0 ? strerror(errno) : "short write"));
}

// 0, or kill()'s errno.
int Stage::signalGroup(pid_t pid, int sig, const char* what) {
    if (pid <= 0) {
        log(std::string("no ") + what + " to signal");
        return 0;
    }
    // The game and the overlay lead their own sessions and process groups (setsid).
    if (kill(-pid, sig) == 0) return 0;
    if (errno != ESRCH) return errno;
    return kill(pid, sig) == 0 ? 0 : errno;
}

void Stage::signalGame(int sig) {
    const int err = signalGroup(gamePid_, sig, "game");
    SignalRoute route = routeSignal(err, sig, channelFd_ >= 0);
    if (route == SignalRoute::AskSession && !sendPacket(channelFd_, signalMessage(sig)))
        route = routeSignal(err, sig, false);
    std::string why;
    switch (route) {
        case SignalRoute::Done:
        case SignalRoute::AskSession:
            return;
        case SignalRoute::KillCgroup:
            log(std::string("the session cannot be asked for ") + strsignal(sig) + ": the game's cgroup is killed");
            if (!cgroup_->kill(&why)) log("cgroup.kill failed: " + why);
            return;
        case SignalRoute::GiveUp:
            log(std::string("the session cannot be asked for ") + strsignal(sig) + ": not sent");
            return;
    }
}

void Stage::onChannel() {
    for (;;) {
        std::string text;
        std::vector<int> fds;
        ssize_t n = recvPacket(channelFd_, &text, &fds);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return;
        if (n <= 0) {
            // The session went (it is restarted by init): the stage goes on supervising the game
            // through its pidfd and cgroup; sleep requests no longer reach it.
            log("the launch channel closed: " + std::string(n < 0 ? strerror(errno) : "end of stream"));
            delFd(channelFd_);
            ::close(channelFd_);
            channelFd_ = -1;
            return;
        }
        const Ms now = monotonicMs();
        ChanMsg m = parseChannel(text);
        size_t used = 0;
        switch (m.kind) {
            case ChanKind::Spawned: {
                gamePid_ = m.pid;
                if (!fds.empty()) {
                    pidfd_ = fds[0];
                    used = 1;
                } else {
                    pidfd_ = pidfdOpen(m.pid);
                }
                if (pidfd_ >= 0) {
                    addFd(pidfd_, FdKind::Pidfd);
                } else {
                    log("no pidfd for the game: its end is seen through its cgroup only");
                }
                execute(core_->gameSpawned(now, m.pid));
                checkCgroup();   // a game that ended before this answer
                break;
            }
            case ChanKind::SpawnFailed:
                execute(core_->spawnFailed(now, m.text));
                break;
            case ChanKind::Exited:
                if (raOut_ >= 0) onRaOut();   // its last words first
                log("the session reports the game's exit: " + std::string(m.signaled ? "signal " : "code ") +
                    std::to_string(m.code));
                execute(core_->gameExited(now));
                checkCgroup();
                break;
            case ChanKind::Verb:
                if (m.verb.kind == VerbKind::Unpark) {
                    // The game's new display lease (Keep Running), for its plane hook's `lease`.
                    if (gameLeaseFd_ >= 0) ::close(gameLeaseFd_);
                    gameLeaseFd_ = -1;
                    if (!fds.empty()) {
                        gameLeaseFd_ = fds[0];
                        fcntl(gameLeaseFd_, F_SETFD, FD_CLOEXEC);
                        used = 1;
                    }
                    core_->setHasLease(gameLeaseFd_ >= 0);
                    if (core_->parked() && !m.verb.arg.empty()) {
                        launch_.output = m.verb.arg == "-" ? std::string() : m.verb.arg;
                        opts_.output = launch_.output;
                        watchOutput();
                    }
                }
                if (m.verb.kind == VerbKind::Next) {
                    onNext();
                } else {
                    execute(core_->verb(now, m.verb, true).acts);
                    // The screen may have gone since the session leased it, or while the game was parked.
                    if (m.verb.kind == VerbKind::Unpark && !exit_) reportOutput();
                }
                break;
            case ChanKind::Invalid:
                log("from the session, not understood: " + m.text);
                break;
        }
        for (size_t i = used; i < fds.size(); ++i) ::close(fds[i]);
        if (exit_) return;
    }
}

void Stage::onListen() {
    for (int i = 0; i < kMaxPerWake; ++i) {
        int fd = acceptConnection(listenFd_);
        if (fd < 0) return;
        uid_t uid = 0;
        pid_t pid = 0;
        const PeerClass peer = peerUid(fd, &uid, &pid) ? classifyPeer(uid, getuid()) : PeerClass::Refused;
        if (peer == PeerClass::Refused) {
            log("stage.sock: refused a peer (uid " + std::to_string(uid) + ", pid " + std::to_string(pid) + ")");
            ::close(fd);
            continue;
        }
        size_t conns = 0;
        for (auto& kv : fds_) {
            if (kv.second == FdKind::Conn) conns++;
        }
        // A game cannot take the places the overlay and padd need.
        if (conns >= kMaxConnections || (peer == PeerClass::Launch && launchConns_.size() >= kMaxLaunchConnections)) {
            log("stage.sock: too many connections; one refused");
            ::close(fd);
            continue;
        }
        if (peer == PeerClass::Launch) launchConns_.insert(fd);
        addFd(fd, FdKind::Conn);
    }
}

void Stage::closeConn(int fd) {
    if (fd == parkConn_) parkConn_ = -1;
    launchConns_.erase(fd);
    delFd(fd);
    ::close(fd);
}

void Stage::onConn(int fd, uint32_t events) {
    for (int i = 0;; ++i) {
        if (i == kMaxPerWake) return;   // not closed below: a client that went may have left more verbs
        std::string text;
        ssize_t n = recvPacket(fd, &text, nullptr);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) break;
        if (n <= 0) {
            closeConn(fd);
            return;
        }
        Verb v = parseVerb(text);
        if (launchConns_.count(fd) != 0 && !launchMaySend(v.kind)) {
            // The game or app itself: it neither pauses nor closes anything here. One line a second
            // at most, however often it asks.
            const Ms now = monotonicMs();
            if (now - deniedAt_ >= 1000) {
                log("stage.sock: a launched program asked for " + std::string(toString(v.kind)) + ": denied");
                deniedAt_ = now;
            }
            sendPacket(fd, "error denied");
            continue;
        }
        StageCore::Answer a = core_->verb(monotonicMs(), v, false);
        if (opts_.verbose || v.kind == VerbKind::Invalid) log("stage.sock: " + text + " -> " + a.reply);
        if (a.deferred) {
            parkConn_ = fd;   // answered by Act Reply once the game is frozen (or the wait ends)
        } else if (a.withLease && gameLeaseFd_ >= 0) {
            sendPacket(fd, a.reply, std::vector<int>{gameLeaseFd_});
        } else {
            sendPacket(fd, a.reply);   // the client may have gone already: nothing is lost
        }
        execute(std::move(a.acts));
        if (exit_) return;
    }
    if (events & (EPOLLHUP | EPOLLRDHUP | EPOLLERR)) closeConn(fd);
}

// A child's exit and the last verbs it sent wait side by side, and epoll gives them in no set order. The
// verbs come first: taken after the exit, a dead rescue's `pause rescue` would hold the game with no menu
// to resume it, and its `rescue-active 1` would keep the overlay from starting again.
void Stage::drainSock() {
    if (listenFd_ >= 0) onListen();
    std::vector<int> conns;
    for (auto& kv : fds_) {
        if (kv.second == FdKind::Conn) conns.push_back(kv.first);
    }
    for (int fd : conns) {
        if (exit_) return;
        auto it = fds_.find(fd);
        if (it != fds_.end() && it->second == FdKind::Conn) onConn(fd, 0);
    }
}

void Stage::onSignal() {
    struct signalfd_siginfo si;
    while (read(sigfd_, &si, sizeof si) == static_cast<ssize_t>(sizeof si)) {
        const Ms now = monotonicMs();
        if (si.ssi_signo == SIGCHLD) {
            for (;;) {
                int st = 0;
                pid_t p = waitpid(-1, &st, WNOHANG);
                if (p <= 0) break;
                if (p == overlayPid_ || p == rescuePid_) drainSock();
                if (exit_) return;
                if (p == overlayPid_) {
                    log("overlay " + std::to_string(p) + " exited (" +
                        (WIFSIGNALED(st) ? "signal " + std::to_string(WTERMSIG(st))
                                         : "code " + std::to_string(WEXITSTATUS(st))) + ")");
                    overlayPid_ = 0;
                    execute(core_->overlayExited(now));
                } else if (p == rescuePid_) {
                    log("thimsy-rescue " + std::to_string(p) + " exited (" +
                        (WIFSIGNALED(st) ? "signal " + std::to_string(WTERMSIG(st))
                                         : "code " + std::to_string(WEXITSTATUS(st))) + ")");
                    rescuePid_ = 0;
                    execute(core_->rescueExited(now));
                }
            }
        } else if (si.ssi_signo == SIGTERM || si.ssi_signo == SIGINT) {
            execute(core_->terminate(now));
        }
        if (exit_) return;
    }
}

void Stage::onPidfd() {
    delFd(pidfd_);
    ::close(pidfd_);
    pidfd_ = -1;
    if (raOut_ >= 0) onRaOut();   // its last words (THIMSY_STATE) before its end is acted on
    execute(core_->gameExited(monotonicMs()));
    checkCgroup();
}

void Stage::onCgroup() {
    cgroup_->drainWatch();
    checkCgroup();
}

void Stage::checkCgroup() {
    if (exit_ || !cgroup_ || !cgroup_->present()) return;
    bool populated = true, frozen = false;
    if (!cgroup_->events(&populated, &frozen)) return;
    if (populated) execute(core_->cgroupPopulated(monotonicMs()));
    if (frozen) execute(core_->cgroupFrozen(monotonicMs(), true));   // a park's wait
    if (exit_ || populated) return;
    if (raOut_ >= 0) onRaOut();
    onGameErr();   // why it ended is in game.log before the stage goes
    execute(core_->cgroupEmptied(monotonicMs()));
}

void Stage::openGameLog() {
    // Never through a link, and never waiting on a FIFO planted in nano's log folder: only a
    // regular file is kept (O_NONBLOCK cleared again for the writes that follow).
    gameLogFd_ = open((opts_.logDir + "/game.log").c_str(),
                      O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0644);
    struct stat st = {};
    if (gameLogFd_ >= 0 && (fstat(gameLogFd_, &st) != 0 || !S_ISREG(st.st_mode))) {
        ::close(gameLogFd_);
        gameLogFd_ = -1;
    }
    if (gameLogFd_ < 0) {
        log("no game.log in " + opts_.logDir + ": the game's output is not kept");
        return;
    }
    gameLogSize_ = st.st_size;
    const int flags = fcntl(gameLogFd_, F_GETFL);
    if (flags >= 0) fcntl(gameLogFd_, F_SETFL, flags & ~O_NONBLOCK);
}

void Stage::gameLog(const char* data, size_t len) {
    if (gameLogFd_ < 0 || len == 0) return;
    if (gameLogSize_ >= kGameLogHalf) {
        const std::string path = opts_.logDir + "/game.log";
        rename(path.c_str(), (path + ".1").c_str());
        ::close(gameLogFd_);
        openGameLog();
        if (gameLogFd_ < 0) return;
        if (gameLogSize_ >= kGameLogHalf) {   // not renamed: cut instead
            if (ftruncate(gameLogFd_, 0) != 0) log("game.log not cut: " + std::string(strerror(errno)));
            gameLogSize_ = 0;
        }
    }
    const ssize_t n = write(gameLogFd_, data, len);
    if (n > 0) gameLogSize_ += n;
}

void Stage::handleRaLine(const std::string& line) {
    if (line.compare(0, 11, "GET_STATUS ") == 0) {
        execute(core_->raStatus(monotonicMs(), thimsyra::parseRaStatus(line)));
        return;
    }
    const thimsyra::RaState state = thimsyra::parseRaState(line);
    if (state != thimsyra::RaState::kNotOne) {
        log("RetroArch at its quit: " + line);
        core_->raState(state == thimsyra::RaState::kSaved);
    }
    gameLog(line.data(), line.size());
    gameLog("\n", 1);
}

// RetroArch 1.22.2 answers GET_STATUS with no content loaded as "GET_STATUS CONTENTLESS" with no
// '\n' (command_get_status in command.c); its PLAYING and PAUSED answers end in '\n'. A bare
// CONTENTLESS at the head of the buffer is taken as a whole line, so it counts as an answer and the
// next reply is not glued onto it. A '\n' right after it (a RetroArch that adds one) goes with it.
void Stage::takeContentless() {
    static const std::string kContentless = "GET_STATUS CONTENTLESS";
    while (!exit_ && raBuf_.compare(0, kContentless.size(), kContentless) == 0) {
        size_t cut = kContentless.size();
        if (cut < raBuf_.size() && raBuf_[cut] == '\n') cut++;
        raBuf_.erase(0, cut);
        handleRaLine(kContentless);
    }
}

void Stage::onRaOut() {
    char buf[4096];
    for (int i = 0; i < kMaxPerWake; ++i) {
        ssize_t n = read(raOut_, buf, sizeof buf);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return;
        if (n <= 0) {
            if (!raBuf_.empty()) handleRaLine(raBuf_);
            raBuf_.clear();
            delFd(raOut_);
            ::close(raOut_);
            raOut_ = -1;
            return;
        }
        raBuf_.append(buf, static_cast<size_t>(n));
        takeContentless();
        if (exit_) return;
        size_t nl;
        while ((nl = raBuf_.find('\n')) != std::string::npos) {
            std::string line = raBuf_.substr(0, nl);
            raBuf_.erase(0, nl + 1);
            handleRaLine(line);
            if (exit_) return;
            takeContentless();
            if (exit_) return;
        }
        if (raBuf_.size() > kMaxLine) {   // a line with no end: logged as it is
            gameLog(raBuf_.data(), raBuf_.size());
            raBuf_.clear();
        }
    }
}

void Stage::onGameErr() {
    char buf[4096];
    for (int i = 0; i < kMaxPerWake && errFd_ >= 0; ++i) {
        ssize_t n = read(errFd_, buf, sizeof buf);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return;
        if (n <= 0) {
            delFd(errFd_);
            ::close(errFd_);
            errFd_ = -1;
            return;
        }
        gameLog(buf, static_cast<size_t>(n));
    }
}

void Stage::onUevent() {
    char buf[8192];
    bool drm = false;
    for (;;) {
        ssize_t n = recv(ueventFd_, buf, sizeof buf, MSG_DONTWAIT);
        if (n < 0 && errno == ENOBUFS) {   // events were lost, the unplug's perhaps: the output is read
            drm = true;
            continue;
        }
        if (n <= 0) break;
        Uevent ev;
        if (parseUevent(buf, static_cast<size_t>(n), &ev) && ev.subsystem == "drm") drm = true;
    }
    if (!drm) return;
    reportOutput();
}

}  // namespace

int runStage(const Options& options) {
    Stage stage(options);
    return stage.run();
}

}  // namespace stage
}  // namespace thimsy
