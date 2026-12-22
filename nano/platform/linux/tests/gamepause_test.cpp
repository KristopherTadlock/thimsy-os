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
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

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

TEST_F(GamePauseTest, ResumeTargetResumesOnlyThatGame) {
    // The package/pid filter alone (single-threaded): the race the one-lock
    // resumeTarget fixes is the next test's.
    Stage stage(stagePath);
    ASSERT_TRUE(stage.ok());
    Wire wire(stage);
    std::unique_ptr<LinuxGamePause> p = make(wire.gate());
    p->pause("retroarch", 42, kMenu);
    p->resumeTarget("ppsspp", 42);      // another game: left held
    p->resumeTarget("retroarch", 43);   // another process of it: left held
    EXPECT_TRUE(p->paused());
    EXPECT_TRUE(p->held("retroarch", 42));
    p->resumeTarget("retroarch", 42);
    EXPECT_FALSE(p->paused());
    p->resumeTarget("retroarch", 42);   // nothing outstanding: nothing sent
    EXPECT_EQ(wire.events(), (std::vector<std::string>{"stage pause", "pause on", "pause off", "stage resume"}));
}

TEST_F(GamePauseTest, ResumeTargetRacingAResumeAndPauseOfAnotherGame) {
    // The race resumeTarget's one lock closes: it checked package/pid under
    // mu_, released it, then resume()d whatever was paused by then -- so a
    // resume and a pause of a different game in between got the second game
    // thawed by a call naming the first. Race the two sequences; however
    // they interleave, the second game ends held and exactly one resume is
    // sent. An invariant test, not deterministic proof of the fix: the racy
    // version's window is between its check and its resume, and no test can
    // force a thread to stop there (checked: this passes against the racy
    // version too). What it does pin is the invariant under contention.
    for (int i = 0; i < 100; ++i) {
        Stage stage(stagePath);
        ASSERT_TRUE(stage.ok());
        Wire wire(stage);
        std::unique_ptr<LinuxGamePause> p = make(wire.gate());
        p->pause("retroarch", 42, kMenu);
        std::atomic<bool> go{false};
        std::vector<std::thread> targeted;
        for (int k = 0; k < 16; ++k)
            targeted.emplace_back([&] {
                while (!go.load(std::memory_order_acquire)) std::this_thread::yield();
                p->resumeTarget("retroarch", 42);
            });
        go.store(true, std::memory_order_release);
        p->resume();
        p->pause("ppsspp", 43, kMenu);
        for (std::thread& th : targeted) th.join();
        EXPECT_TRUE(p->held("ppsspp", 43)) << i;
        EXPECT_EQ(wire.events(), (std::vector<std::string>{"stage pause", "pause on", "pause off",
                                                           "stage resume", "stage pause", "pause on"}))
            << i;
    }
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

TEST_F(GamePauseTest, ADroppedResumeKeepsTheHoldForARetry) {
    // A resume the stage never took (its backlog full) must not clear the
    // hold: the game is still frozen, and clearing would leave nothing
    // that thinks it holds it. The gate closes again, and a later resume
    // (stage accepting again) thaws it. The gate is recorded on its own and
    // the stage is drained only here, never while the fillers are open: a
    // drain inside the gate would accept a filler (a blocking socket that
    // never sends) and wait for it, and would empty the backlog the dropped
    // resume needs to find full.
    Stage stage(stagePath, 0);
    ASSERT_TRUE(stage.ok());
    std::vector<std::string> gated;
    std::unique_ptr<LinuxGamePause> p = make([&gated](bool on) {
        gated.push_back(on ? "on" : "off");
        return true;
    });
    p->pause("retroarch", 42, kMenu);
    ASSERT_TRUE(p->paused());
    // Empties the backlog before it is filled.
    EXPECT_EQ(stage.verbs(), (std::vector<std::string>{"pause"}));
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
        close(fd);
        full = true;
    }
    ASSERT_TRUE(full);
    p->resume();
    EXPECT_TRUE(p->paused());
    EXPECT_TRUE(p->held("retroarch", 42));
    EXPECT_EQ(gated, (std::vector<std::string>{"on", "off", "on"}));
    for (int fd : fillers) close(fd);
    // The closed fillers: each recv reads the end of the stream, so nothing is recorded.
    EXPECT_TRUE(stage.verbs().empty());
    p->resume();
    EXPECT_FALSE(p->paused());
    EXPECT_EQ(stage.verbs(), (std::vector<std::string>{"resume"}));
    EXPECT_EQ(gated, (std::vector<std::string>{"on", "off", "on", "off"}));
}

TEST_F(GamePauseTest, ATooLongPathIsRefused) {
    Options o;
    o.stagePath = std::string(200, 'x');
    std::unique_ptr<LinuxGamePause> p = create(o);
    p->pause("ppsspp", 0, kMenu);
    EXPECT_FALSE(p->paused());
}

// KEEPRUN (parity item 19): park asks the stage only with Cap::KeepRunning, and is true only when the
// stage answers `ok` (the game's cgroup frozen) in time; anything else leaves the way home to close.
class AnsweringStage {
 public:
    AnsweringStage(const std::string& path, std::string answer) : path_(path), answer_(std::move(answer)) {
        const struct sockaddr_un addr = unixAddr(path);
        listen_ = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
        if (listen_ >= 0 && (bind(listen_, reinterpret_cast<const struct sockaddr*>(&addr), sizeof addr) != 0 ||
                             listen(listen_, 4) != 0)) {
            close(listen_);
            listen_ = -1;
        }
        if (listen_ >= 0) {
            thread_ = std::thread([this] {
                const int c = accept4(listen_, nullptr, nullptr, SOCK_CLOEXEC);
                if (c < 0) return;
                char buf[64];
                const ssize_t n = recv(c, buf, sizeof buf, 0);
                if (n > 0) got_.assign(buf, static_cast<size_t>(n));
                if (!answer_.empty()) send(c, answer_.data(), answer_.size(), MSG_NOSIGNAL);
                close(c);
            });
        }
    }
    ~AnsweringStage() {
        if (listen_ >= 0) shutdown(listen_, SHUT_RDWR);
        if (thread_.joinable()) thread_.join();
        if (listen_ >= 0) {
            close(listen_);
            unlink(path_.c_str());
        }
    }
    bool ok() const { return listen_ >= 0; }
    std::string got() {
        if (thread_.joinable()) thread_.join();
        return got_;
    }

 private:
    std::string path_;
    std::string answer_;
    int listen_ = -1;
    std::thread thread_;
    std::string got_;
};

TEST_F(GamePauseTest, ParkNeedsKeepRunningAndTheStagesOk) {
    bool keep = false;
    Options o;
    o.stagePath = stagePath;
    o.keepRunning = [&keep] { return keep; };
    {
        // No Cap (no marker, or a low-memory device): nothing is asked, going home closes the app.
        Stage stage(stagePath);
        ASSERT_TRUE(stage.ok());
        std::unique_ptr<LinuxGamePause> p = create(o);
        EXPECT_FALSE(p->parks());   // the way home closes it, as where apps are not kept
        EXPECT_FALSE(p->park());
        EXPECT_TRUE(stage.verbs().empty());
    }
    {
        // No Cap given at all (the platform passes Cap::KeepRunning): never parks.
        Options none;
        none.stagePath = stagePath;
        EXPECT_FALSE(create(none)->parks());
    }
    keep = true;
    {
        AnsweringStage stage(stagePath, "ok");
        ASSERT_TRUE(stage.ok());
        std::unique_ptr<LinuxGamePause> p = create(o);
        EXPECT_TRUE(p->parks());
        EXPECT_TRUE(p->park());
        EXPECT_EQ(stage.got(), "park");
    }
    {
        AnsweringStage stage(stagePath, "error frozen");   // the freeze did not take in 500 ms
        ASSERT_TRUE(stage.ok());
        EXPECT_FALSE(create(o)->park());
        EXPECT_EQ(stage.got(), "park");
    }
    {
        AnsweringStage stage(stagePath, "");   // no answer within kParkAnswerMs
        ASSERT_TRUE(stage.ok());
        const auto t0 = std::chrono::steady_clock::now();
        EXPECT_FALSE(create(o)->park());
        EXPECT_LT(std::chrono::steady_clock::now() - t0, std::chrono::milliseconds(kParkAnswerMs + 900));
    }
    EXPECT_FALSE(create(o)->park());   // no stage at all
}

}  // namespace
