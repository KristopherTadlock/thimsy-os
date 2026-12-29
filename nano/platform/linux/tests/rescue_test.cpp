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
// LinuxActions with fakes, the shared Core run over them with a real heartbeat file, its keys read
// through the real input policy from a stand-in for padd's tap, and SockBackend against a fake hook on
// a real rescue.sock with memfd buffers.

#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "InputPolicy.h"
#include "NanoCpuRaster.h"
#include "NanoRescueCore.h"
#include "NanoRescueInput.h"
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
    std::function<void(bool)> onDrop;   // what the main's input does with the lease, when a test runs one
    bool stageUp = true, sessionUp = true;
    int64_t now = 100000;  // the hold key's clock (Options::nowMs)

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
            return sessionUp;
        };
        o.dropInput = [this](bool on) {
            drops.push_back(on);
            if (onDrop) onDrop(on);
        };
        o.nowMs = [this] { return now; };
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

// The published hold (CU-W40-D13-4): its start timed, a dead padd's or an earlier boot's ignored.
TEST(RescueReaders, ThePublishedHoldIsTimedFromItsStart) {
    EXPECT_EQ(functionHeldMsFrom("98000", 100000), 2000);
    EXPECT_EQ(functionHeldMsFrom("100000", 100000), 0);
    EXPECT_EQ(functionHeldMsFrom("90000", 100000), 10000);   // the recovery hold's age still counts
    EXPECT_EQ(functionHeldMsFrom("89999", 100000), -1);      // older: a dead padd's value
    EXPECT_EQ(functionHeldMsFrom("100001", 100000), -1);     // an earlier boot's clock
    EXPECT_EQ(functionHeldMsFrom("0", 100000), -1);
    EXPECT_EQ(functionHeldMsFrom("", 100000), -1);
    EXPECT_EQ(functionHeldMsFrom("garbage", 100000), -1);
}

// Linux's systemStuck (PLAN D5's ping): the overlay could not answer a summon.
TEST(RescueReaders, SystemStuckIsAnOverlayThatCannotAnswer) {
    nshm::Snapshot hb;
    hb.version = nshm::kVersion;
    hb.pid = 4000;
    const int64_t now = 100000;
    EXPECT_FALSE(systemStuckFrom(hb, false, true, now));   // no heartbeat yet: only the setting acts
    EXPECT_TRUE(systemStuckFrom(hb, true, false, now));    // its writer died
    EXPECT_FALSE(systemStuckFrom(hb, true, true, now));    // alive, hidden, no GPU section
    hb.state = nshm::OverlayState::GpuUnavailable;
    EXPECT_TRUE(systemStuckFrom(hb, true, true, now));
    hb.state = nshm::OverlayState::Hidden;
    hb.gpuOpStartNs = (uint64_t)(now - android::nanostall::kGpuOpMs) * 1000000ull;
    EXPECT_FALSE(systemStuckFrom(hb, true, true, now));    // at the cap, not past it
    hb.gpuOpStartNs = (uint64_t)(now - android::nanostall::kGpuOpMs - 1) * 1000000ull;
    EXPECT_TRUE(systemStuckFrom(hb, true, true, now));     // a GPU section stuck
    // A display change overlapping the section is a pause: it gets the longer cap.
    hb.displayChangeNs = hb.gpuOpStartNs;
    EXPECT_FALSE(systemStuckFrom(hb, true, true, now));
    hb.gpuOpStartNs = (uint64_t)(now - android::nanostall::kDisplayChangeCapMs - 1) * 1000000ull;
    hb.displayChangeNs = hb.gpuOpStartNs;
    EXPECT_TRUE(systemStuckFrom(hb, true, true, now));
    // One that ended long before the section began is none of it: the short cap, so a monitor plugged in
    // once does not slow every later take-over.
    const int64_t start = now - android::nanostall::kGpuOpMs - 1;
    hb.gpuOpStartNs = (uint64_t)start * 1000000ull;
    hb.displayChangeNs = (uint64_t)(start - android::nanostall::kDisplayChangeWindowMs) * 1000000ull;
    EXPECT_FALSE(systemStuckFrom(hb, true, true, now));
    hb.displayChangeNs = (uint64_t)(start - android::nanostall::kDisplayChangeWindowMs - 1) * 1000000ull;
    EXPECT_TRUE(systemStuckFrom(hb, true, true, now));
}

// What thimsy-rescue runs with on a device where no test's function stands in.
TEST(RescueReaders, TheDefaultsReadTheRealSystem) {
    const Options o = withDefaults(Options());
    EXPECT_TRUE(o.alive((int)getpid()));
    EXPECT_FALSE(o.alive(1));   // never the game's or the overlay's
    EXPECT_FALSE(o.alive(0));
    EXPECT_FALSE(o.alive(-1));
    const std::string path = tempDir() + "/launch.json";
    std::string text = "left";
    EXPECT_FALSE(o.readFile(path, &text));
    FILE* f = fopen(path.c_str(), "w");
    ASSERT_NE(f, nullptr);
    fputs("{\"rom\":\"/a\"}\n", f);
    fclose(f);
    EXPECT_TRUE(o.readFile(path, &text));
    EXPECT_EQ(text, "{\"rom\":\"/a\"}\n");
    EXPECT_EQ(o.heartbeatPath, nshm::kHeartbeatPath);
    const int64_t before = MonoClock().nowMs();
    EXPECT_GE(o.nowMs(), before);   // the hold key's clock is the loop's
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
    EXPECT_TRUE(in.focus.nativeSession);
    EXPECT_EQ(in.nativePid, 777);
    EXPECT_EQ(in.romPath, "/storage/roms/snes/Mario.sfc");
    EXPECT_EQ(in.gameName, "");   // named by its ROM, not by the emulator's definition
    EXPECT_TRUE(in.appLaunched);
    EXPECT_TRUE(in.fgPublished);
    EXPECT_TRUE(in.screenOn);
    EXPECT_TRUE(in.overlayAlive);
    EXPECT_FALSE(in.forced);

    const nfocus::Focus focus = nfocus::resolve(in.focus);
    EXPECT_EQ(focus.kind, nfocus::FocusKind::NativeGame);
    EXPECT_TRUE(env.targetAlive(focus, 777));
    EXPECT_FALSE(env.targetAlive(nfocus::Focus(), 777));   // nothing in front, whatever pid is given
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
    EXPECT_FALSE(in.focus.nativeSession);
    EXPECT_EQ(in.nativePid, 0);
    EXPECT_FALSE(in.appLaunched);
    f.props[kGamePidKey] = "900";   // the game exited, the key not cleared yet
    in = env.read();
    EXPECT_FALSE(in.focus.nativeSession);
}

TEST(RescueEnv, WhileTheOverlayStartsOnlyTheSettingActsOnASummon) {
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

// The hold padd publishes, timed by the Env, with a summon during it and the stuck verdict.
TEST(RescueEnv, ThePublishedHoldIsTimedAndASummonDuringItIsSeen) {
    const std::string dir = tempDir();
    Fakes f;
    const Options o = f.options(dir + "/hb");
    nshm::OverlayHeartbeat* hb = writeHeartbeat(dir + "/hb", 4000);
    ASSERT_NE(hb, nullptr);
    f.alivePids = {4000};
    LinuxEnv env(o);
    nrc::Inputs in = env.read();
    EXPECT_EQ(in.functionHeldMs, 0);
    EXPECT_FALSE(in.summonDuringHold);
    EXPECT_FALSE(in.systemStuck);

    f.props[kFnHoldKey] = std::to_string(f.now - 1500);
    in = env.read();
    EXPECT_EQ(in.functionHeldMs, 1500);
    EXPECT_FALSE(in.summonDuringHold);
    // A summon during the hold: padd answered it, so it is not D5's.
    f.props[kShowOverlayKey] = "1";
    in = env.read();
    EXPECT_TRUE(in.summonDuringHold);
    f.props[kShowOverlayKey] = "0";
    in = env.read();
    EXPECT_TRUE(in.summonDuringHold);   // latched until the hold ends
    f.props[kFnHoldKey] = "0";
    in = env.read();
    EXPECT_EQ(in.functionHeldMs, 0);
    EXPECT_FALSE(in.summonDuringHold);

    // The overlay dies: the next hold is one nothing can answer.
    f.alivePids = {};
    f.props[kFnHoldKey] = std::to_string(f.now - 2000);
    in = env.read();
    EXPECT_EQ(in.functionHeldMs, 2000);
    EXPECT_TRUE(in.systemStuck);
    nshm::unmap(hb);
}

// A hold first read in the millisecond it began is a hold already: a summon at the next read is its own.
TEST(RescueEnv, ASummonRightAfterTheHoldBeganIsDuringIt) {
    const std::string dir = tempDir();
    Fakes f;
    const Options o = f.options(dir + "/hb");
    nshm::OverlayHeartbeat* hb = writeHeartbeat(dir + "/hb", 4000);
    ASSERT_NE(hb, nullptr);
    f.alivePids = {4000};
    LinuxEnv env(o);
    f.props[kFnHoldKey] = std::to_string(f.now);
    nrc::Inputs in = env.read();
    EXPECT_EQ(in.functionHeldMs, 0);
    EXPECT_FALSE(in.summonDuringHold);
    f.now += 100;
    f.props[kShowOverlayKey] = "1";
    in = env.read();
    EXPECT_EQ(in.functionHeldMs, 100);
    EXPECT_TRUE(in.summonDuringHold);
    nshm::unmap(hb);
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
    // Not one of the three says it was done.
    EXPECT_EQ(a.suspend(game, 7), nrc::CallResult::TimedOut);
    EXPECT_EQ(a.resume(game, 7), nrc::CallResult::TimedOut);
    EXPECT_EQ(a.terminate(game, 7), nrc::CallResult::TimedOut);
    EXPECT_FALSE(f.logs.empty());
    EXPECT_TRUE(a.killDirect(game, 7));
    f.sessionUp = false;
    EXPECT_FALSE(a.killDirect(game, 7));
    EXPECT_EQ(f.session, (std::vector<std::string>{"quit-game", "quit-game"}));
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

// padd's summon keys stay set in the store: the menu's close clears both, also where Android keeps
// show_overlay for an overlay that is Nano's home (false), which Linux has none of.
TEST(RescueActions, ClosingClearsTheSummonKeys) {
    Fakes f;
    const Options o = f.options("/nonexistent");
    LinuxActions a(o);
    f.props[kQsSummonKey] = "1";
    f.props[kShowOverlayKey] = "1";
    a.clearSummon(false);
    EXPECT_EQ(f.props[kQsSummonKey], "0");
    EXPECT_EQ(f.props[kShowOverlayKey], "0");
    f.props[kQsSummonKey] = "2";
    f.props[kShowOverlayKey] = "1";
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

// The core over the Linux side with a game (777) and a live overlay (4000).
struct CoreRig {
    const std::string dir = tempDir();
    Fakes f;
    const Options o = f.options(dir + "/hb");
    nshm::OverlayHeartbeat* hb = writeHeartbeat(dir + "/hb", 4000);
    FakeClock clock;
    FakeSurface surface;
    LinuxEnv env{o};
    LinuxActions actions{o};
    android::nanoraster::BitmapText text;
    nrc::Core core{clock, surface, env, actions, text, nullptr};

    CoreRig() {
        f.alivePids = {4000, 777};
        f.props[kGamePidKey] = "777";
    }
    ~CoreRig() {
        if (hb) nshm::unmap(hb);
    }
    CoreRig(const CoreRig&) = delete;
    CoreRig& operator=(const CoreRig&) = delete;
    // padd's Quick Menu summon, seen at the next tick.
    void summon() {
        f.props[kQsSummonKey] = "1";
        f.props[kShowOverlayKey] = "1";
        core.tick();
    }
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

namespace {

// Close Game, then Right to Yes and A: what closes the game from the menu's first row.
void closeTheGame(nrc::Core& core) {
    using android::nanoconfirm::Key;
    core.key(Key::A);
    core.key(Key::Right);
    core.key(Key::A);
}

}  // namespace

// Close Game ends the game through the stage and leaves nothing up for the home that starts next: a
// show_overlay left at 1 keeps it from drawing for about a second and a half.
TEST(RescueCore, CloseGameEndsTheGameAndLeavesNoSummonForTheHome) {
    CoreRig r;
    ASSERT_NE(r.hb, nullptr);
    r.f.props[kForcedKey] = "1";
    r.core.tick();
    r.summon();
    ASSERT_TRUE(r.core.shown());
    closeTheGame(r.core);
    EXPECT_FALSE(r.core.shown());
    EXPECT_FALSE(r.surface.shown);
    EXPECT_EQ(r.f.stage, (std::vector<std::string>{"rescue-active 1", "pause rescue", "close now",
                                                   "rescue-active 0"}));
    EXPECT_TRUE(r.f.session.empty());
    EXPECT_EQ(r.f.props[kShowOverlayKey], "0");
    EXPECT_EQ(r.f.props[kQsSummonKey], "0");
    EXPECT_EQ(r.f.props[kRescueActiveKey], "0");
}

// The stage does not answer: the session is asked to close the game. When that cannot be asked either,
// the game still runs, so the menu stays up with every row, not gone over a game left paused.
TEST(RescueCore, AGameNobodyCouldCloseLeavesTheMenuUp) {
    CoreRig r;
    ASSERT_NE(r.hb, nullptr);
    r.f.props[kForcedKey] = "1";
    r.core.tick();
    r.summon();
    ASSERT_TRUE(r.core.shown());
    r.f.stageUp = false;
    r.f.sessionUp = false;
    closeTheGame(r.core);
    EXPECT_TRUE(r.core.shown());
    EXPECT_EQ(r.f.session, (std::vector<std::string>{"quit-game"}));
    EXPECT_EQ(r.f.props[kRescueActiveKey], "1");
    // The session is back: the same row closes the game through it.
    r.f.sessionUp = true;
    closeTheGame(r.core);
    EXPECT_FALSE(r.core.shown());
    EXPECT_EQ(r.f.session, (std::vector<std::string>{"quit-game", "quit-game"}));
}

// The overlay died under the game: a summon opens the CPU menu. After its Close the overlay has 5 s to
// come back, and then the stage is asked for a new one and the pad is given back.
TEST(RescueCore, ADeadOverlayOpensTheMenuAndIsRestartedAfterTheClose) {
    CoreRig r;
    ASSERT_NE(r.hb, nullptr);
    r.f.alivePids = {777};
    r.core.tick();
    EXPECT_FALSE(r.core.shown());
    r.summon();
    ASSERT_TRUE(r.core.shown());
    EXPECT_EQ(r.core.reason(), android::nanostall::Verdict::OverlayDead);
    closeTheGame(r.core);
    ASSERT_FALSE(r.core.shown());
    r.f.alivePids = {};   // the game is gone
    r.clock.now += nrc::kRecoverMs - 1;
    r.core.tick();
    EXPECT_EQ(r.f.stage.back(), "rescue-active 0");
    r.clock.now += 1;
    r.core.tick();
    EXPECT_EQ(r.f.stage.back(), "overlay-reset");
    EXPECT_EQ(r.f.drops, (std::vector<bool>{true, false}));
    EXPECT_FALSE(r.core.shown());
}

namespace {

// The core beside an overlay of this launch that has written no heartbeat (the stage removed the last one).
struct StartingRig {
    const std::string dir = tempDir();
    Fakes f;
    const Options o = f.options(dir + "/hb");
    FakeClock clock;
    FakeSurface surface;
    LinuxEnv env{o};
    LinuxActions actions{o};
    android::nanoraster::BitmapText text;
    nrc::Core core{clock, surface, env, actions, text, nullptr};

    StartingRig() {
        f.alivePids = {777};
        f.props[kGamePidKey] = "777";
        advance(0);
    }
    StartingRig(const StartingRig&) = delete;
    StartingRig& operator=(const StartingRig&) = delete;
    void advance(int64_t ms) {
        clock.now += ms;
        f.now = clock.now;
        core.tick();
    }
    void press() {
        f.props[kQsSummonKey] = "1";
        f.props[kShowOverlayKey] = "1";
    }
};

}  // namespace

// The function button tapped as a game starts: the summon waits for the overlay, which answers it.
TEST(RescueCore, ASummonWhileTheOverlayStartsIsLeftToIt) {
    StartingRig r;
    r.press();
    r.advance(300);
    EXPECT_FALSE(r.core.shown());
    nshm::OverlayHeartbeat* hb = writeHeartbeat(r.dir + "/hb", 4000);
    ASSERT_NE(hb, nullptr);
    r.f.alivePids = {4000, 777};
    r.advance(100);
    EXPECT_FALSE(r.core.shown());
    nshm::gpuEnd(hb, (uint64_t)r.clock.now * 1000000, true);   // its menu's first frame
    r.advance(100);
    r.advance(kFirstHeartbeatMs);
    EXPECT_FALSE(r.core.shown());
    EXPECT_TRUE(r.f.stage.empty());
    nshm::unmap(hb);
}

// The overlay ended before its first heartbeat, or hangs in its EGL start: nobody else answers the summon.
TEST(RescueCore, ASummonIsAnsweredWhenTheOverlayNeverComesUp) {
    StartingRig r;
    r.press();
    r.advance(kFirstHeartbeatMs - 1);
    EXPECT_FALSE(r.core.shown());
    r.advance(1);
    ASSERT_TRUE(r.core.shown());
    EXPECT_EQ(r.core.reason(), android::nanostall::Verdict::OverlayDead);
    r.core.key(android::nanoconfirm::Key::Function);   // Resume
    EXPECT_FALSE(r.core.shown());
    r.advance(100);
    EXPECT_FALSE(r.core.shown());
    r.press();   // later in the game it waits for nothing
    r.advance(100);
    EXPECT_TRUE(r.core.shown());
}

// The same overlay with the function button held and no summon.
TEST(RescueCore, AHoldIsAnsweredWhenTheOverlayNeverComesUp) {
    StartingRig r;
    r.f.props[kFnHoldKey] = std::to_string(r.clock.now + kFirstHeartbeatMs - 2500);
    r.advance(kFirstHeartbeatMs - 1);
    EXPECT_FALSE(r.core.shown());   // held 2 s, but the overlay may still come
    r.advance(1);
    ASSERT_TRUE(r.core.shown());
    EXPECT_EQ(r.core.reason(), android::nanostall::Verdict::HoldNoSummon);
}

// Restart and Power Off, each after its Yes, are the session's requests: the third and the last row.
TEST(RescueCore, RestartAndPowerOffAreAskedOfTheSessionAfterYes) {
    using android::nanoconfirm::Key;
    CoreRig r;
    ASSERT_NE(r.hb, nullptr);
    r.f.props[kForcedKey] = "1";
    r.core.tick();
    r.summon();
    ASSERT_TRUE(r.core.shown());
    for (Key k : {Key::Down, Key::Down, Key::A, Key::A}) r.core.key(k);   // the dialog opens on No
    EXPECT_TRUE(r.f.session.empty());
    for (Key k : {Key::A, Key::Right, Key::A}) r.core.key(k);
    EXPECT_EQ(r.f.session, (std::vector<std::string>{"reboot"}));
    for (Key k : {Key::Down, Key::A, Key::Right, Key::A}) r.core.key(k);
    EXPECT_EQ(r.f.session, (std::vector<std::string>{"reboot", "poweroff"}));
}

// rescue_main's tap is leased only while the menu is up, so its decoder sees nothing between menus.
// A button or direction still down when a lease ends (Function held while B closes the menu, the
// hat held right) must not carry into the next menu: TapKeys forgets the tap at each lease start,
// so the next menu's fresh Function press and release is Resume, and the next push is a key, as
// on Android, whose decoder sees every release.
TEST(RescueCore, ANewTapLeaseForgetsWhatTheLastLeftDown) {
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
    namespace nri = android::nanorescueinput;
    using android::nanoconfirm::Key;
    constexpr int kFnCode = 0x44;   // KEY_F10, a function code for the decoder
    TapKeys tap([](int c) { return c == kFnCode; }, [](int) { return false; });
    // As rescue_main reads the tap: the lease follows the menu (setDropInput), read only while held.
    auto feed = [&](int type, int code, int value) -> std::optional<Key> {
        tap.leased(core.shown());
        if (!core.shown()) return std::nullopt;   // no lease: padd sends the tap nothing
        const auto key = tap.key(type, code, value, clock.now, clock.now, core.shown(), core.openedAtMs());
        if (key) core.key(*key);
        return key;
    };
    auto is = [](std::optional<Key> k, Key want) { return k.has_value() && *k == want; };
    auto summon = [&] {
        f.props[kQsSummonKey] = "1";
        f.props[kShowOverlayKey] = "1";
        core.tick();
    };
    core.tick();
    summon();
    ASSERT_TRUE(core.shown());
    clock.now += 200;
    // Function and the hat pushed right, both held while B closes the menu.
    EXPECT_FALSE(feed(nri::kEvKey, kFnCode, 1).has_value());
    EXPECT_TRUE(is(feed(nri::kEvAbs, nri::kAbsHat0X, 1), Key::Right));
    clock.now += 200;
    EXPECT_TRUE(is(feed(nri::kEvKey, nri::kBtnB, 1), Key::B));   // Resume
    ASSERT_FALSE(core.shown());
    tap.leased(false);   // the lease given back; both releases go to the game
    clock.now += 500;
    core.tick();
    summon();
    ASSERT_TRUE(core.shown());
    clock.now += 200;
    // The hat pushed right again: a key, not the old push still held.
    EXPECT_TRUE(is(feed(nri::kEvAbs, nri::kAbsHat0X, 1), Key::Right));
    EXPECT_TRUE(core.shown());
    // A fresh Function press and release in this menu is Resume, not the last menu's press.
    EXPECT_FALSE(feed(nri::kEvKey, kFnCode, 1).has_value());
    clock.now += 100;
    EXPECT_TRUE(is(feed(nri::kEvKey, kFnCode, 0), Key::Function));
    EXPECT_FALSE(core.shown());
    nshm::unmap(hb);
}

// padd keeps the function button's own key from every menu: a tap of it with a menu up reaches the tap
// as a Quick Menu summon record, after the summon keys. The CPU menu closes on it, as on Android, and
// the keys that came with it open nothing.
TEST(RescueCore, ATapOfTheFunctionButtonClosesTheMenu) {
    using android::nanoconfirm::Key;
    using thimsy::padd::kTapSummonRecord;
    CoreRig r;
    ASSERT_NE(r.hb, nullptr);
    r.f.props[kForcedKey] = "1";
    r.core.tick();
    r.summon();
    ASSERT_TRUE(r.core.shown());
    TapKeys tap([](int) { return false; }, [](int) { return false; });
    tap.leased(true);
    const int64_t opened = r.core.openedAtMs();
    r.clock.now += 300;
    const int64_t now = r.clock.now;
    // The other two summons (Applications, the button map) are nothing in this menu, and one from
    // before it opened is the one that opened it.
    EXPECT_FALSE(tap.key(kTapSummonRecord, 2, 1, now, now, true, opened).has_value());
    EXPECT_FALSE(tap.key(kTapSummonRecord, 3, 2, now, now, true, opened).has_value());
    EXPECT_FALSE(tap.key(kTapSummonRecord, 1, 3, now, opened - 1, true, opened).has_value());
    r.f.props[kQsSummonKey] = "1";
    r.f.props[kShowOverlayKey] = "1";
    const auto key = tap.key(kTapSummonRecord, 1, 4, now, now, r.core.shown(), opened);
    ASSERT_TRUE(key.has_value());
    EXPECT_TRUE(*key == Key::Function);
    r.core.key(*key);
    EXPECT_FALSE(r.core.shown());
    EXPECT_EQ(r.f.stage, (std::vector<std::string>{"rescue-active 1", "pause rescue", "resume rescue",
                                                   "rescue-active 0"}));
    for (int i = 0; i < 3; i++) {
        r.clock.now += 100;
        r.core.tick();
        EXPECT_FALSE(r.core.shown()) << "tick " << i;
    }
    EXPECT_FALSE(tap.key(kTapSummonRecord, 1, 5, now, now, r.core.shown(), opened).has_value());
}

namespace {

// padd's side of its tap: one client at a time, packets of its 8-byte records.
struct FakePadd {
    struct Record {
        uint16_t type, code;
        int32_t value;
    };
    static_assert(sizeof(Record) == 8, "padd's TapRecord is 8 bytes");
    int listener = -1, client = -1;

    explicit FakePadd(const std::string& path) {
        struct sockaddr_un a;
        memset(&a, 0, sizeof a);
        a.sun_family = AF_UNIX;
        strncpy(a.sun_path, path.c_str(), sizeof a.sun_path - 1);
        listener = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (bind(listener, (struct sockaddr*)&a, sizeof a) != 0 || listen(listener, 4) != 0) {
            close(listener);
            listener = -1;
        }
    }
    ~FakePadd() {
        if (client >= 0) close(client);
        if (listener >= 0) close(listener);
    }
    FakePadd(const FakePadd&) = delete;
    FakePadd& operator=(const FakePadd&) = delete;
    // The connection made since the last one; false: none was.
    bool accept() {
        if (client >= 0) close(client);
        client = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
        return client >= 0;
    }
    // The next request, "" when none waits.
    std::string asked() {
        char t[64];
        const ssize_t n = recv(client, t, sizeof t, MSG_DONTWAIT);
        return n > 0 ? std::string(t, (size_t)n) : std::string();
    }
    bool send(const std::vector<Record>& batch) {
        const size_t size = batch.size() * sizeof(Record);
        return ::send(client, batch.data(), size, MSG_NOSIGNAL) == (ssize_t)size;
    }
};

}  // namespace

// The menu opens while padd restarts: the pad stays with the game at that moment, and the loop's next
// pass with padd back takes it, so the menu is never up without its controls. The keys then come
// through the policy, a keyboard's Escape and the function button's summon record alike.
TEST(RescueCore, AMenuOpenedWhilePaddWasAwayTakesThePadOnceItIsBack) {
    using thimsy::padd::kTapPadRecord;
    using thimsy::padd::kTapSummonRecord;
    CoreRig r;
    ASSERT_NE(r.hb, nullptr);
    const std::string path = r.dir + "/padd-tap.sock";
    nanolinux::input::Options tap;
    tap.tapPath = path;
    nanolinux::input::LinuxInputPolicy input(tap);
    r.f.onDrop = [&input](bool on) { input.silenceGamePad(on); };
    r.f.props[kForcedKey] = "1";
    TapKeys keys([](int) { return false; }, [](int) { return false; });
    std::vector<struct input_event> events;
    MonoClock mono;   // the policy stamps events with the real clock, so the menu opens by it
    auto pass = [&] { readMenuKeys(input, keys, r.core, mono.nowMs(), &events); };

    r.clock.now = mono.nowMs();
    r.core.tick();
    r.summon();
    ASSERT_TRUE(r.core.shown());
    pass();
    EXPECT_FALSE(input.silenced());   // no padd yet
    FakePadd padd(path);
    ASSERT_GE(padd.listener, 0);
    pass();
    EXPECT_TRUE(input.silenced());
    ASSERT_TRUE(padd.accept());
    EXPECT_EQ(padd.asked(), thimsy::padd::kTapLeaseOn);
    ASSERT_TRUE(padd.send({{kTapPadRecord, 0, 0}, {EV_KEY, KEY_ESC, 1}, {EV_SYN, SYN_REPORT, 0}}));
    pass();
    EXPECT_FALSE(r.core.shown());   // Escape is Resume, and the pad goes back
    EXPECT_EQ(padd.asked(), thimsy::padd::kTapLeaseOff);
    EXPECT_FALSE(input.silenced());

    // With padd there the next menu has the pad from its open.
    r.clock.now = mono.nowMs();
    r.core.tick();
    r.summon();
    ASSERT_TRUE(r.core.shown());
    EXPECT_TRUE(input.silenced());
    ASSERT_TRUE(padd.accept());
    EXPECT_EQ(padd.asked(), thimsy::padd::kTapLeaseOn);
    ASSERT_TRUE(padd.send({{kTapPadRecord, 1, 0}, {kTapSummonRecord, 1, 1}, {EV_SYN, SYN_REPORT, 0}}));
    pass();
    EXPECT_FALSE(r.core.shown());
    EXPECT_FALSE(input.silenced());
}

// PLAN D5 on Linux (CU-W40-D13-4): the function button held 2 s with no summon opens the CPU menu
// only when the overlay could not answer one. A healthy overlay answers the hold itself (the
// Quick Menu on release, the hold to quit at 3 s, both padd's), so the hold alone opens nothing.
TEST(RescueCore, AHeldFunctionButtonOpensTheCpuMenuOnlyWhenTheOverlayCannotAnswer) {
    const std::string dir = tempDir();
    Fakes f;
    const Options o = f.options(dir + "/hb");
    nshm::OverlayHeartbeat* hb = writeHeartbeat(dir + "/hb", 4000);
    ASSERT_NE(hb, nullptr);
    f.alivePids = {4000, 777};
    f.props[kGamePidKey] = "777";
    FakeClock clock;
    FakeSurface surface;
    LinuxEnv env(o);
    LinuxActions actions(o);
    android::nanoraster::BitmapText text;
    nrc::Core core(clock, surface, env, actions, text, nullptr);
    auto advance = [&](int64_t ms) {
        clock.now += ms;
        f.now = clock.now;
        core.tick();
    };
    core.tick();
    EXPECT_FALSE(core.shown());

    // Healthy: held past 2 s, nothing opens.
    f.props[kFnHoldKey] = std::to_string(clock.now);
    advance(2000);
    EXPECT_FALSE(core.shown());
    advance(900);
    EXPECT_FALSE(core.shown());
    f.props[kFnHoldKey] = "0";
    advance(100);

    // The overlay is dead: the same hold opens the CPU menu at 2 s, with no summon at all.
    f.alivePids = {777};
    // The release goes through the shared composition both loops use
    // (nanorescueinput::menuKey): a decoder that saw this press, as
    // Android's evdev loop always does, and rescue_main's TapKeys, whose tap
    // is leased only from the open, so it never saw the press.
    namespace nri = android::nanorescueinput;
    constexpr int kFnCode = 0x44;   // KEY_F10, a function code for the decoder
    nri::Decoder seen([](int c) { return c == kFnCode; }, [](int) { return false; });
    TapKeys unseen([](int c) { return c == kFnCode; }, [](int) { return false; });
    // Each event stamped when it happened (evMs) and read a little later
    // (nowMs), as a loop busy in a tick reads it.
    auto feedSeen = [&](int value) {
        const auto key = nri::menuKey(seen, 0, nri::kEvKey, kFnCode, value, clock.now + 5, clock.now,
                                      core.shown(), core.openedAtMs());
        if (key) core.key(*key);
        return key;
    };
    auto feedUnseen = [&](int value) {
        unseen.leased(core.shown());
        const auto key = unseen.key(nri::kEvKey, kFnCode, value, clock.now + 5, clock.now, core.shown(),
                                    core.openedAtMs());
        if (key) core.key(*key);
        return key;
    };
    EXPECT_FALSE(feedSeen(1).has_value());
    f.props[kFnHoldKey] = std::to_string(clock.now);
    advance(1999);
    EXPECT_FALSE(core.shown());
    advance(1);
    ASSERT_TRUE(core.shown());
    EXPECT_EQ(core.reason(), android::nanostall::Verdict::HoldNoSummon);
    EXPECT_EQ(f.props[kRescueActiveKey], "1");
    EXPECT_EQ(f.stage, (std::vector<std::string>{"rescue-active 1", "pause rescue"}));
    // Letting go does not close it: the release of the press that opened it
    // is not Resume, fed through the decoder and forMenu as rescue_main
    // feeds it, both where the decoder saw the press (forMenu refuses a
    // press from before the open) and where it never did (the tap lease
    // starts with the menu, so the release is a key for nobody).
    f.props[kFnHoldKey] = "0";
    advance(100);
    EXPECT_FALSE(feedSeen(0).has_value());   // refused: the press began before the open
    EXPECT_GE(seen.releasedPressMs(), 0);
    EXPECT_TRUE(core.shown());
    EXPECT_FALSE(feedUnseen(0).has_value());  // a key for nobody: the press was never seen
    EXPECT_TRUE(core.shown());
    // A fresh press and release after the open is Resume and closes it, so
    // the releases above were refused, not merely unheard.
    EXPECT_FALSE(feedSeen(1).has_value());
    advance(100);
    ASSERT_TRUE(feedSeen(0).has_value());
    EXPECT_FALSE(core.shown());
    nshm::unmap(hb);
}

// A summon during the hold means padd answered it: that hold never takes over, even if the overlay
// dies while the button is still down. The next clean hold does.
TEST(RescueCore, ASummonDuringTheHoldIsNotATakeOver) {
    const std::string dir = tempDir();
    Fakes f;
    const Options o = f.options(dir + "/hb");
    nshm::OverlayHeartbeat* hb = writeHeartbeat(dir + "/hb", 4000);
    ASSERT_NE(hb, nullptr);
    f.alivePids = {4000, 777};
    f.props[kGamePidKey] = "777";
    FakeClock clock;
    FakeSurface surface;
    LinuxEnv env(o);
    LinuxActions actions(o);
    android::nanoraster::BitmapText text;
    nrc::Core core(clock, surface, env, actions, text, nullptr);
    auto advance = [&](int64_t ms) {
        clock.now += ms;
        f.now = clock.now;
        core.tick();
    };
    core.tick();
    f.props[kFnHoldKey] = std::to_string(clock.now);
    advance(1000);
    f.props[kQsSummonKey] = "1";
    f.props[kShowOverlayKey] = "1";
    advance(50);
    nshm::gpuEnd(hb, (uint64_t)clock.now * 1000000, true);   // the overlay drew: summon answered
    advance(50);
    f.props[kShowOverlayKey] = "0";
    f.props[kQsSummonKey] = "0";
    advance(50);
    EXPECT_FALSE(core.shown());
    f.alivePids = {777};   // the overlay dies with the button still down, past 2 s of hold
    advance(1500);
    EXPECT_FALSE(core.shown());
    // A fresh hold takes over.
    f.props[kFnHoldKey] = "0";
    advance(100);
    f.props[kFnHoldKey] = std::to_string(clock.now);
    advance(2000);
    EXPECT_TRUE(core.shown());
    EXPECT_EQ(core.reason(), android::nanostall::Verdict::HoldNoSummon);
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
    EXPECT_EQ(geometryOf(Hello{640, 480, 180}).rot, 180);
    EXPECT_TRUE(parseHello("hello 640 480 180\r\n", &h));
    EXPECT_EQ(h.rot, 180);
    EXPECT_TRUE(parseHello("hello 16384 1 0", &h));
    EXPECT_TRUE(parsePresented("presented 0", &idx));
    EXPECT_EQ(idx, 0);
}

// The hook lives in the game's process, so what it says is checked: a turn that is none, a line shorter
// than its pixels (painting would run past the buffer), a buffer that does not exist.
TEST(RescueWire, WhatNoHookSaysIsRefused) {
    for (const char* m : {"hello 640 480 45", "hello 640 480 999", "hello 0 480 0", "hello 640 0 0",
                          "hello 16385 480 0", "hello 640 480 0 1", "hello 640  480 0", "helloo 640 480 0", "hello",
                          ""}) {
        Hello h;
        EXPECT_FALSE(parseHello(m, &h)) << m;
    }
    for (const char* m : {"buffers 640 480 2559", "buffers 0 480 2560", "buffers 640 0 2560",
                          "buffers 640 480 2560 1", "buffers 640 480 65537"}) {
        Buffers b;
        EXPECT_FALSE(parseBuffers(m, &b)) << m;
    }
    for (const char* m : {"presented 2", "presented 99", "presented -1", "presented 0 1"}) {
        int idx = -1;
        EXPECT_FALSE(parsePresented(m, &idx)) << m;
        EXPECT_EQ(idx, -1) << m;
    }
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
    // The other side closed the connection (hear() reads that as "", as it does a silent one).
    bool closed(int waitMs = 2000) {
        struct timeval tv = {waitMs / 1000, (waitMs % 1000) * 1000};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        char t[128];
        return recv(fd, t, sizeof t, 0) == 0;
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
    EXPECT_TRUE(first.closed());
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

namespace {

// This process's open descriptors.
int openFds() {
    DIR* d = opendir("/proc/self/fd");
    if (!d) return -1;
    int n = 0;
    while (readdir(d)) n++;
    closedir(d);
    return n;
}

}  // namespace

// Buffers of another size than the hook's hello (an answer from before a mode change) are not painted
// into, and their descriptors are closed; the right ones afterwards are taken.
TEST(RescueSock, BuffersOfAnotherSizeThanTheHelloAreRefused) {
    const std::string path = tempDir() + "/rescue.sock";
    SockBackend backend(path);
    ASSERT_TRUE(backend.ok());
    FakeHook hook;
    ASSERT_TRUE(hook.connect(path));
    hook.say("hello 320 240 0");
    backend.pump(500);
    backend.pump(100);
    hook.sendBuffers(240, 320);
    const int before = openFds();
    ASSERT_GT(before, 0);
    backend.pump(500);
    EXPECT_EQ(openFds(), before);
    EXPECT_EQ(mappingsOf("rescue-buf"), 0);
    EXPECT_TRUE(backend.connected());
    for (int& b : hook.buf) {
        close(b);
        b = -1;
    }
    std::thread answer([&hook] {
        if (hook.hear() == "alloc") hook.sendBuffers(320, 240);
    });
    android::nanoraster::Canvas c;
    ASSERT_TRUE(backend.lock(&c));
    answer.join();
    EXPECT_EQ(c.w, 320);
    EXPECT_EQ(c.h, 240);
}

// The game turns its picture on the same connection: the menu is laid out again, but no display came or
// went, which would give the stall detector its longer cap.
TEST(RescueSock, ANewSizeOnTheSameConnectionIsAMoveNotADisplayChange) {
    const std::string path = tempDir() + "/rescue.sock";
    SockBackend backend(path);
    ASSERT_TRUE(backend.ok());
    FakeHook hook;
    ASSERT_TRUE(hook.connect(path));
    hook.say("hello 320 240 0");
    backend.pump(500);
    backend.pump(100);
    EXPECT_TRUE(backend.follow(true).changed);
    hook.say("hello 240 320 90");
    backend.pump(500);
    const nrc::DisplayCheck d = backend.follow(true);
    EXPECT_FALSE(d.changed);
    EXPECT_TRUE(d.moved);
    EXPECT_EQ(d.g, (nrc::Geometry{240, 320, 90}));
}

// A socket file a killed thimsy-rescue left is replaced, and the program takes its own with it, so the
// hook of the next game finds a server or nothing.
TEST(RescueSock, TheSocketFileIsReplacedAndRemoved) {
    const std::string path = tempDir() + "/rescue.sock";
    FILE* f = fopen(path.c_str(), "w");
    ASSERT_NE(f, nullptr);
    fclose(f);
    {
        SockBackend backend(path);
        ASSERT_TRUE(backend.ok());
        FakeHook hook;
        EXPECT_TRUE(hook.connect(path));
    }
    EXPECT_NE(access(path.c_str(), F_OK), 0);
    EXPECT_FALSE(SockBackend(tempDir() + "/none/rescue.sock").ok());
    EXPECT_FALSE(SockBackend("/tmp/" + std::string(200, 'x')).ok());
}

// The hook answers alloc late (its thread waits behind the stuck game's commit): the menu's one frame is
// dropped, and the buffers' coming asks the core for another. Without that a hung game stayed on
// screen with an invisible menu over it until a key was pressed.
TEST(RescueSock, BuffersThatComeLateAreAMoveSoTheMenuIsPaintedAgain) {
    const std::string path = tempDir() + "/rescue.sock";
    SockBackend backend(path);
    ASSERT_TRUE(backend.ok());
    FakeHook hook;
    ASSERT_TRUE(hook.connect(path));
    hook.say("hello 320 240 90");
    backend.pump(500);
    backend.pump(100);
    EXPECT_TRUE(backend.follow(true).changed);
    android::nanoraster::Canvas c;
    EXPECT_FALSE(backend.lock(&c));   // asked, waited for, not there
    EXPECT_EQ(hook.hear(), "alloc");
    EXPECT_FALSE(backend.follow(true).moved);   // still nothing to paint into
    hook.sendBuffers(320, 240);
    backend.pump(500);
    const nrc::DisplayCheck d = backend.follow(true);
    EXPECT_TRUE(d.moved);
    EXPECT_FALSE(d.changed);   // no display came or went: the stall detector gets no pause
    EXPECT_EQ(d.g, (nrc::Geometry{320, 240, 90}));
    EXPECT_FALSE(backend.follow(true).moved);   // once
    ASSERT_TRUE(backend.lock(&c));
    backend.post();
    EXPECT_EQ(hook.hear(), "frame 0");   // the first line since alloc: it was asked for once
    EXPECT_FALSE(backend.follow(true).moved);
}

// The menu's opens on the wire, through the render thread as in the program. The first after the game
// started asks for the buffers: a hook slow to make them delays the show by kAllocWaitMs at most, and
// their coming asks for the lost frame again. Later opens send the frame and then the show, as the hook
// expects (libthimsy-plane core/menu.c, tp_menu_rescue_frame).
TEST(RescueSock, TheMenuIsShownWithItsFrameAndAlsoWhenTheBuffersAreLate) {
    const std::string path = tempDir() + "/rescue.sock";
    SockBackend backend(path);
    ASSERT_TRUE(backend.ok());
    FakeHook hook;
    ASSERT_TRUE(hook.connect(path));
    hook.say("hello 320 240 0");
    nrc::AsyncSurface surface(backend, nrc::Geometry());
    const auto waitFor = [](const std::function<bool()>& pred) {
        for (int i = 0; i < 600 && !pred(); i++) usleep(5000);
        return pred();
    };
    ASSERT_TRUE(waitFor([&] {
        int w = 0, h = 0;
        surface.logicalSize(&w, &h);
        return w == 320 && h == 240;
    }));
    const uint64_t moves = surface.layerMoves();
    const auto paint = [&surface] {
        android::nanoraster::Canvas c;
        if (!surface.lock(&c, {})) return false;
        surface.post();
        return true;
    };
    ASSERT_TRUE(paint());
    surface.show(true);
    EXPECT_EQ(hook.hear(), "alloc");
    EXPECT_EQ(hook.hear(), "show");   // not answered in time: shown all the same
    hook.sendBuffers(320, 240);
    ASSERT_TRUE(waitFor([&] { return surface.layerMoves() > moves; }));
    ASSERT_TRUE(paint());   // as the core does for a move
    EXPECT_EQ(hook.hear(), "frame 0");
    surface.show(false);
    EXPECT_EQ(hook.hear(), "hide");
    ASSERT_TRUE(paint());
    surface.show(true);
    EXPECT_EQ(hook.hear(), "frame 1");
    EXPECT_EQ(hook.hear(), "show");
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
