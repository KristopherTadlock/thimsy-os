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

// The Linux game pause (GamePause.h) against a stand-in for the stage, a SOCK_SEQPACKET socket in the
// scratch directory that reads the verbs the way the stage's stage.sock will (docs/linux/overlay.md
// 4.2: one verb per packet), and a Gate that records `pause on` and `pause off` for the hook. Both
// land in one list, in the order they were sent, so the tests see the gate open before `resume`.

#include "GamePause.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <chrono>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <cutils/properties.h>

#include "compat_test_util.h"

using namespace nanolinux::gamepause;

namespace {

// overlaypause::kReasonMenu and kReasonClock (NanoOverlayPause.h): the platform is told the hold's set.
constexpr unsigned kMenu = 1u << 0;
constexpr unsigned kClock = 1u << 1;

struct sockaddr_un unixAddr(const std::string& path) {
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    if (path.size() < sizeof addr.sun_path) memcpy(addr.sun_path, path.c_str(), path.size());
    return addr;
}

// The stage's side: every verb received since the last call. backlog 0 with nothing accepted is a
// stage too busy to take another connection.
class Stage {
 public:
    explicit Stage(const std::string& path, int backlog = 8) : path_(path) {
        if (path.size() >= sizeof(sockaddr_un::sun_path)) return;
        const struct sockaddr_un addr = unixAddr(path);
        listen_ = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (listen_ < 0) return;
        if (bind(listen_, reinterpret_cast<const struct sockaddr*>(&addr), sizeof addr) != 0 ||
            listen(listen_, backlog) != 0) {
            close(listen_);
            listen_ = -1;
        }
    }
    ~Stage() {
        if (listen_ >= 0) {
            close(listen_);
            unlink(path_.c_str());
        }
    }
    bool ok() const { return listen_ >= 0; }
    std::vector<std::string> verbs() {
        std::vector<std::string> out;
        for (;;) {
            const int c = accept4(listen_, nullptr, nullptr, SOCK_CLOEXEC);
            if (c < 0) break;
            char buf[64];
            const ssize_t n = recv(c, buf, sizeof buf, 0);
            if (n > 0) out.emplace_back(buf, static_cast<size_t>(n));
            close(c);
        }
        return out;
    }

 private:
    std::string path_;
    int listen_ = -1;
};

// The stage's verbs and the hook's gate, in the order they were sent: the gate takes in what the stage
// has received before it records its own verb.
class Wire {
 public:
    explicit Wire(Stage& stage) : stage_(stage) {}
    Gate gate() {
        return [this](bool on) {
            take();
            events_.push_back(on ? "pause on" : "pause off");
            return true;
        };
    }
    std::vector<std::string> events() {
        take();
        return events_;
    }

 private:
    void take() {
        for (const auto& v : stage_.verbs()) events_.push_back("stage " + v);
    }
    Stage& stage_;
    std::vector<std::string> events_;
};

class GamePauseTest : public compat_test::StoreTest {
 protected:
    std::unique_ptr<LinuxGamePause> make(Gate gate = Gate()) {
        Options o;
        o.stagePath = stagePath;
        o.gate = std::move(gate);
        return create(o);
    }
    std::string stagePath = dir_ / "stage.sock";
};

TEST_F(GamePauseTest, PauseClosesTheGateAndResumeOpensItFirst) {
    Stage stage(stagePath);
    ASSERT_TRUE(stage.ok());
    Wire wire(stage);
    std::unique_ptr<LinuxGamePause> p = make(wire.gate());
    p->pause("retroarch", 0, kMenu);
    EXPECT_TRUE(p->paused());
    p->pause("retroarch", 0, kMenu);   // the map opened from the menu: still one pause
    p->pause("retroarch", 0, kMenu | kClock);   // the clock's reason joins (kChange): still one pause
    p->resume();
    EXPECT_FALSE(p->paused());
    p->resume();             // nothing outstanding: nothing sent
    // RetroArch's PAUSE_TOGGLE comes before the gate (its audio stops cleanly), and the gate opens
    // before the toggle back (a gated game would not read it).
    EXPECT_EQ(wire.events(), (std::vector<std::string>{"stage pause", "pause on", "pause off", "stage resume"}));
}

TEST_F(GamePauseTest, CloseGameOpensTheGateAndSendsNoResume) {
    // abandon, with the exit key (a launch over the game and the overlay-home quit, where the
    // overlay stays up; the microSD move's RetroArch stop) or without (a force-stop): the gate opens so
    // the game reads its exit key, QUIT or SIGTERM, and RetroArch gets no PAUSE_TOGGLE back.
    for (bool exitKey : {true, false}) {
        Stage stage(stagePath);
        ASSERT_TRUE(stage.ok());
        Wire wire(stage);
        std::unique_ptr<LinuxGamePause> p = make(wire.gate());
        p->pause("retroarch", 0, kMenu);
        p->abandon(exitKey);
        EXPECT_FALSE(p->paused());
        p->resume();          // the overlay's hide that follows: nothing left to resume
        p->abandon(exitKey);  // nor to abandon
        EXPECT_EQ(wire.events(), (std::vector<std::string>{"stage pause", "pause on", "pause off"})) << exitKey;
    }
}

TEST_F(GamePauseTest, AStopWithoutAnExitKeyOpensTheGateBeforeTheClose) {
    // Close Current App to Nano's home, Kill All, a plain app closed under a launch: stopping comes
    // before the stage's close, so the game reads its QUIT or SIGTERM and saves rather than being
    // SIGKILLed at the gate; abandon(false) after the close finds nothing left and sends nothing.
    Stage stage(stagePath);
    ASSERT_TRUE(stage.ok());
    Wire wire(stage);
    std::unique_ptr<LinuxGamePause> p = make(wire.gate());
    p->pause("retroarch", 0, kMenu);
    p->stopping();
    EXPECT_FALSE(p->paused());
    EXPECT_EQ(wire.events(), (std::vector<std::string>{"stage pause", "pause on", "pause off"}));
    p->abandon(false);
    p->resume();
    EXPECT_EQ(wire.events(), (std::vector<std::string>{"stage pause", "pause on", "pause off"}));
}

TEST_F(GamePauseTest, CloseGameAsksFirstThenTheStageKillsAtOnce) {
    // Close Game / Close App on Linux closes at once (DECISIONS.md OA-80, as nano-144): the shared
    // No / Yes first, then stopping (the gate opens), the stage's `close now` (cgroup.kill at once:
    // no QUIT, Esc or SIGTERM, so no save; never the ladder's `close`), and abandon(false), which
    // finds nothing left. No `resume`: RetroArch gets no PAUSE_TOGGLE back.
    Stage stage(stagePath);
    ASSERT_TRUE(stage.ok());
    Wire wire(stage);
    std::unique_ptr<LinuxGamePause> p = make(wire.gate());
    EXPECT_TRUE(p->closeAsksFirst());
    p->pause("retroarch", 0, kMenu);
    p->stopping();
    p->closeGame("retroarch", 0);
    p->abandon(false);
    EXPECT_FALSE(p->paused());
    EXPECT_EQ(wire.events(),
              (std::vector<std::string>{"stage pause", "pause on", "pause off", "stage close now"}));
}

TEST_F(GamePauseTest, CloseGameOverAnAppNotHeldIsTheKillAlone) {
    // Close App over an app the overlay does not hold (the pause setting off): no gate verb, only the
    // stage's `close now`.
    Stage stage(stagePath);
    ASSERT_TRUE(stage.ok());
    Wire wire(stage);
    std::unique_ptr<LinuxGamePause> p = make(wire.gate());
    p->stopping();
    p->closeGame("ppsspp", 0);
    p->abandon(false);
    EXPECT_FALSE(p->paused());
    EXPECT_EQ(wire.events(), (std::vector<std::string>{"stage close now"}));
}

TEST_F(GamePauseTest, LetRunSendsNothingAndKeepsTheHold) {
    // Before an action the game must run for (its Esc save, a screen move): the gate holds it only
    // until an exit lifts it, so letRun sends nothing and the pause stays outstanding.
    Stage stage(stagePath);
    ASSERT_TRUE(stage.ok());
    Wire wire(stage);
    std::unique_ptr<LinuxGamePause> p = make(wire.gate());
    p->pause("retroarch", 0, kMenu);
    EXPECT_TRUE(p->letRun(1500));
    EXPECT_TRUE(p->paused());
    EXPECT_EQ(wire.events(), (std::vector<std::string>{"stage pause", "pause on"}));
}

TEST_F(GamePauseTest, AGameKeptRunningIsResumed) {
    // Keep Running in Background under a launch from the overlay: the gate opens and the stage hands
    // RetroArch its PAUSE_TOGGLE back, unlike Close Game.
    Stage stage(stagePath);
    ASSERT_TRUE(stage.ok());
    Wire wire(stage);
    std::unique_ptr<LinuxGamePause> p = make(wire.gate());
    p->pause("retroarch", 0, kMenu);
    p->resumeKept();
    EXPECT_FALSE(p->paused());
    EXPECT_EQ(wire.events(), (std::vector<std::string>{"stage pause", "pause on", "pause off", "stage resume"}));
}

TEST_F(GamePauseTest, AGateSetLaterIsUsed) {
    // The overlay layer connects to the hook after the platform is made (O5).
    Stage stage(stagePath);
    ASSERT_TRUE(stage.ok());
    Wire wire(stage);
    std::unique_ptr<LinuxGamePause> p = make();
    p->setGate(wire.gate());
    p->pause("ppsspp", 0, kMenu);
    p->abandon(true);
    EXPECT_EQ(wire.events(), (std::vector<std::string>{"stage pause", "pause on", "pause off"}));
}

TEST_F(GamePauseTest, NoStageMeansNoPauseAndNoGate) {
    std::vector<std::string> gated;
    std::unique_ptr<LinuxGamePause> p = make([&gated](bool on) {
        gated.push_back(on ? "on" : "off");
        return true;
    });   // nothing listens at stagePath
    p->pause("ppsspp", 0, kMenu);
    EXPECT_FALSE(p->paused());
    p->resume();
    p->abandon(true);
    p->resumeKept();
    p->recover();
    EXPECT_FALSE(p->paused());
    EXPECT_TRUE(gated.empty());   // an ungated game, as with no stage at all
}

TEST_F(GamePauseTest, ABusyStageDropsThePauseWithoutWaiting) {
    // A stage whose backlog is full: the connect would wait, so the request is dropped at once, the
    // render thread does not stall, and the game is neither held nor gated.
    Stage stage(stagePath, 0);
    ASSERT_TRUE(stage.ok());
    const struct sockaddr_un addr = unixAddr(stagePath);
    std::vector<int> fillers;
    bool full = false;
    for (int i = 0; i < 64 && !full; i++) {
        const int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        ASSERT_GE(fd, 0);
        if (connect(fd, reinterpret_cast<const struct sockaddr*>(&addr), sizeof addr) == 0) {
            fillers.push_back(fd);
            continue;
        }
        const int e = errno;
        close(fd);
        ASSERT_TRUE(e == EAGAIN || e == EWOULDBLOCK) << strerror(e);
        full = true;
    }
    ASSERT_TRUE(full);
    std::vector<std::string> gated;
    std::unique_ptr<LinuxGamePause> p = make([&gated](bool on) {
        gated.push_back(on ? "on" : "off");
        return true;
    });
    const auto start = std::chrono::steady_clock::now();
    p->pause("retroarch", 0, kMenu);
    const long long ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    EXPECT_LT(ms, 1000LL);
    EXPECT_FALSE(p->paused());
    p->resume();
    EXPECT_TRUE(gated.empty());
    for (int fd : fillers) close(fd);
}

TEST_F(GamePauseTest, ATooLongPathIsRefused) {
    Options o;
    o.stagePath = std::string(200, 'x');
    std::unique_ptr<LinuxGamePause> p = create(o);
    p->pause("ppsspp", 0, kMenu);
    EXPECT_FALSE(p->paused());
}

}  // namespace

// Parity item 20: the live turn's dispatch by how the program was launched (launch.json).
TEST_F(GamePauseTest, TurnLiveDispatchesByLaunchKind) {
    Stage stage(stagePath);
    ASSERT_TRUE(stage.ok());
    Wire wire(stage);
    std::unique_ptr<LinuxGamePause> p = make(wire.gate());
    std::vector<std::string> lines;
    p->setVerbSender([&lines](const std::string& line) { lines.push_back(line); return true; });
    const std::string launch = dir_ / "launch.json";
    setenv("THIMSY_LAUNCH_JSON", launch.c_str(), 1);
    property_set("ro.thimsy.device.panel.rotation", "90");
    auto writeLaunch = [&launch](const std::string& text) {
        FILE* f = fopen(launch.c_str(), "w");
        ASSERT_TRUE(f != nullptr);
        fputs(text.c_str(), f);
        fclose(f);
    };
    // RetroArch: THIMSY_ROTATION through the stage (portrait on a 90 panel is rotation 0), and the
    // same rotation to the hook, whose shader follows RetroArch's picture.
    writeLaunch(R"({"rotation":90,"rotation_mode":"none","sdl_program":"0","close":"retroarch"})");
    EXPECT_TRUE(p->turnLive("portrait"));
    EXPECT_EQ(wire.events(), (std::vector<std::string>{"stage ra THIMSY_ROTATION 0"}));
    EXPECT_EQ(lines, (std::vector<std::string>{"rotation 0"}));
    lines.clear();
    // Thimsy's SDL: the new launch rotation on overlay.sock.
    writeLaunch(R"({"rotation":90,"rotation_mode":"sdl","sdl_program":"1","close":"sigterm"})");
    EXPECT_TRUE(p->turnLive("rev_portrait"));
    EXPECT_EQ(lines, (std::vector<std::string>{"rotation 180"}));
    // Auto takes the accelerometer's turn now (IIO-ACCEL's key), Landscape with none published.
    property_set("sys.thimsy.accel.turn", "90");
    EXPECT_TRUE(p->turnLive("auto"));
    EXPECT_EQ(lines.back(), "rotation 180");
    property_set("sys.thimsy.accel.turn", "");
    EXPECT_TRUE(p->turnLive("auto"));
    EXPECT_EQ(lines.back(), "rotation 90");
    // A config program: the hook's fitted copy, by the delta from its launch turn.
    writeLaunch(R"({"rotation":90,"rotation_mode":"config","sdl_program":"0","close":"sigterm"})");
    EXPECT_TRUE(p->turnLive("portrait"));
    EXPECT_EQ(lines.back(), "turn 270");
    EXPECT_TRUE(p->turnLive("landscape"));  // back to the launch orientation: the copy off
    EXPECT_EQ(lines.back(), "turn 0");
    // A monitor is never turned.
    writeLaunch(R"({"rotation":0,"output":"HDMI-A-1","rotation_mode":"sdl","sdl_program":"1"})");
    EXPECT_FALSE(p->turnLive("portrait"));
    // No hook connection (the overlay layer took its sender away): nothing is sent, the next
    // launch turns it.
    writeLaunch(R"({"rotation":90,"rotation_mode":"config","sdl_program":"0","close":"sigterm"})");
    p->setVerbSender(nullptr);
    const size_t before = lines.size();
    EXPECT_FALSE(p->turnLive("portrait"));
    EXPECT_EQ(lines.size(), before);
    unsetenv("THIMSY_LAUNCH_JSON");
}
