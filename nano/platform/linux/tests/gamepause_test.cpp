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
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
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
    p->pause("retroarch", kMenu);
    EXPECT_TRUE(p->paused());
    p->pause("retroarch", kMenu);   // the map opened from the menu: still one pause
    p->pause("retroarch", kMenu | kClock);   // the clock's reason joins (kChange): still one pause
    p->resume();
    EXPECT_FALSE(p->paused());
    p->resume();             // nothing outstanding: nothing sent
    // RetroArch's PAUSE_TOGGLE comes before the gate (its audio stops cleanly), and the gate opens
    // before the toggle back (a gated game would not read it).
    EXPECT_EQ(wire.events(), (std::vector<std::string>{"stage pause", "pause on", "pause off", "stage resume"}));
}

// Back (or a lone function button) held 3 s: the stage was asked to close the game, then the menu comes up
// as the home. A hold there would keep the game from saving until the ladder kills it.
TEST_F(GamePauseTest, AGameThatIsClosingIsNotHeld) {
    Stage stage(stagePath);
    ASSERT_TRUE(stage.ok());
    Wire wire(stage);
    std::unique_ptr<LinuxGamePause> p = make(wire.gate());
    ASSERT_EQ(property_set("sys.thimsy.game.closing", "1"), 0);
    p->pause("retroarch", kMenu);
    EXPECT_FALSE(p->paused());
    EXPECT_TRUE(wire.events().empty());
    ASSERT_EQ(property_set("sys.thimsy.game.closing", ""), 0);   // the next game
    p->pause("ppsspp", kMenu);
    EXPECT_TRUE(p->paused());
    EXPECT_EQ(wire.events(), (std::vector<std::string>{"stage pause", "pause on"}));
}

// The close begins just after the first look at the key: the gate it closed is opened again.
TEST_F(GamePauseTest, AGameThatBeginsToCloseAsItIsHeldIsLetGo) {
    Stage stage(stagePath);
    ASSERT_TRUE(stage.ok());
    std::vector<std::string> gated;
    std::unique_ptr<LinuxGamePause> p = make([&gated](bool on) {
        gated.push_back(on ? "on" : "off");
        if (on) property_set("sys.thimsy.game.closing", "1");
        return true;
    });
    p->pause("retroarch", kMenu);
    EXPECT_FALSE(p->paused());
    EXPECT_FALSE(p->held("retroarch"));
    EXPECT_EQ(gated, (std::vector<std::string>{"on", "off"}));
}

TEST_F(GamePauseTest, ResumeTargetResumesOnlyThatGame) {
    // The package filter alone (single-threaded): the race the one-lock
    // resumeTarget fixes is the next test's.
    Stage stage(stagePath);
    ASSERT_TRUE(stage.ok());
    Wire wire(stage);
    std::unique_ptr<LinuxGamePause> p = make(wire.gate());
    p->pause("retroarch", kMenu);
    p->resumeTarget("ppsspp");      // another game: left held
    EXPECT_TRUE(p->paused());
    EXPECT_TRUE(p->held("retroarch"));
    p->resumeTarget("retroarch");
    EXPECT_FALSE(p->paused());
    p->resumeTarget("retroarch");   // nothing outstanding: nothing sent
    EXPECT_EQ(wire.events(), (std::vector<std::string>{"stage pause", "pause on", "pause off", "stage resume"}));
}

TEST_F(GamePauseTest, ResumeTargetRacingAResumeAndPauseOfAnotherGame) {
    // The race resumeTarget's one lock closes: it checked the package under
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
        p->pause("retroarch", kMenu);
        std::atomic<bool> go{false};
        std::vector<std::thread> targeted;
        for (int k = 0; k < 16; ++k)
            targeted.emplace_back([&] {
                while (!go.load(std::memory_order_acquire)) std::this_thread::yield();
                p->resumeTarget("retroarch");
            });
        go.store(true, std::memory_order_release);
        p->resume();
        p->pause("ppsspp", kMenu);
        for (std::thread& th : targeted) th.join();
        EXPECT_TRUE(p->held("ppsspp")) << i;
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
        p->pause("retroarch", kMenu);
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
    p->pause("retroarch", kMenu);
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
    p->pause("retroarch", kMenu);
    p->stopping();
    p->closeGame("retroarch");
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
    p->closeGame("ppsspp");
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
    p->pause("retroarch", kMenu);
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
    p->pause("retroarch", kMenu);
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
    p->pause("ppsspp", kMenu);
    p->abandon(true);
    EXPECT_EQ(wire.events(), (std::vector<std::string>{"stage pause", "pause on", "pause off"}));
}

TEST_F(GamePauseTest, NoStageMeansNoPauseAndNoGate) {
    std::vector<std::string> gated;
    std::unique_ptr<LinuxGamePause> p = make([&gated](bool on) {
        gated.push_back(on ? "on" : "off");
        return true;
    });   // nothing listens at stagePath
    p->pause("ppsspp", kMenu);
    EXPECT_FALSE(p->paused());
    p->resume();
    p->abandon(true);
    p->resumeKept();
    p->recover();
    EXPECT_FALSE(p->paused());
    EXPECT_TRUE(gated.empty());   // an ungated game, as with no stage at all
}

// Connections that fill the backlog of the stage at path, until a connect would wait.
void fillBacklog(const std::string& path, std::vector<int>* fillers) {
    const struct sockaddr_un addr = unixAddr(path);
    bool full = false;
    for (int i = 0; i < 64 && !full; i++) {
        const int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        ASSERT_GE(fd, 0);
        if (connect(fd, reinterpret_cast<const struct sockaddr*>(&addr), sizeof addr) == 0) {
            fillers->push_back(fd);
            continue;
        }
        const int e = errno;
        close(fd);
        ASSERT_TRUE(e == EAGAIN || e == EWOULDBLOCK) << strerror(e);
        full = true;
    }
    ASSERT_TRUE(full);
}

TEST_F(GamePauseTest, ABusyStageDropsThePauseWithoutWaiting) {
    // A stage whose backlog is full: the connect would wait, so the request is dropped at once, the
    // render thread does not stall, and the game is neither held nor gated.
    Stage stage(stagePath, 0);
    ASSERT_TRUE(stage.ok());
    std::vector<int> fillers;
    ASSERT_NO_FATAL_FAILURE(fillBacklog(stagePath, &fillers));
    std::vector<std::string> gated;
    std::unique_ptr<LinuxGamePause> p = make([&gated](bool on) {
        gated.push_back(on ? "on" : "off");
        return true;
    });
    const auto start = std::chrono::steady_clock::now();
    p->pause("retroarch", kMenu);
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
    p->pause("retroarch", kMenu);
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
    EXPECT_TRUE(p->held("retroarch"));
    EXPECT_EQ(gated, (std::vector<std::string>{"on", "off", "on"}));
    for (int fd : fillers) close(fd);
    // The closed fillers: each recv reads the end of the stream, so nothing is recorded.
    EXPECT_TRUE(stage.verbs().empty());
    p->resume();
    EXPECT_FALSE(p->paused());
    EXPECT_EQ(stage.verbs(), (std::vector<std::string>{"resume"}));
    EXPECT_EQ(gated, (std::vector<std::string>{"on", "off", "on", "off"}));
}

TEST_F(GamePauseTest, AResumeIsTriedAgainWhileTheStageIsBusy) {
    // The stage's backlog is full as the menu closes and has room a moment later: the game goes on
    // with that same close of the menu.
    Stage stage(stagePath, 0);
    ASSERT_TRUE(stage.ok());
    std::vector<std::string> gated;
    std::unique_ptr<LinuxGamePause> p = make([&gated](bool on) {
        gated.push_back(on ? "on" : "off");
        return true;
    });
    p->pause("retroarch", kMenu);
    ASSERT_TRUE(p->paused());
    EXPECT_EQ(stage.verbs(), (std::vector<std::string>{"pause"}));
    std::vector<int> fillers;
    ASSERT_NO_FATAL_FAILURE(fillBacklog(stagePath, &fillers));
    std::vector<std::string> heard;
    std::thread room([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        for (int fd : fillers) close(fd);
        heard = stage.verbs();   // takes the closed fillers off the backlog, and maybe the resume already
    });
    p->resume();
    room.join();
    EXPECT_FALSE(p->paused());
    EXPECT_EQ(gated, (std::vector<std::string>{"on", "off"}));
    for (const std::string& verb : stage.verbs()) heard.push_back(verb);
    EXPECT_EQ(heard, (std::vector<std::string>{"resume"}));   // once, whoever read it
}

TEST_F(GamePauseTest, ATooLongPathIsRefused) {
    Options o;
    o.stagePath = std::string(200, 'x');
    std::unique_ptr<LinuxGamePause> p = create(o);
    p->pause("ppsspp", kMenu);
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

// A switch's `status` (OverlayLaunch.cpp) carries more than `park`'s "ok": the answer comes whole.
TEST_F(GamePauseTest, ARequestReadsAnAnswerOverOneHundredBytesWhole) {
    const std::string answer = "state=between rom=/storage/1234-ABCD/ROMs/psx/" + std::string(300, 'x') + " end";
    AnsweringStage stage(stagePath, answer);
    ASSERT_TRUE(stage.ok());
    std::string reply;
    ASSERT_TRUE(requestStageVerb(stagePath, "status", 1000, &reply));
    EXPECT_EQ(reply, answer);
    EXPECT_EQ(stage.got(), "status");
}

// A stage whose backlog is full for a moment still gets the request (a dropped `close keep` would
// refuse the user's switch); one that stays full is given up at the timeout, not later.
TEST_F(GamePauseTest, ARequestWaitsForAFullBacklogWithinItsTimeout) {
    const struct sockaddr_un addr = unixAddr(stagePath);
    const int l = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    ASSERT_GE(l, 0);
    ASSERT_EQ(bind(l, reinterpret_cast<const struct sockaddr*>(&addr), sizeof addr), 0);
    ASSERT_EQ(listen(l, 0), 0);
    std::vector<int> fillers;
    ASSERT_NO_FATAL_FAILURE(fillBacklog(stagePath, &fillers));

    const auto start = std::chrono::steady_clock::now();
    std::string reply;
    EXPECT_FALSE(requestStageVerb(stagePath, "status", 200, &reply));
    const auto took = std::chrono::steady_clock::now() - start;
    EXPECT_GE(took, std::chrono::milliseconds(190));
    EXPECT_LT(took, std::chrono::milliseconds(2000));

    std::atomic<bool> done{false};
    std::thread stage([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        while (!done) {
            const int c = accept4(l, nullptr, nullptr, SOCK_CLOEXEC);
            if (c < 0) return;
            struct pollfd p = {c, POLLIN, 0};
            poll(&p, 1, 200);   // the fillers send nothing
            char buf[64];
            const ssize_t n = recv(c, buf, sizeof buf, MSG_DONTWAIT);
            if (n > 0) {
                EXPECT_EQ(std::string(buf, static_cast<size_t>(n)), "status");
                send(c, "state=gone", 10, MSG_NOSIGNAL);
                done = true;
            }
            close(c);
        }
    });
    EXPECT_TRUE(requestStageVerb(stagePath, "status", 3000, &reply));
    EXPECT_EQ(reply, "state=gone");
    done = true;
    shutdown(l, SHUT_RDWR);
    stage.join();
    close(l);
    unlink(stagePath.c_str());
    for (int fd : fillers) close(fd);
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
    writeLaunch(R"({"rotation":270,"rotation_mode":"none","sdl_program":"0","close":"retroarch"})");
    EXPECT_TRUE(p->turnLive("portrait"));
    EXPECT_EQ(wire.events(), (std::vector<std::string>{"stage ra THIMSY_ROTATION 0"}));
    EXPECT_EQ(lines, (std::vector<std::string>{"rotation 0"}));
    lines.clear();
    // Thimsy's SDL: the new launch rotation on overlay.sock.
    writeLaunch(R"({"rotation":270,"rotation_mode":"sdl","sdl_program":"1","close":"sigterm"})");
    EXPECT_TRUE(p->turnLive("rev_portrait"));
    EXPECT_EQ(lines, (std::vector<std::string>{"rotation 180"}));
    // Auto takes the accelerometer's turn now (IIO-ACCEL's key), Landscape with none published.
    property_set("sys.thimsy.accel.turn", "90");
    EXPECT_TRUE(p->turnLive("auto"));
    EXPECT_EQ(lines.back(), "rotation 180");
    property_set("sys.thimsy.accel.turn", "");
    EXPECT_TRUE(p->turnLive("auto"));
    EXPECT_EQ(lines.back(), "rotation 270");
    // A config program: the hook's fitted copy, by the delta from its launch turn.
    writeLaunch(R"({"rotation":270,"rotation_mode":"config","sdl_program":"0","close":"sigterm"})");
    EXPECT_TRUE(p->turnLive("portrait"));
    EXPECT_EQ(lines.back(), "turn 90");
    EXPECT_TRUE(p->turnLive("landscape"));  // back to the launch orientation: the copy off
    EXPECT_EQ(lines.back(), "turn 0");
    // A monitor is never turned.
    writeLaunch(R"({"rotation":0,"output":"HDMI-A-1","rotation_mode":"sdl","sdl_program":"1"})");
    EXPECT_FALSE(p->turnLive("portrait"));
    // No hook connection (the overlay layer took its sender away): nothing is sent, the next
    // launch turns it.
    writeLaunch(R"({"rotation":270,"rotation_mode":"config","sdl_program":"0","close":"sigterm"})");
    p->setVerbSender(nullptr);
    const size_t before = lines.size();
    EXPECT_FALSE(p->turnLive("portrait"));
    EXPECT_EQ(lines.size(), before);
    unsetenv("THIMSY_LAUNCH_JSON");
}

// The wait of a switch (OverlayLaunch.cpp's closeForSwitch) follows the stage's ladder.
TEST(CloseKeepWait, FollowsTheStagesLadder) {
    using nanolinux::gamepause::closeKeepWaitMs;
    EXPECT_EQ(closeKeepWaitMs(""), 8000);
    EXPECT_EQ(closeKeepWaitMs("status state=between game=0"), 8000);
    EXPECT_EQ(closeKeepWaitMs("status state=running ladder=graceful close_ms=6000 overlay=5"), 8000);
    EXPECT_EQ(closeKeepWaitMs("status state=running ladder=graceful close_ms=3000 overlay=5"), 8000);
    EXPECT_EQ(closeKeepWaitMs("status state=running ladder=graceful close_ms=18000 overlay=5"), 20000);   // Joey64
    EXPECT_EQ(closeKeepWaitMs("status state=running close_ms=63000"), 65000);
    EXPECT_EQ(closeKeepWaitMs("status state=running close_ms=99999999999999999999"), 65000);
    EXPECT_EQ(closeKeepWaitMs("status state=running close_ms="), 8000);
}
