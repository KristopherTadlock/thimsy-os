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

// Parity item 4: Linux OverlayLaunch (platform/seams/OverlayLaunch.h) against a fake stage.sock, a
// fake GamePause and a fake Linux launcher installed as the platform's.

#include "platform/seams/OverlayLaunch.h"

#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <cutils/properties.h>

#include "ControlKeys.h"
#include "GamePause.h"
#include "Launcher.h"
#include "NanoLaunchCommit.h"
#include "NanoPlatform.h"
#include "ShellGate.h"
#include "compat_test_util.h"
#include "display/DisplayOverlayPlane.h"

// The plane's part of a switch (display/DisplayOverlayPlane.cpp; overlay_plane_test): what the new game's
// launch.json says.
static nanolinux::overlayplane::NextGame gNextGame;
static int gNextGames = 0;

namespace nanolinux {
namespace overlayplane {
NextGame nextGame() {
    gNextGames++;
    return gNextGame;
}
}  // namespace overlayplane
}  // namespace nanolinux

namespace {

// What the stage was sent and what the pause was asked, in one order.
std::mutex gLogMu;
std::vector<std::string> gLog;

void note(const std::string& s) {
    std::lock_guard<std::mutex> lock(gLogMu);
    gLog.push_back(s);
}

std::vector<std::string> logged() {
    std::lock_guard<std::mutex> lock(gLogMu);
    return gLog;
}

int indexIn(const std::vector<std::string>& v, const std::string& s) {
    for (size_t i = 0; i < v.size(); ++i)
        if (v[i] == s) return static_cast<int>(i);
    return -1;
}

class FakeStage {
 public:
    explicit FakeStage(const std::string& path) : path_(path) {
        struct sockaddr_un addr;
        memset(&addr, 0, sizeof addr);
        addr.sun_family = AF_UNIX;
        memcpy(addr.sun_path, path.data(), path.size());
        listen_ = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
        if (listen_ < 0 || bind(listen_, reinterpret_cast<struct sockaddr*>(&addr), sizeof addr) != 0 ||
            listen(listen_, 8) != 0) {
            if (listen_ >= 0) close(listen_);
            listen_ = -1;
            return;
        }
        thread_ = std::thread([this] { run(); });
    }
    ~FakeStage() {
        stop_ = true;
        if (listen_ >= 0) {
            shutdown(listen_, SHUT_RDWR);
            close(listen_);
        }
        if (thread_.joinable()) thread_.join();
        unlink(path_.c_str());
    }
    bool ok() const { return listen_ >= 0; }
    std::vector<std::string> verbs() {
        std::lock_guard<std::mutex> lock(mu_);
        return verbs_;
    }
    std::string closeReply = "ok";
    std::string statusReply = "status state=between game=0";
    std::atomic<bool> dieAfterClose{false};
    // A stage that is held up (a slow card, no memory) before it reads the next `close keep` or `status`:
    // once each. Verbs sent meanwhile wait in its queue and are read in order.
    std::atomic<int> closeBusyMs{0};
    std::atomic<int> statusBusyMs{0};
    // The old game takes this long to go after `close keep`: `status` says until then that it was killed.
    std::atomic<int> closingMs{0};

 private:
    void run() {
        auto goneAt = std::chrono::steady_clock::now();
        while (!stop_) {
            const int c = accept(listen_, nullptr, nullptr);
            if (c < 0) break;
            const int busyMs = closeBusyMs.exchange(0);
            if (busyMs > 0) std::this_thread::sleep_for(std::chrono::milliseconds(busyMs));
            char buf[256];
            const ssize_t n = recv(c, buf, sizeof buf, 0);
            if (n > 0) {
                const std::string verb(buf, static_cast<size_t>(n));
                {
                    std::lock_guard<std::mutex> lock(mu_);
                    verbs_.push_back(verb);
                }
                note("stage " + verb);
                if (verb == "status") {
                    const int slowMs = statusBusyMs.exchange(0);
                    if (slowMs > 0) std::this_thread::sleep_for(std::chrono::milliseconds(slowMs));
                }
                if (verb == "close keep")
                    goneAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(closingMs.load());
                const bool closing = std::chrono::steady_clock::now() < goneAt;
                const std::string reply = verb != "status" ? closeReply : closing ? kClosingReply : statusReply;
                ::send(c, reply.data(), reply.size(), MSG_NOSIGNAL);
                if (verb == "close keep" && dieAfterClose) {
                    close(c);
                    shutdown(listen_, SHUT_RDWR);
                    close(listen_);
                    listen_ = -1;
                    unlink(path_.c_str());
                    break;
                }
            }
            close(c);
        }
    }
    const std::string kClosingReply =
        "status state=running game=1234 reasons=none ra=0 toggled=0 ladder=killed close_ms=6000";
    std::string path_;
    int listen_ = -1;
    std::atomic<bool> stop_{false};
    std::thread thread_;
    std::mutex mu_;
    std::vector<std::string> verbs_;
};

// The platform's pause: each call noted in the shared order.
class FakePause : public nanoplat::GamePause {
 public:
    void pause(const std::string&, unsigned) override { note("pause"); }
    void resume() override { note("resume"); }
    // SYNC54's targeted resume, read-back and wait (CU-SYNC54-11): noted or answered as Linux's
    // gate would (no retry queue: nothing waits).
    void resumeTarget(const std::string&) override { note("resumeTarget"); }
    bool held(const std::string&) override { return false; }
    bool waitSent(int) override { return true; }
    void abandon(bool exitKey) override { note(exitKey ? "abandon exit-key" : "abandon"); }
    void stopping() override { note("stopping"); }
    void resumeKept() override { note("resumeKept"); }
    bool letRun(int) override { return true; }
    bool closeAsksFirst() const override { return true; }
    void closeGame(const std::string&) override { note("closeGame"); }
    void recover() override {}
    bool parks() const override { return true; }
    bool park() override {
        note("park");
        return parkOk;
    }
    static std::atomic<bool> parkOk;
};
std::atomic<bool> FakePause::parkOk{true};

// The platform's launcher: its switch answers as the session does once the stage spawned the next
// game (the definition and the game's pid written, then ok), or fails.
class FakeLinuxLauncher : public nanolinux::launcher::LinuxLauncher {
 public:
    bool nanoExitsOnLaunch() const override { return true; }
    void commit(const android::LaunchTuple&) override {}
    bool launch(const nanoplat::LaunchRequest&, std::string*) override { return false; }
    bool childRunning() const override { return false; }
    std::optional<nanoplat::ChildExit> pollChild() override { return std::nullopt; }
    void requestChildQuit() override {}
    std::set<std::string> runningEmulators() const override { return {}; }
    nanoplat::RetroArchFiles retroarchFiles() const override { return nanoplat::RetroArchFiles(); }
    nanoplat::LaunchRequest requestFor(const nanolinux::controlkeys::LaunchRequest&) const override {
        return nanoplat::LaunchRequest();
    }
    bool inCommit() const override { return false; }
    bool queued() const override { return false; }
    bool startQueued(std::string*) override { return false; }
    Leave startAndLeave(int* pid, std::string*) override {
        if (pid) *pid = -1;
        return Leave::NoLaunch;
    }
    bool queueAgain(const std::string&, std::string*) override { return false; }
    nanolinux::launcher::Start start() const override { return nanolinux::launcher::Start::HandOff; }
    bool switchFromHandshake(std::string* error, bool parkOld) override {
        note(parkOld ? "switch over a park" : "switch");
        if (parkOld && switchOk) return true;   // the session starts it once the old app is parked
        if (!switchOk) {
            if (error) *error = "the session refused next";
            return false;
        }
        property_set("sys.thimsy.game.definition", nextDefinition.c_str());
        property_set("sys.thimsy.game.pid", "4321");
        return true;
    }
    std::atomic<bool> switchOk{true};
    std::string nextDefinition = "ppsspp";
};

FakeLinuxLauncher* gLauncher = nullptr;

// install() runs once per process.
void installPlatform() {
    static bool done = [] {
        std::unique_ptr<nanoplat::Platform> platform(new nanoplat::Platform);
        gLauncher = new FakeLinuxLauncher;
        platform->launcher.reset(gLauncher);
        platform->pause.reset(new FakePause);
        nanoplat::install(std::move(platform));
        return true;
    }();
    (void)done;
}

class OverlayLaunchTest : public compat_test::StoreTest {
 protected:
    void SetUp() override {
        compat_test::StoreTest::SetUp();
        installPlatform();
        {
            std::lock_guard<std::mutex> lock(gLogMu);
            gLog.clear();
        }
        gLauncher->switchOk = true;
        gLauncher->nextDefinition = "ppsspp";
        nanolinux::gamepause::setKeepPicture([](bool keep) { note(keep ? "keep on" : "keep off"); });
        path_ = dir_ / "stage.sock";
        setenv("THIMSY_STAGE_SOCK", path_.c_str(), 1);
    }
    void TearDown() override {
        nanolinux::gamepause::setKeepPicture(nullptr);
        unsetenv("THIMSY_STAGE_SOCK");
        compat_test::StoreTest::TearDown();
    }
    // The keys of a launch whose game runs: the session's definition and pid, the stage's drawn.
    void running(const std::string& definition, bool drawn) {
        property_set("sys.thimsy.game.definition", definition.c_str());
        property_set("sys.thimsy.game.pid", "1234");
        property_set("sys.thimsy.game.drawn", drawn ? definition.c_str() : "");
    }
    // Between games (the stage's enterBetween and the session's `between`): no pid, no drawn; the
    // session keeps the definition until the next one.
    void between() {
        property_set("sys.thimsy.game.pid", "");
        property_set("sys.thimsy.game.drawn", "");
    }
    std::string path_;
};

using nanoseam::overlaylaunch::Closed;

}  // namespace

// ---- closeForSwitch ----

TEST_F(OverlayLaunchTest, CloseKeepThenTheGateOpensThenGoneOnBetween) {
    FakeStage stage(path_);
    ASSERT_TRUE(stage.ok());
    std::string why;
    EXPECT_EQ(nanoseam::overlaylaunch::closeForSwitch(&why), Closed::Gone);
    EXPECT_EQ(stage.verbs().front(), "close keep");
    // The held game is let through to the QUIT or SIGTERM the stage has queued once the stage took
    // `close keep`, before the wait for Between, and never resumed (RetroArch quits paused).
    const std::vector<std::string> log = logged();
    const int keep = indexIn(log, "stage close keep");
    const int stopping = indexIn(log, "stopping");
    const int status = indexIn(log, "stage status");
    ASSERT_GE(keep, 0);
    ASSERT_GE(stopping, 0);
    ASSERT_GE(status, 0);
    EXPECT_EQ(log.front(), "keep off");   // the next game comes, not the home
    EXPECT_EQ(indexIn(log, "keep on"), -1);
    EXPECT_LT(keep, stopping);
    EXPECT_LT(stopping, status);
    EXPECT_EQ(indexIn(log, "resume"), -1);
}

TEST_F(OverlayLaunchTest, CloseKeepRefusedOnErrorLeavesTheGameHeld) {
    FakeStage stage(path_);
    stage.closeReply = "error no game";
    ASSERT_TRUE(stage.ok());
    std::string why;
    EXPECT_EQ(nanoseam::overlaylaunch::closeForSwitch(&why), Closed::Refused);
    EXPECT_EQ(why, "no game");
    // Nothing was sent to the game: the gate stays closed, the menu takes its hold again.
    EXPECT_EQ(indexIn(logged(), "stopping"), -1);
    EXPECT_EQ(logged().back(), "keep on");   // the way home is as before
    EXPECT_EQ(stage.verbs(), (std::vector<std::string>{"close keep"}));
}

TEST_F(OverlayLaunchTest, CloseKeepRefusedWithNoStage) {
    std::string why;
    EXPECT_EQ(nanoseam::overlaylaunch::closeForSwitch(&why), Closed::Refused);
    EXPECT_EQ(why, "no stage");
    EXPECT_EQ(logged().back(), "keep on");
    EXPECT_EQ(indexIn(logged(), "stopping"), -1);
}

TEST_F(OverlayLaunchTest, CloseKeepEndedWhenTheStageExits) {
    FakeStage stage(path_);
    stage.dieAfterClose = true;
    ASSERT_TRUE(stage.ok());
    std::string why;
    EXPECT_EQ(nanoseam::overlaylaunch::closeForSwitch(&why), Closed::Ended);
}

TEST_F(OverlayLaunchTest, CloseKeepEndedWhenTheStageSaysGone) {
    // The stage finished instead of entering Between (an unkillable game, the overlay's exit): its
    // status says gone while it stops its children.
    FakeStage stage(path_);
    stage.statusReply = "status state=gone game=0";
    ASSERT_TRUE(stage.ok());
    std::string why;
    EXPECT_EQ(nanoseam::overlaylaunch::closeForSwitch(&why), Closed::Ended);
}

// The stage was held up for longer than the wait for its answer, and takes the close all the same. Taken for
// a refusal, the game would stay at the hook's gate, read neither QUIT nor SIGTERM, and be killed unsaved.
TEST_F(OverlayLaunchTest, ACloseKeepTakenLateStillLetsTheGameSave) {
    FakeStage stage(path_);
    stage.closeBusyMs = 1400;
    ASSERT_TRUE(stage.ok());
    std::string why;
    EXPECT_EQ(nanoseam::overlaylaunch::closeForSwitch(&why), Closed::Gone);
    const std::vector<std::string> log = logged();
    ASSERT_GE(indexIn(log, "stage close keep"), 0);
    EXPECT_LT(indexIn(log, "stage close keep"), indexIn(log, "stopping"));
    EXPECT_EQ(indexIn(log, "stage close"), -1);   // the switch goes on
}

TEST_F(OverlayLaunchTest, ACloseKeepRefusedLateLeavesTheGameHeld) {
    FakeStage stage(path_);
    stage.closeBusyMs = 1400;
    stage.closeReply = "error no game";
    stage.statusReply = "status state=running game=1234 reasons=menu ra=1 toggled=1 ladder=idle close_ms=6000";
    ASSERT_TRUE(stage.ok());
    std::string why;
    EXPECT_EQ(nanoseam::overlaylaunch::closeForSwitch(&why), Closed::Refused);
    EXPECT_EQ(why, "the stage did not take the close");
    EXPECT_EQ(logged().back(), "keep on");
    EXPECT_EQ(indexIn(logged(), "stopping"), -1);
    EXPECT_EQ(indexIn(logged(), "stage close"), -1);
}

// Three answers missed in a row are no stage that has gone: the game is still saving and the switch goes on.
TEST_F(OverlayLaunchTest, AStageThatIsSlowWhileTheGameSavesIsWaitedFor) {
    FakeStage stage(path_);
    stage.statusBusyMs = 3800;
    ASSERT_TRUE(stage.ok());
    std::string why;
    EXPECT_EQ(nanoseam::overlaylaunch::closeForSwitch(&why), Closed::Gone);
}

// The old game goes only some seconds after its kill (its last write hangs on the card), later than the 8 s
// Nano waits for a silent stage. The picked game starts all the same, and no `close` ends the launch: the
// stage would end with status 0, and the home would not say that the game did not start.
TEST_F(OverlayLaunchTest, AGameThatGoesLateStillMakesRoomForTheNext) {
    FakeStage stage(path_);
    stage.closingMs = 8600;
    ASSERT_TRUE(stage.ok());
    std::string why;
    EXPECT_EQ(nanoseam::overlaylaunch::closeForSwitch(&why), Closed::Gone);
    EXPECT_EQ(indexIn(logged(), "stage close"), -1);
}

// ---- start and giveUp ----

TEST_F(OverlayLaunchTest, StartIsTheLaunchersSwitchAndNeverAShellCommand) {
    std::string why;
    EXPECT_TRUE(nanoseam::overlaylaunch::start("com.retroarch.aarch64", "am start -n x/y", &why)) << why;
    EXPECT_EQ(logged(), (std::vector<std::string>{"switch"}));
    gLauncher->switchOk = false;
    EXPECT_FALSE(nanoseam::overlaylaunch::start("com.retroarch.aarch64", "am start -n x/y", &why));
    EXPECT_EQ(why, "the session refused next");
}

// Keep Running (parity item 19): a kept app is not closed for the next launch. The session has the launch
// before the app is parked; a park that failed is a close; a refused launch parks nothing.
TEST_F(OverlayLaunchTest, AKeptAppIsParkedOnceTheSessionHasTheNextLaunch) {
    FakeStage stage(path_);
    ASSERT_TRUE(stage.ok());
    running("ppsspp", true);
    property_set("sys.gammaos.nano.killing", "1");
    std::string why;
    ASSERT_TRUE(nanoseam::overlaylaunch::start("com.retroarch.aarch64", "am start", &why, true)) << why;
    EXPECT_EQ(logged(), (std::vector<std::string>{"switch over a park", "keep off", "park"}));
    EXPECT_FALSE(property_get_bool("sys.gammaos.nano.killing", 0));
    EXPECT_FALSE(nanoseam::overlaylaunch::startedInFront("com.retroarch.aarch64", ""));

    FakePause::parkOk = false;
    ASSERT_TRUE(nanoseam::overlaylaunch::start("com.retroarch.aarch64", "am start", &why, true)) << why;
    FakePause::parkOk = true;
    // The stage notes the verb after it keeps it, so once it is noted the order below is settled.
    EXPECT_TRUE(compat_test::eventually([] { return indexIn(logged(), "stage close") >= 0; }));
    EXPECT_EQ(stage.verbs(), (std::vector<std::string>{"close"}));

    gLauncher->switchOk = false;
    const size_t before = logged().size();
    EXPECT_FALSE(nanoseam::overlaylaunch::start("com.retroarch.aarch64", "am start", &why, true));
    const std::vector<std::string> after = logged();
    EXPECT_EQ(std::vector<std::string>(after.begin() + static_cast<long>(before), after.end()),
              (std::vector<std::string>{"switch over a park"}));
}

TEST_F(OverlayLaunchTest, NoShellCommandReachesTheGateFromTheSwitch) {
    // The worker hands Android's am start to start(); on Linux nothing of it, nor of the close or the
    // give-up, reaches the shell gate (no `am start`, no `cmd package`): the gate records, runs nothing.
    namespace sg = nanolinux::shellgate;
    sg::resetForTests();
    std::vector<std::string> seen;
    sg::setRecorder([&seen](const sg::Request& q) {
        seen.push_back(q.command);
        return sg::Result();
    });
    {
        FakeStage stage(path_);
        ASSERT_TRUE(stage.ok());
        std::string why;
        EXPECT_EQ(nanoseam::overlaylaunch::closeForSwitch(&why), Closed::Gone);
        EXPECT_TRUE(nanoseam::overlaylaunch::start(
                "com.retroarch.aarch64", "am start --display 0 -n com.retroarch.aarch64/.Main", &why))
                << why;
        EXPECT_TRUE(nanoseam::overlaylaunch::start(
                "org.ppsspp.ppsspp",
                "ACT=$(cmd package resolve-activity --brief -a android.intent.action.MAIN "
                "-c android.intent.category.LAUNCHER 'org.ppsspp.ppsspp' 2>/dev/null | tail -1)",
                &why))
                << why;
        nanoseam::overlaylaunch::giveUp("org.ppsspp.ppsspp");
        EXPECT_TRUE(compat_test::eventually([&] {
            const std::vector<std::string> v = stage.verbs();
            return !v.empty() && v.back() == "close now";
        }));
    }
    sg::setRecorder(nullptr);
    EXPECT_EQ(seen, std::vector<std::string>{});
    EXPECT_EQ(sg::refusalCount(), 0u);
    sg::resetForTests();
}

TEST_F(OverlayLaunchTest, GiveUpSendsCloseNow) {
    FakeStage stage(path_);
    ASSERT_TRUE(stage.ok());
    nanoseam::overlaylaunch::giveUp("com.retroarch.aarch64");
    EXPECT_TRUE(compat_test::eventually([&] { return !stage.verbs().empty(); }));
    EXPECT_EQ(stage.verbs(), (std::vector<std::string>{"close now"}));
}

// ---- the start watch's facts ----

TEST_F(OverlayLaunchTest, TheNextGameIsDrawnOnceTheStageSaysItsDefinitionDrew) {
    // The package Nano launched by is Android's; the stage writes the definition at the first frame.
    running("ppsspp", false);
    EXPECT_FALSE(nanoseam::overlaylaunch::startedDrawn("org.ppsspp.ppsspp"));
    property_set("sys.thimsy.game.drawn", "ppsspp");
    EXPECT_TRUE(nanoseam::overlaylaunch::startedDrawn("org.ppsspp.ppsspp"));
}

TEST_F(OverlayLaunchTest, NothingIsDrawnBetweenGames) {
    running("retroarch", true);
    between();
    EXPECT_FALSE(nanoseam::overlaylaunch::startedDrawn("com.retroarch.aarch64"));
    // A drawn key left from another definition is not the new game's frame.
    property_set("sys.thimsy.game.pid", "1234");
    property_set("sys.thimsy.game.definition", "ppsspp");
    property_set("sys.thimsy.game.drawn", "retroarch");
    EXPECT_FALSE(nanoseam::overlaylaunch::startedDrawn("org.ppsspp.ppsspp"));
}

TEST_F(OverlayLaunchTest, TheGameIsInFrontOnceTheSwitchStartedItsDefinition) {
    FakeStage stage(path_);
    ASSERT_TRUE(stage.ok());
    running("retroarch", true);
    std::string why;
    ASSERT_EQ(nanoseam::overlaylaunch::closeForSwitch(&why), Closed::Gone);
    between();
    // Before the start: nothing is in front, whatever the shared code's foreground lookup said.
    EXPECT_FALSE(nanoseam::overlaylaunch::startedInFront("org.ppsspp.ppsspp", ""));
    EXPECT_FALSE(nanoseam::overlaylaunch::startedInFront("org.ppsspp.ppsspp", "org.ppsspp.ppsspp"));
    ASSERT_TRUE(nanoseam::overlaylaunch::start("org.ppsspp.ppsspp", "am start", &why)) << why;
    EXPECT_TRUE(nanoseam::overlaylaunch::startedInFront("org.ppsspp.ppsspp", ""));
    // Its game gone again (the launch ends): no longer in front.
    between();
    EXPECT_FALSE(nanoseam::overlaylaunch::startedInFront("org.ppsspp.ppsspp", ""));
    // The next close forgets what was started.
    property_set("sys.thimsy.game.pid", "4321");
    ASSERT_EQ(nanoseam::overlaylaunch::closeForSwitch(&why), Closed::Gone);
    EXPECT_FALSE(nanoseam::overlaylaunch::startedInFront("org.ppsspp.ppsspp", ""));
}

TEST_F(OverlayLaunchTest, AFailedStartPutsNothingInFront) {
    std::string why;
    nanoseam::overlaylaunch::closeForSwitch(&why);   // no stage: Refused, and nothing started is kept
    running("retroarch", true);
    gLauncher->switchOk = false;
    EXPECT_FALSE(nanoseam::overlaylaunch::start("org.ppsspp.ppsspp", "am start", &why));
    EXPECT_FALSE(nanoseam::overlaylaunch::startedInFront("org.ppsspp.ppsspp", "org.ppsspp.ppsspp"));
}

// ---- how long a start may take ----

namespace {
nanolaunchguard::StartLimit limitAfterStart(int firstFrameTimeoutMs, bool port) {
    gNextGame.firstFrameTimeoutMs = firstFrameTimeoutMs;
    gNextGame.port = port;
    std::string why;
    EXPECT_TRUE(nanoseam::overlaylaunch::start("org.ppsspp.ppsspp", "am start", &why)) << why;
    return nanoseam::overlaylaunch::startLimit();
}
}  // namespace

TEST_F(OverlayLaunchTest, AStartMayTakeAsLongAsItsDefinitionSaysAndThirtySecondsAtLeast) {
    nanolaunchguard::StartLimit limit = limitAfterStart(60000, false);
    EXPECT_EQ(limit.ms, 60000);
    EXPECT_FALSE(limit.leaveRunning);   // an emulator that hangs is still given up
    limit = limitAfterStart(20000, false);   // the definitions' default, and a launch.json that names none
    EXPECT_EQ(limit.ms, nanolaunchguard::kStartWatchMs);
    EXPECT_FALSE(limit.leaveRunning);
}

TEST_F(OverlayLaunchTest, APortIsLeftRunning) {
    const nanolaunchguard::StartLimit limit = limitAfterStart(60000, true);
    EXPECT_EQ(limit.ms, 60000);
    EXPECT_TRUE(limit.leaveRunning);
}

// After a port: a start that failed, or one that waits for a park, has nothing of the port's.
TEST_F(OverlayLaunchTest, AStartThatDidNotRunHasTheUsualLimit) {
    limitAfterStart(60000, true);
    const int asked = gNextGames;
    gLauncher->switchOk = false;
    std::string why;
    EXPECT_FALSE(nanoseam::overlaylaunch::start("org.ppsspp.ppsspp", "am start", &why));
    EXPECT_EQ(nanoseam::overlaylaunch::startLimit().ms, nanolaunchguard::kStartWatchMs);
    EXPECT_FALSE(nanoseam::overlaylaunch::startLimit().leaveRunning);
    gLauncher->switchOk = true;
    EXPECT_TRUE(nanoseam::overlaylaunch::start("org.ppsspp.ppsspp", "am start", &why, true));
    EXPECT_FALSE(nanoseam::overlaylaunch::startLimit().leaveRunning);
    EXPECT_EQ(gNextGames, asked);   // no game was started under this overlay
}

// ---- quit ----

TEST_F(OverlayLaunchTest, AQuitSendsTheClosingLadderNotTheKill) {
    FakeStage stage(path_);
    ASSERT_TRUE(stage.ok());
    nanoseam::overlaylaunch::quit("org.ppsspp.ppsspp");
    EXPECT_TRUE(compat_test::eventually([&] { return !stage.verbs().empty(); }));
    EXPECT_EQ(stage.verbs(), (std::vector<std::string>{"close"}));
}
