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
// refusals, Nano not exiting, leftovers at start and the session stopping.
//
// The fake spawn forks a real child (its own process group, parked in pause()), so the pids the
// module kills are this test's own children.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "core/Module.h"
#include "core/Requests.h"
#include "core/SleepPlan.h"
#include "core/Supervisor.h"
#include "gtest/gtest.h"
#include "io/Cgroup.h"
#include "io/Sysfs.h"
#include "modules/Launch.h"
#include "thimsy/atomic_file.h"
#include "thimsy/config.h"
#include "thimsy/json.h"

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
    return mkdtemp(buf.data()) ? std::string(buf.data()) : std::string();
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

// The stage's end of the launch channel, kept by the test's socketpair (launch::setChannelPairForTest).
int gStageEnd = -1;

bool testPair(int fds[2]) {
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, fds) != 0) return false;
    gStageEnd = dup(fds[1]);
    return true;
}

bool stageSend(const std::string& text, int passFd = -1) {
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
    return sendmsg(gStageEnd, &msg, MSG_NOSIGNAL) == static_cast<ssize_t>(text.size());
}

// The next message the session sent the stage ("" after 1 s); *gotFd says whether a descriptor came.
std::string stageRecv(bool* gotFd = nullptr) {
    struct pollfd p;
    p.fd = gStageEnd;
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
    const ssize_t n = recvmsg(gStageEnd, &msg, MSG_CMSG_CLOEXEC);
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
    Env gameEnvironment(const GameInfo& game) override {
        Env env;
        env.set("GALLIUM_DRIVER", "softpipe");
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
    void launchEnded() override {
        ++ended;
        // What the home that starts next would read (parity-07: the prime is settled before).
        qrPreparedAtEnd = store_->get("persist.gammaos.nano.qr_prepared");
        qrClosedAtEnd = store_->get("persist.thimsy.qr.closed");
    }
    bool watchFd(int fd) override {
        watched.insert(fd);
        return true;
    }
    void unwatchFd(int fd) override { watched.erase(fd); }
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
    int holds = 0, cancels = 0, ended = 0, jailCalls = 0;
    std::vector<std::string> jailMask{"/dev/mmcblk0", "/dev/mmcblk0p1"};
    std::vector<std::string> jailDirs{"/sys/class/typec"};
    std::vector<SpawnSpec> spawned;
    std::vector<pid_t> spawnedPids;
    std::vector<std::string> givenLogs;
    std::map<pid_t, ExitFn> exits;
    std::set<int> watched;
    std::vector<std::string> logs, requests, answers;
    std::string qrPreparedAtEnd = "<none>", qrClosedAtEnd = "<none>";

 private:
    int reapChild(pid_t pid, int sig = SIGKILL) {
        if (sig > 0) kill(pid, sig);
        int st = 0;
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

class LaunchTest : public testing::Test {
 protected:
    void SetUp() override {
        gStageEnd = -1;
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
        if (gStageEnd >= 0) close(gStageEnd);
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
}

TEST(LaunchSpec, GroupsUinputOnlyForAPortsGame) {
    const std::vector<std::string> base = {"video", "render", "input", "audio"};
    EXPECT_EQ(launch::groupNamesFor("standalone", true), base);
    EXPECT_EQ(launch::groupNamesFor("port", false), base);   // the stage never
    std::vector<std::string> port = base;
    port.push_back("uinput");
    EXPECT_EQ(launch::groupNamesFor("port", true), port);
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
    EXPECT_FALSE(ts.has("THIMSY_TURN_COPY"));
    t.extra["rotation_mode"] = "hook";
    t.display = "wayland";
    Env tw;
    launch::overlayEnvironment(t, true, exists, &tw);
    EXPECT_FALSE(tw.has("THIMSY_TURN_COPY"));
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
    EXPECT_EQ(m.why, "graceful");
    EXPECT_EQ(launch::parseChannel("closed term").why, "term");
    EXPECT_EQ(launch::parseChannel("closed killed").why, "killed");
    EXPECT_EQ(launch::parseChannel("closed now").kind, launch::ChanKind::Invalid);
    EXPECT_EQ(launch::parseChannel("closed").kind, launch::ChanKind::Invalid);
    EXPECT_EQ(launch::parseChannel("").kind, launch::ChanKind::Invalid);
    EXPECT_EQ(launch::parseChannel("hello x").kind, launch::ChanKind::Invalid);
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
    EXPECT_EQ(services.ended, 1);   // Nano comes back

    // The next launch is launch-2, and starts at once when Nano had already gone.
    services.nanoUp = false;
    EXPECT_EQ(send("3:launch"), "");
    EXPECT_EQ(services.answers.back(), "3:ok");
    EXPECT_TRUE(isDir(cg("/launch-2/game")));
    services.endChild(services.spawnedPids.back(), SIGTERM);
    EXPECT_EQ(services.ended, 2);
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
    EXPECT_EQ(launch::kStageCloseWaitMs, 7000);   // the stage's 3 s + 3 s ladder and a second

    // The stage gone: nothing to ask, the session closes the game itself.
    services.endChild(services.spawnedPids[1], SIGTERM);
    EXPECT_EQ(stageRecv(), "exited " + std::to_string(services.spawnedPids[1]) + " signal 15");
    services.endChild(services.spawnedPids[0], SIGTERM);
    EXPECT_EQ(host->closeGame(false), 0);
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
    installStage();
    startHost();
    send("1:launch");
    host->launchReady();
    const pid_t stage = services.spawnedPids[0];
    services.clock += 15000;
    host->tick();
    EXPECT_TRUE(services.logged("asked for no game within 15 s"));
    services.reportKilled(stage);
    EXPECT_EQ(services.ended, 1);
    EXPECT_FALSE(isDir(cg("/launch-1")));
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

TEST_F(LaunchTest, NanoThatDoesNotExitDropsTheLaunch) {
    startHost();
    EXPECT_EQ(send("1:launch"), "");
    services.clock += 4999;
    host->tick();
    EXPECT_EQ(services.cancels, 0);
    services.clock += 1;
    host->tick();
    EXPECT_EQ(services.cancels, 1);
    ASSERT_EQ(services.answers.size(), 1u);
    EXPECT_EQ(services.answers[0], "1:error:Nano did not exit");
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
    startHost();
    EXPECT_FALSE(isDir(cg("/launch-7")));
    EXPECT_TRUE(services.logged("launch-7 left by an earlier session: killed and removed"));
    EXPECT_EQ(key("sys.thimsy.stage.pid"), "");
    EXPECT_EQ(key("sys.thimsy.game.definition"), "");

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
    startHost();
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
    ASSERT_TRUE(stageSend("spawn"));
    host->fdReady(chan);
    ASSERT_EQ(services.spawned.size(), 3u);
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
    EXPECT_NE(key("sys.gammaos.prompt.toast"), "");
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

// ---- Quick Resume's disarm and record (parity-07) ------------------------------------------------

namespace {

struct QrCase {
    bool shutdown = false;          // sys.thimsy.shutdown_started=1 before the launch ends
    std::string autosave = "1";     // sys.thimsy.launch.autosave, as Nano's Launcher wrote it
    std::string closed;             // the stage's `closed <how>` ("" for none)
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
            EXPECT_EQ(host->closeGame(false), launch::kStageCloseWaitMs);
            EXPECT_EQ(stageRecv(), "close");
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

TEST_F(QuickResumeTest, AGracefulShutdownCloseKeepsThePrimeAndRecordsIt) {
    QrCase c;
    c.shutdown = true;
    c.closed = "graceful";
    run(c);
    EXPECT_EQ(qrPrepared(), "1");
    EXPECT_EQ(qrClosed(), "graceful");
    EXPECT_EQ(services.qrPreparedAtEnd, "1");
    EXPECT_EQ(services.qrClosedAtEnd, "graceful");
    EXPECT_TRUE(services.logged("the stage closed the game: graceful"));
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

// A graceful close of a launch Nano gave no auto save (Quick Resume off when it started, or not
// RetroArch): its state was not saved, so a prime re-armed later (prepareShutdown) is disarmed.
TEST_F(QuickResumeTest, AGracefulCloseWithoutAutoSaveDisarms) {
    QrCase c;
    c.shutdown = true;
    c.closed = "graceful";
    c.autosave = "0";
    run(c);
    EXPECT_EQ(qrPrepared(), "0");
    EXPECT_EQ(qrClosed(), "");
}

// The stage's last packet and its exit come from one epoll_wait in no set order: the packet still
// queued when the exit is handled is read first.
TEST_F(QuickResumeTest, TheReportIsReadWhenTheStagesExitIsHandledFirst) {
    QrCase c;
    c.shutdown = true;
    c.closed = "graceful";
    c.readBeforeExit = false;
    run(c);
    EXPECT_EQ(qrPrepared(), "1");
    EXPECT_EQ(qrClosed(), "graceful");
}
