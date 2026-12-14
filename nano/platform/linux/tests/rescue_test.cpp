/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// thimsy-rescue's Linux side (RESCUE, W40-D13a): launch.json and the property readers, LinuxEnv and
// LinuxActions with fakes, the shared Core run over them with a real heartbeat file, and SockBackend
// against a fake hook on a real rescue.sock with memfd buffers.

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <map>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "NanoCpuRaster.h"
#include "NanoRescueCore.h"
#include "NanoRescueShm.h"
#include "rescue/RescueLinux.h"
#include "rescue/RescueSocket.h"

using namespace nanolinux::rescue;
namespace nfocus = android::nanofocus;
namespace nshm = android::nanorescue;

namespace {

std::string tempDir() {
    char tmpl[] = "/tmp/rescue_test.XXXXXX";
    const char* d = mkdtemp(tmpl);
    return d ? d : "/tmp";
}

// Every system call LinuxEnv and LinuxActions make, faked.
struct Fakes {
    std::map<std::string, std::string> props;
    std::map<std::string, std::string> files;
    std::vector<int> alivePids;
    std::vector<std::string> stage, session, logs;
    std::vector<bool> drops;
    bool stageUp = true;

    Options options(const std::string& hbPath) {
        Options o;
        o.prop = [this](const std::string& k) {
            auto it = props.find(k);
            return it == props.end() ? std::string() : it->second;
        };
        o.setProp = [this](const std::string& k, const std::string& v) { props[k] = v; };
        o.readFile = [this](const std::string& p, std::string* out) {
            auto it = files.find(p);
            if (it == files.end()) return false;
            *out = it->second;
            return true;
        };
        o.alive = [this](int pid) {
            for (int p : alivePids)
                if (p == pid) return true;
            return false;
        };
        o.stageVerb = [this](const std::string& v) {
            stage.push_back(v);
            return stageUp;
        };
        o.sessionRequest = [this](const std::string& v) {
            session.push_back(v);
            return true;
        };
        o.dropInput = [this](bool on) { drops.push_back(on); };
        o.heartbeatPath = hbPath;
        o.log = [this](const std::string& l) { logs.push_back(l); };
        return withDefaults(std::move(o));
    }
};

// A heartbeat file as nano --overlay writes it, with pid as its writer.
nshm::OverlayHeartbeat* writeHeartbeat(const std::string& path, uint32_t pid) {
    nshm::OverlayHeartbeat* hb = nshm::map(path.c_str(), true);
    if (hb) nshm::writerInit(hb, pid);
    return hb;
}

}  // namespace

// ---- The readers --------------------------------------------------------------------------------

TEST(RescueReaders, LaunchJsonGivesTheRomAndTheDefinition) {
    const LaunchFacts f = parseLaunch(R"({"definition":"snes9x","rom":"/storage/roms/snes/Mario.sfc","pid":12})");
    EXPECT_EQ(f.rom, "/storage/roms/snes/Mario.sfc");
    EXPECT_EQ(f.definition, "snes9x");
    const LaunchFacts port = parseLaunch(R"({"definition":"port-celeste"})");
    EXPECT_EQ(port.rom, "");
    EXPECT_EQ(port.definition, "port-celeste");
    EXPECT_EQ(parseLaunch("not json").definition, "");
    EXPECT_EQ(parseLaunch("[1,2]").rom, "");
}

TEST(RescueReaders, OnlyASleepingSessionTurnsTheScreenOff) {
    EXPECT_FALSE(screenOnFrom("sleeping"));
    EXPECT_TRUE(screenOnFrom("awake"));
    EXPECT_TRUE(screenOnFrom(""));
}

TEST(RescueReaders, PidsArePositiveDecimals) {
    EXPECT_EQ(pidFrom("1234"), 1234);
    EXPECT_EQ(pidFrom(""), 0);
    EXPECT_EQ(pidFrom("-5"), 0);
    EXPECT_EQ(pidFrom("12a"), 0);
    EXPECT_EQ(pidFrom("0"), 0);
    EXPECT_EQ(pidFrom("99999999999"), 0);
}

// ---- LinuxEnv -----------------------------------------------------------------------------------

TEST(RescueEnv, ALiveGameIsTheNativeGameInFrontNamedByLaunchJson) {
    const std::string dir = tempDir();
    Fakes f;
    const Options o = f.options(dir + "/hb");
    nshm::OverlayHeartbeat* hb = writeHeartbeat(dir + "/hb", 4000);
    ASSERT_NE(hb, nullptr);
    f.alivePids = {4000, 777};
    f.props[kGamePidKey] = "777";
    f.props[kShowOverlayKey] = "1";
    f.props[kQsSummonKey] = "3";
    f.files[kLaunchJson] = R"({"definition":"snes9x","rom":"/storage/roms/snes/Mario.sfc"})";
    LinuxEnv env(o);
    const nrc::Inputs in = env.read();
    EXPECT_TRUE(in.showOverlay);
    EXPECT_EQ(in.qsSummon, 3);
    EXPECT_TRUE(in.focus.drasticSession);
    EXPECT_EQ(in.nativePid, 777);
    EXPECT_EQ(in.romPath, "/storage/roms/snes/Mario.sfc");
    EXPECT_TRUE(in.appLaunched);
    EXPECT_TRUE(in.fgPublished);
    EXPECT_TRUE(in.screenOn);
    EXPECT_TRUE(in.overlayAlive);
    EXPECT_FALSE(in.forced);

    const nfocus::Focus focus = nfocus::resolve(in.focus);
    EXPECT_EQ(focus.kind, nfocus::FocusKind::NativeGame);
    EXPECT_TRUE(env.targetAlive(focus, 777));
    f.alivePids = {4000};
    EXPECT_FALSE(env.targetAlive(focus, 777));
    nshm::unmap(hb);
}

TEST(RescueEnv, APortIsNamedByItsDefinition) {
    const std::string dir = tempDir();
    Fakes f;
    const Options o = f.options(dir + "/hb");
    f.alivePids = {55};
    f.props[kGamePidKey] = "55";
    f.files[kLaunchJson] = R"({"definition":"port-celeste"})";
    LinuxEnv env(o);
    const nrc::Inputs in = env.read();
    EXPECT_EQ(in.romPath, "");
    EXPECT_EQ(in.gameName, "port-celeste");
}

TEST(RescueEnv, NoGameMeansNoFocusAndADeadPidIsNoGame) {
    const std::string dir = tempDir();
    Fakes f;
    const Options o = f.options(dir + "/hb");
    LinuxEnv env(o);
    nrc::Inputs in = env.read();
    EXPECT_FALSE(in.focus.drasticSession);
    EXPECT_EQ(in.nativePid, 0);
    EXPECT_FALSE(in.appLaunched);
    f.props[kGamePidKey] = "900";   // the game exited, the key not cleared yet
    in = env.read();
    EXPECT_FALSE(in.focus.drasticSession);
}

TEST(RescueEnv, WithNoHeartbeatOnlyTheSettingActsOnASummon) {
    const std::string dir = tempDir();
    Fakes f;
    const Options o = f.options(dir + "/missing-hb");
    f.props[kShowOverlayKey] = "1";
    LinuxEnv env(o);
    nrc::Inputs in = env.read();
    EXPECT_FALSE(in.showOverlay);
    EXPECT_TRUE(in.overlayAlive);
    f.props[kForcedKey] = "1";
    in = env.read();
    EXPECT_TRUE(in.showOverlay);
    EXPECT_TRUE(in.forced);
}

TEST(RescueEnv, AHeartbeatWhoseWriterDiedIsADeadOverlay) {
    const std::string dir = tempDir();
    Fakes f;
    const Options o = f.options(dir + "/hb");
    nshm::OverlayHeartbeat* hb = writeHeartbeat(dir + "/hb", 4000);
    ASSERT_NE(hb, nullptr);
    LinuxEnv env(o);
    EXPECT_FALSE(env.read().overlayAlive);
    f.alivePids = {4000};
    EXPECT_TRUE(env.read().overlayAlive);
    nshm::unmap(hb);
}

TEST(RescueEnv, TheSessionsSleepTurnsTheScreenOff) {
    const std::string dir = tempDir();
    Fakes f;
    const Options o = f.options(dir + "/hb");
    f.props[kPowerStateKey] = "sleeping";
    LinuxEnv env(o);
    EXPECT_FALSE(env.read().screenOn);
}

// ---- LinuxActions -------------------------------------------------------------------------------

TEST(RescueActions, TheGameIsPausedResumedAndClosedThroughTheStage) {
    Fakes f;
    const Options o = f.options("/nonexistent");
    LinuxActions a(o);
    const nfocus::Focus game;
    EXPECT_EQ(a.suspend(game, 7), nrc::CallResult::Ok);
    EXPECT_EQ(a.resume(game, 7), nrc::CallResult::Ok);
    EXPECT_EQ(a.terminate(game, 7), nrc::CallResult::Ok);
    a.thawDirect(game, 7);
    a.restartOverlay();
    // The hold is the rescue's own reason, so the stage keeps it apart from the overlay's.
    EXPECT_EQ(f.stage, (std::vector<std::string>{"pause rescue", "resume rescue", "close now", "resume rescue",
                                                 "overlay-reset"}));
    EXPECT_TRUE(f.session.empty());
}

TEST(RescueActions, AStageThatCannotBeReachedIsNoAnswerAndTheSessionClosesTheGame) {
    Fakes f;
    f.stageUp = false;
    const Options o = f.options("/nonexistent");
    LinuxActions a(o);
    const nfocus::Focus game;
    EXPECT_EQ(a.terminate(game, 7), nrc::CallResult::TimedOut);
    EXPECT_FALSE(f.logs.empty());
    EXPECT_TRUE(a.killDirect(game, 7));
    EXPECT_EQ(f.session, (std::vector<std::string>{"quit-game"}));
}

TEST(RescueActions, PowerGoesThroughTheSession) {
    Fakes f;
    const Options o = f.options("/nonexistent");
    LinuxActions a(o);
    a.power(false);
    a.power(true);
    EXPECT_EQ(f.session, (std::vector<std::string>{"poweroff", "reboot"}));
}

TEST(RescueActions, TheMenuTakesThePadAndMarksItselfActive) {
    Fakes f;
    const Options o = f.options("/nonexistent");
    LinuxActions a(o);
    a.setDropInput(true);
    a.setRescueActive(true);
    EXPECT_EQ(f.drops, (std::vector<bool>{true}));
    EXPECT_EQ(f.props[kRescueActiveKey], "1");
    a.setDropInput(false);
    a.setRescueActive(false);
    EXPECT_EQ(f.drops, (std::vector<bool>{true, false}));
    EXPECT_EQ(f.props[kRescueActiveKey], "0");
    // The stage is told too, so it holds the overlay's restart (D13c); a stage that is gone changes
    // nothing for the key.
    EXPECT_EQ(f.stage, (std::vector<std::string>{"rescue-active 1", "rescue-active 0"}));
    f.stageUp = false;
    a.setRescueActive(true);
    EXPECT_EQ(f.props[kRescueActiveKey], "1");
}

// padd's summon keys stay set in the store: the menu's close clears them, as nano-144's does.
TEST(RescueActions, ClosingClearsTheSummonKeys) {
    Fakes f;
    const Options o = f.options("/nonexistent");
    LinuxActions a(o);
    f.props[kQsSummonKey] = "1";
    f.props[kShowOverlayKey] = "1";
    a.clearSummon(false);   // over Nano's home the overlay stays up
    EXPECT_EQ(f.props[kQsSummonKey], "0");
    EXPECT_EQ(f.props[kShowOverlayKey], "1");
    f.props[kQsSummonKey] = "2";
    a.clearSummon(true);
    EXPECT_EQ(f.props[kQsSummonKey], "0");
    EXPECT_EQ(f.props[kShowOverlayKey], "0");
}

// ---- The shared core over the Linux side --------------------------------------------------------

namespace {

struct FakeClock : nrc::Clock {
    int64_t now = 100000;
    int64_t nowMs() override { return now; }
};

struct FakeSurface : nrc::Surface {
    std::vector<android::nanoraster::Pixel> px = std::vector<android::nanoraster::Pixel>(640 * 480);
    int posts = 0;
    bool shown = false;
    bool lock(android::nanoraster::Canvas* out, const std::vector<android::nanoraster::Rect>&) override {
        *out = android::nanoraster::Canvas{px.data(), 640, 480, 640, 0};
        return true;
    }
    void post() override { posts++; }
    void show(bool on) override { shown = on; }
    uint64_t presentedFrames() override { return (uint64_t)posts; }
    void logicalSize(int* w, int* h) override {
        *w = 640;
        *h = 480;
    }
    uint64_t displayChanges() override { return 0; }
};

}  // namespace

TEST(RescueCore, AGpuStuckUnderTheOverlayOpensTheCpuMenuOverThePausedGame) {
    const std::string dir = tempDir();
    Fakes f;
    const Options o = f.options(dir + "/hb");
    nshm::OverlayHeartbeat* hb = writeHeartbeat(dir + "/hb", 4000);
    ASSERT_NE(hb, nullptr);
    f.alivePids = {4000, 777};
    f.props[kGamePidKey] = "777";
    f.files[kLaunchJson] = R"({"definition":"snes9x","rom":"/storage/roms/snes/Mario.sfc"})";

    FakeClock clock;
    FakeSurface surface;
    LinuxEnv env(o);
    LinuxActions actions(o);
    android::nanoraster::BitmapText text;
    nrc::Core core(clock, surface, env, actions, text, nullptr);
    core.tick();
    EXPECT_FALSE(core.shown());

    // The overlay is up and one GPU call never returns.
    nshm::setState(hb, nshm::OverlayState::Shown);
    nshm::gpuBegin(hb, (uint64_t)clock.now * 1000000);
    f.props[kShowOverlayKey] = "1";
    core.tick();
    EXPECT_FALSE(core.shown());
    clock.now += android::nanostall::kGpuOpMs + 50;
    core.tick();
    ASSERT_TRUE(core.shown());
    EXPECT_TRUE(surface.shown);
    EXPECT_GT(surface.posts, 0);
    EXPECT_EQ(f.props[kRescueActiveKey], "1");
    EXPECT_EQ(f.drops, (std::vector<bool>{true}));
    // The stage holds the overlay's restart before the game is paused.
    ASSERT_GE(f.stage.size(), 2u);
    EXPECT_EQ(f.stage[0], "rescue-active 1");
    EXPECT_EQ(f.stage[1], "pause rescue");
    nshm::unmap(hb);
}

TEST(RescueCore, TheSettingOpensTheCpuMenuAtTheSummon) {
    const std::string dir = tempDir();
    Fakes f;
    const Options o = f.options(dir + "/hb");
    nshm::OverlayHeartbeat* hb = writeHeartbeat(dir + "/hb", 4000);
    ASSERT_NE(hb, nullptr);
    f.alivePids = {4000};
    f.props[kForcedKey] = "1";
    FakeClock clock;
    FakeSurface surface;
    LinuxEnv env(o);
    LinuxActions actions(o);
    android::nanoraster::BitmapText text;
    nrc::Core core(clock, surface, env, actions, text, nullptr);
    core.tick();
    EXPECT_FALSE(core.shown());
    // padd's Quick Menu summon (Router.h: qs_summon 1 with show_overlay).
    f.props[kQsSummonKey] = "1";
    f.props[kShowOverlayKey] = "1";
    core.tick();
    EXPECT_TRUE(core.shown());
    // No game: nothing to pause.
    EXPECT_EQ(f.stage, (std::vector<std::string>{"rescue-active 1"}));
    nshm::unmap(hb);
}

// Resume closes the menu for good: show_overlay, which padd left at 1 and the overlay (which left the
// raise to this menu) never cleared, is no new summon at the next tick.
TEST(RescueCore, ResumeDoesNotOpenTheMenuAgain) {
    const std::string dir = tempDir();
    Fakes f;
    const Options o = f.options(dir + "/hb");
    nshm::OverlayHeartbeat* hb = writeHeartbeat(dir + "/hb", 4000);
    ASSERT_NE(hb, nullptr);
    f.alivePids = {4000, 777};
    f.props[kGamePidKey] = "777";
    f.props[kForcedKey] = "1";
    FakeClock clock;
    FakeSurface surface;
    LinuxEnv env(o);
    LinuxActions actions(o);
    android::nanoraster::BitmapText text;
    nrc::Core core(clock, surface, env, actions, text, nullptr);
    core.tick();
    f.props[kQsSummonKey] = "1";
    f.props[kShowOverlayKey] = "1";
    core.tick();
    ASSERT_TRUE(core.shown());
    clock.now += 500;
    core.key(android::nanoconfirm::Key::B);   // Resume
    ASSERT_FALSE(core.shown());
    EXPECT_EQ(f.props[kShowOverlayKey], "0");
    EXPECT_EQ(f.props[kQsSummonKey], "0");
    EXPECT_EQ(f.props[kRescueActiveKey], "0");
    for (int i = 0; i < 5; i++) {
        clock.now += 100;
        core.tick();
        EXPECT_FALSE(core.shown()) << "tick " << i;
    }
    // The next summon opens it again.
    f.props[kQsSummonKey] = "1";
    f.props[kShowOverlayKey] = "1";
    core.tick();
    EXPECT_TRUE(core.shown());
    nshm::unmap(hb);
}

// ---- The wire and SockBackend -------------------------------------------------------------------

TEST(RescueWire, TheHooksMessagesParse) {
    Hello h;
    EXPECT_TRUE(parseHello("hello 1280 720 90\n", &h));
    EXPECT_EQ(h.w, 1280);
    EXPECT_EQ(h.h, 720);
    EXPECT_EQ(h.rot, 90);
    EXPECT_FALSE(parseHello("hello 1280 720", &h));
    EXPECT_FALSE(parseHello("hello -1 720 0", &h));
    Buffers b;
    EXPECT_TRUE(parseBuffers("buffers 640 480 2560", &b));
    EXPECT_EQ(b.stride, 2560);
    EXPECT_FALSE(parseBuffers("buffers 640 480", &b));
    int idx = -1;
    EXPECT_TRUE(parsePresented("presented 1", &idx));
    EXPECT_EQ(idx, 1);
    EXPECT_FALSE(parsePresented("presented", &idx));
    EXPECT_EQ(frameMessage(0), "frame 0");
    EXPECT_EQ(geometryOf(Hello{640, 480, 45}).rot, 0);
    EXPECT_EQ(geometryOf(Hello{640, 480, 270}).rot, 270);
}

namespace {

// The plane hook's side of rescue.sock, for the test: connects, says hello, and answers alloc with
// two memfd buffers.
struct FakeHook {
    int fd = -1;
    int buf[2] = {-1, -1};

    bool connect(const std::string& path) {
        fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
        struct sockaddr_un a;
        memset(&a, 0, sizeof a);
        a.sun_family = AF_UNIX;
        strncpy(a.sun_path, path.c_str(), sizeof a.sun_path - 1);
        return ::connect(fd, (struct sockaddr*)&a, sizeof a) == 0;
    }
    void say(const std::string& m) { (void)::send(fd, m.data(), m.size(), MSG_NOSIGNAL); }
    std::string hear(int waitMs = 2000) {
        struct timeval tv = {waitMs / 1000, (waitMs % 1000) * 1000};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        char t[128];
        const ssize_t n = recv(fd, t, sizeof t, 0);
        return n > 0 ? std::string(t, (size_t)n) : std::string();
    }
    void sendBuffers(int w, int h) {
        const int stride = w * 4;
        for (int i = 0; i < 2; i++) {
            buf[i] = memfd_create("rescue-buf", MFD_CLOEXEC);
            if (ftruncate(buf[i], (off_t)stride * h) != 0) return;
        }
        sendBufferFds(w, h);
    }
    // The buffers message for w x h with buf[] as the test made them.
    void sendBufferFds(int w, int h) {
        const int stride = w * 4;
        const std::string m = "buffers " + std::to_string(w) + " " + std::to_string(h) + " " + std::to_string(stride);
        struct iovec iov = {(void*)m.data(), m.size()};
        union {
            struct cmsghdr c;
            char space[CMSG_SPACE(sizeof(int) * 2)];
        } ctl;
        memset(&ctl, 0, sizeof ctl);
        struct msghdr msg;
        memset(&msg, 0, sizeof msg);
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = ctl.space;
        msg.msg_controllen = sizeof ctl.space;
        struct cmsghdr* c = CMSG_FIRSTHDR(&msg);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int) * 2);
        memcpy(CMSG_DATA(c), buf, sizeof buf);
        (void)sendmsg(fd, &msg, MSG_NOSIGNAL);
    }
    ~FakeHook() {
        for (int b : buf)
            if (b >= 0) close(b);
        if (fd >= 0) close(fd);
    }
};

}  // namespace

TEST(RescueSock, AHookIsADisplayChangeAndItsBuffersArePaintedAndShown) {
    const std::string path = tempDir() + "/rescue.sock";
    SockBackend backend(path);
    ASSERT_TRUE(backend.ok());
    android::nanoraster::Canvas c;
    EXPECT_FALSE(backend.lock(&c));   // no hook: nothing to paint into
    EXPECT_FALSE(backend.follow(false).changed);

    FakeHook hook;
    ASSERT_TRUE(hook.connect(path));
    hook.say("hello 320 240 90");
    backend.pump(500);
    backend.pump(100);
    const nrc::DisplayCheck d = backend.follow(false);
    EXPECT_TRUE(d.changed);
    EXPECT_TRUE(d.moved);
    EXPECT_EQ(d.g, (nrc::Geometry{320, 240, 90}));
    EXPECT_FALSE(backend.follow(false).changed);

    // The first lock asks for the buffers and waits for them.
    std::thread answer([&hook] {
        if (hook.hear() == "alloc") hook.sendBuffers(320, 240);
    });
    ASSERT_TRUE(backend.lock(&c));
    answer.join();
    EXPECT_EQ(c.w, 320);
    EXPECT_EQ(c.h, 240);
    EXPECT_EQ(c.stride, 320);
    EXPECT_EQ(c.rot, 90);
    c.px[0] = 0x00ff00ffu;
    backend.post();
    EXPECT_EQ(hook.hear(), "frame 0");
    // What was painted is in the hook's buffer 0.
    void* m = mmap(nullptr, 320 * 240 * 4, PROT_READ, MAP_SHARED, hook.buf[0], 0);
    ASSERT_NE(m, MAP_FAILED);
    EXPECT_EQ(*(uint32_t*)m, 0x00ff00ffu);
    munmap(m, 320 * 240 * 4);

    // The next frame goes into the other buffer, and the hook's presents are counted.
    ASSERT_TRUE(backend.lock(&c));
    backend.post();
    EXPECT_EQ(hook.hear(), "frame 1");
    backend.show(true);
    EXPECT_EQ(hook.hear(), "show");
    hook.say("presented 0");
    hook.say("presented 1");
    usleep(20000);
    EXPECT_EQ(backend.presentedFrames(), 2u);
    backend.show(false);
    EXPECT_EQ(hook.hear(), "hide");
}

TEST(RescueSock, TheNextGamesHookReplacesTheLastAndIsShownAtOnceWhileUp) {
    const std::string path = tempDir() + "/rescue.sock";
    SockBackend backend(path);
    ASSERT_TRUE(backend.ok());
    backend.show(true);   // the menu is up with no hook yet
    FakeHook first;
    ASSERT_TRUE(first.connect(path));
    first.say("hello 640 480 0");
    backend.pump(500);
    EXPECT_EQ(first.hear(), "show");
    EXPECT_TRUE(backend.follow(true).changed);

    FakeHook second;
    ASSERT_TRUE(second.connect(path));
    second.say("hello 1280 720 270");
    backend.pump(500);
    backend.pump(100);
    EXPECT_EQ(second.hear(), "show");
    const nrc::DisplayCheck d = backend.follow(true);
    EXPECT_TRUE(d.changed);
    EXPECT_EQ(d.g, (nrc::Geometry{1280, 720, 270}));
    // The first connection was closed.
    EXPECT_EQ(first.hear(200), "");
}

TEST(RescueSock, AHookThatGoesAwayLeavesNothingToPaint) {
    const std::string path = tempDir() + "/rescue.sock";
    SockBackend backend(path);
    {
        FakeHook hook;
        ASSERT_TRUE(hook.connect(path));
        hook.say("hello 320 240 0");
        backend.pump(500);
        backend.pump(100);
        EXPECT_TRUE(backend.connected());
    }
    usleep(20000);
    backend.pump(100);
    EXPECT_FALSE(backend.connected());
    android::nanoraster::Canvas c;
    EXPECT_FALSE(backend.lock(&c));
}

namespace {

// How many of this process's mappings are of a file whose name holds `name` (/proc/self/maps).
int mappingsOf(const std::string& name) {
    FILE* f = fopen("/proc/self/maps", "r");
    if (!f) return -1;
    int n = 0;
    char line[512];
    while (fgets(line, sizeof line, f))
        if (strstr(line, name.c_str())) n++;
    fclose(f);
    return n;
}

}  // namespace

// A buffer shorter than the hook's message says is refused: mapped, the first pixel painted past
// its end would be a SIGBUS in thimsy-rescue.
TEST(RescueSock, ABufferShorterThanItsMessageIsRefused) {
    const std::string path = tempDir() + "/rescue.sock";
    SockBackend backend(path);
    ASSERT_TRUE(backend.ok());
    FakeHook hook;
    ASSERT_TRUE(hook.connect(path));
    hook.say("hello 320 240 0");
    backend.pump(500);
    backend.pump(100);
    for (int i = 0; i < 2; i++) {
        hook.buf[i] = memfd_create("rescue-short", MFD_CLOEXEC);
        ASSERT_GE(hook.buf[i], 0);
        ASSERT_EQ(ftruncate(hook.buf[i], 4096), 0);   // 320 x 240 needs 307200 bytes
    }
    std::thread answer([&hook] {
        if (hook.hear() == "alloc") hook.sendBufferFds(320, 240);
    });
    android::nanoraster::Canvas c;
    EXPECT_FALSE(backend.lock(&c));
    answer.join();
    EXPECT_EQ(mappingsOf("rescue-short"), 0);
    EXPECT_TRUE(backend.connected());   // the hook stays: the next lock asks again
}

// The second buffer refused after the first was mapped: the first is unmapped again (its length is
// known by then), and the backend holds no buffer.
TEST(RescueSock, ARefusedSecondBufferLeavesTheFirstUnmapped) {
    const std::string path = tempDir() + "/rescue.sock";
    SockBackend backend(path);
    ASSERT_TRUE(backend.ok());
    FakeHook hook;
    ASSERT_TRUE(hook.connect(path));
    hook.say("hello 320 240 0");
    backend.pump(500);
    backend.pump(100);
    hook.buf[0] = memfd_create("rescue-first", MFD_CLOEXEC);
    ASSERT_GE(hook.buf[0], 0);
    ASSERT_EQ(ftruncate(hook.buf[0], 320 * 240 * 4), 0);
    hook.buf[1] = open("/dev/null", O_RDWR | O_CLOEXEC);   // no buffer: it has no size and cannot be mapped
    ASSERT_GE(hook.buf[1], 0);
    std::thread answer([&hook] {
        if (hook.hear() == "alloc") hook.sendBufferFds(320, 240);
    });
    android::nanoraster::Canvas c;
    EXPECT_FALSE(backend.lock(&c));
    answer.join();
    EXPECT_EQ(mappingsOf("rescue-first"), 0);
    // Good buffers afterwards are taken as usual.
    close(hook.buf[0]);
    close(hook.buf[1]);
    std::thread again([&hook] {
        if (hook.hear() == "alloc") hook.sendBuffers(320, 240);
    });
    EXPECT_TRUE(backend.lock(&c));
    again.join();
}
