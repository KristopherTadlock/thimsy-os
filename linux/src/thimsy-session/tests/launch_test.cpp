// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// SESSION-LAUNCH (modules/Launch.h, io/Cgroup.h, core/Supervisor.h's "launch"): the supervisor's
// hold of Nano; launch.json, the definition check (OA-45's port rule, safe mode), the game's
// environment and groups, the stage's argv and the launch channel's messages; the fake cgroup tree;
// and the Launch module driven through ModuleHost with a fake Services, a fake clock and a fake
// cgroup root: the direct path (no stage), the stage path over a real socketpair (hello, spawn with
// a passed stderr, spawned, exited, the freeze and thaw answers, the 500 ms fallback at the freeze
// and at the thaw, a hung stage, the eMMC jail asked for each child),
// refusals, Nano not exiting, leftovers at start and the session stopping. Keep Running (parity item
// 19) on testing/fake_kms.h: a kept launch's own lease, the park (keys, lease, oom_score_adj,
// parked.json), the resume with a new lease, the replace by the ladder, the close Nano asks for before
// it writes the next game's settings (and the launches that wait for its end), a second launch beside a
// parked one, power, sleep, a parked stage's exit, and eviction by PSI or MemAvailable.
//
// The fake spawn forks a real child (its own process group, parked in pause()), so the pids the
// module kills are this test's own children.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "NanoLaunchGuard.h"
#include "core/LaunchAgain.h"
#include "core/LaunchEnd.h"
#include "core/Module.h"
#include "core/Requests.h"
#include "core/SleepPlan.h"
#include "core/Supervisor.h"
#include "gtest/gtest.h"
#include "program_fakes.h"
#include "io/Cgroup.h"
#include "io/Sysfs.h"
#include "modules/Launch.h"
#include "thimsy/atomic_file.h"
#include "thimsy/config.h"
#include "thimsy/json.h"
#include "fake_kms.h"

using namespace thimsy;
using namespace thimsy::session;

namespace {

// ---- Helpers -----------------------------------------------------------------------------------

void removeTree(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        if (DIR* d = opendir(path.c_str())) {
            while (struct dirent* e = readdir(d)) {
                if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
                removeTree(path + "/" + e->d_name);
            }
            closedir(d);
        }
        rmdir(path.c_str());
    } else {
        unlink(path.c_str());
    }
}

std::string tempDir() {
    const char* t = getenv("TMPDIR");
    std::string tmpl = std::string(t && *t ? t : "/tmp") + "/thimsy-launch-test-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    if (!mkdtemp(buf.data())) {
        perror("launch_test: mkdtemp");
        abort();   // an empty root would point every fake path at the real one
    }
    return std::string(buf.data());
}

void writeAt(const std::string& path, const std::string& text, mode_t mode = 0644) {
    makeDirs(path.substr(0, path.rfind('/')));
    AtomicWriteOptions o;
    o.mode = mode;
    o.durable = false;
    writeFileAtomic(path, text, o);
}

std::string readAt(const std::string& path) {
    std::string s;
    readFile(path, &s);
    return s;
}

bool isDir(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool exists(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0;
}

int count(const std::vector<SupAction>& a, SupKind k) {
    int n = 0;
    for (const SupAction& x : a) {
        if (x.kind == k) ++n;
    }
    return n;
}

bool hasEntry(const std::vector<std::string>& env, const std::string& entry) {
    for (const std::string& e : env) {
        if (e == entry) return true;
    }
    return false;
}

std::string envValue(const std::vector<std::string>& env, const std::string& name) {
    for (const std::string& e : env) {
        if (e.compare(0, name.size() + 1, name + "=") == 0) return e.substr(name.size() + 1);
    }
    return "<unset>";
}

// The stage's end of the launch channel, kept by the test's socketpair (launch::setChannelPairForTest):
// the latest launch's, and every launch's in order (Keep Running's tests run several).
int gStageEnd = -1;
std::vector<int> gStageEnds;

bool testPair(int fds[2]) {
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, fds) != 0) return false;
    gStageEnd = dup(fds[1]);
    gStageEnds.push_back(gStageEnd);
    return true;
}

bool stageSendOn(int end, const std::string& text, int passFd = -1);
std::string stageRecvOn(int end, bool* gotFd = nullptr);

bool stageSend(const std::string& text, int passFd = -1) { return stageSendOn(gStageEnd, text, passFd); }
std::string stageRecv(bool* gotFd = nullptr) { return stageRecvOn(gStageEnd, gotFd); }

bool stageSendOn(int end, const std::string& text, int passFd) {
    struct iovec iov;
    iov.iov_base = const_cast<char*>(text.data());
    iov.iov_len = text.size();
    struct msghdr msg;
    memset(&msg, 0, sizeof msg);
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    alignas(struct cmsghdr) char ctl[CMSG_SPACE(sizeof(int))];
    if (passFd >= 0) {
        memset(ctl, 0, sizeof ctl);
        msg.msg_control = ctl;
        msg.msg_controllen = sizeof ctl;
        struct cmsghdr* c = CMSG_FIRSTHDR(&msg);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c), &passFd, sizeof(int));
    }
    return sendmsg(end, &msg, MSG_NOSIGNAL) == static_cast<ssize_t>(text.size());
}

// The next message the session sent the stage ("" after 1 s); *gotFd says whether a descriptor came.
std::string stageRecvOn(int end, bool* gotFd) {
    struct pollfd p;
    p.fd = end;
    p.events = POLLIN;
    p.revents = 0;
    if (poll(&p, 1, 1000) <= 0) return "";
    char buf[256];
    alignas(struct cmsghdr) char ctl[CMSG_SPACE(sizeof(int) * 2)];
    struct iovec iov;
    iov.iov_base = buf;
    iov.iov_len = sizeof buf;
    struct msghdr msg;
    memset(&msg, 0, sizeof msg);
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = ctl;
    msg.msg_controllen = sizeof ctl;
    const ssize_t n = recvmsg(end, &msg, MSG_CMSG_CLOEXEC);
    if (n <= 0) return "";
    bool fd = false;
    for (struct cmsghdr* c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
        if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
            int f;
            memcpy(&f, CMSG_DATA(c), sizeof f);
            close(f);
            fd = true;
        }
    }
    if (gotFd) *gotFd = fd;
    return std::string(buf, static_cast<size_t>(n));
}

// ---- The fake session --------------------------------------------------------------------------

class FakeServices : public Services {
 public:
    FakeServices() : root_(tempDir()), sysfs_(root_) {
        ConfigStore::Roots roots;
        roots.persistFile = root_ + "/storage/.config/thimsy/persist.props";
        roots.runDir = root_ + "/run/thimsy/props";
        store_ = ConfigStore::open(roots);
    }
    ~FakeServices() override {
        for (const auto& kv : exits) reapChild(kv.first);
        store_.reset();
        if (!root_.empty()) removeTree(root_);
    }

    const std::string& root() const { return root_; }

    ConfigStore& store() override { return *store_; }
    Ms now() const override { return clock; }
    const Sysfs& sysfs() const override { return sysfs_; }
    bool fakeHw() const override { return true; }
    const json::Value& device() const override { return device_; }
    const std::string& family() const override { return family_; }
    std::string tool(const std::string& nameOrPath) const override { return root_ + nameOrPath; }
    // A real child in its own group, parked: the module's kills reach only it.
    pid_t spawn(SpawnSpec spec, ExitFn onExit) override {
        if (spawnFails) return -1;
        const pid_t pid = fork();
        if (pid == 0) {
            setpgid(0, 0);
            for (;;) pause();
        }
        if (pid < 0) return -1;
        setpgid(pid, pid);
        spawned.push_back(spec);
        spawnedPids.push_back(pid);
        exits[pid] = onExit;
        return pid;
    }
    void log(const std::string& msg) override { logs.push_back(msg); }
    void kmsg(const std::string& msg) override { logs.push_back("kmsg " + msg); }
    void request(const std::string& body) override { requests.push_back(body); }
    void answer(const Request& r, const std::string& result) override { answers.push_back(doneValue(r, result)); }
    int gamePgid() const override { return 0; }
    bool nanoRunning() const override { return nanoUp; }
    void dozeReasonsChanged() override {}
    std::vector<std::string> gpuEnv{"GALLIUM_DRIVER=softpipe", "LIBGL_ALWAYS_SOFTWARE=1"};
    std::vector<std::string> gpuEnvironment() const override { return gpuEnv; }
    Env gameEnvironment(const GameInfo& game) override {
        Env env;
        for (const std::string& kv : gpuEnvironment()) env.setEntry(kv);
        if (host) host->gameEnvironment(game, env);
        return env;
    }
    std::string holdNanoForLaunch() override {
        ++holds;
        if (!holdRefusal.empty()) return holdRefusal;
        if (!nanoUp && host) host->launchReady();   // Nano had already gone
        return "";
    }
    void cancelLaunch() override { ++cancels; }
    bool killNano() override {
        ++kills;
        return !nanoWritesCore;
    }
    void launchEnded() override {
        ++ended;
        // What the home that starts next would read (parity-07: the prime is settled before).
        qrPreparedAtEnd = store_->get("persist.gammaos.nano.qr_prepared");
        qrClosedAtEnd = store_->get("persist.thimsy.qr.closed");
    }
    bool watchFd(int fd, bool priorityOnly) override {
        if (watchFails) return false;
        watched.insert(fd);
        if (priorityOnly) priorityFds.insert(fd);
        return true;
    }
    void unwatchFd(int fd) override {
        watched.erase(fd);
        priorityFds.erase(fd);
    }
    // The session's jail for a launch's children (NanoJail.h); recorded, never applied (the fake
    // spawn does not run preExec).
    void launchJail(std::vector<std::string>* mask, std::vector<std::string>* dirs) override {
        ++jailCalls;
        *mask = jailMask;
        *dirs = jailDirs;
    }
    // A log in Nano's own folder given before a spawn opens it (Session::giveNanoLog): recorded;
    // true, as on a device or in a test root, so the spawn must not create it.
    bool giveNanoLog(const std::string& name) override {
        givenLogs.push_back(name);
        return true;
    }

    // Whether a port's processes may live, as told, each with the number of children spawned by then.
    void portRuns(bool on) override { ports.push_back({on, spawned.size()}); }
    std::vector<std::pair<bool, size_t>> ports;

    // Ends a child the fake spawned (if still running) and runs its exit callback with status st,
    // or with what killed it.
    void endChild(pid_t pid, int sig = SIGTERM) {
        int st = reapChild(pid, sig);
        auto it = exits.find(pid);
        if (it == exits.end()) return;
        Services::ExitFn fn = it->second;
        exits.erase(it);
        if (fn) fn(pid, st);
    }
    // Reaps a child the module killed itself (SIGKILL to its group) and reports it.
    void reportKilled(pid_t pid) { endChild(pid, 0); }
    // Reports an exit code (the fake child is killed and reaped first).
    void endChildCode(pid_t pid, int code) {
        reapChild(pid, SIGKILL);
        auto it = exits.find(pid);
        if (it == exits.end()) return;
        Services::ExitFn fn = it->second;
        exits.erase(it);
        if (fn) fn(pid, code << 8);
    }

    bool logged(const std::string& part) const {
        for (const std::string& l : logs) {
            if (l.find(part) != std::string::npos) return true;
        }
        return false;
    }

    Ms clock = 50000;
    ModuleHost* host = nullptr;
    bool nanoUp = true;
    std::string holdRefusal;
    bool spawnFails = false;   // no memory for a fork
    bool watchFails = false;
    int holds = 0, cancels = 0, ended = 0, jailCalls = 0, kills = 0;
    bool nanoWritesCore = false;
    std::vector<std::string> jailMask{"/dev/mmcblk0", "/dev/mmcblk0p1"};
    std::vector<std::string> jailDirs{"/sys/class/typec"};
    std::vector<SpawnSpec> spawned;
    std::vector<pid_t> spawnedPids;
    std::vector<std::string> givenLogs;
    std::map<pid_t, ExitFn> exits;
    std::set<int> watched;
    std::set<int> priorityFds;   // of those, the ones asked for priority events alone
    std::vector<std::string> logs, requests, answers;
    std::string qrPreparedAtEnd = "<none>", qrClosedAtEnd = "<none>";

 private:
    int reapChild(pid_t pid, int sig = SIGKILL) {
        if (pid <= 0) {   // kill() would take 0 for this test's own group
            ADD_FAILURE() << "no child " << pid;
            return 0;
        }
        if (sig > 0) kill(pid, sig);
        int st = 0;
        for (int i = 0; i < 1000; ++i) {
            const pid_t r = waitpid(pid, &st, WNOHANG);
            if (r == pid) return st;
            if (r < 0 && errno != EINTR) return 0;
            usleep(5000);
        }
        // sig 0: the module was to have killed it.
        ADD_FAILURE() << "child " << pid << " still runs after 5 s";
        kill(pid, SIGKILL);
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        return st;
    }

    std::string root_;
    Sysfs sysfs_;
    std::unique_ptr<ConfigStore> store_;
    json::Value device_;
    std::string family_ = "rk3566";
};

const char* kRetroarchLaunch = R"({
  "version": 1,
  "definition": "retroarch",
  "kind": "retroarch",
  "argv": ["/usr/bin/retroarch", "-L", "/usr/lib/libretro/snes9x_libretro.so", "/storage/G/snes/a.sfc"],
  "env": {"LANG": "en_US.UTF-8", "LD_PRELOAD": "/usr/lib/game-own.so"},
  "output": "DSI-1",
  "rotation": 270,
  "rom": "/storage/G/snes/a.sfc"
})";

// DUAL-1's DualScreen module, as the Launch module sees it: a descriptor for the game and one for
// the overlay, asked for once Nano has gone and kept until the launch ends.
class Lessor : public Module {
 public:
    explicit Lessor(int* ended) : ended_(ended) {}
    const char* name() const override { return "Lessor"; }
    void launchFds(Context&, const GameInfo&, LaunchFds& fds) override {
        game_ = open("/dev/null", O_RDONLY | O_CLOEXEC);
        overlay_ = open("/dev/null", O_RDONLY | O_CLOEXEC);
        fds.push_back({game_, LaunchFd::To::Game});
        fds.push_back({overlay_, LaunchFd::To::Overlay});
    }
    void onLaunchEnded(Context&) override {
        ++*ended_;
        closeAll();
    }
    ~Lessor() override { closeAll(); }

 private:
    void closeAll() {
        if (game_ >= 0) close(game_);
        if (overlay_ >= 0) close(overlay_);
        game_ = overlay_ = -1;
    }
    int* ended_;
    int game_ = -1;
    int overlay_ = -1;
};

// The DisplayRoute module, as the Launch module sees it: told each game's screen before the game has a
// pid ("" for the built-in one).
class ScreenWatcher : public Module {
 public:
    explicit ScreenWatcher(std::vector<std::string>* told) : told_(told) {}
    const char* name() const override { return "ScreenWatcher"; }
    void onLaunchScreen(Context& ctx, const std::string& output) override {
        told_->push_back(output);
        EXPECT_EQ(ctx.store().get("sys.thimsy.game.pid"), "");
    }

 private:
    std::vector<std::string>* told_;
};

class LaunchTest : public ::testing::Test {
 protected:
    void SetUp() override {
        gStageEnd = -1;
        gStageEnds.clear();
        launch::setChannelPairForTest(&testPair);
        const std::string& r = services.root();
        writeAt(r + "/usr/share/thimsy/emulators/retroarch.json", R"({"id": "retroarch", "kind": "retroarch"})");
        writeAt(r + "/usr/share/thimsy/emulators/portmaster.json",
                R"({"id": "portmaster", "launch": {"linux": [{"kind": "port", "argv": ["{file.path}"]}]}})");
        writeAt(r + "/usr/share/thimsy/emulators/ppsspp.json", R"({"id": "ppsspp", "kind": "standalone"})");
        writeAt(r + "/usr/lib/thimsy/libthimsy-plane.so", "elf");
        writeAt(r + "/run/thimsy/launch.json", kRetroarchLaunch);
    }
    void TearDown() override {
        if (host) host->stop();
        launch::setChannelPairForTest(nullptr);
        for (int e : gStageEnds) close(e);
        gStageEnds.clear();
        gStageEnd = -1;
    }

    void startHost(std::unique_ptr<Module> other = nullptr) {
        std::vector<std::unique_ptr<Module>> mods;
        mods.push_back(makeLaunchModule());
        if (other) mods.push_back(std::move(other));
        host.reset(new ModuleHost(std::move(mods)));
        services.host = host.get();
        host->start(services);
    }

    void installStage() {
        writeAt(services.root() + "/usr/share/thimsy/features/stage", "");
        writeAt(services.root() + "/usr/bin/thimsy-stage", "#!/bin/sh\n", 0755);
    }

    std::string send(const std::string& value) {
        Request r;
        std::string err;
        EXPECT_TRUE(parseRequest(value, &r, &err, &host->verbs())) << value << ": " << err;
        r.wantsAnswer = true;
        return host->request(r);
    }

    std::string key(const std::string& k) { return services.store().get(k); }
    std::string cg(const std::string& rel) { return services.root() + "/sys/fs/cgroup/thimsy" + rel; }

    int step(SleepPhase phase, const std::string& id) {
        for (const ModuleStep& s : host->sleepSteps()) {
            if (s.phase == phase && s.id == id && s.module == "Launch") return s.hook;
        }
        return -1;
    }

    // The notice the home shows as it starts ("" for none).
    std::string toast() {
        return readAt(services.root() + "/storage/.config/thimsy/data/system/nano_prompt/toast.json");
    }

    // The channel's session end: the one descriptor the module watches.
    int sessionEnd() { return services.watched.empty() ? -1 : *services.watched.begin(); }

    FakeServices services;
    std::unique_ptr<ModuleHost> host;
};

}  // namespace

// ---- The supervisor's hold -----------------------------------------------------------------------

namespace {

Supervisor nanoRunning() {
    Supervisor s;
    s.start(0, true, true);
    s.nanoStarted(0, 100);
    return s;
}

}  // namespace

TEST(SupervisorLaunch, NanoIsHeldFromItsExitUntilTheLaunchEnds) {
    Supervisor s = nanoRunning();
    s.firstFrame(1000);
    EXPECT_TRUE(s.launchRequested(20000).empty());
    EXPECT_TRUE(s.launchPending());
    std::vector<SupAction> a = s.nanoExited(20100, 0, true);
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0].kind, SupKind::BeginLaunch);
    EXPECT_TRUE(s.launchActive());
    EXPECT_FALSE(s.launchPending());
    EXPECT_EQ(s.nextDeadline(), kNever);
    EXPECT_EQ(count(s.onTick(60000), SupKind::SpawnNano), 0);   // not while the launch runs
    EXPECT_EQ(count(s.gameExited(60000), SupKind::SpawnNano), 0);   // a WatchGame end does not end it
    EXPECT_TRUE(s.restartNano(60000).empty());                       // the game holds the card
    a = s.launchEnded(70000);
    EXPECT_EQ(count(a, SupKind::SpawnNano), 1);
    EXPECT_FALSE(s.launchActive());
}

TEST(SupervisorLaunch, ARequestAfterNanoHasGoneBeginsAtOnce) {
    Supervisor s = nanoRunning();
    // Nano's exit was read first: it is to start again at once, but has not yet.
    s.nanoExited(5000, 0, true);
    std::vector<SupAction> a = s.launchRequested(5001);
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0].kind, SupKind::BeginLaunch);
    EXPECT_EQ(count(s.onTick(5002), SupKind::SpawnNano), 0);
}

TEST(SupervisorLaunch, AGameNanoStartedItselfWinsAndCancelRestoresTheOldExit) {
    Supervisor s = nanoRunning();
    s.launchRequested(1000);
    std::vector<SupAction> a = s.nanoExited(1100, 4242, true);
    EXPECT_EQ(count(a, SupKind::WatchGame), 1);
    EXPECT_EQ(count(a, SupKind::BeginLaunch), 0);
    EXPECT_FALSE(s.launchPending());
    EXPECT_FALSE(s.launchActive());
    // While that game runs, no launch is taken.
    EXPECT_TRUE(s.launchRequested(1200).empty());
    EXPECT_FALSE(s.launchPending());

    Supervisor t = nanoRunning();
    t.launchRequested(1000);
    t.cancelLaunch();
    a = t.nanoExited(1100, 0, true);
    EXPECT_EQ(count(a, SupKind::BeginLaunch), 0);
    EXPECT_EQ(count(t.onTick(1100), SupKind::SpawnNano), 1);   // the exit-0 restart, as before
}

TEST(SupervisorLaunch, TheLaunchLoopHoldBackAppliesAndShutdownRefuses) {
    Supervisor s = nanoRunning();
    // Four quick auto-launch cycles (Nano never on screen): the fourth waits the back-off.
    Ms t = 0;
    for (int i = 0; i < 4; ++i) {
        s.launchRequested(t + 10);
        s.nanoExited(t + 20, 0, true);
        std::vector<SupAction> a = s.launchEnded(t + 30);
        if (i < 3) {
            ASSERT_EQ(count(a, SupKind::SpawnNano), 1) << i;
            s.nanoStarted(t + 30, 200 + i);
        } else {
            EXPECT_EQ(count(a, SupKind::SpawnNano), 0);
            EXPECT_EQ(s.nanoRestartAt(), t + 30 + 1000);
        }
        t += 30;
    }
    Supervisor d = nanoRunning();
    d.shutdown();
    EXPECT_TRUE(d.launchRequested(10).empty());
    EXPECT_FALSE(d.launchPending());
    EXPECT_TRUE(d.nanoExited(20, 0, true).empty());
}

// ---- launch.json and the definition ------------------------------------------------------------

TEST(LaunchSpec, ParsesTheContract) {
    launch::Spec s;
    std::string err;
    ASSERT_TRUE(launch::parseSpec(kRetroarchLaunch, &s, &err)) << err;
    EXPECT_EQ(s.definition, "retroarch");
    EXPECT_EQ(s.kind, "retroarch");
    ASSERT_EQ(s.argv.size(), 4u);
    EXPECT_EQ(s.argv[0], "/usr/bin/retroarch");
    ASSERT_EQ(s.env.size(), 2u);
    EXPECT_EQ(s.env[0].first, "LANG");
    EXPECT_EQ(s.display, "kms");
    EXPECT_EQ(s.sdl, "system");
    EXPECT_EQ(s.hook, "");
    EXPECT_EQ(s.rotation, 270);
    EXPECT_EQ(s.output, "DSI-1");
    EXPECT_EQ(s.extra["rom"], "/storage/G/snes/a.sfc");
}

// An old rip on an ext4 drive or a network share can have a Latin-1 name. Nano lists it and writes the name
// as it is; the game starts, comes back on another screen and stands in the parked list under those bytes.
TEST(LaunchSpec, AFileNameThatIsNoUtf8Starts) {
    const std::string rom = "/storage/G/gb/Pok\xe9mon.gb";
    launch::Spec s;
    std::string err;
    ASSERT_TRUE(launch::parseSpec("{\"definition\": \"x\", \"argv\": [\"/a\", \"" + rom + "\"], \"rom\": \"" + rom + "\"}",
                                  &s, &err)) << err;
    ASSERT_EQ(s.argv.size(), 2u);
    EXPECT_EQ(s.argv[1], rom);
    EXPECT_EQ(s.rom, rom);
    launch::moveSpec(&s, "HDMI-A-1");
    launch::Spec back;
    ASSERT_TRUE(launch::parseSpec(s.text, &back, &err)) << err;
    EXPECT_EQ(back.output, "HDMI-A-1");
    EXPECT_EQ(back.argv, s.argv);
    std::vector<launch::ParkedEntry> parked(1);
    parked[0].n = 1;
    parked[0].rom = rom;
    EXPECT_NE(launch::parkedJson(parked).find("\"" + rom + "\""), std::string::npos);
}

// The stage's ladder is the launch's close_grace_ms, 3 s more and the kill (thimsy-stage's Ladder.h).
TEST(LaunchSpec, TheCloseWaitsFollowTheLaunchsGrace) {
    launch::Spec s;
    std::string err;
    ASSERT_TRUE(launch::parseSpec(R"({"definition": "x", "argv": ["/a"]})", &s, &err)) << err;
    EXPECT_EQ(s.closeGraceMs, launch::kStageGraceMs);
    EXPECT_EQ(launch::stageCloseWaitMs(s.closeGraceMs), 7000);
    EXPECT_EQ(launch::closeLimitMs(s.closeGraceMs), 10000);
    ASSERT_TRUE(launch::parseSpec(R"({"definition": "x", "argv": ["/a"], "close_grace_ms": 15000})", &s, &err)) << err;
    EXPECT_EQ(s.closeGraceMs, 15000);
    EXPECT_EQ(launch::stageCloseWaitMs(s.closeGraceMs), 19000);
    EXPECT_EQ(launch::closeLimitMs(s.closeGraceMs), 22000);
}

TEST(LaunchSpec, RefusesWhatItCannotRun) {
    const char* bad[] = {
        "not json",
        "[]",
        R"({"version": 2, "definition": "x", "argv": ["/a"]})",
        R"({"argv": ["/a"]})",
        R"({"definition": "../etc", "argv": ["/a"]})",
        R"({"definition": "x", "argv": []})",
        R"({"definition": "x", "argv": [""]})",
        R"({"definition": "x", "argv": "/a"})",
        R"({"definition": "x", "argv": ["/a"], "env": {"1BAD": "v"}})",
        R"({"definition": "x", "argv": ["/a"], "env": {"A": 1}})",
        R"({"definition": "x", "argv": ["/a"], "rotation": 45})",
        R"({"definition": "x", "argv": ["/a"], "close_grace_ms": -1})",
        R"({"definition": "x", "argv": ["/a"], "close_grace_ms": 60001})",
        R"({"definition": "x", "argv": ["/a"], "close_grace_ms": "15000"})",
        R"({"definition": "x", "argv": ["/a"], "display": "x11"})",
        R"({"definition": "x", "argv": ["/a"], "hook": "maybe"})",
        R"({"definition": "x", "argv": ["/a"], "sdl": "bundled"})",
        R"({"definition": "x", "argv": ["/a"], "abi": "x86"})",
        R"({"definition": "x", "argv": ["/a"], "cwd": "relative"})",
    };
    for (const char* text : bad) {
        std::string err;
        EXPECT_FALSE(launch::parseSpec(text, nullptr, &err)) << text;
        EXPECT_FALSE(err.empty()) << text;
    }
}

TEST(LaunchSpec, DefinitionIds) {
    EXPECT_TRUE(launch::validDefinitionId("retroarch"));
    EXPECT_TRUE(launch::validDefinitionId("user-duckstation.v2"));
    EXPECT_FALSE(launch::validDefinitionId(""));
    EXPECT_FALSE(launch::validDefinitionId(".hidden"));
    EXPECT_FALSE(launch::validDefinitionId("a/b"));
    EXPECT_FALSE(launch::validDefinitionId("Upper"));
    EXPECT_FALSE(launch::validDefinitionId(std::string(65, 'a')));
}

TEST(LaunchSpec, TheDefinitionDecidesTheKindAndOnlyAPortGetsToBeOne) {
    json::Value def;
    ASSERT_TRUE(json::parse(R"({"launch": {"linux": [{"kind": "port"}]}})", &def));
    EXPECT_EQ(launch::definitionKind(def), "port");
    ASSERT_TRUE(json::parse(R"({"kind": "standalone", "launch": {"linux": {"kind": "port"}}})", &def));
    EXPECT_EQ(launch::definitionKind(def), "standalone");
    ASSERT_TRUE(json::parse(R"({"id": "x"})", &def));
    EXPECT_EQ(launch::definitionKind(def), "");

    launch::Spec s;
    s.definition = "x";
    std::string err;
    // The kind comes from the definition; hook defaults by kind.
    EXPECT_TRUE(launch::checkAgainstDefinition(&s, "standalone", false, false, &err)) << err;
    EXPECT_EQ(s.kind, "standalone");
    EXPECT_EQ(s.hook, "preload");
    launch::Spec ra;
    ra.definition = "retroarch";
    ra.kind = "retroarch";
    EXPECT_TRUE(launch::checkAgainstDefinition(&ra, "", false, false, &err));
    EXPECT_EQ(ra.hook, "linked");
    // A launch.json that calls itself a port is not one unless its definition says so (OA-45).
    launch::Spec p;
    p.definition = "fake";
    p.kind = "port";
    EXPECT_FALSE(launch::checkAgainstDefinition(&p, "", false, false, &err));
    p.kind = "port";
    EXPECT_FALSE(launch::checkAgainstDefinition(&p, "standalone", false, false, &err));
    p.kind = "port";
    EXPECT_TRUE(launch::checkAgainstDefinition(&p, "port", false, false, &err));
    p.kind = "port";
    EXPECT_FALSE(launch::checkAgainstDefinition(&p, "port", false, true, &err));   // safe mode: no ports
    EXPECT_EQ(err, "safe mode starts no ports");
    launch::Spec u;
    u.definition = "x";
    EXPECT_FALSE(launch::checkAgainstDefinition(&u, "", false, false, &err));   // no kind anywhere
    u.kind = "applet";
    EXPECT_FALSE(launch::checkAgainstDefinition(&u, "", false, false, &err));
    // CU-BROWSER: only the definition, and only an app, makes a launch a browser.
    launch::Spec b;
    b.definition = "cog";
    EXPECT_TRUE(launch::checkAgainstDefinition(&b, "app", true, false, &err)) << err;
    EXPECT_TRUE(b.browser);
    launch::Spec nb;
    nb.definition = "cog";
    nb.extra["browser"] = "1";   // launch.json's word alone never does
    EXPECT_TRUE(launch::checkAgainstDefinition(&nb, "app", false, false, &err)) << err;
    EXPECT_FALSE(nb.browser);
    launch::Spec sb;
    sb.definition = "x";
    EXPECT_TRUE(launch::checkAgainstDefinition(&sb, "standalone", true, false, &err)) << err;
    EXPECT_FALSE(sb.browser);
    // The game's info follows the definition too: launch.json's "browser" field is not copied.
    EXPECT_EQ(launch::gameInfoOf(nb).extra.count("browser"), 0u);
    EXPECT_EQ(launch::gameInfoOf(b).extra.at("browser"), "1");
    EXPECT_EQ(launch::definitionDirs(false).size(), 2u);
    EXPECT_EQ(launch::definitionDirs(false)[0], launch::kUserDefinitions);
    ASSERT_EQ(launch::definitionDirs(true).size(), 1u);
    EXPECT_EQ(launch::definitionDirs(true)[0], launch::kShippedDefinitions);
    EXPECT_EQ(launch::definitionDirs(false, "user"), launch::definitionDirs(false));
    EXPECT_EQ(launch::definitionDirs(false, "image"), launch::definitionDirs(true));
}

TEST(LaunchSpec, GroupsUinputOnlyForAPort) {
    const std::vector<std::string> base = {"video", "render", "input", "audio", "library"};
    EXPECT_EQ(nanoGroupNames(), base);   // the stage's too: never uinput
    for (const char* kind : {"retroarch", "standalone", "app"}) EXPECT_EQ(launchGroupNames(kind), base) << kind;
    std::vector<std::string> port = base;
    port.push_back("uinput");
    EXPECT_EQ(launchGroupNames("port"), port);
    const std::map<std::string, gid_t> g =
        launch::parseGroupFile("root:x:0:\n# comment\nvideo:x:44:nano\nbroken\nuinput:x:990:\nbad:x:zz:\n");
    EXPECT_EQ(g.size(), 3u);
    EXPECT_EQ(g.at("video"), 44u);
    EXPECT_EQ(g.at("uinput"), 990u);
    EXPECT_EQ(g.count("bad"), 0u);
}

TEST(LaunchSpec, TheGamesEnvironment) {
    launch::Spec s;
    std::string err;
    ASSERT_TRUE(launch::parseSpec(R"({"definition": "p", "kind": "port", "argv": ["/a"], "hook": "preload",
        "sdl": "preload", "abi": "armhf", "env": {"LD_PRELOAD": "/own.so", "ALSA_CARD": "9", "X": "1"}})", &s, &err));
    const GameInfo g = launch::gameInfoOf(s);
    EXPECT_EQ(g.hook, "on");
    EXPECT_EQ(g.extra.at("hook"), "preload");
    EXPECT_EQ(g.extra.count("definition"), 0u);
    EXPECT_EQ(g.extra.at("rotation"), "0");   // no rotation in launch.json reads 0
    launch::Spec r;
    ASSERT_TRUE(launch::parseSpec(R"({"definition": "r", "kind": "retroarch", "argv": ["/a"], "rotation": 270})", &r,
                                  &err));
    EXPECT_EQ(launch::gameInfoOf(r).extra.at("rotation"), "270");
    std::set<std::string> present = {launch::kHookLib32, launch::kSdlLib32};
    auto exists = [&](const std::string& p) { return present.count(p) > 0; };
    Env e;
    launch::overlayEnvironment(g, true, exists, &e);
    EXPECT_EQ(e.get("SDL_VIDEODRIVER"), "kmsdrm");
    EXPECT_EQ(e.get("SDL_JOYSTICK_HIDAPI"), "0");
    EXPECT_EQ(e.get("SDL_JOYSTICK_DISABLE_UDEV"), "1");   // a pad that joins mid-game is seen
    EXPECT_EQ(e.get("THIMSY_OVERLAY_SOCK"), "/run/thimsy/overlay.sock");
    EXPECT_EQ(e.get("THIMSY_RESCUE_SOCK"), "/run/thimsy/rescue.sock");   // the CPU Quick Menu (D13c)
    EXPECT_EQ(e.get("LD_PRELOAD"), std::string(launch::kSdlLib32) + ":" + launch::kHookLib32);
    // No stage, a missing library, hook none, wayland.
    Env f;
    present.clear();
    launch::overlayEnvironment(g, false, exists, &f);
    EXPECT_FALSE(f.has("THIMSY_OVERLAY_SOCK"));
    EXPECT_FALSE(f.has("THIMSY_RESCUE_SOCK"));
    EXPECT_FALSE(f.has("LD_PRELOAD"));
    GameInfo w = g;
    w.display = "wayland";
    Env h;
    launch::overlayEnvironment(w, true, exists, &h);
    EXPECT_EQ(h.size(), 0u);
    // ORIENT D4d (CU-W40-D4-4): rotation_mode hook asks the hook for its turned copy, only with the hook in.
    EXPECT_FALSE(e.has(launch::kTurnCopyVar));
    GameInfo t = g;
    t.extra["rotation_mode"] = "hook";
    t.extra["rotation"] = "90";
    Env te;
    launch::overlayEnvironment(t, true, exists, &te);
    EXPECT_EQ(te.get("THIMSY_TURN_COPY"), "1");
    t.extra["hook"] = "linked";
    Env tl;
    launch::overlayEnvironment(t, true, exists, &tl);
    EXPECT_EQ(tl.get("THIMSY_TURN_COPY"), "1");
    t.extra["hook"] = "none";
    Env tn;
    launch::overlayEnvironment(t, true, exists, &tn);
    EXPECT_FALSE(tn.has("THIMSY_TURN_COPY"));
    t.extra["hook"] = "preload";
    t.extra["rotation_mode"] = "sdl";
    Env ts;
    launch::overlayEnvironment(t, true, exists, &ts);
    EXPECT_EQ(ts.get("THIMSY_TURN_COPY"), "auto");   // a port (CU-TURN-6, below)
    t.extra["rotation_mode"] = "hook";
    t.display = "wayland";
    Env tw;
    launch::overlayEnvironment(t, true, exists, &tw);
    EXPECT_FALSE(tw.has("THIMSY_TURN_COPY"));
    // CU-TURN-6: a port on a turned panel: whatever its script starts is turned, except what turns itself.
    // An emulator on Thimsy's SDL, a port that turns nothing, one without the hook, and an unturned output
    // get none.
    auto turnCopy = [&](const char* kind, const char* mode, const char* hook, const char* rotation) {
        GameInfo p = g;
        p.kind = kind;
        p.display = "kms";
        p.extra["rotation_mode"] = mode;
        p.extra["hook"] = hook;
        p.extra["rotation"] = rotation;
        Env pe;
        launch::overlayEnvironment(p, true, exists, &pe);
        return pe.has(launch::kTurnCopyVar) ? pe.get(launch::kTurnCopyVar) : std::string("unset");
    };
    EXPECT_EQ(turnCopy("port", "sdl", "preload", "90"), "auto");
    EXPECT_EQ(turnCopy("port", "sdl", "preload", "180"), "auto");
    EXPECT_EQ(turnCopy("port", "hook", "preload", "270"), "1");
    EXPECT_EQ(turnCopy("port", "sdl", "preload", "0"), "unset");
    EXPECT_EQ(turnCopy("port", "hook", "preload", "0"), "unset");
    EXPECT_EQ(turnCopy("port", "sdl", "none", "90"), "unset");
    EXPECT_EQ(turnCopy("port", "none", "preload", "90"), "unset");
    EXPECT_EQ(turnCopy("standalone", "sdl", "preload", "90"), "unset");
    // From launch.json as Nano writes it: rotation_mode reaches the environment through GameInfo::extra.
    launch::Spec hs;
    ASSERT_TRUE(launch::parseSpec(R"({"definition": "p", "kind": "port", "argv": ["/a"], "rotation": 90,
        "rotation_mode": "hook"})", &hs, &err));
    Env he;
    launch::overlayEnvironment(launch::gameInfoOf(hs), true, exists, &he);
    EXPECT_EQ(he.get("THIMSY_TURN_COPY"), "1");
    // The session's values win, LD_PRELOAD joins with the session's first.
    Env session;
    session.set("ALSA_CARD", "1");
    session.set("LD_PRELOAD", "/usr/lib/thimsy/libthimsy-plane.so");
    const std::vector<std::string> env = launch::mergeGameEnvironment(s, session);
    EXPECT_EQ(envValue(env, "ALSA_CARD"), "1");
    EXPECT_EQ(envValue(env, "X"), "1");
    EXPECT_EQ(envValue(env, "LD_PRELOAD"), "/usr/lib/thimsy/libthimsy-plane.so:/own.so");
    // Never init's HOME=/, which is read-only: /storage unless the definition names its own. The
    // caches stay the game's (~/.cache), not Nano's.
    EXPECT_EQ(envValue(env, "HOME"), "/storage");
    EXPECT_EQ(envValue(env, "XDG_CACHE_HOME"), "<unset>");
    launch::Spec own = s;
    own.env.emplace_back("HOME", "/storage/ports/x");
    EXPECT_EQ(envValue(launch::mergeGameEnvironment(own, session), "HOME"), "/storage/ports/x");
    // The session's limit on Mesa's cache is a default: the definition's own wins.
    session.set("MESA_SHADER_CACHE_MAX_SIZE", "16M");
    EXPECT_EQ(envValue(launch::mergeGameEnvironment(own, session), "MESA_SHADER_CACHE_MAX_SIZE"), "16M");
    own.env.emplace_back("MESA_SHADER_CACHE_MAX_SIZE", "200M");
    EXPECT_EQ(envValue(launch::mergeGameEnvironment(own, session), "MESA_SHADER_CACHE_MAX_SIZE"), "200M");
}

TEST(LaunchSpec, TheStagesArgv) {
    launch::Spec s;
    s.definition = "ppsspp";
    s.output = "HDMI-A-1";
    s.rotation = 90;
    EXPECT_EQ(launch::stageArgv("/usr/bin/thimsy-stage", s, "/sys/fs/cgroup/thimsy/launch-2/game",
                                "/run/thimsy/launch.json", ""),
              (std::vector<std::string>{"/usr/bin/thimsy-stage", "--display", "kms", "--def", "ppsspp", "--output",
                                        "HDMI-A-1", "--rotation", "90", "--cgroup",
                                        "/sys/fs/cgroup/thimsy/launch-2/game", "--launch", "/run/thimsy/launch.json"}));
    s.output.clear();
    EXPECT_EQ(launch::stageArgv("st", s, "", "", "").size(), 7u);
    EXPECT_EQ(launch::stageArgv("st", s, "", "", "/r/sys").back(), "/r/sys");
}

TEST(LaunchChannel, Messages) {
    launch::ChanIn m = launch::parseChannel("hello 1\n");
    EXPECT_EQ(m.kind, launch::ChanKind::Hello);
    EXPECT_EQ(m.version, 1);
    m = launch::parseChannel("spawn stdin stderr");
    EXPECT_EQ(m.kind, launch::ChanKind::Spawn);
    EXPECT_EQ(m.names, (std::vector<std::string>{"stdin", "stderr"}));
    EXPECT_EQ(launch::parseChannel("spawn").kind, launch::ChanKind::Spawn);
    EXPECT_EQ(launch::parseChannel("spawn stderr stdin").kind, launch::ChanKind::Invalid);   // order
    EXPECT_EQ(launch::parseChannel("spawn stderr stderr").kind, launch::ChanKind::Invalid);
    EXPECT_EQ(launch::parseChannel("spawn tty").kind, launch::ChanKind::Invalid);
    EXPECT_EQ(launch::parseChannel("frozen sleep").kind, launch::ChanKind::Frozen);
    EXPECT_EQ(launch::parseChannel("thawed sleep").kind, launch::ChanKind::Thawed);
    m = launch::parseChannel("freeze-failed sleep no cgroup here");
    EXPECT_EQ(m.kind, launch::ChanKind::FreezeFailed);
    EXPECT_EQ(m.why, "no cgroup here");
    EXPECT_EQ(launch::parseChannel("thaw-failed sleep x").kind, launch::ChanKind::ThawFailed);
    EXPECT_EQ(launch::parseChannel("frozen").kind, launch::ChanKind::Invalid);
    m = launch::parseChannel("closed graceful");
    EXPECT_EQ(m.kind, launch::ChanKind::Closed);
    EXPECT_FALSE(m.saved);
    EXPECT_TRUE(launch::parseChannel("closed graceful saved").saved);
    EXPECT_TRUE(launch::parseChannel("closed killed saved").saved);
    EXPECT_EQ(launch::parseChannel("closed graceful save").kind, launch::ChanKind::Invalid);
    EXPECT_EQ(launch::parseChannel("closed now saved").kind, launch::ChanKind::Invalid);
    EXPECT_EQ(m.why, "graceful");
    EXPECT_EQ(launch::parseChannel("closed term").why, "term");
    EXPECT_EQ(launch::parseChannel("closed killed").why, "killed");
    // ROOT-ORDERS-1: the stage's signals for the game, by name and only these three.
    m = launch::parseChannel("signal term");
    EXPECT_EQ(m.kind, launch::ChanKind::Signal);
    EXPECT_EQ(m.signal, SIGTERM);
    EXPECT_EQ(launch::parseChannel("signal cont").signal, SIGCONT);
    EXPECT_EQ(launch::parseChannel("signal kill").signal, SIGKILL);
    EXPECT_EQ(launch::parseChannel("signal").kind, launch::ChanKind::Invalid);
    EXPECT_EQ(launch::parseChannel("signal stop").kind, launch::ChanKind::Invalid);
    EXPECT_EQ(launch::parseChannel("signal 9").kind, launch::ChanKind::Invalid);
    EXPECT_EQ(launch::parseChannel("signal term 1").kind, launch::ChanKind::Invalid);   // no pid is taken
    EXPECT_EQ(launch::parseChannel("closed now").kind, launch::ChanKind::Invalid);
    EXPECT_EQ(launch::parseChannel("closed").kind, launch::ChanKind::Invalid);
    EXPECT_EQ(launch::parseChannel("").kind, launch::ChanKind::Invalid);
    EXPECT_EQ(launch::parseChannel("hello x").kind, launch::ChanKind::Invalid);
    // Keep Running (parity item 19).
    EXPECT_EQ(launch::parseChannel("parked").kind, launch::ChanKind::Parked);
    EXPECT_EQ(launch::parseChannel("parked\n").kind, launch::ChanKind::Parked);
    EXPECT_EQ(launch::parseChannel("unparked").kind, launch::ChanKind::Unparked);
    m = launch::parseChannel("unpark-failed thaw not written");
    EXPECT_EQ(m.kind, launch::ChanKind::UnparkFailed);
    EXPECT_EQ(m.why, "thaw not written");
    EXPECT_EQ(launch::parseChannel("parked x").kind, launch::ChanKind::Invalid);
    EXPECT_EQ(launch::parseChannel("unparked 1").kind, launch::ChanKind::Invalid);
    EXPECT_EQ(launch::exitedMessage(77, 3 << 8), "exited 77 code 3");
    EXPECT_EQ(launch::exitedMessage(77, SIGKILL), "exited 77 signal 9");
}

// ---- The fake cgroup tree ----------------------------------------------------------------------

TEST(Cgroup, TheFakeTree) {
    const std::string root = tempDir();
    CgroupTree t(root + "/sys/fs/cgroup", true);
    std::string err;
    ASSERT_TRUE(t.ensureMounted(root + "/proc/self/mounts", &err)) << err;
    ASSERT_TRUE(t.makeLaunch(3, false, 0, 0, &err)) << err;
    EXPECT_FALSE(exists(t.stageDir(3) + "/memory.swap.max"));   // no memory controller
    EXPECT_TRUE(isDir(t.stageDir(3)));
    EXPECT_TRUE(isDir(t.gameDir(3)));
    EXPECT_FALSE(t.makeLaunch(3, false, 0, 0, &err));   // exists: left alone
    EXPECT_TRUE(isDir(t.gameDir(3)));
    CgroupEvents ev;
    ASSERT_TRUE(t.events(t.gameDir(3), &ev));
    EXPECT_FALSE(ev.populated);
    EXPECT_TRUE(t.freeze(t.gameDir(3), true, &err));
    EXPECT_EQ(readAt(t.gameDir(3) + "/cgroup.freeze"), "1");
    ASSERT_TRUE(t.events(t.gameDir(3), &ev));
    EXPECT_TRUE(ev.frozen);
    EXPECT_TRUE(t.kill(t.launchDir(3), &err));
    EXPECT_EQ(readAt(t.launchDir(3) + "/cgroup.kill"), "1");
    writeAt(t.gameDir(3) + "/cgroup.procs", "12\n34\n");
    EXPECT_EQ(t.procs(t.gameDir(3)), (std::vector<pid_t>{12, 34}));
    ASSERT_TRUE(t.makeLaunch(10, false, 0, 0, &err));
    EXPECT_EQ(t.launches(), (std::vector<int>{3, 10}));
    EXPECT_TRUE(t.removeLaunch(3, &err));
    EXPECT_FALSE(isDir(t.launchDir(3)));
    EXPECT_EQ(t.launches(), (std::vector<int>{10}));
    // The child's join writes "0" into the cgroup's cgroup.procs.
    EXPECT_TRUE(CgroupTree::joinSelf((t.gameDir(10) + "/cgroup.procs").c_str()));
    EXPECT_EQ(readAt(t.gameDir(10) + "/cgroup.procs"), "0");
    // From outside, the pid; a cgroup that is not there says why.
    // With the memory controller the stage and the Quick Menu stay in memory; the game's may go.
    writeAt(root + "/sys/fs/cgroup/cgroup.controllers", "cpu io memory pids\n");
    ASSERT_TRUE(t.makeLaunch(11, false, 0, 0, &err));
    EXPECT_EQ(readAt(t.stageDir(11) + "/memory.swap.max"), "0");
    EXPECT_FALSE(exists(t.gameDir(11) + "/memory.swap.max"));
    EXPECT_FALSE(exists(t.launchDir(11) + "/memory.swap.max"));
    EXPECT_TRUE(t.removeLaunch(11, &err));
    EXPECT_TRUE(CgroupTree::moveIn(t.gameDir(10), 4321));
    EXPECT_EQ(readAt(t.gameDir(10) + "/cgroup.procs"), "4321");
    EXPECT_FALSE(CgroupTree::moveIn(t.gameDir(11), 4321));
    EXPECT_EQ(errno, ENOENT);
    removeTree(root);
}

TEST(Cgroup, Parsing) {
    CgroupEvents ev;
    EXPECT_TRUE(parseCgroupEvents("populated 1\nfrozen 0\n", &ev));
    EXPECT_TRUE(ev.populated);
    EXPECT_FALSE(ev.frozen);
    EXPECT_FALSE(parseCgroupEvents("nothing 1\n", &ev));
    EXPECT_EQ(launchNumberOf("launch-12"), 12);
    EXPECT_EQ(launchNumberOf("launch-"), 0);
    EXPECT_EQ(launchNumberOf("launch-1x"), 0);
    EXPECT_EQ(launchNumberOf("stage"), 0);
}

// ---- The module --------------------------------------------------------------------------------

TEST_F(LaunchTest, WithNoStageTheSessionForksTheGameItself) {
    startHost();
    EXPECT_EQ(send("1:launch"), "");   // answered once the game runs
    EXPECT_EQ(services.holds, 1);
    EXPECT_TRUE(services.spawned.empty());   // Nano has not exited yet
    host->launchReady();                     // it has
    ASSERT_EQ(services.spawned.size(), 1u);
    const SpawnSpec& g = services.spawned[0];
    EXPECT_EQ(g.argv[0], "/usr/bin/retroarch");
    EXPECT_TRUE(g.newSession);
    EXPECT_TRUE(static_cast<bool>(g.preExec));
    EXPECT_EQ(g.logFile, services.root() + "/run/thimsy/log/nano/game.log");
    // game.log is in Nano's folder: given again first, then opened without O_CREAT, so root never
    // makes it there (PR #98 review).
    EXPECT_EQ(services.givenLogs, (std::vector<std::string>{"game.log"}));
    EXPECT_TRUE(g.logMustExist);
    EXPECT_TRUE(hasEntry(g.env, "GALLIUM_DRIVER=softpipe"));
    EXPECT_TRUE(hasEntry(g.env, "LIBGL_ALWAYS_SOFTWARE=1"));
    EXPECT_TRUE(hasEntry(g.env, "SDL_VIDEODRIVER=kmsdrm"));
    EXPECT_TRUE(hasEntry(g.env, "LANG=en_US.UTF-8"));
    EXPECT_EQ(envValue(g.env, "THIMSY_OVERLAY_SOCK"), "<unset>");   // no stage, no overlay
    EXPECT_EQ(envValue(g.env, "THIMSY_RESCUE_SOCK"), "<unset>");
    EXPECT_EQ(envValue(g.env, "LD_PRELOAD"), "/usr/lib/game-own.so");   // RetroArch links the hook
    ASSERT_EQ(services.answers.size(), 1u);
    EXPECT_EQ(services.answers[0], "1:ok");
    const pid_t game = services.spawnedPids[0];
    EXPECT_EQ(key("sys.thimsy.game.pid"), std::to_string(game));
    EXPECT_EQ(key("sys.thimsy.game.definition"), "retroarch");
    EXPECT_EQ(key("sys.thimsy.game.kind"), "retroarch");
    EXPECT_EQ(key("sys.thimsy.stage.pid"), "");
    EXPECT_TRUE(isDir(cg("/launch-1/game")));
    EXPECT_TRUE(isDir(cg("/launch-1/stage")));
    EXPECT_EQ(services.jailCalls, 1);   // the game gets Nano's eMMC jail (decision I40)

    // A sleep with no stage: the session freezes the game's cgroup itself, and thaws it.
    ASSERT_GE(step(SleepPhase::PreSuspend, "freeze"), 0);
    host->runSleepStep(step(SleepPhase::PreSuspend, "freeze"));
    EXPECT_EQ(readAt(cg("/launch-1/game/cgroup.freeze")), "1");
    host->runSleepStep(step(SleepPhase::PostWake, "thaw"));
    EXPECT_EQ(readAt(cg("/launch-1/game/cgroup.freeze")), "0");

    // A second launch while this one runs is refused.
    EXPECT_EQ(send("2:launch"), "error:a launch is already starting or running");

    services.endChild(game, SIGTERM);
    EXPECT_TRUE(services.logged("cgroup.kill on launch-1"));
    EXPECT_FALSE(isDir(cg("/launch-1")));
    EXPECT_EQ(key("sys.thimsy.game.pid"), "");
    EXPECT_EQ(key("sys.thimsy.game.definition"), "");
    EXPECT_EQ(key("sys.thimsy.game.kind"), "");
    EXPECT_EQ(services.ended, 1);   // Nano comes back

    // The next launch is launch-2, and starts at once when Nano had already gone.
    services.nanoUp = false;
    EXPECT_EQ(send("3:launch"), "");
    EXPECT_EQ(services.answers.back(), "3:ok");
    EXPECT_TRUE(isDir(cg("/launch-2/game")));
    services.endChild(services.spawnedPids.back(), SIGTERM);
    EXPECT_EQ(services.ended, 2);
}

// A module that gets a launch's files ready first (the ports' folder, modules/PortsFolder.h).
struct FilesModule : Module {
    struct State {
        Context* ctx = nullptr;
        bool ready = false;
        std::string asked;   // the definitions it prepared, each with a space
        int ended = 0;
    };
    explicit FilesModule(State* s) : s_(s) {}
    const char* name() const override { return "Files"; }
    bool start(Context& ctx) override {
        s_->ctx = &ctx;
        return true;
    }
    bool launchFilesReady(Context&, const GameInfo& g) override { return s_->ready || g.definition != "ppsspp"; }
    void prepareLaunchFiles(Context&, const GameInfo& g) override { s_->asked += g.definition + " "; }
    void onLaunchEnded(Context&) override { ++s_->ended; }
    State* s_;
};
const char kFilesGame[] = R"({"definition": "ppsspp", "kind": "standalone", "argv": ["/usr/bin/PPSSPPSDL", "/r/a.iso"]})";

TEST_F(LaunchTest, ALaunchWaitsForItsFiles) {
    FilesModule::State files;
    startHost(std::unique_ptr<Module>(new FilesModule(&files)));
    writeAt(services.root() + "/run/thimsy/launch.json", kFilesGame);
    EXPECT_EQ(send("1:launch"), "");
    EXPECT_EQ(files.asked, "");   // not while Nano still draws
    host->launchReady();
    EXPECT_EQ(files.asked, "ppsspp ");
    EXPECT_TRUE(services.spawned.empty());
    EXPECT_TRUE(services.answers.empty());
    EXPECT_EQ(send("2:launch"), "error:a launch is already starting or running");
    files.ctx->launchFilesDone("");
    ASSERT_EQ(services.spawned.size(), 1u);
    EXPECT_EQ(services.answers.back(), "1:ok");
    files.ctx->launchFilesDone("late");   // nobody waits
    EXPECT_EQ(services.ended, 0);
    services.endChild(services.spawnedPids[0], SIGTERM);
    EXPECT_EQ(services.ended, 1);
    // A launch that needs none starts as ever.
    writeAt(services.root() + "/run/thimsy/launch.json", kRetroarchLaunch);
    services.nanoUp = false;
    EXPECT_EQ(send("3:launch"), "");
    EXPECT_EQ(services.answers.back(), "3:ok");
    EXPECT_EQ(files.asked, "ppsspp ");
    services.endChild(services.spawnedPids.back(), SIGTERM);
}

TEST_F(LaunchTest, WithoutItsFilesTheHomeComesBack) {
    FilesModule::State files;
    startHost(std::unique_ptr<Module>(new FilesModule(&files)));
    writeAt(services.root() + "/run/thimsy/launch.json", kFilesGame);
    EXPECT_EQ(send("1:launch"), "");
    host->launchReady();
    files.ctx->launchFilesDone("no room");
    EXPECT_TRUE(services.spawned.empty());
    ASSERT_EQ(services.answers.size(), 1u);
    EXPECT_NE(services.answers[0].find("1:error:no room"), std::string::npos) << services.answers[0];
    EXPECT_EQ(services.ended, 1);
    EXPECT_EQ(send("2:launch"), "");   // and the next one is taken
}

TEST_F(LaunchTest, APowerOffDropsALaunchThatWaitsForItsFiles) {
    FilesModule::State files;
    startHost(std::unique_ptr<Module>(new FilesModule(&files)));
    writeAt(services.root() + "/run/thimsy/launch.json", kFilesGame);
    EXPECT_EQ(send("1:launch"), "");
    host->launchReady();
    EXPECT_EQ(host->closeGame(false), 0);
    EXPECT_EQ(services.answers.back(), "1:error:the session closes everything");
    files.ctx->launchFilesDone("");
    EXPECT_TRUE(services.spawned.empty());
}

// Programs from the games drive (linux/docs/programs.md 4; the Programs module's part is a fake).
struct ProgramsFake : Module {
    struct State {
        programs_test::Kernel kernel;
        std::string trouble;        // programTrouble's answer
        std::string mountTrouble;   // mountPrograms'
        std::string doneTrouble;    // programsDone's
        std::string calls;
    };
    explicit ProgramsFake(State* s) : s_(s), sys_(std::make_shared<programs_test::FakeProgramSys>(s->kernel)) {}
    const char* name() const override { return "Programs"; }
    std::string programTrouble(Context&, const std::vector<std::string>& argv) override {
        s_->calls += "ask " + argv[0] + ";";
        return s_->trouble;
    }
    std::string mountPrograms(Context&, const std::vector<std::string>& argv,
                              std::shared_ptr<ProgramMounts>* mounts) override {
        s_->calls += "mount " + argv[0] + ";";
        if (!s_->mountTrouble.empty()) return s_->mountTrouble;
        *mounts = std::make_shared<ProgramMounts>(sys_, "/storage/X");
        ProgramMounts::One one;
        one.id = argv[0];
        s_->kernel.give("mount", &one.mount);
        s_->kernel.give("device", &one.hold);
        (*mounts)->all.push_back(one);
        return "";
    }
    std::string programsDone(Context&, std::shared_ptr<ProgramMounts> mounts) override {
        s_->calls += "done " + mounts->all[0].id + ";";
        return s_->doneTrouble;
    }
    State* s_;
    std::shared_ptr<ProgramSys> sys_;
};

TEST_F(LaunchTest, AProgramThatIsNotThereIsSaidWhileNanoIsUp) {
    ProgramsFake::State p;
    p.trouble = "program:missing:ppsspp";
    startHost(std::unique_ptr<Module>(new ProgramsFake(&p)));
    writeAt(services.root() + "/run/thimsy/launch.json", kFilesGame);
    services.store().set("sys.thimsy.launch.next_kind", "app");   // the program's trouble says more
    EXPECT_EQ(send("1:launch"), "error:program:missing:ppsspp");
    EXPECT_EQ(services.holds, 0);
    EXPECT_TRUE(services.spawned.empty());
    EXPECT_NE(toast().find("\"arg\":\"program:missing:ppsspp\""), std::string::npos) << toast();
    EXPECT_EQ(p.calls, "ask /usr/bin/PPSSPPSDL;");
    p.trouble.clear();   // got back: it starts
    EXPECT_EQ(send("2:launch"), "");
    host->launchReady();
    EXPECT_EQ(services.answers.back(), "2:ok");
    services.endChild(services.spawnedPids[0], SIGTERM);
}

TEST_F(LaunchTest, AProgramsMountsLastAsLongAsItsLaunch) {
    ProgramsFake::State p;
    startHost(std::unique_ptr<Module>(new ProgramsFake(&p)));
    EXPECT_EQ(send("1:launch"), "");
    EXPECT_EQ(p.kernel.open.size(), 0u);   // Nano still draws
    host->launchReady();
    // The child has its mounts; the session keeps the device, by which it asks for damage at the end.
    ASSERT_EQ(p.kernel.open.size(), 1u);
    EXPECT_EQ(p.kernel.open.begin()->second, "device");
    EXPECT_EQ(p.calls, "ask /usr/bin/retroarch;mount /usr/bin/retroarch;");
    services.endChild(services.spawnedPids[0], SIGTERM);
    EXPECT_TRUE(p.kernel.nothingLeft());
    EXPECT_EQ(p.calls, "ask /usr/bin/retroarch;mount /usr/bin/retroarch;done /usr/bin/retroarch;");
    EXPECT_EQ(toast().find("program:"), std::string::npos) << toast();
}

TEST_F(LaunchTest, AProgramThatDoesNotMountBringsNanoBackWithItsName) {
    ProgramsFake::State p;
    p.mountTrouble = "program:damaged:retroarch";
    startHost(std::unique_ptr<Module>(new ProgramsFake(&p)));
    EXPECT_EQ(send("1:launch"), "");
    host->launchReady();
    EXPECT_TRUE(services.spawned.empty());
    EXPECT_EQ(services.answers.back(), "1:error:program:damaged:retroarch");
    EXPECT_EQ(services.ended, 1);
    EXPECT_FALSE(isDir(cg("/launch-1")));
    EXPECT_NE(toast().find("\"arg\":\"program:damaged:retroarch\""), std::string::npos) << toast();
}

TEST_F(LaunchTest, UnderAStageAProgramThatDoesNotMountIsNamedToo) {
    ProgramsFake::State p;
    p.mountTrouble = "program:failed:retroarch";
    installStage();
    startHost(std::unique_ptr<Module>(new ProgramsFake(&p)));
    send("1:launch");
    host->launchReady();
    ASSERT_TRUE(stageSend("spawn"));
    host->fdReady(sessionEnd());
    EXPECT_EQ(stageRecv(), "spawn-failed program:failed:retroarch");
    services.endChildCode(services.spawnedPids[0], 1);
    EXPECT_EQ(services.ended, 1);
    EXPECT_NE(toast().find("\"arg\":\"program:failed:retroarch\""), std::string::npos) << toast();
}

TEST_F(LaunchTest, AProgramThatProvedDamagedAsItRan) {
    ProgramsFake::State p;
    p.doneTrouble = "program:damaged:retroarch";
    startHost(std::unique_ptr<Module>(new ProgramsFake(&p)));
    send("1:launch");
    host->launchReady();
    services.endChild(services.spawnedPids[0], SIGTERM);
    EXPECT_NE(toast().find("\"arg\":\"program:damaged:retroarch\""), std::string::npos) << toast();
    // At a power-off nobody is there to read it.
    removeTree(services.root() + "/storage/.config/thimsy/data/system/nano_prompt/toast.json");
    services.nanoUp = false;
    send("2:launch");
    services.store().set("sys.thimsy.shutdown_started", "1");
    services.endChild(services.spawnedPids.back(), SIGTERM);
    EXPECT_EQ(toast().find("program:"), std::string::npos) << toast();
}

TEST_F(LaunchTest, TheNextGamesProgramsTakeThePlaceOfTheLasts) {
    ProgramsFake::State p;
    installStage();
    startHost(std::unique_ptr<Module>(new ProgramsFake(&p)));
    send("1:launch");
    host->launchReady();
    const int chan = sessionEnd();
    stageSend("spawn");
    host->fdReady(chan);
    ASSERT_EQ(services.spawned.size(), 2u);
    stageRecv();
    services.endChild(services.spawnedPids[1], SIGTERM);
    stageRecv();
    stageSend("between");
    host->fdReady(chan);
    writeAt(services.root() + "/run/thimsy/launch.json", kFilesGame);
    p.calls.clear();
    EXPECT_EQ(send("2:next"), "");
    EXPECT_EQ(stageRecv(), "next");
    stageSend("spawn");
    host->fdReady(chan);
    ASSERT_EQ(services.spawned.size(), 3u);
    EXPECT_EQ(p.calls, "ask /usr/bin/PPSSPPSDL;done /usr/bin/retroarch;mount /usr/bin/PPSSPPSDL;");
    EXPECT_EQ(p.kernel.open.size(), 1u);
    services.endChild(services.spawnedPids[2], SIGTERM);
    stageRecv();
    services.endChild(services.spawnedPids[0], SIGTERM);
    EXPECT_TRUE(p.kernel.nothingLeft());
}

TEST_F(LaunchTest, ANextGameWhoseProgramIsNotThereEndsTheLaunch) {
    ProgramsFake::State p;
    installStage();
    startHost(std::unique_ptr<Module>(new ProgramsFake(&p)));
    send("1:launch");
    host->launchReady();
    const int chan = sessionEnd();
    stageSend("spawn");
    host->fdReady(chan);
    stageRecv();
    services.endChild(services.spawnedPids[1], SIGTERM);
    stageRecv();
    stageSend("between");
    host->fdReady(chan);
    writeAt(services.root() + "/run/thimsy/launch.json", kFilesGame);
    p.trouble = "program:other:ppsspp";
    EXPECT_EQ(send("2:next"), "");
    EXPECT_EQ(services.answers.back(), "2:error:program:other:ppsspp");
    EXPECT_EQ(stageRecv(), "close");
    services.endChildCode(services.spawnedPids[0], 4);
    EXPECT_NE(toast().find("\"arg\":\"program:other:ppsspp\""), std::string::npos) << toast();
}

// The stage waits a short time for its next game; one whose files take long gets a launch of its own.
TEST_F(LaunchTest, ANextGameThatNeedsItsFilesStartsInALaunchOfItsOwn) {
    FilesModule::State files;
    installStage();
    startHost(std::unique_ptr<Module>(new FilesModule(&files)));
    EXPECT_EQ(send("1:launch"), "");
    host->launchReady();
    const int chan = sessionEnd();
    ASSERT_TRUE(stageSend("hello 1"));
    ASSERT_TRUE(stageSend("spawn"));
    host->fdReady(chan);
    ASSERT_EQ(services.spawned.size(), 2u);
    stageRecv();
    services.endChild(services.spawnedPids[1], SIGTERM);
    stageRecv();
    ASSERT_TRUE(stageSend("between"));
    host->fdReady(chan);
    writeAt(services.root() + "/run/thimsy/launch.json", kFilesGame);
    EXPECT_EQ(send("2:next"), "");
    EXPECT_EQ(services.answers.back(), "2:ok");
    services.endChild(services.spawnedPids[0], SIGTERM);   // the stage
    EXPECT_EQ(files.asked, "ppsspp ");
    const size_t spawned = services.spawned.size();
    files.ctx->launchFilesDone("");
    EXPECT_EQ(services.spawned.size(), spawned + 1);
    EXPECT_EQ(services.ended, 0);   // no home between the two
    EXPECT_TRUE(isDir(cg("/launch-2")));
}

TEST_F(LaunchTest, TheStageAsksForTheGameOverTheLaunchChannel) {
    installStage();
    startHost();
    EXPECT_EQ(send("1:launch"), "");
    host->launchReady();
    ASSERT_EQ(services.spawned.size(), 1u);
    const SpawnSpec& st = services.spawned[0];
    EXPECT_EQ(st.argv, (std::vector<std::string>{services.root() + "/usr/bin/thimsy-stage", "--display", "kms", "--def",
                                                 "retroarch", "--output", "DSI-1", "--rotation", "270", "--cgroup",
                                                 cg("/launch-1/game"), "--launch",
                                                 services.root() + "/run/thimsy/launch.json", "--sysfs",
                                                 services.root() + "/sys"}));
    EXPECT_TRUE(hasEntry(st.env, "THIMSY_LAUNCH_ID=1"));
    // The GPU pack's, for the overlay the stage starts; nothing else of a game's environment.
    EXPECT_TRUE(hasEntry(st.env, "GALLIUM_DRIVER=softpipe"));
    EXPECT_TRUE(hasEntry(st.env, "LIBGL_ALWAYS_SOFTWARE=1"));
    EXPECT_EQ(envValue(st.env, "LD_PRELOAD"), "<unset>");
    EXPECT_EQ(envValue(st.env, "SDL_VIDEODRIVER"), "<unset>");
    EXPECT_TRUE(hasEntry(st.env, "HOME=" + services.root() + "/storage"));   // the overlay is Nano too
    EXPECT_TRUE(hasEntry(st.env, "XDG_CACHE_HOME=" + services.root() + "/storage/.cache/thimsy"));
    EXPECT_TRUE(hasEntry(st.env, "THIMSY_LAUNCH_KIND=retroarch"));
    EXPECT_TRUE(hasEntry(st.env, "THIMSY_LAUNCH_CGROUP=/sys/fs/cgroup/thimsy/launch-1"));
    EXPECT_EQ(st.logFile, services.root() + "/run/thimsy/log/stage.log");
    EXPECT_FALSE(st.logMustExist);   // root's own log folder: made as usual
    EXPECT_TRUE(services.givenLogs.empty());
    const pid_t stage = services.spawnedPids[0];
    EXPECT_EQ(key("sys.thimsy.stage.pid"), std::to_string(stage));
    EXPECT_EQ(services.answers.back(), "1:ok");
    ASSERT_GE(gStageEnd, 0);
    const int chan = sessionEnd();
    ASSERT_GE(chan, 0);

    // hello, then spawn with the write end of a log pipe.
    int pipeFds[2];
    ASSERT_EQ(pipe(pipeFds), 0);
    ASSERT_TRUE(stageSend("hello 1"));
    ASSERT_TRUE(stageSend("spawn stderr", pipeFds[1]));
    close(pipeFds[1]);
    host->fdReady(chan);
    ASSERT_EQ(services.spawned.size(), 2u);
    const pid_t game = services.spawnedPids[1];
    EXPECT_TRUE(services.spawned[1].logMustExist);
    EXPECT_EQ(services.givenLogs, (std::vector<std::string>{"game.log"}));
    EXPECT_TRUE(hasEntry(services.spawned[1].env, "THIMSY_OVERLAY_SOCK=/run/thimsy/overlay.sock"));
    EXPECT_TRUE(hasEntry(services.spawned[1].env, "THIMSY_RESCUE_SOCK=/run/thimsy/rescue.sock"));
    bool gotFd = false;
    EXPECT_EQ(stageRecv(&gotFd), "spawned " + std::to_string(game));
    // The game is in its cgroup by then, put there by the session (this child never joins by itself):
    // the stage takes an empty one for a game that has ended.
    EXPECT_EQ(readAt(cg("/launch-1/game/cgroup.procs")), std::to_string(game));
    EXPECT_TRUE(gotFd);   // the pidfd (Linux 5.3+)
    EXPECT_EQ(key("sys.thimsy.game.pid"), std::to_string(game));
    EXPECT_EQ(services.jailCalls, 2);   // the stage and the game each get Nano's eMMC jail
    // One game per launch.
    ASSERT_TRUE(stageSend("spawn"));
    host->fdReady(chan);
    EXPECT_EQ(stageRecv(), "spawn-failed one game per launch");

    // A sleep the stage answers: the session freezes nothing itself.
    ASSERT_TRUE(stageSend("frozen sleep"));   // answered ahead, read by the step's wait
    host->runSleepStep(step(SleepPhase::PreSuspend, "freeze"));
    EXPECT_EQ(stageRecv(), "freeze sleep");
    EXPECT_EQ(readAt(cg("/launch-1/game/cgroup.freeze")), "0\n");
    ASSERT_TRUE(stageSend("thawed sleep"));
    host->runSleepStep(step(SleepPhase::PostWake, "thaw"));
    EXPECT_EQ(stageRecv(), "thaw sleep");

    // A sleep the stage does not answer in 500 ms: the session freezes the cgroup itself; the stage
    // answers the thaw, so it is slow, not hung.
    host->runSleepStep(step(SleepPhase::PreSuspend, "freeze"));
    EXPECT_EQ(stageRecv(), "freeze sleep");
    EXPECT_EQ(readAt(cg("/launch-1/game/cgroup.freeze")), "1");
    EXPECT_TRUE(services.logged("did not answer freeze sleep"));
    ASSERT_TRUE(stageSend("thawed sleep"));
    host->runSleepStep(step(SleepPhase::PostWake, "thaw"));
    EXPECT_EQ(readAt(cg("/launch-1/game/cgroup.freeze")), "0");
    EXPECT_EQ(stageRecv(), "thaw sleep");

    // The game ends: the stage is told; the stage exits; the launch is cleaned up.
    services.endChild(game, SIGTERM);
    EXPECT_EQ(stageRecv(), "exited " + std::to_string(game) + " signal 15");
    EXPECT_EQ(key("sys.thimsy.game.pid"), "");
    EXPECT_EQ(services.ended, 0);   // the stage still runs
    services.endChild(stage, SIGTERM);
    EXPECT_EQ(services.ended, 1);
    EXPECT_FALSE(isDir(cg("/launch-1")));
    EXPECT_EQ(key("sys.thimsy.stage.pid"), "");
    EXPECT_EQ(key("sys.thimsy.game.definition"), "");
    EXPECT_TRUE(services.watched.empty());
}

// DUAL-1: a module's launch descriptors reach the stage (--lease-fd, for the overlay) and the game
// (THIMSY_DRM_LEASE_FD), and the module hears the launch's end before the session restarts Nano.
TEST_F(LaunchTest, ALaunchsDisplayLeasesReachTheStageAndTheGame) {
    installStage();
    int ended = 0;
    startHost(std::unique_ptr<Module>(new Lessor(&ended)));
    EXPECT_EQ(send("1:launch"), "");
    host->launchReady();
    ASSERT_EQ(services.spawned.size(), 1u);
    const std::vector<std::string>& argv = services.spawned[0].argv;
    ASSERT_GE(argv.size(), 2u);
    EXPECT_EQ(argv[argv.size() - 2], "--lease-fd");
    EXPECT_EQ(argv.back(), std::to_string(launch::kStageLeaseFd));
    EXPECT_FALSE(hasEntry(services.spawned[0].env, "THIMSY_DRM_LEASE_FD=9"));
    const pid_t stage = services.spawnedPids[0];
    const int chan = sessionEnd();
    ASSERT_GE(chan, 0);
    int pipeFds[2];
    ASSERT_EQ(pipe(pipeFds), 0);
    ASSERT_TRUE(stageSend("hello 1"));
    ASSERT_TRUE(stageSend("spawn stderr", pipeFds[1]));
    close(pipeFds[1]);
    host->fdReady(chan);
    ASSERT_EQ(services.spawned.size(), 2u);
    EXPECT_TRUE(hasEntry(services.spawned[1].env, "THIMSY_DRM_LEASE_FD=9"));
    const pid_t game = services.spawnedPids[1];
    services.endChild(game, SIGTERM);
    EXPECT_EQ(ended, 0);
    services.endChild(stage, SIGTERM);
    EXPECT_EQ(ended, 1);
    EXPECT_EQ(services.ended, 1);
    close(pipeFds[0]);
}

// STAGE-2 (W40-D1): a power-off or reboot closes the game through the stage's ladder, on the launch
// channel, and waits as long as the ladder runs; with no stage the module leaves it to the session.
TEST_F(LaunchTest, APowerOffClosesTheGameThroughTheStagesLadder) {
    startHost();
    EXPECT_EQ(host->closeGame(false), 0);   // no launch
    installStage();
    EXPECT_EQ(send("1:launch"), "");
    host->launchReady();
    ASSERT_GE(gStageEnd, 0);
    const int chan = sessionEnd();
    ASSERT_GE(chan, 0);
    ASSERT_TRUE(stageSend("hello 1"));
    ASSERT_TRUE(stageSend("spawn"));
    host->fdReady(chan);
    ASSERT_EQ(services.spawned.size(), 2u);
    EXPECT_EQ(stageRecv(), "spawned " + std::to_string(services.spawnedPids[1]));

    EXPECT_EQ(host->closeGame(false), launch::kStageCloseWaitMs);
    EXPECT_EQ(stageRecv(), "close");
    EXPECT_TRUE(services.logged("asked the stage to close launch 1"));
    EXPECT_EQ(host->closeGame(true), launch::kStageCloseNowWaitMs);
    EXPECT_EQ(stageRecv(), "close now");
    services.store().set("sys.thimsy.launch.autosave", "1");
    EXPECT_EQ(host->closeGame(true), launch::kStageCloseNowWaitMs);
    EXPECT_EQ(stageRecv(), "close now");   // a kill writes nothing, whatever the launch has
    EXPECT_EQ(launch::kStageCloseWaitMs, 7000);   // the stage's 3 s + 3 s ladder and a second

    // The stage gone: nothing to ask, the session closes the game itself.
    services.endChild(services.spawnedPids[1], SIGTERM);
    EXPECT_EQ(stageRecv(), "exited " + std::to_string(services.spawnedPids[1]) + " signal 15");
    services.endChild(services.spawnedPids[0], SIGTERM);
    EXPECT_EQ(host->closeGame(false), 0);
}

// A program that saves for longer (Joey64: up to 12 s, its definition asks 15 s) is waited for.
TEST_F(LaunchTest, APowerOffWaitsTheLaunchsOwnGrace) {
    startHost();
    installStage();
    writeAt(services.root() + "/run/thimsy/launch.json",
            R"({"version": 1, "definition": "ppsspp", "kind": "standalone", "argv": ["/usr/bin/ppsspp", "/r/a.iso"],
                "close": "sigterm", "close_grace_ms": 15000})");
    EXPECT_EQ(send("1:launch"), "");
    host->launchReady();
    const int chan = sessionEnd();
    ASSERT_GE(chan, 0);
    ASSERT_TRUE(stageSend("hello 1"));
    ASSERT_TRUE(stageSend("spawn"));
    host->fdReady(chan);
    ASSERT_EQ(services.spawnedPids.size(), 2u);
    EXPECT_EQ(stageRecv(), "spawned " + std::to_string(services.spawnedPids[1]));
    EXPECT_EQ(host->closeGame(false), 19000);
    EXPECT_EQ(stageRecv(), "close");
    EXPECT_EQ(host->closeGame(true), launch::kStageCloseNowWaitMs);
    EXPECT_EQ(stageRecv(), "close now");
    services.endChild(services.spawnedPids[1], SIGTERM);
    services.endChild(services.spawnedPids[0], SIGTERM);
}

TEST_F(LaunchTest, WithNoStageAPowerOffIsTheSessionsOwnClose) {
    startHost();
    EXPECT_EQ(send("1:launch"), "");
    host->launchReady();
    ASSERT_EQ(services.spawned.size(), 1u);
    EXPECT_EQ(host->closeGame(false), 0);
    services.endChild(services.spawnedPids[0], SIGTERM);
}

TEST_F(LaunchTest, AStageThatAnswersNeitherFreezeNorThawIsHung) {
    installStage();
    startHost();
    send("1:launch");
    host->launchReady();
    const pid_t stage = services.spawnedPids[0];
    int pipeFds[2];
    ASSERT_EQ(pipe(pipeFds), 0);
    stageSend("spawn stderr", pipeFds[1]);
    close(pipeFds[1]);
    close(pipeFds[0]);
    host->fdReady(sessionEnd());
    ASSERT_EQ(services.spawnedPids.size(), 2u);
    const pid_t game = services.spawnedPids[1];
    stageRecv();
    host->runSleepStep(step(SleepPhase::PreSuspend, "freeze"));
    host->runSleepStep(step(SleepPhase::PostWake, "thaw"));
    EXPECT_TRUE(services.logged("answered neither freeze nor thaw"));
    EXPECT_TRUE(services.logged("cgroup.kill on launch-1"));
    // The kill reached both groups (the fake tree kills nothing itself).
    services.reportKilled(game);
    EXPECT_EQ(services.ended, 0);
    services.reportKilled(stage);
    EXPECT_EQ(services.ended, 1);
    EXPECT_FALSE(isDir(cg("/launch-1")));
}

TEST_F(LaunchTest, AThawTheStageDoesNotAnswerIsDoneByTheSession) {
    installStage();
    startHost();
    send("1:launch");
    host->launchReady();
    const pid_t stage = services.spawnedPids[0];
    int pipeFds[2];
    ASSERT_EQ(pipe(pipeFds), 0);
    stageSend("spawn stderr", pipeFds[1]);
    close(pipeFds[1]);
    close(pipeFds[0]);
    host->fdReady(sessionEnd());
    ASSERT_EQ(services.spawnedPids.size(), 2u);
    const pid_t game = services.spawnedPids[1];
    stageRecv();
    // The stage answers the freeze and freezes the cgroup itself (written here, as the stage would).
    ASSERT_TRUE(stageSend("frozen sleep"));
    host->runSleepStep(step(SleepPhase::PreSuspend, "freeze"));
    EXPECT_EQ(stageRecv(), "freeze sleep");
    writeAt(cg("/launch-1/game/cgroup.freeze"), "1");
    // It does not answer the thaw within 500 ms: the session thaws the cgroup; the launch goes on.
    host->runSleepStep(step(SleepPhase::PostWake, "thaw"));
    EXPECT_EQ(stageRecv(), "thaw sleep");
    EXPECT_EQ(readAt(cg("/launch-1/game/cgroup.freeze")), "0");
    EXPECT_FALSE(services.logged("answered neither freeze nor thaw"));
    EXPECT_EQ(key("sys.thimsy.game.pid"), std::to_string(game));
    services.endChild(game, SIGTERM);
    EXPECT_EQ(stageRecv(), "exited " + std::to_string(game) + " signal 15");
    services.endChild(stage, SIGTERM);
    EXPECT_EQ(services.ended, 1);
}

TEST_F(LaunchTest, AStageThatStartsNoGameIsEnded) {
    services.gpuEnv.clear();
    installStage();
    startHost();
    send("1:launch");
    host->launchReady();
    const pid_t stage = services.spawnedPids[0];
    services.clock += 15000;
    host->tick();
    EXPECT_TRUE(services.logged("asked for no game in time"));
    services.reportKilled(stage);
    EXPECT_EQ(services.ended, 1);
    EXPECT_FALSE(isDir(cg("/launch-1")));
}

// With the software GPU driver the stage may hold the game back for 20 s (its cardFreeMs).
TEST_F(LaunchTest, AStageThatHoldsTheGameForTheSoftwareDriverIsNotEnded) {
    installStage();
    startHost();
    send("1:launch");
    host->launchReady();
    services.clock += 30000;
    host->tick();
    EXPECT_FALSE(services.logged("asked for no game in time"));
    services.clock += 5000;
    host->tick();
    EXPECT_TRUE(services.logged("asked for no game in time"));
    services.reportKilled(services.spawnedPids[0]);
    EXPECT_EQ(services.ended, 1);
}

TEST_F(LaunchTest, Refusals) {
    startHost();
    // A launch.json that calls itself a port, for a definition that is not one (OA-45).
    writeAt(services.root() + "/run/thimsy/launch.json",
            R"({"definition": "ppsspp", "kind": "port", "argv": ["/usr/bin/PPSSPPSDL"]})");
    EXPECT_EQ(send("1:launch"), "error:launch.json says kind port, the definition says standalone");
    writeAt(services.root() + "/run/thimsy/launch.json", R"({"definition": "nosuch", "argv": ["/a"]})");
    EXPECT_EQ(send("2:launch"), "error:no definition nosuch");
    // A user definition is read first, but not in safe mode; safe mode starts no port.
    writeAt(services.root() + "/storage/.config/thimsy/emulators/mine.json", R"({"kind": "standalone"})");
    writeAt(services.root() + "/run/thimsy/launch.json", R"({"definition": "mine", "argv": ["/a"]})");
    services.store().set("sys.thimsy.safe_mode", "1");
    EXPECT_EQ(send("3:launch"), "error:no definition mine (safe mode: shipped ones only)");
    writeAt(services.root() + "/run/thimsy/launch.json", R"({"definition": "portmaster", "argv": ["/p.sh"]})");
    EXPECT_EQ(send("4:launch"), "error:safe mode starts no ports");
    services.store().set("sys.thimsy.safe_mode", "");
    EXPECT_EQ(send("5:launch:x"), "error:launch takes no argument");
    // The session refuses to hold Nano (a game Nano started runs).
    services.holdRefusal = "a game Nano started is still running";
    EXPECT_EQ(send("6:launch"), "error:a game Nano started is still running");
    EXPECT_EQ(services.holds, 1);
    EXPECT_TRUE(services.spawned.empty());
    removeTree(services.root() + "/run/thimsy/launch.json");
    EXPECT_EQ(send("7:launch"), "error:no /run/thimsy/launch.json");
}

// PR 160: a file of the user's that Nano refused (cut short, or RetroArch's id) stays in the user's folder.
// The launch Nano built from the shipped definition starts all the same.
TEST_F(LaunchTest, AShippedLaunchIgnoresTheUsersFile) {
    startHost();
    const std::string users = services.root() + "/storage/.config/thimsy/emulators";
    writeAt(users + "/ppsspp.json", R"({"id": "ppsspp", )");
    writeAt(services.root() + "/run/thimsy/launch.json",
            R"({"definition": "ppsspp", "definition_from": "user", "argv": ["/usr/bin/ppsspp"]})");
    EXPECT_EQ(send("1:launch").rfind("error:/storage/.config/thimsy/emulators/ppsspp.json is not", 0), 0u);
    EXPECT_EQ(services.holds, 0);
    writeAt(users + "/retroarch.json", R"({"id": "retroarch", "kind": "standalone"})");
    writeAt(services.root() + "/run/thimsy/launch.json",
            R"({"definition": "retroarch", "definition_from": "elsewhere", "argv": ["/a"]})");
    EXPECT_EQ(send("2:launch"), "error:launch.json: \"definition_from\" must be user or image");
    writeAt(services.root() + "/run/thimsy/launch.json",
            R"({"definition": "retroarch", "definition_from": "image", "kind": "retroarch", "argv": ["/a"]})");
    EXPECT_EQ(send("3:launch"), "");   // answered when the game runs
    EXPECT_EQ(services.holds, 1);
}

// PR 160: Nano has gone by the time a launch from the home is refused, and nobody reads the answer: the
// home that starts next says it, for a refusal of the session's and for one of Nano's own (launch:failed).
TEST_F(LaunchTest, ARefusedLaunchLeavesTheNotice) {
    startHost();
    const std::string toastFile = services.root() + "/storage/.config/thimsy/data/system/nano_prompt/toast.json";
    writeAt(services.root() + "/run/thimsy/launch.json", R"({"definition": "nosuch", "argv": ["/a"]})");
    EXPECT_EQ(send("1:launch"), "error:no definition nosuch");
    EXPECT_NE(toast().find("\"key\":\"launch_failed\""), std::string::npos) << toast();

    removeTree(toastFile);
    services.store().set("sys.thimsy.launch.next_kind", "app");
    EXPECT_EQ(send("2:launch:failed"), "ok");
    EXPECT_NE(toast().find("\"arg\":\"app\""), std::string::npos) << toast();
    EXPECT_EQ(key("sys.thimsy.launch.next_kind"), "");   // the next failure is not named after this one
    EXPECT_EQ(services.holds, 0);                        // nothing starts, Nano is not held

    // While a launch starts there is no home to say it at.
    removeTree(toastFile);
    writeAt(services.root() + "/run/thimsy/launch.json", kRetroarchLaunch);
    EXPECT_EQ(send("3:launch"), "");
    EXPECT_EQ(send("4:launch:failed"), "error:a launch is already starting or running");
    EXPECT_EQ(toast(), "");
}

TEST_F(LaunchTest, APortDefinitionLaunchesAPort) {
    startHost();
    writeAt(services.root() + "/run/thimsy/launch.json",
            R"({"definition": "portmaster", "argv": ["/storage/roms/ports/Game.sh"], "cwd": "/storage/roms/ports"})");
    EXPECT_EQ(send("1:launch"), "");
    host->launchReady();
    ASSERT_EQ(services.spawned.size(), 1u);
    // hook defaults to preload for a port: the hook library is there, so it is preloaded.
    EXPECT_EQ(envValue(services.spawned[0].env, "LD_PRELOAD"), "/usr/lib/thimsy/libthimsy-plane.so");
    EXPECT_EQ(services.answers.back(), "1:ok");
}

TEST_F(LaunchTest, TheSessionKnowsWhileAPortMayRun) {
    using Told = std::vector<std::pair<bool, size_t>>;
    startHost();
    EXPECT_EQ(services.ports, (Told{{false, 0}}));   // at the start, always: nothing is left
    services.ports.clear();
    EXPECT_EQ(send("1:launch"), "");   // RetroArch: a device made through uinput is not its
    host->launchReady();
    ASSERT_EQ(services.spawnedPids.size(), 1u);
    services.endChild(services.spawnedPids[0], SIGTERM);
    EXPECT_TRUE(services.ports.empty());

    writeAt(services.root() + "/run/thimsy/launch.json",
            R"({"definition": "portmaster", "argv": ["/storage/roms/ports/Game.sh"], "cwd": "/storage/roms/ports"})");
    EXPECT_EQ(send("2:launch"), "");
    host->launchReady();
    ASSERT_EQ(services.spawnedPids.size(), 2u);
    EXPECT_EQ(services.ports, (Told{{true, 1}}));   // before its first process
    services.endChild(services.spawnedPids[1], SIGTERM);
    EXPECT_EQ(services.ports, (Told{{true, 1}, {false, 2}}));
}

TEST(LaunchPortDevices, GuardedUntilNoLaunchedProgramIsLeft) {
    EXPECT_FALSE(launch::guardsPortDevices(false, false, true));   // no port has run: a game is no reason
    EXPECT_TRUE(launch::guardsPortDevices(false, true, true));
    EXPECT_TRUE(launch::guardsPortDevices(true, false, true));     // the port ended, a kept app lives
    EXPECT_FALSE(launch::guardsPortDevices(true, false, false));
}

// A Nano that crashed with a launch queued (core/LaunchAgain.h): which note the next Nano may act on.
TEST(LaunchAgain, OnlyTheDeadNanosOwnNoteAndOnlyForAWhile) {
    const std::string text = R"({"version": 1, "pid": 236, "queued_ms": 3918733, "rom": "/r/a.bin"})";
    const PendingLaunch p = pendingLaunchOf(text, 236, false);
    EXPECT_EQ(p.pid, 236);
    EXPECT_EQ(p.queuedAt, 3918733);
    EXPECT_TRUE(p.stands(3918733));
    EXPECT_TRUE(p.stands(3918733 + kLaunchAgainMs));
    EXPECT_FALSE(p.stands(3918733 + kLaunchAgainMs + 1));   // the back-off held the next Nano too long
    EXPECT_FALSE(p.stands(3918732));                        // noted later than now: another boot's
    EXPECT_EQ(pendingLaunchOf(text, 237, false).pid, 0);           // an earlier Nano's
    EXPECT_EQ(pendingLaunchOf(text, 0, false).pid, 0);
    for (const char* bad : {"", "{", "[]", R"({"version": 2, "pid": 236, "queued_ms": 1})", R"({"version": 1, "pid": 236})",
                            R"({"version": 1, "pid": "236", "queued_ms": 1})",
                            R"({"version": 1, "pid": 236, "queued_ms": -1})"}) {
        EXPECT_EQ(pendingLaunchOf(bad, 236, false).pid, 0) << bad;
        EXPECT_FALSE(pendingLaunchOf(bad, 236, false).stands(1)) << bad;
    }
    // A file name with bytes that are no UTF-8, as Nano writes it.
    EXPECT_EQ(pendingLaunchOf("{\"version\": 1, \"pid\": 236, \"queued_ms\": 1, \"rom\": \"/r/Pok\xe9mon.gba\"}", 236, false).pid, 236);
}

TEST(LaunchAgain, TheTimeTheCoreTookIsAllowedFor) {
    const std::string text = R"({"version": 1, "pid": 236, "queued_ms": 1000})";
    EXPECT_FALSE(pendingLaunchOf(text, 236, false).stands(1000 + kLaunchAgainMs + 1));
    EXPECT_TRUE(pendingLaunchOf(text, 236, true).stands(1000 + kLaunchAgainCoreMs));
    EXPECT_FALSE(pendingLaunchOf(text, 236, true).stands(1000 + kLaunchAgainCoreMs + 1));
}

TEST(LaunchAgain, ACoreBeingWrittenIsSeen) {
    EXPECT_TRUE(writingCore("Name:\tthimsy-nano\nCoreDumping:\t1\nTHP_enabled:\t1\n"));
    EXPECT_FALSE(writingCore("Name:\tthimsy-nano\nCoreDumping:\t0\nTHP_enabled:\t1\n"));
    EXPECT_FALSE(writingCore(""));
}

TEST_F(LaunchTest, NanoThatDoesNotExitIsKilledAndTheLaunchStarts) {
    startHost();
    EXPECT_EQ(send("1:launch"), "");
    services.clock += launch::kNanoExitWaitMs - 1;   // its menu goes after the request (CU-NANO-HEAP-2)
    host->tick();
    EXPECT_EQ(services.kills, 0);
    services.clock += 1;
    host->tick();
    EXPECT_EQ(services.kills, 1);
    EXPECT_EQ(services.cancels, 0);
    EXPECT_TRUE(services.spawned.empty());   // not before it has gone
    services.clock += 60000;
    host->tick();
    EXPECT_EQ(services.kills, 1);
    host->launchReady();
    ASSERT_EQ(services.spawned.size(), 1u);
    EXPECT_EQ(services.answers.back(), "1:ok");
    EXPECT_EQ(toast(), "");
}

TEST_F(LaunchTest, ANanoWhoseCoreIsWrittenIsWaitedFor) {
    startHost();
    EXPECT_EQ(send("1:launch"), "");
    services.nanoWritesCore = true;
    services.clock += launch::kNanoExitWaitMs;
    host->tick();
    for (int i = 0; i < 80; ++i) {
        services.clock += launch::kNanoCoreLookMs;
        host->tick();
    }
    EXPECT_EQ(services.kills, 81);
    EXPECT_FALSE(services.logged("it is killed"));
    host->launchReady();   // written: it has gone
    ASSERT_EQ(services.spawned.size(), 1u);
    services.clock += launch::kNanoCoreLookMs;
    host->tick();
    EXPECT_EQ(services.kills, 81);
}

TEST_F(LaunchTest, APowerOffWhileNanoGoesDropsTheLaunch) {
    startHost();
    EXPECT_EQ(send("1:launch"), "");
    host->closeGame(false);
    EXPECT_EQ(services.cancels, 1);
    EXPECT_EQ(services.answers.back(), "1:error:the session closes everything");
    // A late BeginLaunch finds nothing to start and lets Nano go.
    host->launchReady();
    EXPECT_TRUE(services.spawned.empty());
    EXPECT_EQ(services.ended, 1);
}

TEST_F(LaunchTest, LeftoversAtStartAndTheSessionStopping) {
    // An earlier session's launch-7, and its keys.
    CgroupTree t(services.root() + "/sys/fs/cgroup", true);
    std::string err;
    ASSERT_TRUE(t.ensureMounted("", &err)) << err;   // the fake tree's folder, as the session makes it
    ASSERT_TRUE(t.makeLaunch(7, false, 0, 0, &err)) << err;
    services.store().set("sys.thimsy.stage.pid", "999999");
    services.store().set("sys.thimsy.game.definition", "old");
    services.store().set("sys.thimsy.game.kind", "standalone");
    startHost();
    EXPECT_FALSE(isDir(cg("/launch-7")));
    EXPECT_TRUE(services.logged("launch-7 left by an earlier session: killed and removed"));
    EXPECT_EQ(key("sys.thimsy.stage.pid"), "");
    EXPECT_EQ(key("sys.thimsy.game.definition"), "");
    EXPECT_EQ(key("sys.thimsy.game.kind"), "");

    send("1:launch");
    host->launchReady();
    ASSERT_EQ(services.spawnedPids.size(), 1u);
    const pid_t game = services.spawnedPids[0];
    host->stop();
    EXPECT_TRUE(services.logged("the session stops: ending launch 1"));
    EXPECT_EQ(services.ended, 0);   // the session is stopping: Nano is not started again
    EXPECT_EQ(key("sys.thimsy.game.definition"), "");
    services.reportKilled(game);
    host.reset();
}


// ---- Parity item 4: next in the same launch -----------------------------------------------------

namespace {
// Stage + first game running; returns {stage, game, channel}.
struct SwitchFixture {
    pid_t stage = 0, game = 0;
    int chan = -1;
};
}  // namespace

TEST_F(LaunchTest, NextStartsTheNewGameInTheSameLaunch) {
    installStage();
    std::vector<std::string> screens;
    startHost(std::unique_ptr<Module>(new ScreenWatcher(&screens)));
    EXPECT_EQ(send("1:launch"), "");
    host->launchReady();
    const pid_t stage = services.spawnedPids[0];
    const int chan = sessionEnd();
    ASSERT_TRUE(stageSend("hello 1"));
    ASSERT_TRUE(stageSend("spawn"));
    host->fdReady(chan);
    ASSERT_EQ(services.spawned.size(), 2u);
    const pid_t game = services.spawnedPids[1];
    EXPECT_EQ(stageRecv(), "spawned " + std::to_string(game));
    // Old game gone, stage between.
    services.endChild(game, SIGTERM);
    EXPECT_EQ(stageRecv(), "exited " + std::to_string(game) + " signal 15");
    ASSERT_TRUE(stageSend("between"));
    host->fdReady(chan);
    EXPECT_EQ(key("sys.thimsy.game.pid"), "");
    // New launch.json: ppsspp standalone.
    writeAt(services.root() + "/run/thimsy/launch.json",
            R"({"definition": "ppsspp", "kind": "standalone", "argv": ["/usr/bin/PPSSPPSDL", "/r/a.iso"]})");
    EXPECT_EQ(send("2:next"), "");
    EXPECT_EQ(stageRecv(), "next");
    EXPECT_EQ(key("sys.thimsy.game.kind"), "standalone");   // before the game is there to read the pad
    ASSERT_TRUE(stageSend("spawn"));
    host->fdReady(chan);
    ASSERT_EQ(services.spawned.size(), 3u);
    EXPECT_EQ(screens, (std::vector<std::string>{"DSI-1", ""}));   // each launch.json's own
    EXPECT_EQ(services.spawned[2].argv[0], "/usr/bin/PPSSPPSDL");
    const pid_t game2 = services.spawnedPids[2];
    EXPECT_EQ(stageRecv(), "spawned " + std::to_string(game2));
    EXPECT_EQ(services.answers.back(), "2:ok");
    EXPECT_EQ(key("sys.thimsy.game.pid"), std::to_string(game2));
    EXPECT_EQ(key("sys.thimsy.game.definition"), "ppsspp");
    EXPECT_TRUE(isDir(cg("/launch-1/game")));  // same launch
    EXPECT_EQ(services.ended, 0);
    services.endChild(game2, SIGTERM);
    stageRecv();
    services.endChild(stage, SIGTERM);
    EXPECT_EQ(services.ended, 1);
}

TEST_F(LaunchTest, NextBeforeBetweenIsRefused) {
    installStage();
    startHost();
    send("1:launch");
    host->launchReady();
    const int chan = sessionEnd();
    stageSend("spawn");
    host->fdReady(chan);
    stageRecv();
    EXPECT_EQ(send("2:next"), "error:not between games");
    // The running game is not closed by a stray next.
    services.endChild(services.spawnedPids[1], SIGTERM);
    stageRecv();
    services.endChild(services.spawnedPids[0], SIGTERM);
}

TEST_F(LaunchTest, NextWithARefusedDefinitionEndsTheLaunch) {
    installStage();
    startHost();
    send("1:launch");
    host->launchReady();
    const pid_t stage = services.spawnedPids[0];
    const int chan = sessionEnd();
    stageSend("spawn");
    host->fdReady(chan);
    const pid_t game = services.spawnedPids[1];
    stageRecv();
    services.endChild(game, SIGTERM);
    stageRecv();
    stageSend("between");
    host->fdReady(chan);
    writeAt(services.root() + "/run/thimsy/launch.json", R"({"definition": "nosuch", "argv": ["/a"]})");
    EXPECT_EQ(send("2:next"), "");
    EXPECT_EQ(services.answers.back(), "2:error:no definition nosuch");
    EXPECT_EQ(stageRecv(), "close");  // in Between, the launch ends
    services.endChildCode(stage, 4);
    EXPECT_EQ(services.ended, 1);
}

TEST_F(LaunchTest, Status4StartsTheHomeWithTheLaunchFailedNotice) {
    installStage();
    startHost();
    send("1:launch");
    host->launchReady();
    const pid_t stage = services.spawnedPids[0];
    const int chan = sessionEnd();
    stageSend("spawn");
    host->fdReady(chan);
    const pid_t game = services.spawnedPids[1];
    stageRecv();
    services.endChild(game, SIGTERM);
    stageRecv();
    services.endChildCode(stage, 4);
    EXPECT_EQ(services.ended, 1);
    const std::string toast =
        readAt(services.root() + "/storage/.config/thimsy/data/system/nano_prompt/toast.json");
    EXPECT_NE(toast.find("\"key\":\"launch_failed\""), std::string::npos) << toast;
    EXPECT_NE(toast.find("\"arg\":\"\""), std::string::npos) << toast;   // nothing named: a game
    EXPECT_NE(key("sys.gammaos.prompt.toast"), "");
}

// The notice's argument is what Nano's switch said it was starting (sys.thimsy.launch.next_kind), and
// the key does not outlive the launch: the next failure is not named after this one.
TEST_F(LaunchTest, TheLaunchFailedNoticeNamesAnApp) {
    installStage();
    startHost();
    const std::string toastFile = services.root() + "/storage/.config/thimsy/data/system/nano_prompt/toast.json";
    int launches = 0;
    auto failedSwitch = [&](const char* kind) {
        const size_t before = services.spawned.size();
        EXPECT_EQ(send(std::to_string(++launches) + ":launch"), "");
        host->launchReady();
        const pid_t stage = services.spawnedPids[before];
        const int chan = sessionEnd();
        stageSend("spawn");
        host->fdReady(chan);
        const pid_t game = services.spawnedPids[before + 1];
        stageRecv();
        services.endChild(game, SIGTERM);
        stageRecv();
        if (*kind) services.store().set("sys.thimsy.launch.next_kind", kind);
        services.endChildCode(stage, 4);
        EXPECT_EQ(services.ended, launches);
        EXPECT_EQ(key("sys.thimsy.launch.next_kind"), "");
        return readAt(toastFile);
    };
    EXPECT_NE(failedSwitch("app").find("\"arg\":\"app\""), std::string::npos);
    EXPECT_NE(failedSwitch("game").find("\"arg\":\"\""), std::string::npos);
    EXPECT_NE(failedSwitch("").find("\"arg\":\"\""), std::string::npos);
}

// CU-ARCD-APPS-PM-2: PortMaster's browser ended two seconds after its start and only the menu came back.
class EndTest : public LaunchTest {
 protected:
    struct Run {
        pid_t stage = 0, game = 0;
        int chan = -1;
    };
    void SetUp() override {
        LaunchTest::SetUp();
        writeAt(services.root() + "/usr/share/thimsy/emulators/portmaster-gui.json",
                R"({"id": "portmaster-gui", "kind": "app"})");
        writeAt(log(), "an earlier game's line\n");
        installStage();
        startHost();
    }
    std::string log() const { return services.root() + "/run/thimsy/log/nano/game.log"; }
    std::string notice() const {
        return readAt(services.root() + "/storage/.config/thimsy/data/system/nano_prompt/toast.json");
    }
    Run run(const char* definition) {
        writeAt(services.root() + "/run/thimsy/launch.json",
                std::string("{\"definition\": \"") + definition + "\", \"argv\": [\"/a\"]}");
        Run r;
        const size_t before = services.spawned.size();
        EXPECT_EQ(send(std::to_string(++launches_) + ":launch"), "");
        host->launchReady();
        r.stage = services.spawnedPids[before];
        r.chan = sessionEnd();
        stageSend("spawn");
        host->fdReady(r.chan);
        r.game = services.spawnedPids[before + 1];
        stageRecv();
        return r;
    }
    void end(const Run& r, Ms ran, int code, int stageCode) {
        services.clock += ran;
        services.endChildCode(r.game, code);
        stageRecv();
        services.endChildCode(r.stage, stageCode);
        EXPECT_EQ(services.ended, launches_);
    }

 private:
    int launches_ = 0;
};

TEST_F(EndTest, AProgramThatNeverDrewIsNamedAndItsLastLinesAreLogged) {
    const Run r = run("portmaster-gui");
    std::string out = "an earlier game's line\nportmaster: copying\n\x1b[31mTraceback\x1b[0m\n\n";
    out += "FileNotFoundError: [Errno 2] No such file or directory: 'pgrep'\n";
    writeAt(log(), out);
    end(r, 2000, 0, 5);   // exit code 0: it caught its own error
    EXPECT_TRUE(services.logged("portmaster-gui ended by itself after 2000 ms (exit 0), without a frame"));
    EXPECT_TRUE(services.logged("  | FileNotFoundError: [Errno 2] No such file or directory: 'pgrep'"));
    EXPECT_TRUE(services.logged("  | portmaster: copying"));
    EXPECT_FALSE(services.logged("an earlier game's line"));
    EXPECT_NE(notice().find("\"key\":\"launch_failed\""), std::string::npos) << notice();
    EXPECT_NE(notice().find("\"arg\":\"app\""), std::string::npos) << notice();
}

TEST_F(EndTest, AnErrorAtOnceIsAFailedStartEvenAfterAFrame) {
    EXPECT_EQ(launch::kFailedStartMs, nanolaunchguard::kStartWatchMs);
    end(run("ppsspp"), launch::kFailedStartMs - 1, 1, 0);
    EXPECT_TRUE(services.logged("ppsspp ended by itself after 29999 ms (exit 1), its last lines:"));
    EXPECT_NE(notice().find("\"arg\":\"\""), std::string::npos) << notice();   // a game
}

TEST_F(EndTest, AnErrorLaterIsOnlyLogged) {
    end(run("ppsspp"), launch::kFailedStartMs, 1, 0);
    EXPECT_TRUE(services.logged("ppsspp ended by itself after 30000 ms (exit 1)"));
    EXPECT_EQ(notice(), "");
}

TEST_F(EndTest, AQuickQuitInTheProgramsOwnMenuIsOnlyLogged) {
    end(run("ppsspp"), 5000, 0, 0);
    EXPECT_TRUE(services.logged("ppsspp ended by itself after 5000 ms (exit 0)"));
    EXPECT_EQ(notice(), "");
}

TEST_F(EndTest, AnOrdinaryEndSaysNothing) {
    end(run("ppsspp"), 600000, 0, 0);
    EXPECT_FALSE(services.logged("ended by itself"));
    EXPECT_EQ(notice(), "");
}

TEST_F(EndTest, AProgramThatWasClosedDidNotFail) {
    Run r = run("ppsspp");
    stageSend("signal term");   // Close Game: the stage asks the session
    host->fdReady(r.chan);
    end(r, 1000, 1, 0);
    // RetroArch is asked on its own socket.
    r = run("retroarch");
    services.store().set("sys.thimsy.game.closing", "1");
    end(r, 1000, 1, 0);
    EXPECT_EQ(services.store().get("sys.thimsy.game.closing"), "");   // also when its stage did not clear it
    r = run("ppsspp");          // a power-off
    host->closeGame(false);
    end(r, 1000, 1, 0);
    EXPECT_FALSE(services.logged("ended by itself"));
    EXPECT_EQ(notice(), "");
}

TEST(LaunchEnd, LastLines) {
    using launch::lastLines;
    EXPECT_TRUE(lastLines("").empty());
    EXPECT_TRUE(lastLines("\n \n\t\n").empty());
    EXPECT_EQ(lastLines("one"), (std::vector<std::string>{"one"}));
    EXPECT_EQ(lastLines("one\n\ntwo\r\nthree\n", 2), (std::vector<std::string>{"two", "three"}));
    EXPECT_EQ(lastLines(std::string(500, 'x') + "\n")[0].size(), 300u);
    std::string many;
    for (int i = 0; i < 100; ++i) many += std::to_string(i) + "\n";
    ASSERT_EQ(lastLines(many).size(), 20u);
    EXPECT_EQ(lastLines(many)[0], "80");
}

TEST_F(LaunchTest, SleepWaitsForTheSpawnInBetween) {
    installStage();
    startHost();
    send("1:launch");
    host->launchReady();
    const pid_t stage = services.spawnedPids[0];
    const int chan = sessionEnd();
    stageSend("spawn");
    host->fdReady(chan);
    const pid_t game = services.spawnedPids[1];
    stageRecv();
    services.endChild(game, SIGTERM);
    stageRecv();
    stageSend("between");
    host->fdReady(chan);
    writeAt(services.root() + "/run/thimsy/launch.json",
            R"({"definition": "ppsspp", "kind": "standalone", "argv": ["/usr/bin/PPSSPPSDL"]})");
    EXPECT_EQ(send("2:next"), "");
    EXPECT_EQ(stageRecv(), "next");
    // The spawn and the freeze answer are queued; the sleep step waits for the spawn first.
    stageSend("spawn");
    stageSend("frozen sleep");
    host->runSleepStep(step(SleepPhase::PreSuspend, "freeze"));
    EXPECT_EQ(services.spawned.size(), 3u);
    EXPECT_EQ(services.answers.back(), "2:ok");
    // spawned + freeze sleep were sent (order: spawned, then freeze).
    EXPECT_EQ(stageRecv(), "spawned " + std::to_string(services.spawnedPids[2]));
    EXPECT_EQ(stageRecv(), "freeze sleep");
    services.endChild(services.spawnedPids[2], SIGTERM);
    stageRecv();
    services.endChild(stage, SIGTERM);
}

// CU-GROUP-PARITY-A-1: before Nano asked for the next game nothing is on its way, so the console sleeps
// at once (Nano's `next` is served by this same loop: waiting for it here ran into the stage's 20 s
// timer and lost the switch). The switch goes on after the wake.
TEST_F(LaunchTest, SleepBetweenGamesBeforeNextDoesNotWait) {
    installStage();
    startHost();
    send("1:launch");
    host->launchReady();
    const pid_t stage = services.spawnedPids[0];
    const int chan = sessionEnd();
    stageSend("spawn");
    host->fdReady(chan);
    stageRecv();
    services.endChild(services.spawnedPids[1], SIGTERM);
    stageRecv();
    stageSend("between");
    host->fdReady(chan);
    const auto t0 = std::chrono::steady_clock::now();
    host->runSleepStep(step(SleepPhase::PreSuspend, "freeze"));
    EXPECT_LT(std::chrono::steady_clock::now() - t0, std::chrono::seconds(1));
    // The first thing the stage hears is the wake's thaw: no freeze was sent.
    stageSend("thawed sleep");
    host->runSleepStep(step(SleepPhase::PostWake, "thaw"));
    EXPECT_EQ(stageRecv(), "thaw sleep");
    // And the switch goes on.
    writeAt(services.root() + "/run/thimsy/launch.json",
            R"({"definition": "ppsspp", "kind": "standalone", "argv": ["/usr/bin/PPSSPPSDL"]})");
    EXPECT_EQ(send("2:next"), "");
    EXPECT_EQ(stageRecv(), "next");
    stageSend("spawn");
    host->fdReady(chan);
    ASSERT_EQ(services.spawned.size(), 3u);
    EXPECT_EQ(services.answers.back(), "2:ok");
    EXPECT_EQ(services.ended, 0);
    stageRecv();
    services.endChild(services.spawnedPids[2], SIGTERM);
    stageRecv();
    services.endChild(stage, SIGTERM);
}

// The old game goes while its freeze is being answered: the stage holds the sleep for whatever runs
// next, so the wake thaws although no game runs, or the next game would start frozen.
TEST_F(LaunchTest, AGameThatEndsDuringItsFreezeIsThawedBetweenGames) {
    installStage();
    startHost();
    send("1:launch");
    host->launchReady();
    const pid_t stage = services.spawnedPids[0];
    const int chan = sessionEnd();
    stageSend("spawn");
    host->fdReady(chan);
    stageRecv();
    stageSend("between");
    stageSend("frozen sleep");
    host->runSleepStep(step(SleepPhase::PreSuspend, "freeze"));
    EXPECT_EQ(stageRecv(), "freeze sleep");
    EXPECT_EQ(key("sys.thimsy.game.pid"), "");   // between games now
    stageSend("thawed sleep");
    const auto t0 = std::chrono::steady_clock::now();
    host->runSleepStep(step(SleepPhase::PostWake, "thaw"));
    EXPECT_LT(std::chrono::steady_clock::now() - t0, std::chrono::seconds(1));
    EXPECT_EQ(stageRecv(), "thaw sleep");
    services.endChild(services.spawnedPids[1], SIGTERM);   // the stage said so already: nothing is sent
    writeAt(services.root() + "/run/thimsy/launch.json",
            R"({"definition": "ppsspp", "kind": "standalone", "argv": ["/usr/bin/PPSSPPSDL"]})");
    EXPECT_EQ(send("2:next"), "");
    EXPECT_EQ(stageRecv(), "next");
    stageSend("spawn");
    host->fdReady(chan);
    ASSERT_EQ(services.spawned.size(), 3u);
    EXPECT_EQ(services.answers.back(), "2:ok");
    stageRecv();
    services.endChild(services.spawnedPids[2], SIGTERM);
    stageRecv();
    services.endChild(stage, SIGTERM);
}

// A stage that refuses `next` ends the sleep's wait at once, and the launch is closed.
TEST_F(LaunchTest, ARefusedNextEndsTheSleepsWait) {
    installStage();
    startHost();
    send("1:launch");
    host->launchReady();
    const pid_t stage = services.spawnedPids[0];
    const int chan = sessionEnd();
    stageSend("spawn");
    host->fdReady(chan);
    stageRecv();
    services.endChild(services.spawnedPids[1], SIGTERM);
    stageRecv();
    stageSend("between");
    host->fdReady(chan);
    writeAt(services.root() + "/run/thimsy/launch.json",
            R"({"definition": "ppsspp", "kind": "standalone", "argv": ["/usr/bin/PPSSPPSDL"]})");
    EXPECT_EQ(send("2:next"), "");
    EXPECT_EQ(stageRecv(), "next");
    stageSend("next-failed no launch.json");
    const auto t0 = std::chrono::steady_clock::now();
    host->runSleepStep(step(SleepPhase::PreSuspend, "freeze"));
    EXPECT_LT(std::chrono::steady_clock::now() - t0, std::chrono::seconds(2));
    EXPECT_EQ(services.answers.back(), "2:error:no launch.json");
    EXPECT_EQ(stageRecv(), "close");
    services.endChildCode(stage, 4);
    EXPECT_EQ(services.ended, 1);
}

// ---- Starts that fail, and a stage that hangs ----------------------------------------------------

// Nano has gone before anything starts, so it reads no answer: the home that starts again says it.
TEST_F(LaunchTest, AStageThatCannotStartBringsNanoBackWithANotice) {
    installStage();
    startHost();
    EXPECT_EQ(send("1:launch"), "");
    services.spawnFails = true;
    host->launchReady();
    EXPECT_EQ(services.answers.back(), "1:error:cannot start thimsy-stage");
    EXPECT_EQ(services.ended, 1);
    EXPECT_FALSE(isDir(cg("/launch-1")));
    EXPECT_EQ(key("sys.thimsy.game.definition"), "");
    EXPECT_TRUE(services.watched.empty());
    EXPECT_NE(toast().find("\"key\":\"launch_failed\""), std::string::npos) << toast();
    EXPECT_FALSE(host->launchOpen());
    services.spawnFails = false;   // and the next launch starts
    EXPECT_EQ(send("2:launch"), "");
    host->launchReady();
    EXPECT_EQ(services.answers.back(), "2:ok");
}

TEST_F(LaunchTest, WithNoStageAGameThatCannotStartBringsNanoBack) {
    startHost();
    EXPECT_EQ(send("1:launch"), "");
    services.spawnFails = true;
    host->launchReady();
    EXPECT_EQ(services.answers.back(), "1:error:cannot start /usr/bin/retroarch");
    EXPECT_EQ(services.ended, 1);
    EXPECT_FALSE(isDir(cg("/launch-1")));
}

TEST_F(LaunchTest, AGameThatCannotStartEndsWithItsStageAndANotice) {
    installStage();
    startHost();
    send("1:launch");
    host->launchReady();
    const pid_t stage = services.spawnedPids[0];
    services.spawnFails = true;
    ASSERT_TRUE(stageSend("spawn"));
    host->fdReady(sessionEnd());
    EXPECT_EQ(stageRecv(), "spawn-failed cannot start /usr/bin/retroarch");
    EXPECT_EQ(key("sys.thimsy.game.pid"), "");
    EXPECT_EQ(services.ended, 0);
    services.endChildCode(stage, 1);
    EXPECT_EQ(services.ended, 1);
    EXPECT_NE(toast().find("launch_failed"), std::string::npos) << toast();
}

// A power-off while the stage starts is no failed launch.
TEST_F(LaunchTest, APowerOffDuringTheStartLeavesNoNotice) {
    installStage();
    startHost();
    send("1:launch");
    host->launchReady();
    services.store().set("sys.thimsy.shutdown_started", "1");
    EXPECT_EQ(host->closeGame(false), launch::kStageCloseWaitMs);
    EXPECT_EQ(stageRecv(), "close");
    services.endChild(services.spawnedPids[0], SIGTERM);
    EXPECT_EQ(services.ended, 1);
    EXPECT_EQ(toast(), "");
}

TEST_F(LaunchTest, AChannelThatCannotBeWatchedEndsAtTheSpawnWait) {
    services.gpuEnv.clear();   // a hardware driver: the short wait
    installStage();
    startHost();
    send("1:launch");
    services.watchFails = true;
    host->launchReady();
    EXPECT_TRUE(services.logged("the launch channel is not watched"));
    services.clock += launch::kSpawnWaitMs;
    host->tick();
    services.reportKilled(services.spawnedPids[0]);
    EXPECT_EQ(services.ended, 1);
}

// The game ended, but its stage never does: the session ends the launch, so Nano comes back.
TEST_F(LaunchTest, AStageThatHangsAfterItsGameIsEnded) {
    installStage();
    startHost();
    send("1:launch");
    host->launchReady();
    const pid_t stage = services.spawnedPids[0];
    stageSend("spawn");
    host->fdReady(sessionEnd());
    ASSERT_EQ(services.spawnedPids.size(), 2u);
    stageRecv();
    services.clock += 600000;   // a long game: no deadline while it runs
    host->tick();
    EXPECT_FALSE(services.logged("the stage hangs"));
    services.endChild(services.spawnedPids[1], SIGTERM);
    services.clock += launch::kStageEndMs - 1;
    host->tick();
    EXPECT_FALSE(services.logged("the stage hangs"));
    services.clock += 1;
    host->tick();
    EXPECT_TRUE(services.logged("the stage hangs"));
    services.reportKilled(stage);
    EXPECT_EQ(services.ended, 1);
    EXPECT_FALSE(isDir(cg("/launch-1")));
    EXPECT_EQ(toast(), "");   // the game had run
}

// The stage's own 20 s between two games come first; then the session's.
TEST_F(LaunchTest, AStageThatHangsBetweenGamesIsEnded) {
    installStage();
    startHost();
    send("1:launch");
    host->launchReady();
    const pid_t stage = services.spawnedPids[0];
    const int chan = sessionEnd();
    stageSend("spawn");
    host->fdReady(chan);
    ASSERT_EQ(services.spawnedPids.size(), 2u);
    stageRecv();
    services.endChild(services.spawnedPids[1], SIGTERM);
    stageRecv();
    stageSend("between");
    host->fdReady(chan);
    services.clock += launch::kStageBetweenMs - 1;
    host->tick();
    EXPECT_FALSE(services.logged("the stage hangs"));
    services.clock += 1;
    host->tick();
    services.reportKilled(stage);
    EXPECT_EQ(services.ended, 1);
    EXPECT_NE(toast().find("launch_failed"), std::string::npos) << toast();
}

// A `next` the stage takes but never answers, and a refused one whose close it does not obey.
TEST_F(LaunchTest, AStageThatHangsAtTheNextGameIsEnded) {
    installStage();
    startHost();
    int launches = 0;
    auto between = [&]() {
        const size_t at = services.spawnedPids.size();
        send(std::to_string(++launches) + ":launch");
        host->launchReady();
        const int chan = sessionEnd();
        stageSend("spawn");
        host->fdReady(chan);
        stageRecv();
        services.endChild(services.spawnedPids[at + 1], SIGTERM);
        stageRecv();
        stageSend("between");
        host->fdReady(chan);
        return services.spawnedPids[at];
    };
    pid_t stage = between();
    EXPECT_EQ(send("8:next"), "");
    EXPECT_EQ(stageRecv(), "next");
    services.clock += launch::kSpawnWaitMs;
    host->tick();
    EXPECT_EQ(services.answers.back(), "8:error:the stage hangs");
    services.reportKilled(stage);
    EXPECT_EQ(services.ended, 1);

    stage = between();
    writeAt(services.root() + "/run/thimsy/launch.json", R"({"definition": "nosuch", "argv": ["/a"]})");
    EXPECT_EQ(send("9:next"), "");
    EXPECT_EQ(stageRecv(), "close");
    services.clock += launch::closeLimitMs(launch::kStageGraceMs);
    host->tick();
    services.reportKilled(stage);
    EXPECT_EQ(services.ended, 2);
}

// A launch cgroup that has gone counts as empty: Nano does not wait for it for ever.
TEST_F(LaunchTest, ACgroupThatHasGoneDoesNotHoldNanoBack) {
    startHost();
    send("1:launch");
    host->launchReady();
    ASSERT_EQ(services.spawnedPids.size(), 1u);
    removeTree(cg("/launch-1"));
    services.endChild(services.spawnedPids[0], SIGTERM);
    EXPECT_EQ(services.ended, 1);
}

// A power-off before Nano has gone: the launch it asked for never starts.
TEST_F(LaunchTest, APowerOffDropsTheLaunchThatWaitsForNano) {
    installStage();
    startHost();
    EXPECT_FALSE(host->launchOpen());
    EXPECT_EQ(send("1:launch"), "");
    EXPECT_TRUE(host->launchOpen());
    bool running = false;
    EXPECT_EQ(host->closeGame(false, &running), 0);
    EXPECT_FALSE(running);
    EXPECT_FALSE(host->launchOpen());
    EXPECT_EQ(services.cancels, 1);
    EXPECT_EQ(services.answers.back(), "1:error:the session closes everything");
    host->launchReady();
    EXPECT_TRUE(services.spawned.empty());
}

// The shutdown waits for the launch's end, not the game's: the stage reports the close after it.
TEST_F(LaunchTest, ALaunchIsOpenUntilItsStageHasGone) {
    installStage();
    startHost();
    send("1:launch");
    host->launchReady();
    stageSend("spawn");
    host->fdReady(sessionEnd());
    ASSERT_EQ(services.spawnedPids.size(), 2u);
    stageRecv();
    bool running = false;
    EXPECT_EQ(host->closeGame(false, &running), launch::kStageCloseWaitMs);
    EXPECT_TRUE(running);
    services.endChild(services.spawnedPids[1], SIGTERM);
    EXPECT_TRUE(host->launchOpen());
    services.endChild(services.spawnedPids[0], SIGTERM);
    EXPECT_FALSE(host->launchOpen());
}

// ---- Quick Resume's disarm and record (parity-07) ------------------------------------------------

namespace {

struct QrCase {
    bool shutdown = false;          // sys.thimsy.shutdown_started=1 before the launch ends
    std::string autosave = "1";     // sys.thimsy.launch.autosave, as Nano's Launcher wrote it
    std::string quickResume;        // persist.gammaos.nano.quick_resume at the end ("": on)
    std::string closed;             // the stage's `closed <how>[ saved]` ("" for none)
    bool readBeforeExit = true;     // the session reads it before the stage's exit is handled
};

}  // namespace

class QuickResumeTest : public LaunchTest {
 protected:
    // A launch through the stage, armed as Nano arms it; then the game and the stage end as `c` says.
    void run(const QrCase& c) {
        installStage();
        startHost();
        services.store().set("persist.gammaos.nano.qr_prepared", "1");
        services.store().set("persist.thimsy.qr.closed", "");
        services.store().set("sys.thimsy.launch.autosave", c.autosave);
        ASSERT_EQ(send("1:launch"), "");
        host->launchReady();
        const int chan = sessionEnd();
        ASSERT_GE(chan, 0);
        ASSERT_TRUE(stageSend("hello 1"));
        ASSERT_TRUE(stageSend("spawn"));
        host->fdReady(chan);
        ASSERT_EQ(services.spawnedPids.size(), 2u);
        const pid_t stage = services.spawnedPids[0];
        const pid_t game = services.spawnedPids[1];
        EXPECT_EQ(stageRecv(), "spawned " + std::to_string(game));
        if (c.shutdown) {
            services.store().set("sys.thimsy.shutdown_started", "1");
            if (!c.quickResume.empty()) services.store().set("persist.gammaos.nano.quick_resume", c.quickResume);
            EXPECT_EQ(host->closeGame(false), launch::kStageCloseWaitMs);
            const bool saves = c.autosave == "1" && c.quickResume != "0";
            EXPECT_EQ(stageRecv(), saves ? "close save" : "close");
        }
        services.endChild(game, SIGTERM);
        EXPECT_EQ(stageRecv(), "exited " + std::to_string(game) + " signal 15");
        if (!c.closed.empty()) {
            ASSERT_TRUE(stageSend("closed " + c.closed));
            if (c.readBeforeExit) host->fdReady(chan);
        }
        services.endChild(stage, SIGTERM);   // the stage exits; the launch ends
        EXPECT_EQ(services.ended, 1);
    }
    std::string qrPrepared() { return key("persist.gammaos.nano.qr_prepared"); }
    std::string qrClosed() { return key("persist.thimsy.qr.closed"); }
};

TEST_F(QuickResumeTest, ANormalEndDisarms) {
    QrCase c;
    run(c);
    EXPECT_EQ(qrPrepared(), "0");
    EXPECT_EQ(qrClosed(), "");
    EXPECT_EQ(services.qrPreparedAtEnd, "0");   // before the home starts again
    EXPECT_EQ(key("sys.thimsy.launch.autosave"), "");
}

TEST_F(QuickResumeTest, ASavedShutdownCloseKeepsThePrimeAndRecordsIt) {
    QrCase c;
    c.shutdown = true;
    c.closed = "graceful saved";
    run(c);
    EXPECT_EQ(qrPrepared(), "1");
    EXPECT_EQ(qrClosed(), "saved");
    EXPECT_EQ(services.qrPreparedAtEnd, "1");
    EXPECT_EQ(services.qrClosedAtEnd, "saved");
    EXPECT_TRUE(services.logged("the stage closed the game: graceful, its state saved"));
}

// The state was written, and RetroArch then took too long to end: it is there all the same.
TEST_F(QuickResumeTest, AStateSavedBeforeTheSigtermOrTheKillIsKept) {
    QrCase c;
    c.shutdown = true;
    c.closed = "killed saved";
    run(c);
    EXPECT_EQ(qrPrepared(), "1");
    EXPECT_EQ(qrClosed(), "saved");
}

// RetroArch quit cleanly and wrote no state: a core without states, a full card, no game loaded.
TEST_F(QuickResumeTest, AGracefulCloseWithNoStateDisarms) {
    QrCase c;
    c.shutdown = true;
    c.closed = "graceful";
    run(c);
    EXPECT_EQ(qrPrepared(), "0");
    EXPECT_EQ(qrClosed(), "");
    EXPECT_EQ(services.qrPreparedAtEnd, "0");
}

TEST_F(QuickResumeTest, AShutdownCloseEndedBySigtermDisarms) {
    QrCase c;
    c.shutdown = true;
    c.closed = "term";
    run(c);
    EXPECT_EQ(qrPrepared(), "0");
    EXPECT_EQ(qrClosed(), "");
    EXPECT_EQ(services.qrPreparedAtEnd, "0");
}

TEST_F(QuickResumeTest, AShutdownCloseEndedByTheKillDisarms) {
    QrCase c;
    c.shutdown = true;
    c.closed = "killed";
    run(c);
    EXPECT_EQ(qrPrepared(), "0");
    EXPECT_EQ(qrClosed(), "");
}

TEST_F(QuickResumeTest, AShutdownWithNoReportDisarms) {
    QrCase c;
    c.shutdown = true;
    run(c);
    EXPECT_EQ(qrPrepared(), "0");
    EXPECT_EQ(qrClosed(), "");
}

// Quick Resume off when the game started, or not RetroArch: no state is asked for, and one the user's own
// Auto Save State wrote is no resume. A prime re-armed later (prepareShutdown) is disarmed.
TEST_F(QuickResumeTest, ALaunchWithoutQuickResumeIsAskedForNoStateAndDisarms) {
    QrCase c;
    c.shutdown = true;
    c.closed = "graceful saved";
    c.autosave = "0";
    run(c);
    EXPECT_EQ(qrPrepared(), "0");
    EXPECT_EQ(qrClosed(), "");
}

// Turned off in the Quick Menu while the game ran.
TEST_F(QuickResumeTest, QuickResumeTurnedOffInTheGameAsksForNoState) {
    QrCase c;
    c.shutdown = true;
    c.closed = "graceful saved";
    c.quickResume = "0";
    run(c);
    EXPECT_EQ(qrPrepared(), "0");
    EXPECT_EQ(qrClosed(), "");
}

// With the user's own Auto Save State on, a normal end writes a state too: that is the user's, no resume.
TEST_F(QuickResumeTest, ASavedStateWithoutAPowerOffDisarms) {
    QrCase c;
    c.closed = "graceful saved";
    run(c);
    EXPECT_EQ(qrPrepared(), "0");
    EXPECT_EQ(qrClosed(), "");
}

// The stage's last packet and its exit come from one epoll_wait in no set order: the packet still
// queued when the exit is handled is read first.
TEST_F(QuickResumeTest, TheReportIsReadWhenTheStagesExitIsHandledFirst) {
    QrCase c;
    c.shutdown = true;
    c.closed = "graceful saved";
    c.readBeforeExit = false;
    run(c);
    EXPECT_EQ(qrPrepared(), "1");
    EXPECT_EQ(qrClosed(), "saved");
}

// Close Game saves too, but it is a normal end: nothing is resumed at the next boot.
TEST_F(QuickResumeTest, AGracefulCloseWithoutAShutdownDisarms) {
    QrCase c;
    c.closed = "graceful";
    run(c);
    EXPECT_EQ(qrPrepared(), "0");
    EXPECT_EQ(qrClosed(), "");
}

// The state the game before a switch wrote says nothing of the one that runs at the power-off.
TEST_F(QuickResumeTest, TheCloseOfTheGameBeforeASwitchDoesNotCount) {
    installStage();
    startHost();
    services.store().set("persist.gammaos.nano.qr_prepared", "1");
    services.store().set("sys.thimsy.launch.autosave", "1");
    ASSERT_EQ(send("1:launch"), "");
    host->launchReady();
    const int chan = sessionEnd();
    stageSend("spawn");
    host->fdReady(chan);
    ASSERT_EQ(services.spawnedPids.size(), 2u);
    stageRecv();
    services.endChild(services.spawnedPids[1], SIGTERM);
    stageRecv();
    stageSend("closed graceful saved");
    stageSend("between");
    host->fdReady(chan);
    EXPECT_EQ(send("2:next"), "");
    EXPECT_EQ(stageRecv(), "next");
    stageSend("spawn");
    host->fdReady(chan);
    ASSERT_EQ(services.spawnedPids.size(), 3u);
    stageRecv();
    services.store().set("sys.thimsy.shutdown_started", "1");
    host->closeGame(false);
    services.endChild(services.spawnedPids[2], SIGTERM);
    services.endChild(services.spawnedPids[0], SIGTERM);   // no report: it was killed
    EXPECT_EQ(services.ended, 1);
    EXPECT_EQ(qrPrepared(), "0");
    EXPECT_EQ(qrClosed(), "");
}

// ---- Keep Running in Background (parity item 19) ---------------------------------------------------

TEST(KeepRunning, TheImagesRuleAndTheParkedList) {
    // The marker, and MemTotal above Android's cutoff (NanoLowMem.h): the ARC-D yes, the ARC-S and the
    // cutoff itself no; an unreadable MemTotal counts as low memory.
    EXPECT_TRUE(launch::keepRunningHere(true, "MemTotal:        1913408 kB\n"));
    EXPECT_TRUE(launch::keepRunningHere(true, "MemTotal:        1300001 kB\n"));
    EXPECT_FALSE(launch::keepRunningHere(true, "MemTotal:        1300000 kB\n"));
    EXPECT_FALSE(launch::keepRunningHere(true, "MemTotal:         964608 kB\n"));
    EXPECT_FALSE(launch::keepRunningHere(true, ""));
    EXPECT_FALSE(launch::keepRunningHere(false, "MemTotal:        1913408 kB\n"));
    std::vector<launch::ParkedEntry> e(2);
    e[0].n = 3;
    e[0].definition = "ppsspp";
    e[0].package = "org.ppsspp.ppsspp";
    e[0].rom = "/r/\"odd\" name.iso";
    e[0].parkedAt = 1234;
    e[1].n = 5;
    e[1].definition = "portmaster-gui";
    e[1].package = "emu:portmaster-gui";
    EXPECT_EQ(launch::parkedKey(e), "3:org.ppsspp.ppsspp,5:emu:portmaster-gui");
    EXPECT_EQ(launch::parkedKey({}), "");
    // Four kept emulators pass the store's 91 bytes: a value it refuses would leave the key without the
    // newest, whose players' devices padd would then take away. The oldest is left out instead.
    std::vector<launch::ParkedEntry> four(4);
    const char* const kPackages[] = {"org.dolphinemu.dolphinemu", "org.azahar_emu.azahar",
                                     "me.magnum.melondualds", "com.flycast.emulator"};
    for (int i = 0; i < 4; ++i) {
        four[i].n = i + 1;
        four[i].package = kPackages[i];
    }
    EXPECT_EQ(launch::parkedKey(four),
              "2:org.azahar_emu.azahar,3:me.magnum.melondualds,4:com.flycast.emulator");
    four[0].package = "org.ppsspp.ppsspp";   // these fit: 90 bytes
    EXPECT_EQ(launch::parkedKey(four),
              "1:org.ppsspp.ppsspp,2:org.azahar_emu.azahar,3:me.magnum.melondualds,4:com.flycast.emulator");
    json::Value v;
    ASSERT_TRUE(json::parse(launch::parkedJson(e), &v));   // escaped: a quote in a ROM's name stays one
    ASSERT_EQ(v.size(), 2u);
    EXPECT_EQ(v[0]["n"].asInt(), 3);
    EXPECT_EQ(v[0]["rom"].asString(), "/r/\"odd\" name.iso");
    EXPECT_EQ(v[0]["parked_at"].asInt(), 1234);
    EXPECT_EQ(v[1]["package"].asString(), "emu:portmaster-gui");
    EXPECT_EQ(v[1]["rom"].asString(), "");
    EXPECT_TRUE(v[1]["closing"].isNull());   // written only for one that closes
    e[1].closing = true;
    ASSERT_TRUE(json::parse(launch::parkedJson(e), &v));
    EXPECT_TRUE(v[0]["closing"].isNull());
    EXPECT_TRUE(v[1]["closing"].asBool());
    EXPECT_EQ(launch::parkedKey(e), "3:org.ppsspp.ppsspp");   // the key: those that stay
    ASSERT_TRUE(json::parse(launch::parkedJson({}), &v));
    EXPECT_EQ(v.size(), 0u);
    EXPECT_EQ(launch::parkedCloseArg("close:4"), 4);
    for (const char* bad : {"", "close", "close:", "close:-1", "close:0", "close:1x", "close:9999999999", "resume:4", "replace:4"})
        EXPECT_EQ(launch::parkedCloseArg(bad), 0) << bad;
}

// A launch and the parked ones: the same package with the same content, or none asked, comes back; other
// content, or any page for a browser, closes the parked one first; another package's stays parked.
TEST(KeepRunning, WhatALaunchMeansForTheParkedOnes) {
    using launch::ParkedUse;
    std::vector<launch::ParkedEntry> e(3);
    e[0].n = 3;
    e[0].package = "org.ppsspp.ppsspp";
    e[0].rom = "/r/a.iso";
    e[1].n = 5;
    e[1].package = "emu:cog";
    e[2].n = 6;
    e[2].package = "org.ppsspp.ppsspp";
    e[2].rom = "/r/b.iso";
    const auto choice = [&](const char* pkg, const char* rom, const char* url = "") {
        const launch::ParkedChoice c = launch::parkedChoice(e, pkg, rom, url);
        return std::string(c.use == ParkedUse::Launch ? "launch" : c.use == ParkedUse::Resume ? "resume " : "replace ") +
               (c.n > 0 ? std::to_string(c.n) : "");
    };
    EXPECT_EQ(choice("com.flycast.emulator", "/r/a.iso"), "launch");
    EXPECT_EQ(choice("", ""), "launch");
    EXPECT_EQ(choice("org.ppsspp.ppsspp", "/r/b.iso"), "resume 6");
    EXPECT_EQ(choice("org.ppsspp.ppsspp", ""), "resume 6");
    EXPECT_EQ(choice("org.ppsspp.ppsspp", "/r/c.iso"), "replace 6");
    EXPECT_EQ(choice("org.ppsspp.ppsspp", "/r/a.iso"), "replace 6");   // the newest counts
    EXPECT_EQ(choice("emu:cog", ""), "resume 5");
    EXPECT_EQ(choice("emu:cog", "", "https://example.org/"), "replace 5");
    e[2].closing = true;   // on its way out: the older copy is the newest that stays
    EXPECT_EQ(choice("org.ppsspp.ppsspp", "/r/b.iso"), "replace 3");
    e.clear();
    EXPECT_EQ(choice("org.ppsspp.ppsspp", ""), "launch");
}

// The page counts only for a browser, and it is not in the game's info (its environment and logs).
TEST(KeepRunning, OnlyABrowsersLaunchHasAPage) {
    const std::string text = R"({"version": 1, "definition": "cog", "kind": "app", "argv": ["/c", "https://example.org/"],
        "browser": "1", "url": "https://example.org/"})";
    launch::Spec s;
    std::string err;
    ASSERT_TRUE(launch::parseSpec(text, &s, &err)) << err;
    ASSERT_TRUE(launch::checkAgainstDefinition(&s, "app", true, false, &err)) << err;
    EXPECT_EQ(s.url, "https://example.org/");
    EXPECT_EQ(launch::gameInfoOf(s).extra.count("url"), 0u);
    ASSERT_TRUE(launch::parseSpec(text, &s, &err)) << err;
    ASSERT_TRUE(launch::checkAgainstDefinition(&s, "app", false, false, &err)) << err;   // not a browser's definition
    EXPECT_EQ(s.url, "");
}

namespace {

// The same app with another game.
const char kOtherGame[] = R"({"version": 1, "definition": "ppsspp", "kind": "standalone",
  "argv": ["/usr/bin/ppsspp", "/r/b.iso"], "package": "org.ppsspp.ppsspp", "rom": "/r/b.iso"})";
const char kPpssppLaunch[] = R"({"version": 1, "definition": "ppsspp", "kind": "standalone",
  "argv": ["/usr/bin/ppsspp", "--fullscreen", "/r/a.iso"], "package": "org.ppsspp.ppsspp", "rom": "/r/a.iso"})";

class KeepRunningTest : public LaunchTest {
 protected:
    void SetUp() override {
        LaunchTest::SetUp();
        installStage();
        const std::string& r = services.root();
        writeAt(r + "/run/thimsy/launch.json", kPpssppLaunch);
        writeAt(r + "/usr/share/thimsy/features/keep-running", "");
        meminfo("MemTotal:        1913408 kB\nMemAvailable:    900000 kB\n");
        services.store().set("persist.gammaos.nano.background_pkgs", "com.flycast.emulator,org.ppsspp.ppsspp");
        services.store().set("sys.thimsy.display.leases", "1");
        kms = thimsy::testing::FakeKms::handheld();
    }

    void meminfo(const std::string& text) { writeAt(services.root() + "/proc/meminfo", text); }

    void startKeep(std::unique_ptr<Module> other = nullptr) {
        LaunchIo io;
        io.open = [](const std::string&) { return ::open("/dev/null", O_RDWR | O_CLOEXEC); };
        io.ioctl = kms.fn();
        std::vector<std::unique_ptr<Module>> mods;
        mods.push_back(makeLaunchModuleWith(io));
        if (other) mods.push_back(std::move(other));
        host.reset(new ModuleHost(std::move(mods)));
        services.host = host.get();
        host->start(services);
    }

    // A launch through to its running game: its stage's end of the channel, the session's end, and
    // the stage's and the game's pids (the game spawned at spawned[gameIndex]).
    struct Run {
        int end = -1;
        int chan = -1;
        pid_t stage = 0;
        pid_t game = 0;
        size_t gameIndex = 0;
    };
    Run run(const std::string& seq) {
        Run r;
        const std::set<int> before = services.watched;
        const size_t at = services.spawnedPids.size();
        EXPECT_EQ(send(seq + ":launch"), "");
        host->launchReady();
        EXPECT_EQ(services.spawnedPids.size(), at + 1);
        if (services.spawnedPids.size() != at + 1) return r;
        r.stage = services.spawnedPids[at];
        r.end = gStageEnd;
        for (int fd : services.watched) {
            if (!before.count(fd)) r.chan = fd;
        }
        int pipeFds[2];
        EXPECT_EQ(pipe(pipeFds), 0);
        EXPECT_TRUE(stageSendOn(r.end, "hello 1"));
        EXPECT_TRUE(stageSendOn(r.end, "spawn stderr", pipeFds[1]));
        close(pipeFds[1]);
        close(pipeFds[0]);
        host->fdReady(r.chan);
        EXPECT_EQ(services.spawnedPids.size(), at + 2);
        if (services.spawnedPids.size() != at + 2) return r;
        r.gameIndex = at + 1;
        r.game = services.spawnedPids[at + 1];
        EXPECT_EQ(stageRecvOn(r.end), "spawned " + std::to_string(r.game));
        return r;
    }
    void parkIt(const Run& r) {
        ASSERT_TRUE(stageSendOn(r.end, "parked"));
        host->fdReady(r.chan);
    }
    std::string oomPath(pid_t pid) { return services.root() + "/proc/" + std::to_string(pid) + "/oom_score_adj"; }
    json::Value parkedJson() {
        json::Value v;
        EXPECT_TRUE(json::parse(readAt(services.root() + "/run/thimsy/parked.json"), &v));
        return v;
    }

    thimsy::testing::FakeKms kms;
};

}  // namespace

namespace {

// The signal a child died of, without reaping it (the module's own exit handling does that).
int diedOf(pid_t pid) {
    siginfo_t si;
    memset(&si, 0, sizeof si);
    if (waitid(P_PID, static_cast<id_t>(pid), &si, WEXITED | WNOWAIT) != 0) return -1;
    return si.si_code == CLD_KILLED ? si.si_status : -1;
}

}  // namespace

// CU-ARCD-JOEY64-3: Nano's "Starting..." stays on the screen while the program starts, which needs a file
// of the card open from before Nano goes until the program has its own. The session's is never the master.
TEST_F(KeepRunningTest, TheCardStaysOpenFromNanoToTheProgram) {
    std::vector<int> opened;
    LaunchIo io;
    io.open = [&](const std::string&) {
        opened.push_back(::open("/dev/null", O_RDWR | O_CLOEXEC));
        kms.master = true;   // Nano had just gone: the kernel makes the first file there the master
        return opened.back();
    };
    io.ioctl = kms.fn();
    std::vector<std::unique_ptr<Module>> mods;
    mods.push_back(makeLaunchModuleWith(io));
    host.reset(new ModuleHost(std::move(mods)));
    services.host = host.get();
    services.store().set("persist.gammaos.nano.background_pkgs", "");   // no lease of its own
    host->start(services);
    EXPECT_TRUE(opened.empty());

    const auto onCard = [&](const char* v) {
        services.store().set("sys.gammaos.nano.drm_active", v);
        host->keyChanged("sys.gammaos.nano.drm_active");
    };
    onCard("1");
    ASSERT_EQ(opened.size(), 1u);
    EXPECT_FALSE(kms.master);
    onCard("0");   // drmStop: Nano has left its picture and let the card go
    const auto isOpen = [&] { return fcntl(opened[0], F_GETFD) != -1; };
    EXPECT_TRUE(isOpen());
    const Run a = run("1");
    ASSERT_GT(a.game, 0);
    EXPECT_TRUE(isOpen());
    EXPECT_EQ(opened.size(), 1u);
    EXPECT_FALSE(kms.master);
    host->stop();
    EXPECT_FALSE(isOpen());
}

// CU-ARCD-19: the launcher's last picture stays on the screen until Nano goes on from it, which takes a file
// of the card that is open all the way home.
TEST_F(KeepRunningTest, TheCardStaysOpenFromTheProgramToNano) {
    std::vector<int> opened;
    LaunchIo io;
    io.open = [&](const std::string&) {
        opened.push_back(::open("/dev/null", O_RDWR | O_CLOEXEC));
        return opened.back();
    };
    io.ioctl = kms.fn();
    std::vector<std::unique_ptr<Module>> mods;
    mods.push_back(makeLaunchModuleWith(io));
    host.reset(new ModuleHost(std::move(mods)));
    services.host = host.get();
    services.store().set("sys.gammaos.nano.drm_active", "1");   // a Nano that was there before this session
    host->start(services);
    ASSERT_EQ(opened.size(), 1u);
    const Run a = run("1");
    ASSERT_GT(a.game, 0);
    const size_t before = opened.size();   // the launch's own lease opened the card as well
    EXPECT_EQ(services.store().get(launch::kKeyLeftPicture), "");
    parkIt(a);   // Nano comes back
    EXPECT_EQ(services.ended, 1);
    const auto isOpen = [&] { return fcntl(opened[0], F_GETFD) != -1; };
    EXPECT_TRUE(isOpen());
    EXPECT_EQ(services.store().get(launch::kKeyLeftPicture), "1");

    // Nano takes the picture; it ends without a launch and comes back: still the one file.
    const auto onCard = [&](const char* v) {
        services.store().set("sys.gammaos.nano.drm_active", v);
        host->keyChanged("sys.gammaos.nano.drm_active");
    };
    services.store().set(launch::kKeyLeftPicture, "");
    for (const char* v : {"1", "0", "1"}) onCard(v);
    EXPECT_EQ(opened.size(), before);
    services.clock += launch::kLeftPictureMs;
    host->tick();
    EXPECT_TRUE(isOpen());
    // It went for a launch that cannot start: its "Starting..." is there for the next Nano.
    writeAt(services.root() + "/run/thimsy/launch.json", R"({"definition": "retroarch", "argv": ["/a"]})");
    EXPECT_EQ(send("2:launch"), "");
    launch::setChannelPairForTest([](int*) { return false; });   // no stage
    host->launchReady();
    EXPECT_EQ(services.ended, 2);
    EXPECT_TRUE(isOpen());
    EXPECT_EQ(services.store().get(launch::kKeyLeftPicture), "1");

    // That Nano never comes: a picture that answers nothing does not stay. The parked game still has the
    // card open, so closing the file alone would leave it.
    kms.planeCrtc = {{57, 85}, {64, 85}};
    kms.crtcState[85].fb = 1;
    kms.kmsCalls.clear();
    services.clock += launch::kLeftPictureMs - 1;
    host->tick();
    EXPECT_TRUE(isOpen());
    EXPECT_TRUE(kms.kmsCalls.empty());
    services.clock += 1;
    host->tick();
    EXPECT_FALSE(isOpen());
    EXPECT_EQ(kms.kmsCalls, std::vector<std::string>({"plane 64 off", "off 85"}));
    EXPECT_FALSE(kms.master);
    EXPECT_EQ(services.store().get(launch::kKeyLeftPicture), "");
    onCard("0");
    onCard("1");   // and one that does after all has its file again
    EXPECT_NE(fcntl(opened.back(), F_GETFD), -1);
}

// Without a file of the card the kernel's console is there by now: no picture for Nano to go on from.
TEST_F(KeepRunningTest, NoPictureIsLeftWithoutTheCard) {
    startKeep();
    const Run a = run("1");
    ASSERT_GT(a.game, 0);
    parkIt(a);
    EXPECT_EQ(services.ended, 1);
    EXPECT_EQ(services.store().get(launch::kKeyLeftPicture), "");
}

// CU-ARCD-19: a switch's next program is not to come up under the launcher's last picture.
TEST_F(KeepRunningTest, ALauncherLeftOnAPlaneIsOffBetweenGames) {
    kms.planeCrtc = {{57, 85}, {64, 85}};
    services.store().set("persist.gammaos.nano.background_pkgs", "");
    startKeep();
    const Run a = run("1");
    ASSERT_GT(a.game, 0);
    EXPECT_TRUE(kms.kmsCalls.empty());
    ASSERT_TRUE(stageSendOn(a.end, "between"));
    host->fdReady(a.chan);
    EXPECT_EQ(kms.kmsCalls, std::vector<std::string>({"plane 64 off"}));   // the primary: the next mode set
    EXPECT_FALSE(kms.master);
}

TEST_F(KeepRunningTest, ALauncherLeftOnAPlaneIsOffBeforeTheLaunchThatFollows) {
    startKeep();
    const Run a = run("1");
    ASSERT_GT(a.game, 0);
    writeAt(services.root() + "/run/thimsy/launch.json", kRetroarchLaunch);
    EXPECT_EQ(send("2:next:park"), "ok");
    kms.planeCrtc = {{64, 85}};
    kms.kmsCalls.clear();
    parkIt(a);
    EXPECT_EQ(services.ended, 0);
    EXPECT_EQ(kms.kmsCalls, std::vector<std::string>({"plane 64 off"}));
    EXPECT_FALSE(kms.master);
    EXPECT_EQ(services.store().get(launch::kKeyLeftPicture), "");
}

// ROOT-ORDERS-1: the stage runs as nano and a game as another user, so it asks the session, which is
// root, to signal the game it runs. The message names no process: only this launch's own is reached.
TEST_F(KeepRunningTest, TheStageHasItsGameSignalled) {
    startKeep();
    const Run a = run("1");
    ASSERT_GT(a.game, 0);
    ASSERT_TRUE(stageSendOn(a.end, "signal term"));
    host->fdReady(a.chan);
    EXPECT_EQ(diedOf(a.game), SIGTERM);
    EXPECT_EQ(kill(a.stage, 0), 0);   // and nothing else
    services.reportKilled(a.game);
}

TEST_F(KeepRunningTest, TheStageHasItsGameKilled) {
    startKeep();
    const Run a = run("1");
    ASSERT_GT(a.game, 0);
    ASSERT_TRUE(stageSendOn(a.end, "signal kill"));
    host->fdReady(a.chan);
    EXPECT_EQ(diedOf(a.game), SIGKILL);
    services.reportKilled(a.game);
}

TEST_F(KeepRunningTest, AParkedLaunchsStageHasItsOwnGameSignalled) {
    startKeep();
    const Run a = run("1");
    ASSERT_GT(a.game, 0);
    parkIt(a);
    writeAt(services.root() + "/run/thimsy/launch.json", kRetroarchLaunch);   // the same app would come back
    const Run b = run("2");   // another game in front
    ASSERT_GT(b.game, 0);
    ASSERT_TRUE(stageSendOn(a.end, "signal cont"));
    ASSERT_TRUE(stageSendOn(a.end, "signal term"));
    host->fdReady(a.chan);
    EXPECT_EQ(diedOf(a.game), SIGTERM);
    EXPECT_EQ(kill(b.game, 0), 0);
    services.reportKilled(a.game);
}

TEST_F(KeepRunningTest, ASignalBeforeTheGameRunsReachesNothing) {
    startKeep();
    const std::set<int> before = services.watched;
    EXPECT_EQ(send("1:launch"), "");
    host->launchReady();
    ASSERT_EQ(services.spawnedPids.size(), 1u);
    int chan = -1;
    for (int fd : services.watched) {
        if (!before.count(fd)) chan = fd;
    }
    ASSERT_GE(chan, 0);
    ASSERT_TRUE(stageSendOn(gStageEnd, "signal kill"));
    host->fdReady(chan);
    EXPECT_EQ(kill(services.spawnedPids[0], 0), 0);
    bool said = false;
    for (const std::string& l : services.logs) said = said || l.find("but no game runs") != std::string::npos;
    EXPECT_TRUE(said);
}

// Sections 2 to 6: a kept launch has its own lease; parked, it keeps its cgroups and processes, its
// lease is revoked and master dropped, the keys say no game runs, and Nano comes back; resumed, it
// gets a new lease with `unpark`, its keys and its oom_score_adj come back; it then ends as any.
TEST_F(KeepRunningTest, AKeptLaunchParksBehindTheHomeAndResumes) {
    startKeep();
    EXPECT_EQ(key("sys.thimsy.keep_running"), "1");
    const Run a = run("1");
    ASSERT_GT(a.game, 0);
    const std::vector<std::string>& env = services.spawned[a.gameIndex].env;
    EXPECT_TRUE(hasEntry(env, "THIMSY_DRM_LEASE_FD=9"));   // its own lease, by the hook's open()
    EXPECT_TRUE(hasEntry(env, "THIMSY_STAGE_SOCK=/run/thimsy/stage.sock"));
    EXPECT_TRUE(kms.master);
    EXPECT_EQ(kms.leases.size(), 1u);
    EXPECT_EQ(key("sys.thimsy.game.package"), "org.ppsspp.ppsspp");
    writeAt(cg("/launch-1/game/cgroup.procs"), std::to_string(a.game) + "\n");
    writeAt(oomPath(a.game), "0\n");

    parkIt(a);
    EXPECT_EQ(services.ended, 1);   // Nano comes back
    EXPECT_FALSE(kms.master);
    EXPECT_TRUE(kms.leases.empty());
    EXPECT_EQ(key("sys.thimsy.game.pid"), "");   // padd's Back hold and its app opening see no game
    EXPECT_EQ(key("sys.thimsy.stage.pid"), "");
    EXPECT_EQ(key("sys.thimsy.game.definition"), "");
    EXPECT_EQ(key("sys.thimsy.game.package"), "");
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "1:org.ppsspp.ppsspp");
    EXPECT_TRUE(isDir(cg("/launch-1/game")));
    EXPECT_EQ(kill(a.game, 0), 0);
    EXPECT_EQ(readAt(oomPath(a.game)), "900");
    json::Value v = parkedJson();
    ASSERT_EQ(v.size(), 1u);
    EXPECT_EQ(v[0]["n"].asInt(), 1);
    EXPECT_EQ(v[0]["definition"].asString(), "ppsspp");
    EXPECT_EQ(v[0]["rom"].asString(), "/r/a.iso");

    EXPECT_EQ(send("2:launch:resume:1"), "error:launch takes no argument");   // the choice is the session's
    // Nano writes launch.json before each request; after the resume it says how the app was started again
    // (the live turn reads its rotation there, parity item 20), and it is still its writer's file: one the
    // session (root) owned could not be replaced by nano in the sticky /run/thimsy.
    const std::string launchJson = services.root() + "/run/thimsy/launch.json";
    writeAt(launchJson, R"({"version": 1, "definition": "ppsspp", "kind": "standalone", "argv": ["/usr/bin/ppsspp"],
                            "package": "org.ppsspp.ppsspp", "rotation": 90})");
    const bool root = geteuid() == 0;
    if (root) {
        ASSERT_EQ(chown(launchJson.c_str(), 1000, 1000), 0);
    }
    EXPECT_EQ(send("2:launch"), "");
    host->launchReady();
    bool gotFd = false;
    EXPECT_EQ(stageRecvOn(a.end, &gotFd), "unpark");
    EXPECT_TRUE(gotFd);   // the new lease, for the game's plane hook
    EXPECT_EQ(services.answers.back(), "2:ok");
    EXPECT_EQ(readAt(launchJson), kPpssppLaunch);
    if (root) {
        struct stat st;
        ASSERT_EQ(stat(launchJson.c_str(), &st), 0);
        EXPECT_EQ(st.st_uid, 1000u);
        EXPECT_EQ(st.st_gid, 1000u);
    }
    EXPECT_TRUE(kms.master);
    EXPECT_EQ(kms.leases.size(), 1u);
    EXPECT_EQ(key("sys.thimsy.game.pid"), std::to_string(a.game));
    EXPECT_EQ(key("sys.thimsy.stage.pid"), std::to_string(a.stage));
    EXPECT_EQ(key("sys.thimsy.game.definition"), "ppsspp");
    EXPECT_EQ(key("sys.thimsy.game.package"), "org.ppsspp.ppsspp");
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "");
    EXPECT_EQ(parkedJson().size(), 0u);
    EXPECT_EQ(readAt(oomPath(a.game)), "0");
    ASSERT_TRUE(stageSendOn(a.end, "unparked"));
    host->fdReady(a.chan);

    services.endChild(a.game, SIGTERM);
    EXPECT_EQ(stageRecvOn(a.end), "exited " + std::to_string(a.game) + " signal 15");
    services.endChild(a.stage, SIGTERM);
    EXPECT_EQ(services.ended, 2);
    EXPECT_FALSE(kms.master);
    EXPECT_TRUE(kms.leases.empty());
    EXPECT_FALSE(isDir(cg("/launch-1")));
}

// CU-TURN-11: a plane that turned the game's picture keeps its rotation in the kernel when the game loses
// its lease, and Nano's plain mode set would be shown with it. The session puts the plane upright first.
TEST_F(KeepRunningTest, APlaneAParkedGameLeftTurnedIsUprightBeforeNano) {
    kms.rotation = {{50, DRM_MODE_ROTATE_0}, {57, DRM_MODE_ROTATE_90}};
    kms.planeCrtc = {{57, 85}};
    startKeep();
    const Run a = run("1");
    ASSERT_GT(a.game, 0);
    EXPECT_TRUE(kms.kmsCalls.empty());   // a running game's planes are its own
    parkIt(a);
    EXPECT_EQ(services.ended, 1);   // Nano comes back
    EXPECT_EQ(kms.kmsCalls, std::vector<std::string>({"atomic 57 fb 0 crtc 0 rotation 1"}));
    ASSERT_GE(kms.calls.size(), 2u);
    EXPECT_EQ(kms.calls[kms.calls.size() - 2], "revoke 1");
    EXPECT_EQ(kms.calls.back(), "drop_master");
    EXPECT_EQ(kms.rotation[57], static_cast<uint64_t>(DRM_MODE_ROTATE_0));
    EXPECT_FALSE(kms.master);
    EXPECT_TRUE(services.logged("plane 57 was left turned"));
}

// The same for a game that has no lease and was killed: before its stage hears of the exit, so what the
// stage shows between two games is upright too. While another process of the game's lives, not yet.
TEST_F(KeepRunningTest, APlaneAKilledGameLeftTurnedIsUprightBeforeTheNextPicture) {
    writeAt(services.root() + "/run/thimsy/launch.json", kRetroarchLaunch);
    kms.rotation = {{57, DRM_MODE_ROTATE_270}};
    kms.planeCrtc = {{57, 85}};
    startKeep();
    Run a = run("1");
    ASSERT_GT(a.game, 0);
    EXPECT_FALSE(kms.master);
    services.endChild(a.game, SIGKILL);
    EXPECT_EQ(kms.kmsCalls, std::vector<std::string>({"atomic 57 fb 0 crtc 0 rotation 1"}));
    EXPECT_FALSE(kms.master);   // the stage's own programs, and Nano, take it next
    EXPECT_EQ(stageRecvOn(a.end), "exited " + std::to_string(a.game) + " signal 9");
    services.endChild(a.stage, SIGTERM);
    EXPECT_EQ(services.ended, 1);
    EXPECT_EQ(kms.kmsCalls.size(), 1u);   // nothing left to put right

    kms.kmsCalls.clear();
    kms.rotation = {{57, DRM_MODE_ROTATE_270}};
    kms.planeCrtc = {{57, 85}};
    a = run("2");
    ASSERT_GT(a.game, 0);
    writeAt(cg("/launch-2/game/cgroup.events"), "populated 1\nfrozen 0\n");
    services.endChild(a.game, SIGTERM);   // the port's script ended, its program goes on
    EXPECT_TRUE(kms.kmsCalls.empty());
    stageRecvOn(a.end);
    writeAt(cg("/launch-2/game/cgroup.events"), "populated 0\nfrozen 0\n");
    services.endChild(a.stage, SIGTERM);
    EXPECT_EQ(services.ended, 2);
    EXPECT_EQ(kms.kmsCalls, std::vector<std::string>({"atomic 57 fb 0 crtc 0 rotation 1"}));
}

// Another program that still holds the card is never in the way: the launch ends as it did.
TEST_F(KeepRunningTest, ACardAnotherHoldsIsLeftAlone) {
    writeAt(services.root() + "/run/thimsy/launch.json", kRetroarchLaunch);
    kms.rotation = {{57, DRM_MODE_ROTATE_270}};
    startKeep();
    const Run a = run("1");
    ASSERT_GT(a.game, 0);
    kms.masterHeldElsewhere = true;
    services.endChild(a.game, SIGTERM);
    EXPECT_EQ(stageRecvOn(a.end), "exited " + std::to_string(a.game) + " signal 15");
    services.endChild(a.stage, SIGTERM);
    EXPECT_EQ(services.ended, 1);
    EXPECT_TRUE(kms.kmsCalls.empty());
    EXPECT_TRUE(services.logged("planes are not looked at"));
}

// Section 1: not kept at or below the cutoff, without the marker, or off the list: no lease, and a
// park from the stage is answered with its ladder's close.
TEST_F(KeepRunningTest, NotKeptOnALowMemoryDeviceAndItsParkIsAClose) {
    meminfo("MemTotal:        1300000 kB\n");
    startKeep();
    EXPECT_EQ(key("sys.thimsy.keep_running"), "0");
    const Run a = run("1");
    ASSERT_GT(a.game, 0);
    EXPECT_FALSE(hasEntry(services.spawned[a.gameIndex].env, "THIMSY_DRM_LEASE_FD=9"));
    EXPECT_FALSE(kms.master);
    EXPECT_TRUE(services.logged("is not kept running: Keep Running is not in this image or this is a low-memory device"));
    parkIt(a);
    EXPECT_EQ(stageRecvOn(a.end), "close");
    EXPECT_EQ(services.ended, 0);
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "");
    services.endChild(a.game, SIGTERM);
    stageRecvOn(a.end);
    services.endChild(a.stage, SIGTERM);
    EXPECT_EQ(services.ended, 1);
}

TEST_F(KeepRunningTest, NotKeptWithoutTheMarkerOrTheList) {
    unlink((services.root() + "/usr/share/thimsy/features/keep-running").c_str());
    startKeep();
    EXPECT_EQ(key("sys.thimsy.keep_running"), "0");
    Run a = run("1");
    EXPECT_FALSE(kms.master);
    services.endChild(a.game, SIGTERM);
    stageRecvOn(a.end);
    services.endChild(a.stage, SIGTERM);
    writeAt(services.root() + "/usr/share/thimsy/features/keep-running", "");
    services.store().set("persist.gammaos.nano.background_pkgs", "com.flycast.emulator");
    services.store().set("persist.gammaos.nano.background_pkgs_1", "");
    a = run("2");
    EXPECT_FALSE(kms.master);   // not on the list: not even asked
    services.endChild(a.game, SIGTERM);
    stageRecvOn(a.end);
    services.endChild(a.stage, SIGTERM);
    // A continuation of the list counts (NanoPkgList.h's form).
    services.store().set("persist.gammaos.nano.background_pkgs_1", "org.ppsspp.ppsspp");
    a = run("3");
    EXPECT_TRUE(kms.master);
    services.endChild(a.game, SIGTERM);
    stageRecvOn(a.end);
    services.endChild(a.stage, SIGTERM);
    EXPECT_FALSE(kms.master);
}

// Section 5: another launch runs beside a parked one; a power-off closes both through their ladders
// at once; a sleep freezes only the active one; a parked launch whose stage ends is reaped without
// Nano starting again.
TEST_F(KeepRunningTest, ASecondLaunchBesideAParkedOneAndThePowerOff) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    ASSERT_EQ(key("sys.thimsy.launch.parked"), "1:org.ppsspp.ppsspp");
    writeAt(services.root() + "/run/thimsy/launch.json", kRetroarchLaunch);
    const Run b = run("2");
    ASSERT_GT(b.game, 0);
    EXPECT_FALSE(kms.master);   // RetroArch is never kept
    EXPECT_TRUE(isDir(cg("/launch-1")));
    EXPECT_TRUE(isDir(cg("/launch-2")));
    EXPECT_EQ(key("sys.thimsy.game.pid"), std::to_string(b.game));

    // A sleep: only the active launch is asked; the parked one stays frozen through it.
    ASSERT_TRUE(stageSendOn(b.end, "frozen sleep"));
    host->runSleepStep(step(SleepPhase::PreSuspend, "freeze"));
    EXPECT_EQ(stageRecvOn(b.end), "freeze sleep");
    ASSERT_TRUE(stageSendOn(b.end, "thawed sleep"));
    host->runSleepStep(step(SleepPhase::PostWake, "thaw"));
    EXPECT_EQ(stageRecvOn(b.end), "thaw sleep");

    // Power: both ladders at once; the wait is one ladder's. Quick Resume's state is asked of the game in
    // front alone: the parked copy writes none (CU-AUTOSAVE-OFF-2).
    services.store().set("sys.thimsy.launch.autosave", "1");
    EXPECT_EQ(host->closeGame(false), launch::kStageCloseWaitMs);
    EXPECT_EQ(stageRecvOn(a.end), "close");   // no unpark first: close thaws it
    EXPECT_EQ(stageRecvOn(b.end), "close save");
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "");   // closing: never resumed again
    // The parked launch's game and stage end: reaped, removed, and Nano is not started for it.
    const int endedBefore = services.ended;
    services.endChild(a.game, SIGTERM);
    EXPECT_EQ(stageRecvOn(a.end), "exited " + std::to_string(a.game) + " signal 15");
    services.endChild(a.stage, SIGTERM);
    EXPECT_FALSE(isDir(cg("/launch-1")));
    EXPECT_EQ(services.ended, endedBefore);
    EXPECT_EQ(parkedJson().size(), 0u);
    services.endChild(b.game, SIGTERM);
    stageRecvOn(b.end);
    services.endChild(b.stage, SIGTERM);
    EXPECT_EQ(services.ended, endedBefore + 1);
}

// A port can hand its open /dev/uinput to an app kept behind the home, whose device would then be
// taken for the system's own the moment the port ended.
TEST_F(KeepRunningTest, APortsDevicesStayGuardedWhileAKeptAppLives) {
    startKeep();
    const Run kept = run("1");
    parkIt(kept);
    ASSERT_EQ(key("sys.thimsy.launch.parked"), "1:org.ppsspp.ppsspp");
    services.ports.clear();
    writeAt(services.root() + "/run/thimsy/launch.json",
            R"({"definition": "portmaster", "argv": ["/storage/roms/ports/Game.sh"], "cwd": "/storage/roms/ports"})");
    const Run port = run("2");
    ASSERT_GT(port.game, 0);
    ASSERT_EQ(services.ports.size(), 1u);
    EXPECT_TRUE(services.ports[0].first);
    services.endChild(port.game, SIGTERM);
    stageRecvOn(port.end);
    services.endChild(port.stage, SIGTERM);
    EXPECT_FALSE(isDir(cg("/launch-2")));
    EXPECT_EQ(services.ports.size(), 1u);   // still guarded
    services.endChild(kept.stage, SIGTERM);
    services.reportKilled(kept.game);
    EXPECT_FALSE(isDir(cg("/launch-1")));
    ASSERT_EQ(services.ports.size(), 2u);
    EXPECT_FALSE(services.ports[1].first);
}

// At the home no game is in front, and the parked app gets its ladder all the same: the shutdown waits
// while it saves. One that closes already is waited for by its own grace, and asked nothing more.
TEST_F(KeepRunningTest, APowerOffAtTheHomeWaitsForTheParkedApps) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    EXPECT_EQ(key("sys.thimsy.game.pid"), "");
    EXPECT_EQ(host->closeGame(false), launch::kStageCloseWaitMs);
    EXPECT_EQ(stageRecvOn(a.end), "close");
    EXPECT_TRUE(host->launchOpen());
    services.endChild(a.game, SIGTERM);
    EXPECT_EQ(stageRecvOn(a.end), "exited " + std::to_string(a.game) + " signal 15");
    EXPECT_TRUE(host->launchOpen());   // its stage reports and goes
    services.endChild(a.stage, SIGTERM);
    EXPECT_FALSE(host->launchOpen());
    EXPECT_EQ(host->closeGame(false), 0);
}

TEST_F(KeepRunningTest, APowerOffWaitsForACopyThatClosesAlready) {
    writeAt(services.root() + "/run/thimsy/launch.json",
            R"({"version": 1, "definition": "ppsspp", "kind": "standalone", "argv": ["/usr/bin/ppsspp", "/r/a.iso"],
                "package": "org.ppsspp.ppsspp", "rom": "/r/a.iso", "close_grace_ms": 15000})");
    startKeep();
    const Run a = run("1");
    parkIt(a);
    EXPECT_EQ(send("2:launch:close:1"), "ok");
    EXPECT_EQ(stageRecvOn(a.end), "close");
    EXPECT_EQ(host->closeGame(false), launch::stageCloseWaitMs(15000));
    EXPECT_TRUE(host->launchOpen());
    services.endChild(a.game, SIGTERM);
    EXPECT_EQ(stageRecvOn(a.end), "exited " + std::to_string(a.game) + " signal 15");   // and no second close
    services.endChild(a.stage, SIGTERM);
    EXPECT_FALSE(host->launchOpen());
}

// The launch that waits for the copy it replaces is dropped at a power-off; the copy's ladder goes on.
TEST_F(KeepRunningTest, APowerOffDuringAReplaceWaitsForTheOldGameAlone) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    writeAt(services.root() + "/run/thimsy/launch.json", kOtherGame);
    EXPECT_EQ(send("2:launch"), "");
    host->launchReady();
    EXPECT_EQ(stageRecvOn(a.end), "close");
    const size_t spawned = services.spawnedPids.size();
    EXPECT_EQ(host->closeGame(false), launch::kStageCloseWaitMs);
    EXPECT_TRUE(host->launchOpen());
    services.endChild(a.game, SIGTERM);
    services.endChild(a.stage, SIGTERM);
    EXPECT_FALSE(host->launchOpen());
    EXPECT_EQ(services.spawnedPids.size(), spawned);   // nothing starts in a shutdown
}

// A power-off between the request that brings a copy back and Nano's exit: it is closed as the others are.
TEST_F(KeepRunningTest, APowerOffClosesACopyThatWasAboutToComeBack) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    EXPECT_EQ(send("2:launch"), "");
    EXPECT_EQ(host->closeGame(false), launch::kStageCloseWaitMs);
    EXPECT_EQ(stageRecvOn(a.end), "close");   // and no unpark
    EXPECT_EQ(services.cancels, 1);
    EXPECT_EQ(services.answers.back(), "2:error:the session closes everything");
    services.endChild(a.game, SIGTERM);
    services.endChild(a.stage, SIGTERM);
    EXPECT_FALSE(isDir(cg("/launch-1")));
    EXPECT_FALSE(host->launchOpen());
}

// The kernel's OOM killer takes a parked app first. When it does between the request and Nano's exit, the
// app the user asked for starts anew once the old copy has gone; Nano does not come back in its place.
TEST_F(KeepRunningTest, AResumeWhoseGameDiesBeforeNanoGoesStartsTheAppAnew) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    const int ended = services.ended;
    const size_t spawned = services.spawnedPids.size();
    EXPECT_EQ(send("2:launch"), "");
    services.endChild(a.game, SIGKILL);
    EXPECT_EQ(stageRecvOn(a.end), "exited " + std::to_string(a.game) + " signal 9");
    host->launchReady();
    EXPECT_EQ(services.spawnedPids.size(), spawned);   // the old stage is not gone yet
    services.reportKilled(a.stage);
    EXPECT_FALSE(isDir(cg("/launch-1")));
    ASSERT_EQ(services.spawnedPids.size(), spawned + 1);
    EXPECT_TRUE(isDir(cg("/launch-2")));
    EXPECT_EQ(services.answers.back(), "2:ok");
    EXPECT_EQ(services.ended, ended);
    EXPECT_EQ(parkedJson().size(), 0u);
}

TEST_F(KeepRunningTest, AResumeWhoseStageDiesBeforeNanoGoesStartsTheAppAnew) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    const int ended = services.ended;
    const size_t spawned = services.spawnedPids.size();
    EXPECT_EQ(send("2:launch"), "");
    services.endChild(a.stage, SIGKILL);
    host->launchReady();
    EXPECT_EQ(services.spawnedPids.size(), spawned);   // the frozen game goes first
    services.reportKilled(a.game);
    ASSERT_EQ(services.spawnedPids.size(), spawned + 1);
    EXPECT_EQ(services.answers.back(), "2:ok");
    EXPECT_EQ(services.ended, ended);
}

TEST_F(KeepRunningTest, AResumeOfACopyThatHasWhollyGoneStartsTheAppAtOnce) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    const size_t spawned = services.spawnedPids.size();
    EXPECT_EQ(send("2:launch"), "");
    services.endChild(a.game, SIGKILL);
    services.endChild(a.stage, SIGTERM);
    host->launchReady();
    EXPECT_FALSE(isDir(cg("/launch-1")));
    EXPECT_EQ(services.spawnedPids.size(), spawned + 1);
    EXPECT_EQ(services.answers.back(), "2:ok");
}

// The same, and the device goes off before Nano has gone: the dead copy is not listed as parked again.
TEST_F(KeepRunningTest, ACopyThatDiesBeforeAPowerOffIsNotListedAgain) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    EXPECT_EQ(send("2:launch"), "");
    services.endChild(a.game, SIGKILL);
    host->closeGame(false);
    EXPECT_EQ(services.answers.back(), "2:error:the session closes everything");
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "");
    services.reportKilled(a.stage);
    EXPECT_EQ(parkedJson().size(), 0u);
    EXPECT_FALSE(isDir(cg("/launch-1")));
}

// A parked game that has died is not brought back while its stage goes: its launch waits, then starts anew.
TEST_F(KeepRunningTest, AParkedGameThatHasDiedIsNotBroughtBack) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    services.endChild(a.game, SIGKILL);
    EXPECT_EQ(stageRecvOn(a.end), "exited " + std::to_string(a.game) + " signal 9");
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "");
    ASSERT_EQ(parkedJson().size(), 1u);
    EXPECT_TRUE(parkedJson()[0]["closing"].asBool());
    const size_t spawned = services.spawnedPids.size();
    EXPECT_EQ(send("2:launch"), "");
    host->launchReady();
    EXPECT_EQ(services.spawnedPids.size(), spawned);
    services.endChild(a.stage, SIGTERM);
    EXPECT_EQ(services.spawnedPids.size(), spawned + 1);
    EXPECT_EQ(services.answers.back(), "2:ok");
}

TEST_F(KeepRunningTest, AParkedLaunchWhoseStageEndsIsReaped) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    services.endChild(a.stage, SIGTERM);   // the stage died: its frozen game goes with it
    EXPECT_TRUE(services.logged("parked launch 1 (ppsspp) is ended: its stage ended"));
    services.reportKilled(a.game);
    EXPECT_FALSE(isDir(cg("/launch-1")));
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "");
    EXPECT_EQ(services.ended, 1);   // only the park's own return of Nano
    // Its app starts again from the beginning: launch.json, whatever Nano last read of the parked list.
    const Run b = run("3");
    ASSERT_GT(b.game, 0);
    EXPECT_NE(b.stage, a.stage);
    EXPECT_TRUE(isDir(cg("/launch-2/game")));
    services.endChild(b.game, SIGTERM);
    stageRecvOn(b.end);
    services.endChild(b.stage, SIGTERM);
}

TEST_F(KeepRunningTest, AParkedLaunchKeepsItsProgram) {
    ProgramsFake::State p;
    startKeep(std::unique_ptr<Module>(new ProgramsFake(&p)));
    const Run a = run("1");
    ASSERT_GT(a.game, 0);
    parkIt(a);
    EXPECT_EQ(p.kernel.open.size(), 1u);
    EXPECT_EQ(p.calls.find("done"), std::string::npos) << p.calls;
    services.endChild(a.stage, SIGTERM);
    services.reportKilled(a.game);
    EXPECT_TRUE(p.kernel.nothingLeft());
    EXPECT_NE(p.calls.find("done"), std::string::npos) << p.calls;
}

// The stage's `parked` can be read only as its exit is handled (both come from one epoll_wait in no set
// order): nothing is left to thaw the game, so the launch ends and is not listed as parked.
TEST_F(KeepRunningTest, AStageThatDiesAsItParksEndsTheLaunch) {
    startKeep();
    const Run a = run("1");
    ASSERT_TRUE(stageSendOn(a.end, "parked"));   // sent, not read yet
    services.endChild(a.stage, SIGKILL);
    EXPECT_TRUE(services.logged("launch 1 cannot stay behind the home: its stage has ended"));
    EXPECT_FALSE(services.logged("parked behind the home"));
    EXPECT_TRUE(services.logged("the stage ended"));
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "");
    services.reportKilled(a.game);
    EXPECT_FALSE(isDir(cg("/launch-1")));
    EXPECT_FALSE(kms.master);
    EXPECT_TRUE(kms.leases.empty());
    EXPECT_EQ(services.ended, 1);   // Nano comes back, once
    // Nothing of it is in the next launch's way.
    const Run b = run("2");
    ASSERT_GT(b.game, 0);
    services.endChild(b.game, SIGTERM);
    stageRecvOn(b.end);
    services.endChild(b.stage, SIGTERM);
    EXPECT_EQ(services.ended, 2);
}

// The same during a switch: the launch that waited for the park starts at the end, and stays.
TEST_F(KeepRunningTest, AStageThatDiesAsItParksForASwitchStartsTheNextLaunch) {
    startKeep();
    const Run a = run("1");
    writeAt(services.root() + "/run/thimsy/launch.json", kRetroarchLaunch);
    EXPECT_EQ(send("2:next:park"), "ok");
    const size_t spawned = services.spawnedPids.size();
    ASSERT_TRUE(stageSendOn(a.end, "parked"));
    services.endChild(a.stage, SIGKILL);
    services.reportKilled(a.game);
    EXPECT_FALSE(isDir(cg("/launch-1")));
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "");
    EXPECT_EQ(services.ended, 0);   // Nano stays down
    ASSERT_EQ(services.spawnedPids.size(), spawned + 1);
    EXPECT_EQ(kill(services.spawnedPids[spawned], 0), 0);
    EXPECT_TRUE(isDir(cg("/launch-2")));
    EXPECT_EQ(key("sys.thimsy.stage.pid"), std::to_string(services.spawnedPids[spawned]));
}

// An app evicted since Nano last read the parked list starts from the beginning: the choice is made on
// the list as it is at the request.
TEST_F(KeepRunningTest, AnAppEvictedBeforeItsLaunchStartsAgain) {
    writeAt(services.root() + "/proc/pressure/memory", "");
    startKeep();
    const Run a = run("1");
    parkIt(a);
    ASSERT_EQ(services.priorityFds.size(), 1u);
    host->fdReady(*services.priorityFds.begin());
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "");
    services.reportKilled(a.game);
    services.reportKilled(a.stage);
    const Run b = run("2");   // a new stage and game
    EXPECT_GT(b.game, 0);
    EXPECT_EQ(services.answers.back(), "2:ok");
}

// A parked browser: a page (Internet Search, Default Browser) closes it by its ladder, which keeps its
// tabs, and the new launch opens the page; its own start from Applications brings it back.
TEST_F(KeepRunningTest, APageReplacesAParkedBrowserAndItsPlainStartBringsItBack) {
    const std::string plain = R"({"version": 1, "definition": "cog", "kind": "app", "argv": ["/usr/libexec/thimsy/cog-start"],
        "package": "emu:cog", "browser": "1"})";
    const std::string page = R"({"version": 1, "definition": "cog", "kind": "app",
        "argv": ["/usr/libexec/thimsy/cog-start", "https://example.org/"], "package": "emu:cog", "browser": "1",
        "url": "https://example.org/"})";
    const std::string launchJson = services.root() + "/run/thimsy/launch.json";
    writeAt(services.root() + "/usr/share/thimsy/emulators/cog.json", R"({"id": "cog", "kind": "app", "browser": true})");
    services.store().set("persist.gammaos.nano.background_pkgs", "emu:cog");
    writeAt(launchJson, page);
    startKeep();
    const Run a = run("1");
    parkIt(a);
    ASSERT_EQ(key("sys.thimsy.launch.parked"), "1:emu:cog");
    writeAt(launchJson, plain);
    EXPECT_EQ(send("2:launch"), "");
    host->launchReady();
    EXPECT_EQ(stageRecvOn(a.end), "unpark");
    ASSERT_TRUE(stageSendOn(a.end, "unparked"));
    host->fdReady(a.chan);
    parkIt(a);
    ASSERT_EQ(key("sys.thimsy.launch.parked"), "1:emu:cog");
    // The page it was started on: the user may be on another by now, so it is opened.
    writeAt(launchJson, page);
    const size_t spawned = services.spawnedPids.size();
    EXPECT_EQ(send("3:launch"), "");
    EXPECT_EQ(stageRecvOn(a.end), "close");
    host->launchReady();
    services.endChild(a.game, SIGTERM);
    stageRecvOn(a.end);
    services.endChild(a.stage, SIGTERM);
    ASSERT_EQ(services.spawnedPids.size(), spawned + 1);
    EXPECT_EQ(services.answers.back(), "3:ok");
}

// padd's Browser Mode turned its cursor on or off: gammapad's toast, as Nano's banner, while the browser is
// in front and at no other time.
TEST_F(KeepRunningTest, TheBrowsersCursorModeIsSaidInABanner) {
    writeAt(services.root() + "/usr/share/thimsy/emulators/cog.json", R"({"id": "cog", "kind": "app", "browser": true})");
    writeAt(services.root() + "/run/thimsy/launch.json", R"({"version": 1, "definition": "cog", "kind": "app",
        "argv": ["/c"], "package": "emu:cog", "browser": "1"})");
    startKeep();
    EXPECT_EQ(send("browser-cursor:on"), "error:no browser runs");
    const Run a = run("1");
    EXPECT_EQ(send("browser-cursor:on"), "ok");
    const std::string toast = services.root() + "/storage/.config/thimsy/data/system/nano_prompt/toast.json";
    json::Value v;
    ASSERT_TRUE(json::parse(readAt(toast), &v));
    EXPECT_EQ(v["kind"].asString(), "toast");
    EXPECT_EQ(v["text"].asString(), "Cursor mode ON");
    EXPECT_EQ(key("sys.gammaos.prompt.toast"), "1");
    EXPECT_EQ(send("browser-cursor:off"), "ok");
    ASSERT_TRUE(json::parse(readAt(toast), &v));
    EXPECT_EQ(v["text"].asString(), "Cursor mode OFF");
    EXPECT_EQ(key("sys.gammaos.prompt.toast"), "2");
    EXPECT_EQ(send("browser-cursor"), "error:browser-cursor takes on or off");
    services.endChild(a.game, SIGTERM);
    stageRecvOn(a.end);
    services.endChild(a.stage, SIGTERM);
}

// D-pad Acts As chosen over a game or app (CU-DPAD-AXIS): a notice each time, the same mode twice too.
TEST_F(KeepRunningTest, DpadDirectionIsSaidInANotice) {
    writeAt(services.root() + "/run/thimsy/launch.json", kPpssppLaunch);
    startKeep();
    const std::string toast = services.root() + "/storage/.config/thimsy/data/system/nano_prompt/toast.json";
    const auto say = [&](const char* v) {
        services.store().set("sys.gammaos.gamepad.dpad_axis_said", v);
        host->keyChanged("sys.gammaos.gamepad.dpad_axis_said");
    };
    say("1;left");   // nothing runs
    EXPECT_EQ(readAt(toast), "");
    const Run a = run("1");
    say("2;both");
    json::Value v;
    ASSERT_TRUE(json::parse(readAt(toast), &v));
    EXPECT_EQ(v["kind"].asString(), "notice");
    EXPECT_EQ(v["key"].asString(), "dpad_axis");
    EXPECT_EQ(v["arg"].asString(), "both");
    say("3;dpad");
    ASSERT_TRUE(json::parse(readAt(toast), &v));
    EXPECT_EQ(v["arg"].asString(), "dpad");
    say("4;nonsense");
    ASSERT_TRUE(json::parse(readAt(toast), &v));
    EXPECT_EQ(v["arg"].asString(), "dpad");
    services.endChild(a.game, SIGTERM);
    stageRecvOn(a.end);
    services.endChild(a.stage, SIGTERM);
}

// The browser controls' hint on a device that lacks a stick (CU-BROWSER-PADS): a notice over the browser with the
// layout, and at no other time.
TEST_F(KeepRunningTest, TheBrowserLayoutsHintIsSaidInANotice) {
    writeAt(services.root() + "/usr/share/thimsy/emulators/cog.json", R"({"id": "cog", "kind": "app", "browser": true})");
    writeAt(services.root() + "/run/thimsy/launch.json", R"({"version": 1, "definition": "cog", "kind": "app",
        "argv": ["/c"], "package": "emu:cog", "browser": "1"})");
    startKeep();
    const std::string toast = services.root() + "/storage/.config/thimsy/data/system/nano_prompt/toast.json";
    const auto say = [&](const char* v) {
        services.store().set("sys.gammaos.gamepad.browser_layout_said", v);
        host->keyChanged("sys.gammaos.gamepad.browser_layout_said");
    };
    const char* const shown = "persist.gammaos.gamepad.browser_layout_hint";
    say("none");   // nothing runs
    EXPECT_EQ(readAt(toast), "");
    const Run a = run("1");
    say("two");   // no hint for it
    EXPECT_EQ(readAt(toast), "");
    EXPECT_EQ(services.store().get(shown), "");   // so it is still to come
    say("none");
    EXPECT_EQ(services.store().get(shown), "1");
    json::Value v;
    ASSERT_TRUE(json::parse(readAt(toast), &v));
    EXPECT_EQ(v["kind"].asString(), "notice");
    EXPECT_EQ(v["key"].asString(), "browser_layout");
    EXPECT_EQ(v["arg"].asString(), "none");
    say("left");
    ASSERT_TRUE(json::parse(readAt(toast), &v));
    EXPECT_EQ(v["arg"].asString(), "left");
    services.endChild(a.game, SIGTERM);
    stageRecvOn(a.end);
    services.endChild(a.stage, SIGTERM);
}

// Mouse Mode turned on or off over any game or app: a notice, which Nano words in the user's language.
TEST_F(KeepRunningTest, MouseModeIsSaidInANotice) {
    writeAt(services.root() + "/run/thimsy/launch.json", kPpssppLaunch);
    startKeep();
    const std::string toast = services.root() + "/storage/.config/thimsy/data/system/nano_prompt/toast.json";
    const auto say = [&](const char* v) {
        services.store().set("sys.thimsy.padd.mouse_mode", v);
        host->keyChanged("sys.thimsy.padd.mouse_mode");
    };
    say("on");   // nothing runs
    EXPECT_EQ(readAt(toast), "");
    say("");
    const Run a = run("1");
    say("on");
    json::Value v;
    ASSERT_TRUE(json::parse(readAt(toast), &v));
    EXPECT_EQ(v["kind"].asString(), "notice");
    EXPECT_EQ(v["key"].asString(), "mouse_mode");
    EXPECT_EQ(v["arg"].asString(), "on");
    say("off");
    ASSERT_TRUE(json::parse(readAt(toast), &v));
    EXPECT_EQ(v["arg"].asString(), "off");
    say("");   // a change without a word
    ASSERT_TRUE(json::parse(readAt(toast), &v));
    EXPECT_EQ(v["arg"].asString(), "off");
    services.endChild(a.game, SIGTERM);
    stageRecvOn(a.end);
    services.endChild(a.stage, SIGTERM);
}

// A page that follows a kept game (next:park), with the browser parked: the same rule.
TEST_F(KeepRunningTest, APageThatFollowsAGameReplacesTheParkedBrowserToo) {
    const std::string launchJson = services.root() + "/run/thimsy/launch.json";
    writeAt(services.root() + "/usr/share/thimsy/emulators/cog.json", R"({"id": "cog", "kind": "app", "browser": true})");
    services.store().set("persist.gammaos.nano.background_pkgs", "emu:cog,org.ppsspp.ppsspp");
    writeAt(launchJson, R"({"version": 1, "definition": "cog", "kind": "app", "argv": ["/c"], "package": "emu:cog",
                            "browser": "1"})");
    startKeep();
    const Run a = run("1");
    parkIt(a);
    writeAt(launchJson, kPpssppLaunch);
    const Run b = run("2");
    writeAt(launchJson, R"({"version": 1, "definition": "cog", "kind": "app", "argv": ["/c", "https://example.org/"],
                            "package": "emu:cog", "browser": "1", "url": "https://example.org/"})");
    EXPECT_EQ(send("3:next:park"), "ok");
    const size_t spawned = services.spawnedPids.size();
    parkIt(b);
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "2:org.ppsspp.ppsspp");   // the browser is closing
    EXPECT_EQ(stageRecvOn(a.end), "close");
    services.endChild(a.game, SIGTERM);
    stageRecvOn(a.end);
    services.endChild(a.stage, SIGTERM);
    EXPECT_EQ(services.spawnedPids.size(), spawned + 1);
}

// Section 6: memory pressure ends the oldest parked launch, one a second at most.
TEST_F(KeepRunningTest, MemoryPressureEvictsTheOldestFirst) {
    writeAt(services.root() + "/proc/pressure/memory", "");
    startKeep();
    const Run a = run("1");
    const std::set<int> beforePark = services.watched;
    parkIt(a);
    int psi = -1;
    for (int fd : services.watched) {
        if (!beforePark.count(fd)) psi = fd;
    }
    ASSERT_GE(psi, 0);   // the PSI trigger, registered while a launch is parked
    // Its events alone: the kernel's poll of a trigger always says readable, which would end each app as
    // soon as it is parked. The stage's channel is watched for what it sends.
    EXPECT_EQ(services.priorityFds.size(), 1u);
    EXPECT_EQ(services.priorityFds.count(psi), 1u);
    EXPECT_EQ(services.priorityFds.count(a.chan), 0u);
    host->tick();
    EXPECT_FALSE(services.logged("is evicted"));   // parked, with no pressure event: it stays
    EXPECT_EQ(readAt(services.root() + "/proc/pressure/memory"), std::string(launch::kPsiTrigger) + '\0');
    writeAt(services.root() + "/usr/share/thimsy/emulators/flycast.json", R"({"id": "flycast", "kind": "standalone"})");
    writeAt(services.root() + "/run/thimsy/launch.json",
            R"({"version": 1, "definition": "flycast", "kind": "standalone", "argv": ["/usr/bin/flycast", "/r/c.chd"],
                "package": "com.flycast.emulator", "rom": "/r/c.chd"})");
    const Run b = run("2");
    parkIt(b);
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "1:org.ppsspp.ppsspp,2:com.flycast.emulator");
    const int ended = services.ended;
    host->fdReady(psi);
    EXPECT_TRUE(services.logged("parked launch 1 (ppsspp) is ended: memory pressure (PSI): the oldest parked launch is evicted"));
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "2:com.flycast.emulator");
    host->fdReady(psi);   // within a second: nothing more
    EXPECT_FALSE(services.logged("parked launch 2 (flycast) is ended"));
    services.reportKilled(a.game);
    services.reportKilled(a.stage);
    EXPECT_FALSE(isDir(cg("/launch-1")));
    EXPECT_EQ(services.ended, ended);   // Nano runs: not started again
    services.clock += launch::kEvictGapMs;
    host->fdReady(psi);
    EXPECT_TRUE(services.logged("parked launch 2 (flycast) is ended"));
    services.reportKilled(b.game);
    services.reportKilled(b.stage);
    EXPECT_EQ(parkedJson().size(), 0u);
    EXPECT_EQ(services.watched.count(psi), 0u);   // nothing parked: no watch
}

TEST_F(KeepRunningTest, WithoutPsiMemAvailableIsPolled) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    EXPECT_TRUE(services.logged("MemAvailable is read once a second"));
    services.clock += launch::kMemPollMs;
    host->tick();
    EXPECT_FALSE(services.logged("is ended"));   // 900000 kB available
    meminfo("MemTotal:        1913408 kB\nMemAvailable:      65536 kB\n");
    services.clock += launch::kMemPollMs;
    host->tick();
    EXPECT_TRUE(services.logged("parked launch 1 (ppsspp) is ended: MemAvailable 65536 kB"));
    services.reportKilled(a.game);
    services.reportKilled(a.stage);
    EXPECT_FALSE(isDir(cg("/launch-1")));
}

// Section 5, Q4: the same package with another game closes the parked launch by its ladder, waits for
// it to end, then starts launch.json; Nano stays down meanwhile.
TEST_F(KeepRunningTest, AReplaceRunsTheLadderToItsEndThenLaunches) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    writeAt(services.root() + "/run/thimsy/launch.json", "{");   // a bad one leaves the parked app alone
    EXPECT_EQ(send("4:launch").compare(0, 6, "error:"), 0);
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "1:org.ppsspp.ppsspp");
    writeAt(services.root() + "/run/thimsy/launch.json", kOtherGame);
    const size_t spawned = services.spawnedPids.size();
    EXPECT_EQ(send("5:launch"), "");
    EXPECT_EQ(stageRecvOn(a.end), "close");   // its ladder thaws it and lets it save
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "");
    host->launchReady();
    EXPECT_EQ(services.spawnedPids.size(), spawned);   // waits for the parked launch to end
    EXPECT_TRUE(services.logged("waits for parked launch 1 to end"));
    services.endChild(a.game, SIGTERM);
    stageRecvOn(a.end);
    services.endChild(a.stage, SIGTERM);
    EXPECT_FALSE(isDir(cg("/launch-1")));
    ASSERT_EQ(services.spawnedPids.size(), spawned + 1);   // the new launch's stage
    EXPECT_EQ(services.answers.back(), "5:ok");
    EXPECT_TRUE(isDir(cg("/launch-2")));
}

// Nano closes the parked copy before it writes the next game's settings (CU-SEEDLESS-LINUX-9): the ladder
// runs while Nano is up, parked.json names the launch as closing until it has ended, and then it is gone.
TEST_F(KeepRunningTest, ACloseForALaunchIsListedUntilItsEnd) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    EXPECT_EQ(send("4:launch:close:9"), "error:no parked launch 9");
    EXPECT_EQ(send("4:launch:close:1"), "ok");
    EXPECT_EQ(stageRecvOn(a.end), "close");
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "");   // never resumed or replaced again
    json::Value v = parkedJson();
    ASSERT_EQ(v.size(), 1u);
    EXPECT_EQ(v[0]["n"].asInt(), 1);
    EXPECT_EQ(v[0]["package"].asString(), "org.ppsspp.ppsspp");
    EXPECT_TRUE(v[0]["closing"].asBool());
    EXPECT_EQ(send("5:launch:close:1"), "error:no parked launch 1");   // asked once
    services.endChild(a.game, SIGTERM);
    stageRecvOn(a.end);
    EXPECT_EQ(parkedJson().size(), 1u);   // its stage is still there
    services.endChild(a.stage, SIGTERM);
    EXPECT_EQ(parkedJson().size(), 0u);
    EXPECT_EQ(services.ended, 1);   // Nano ran on: only the park brought it back
    writeAt(services.root() + "/run/thimsy/launch.json", kOtherGame);
    const size_t spawned = services.spawnedPids.size();
    EXPECT_EQ(send("6:launch"), "");
    host->launchReady();
    EXPECT_EQ(services.spawnedPids.size(), spawned + 1);
}

// A launch of an app whose parked copy still closes (Nano waited no longer, or something else closed it)
// starts at its end; another app's launch does not wait.
TEST_F(KeepRunningTest, ALaunchOfAnAppThatStillClosesWaitsForItsEnd) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    EXPECT_EQ(send("4:launch:close:1"), "ok");
    writeAt(services.root() + "/run/thimsy/launch.json", kOtherGame);
    const size_t spawned = services.spawnedPids.size();
    EXPECT_EQ(send("5:launch"), "");
    host->launchReady();
    EXPECT_EQ(services.spawnedPids.size(), spawned);
    services.endChild(a.game, SIGTERM);
    stageRecvOn(a.end);
    services.endChild(a.stage, SIGTERM);
    EXPECT_EQ(services.spawnedPids.size(), spawned + 1);
    EXPECT_EQ(services.answers.back(), "5:ok");
}

TEST_F(KeepRunningTest, AnotherAppsLaunchDoesNotWaitForOneThatCloses) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    EXPECT_EQ(send("4:launch:close:1"), "ok");
    writeAt(services.root() + "/run/thimsy/launch.json", kRetroarchLaunch);
    const size_t spawned = services.spawnedPids.size();
    EXPECT_EQ(send("5:launch"), "");
    host->launchReady();
    EXPECT_EQ(services.spawnedPids.size(), spawned + 1);
}

// And one that never ends is killed at the replace's limit, with the launch going on.
TEST_F(KeepRunningTest, ALaunchThatWaitsForAHungCloseGoesOnAtTheLimit) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    EXPECT_EQ(send("4:launch:close:1"), "ok");
    writeAt(services.root() + "/run/thimsy/launch.json", kOtherGame);
    const size_t spawned = services.spawnedPids.size();
    EXPECT_EQ(send("5:launch"), "");
    host->launchReady();
    services.clock += launch::kReplaceWaitMs;
    host->tick();
    EXPECT_TRUE(services.logged("its ladder did not end within 10 s for a replace"));
    EXPECT_EQ(services.spawnedPids.size(), spawned + 1);
    services.reportKilled(a.game);
    services.reportKilled(a.stage);
}

// The overlay's switch over another app: the launch that waited for that app's end waits for the closing
// copy too.
TEST_F(KeepRunningTest, ASwitchToAnAppThatStillClosesWaitsForItsEnd) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    writeAt(services.root() + "/run/thimsy/launch.json", kRetroarchLaunch);
    const Run b = run("2");
    ASSERT_GT(b.game, 0);
    EXPECT_EQ(send("4:launch:close:1"), "ok");   // over a running game too
    writeAt(services.root() + "/run/thimsy/launch.json", kOtherGame);
    EXPECT_EQ(send("5:next:park"), "ok");
    const size_t spawned = services.spawnedPids.size();
    const int ended = services.ended;
    services.endChild(b.game, SIGTERM);
    stageRecvOn(b.end);
    services.endChild(b.stage, SIGTERM);
    EXPECT_EQ(services.spawnedPids.size(), spawned);
    services.endChild(a.game, SIGTERM);
    services.endChild(a.stage, SIGTERM);
    EXPECT_EQ(services.spawnedPids.size(), spawned + 1);
    EXPECT_EQ(services.ended, ended);   // Nano stayed down
}

// Between two games the same: no second copy beside the one that closes; the launch in front ends first.
TEST_F(KeepRunningTest, ANextGameInAnAppThatStillClosesWaitsForItsEnd) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    writeAt(services.root() + "/run/thimsy/launch.json", kRetroarchLaunch);
    const Run b = run("2");
    ASSERT_GT(b.game, 0);
    services.endChild(b.game, SIGTERM);
    EXPECT_EQ(stageRecvOn(b.end), "exited " + std::to_string(b.game) + " signal 15");
    ASSERT_TRUE(stageSendOn(b.end, "between"));
    host->fdReady(b.chan);
    EXPECT_EQ(send("4:launch:close:1"), "ok");
    writeAt(services.root() + "/run/thimsy/launch.json", kOtherGame);
    EXPECT_EQ(send("5:next"), "");
    EXPECT_EQ(services.answers.back(), "5:ok");
    EXPECT_EQ(stageRecvOn(b.end), "close");
    const size_t spawned = services.spawnedPids.size();
    services.endChild(b.stage, SIGTERM);
    EXPECT_EQ(services.spawnedPids.size(), spawned);
    services.endChild(a.game, SIGTERM);
    services.endChild(a.stage, SIGTERM);
    EXPECT_EQ(services.spawnedPids.size(), spawned + 1);
}

// The two halves of Keep Running's rule together (CU-BATCH-NEXT1-1): Nano has the old copy closed
// (`launch:close:<n>`), and each `launch` is decided on the list as it is then.

// The copy asked to close is not brought back, though the launch that follows names its own content: it is
// ending, and the app starts anew once it has.
TEST_F(KeepRunningTest, ACopyAskedToCloseIsNotBroughtBack) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    EXPECT_EQ(send("4:launch:close:1"), "ok");
    EXPECT_EQ(stageRecvOn(a.end), "close");
    const size_t spawned = services.spawnedPids.size();
    EXPECT_EQ(send("5:launch"), "");   // launch.json is still the parked game's
    host->launchReady();
    EXPECT_EQ(services.spawnedPids.size(), spawned);
    services.endChild(a.game, SIGTERM);
    EXPECT_EQ(stageRecvOn(a.end), "exited " + std::to_string(a.game) + " signal 15");   // and no unpark
    services.endChild(a.stage, SIGTERM);
    ASSERT_EQ(services.spawnedPids.size(), spawned + 1);
    EXPECT_TRUE(isDir(cg("/launch-2")));
    EXPECT_EQ(services.answers.back(), "5:ok");
}

// One that memory pressure ended just before its launch, whose processes have not gone yet: the launch is
// not lost, and does not run beside them.
TEST_F(KeepRunningTest, ALaunchOfAnAppBeingEvictedWaitsForItsEnd) {
    writeAt(services.root() + "/proc/pressure/memory", "");
    startKeep();
    const Run a = run("1");
    parkIt(a);
    ASSERT_EQ(services.priorityFds.size(), 1u);
    host->fdReady(*services.priorityFds.begin());
    ASSERT_EQ(parkedJson().size(), 1u);
    EXPECT_TRUE(parkedJson()[0]["closing"].asBool());   // to Nano its program still runs
    EXPECT_EQ(send("2:launch:close:1"), "error:no parked launch 1");
    const size_t spawned = services.spawnedPids.size();
    EXPECT_EQ(send("3:launch"), "");
    host->launchReady();
    EXPECT_EQ(services.spawnedPids.size(), spawned);
    services.reportKilled(a.game);
    services.reportKilled(a.stage);
    EXPECT_EQ(services.spawnedPids.size(), spawned + 1);
    EXPECT_EQ(services.answers.back(), "3:ok");
}

// The stage dies as it closes the copy: nothing would thaw the game, so it is killed; Nano sees it listed
// until it has gone, and the launch that waits starts then.
TEST_F(KeepRunningTest, AStageThatDiesAsItClosesTheCopyLeavesNoneBehind) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    EXPECT_EQ(send("4:launch:close:1"), "ok");
    services.endChild(a.stage, SIGKILL);
    EXPECT_TRUE(services.logged("parked launch 1 (ppsspp) is ended: its stage ended"));
    ASSERT_EQ(parkedJson().size(), 1u);
    EXPECT_TRUE(parkedJson()[0]["closing"].asBool());
    writeAt(services.root() + "/run/thimsy/launch.json", kOtherGame);
    const size_t spawned = services.spawnedPids.size();
    EXPECT_EQ(send("5:launch"), "");
    host->launchReady();
    EXPECT_EQ(services.spawnedPids.size(), spawned);
    services.reportKilled(a.game);
    EXPECT_EQ(parkedJson().size(), 0u);
    EXPECT_EQ(services.spawnedPids.size(), spawned + 1);
    EXPECT_EQ(services.answers.back(), "5:ok");
}

// A switch whose front app dies as it parks, to an app whose old copy still closes: the front app's end
// starts the launch, which waits for the copy, and Nano stays down.
TEST_F(KeepRunningTest, AStageThatDiesAsItParksForAnAppThatStillClosesKeepsTheLaunch) {
    writeAt(services.root() + "/usr/share/thimsy/emulators/flycast.json", R"({"id": "flycast", "kind": "standalone"})");
    startKeep();
    const Run a = run("1");
    parkIt(a);
    const int ended = services.ended;
    writeAt(services.root() + "/run/thimsy/launch.json",
            R"({"version": 1, "definition": "flycast", "kind": "standalone", "argv": ["/usr/bin/flycast", "/r/c.chd"],
                "package": "com.flycast.emulator", "rom": "/r/c.chd"})");
    const Run b = run("2");
    ASSERT_GT(b.game, 0);
    EXPECT_EQ(send("3:launch:close:1"), "ok");
    writeAt(services.root() + "/run/thimsy/launch.json", kOtherGame);
    EXPECT_EQ(send("4:next:park"), "ok");
    const size_t spawned = services.spawnedPids.size();
    ASSERT_TRUE(stageSendOn(b.end, "parked"));
    services.endChild(b.stage, SIGKILL);
    services.reportKilled(b.game);
    EXPECT_FALSE(isDir(cg("/launch-2")));
    EXPECT_EQ(services.spawnedPids.size(), spawned);
    services.endChild(a.game, SIGTERM);
    services.endChild(a.stage, SIGTERM);
    EXPECT_EQ(services.spawnedPids.size(), spawned + 1);
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "");
    EXPECT_EQ(services.ended, ended);
}

// Parity item 4 over a kept app: the overlay hands the next launch in (`next:park`), then has the stage
// park the app; the next one starts at the park, Nano staying down. Back over the second app, a launch
// of the parked one (`next` between games) ends the second and brings the first back.
TEST_F(KeepRunningTest, ASwitchFromAKeptAppParksItAndASwitchToItBringsItBack) {
    startKeep();
    const Run a = run("1");
    writeAt(services.root() + "/run/thimsy/launch.json", kRetroarchLaunch);
    EXPECT_EQ(send("2:next:park"), "ok");
    const size_t spawned = services.spawnedPids.size();
    services.store().set("sys.gammaos.nano.killing", "1");
    parkIt(a);
    EXPECT_EQ(services.ended, 0);   // Nano stays down
    EXPECT_EQ(key("sys.gammaos.nano.killing"), "0");
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "1:org.ppsspp.ppsspp");
    ASSERT_EQ(services.spawnedPids.size(), spawned + 1);   // the next launch's stage
    EXPECT_TRUE(isDir(cg("/launch-1/game")));
    EXPECT_TRUE(isDir(cg("/launch-2")));
    EXPECT_EQ(key("sys.thimsy.game.definition"), "retroarch");

    // RetroArch's game runs, is closed for the switch, and the next pick is the parked app.
    const int end = gStageEnd;
    int chan = -1;
    for (int fd : services.watched) {
        if (fd != a.chan) chan = std::max(chan, fd);
    }
    int pipeFds[2];
    ASSERT_EQ(pipe(pipeFds), 0);
    ASSERT_TRUE(stageSendOn(end, "spawn stderr", pipeFds[1]));
    close(pipeFds[0]);
    close(pipeFds[1]);
    host->fdReady(chan);
    ASSERT_EQ(services.spawnedPids.size(), spawned + 2);
    const pid_t stage = services.spawnedPids[spawned], game = services.spawnedPids[spawned + 1];
    EXPECT_EQ(stageRecvOn(end), "spawned " + std::to_string(game));
    services.endChild(game, SIGTERM);
    EXPECT_EQ(stageRecvOn(end), "exited " + std::to_string(game) + " signal 15");
    ASSERT_TRUE(stageSendOn(end, "between"));
    host->fdReady(chan);
    writeAt(services.root() + "/run/thimsy/launch.json", kPpssppLaunch);
    EXPECT_EQ(send("3:next"), "");
    EXPECT_EQ(services.answers.back(), "3:ok");
    EXPECT_EQ(stageRecvOn(end), "close");   // no second copy of the app: this launch ends
    services.endChild(stage, SIGTERM);
    EXPECT_EQ(services.ended, 0);
    bool gotFd = false;
    EXPECT_EQ(stageRecvOn(a.end, &gotFd), "unpark");
    EXPECT_TRUE(gotFd);
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "");
    EXPECT_EQ(key("sys.thimsy.game.pid"), std::to_string(a.game));
    services.endChild(a.game, SIGTERM);
    stageRecvOn(a.end);
    services.endChild(a.stage, SIGTERM);
    EXPECT_EQ(services.ended, 1);   // now Nano
}

// ---- Keep Running and the TV: the game comes back on the screen Nano is on --------------------------

namespace {

const char kPpssppTv[] = R"({"version": 1, "definition": "ppsspp", "kind": "standalone",
  "argv": ["/usr/bin/ppsspp", "--fullscreen", "/r/a.iso"], "package": "org.ppsspp.ppsspp", "rom": "/r/a.iso",
  "output": "HDMI-A-1", "rotation": 0, "rotation_mode": "sdl", "sdl_program": "1"})";
const char kPpssppTurnedPanel[] = R"({"version": 1, "definition": "ppsspp", "kind": "standalone",
  "argv": ["/usr/bin/ppsspp", "--fullscreen", "/r/a.iso"], "package": "org.ppsspp.ppsspp", "rom": "/r/a.iso",
  "rotation": 270, "rotation_mode": "sdl", "sdl_program": "1"})";

// The connector of the last lease the fake card gave: its first object.
std::string lastLease(const thimsy::testing::FakeKms& kms) {
    std::string last;
    for (const std::string& c : kms.calls) {
        if (c.compare(0, 6, "lease ") == 0) last = c.substr(6, c.find(',') - 6);
    }
    return last;
}

}  // namespace

TEST(KeepRunning, AMovedLaunchsJsonNamesItsNewScreen) {
    launch::Spec s;
    std::string err;
    ASSERT_TRUE(launch::parseSpec(kPpssppTv, &s, &err)) << err;
    launch::moveSpec(&s, "");
    launch::Spec back;
    ASSERT_TRUE(launch::parseSpec(s.text, &back, &err)) << err;
    EXPECT_EQ(s.output, "");
    EXPECT_EQ(back.output, "");
    EXPECT_EQ(back.rotation, 0);   // as the program was started: a live turn counts from it
    EXPECT_EQ(back.extra.at("sdl_program"), "0");
    EXPECT_EQ(back.rom, "/r/a.iso");
    ASSERT_TRUE(launch::parseSpec(kPpssppLaunch, &s, &err)) << err;
    launch::moveSpec(&s, "HDMI-A-1");
    ASSERT_TRUE(launch::parseSpec(s.text, &back, &err)) << err;
    EXPECT_EQ(back.output, "HDMI-A-1");
    EXPECT_EQ(back.extra.count("sdl_program"), 0u);   // nothing it did not say
}

TEST(KeepRunning, TheBuiltInScreensConnectors) {
    for (const char* name : {"DSI-1", "eDP-1", "LVDS-1", "DPI-1"}) EXPECT_TRUE(launch::builtInConnector(name)) << name;
    for (const char* name : {"HDMI-A-1", "DP-1", "DSI", ""}) EXPECT_FALSE(launch::builtInConnector(name)) << name;
}

// The TV went while the game was parked: it comes back on the built-in screen, which the stage hears.
TEST_F(KeepRunningTest, AGameFromTheTvComesBackOnTheBuiltInScreen) {
    std::vector<std::string> screens;
    startKeep(std::unique_ptr<Module>(new ScreenWatcher(&screens)));
    const std::string launchJson = services.root() + "/run/thimsy/launch.json";
    writeAt(launchJson, kPpssppTv);
    const Run a = run("1");
    EXPECT_EQ(lastLease(kms), "172");
    parkIt(a);
    kms.conns[1].connected = false;
    EXPECT_EQ(kill(a.game, 0), 0);   // nothing closes it
    writeAt(launchJson, kPpssppTurnedPanel);
    EXPECT_EQ(send("2:launch"), "");
    host->launchReady();
    bool gotFd = false;
    EXPECT_EQ(stageRecvOn(a.end, &gotFd), "unpark - 270");
    EXPECT_EQ(screens, (std::vector<std::string>{"HDMI-A-1", ""}));   // where it comes back, not where it was
    EXPECT_TRUE(gotFd);
    EXPECT_EQ(lastLease(kms), "170");
    launch::Spec now;
    std::string err;
    ASSERT_TRUE(launch::parseSpec(readAt(launchJson), &now, &err)) << err;
    EXPECT_EQ(now.output, "");
    EXPECT_EQ(now.rotation, 0);
    // Parked and brought back again there, it has not moved.
    parkIt(a);
    writeAt(launchJson, kPpssppTurnedPanel);
    EXPECT_EQ(send("3:launch"), "");
    host->launchReady();
    EXPECT_EQ(stageRecvOn(a.end), "unpark");
    services.endChild(a.game, SIGTERM);
    services.endChild(a.stage, SIGTERM);
}

// The other way round: a TV plugged in while the game was parked, or before, with the game on the panel.
TEST_F(KeepRunningTest, AGameFromTheBuiltInScreenComesBackOnTheTv) {
    std::swap(kms.conns[0], kms.conns[1]);   // the card lists the TV first
    startKeep();
    const std::string launchJson = services.root() + "/run/thimsy/launch.json";
    const Run a = run("1");
    EXPECT_EQ(lastLease(kms), "170");   // though the TV is connected too
    parkIt(a);
    writeAt(launchJson, kPpssppTv);
    EXPECT_EQ(send("2:launch"), "");
    host->launchReady();
    EXPECT_EQ(stageRecvOn(a.end), "unpark HDMI-A-1 0");
    EXPECT_EQ(lastLease(kms), "172");
    services.endChild(a.game, SIGTERM);
    services.endChild(a.stage, SIGTERM);
}

// A switch from the Quick Menu to the parked game: no home in between, the same rule.
TEST_F(KeepRunningTest, ASwitchBackToAKeptGameUsesTheScreenOfTheSwitch) {
    startKeep();
    const std::string launchJson = services.root() + "/run/thimsy/launch.json";
    const Run a = run("1");
    parkIt(a);
    writeAt(services.root() + "/usr/share/thimsy/emulators/flycast.json", R"({"id": "flycast", "kind": "standalone"})");
    writeAt(launchJson, R"({"version": 1, "definition": "flycast", "kind": "standalone",
        "argv": ["/usr/bin/flycast", "/r/c.gdi"], "package": "com.flycast.emulator", "rom": "/r/c.gdi",
        "output": "HDMI-A-1"})");
    const Run b = run("2");
    writeAt(launchJson, kPpssppTv);
    EXPECT_EQ(send("3:next:park"), "ok");
    parkIt(b);
    EXPECT_EQ(stageRecvOn(a.end), "unpark HDMI-A-1 0");
    services.endChild(a.game, SIGTERM);
    services.endChild(a.stage, SIGTERM);
    services.endChild(b.game, SIGTERM);
    services.endChild(b.stage, SIGTERM);
}

// The TV goes between the request and the lease: the game is not put on a screen that is gone, nor closed.
TEST_F(KeepRunningTest, ATvThatGoesDuringTheResumeLeavesTheGameParked) {
    startKeep();
    const std::string launchJson = services.root() + "/run/thimsy/launch.json";
    const Run a = run("1");
    writeAt(cg("/launch-1/game/cgroup.procs"), std::to_string(a.game) + "\n");
    writeAt(oomPath(a.game), "0\n");
    parkIt(a);
    EXPECT_EQ(services.ended, 1);
    writeAt(launchJson, kPpssppTv);
    EXPECT_EQ(send("2:launch"), "");
    kms.conns[1].connected = false;
    host->launchReady();
    EXPECT_EQ(services.answers.back(), "2:error:HDMI-A-1 is not connected any more");
    EXPECT_EQ(services.ended, 2);   // Nano comes back
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "1:org.ppsspp.ppsspp");
    EXPECT_EQ(key("sys.thimsy.game.pid"), "");
    EXPECT_EQ(readAt(oomPath(a.game)), "900");
    EXPECT_FALSE(kms.master);
    EXPECT_TRUE(kms.leases.empty());
    // Asked again from the built-in screen, it comes back where it was.
    writeAt(launchJson, kPpssppLaunch);
    EXPECT_EQ(send("3:launch"), "");
    host->launchReady();
    EXPECT_EQ(stageRecvOn(a.end), "unpark");   // the first word its stage hears
    services.endChild(a.game, SIGTERM);
    services.endChild(a.stage, SIGTERM);
}

// The plane hook could not show the game on the other screen: its stage closed it (it saved) and ended with
// status 4. The home says so.
TEST_F(KeepRunningTest, AGameThatCannotMoveLeavesTheNotice) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    writeAt(services.root() + "/run/thimsy/launch.json", kPpssppTv);
    EXPECT_EQ(send("2:launch"), "");
    host->launchReady();
    EXPECT_EQ(stageRecvOn(a.end), "unpark HDMI-A-1 0");
    services.endChild(a.game, SIGTERM);
    services.endChildCode(a.stage, 4);
    EXPECT_EQ(services.ended, 2);
    EXPECT_NE(toast().find("\"key\":\"launch_failed\""), std::string::npos) << toast();
}

// The freeze failed: the overlay has the stage close the app, and the launch that waited starts at its
// end; a bad launch.json, or no game, drops nothing.
TEST_F(KeepRunningTest, ASwitchWhoseParkFailedStartsAtTheClose) {
    startKeep();
    EXPECT_EQ(send("1:next:park"), "error:no game runs");
    const Run a = run("1");
    const std::string running = readAt(services.root() + "/run/thimsy/launch.json");
    writeAt(services.root() + "/run/thimsy/launch.json", "{");
    EXPECT_EQ(send("2:next:park").compare(0, 6, "error:"), 0);
    // The kept app goes on, and launch.json is its own again (Nano reads its turn there).
    EXPECT_EQ(readAt(services.root() + "/run/thimsy/launch.json"), running);
    writeAt(services.root() + "/run/thimsy/launch.json", kRetroarchLaunch);
    EXPECT_EQ(send("3:next:park"), "ok");
    const size_t spawned = services.spawnedPids.size();
    services.endChild(a.game, SIGTERM);
    stageRecvOn(a.end);
    services.endChild(a.stage, SIGTERM);
    EXPECT_EQ(services.ended, 0);
    ASSERT_EQ(services.spawnedPids.size(), spawned + 1);
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "");
}

// Neither a park nor a close came: the launch that waited is dropped, and the game's end is an end.
TEST_F(KeepRunningTest, ASwitchWithNoParkIsDropped) {
    startKeep();
    const Run a = run("1");
    writeAt(services.root() + "/run/thimsy/launch.json", kRetroarchLaunch);
    EXPECT_EQ(send("2:next:park"), "ok");
    services.clock += launch::kThenWaitMs;
    host->tick();
    EXPECT_TRUE(services.logged("the launch waiting for it is dropped"));
    services.endChild(a.game, SIGTERM);
    stageRecvOn(a.end);
    services.endChild(a.stage, SIGTERM);
    EXPECT_EQ(services.ended, 1);
}

// The waits follow the closing launch's own grace: a parked app that asked 15 s is not killed at 10 s for a
// replace, a switch waits as long for its close, and a power-off waits for the longest ladder.
TEST_F(KeepRunningTest, TheWaitsFollowTheClosingLaunchsGrace) {
    const char* slow = R"({"version": 1, "definition": "ppsspp", "kind": "standalone", "argv": ["/usr/bin/ppsspp", "/r/a.iso"],
                "package": "org.ppsspp.ppsspp", "rom": "/r/a.iso", "close_grace_ms": 15000})";
    writeAt(services.root() + "/run/thimsy/launch.json", slow);
    startKeep();
    const Run a = run("1");
    // `next:park` with neither a park nor a close: dropped at the limit of the running launch, not before.
    writeAt(services.root() + "/run/thimsy/launch.json", kRetroarchLaunch);
    EXPECT_EQ(send("2:next:park"), "ok");
    services.clock += launch::kThenWaitMs;
    host->tick();
    EXPECT_FALSE(services.logged("the launch waiting for it is dropped"));
    services.clock += launch::closeLimitMs(15000) - launch::kThenWaitMs;
    host->tick();
    EXPECT_TRUE(services.logged("the launch waiting for it is dropped"));

    parkIt(a);
    writeAt(services.root() + "/run/thimsy/launch.json", kRetroarchLaunch);
    const Run b = run("3");   // the default grace: the parked app's is the longer one
    EXPECT_EQ(host->closeGame(false), launch::stageCloseWaitMs(15000));
    EXPECT_EQ(stageRecvOn(a.end), "close");
    EXPECT_EQ(stageRecvOn(b.end), "close");
    services.endChild(a.game, SIGTERM);
    services.endChild(a.stage, SIGTERM);
    services.endChild(b.game, SIGTERM);
    services.endChild(b.stage, SIGTERM);
}

TEST_F(KeepRunningTest, AReplaceOfASlowCloserIsNotCutAtTheDefaultsWait) {
    const char* slow = R"({"version": 1, "definition": "ppsspp", "kind": "standalone", "argv": ["/usr/bin/ppsspp", "/r/a.iso"],
                "package": "org.ppsspp.ppsspp", "rom": "/r/a.iso", "close_grace_ms": 15000})";
    writeAt(services.root() + "/run/thimsy/launch.json", slow);
    startKeep();
    const Run a = run("1");
    parkIt(a);
    const size_t spawned = services.spawnedPids.size();
    // The new launch's own grace is the default: the wait is the closing one's.
    writeAt(services.root() + "/run/thimsy/launch.json", kOtherGame);
    EXPECT_EQ(send("6:launch"), "");
    host->launchReady();
    services.clock += launch::kReplaceWaitMs;
    host->tick();
    EXPECT_FALSE(services.logged("its ladder did not end"));
    EXPECT_EQ(services.spawnedPids.size(), spawned);
    services.clock += launch::closeLimitMs(15000) - launch::kReplaceWaitMs;
    host->tick();
    EXPECT_TRUE(services.logged("its ladder did not end within 22 s for a replace"));
    EXPECT_EQ(services.spawnedPids.size(), spawned + 1);
    services.reportKilled(a.game);
    services.reportKilled(a.stage);
}

TEST_F(KeepRunningTest, AReplaceWhoseLadderHangsIsKilledAfterItsWait) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    const size_t spawned = services.spawnedPids.size();
    writeAt(services.root() + "/run/thimsy/launch.json", kOtherGame);
    EXPECT_EQ(send("6:launch"), "");
    host->launchReady();
    EXPECT_EQ(services.spawnedPids.size(), spawned);
    services.clock += launch::kReplaceWaitMs;
    host->tick();
    EXPECT_TRUE(services.logged("its ladder did not end within 10 s for a replace"));
    EXPECT_EQ(services.spawnedPids.size(), spawned + 1);   // the new launch goes on
    services.reportKilled(a.game);
    services.reportKilled(a.stage);
}

// ---- Keep Running: power-offs, refusals and exits in an awkward order -------------------------------

// Nothing in front, an app behind the home: a power-off lets it save as it closes, and waits for it.
TEST_F(KeepRunningTest, APowerOffWithOnlyAParkedAppClosesIt) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    EXPECT_TRUE(host->launchOpen());
    bool running = false;
    EXPECT_EQ(host->closeGame(false, &running), launch::kStageCloseWaitMs);
    EXPECT_FALSE(running);   // no game in front
    EXPECT_EQ(stageRecvOn(a.end), "close");
    services.endChild(a.game, SIGTERM);
    EXPECT_TRUE(host->launchOpen());
    services.endChild(a.stage, SIGTERM);
    EXPECT_FALSE(host->launchOpen());
}

// A game no stage runs, beside a parked app: the app's wait, and the session told to signal the game.
TEST_F(KeepRunningTest, APowerOffSaysWhenTheGameInFrontIsNotTheStages) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    unlink((services.root() + "/usr/share/thimsy/features/stage").c_str());
    writeAt(services.root() + "/run/thimsy/launch.json", kRetroarchLaunch);
    EXPECT_EQ(send("2:launch"), "");
    host->launchReady();
    const pid_t game = services.spawnedPids.back();
    ASSERT_NE(game, a.game);
    bool running = true;
    EXPECT_EQ(host->closeGame(false, &running), launch::kStageCloseWaitMs);
    EXPECT_FALSE(running);
    EXPECT_EQ(stageRecvOn(a.end), "close");
    services.endChild(game, SIGTERM);
    EXPECT_TRUE(host->launchOpen());   // the parked one still saves
    services.endChild(a.game, SIGTERM);
    services.endChild(a.stage, SIGTERM);
    EXPECT_FALSE(host->launchOpen());
}

// A parked app on its way back (Nano has not gone yet) closes with the rest at a power-off, and ends
// with them when the session stops.
TEST_F(KeepRunningTest, AResumeThatWaitsForNanoIsClosedByAPowerOff) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    EXPECT_EQ(send("2:launch"), "");   // the same app and game: it comes back
    EXPECT_EQ(host->closeGame(false), launch::kStageCloseWaitMs);
    EXPECT_EQ(stageRecvOn(a.end), "close");   // not unpark
    EXPECT_EQ(services.answers.back(), "2:error:the session closes everything");
    EXPECT_EQ(services.cancels, 1);
    services.endChild(a.game, SIGTERM);
    services.endChild(a.stage, SIGTERM);
    EXPECT_FALSE(host->launchOpen());
    EXPECT_FALSE(isDir(cg("/launch-1")));
}

TEST_F(KeepRunningTest, AResumeThatWaitsForNanoEndsWithTheSession) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    EXPECT_EQ(send("2:launch"), "");   // the same app and game: it comes back
    host->stop();
    services.reportKilled(a.game);
    services.reportKilled(a.stage);
    EXPECT_FALSE(isDir(cg("/launch-1")));
}

// Nano cannot be held (it left a game of its own): the parked app stays as it was, not closed for a
// launch that never comes.
TEST_F(KeepRunningTest, ARefusedResumeOrReplaceLeavesTheAppParked) {
    startKeep();
    const Run a = run("1");
    parkIt(a);
    services.holdRefusal = "a game Nano started is still running";
    const std::string launchJson = services.root() + "/run/thimsy/launch.json";
    writeAt(launchJson, kOtherGame);   // the parked one would be replaced
    EXPECT_EQ(send("2:launch"), "error:a game Nano started is still running");
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "1:org.ppsspp.ppsspp");
    writeAt(launchJson, kPpssppLaunch);   // it would come back
    EXPECT_EQ(send("3:launch"), "error:a game Nano started is still running");
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "1:org.ppsspp.ppsspp");
    EXPECT_EQ(parkedJson().size(), 1u);
    services.holdRefusal = "";
    EXPECT_EQ(send("4:launch"), "");
    host->launchReady();
    EXPECT_EQ(stageRecvOn(a.end), "unpark");   // the first word its stage hears
    services.endChild(a.game, SIGTERM);
    services.endChild(a.stage, SIGTERM);
}

// A switch inside a kept launch to a game without the plane hook: it could never get the new lease a
// resume brings, so going home closes it.
TEST_F(KeepRunningTest, AGameSwitchedToWithoutTheHookIsNotParked) {
    startKeep();
    const Run a = run("1");
    services.endChild(a.game, SIGTERM);
    stageRecvOn(a.end);
    ASSERT_TRUE(stageSendOn(a.end, "between"));
    host->fdReady(a.chan);
    writeAt(services.root() + "/run/thimsy/launch.json",
            R"({"version": 1, "definition": "ppsspp", "kind": "standalone", "argv": ["/usr/bin/ppsspp", "/r/b.iso"],
                "package": "org.ppsspp.ppsspp", "rom": "/r/b.iso", "hook": "none"})");
    EXPECT_EQ(send("2:next"), "");
    EXPECT_EQ(stageRecvOn(a.end), "next");
    ASSERT_TRUE(stageSendOn(a.end, "spawn"));
    host->fdReady(a.chan);
    const pid_t game = services.spawnedPids.back();
    ASSERT_NE(game, a.game);
    EXPECT_EQ(stageRecvOn(a.end), "spawned " + std::to_string(game));
    parkIt(a);
    EXPECT_EQ(stageRecvOn(a.end), "close");
    EXPECT_TRUE(services.logged("runs without the plane hook"));
    EXPECT_EQ(key("sys.thimsy.launch.parked"), "");
    services.endChild(game, SIGTERM);
    services.endChild(a.stage, SIGTERM);
    EXPECT_EQ(services.ended, 1);
}

// Leases not tried yet (CU-RESTART-6): the kept launch's own lease is the test.
TEST_F(KeepRunningTest, KeptWhenLeasesWereNotTriedYet) {
    services.store().set("sys.thimsy.display.leases", "");
    startKeep();
    const Run a = run("1");
    EXPECT_TRUE(kms.master);
    EXPECT_EQ(kms.leases.size(), 1u);
    EXPECT_EQ(services.store().get("sys.thimsy.display.leases"), "1");   // the test, for Dual Screen too
    EXPECT_TRUE(services.logged("is kept running: the game gets its own lease"));
    services.endChild(a.game, SIGTERM);
    services.endChild(a.stage, SIGTERM);
}

// And refused: the game runs, and going home ends it.
TEST_F(KeepRunningTest, NotKeptWhenTheFirstLeaseIsRefused) {
    services.store().set("sys.thimsy.display.leases", "");
    kms.refuseLeases = true;
    startKeep();
    const Run a = run("1");
    EXPECT_GT(a.game, 0);
    EXPECT_FALSE(kms.master);
    EXPECT_EQ(services.store().get("sys.thimsy.display.leases"), "0");
    EXPECT_TRUE(services.logged("is not kept running: no display lease: CREATE_LEASE"));
    services.endChild(a.game, SIGTERM);
    services.endChild(a.stage, SIGTERM);
}

// A passing error leaves the question open.
TEST_F(KeepRunningTest, NotKeptAndNothingLearnedFromAPassingError) {
    services.store().set("sys.thimsy.display.leases", "");
    kms.leaseError = ENOMEM;
    startKeep();
    const Run a = run("1");
    EXPECT_GT(a.game, 0);
    EXPECT_FALSE(kms.master);
    EXPECT_EQ(services.store().get("sys.thimsy.display.leases"), "");
    EXPECT_TRUE(services.logged("is not kept running: no display lease: CREATE_LEASE"));
    services.endChild(a.game, SIGTERM);
    services.endChild(a.stage, SIGTERM);
}

// The gates one by one: leases that do not work here, and RetroArch, which is never kept.
TEST_F(KeepRunningTest, NotKeptWithoutLeasesNorForRetroArch) {
    startKeep();
    services.store().set("sys.thimsy.display.leases", "0");
    Run a = run("1");
    EXPECT_FALSE(kms.master);
    EXPECT_TRUE(services.logged("is not kept running: display leases do not work here"));
    services.endChild(a.game, SIGTERM);
    services.endChild(a.stage, SIGTERM);
    services.store().set("sys.thimsy.display.leases", "1");
    services.store().set("persist.gammaos.nano.background_pkgs", "com.retroarch.aarch64");
    writeAt(services.root() + "/run/thimsy/launch.json",
            R"({"version": 1, "definition": "retroarch", "kind": "retroarch", "argv": ["/usr/bin/retroarch"],
                "package": "com.retroarch.aarch64"})");
    a = run("2");
    EXPECT_FALSE(kms.master);
    EXPECT_TRUE(services.logged("RetroArch is never kept"));
    services.endChild(a.game, SIGTERM);
    services.endChild(a.stage, SIGTERM);
}
