// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// DUAL-1: core/DualScreen.h's rule, and the DualScreen module on libthimsy's fake card
// (testing/fake_kms.h): the first lease as the test, Cap::DualScreen and main_now, and a launch's two leases, given to
// the launch's children through the module host (Module::launchFds) and taken back at its end.
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "core/DualScreen.h"
#include "core/Module.h"
#include "core/Requests.h"
#include "fake_kms.h"
#include "gtest/gtest.h"
#include "modules/DualScreen.h"
#include "modules/ShaderPreload.h"
#include "session_sys_fake.h"
#include "thimsy/atomic_file.h"
#include "thimsy/uevent.h"

namespace thimsy {
namespace session {
namespace {

using sessionsys_test::FakeServices;
using testing::FakeKms;

// ---- The rule ------------------------------------------------------------------------------------

DualFacts facts() {
    DualFacts f;
    f.mode = "dual";
    f.leasesWork = true;
    f.nanoTwoScreens = true;
    f.listed = {{"HDMI-A-1", "hdmi"}};
    f.connected = {{"DSI-1", true}, {"HDMI-A-1", true}};
    return f;
}

TEST(DualRule, MonitorIsTheMainScreenByDefault) {
    const DualArrangement a = chooseDualArrangement(facts());
    EXPECT_TRUE(a.cap);
    EXPECT_TRUE(a.active);
    EXPECT_EQ(a.mainOutput, "HDMI-A-1");
    EXPECT_EQ(a.secondOutput, "DSI-1");
    EXPECT_EQ(a.mainNow, "monitor");
}

TEST(DualRule, ThePanelAsTheMainScreen) {
    DualFacts f = facts();
    f.main = "panel";
    const DualArrangement a = chooseDualArrangement(f);
    EXPECT_EQ(a.mainOutput, "DSI-1");
    EXPECT_EQ(a.secondOutput, "HDMI-A-1");
    EXPECT_EQ(a.mainNow, "panel");
    f.main = "something else";   // nano-144 reads anything but "panel" as the monitor
    EXPECT_EQ(chooseDualArrangement(f).mainNow, "monitor");
}

TEST(DualRule, TheCapabilityNeedsLeasesAnOutputAndNano) {
    DualFacts f = facts();
    f.leasesWork = false;
    EXPECT_FALSE(chooseDualArrangement(f).cap);
    f = facts();
    f.listed.clear();
    EXPECT_FALSE(chooseDualArrangement(f).cap);
    f = facts();
    f.nanoTwoScreens = false;
    EXPECT_FALSE(chooseDualArrangement(f).cap);
    EXPECT_FALSE(chooseDualArrangement(f).active);
    // The capability without the mode: not arranged.
    f = facts();
    f.mode = "docked";
    EXPECT_TRUE(chooseDualArrangement(f).cap);
    EXPECT_FALSE(chooseDualArrangement(f).active);
    EXPECT_EQ(chooseDualArrangement(f).mainNow, "");
}

// The answer read with leasesExpected: only the kernel's refusal takes leases away (CU-RESTART-6).
TEST(DualRule, LeasesAreExpectedUntilRefused) {
    EXPECT_TRUE(leasesExpected(""));
    EXPECT_TRUE(leasesExpected("1"));
    EXPECT_FALSE(leasesExpected("0"));
    EXPECT_FALSE(leasesTried(""));
    EXPECT_TRUE(leasesTried("1"));
    EXPECT_TRUE(leasesTried("0"));
}

TEST(DualRule, WhichLeaseErrorsAreARefusal) {
    for (int e : {EOPNOTSUPP, ENOTTY}) {
        EXPECT_TRUE(leaseErrorIsRefusal(e, true)) << e;
        EXPECT_TRUE(leaseErrorIsRefusal(e, false)) << e;
    }
    EXPECT_TRUE(leaseErrorIsRefusal(EINVAL, true));
    EXPECT_FALSE(leaseErrorIsRefusal(EINVAL, false));   // perhaps only this set of both panels
    for (int e : {ENOMEM, EMFILE, ENFILE, EBUSY, EINTR, EACCES, ENOENT, ENOSPC}) {
        EXPECT_FALSE(leaseErrorIsRefusal(e, true)) << e;
    }
}

TEST(DualRule, BothScreensMustReadConnected) {
    DualFacts f = facts();
    f.connected["HDMI-A-1"] = false;
    EXPECT_FALSE(chooseDualArrangement(f).active);
    f = facts();
    f.connected["DSI-1"] = false;
    EXPECT_FALSE(chooseDualArrangement(f).active);
    // An HDMI connector is no panel; a second listed output is no panel either.
    f = facts();
    f.connected = {{"HDMI-A-1", true}, {"DP-1", true}};
    f.listed = {{"HDMI-A-1", "hdmi"}, {"DP-1", "dp"}};
    EXPECT_FALSE(chooseDualArrangement(f).active);
    f.connected["eDP-1"] = true;
    EXPECT_EQ(chooseDualArrangement(f).secondOutput, "eDP-1");
}

// A game keeps the arrangement it started with (heldDualArrangement): one can go, no other can come.
TEST(DualRule, WhatStandsWhileAGameRuns) {
    const DualArrangement monitorMain = chooseDualArrangement(facts());
    DualFacts f = facts();
    f.main = "panel";
    const DualArrangement panelMain = chooseDualArrangement(f);
    f = facts();
    f.connected["HDMI-A-1"] = false;
    const DualArrangement unplugged = chooseDualArrangement(f);
    ASSERT_FALSE(unplugged.active);
    const std::map<std::string, bool> both = facts().connected;

    // Started on one screen, a monitor plugged in since: one screen, the capability stays.
    DualArrangement a = heldDualArrangement(monitorMain, unplugged, both);
    EXPECT_FALSE(a.active);
    EXPECT_TRUE(a.cap);
    EXPECT_EQ(a.mainNow, "");
    EXPECT_EQ(a.secondOutput, "");
    // Started on two: they stay, go with the unplug, and are back with the plug.
    EXPECT_TRUE(heldDualArrangement(monitorMain, monitorMain, both) == monitorMain);
    EXPECT_FALSE(heldDualArrangement(unplugged, monitorMain, f.connected).active);
    // The main screen chosen anew meanwhile is the next game's.
    EXPECT_TRUE(heldDualArrangement(panelMain, monitorMain, both) == monitorMain);
    // Another arrangement once the game's own screen has gone: neither.
    EXPECT_FALSE(heldDualArrangement(panelMain, monitorMain, f.connected).active);
}

TEST(DualRule, PanelNames) {
    EXPECT_TRUE(isPanelConnectorName("DSI-1"));
    EXPECT_TRUE(isPanelConnectorName("eDP-1"));
    EXPECT_TRUE(isPanelConnectorName("DPI-1"));
    EXPECT_TRUE(isPanelConnectorName("LVDS-1"));
    EXPECT_FALSE(isPanelConnectorName("HDMI-A-1"));
    EXPECT_FALSE(isPanelConnectorName("DP-1"));
}

// ---- Two built-in panels (DUAL-PANEL-b, CU-DUAL-PANEL-5) ------------------------------------------

DualFacts twoPanels() {
    DualFacts f;
    f.leasesWork = true;
    f.nanoTwoScreens = true;
    f.panels = 2;
    f.mainPanel = "DSI-2";   // the RG DS's top panel
    f.connected = {{"DSI-1", true}, {"DSI-2", true}};
    return f;
}

TEST(PanelRule, TheMenusPanelIsTheGamesTheOtherTheOverlays) {
    const PanelArrangement p = choosePanelArrangement(twoPanels(), false);
    EXPECT_TRUE(p.active);
    EXPECT_EQ(p.mainOutput, "DSI-2");
    EXPECT_EQ(p.secondOutput, "DSI-1");
    // Not Dual Screen: no capability, no Main Screen.
    const DualArrangement a = chooseDualArrangement(twoPanels());
    EXPECT_FALSE(a.cap);
    EXPECT_FALSE(a.active);
}

TEST(PanelRule, WhatItNeeds) {
    DualFacts f = twoPanels();
    f.panels = 1;
    EXPECT_FALSE(choosePanelArrangement(f, false).active);
    f = twoPanels();
    EXPECT_FALSE(choosePanelArrangement(f, true).active);   // Dual Screen keeps its screens
    f.leasesWork = false;
    EXPECT_FALSE(choosePanelArrangement(f, false).active);
    f = twoPanels();
    f.mainPanel = "";
    EXPECT_EQ(choosePanelArrangement(f, false).why, "panels: Nano has not named the panel its menu is on");
    f.mainPanel = "HDMI-A-1";
    EXPECT_FALSE(choosePanelArrangement(f, false).active);
    f = twoPanels();
    f.connected["DSI-1"] = false;
    EXPECT_EQ(choosePanelArrangement(f, false).why, "panels: no second built-in panel reads connected");
    f = twoPanels();
    f.connected["DSI-2"] = false;
    EXPECT_FALSE(choosePanelArrangement(f, false).active);
}

// ---- Main Screen's commands (DUAL-2, CU-DUAL-14) -------------------------------------------------

TEST(DualMain, ParsesNanosArguments) {
    MainCommand c = parseMainCommand("try panel");
    EXPECT_EQ(c.kind, MainCommand::Kind::Try);
    EXPECT_TRUE(c.panel);
    c = parseMainCommand("try monitor game org.ppsspp.ppsspp");
    EXPECT_EQ(c.kind, MainCommand::Kind::Try);
    EXPECT_FALSE(c.panel);
    EXPECT_EQ(c.game, "org.ppsspp.ppsspp");
    EXPECT_EQ(parseMainCommand("keep").kind, MainCommand::Kind::Keep);
    EXPECT_EQ(parseMainCommand("revert").kind, MainCommand::Kind::Revert);
    EXPECT_EQ(parseMainCommand("try").kind, MainCommand::Kind::Bad);
    EXPECT_EQ(parseMainCommand("try hdmi").kind, MainCommand::Kind::Bad);
    EXPECT_EQ(parseMainCommand("try panel gam x").kind, MainCommand::Kind::Bad);
    EXPECT_EQ(parseMainCommand("").kind, MainCommand::Kind::Bad);
}

TEST(DualMain, AnswersAsSystemServer) {
    const MainCommand panel = parseMainCommand("try panel");
    const MainCommand monitor = parseMainCommand("try monitor");
    MainAnswer a = answerMainCommand(panel, true, false, false, "");
    EXPECT_EQ(a.answer, "ok");
    EXPECT_TRUE(a.trialStarts);
    EXPECT_EQ(a.persist, "");
    // Already the main screen: nothing to try.
    EXPECT_FALSE(answerMainCommand(panel, true, false, false, "panel").trialStarts);
    // Refusals: a trial running, a game holding the main screen, not arranged.
    EXPECT_EQ(answerMainCommand(panel, true, true, false, "").answer, "error:trial");
    EXPECT_EQ(answerMainCommand(panel, true, false, true, "").answer, "error:game");
    EXPECT_EQ(answerMainCommand(monitor, true, false, true, "panel").answer, "error:game");
    EXPECT_EQ(answerMainCommand(panel, false, false, false, "").answer, "error:dual");
    // Keep: the trial's end, kept.
    a = answerMainCommand(parseMainCommand("keep"), true, true, false, "");
    EXPECT_EQ(a.answer, "ok");
    EXPECT_TRUE(a.trialEnds);
    EXPECT_EQ(a.persist, "panel");
    EXPECT_EQ(answerMainCommand(parseMainCommand("keep"), true, false, false, "").answer, "error:trial");
    // Revert is never refused.
    a = answerMainCommand(parseMainCommand("revert"), false, true, true, "");
    EXPECT_EQ(a.answer, "ok");
    EXPECT_TRUE(a.trialEnds);
    // The monitor again: no trial, the kept panel undone.
    a = answerMainCommand(monitor, true, false, false, "panel");
    EXPECT_EQ(a.answer, "ok");
    EXPECT_FALSE(a.trialStarts);
    EXPECT_EQ(a.persist, "monitor");
    EXPECT_TRUE(answerMainCommand(monitor, true, true, false, "").trialEnds);
    EXPECT_EQ(answerMainCommand(parseMainCommand("x"), true, false, false, "").answer, "error:bad request");
}

// ---- The module ----------------------------------------------------------------------------------

class DualServices : public FakeServices {
 public:
    bool nanoRunning() const override { return nano; }
    std::string holdNanoForLaunch() override { return ""; }
    void launchEnded() override {
        ++ended;
        masterAtEnd = kms ? kms->master : false;
        mainNowAtEnd = store().get(kKeyDisplayMainNow);
    }
    bool nano = false;
    int ended = 0;
    bool masterAtEnd = false;
    std::string mainNowAtEnd;
    FakeKms* kms = nullptr;
};

// The module that holds Nano for a launch, as the Launch module does: it asks for the launch's
// descriptors once Nano has gone, and ends the launch when told to.
class Holder : public Module {
 public:
    const char* name() const override { return "Launch"; }
    void onLaunchReady(Context& ctx) override { fds = ctx.launchFds(game); }
    void hold(Context& ctx) { ctx.holdNanoForLaunch(); }
    void end(Context& ctx) { ctx.launchEnded(); }
    bool start(Context& ctx) override {
        ctx_ = &ctx;
        return true;
    }
    Context* ctx_ = nullptr;
    GameInfo game;
    LaunchFds fds;
};

// A second module that would give the game a descriptor too.
class Greedy : public Module {
 public:
    const char* name() const override { return "Zgreedy"; }
    void launchFds(Context&, const GameInfo&, LaunchFds& fds) override {
        fd = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
        fds.push_back({fd, LaunchFd::To::Game});
    }
    ~Greedy() override {
        if (fd >= 0) close(fd);
    }
    int fd = -1;
};

const char kDevice[] = "{\"outputs\": {\"external\": [{\"connector\": \"HDMI-A-1\", \"kind\": \"hdmi\"}]}}";

class DualModuleTest : public ::testing::Test {
 protected:
    void SetUp() override {
        kms = FakeKms::handheld();
        svc.kms = &kms;
        ASSERT_TRUE(svc.setDevice(kDevice));
        svc.write("/sys/class/drm/card0/dev", "226:0\n");
        svc.write("/sys/class/drm/card0-DSI-1/status", "connected\n");
        hdmi(true);
        // The plane hook's copy for the image's ABI is installed, as in every image (ShaderPreload):
        // a game that takes the hook by LD_PRELOAD gets leases only when it will be loaded.
        svc.write(shaderpreload::kHookLib, "");
        holder = new Holder;
        holder->game.definition = "ppsspp";
        holder->game.kind = "standalone";
        holder->game.hook = "on";
        holder->game.display = "kms";
    }
    void TearDown() override {
        if (host) host->stop();
    }
    void start(bool nanoTwoScreens = true, bool greedy = false) {
        DualScreenIo io;
        io.open = [this](const std::string& path) {
            opened.push_back(path);
            if (noCardYet) {
                errno = ENOENT;
                return -1;
            }
            return ::open("/dev/null", O_RDWR | O_CLOEXEC);
        };
        io.ioctl = kms.fn();
        io.nanoTwoScreens = nanoTwoScreens;
        std::vector<std::unique_ptr<Module>> mods;
        mods.push_back(makeDualScreenModuleWith(io));
        mods.push_back(std::unique_ptr<Module>(holder));
        if (greedy) mods.push_back(std::unique_ptr<Module>(new Greedy));
        host.reset(new ModuleHost(std::move(mods)));
        host->start(svc);
    }
    void hdmi(bool on) { svc.write("/sys/class/drm/card0-HDMI-A-1/status", on ? "connected\n" : "disconnected\n"); }
    void hotplug() {
        Uevent ev;
        ev.action = "change";
        ev.subsystem = "drm";
        ev.devpath = "/devices/platform/display-subsystem/drm/card0";
        ev.env["HOTPLUG"] = "1";
        host->uevent(ev);
        svc.clock += 1000;
        host->tick();
    }
    void set(const std::string& k, const std::string& v) {
        svc.store().set(k, v);
        if (k.compare(0, 8, "persist.") == 0) {
            host->persistChanged();
        } else {
            host->keyChanged(k);
        }
    }
    std::string key(const char* k) { return svc.store().get(k); }
    // A launch: the holder holds Nano, which has gone, so its onLaunchReady runs.
    void launch() {
        holder->hold(*holder->ctx_);
        host->launchReady();
    }
    static bool isOpen(int fd) { return fd >= 0 && fcntl(fd, F_GETFD) != -1; }

    DualServices svc;
    FakeKms kms;
    Holder* holder = nullptr;   // owned by the host
    std::unique_ptr<ModuleHost> host;
    std::vector<std::string> opened;
    bool noCardYet = false;   // the card's node is not there: open() fails
};

// ---- The first lease is the test (CU-RESTART-6) ----------------------------------------------------

// Nano waits for the modules' start, and the card's lock is the panel's while that lights: hands off.
TEST_F(DualModuleTest, TheCardIsNotTouchedBeforeNano) {
    start();
    EXPECT_TRUE(opened.empty());
    EXPECT_TRUE(kms.calls.empty());
    EXPECT_EQ(key(kKeyDisplayLeases), "");
    EXPECT_TRUE(svc.logged("display leases: not tried yet, expected to work"));
}

// Nor with a monitor in and Dual Screen chosen: the screens are arranged for Nano's first picture.
TEST_F(DualModuleTest, AMonitorConnectedAtStartIsArrangedWithoutATest) {
    svc.store().set(kKeyDisplayMode, "dual");
    start();
    EXPECT_TRUE(opened.empty());
    EXPECT_EQ(key(kKeyDisplayMainNow), "monitor");
    EXPECT_EQ(key(kKeyDisplaySecond), "DSI-1");
    EXPECT_EQ(key(kKeyDisplaySecondId), "1");
}

// The Dual Screen choice before any game was started: shown, and it works.
TEST_F(DualModuleTest, TheSettingsWorkBeforeAnyGame) {
    start();
    EXPECT_EQ(key(kKeyDisplayDual), "1");
    EXPECT_EQ(key(kKeyDisplayMainNow), "");
    svc.nano = true;
    set(kKeyDisplayMode, "dual");
    EXPECT_EQ(key(kKeyDisplayMainNow), "monitor");
    EXPECT_TRUE(opened.empty());   // Nano holds the card
}

// A session started again beside Nano knows no more and no less.
TEST_F(DualModuleTest, ASessionStartedAgainBesideNano) {
    svc.nano = true;
    start();
    EXPECT_TRUE(opened.empty());
    EXPECT_EQ(key(kKeyDisplayLeases), "");
    EXPECT_EQ(key(kKeyDisplayDual), "1");
}

// What an earlier session of this boot learned stands.
TEST_F(DualModuleTest, ARefusalOutlivesTheSession) {
    svc.store().set(kKeyDisplayLeases, "0");
    svc.store().set(kKeyDisplayMode, "dual");
    start();
    EXPECT_EQ(key(kKeyDisplayDual), "0");
    EXPECT_EQ(key(kKeyDisplayMainNow), "");
    launch();
    EXPECT_TRUE(opened.empty());
    EXPECT_TRUE(holder->fds.empty());
}

// An ordinary launch pays nothing: no lease, so no test either.
TEST_F(DualModuleTest, AnOrdinaryLaunchDoesNotTouchTheCard) {
    start();
    launch();   // docked mode
    EXPECT_TRUE(holder->fds.empty());
    EXPECT_TRUE(opened.empty());
    EXPECT_EQ(key(kKeyDisplayLeases), "");
}

// The first launch on two screens: its own leases are the test, with nothing made to be thrown away.
TEST_F(DualModuleTest, TheFirstLeaseIsTheTest) {
    svc.store().set(kKeyDisplayMode, "dual");
    start();
    launch();
    ASSERT_EQ(opened.size(), 1u);
    EXPECT_EQ(opened[0], svc.root() + "/dev/dri/card0");
    EXPECT_EQ(kms.calls, std::vector<std::string>({"set_master", "lease 172,68,50,64,80", "lease 170,85,57"}));
    EXPECT_EQ(key(kKeyDisplayLeases), "1");
    EXPECT_TRUE(svc.logged("display leases work here (HDMI-A-1)"));
    EXPECT_EQ(holder->fds.size(), 2u);
}

// A card another program still holds is no answer: one screen for this launch, tried again at the next.
TEST_F(DualModuleTest, ACardAnotherHoldsIsTriedAgainLater) {
    svc.store().set(kKeyDisplayMode, "dual");
    kms.masterHeldElsewhere = true;
    start();
    launch();
    EXPECT_TRUE(holder->fds.empty());
    EXPECT_EQ(key(kKeyDisplayLeases), "");
    EXPECT_TRUE(svc.logged("dual: no leases for this launch: SET_MASTER"));
    holder->end(*holder->ctx_);
    kms.masterHeldElsewhere = false;
    launch();
    EXPECT_EQ(key(kKeyDisplayLeases), "1");
    EXPECT_EQ(holder->fds.size(), 2u);
}

// A kernel that refuses: the game runs on the screen it was launched for, which stays the main one until
// it ends; then the arrangement and the setting go, before Nano starts, and no launch tries again.
TEST_F(DualModuleTest, AKernelWithoutLeases) {
    svc.store().set(kKeyDisplayMode, "dual");
    kms.refuseLeases = true;
    start();
    launch();
    EXPECT_TRUE(holder->fds.empty());
    EXPECT_FALSE(kms.master);
    EXPECT_EQ(key(kKeyDisplayLeases), "0");
    EXPECT_TRUE(svc.logged("display leases do not work here (CREATE_LEASE"));
    svc.gamePgidValue = 4242;
    set("sys.thimsy.game.pid", "4242");   // evaluated again under the game
    EXPECT_EQ(key(kKeyDisplayMainNow), "monitor");
    EXPECT_EQ(key(kKeyDisplayDual), "1");
    svc.gamePgidValue = 0;
    holder->end(*holder->ctx_);
    EXPECT_EQ(svc.mainNowAtEnd, "");
    EXPECT_EQ(key(kKeyDisplayDual), "0");
    EXPECT_EQ(key(kKeyDisplaySecond), "");
    const size_t tried = opened.size();
    launch();
    EXPECT_EQ(opened.size(), tried);
}

// A first lease that fails for a passing reason is no refusal: Dual Screen stays, the next launch tries.
TEST_F(DualModuleTest, APassingErrorIsNoRefusal) {
    svc.store().set(kKeyDisplayMode, "dual");
    start();
    kms.leaseError = ENOMEM;
    launch();
    EXPECT_TRUE(holder->fds.empty());
    EXPECT_FALSE(kms.master);
    EXPECT_EQ(key(kKeyDisplayLeases), "");
    EXPECT_TRUE(svc.logged("dual: no leases for this launch: HDMI-A-1: CREATE_LEASE"));
    holder->end(*holder->ctx_);
    EXPECT_EQ(key(kKeyDisplayDual), "1");
    EXPECT_EQ(key(kKeyDisplayMainNow), "monitor");
    kms.leaseError = 0;
    launch();
    EXPECT_EQ(key(kKeyDisplayLeases), "1");
    EXPECT_EQ(holder->fds.size(), 2u);
}

// The Launch module's own lease (Keep Running) was the first, and refused: the screens stay as they are
// under that game too, and go at its end.
TEST_F(DualModuleTest, ARefusalMetByAKeptAppCountsFromItsEnd) {
    svc.store().set(kKeyDisplayMode, "dual");
    start();
    holder->game.hook = "none";   // no leases from this module
    launch();
    set(kKeyDisplayLeases, "0");
    svc.gamePgidValue = 4242;
    set("sys.thimsy.game.pid", "4242");
    EXPECT_EQ(key(kKeyDisplayMainNow), "monitor");
    EXPECT_EQ(key(kKeyDisplayDual), "1");
    svc.gamePgidValue = 0;
    holder->end(*holder->ctx_);
    EXPECT_EQ(key(kKeyDisplayMainNow), "");
    EXPECT_EQ(key(kKeyDisplayDual), "0");
}

// The same with the built-in screen as the main one: a game without the hook is still told its panel.
TEST_F(DualModuleTest, ARefusalLeavesTheGameOnThePanel) {
    svc.store().set(kKeyDisplayMode, "dual");
    svc.store().set(kKeyDisplayMain, "panel");
    kms.refuseLeases = true;
    start();
    launch();
    EXPECT_EQ(key(kKeyDisplayMainNow), "panel");
    svc.store().set(shaderpreload::kKeySafeMode, "1");
    Env env;
    host->gameEnvironment(holder->game, env);
    EXPECT_EQ(env.entries(), std::vector<std::string>({"THIMSY_OUTPUT=DSI-1"}));
}

TEST_F(DualModuleTest, NoCapabilityUntilNanoDrawsOnTwoScreens) {
    svc.store().set(kKeyDisplayMode, "dual");
    start(/*nanoTwoScreens=*/false);
    EXPECT_EQ(key(kKeyDisplayDual), "0");
    EXPECT_EQ(key(kKeyDisplayMainNow), "");
    EXPECT_EQ(key(kKeyDisplaySecond), "");
    launch();
    EXPECT_TRUE(holder->fds.empty());
    EXPECT_FALSE(kms.master);
}

TEST_F(DualModuleTest, MainNowFollowsTheModeTheMainKeyAndThePlug) {
    start();
    set(kKeyDisplayMode, "dual");
    EXPECT_EQ(key(kKeyDisplayMainNow), "monitor");
    EXPECT_EQ(key(kKeyDisplaySecond), "DSI-1");   // the home lights it beside the monitor (DUAL-1b2)
    set(kKeyDisplayMain, "panel");
    EXPECT_EQ(key(kKeyDisplayMainNow), "panel");
    EXPECT_EQ(key(kKeyDisplaySecond), "HDMI-A-1");
    hdmi(false);
    hotplug();
    EXPECT_EQ(key(kKeyDisplayMainNow), "");
    EXPECT_EQ(key(kKeyDisplaySecond), "");
    EXPECT_EQ(key(kKeyDisplayDual), "1");   // the row stays; the arrangement waits for a monitor
    hdmi(true);
    hotplug();
    EXPECT_EQ(key(kKeyDisplayMainNow), "panel");
}

// A device whose HDMI sends no uevent: DisplayRoute polls (outputs.poll_ms) and publishes what it finds.
TEST_F(DualModuleTest, APlugFoundByPollingArrangesTheScreens) {
    hdmi(false);
    start();
    set(kKeyDisplayMode, "dual");
    EXPECT_EQ(key(kKeyDisplayMainNow), "");
    hdmi(true);
    set(kKeyDisplayConnected, "HDMI-A-1");
    EXPECT_EQ(key(kKeyDisplayMainNow), "monitor");
    hdmi(false);
    set(kKeyDisplayConnected, "-");
    EXPECT_EQ(key(kKeyDisplayMainNow), "");
}

TEST_F(DualModuleTest, ALaunchLeasesBothScreensAndTheEndTakesThemBack) {
    start();
    set(kKeyDisplayMode, "dual");
    kms.calls.clear();
    launch();
    ASSERT_EQ(holder->fds.size(), 2u);
    EXPECT_EQ(holder->fds[0].to, LaunchFd::To::Game);
    EXPECT_EQ(holder->fds[1].to, LaunchFd::To::Overlay);
    EXPECT_TRUE(isOpen(holder->fds[0].fd));
    EXPECT_TRUE(isOpen(holder->fds[1].fd));
    EXPECT_EQ(kms.calls, std::vector<std::string>({"set_master", "lease 172,68,50,64,80", "lease 170,85,57"}));
    EXPECT_TRUE(kms.master);   // the lessor, until the launch ends
    EXPECT_EQ(key(kKeyDisplayLeased), "HDMI-A-1 DSI-1");
    // The game's output, for the hook.
    Env env;
    host->gameEnvironment(holder->game, env);
    bool found = false;
    for (const std::string& e : env.entries()) found = found || e == "THIMSY_OUTPUT=HDMI-A-1";
    EXPECT_TRUE(found);

    const LaunchFds given = holder->fds;
    holder->end(*holder->ctx_);
    EXPECT_EQ(svc.ended, 1);
    EXPECT_FALSE(svc.masterAtEnd);   // given back before Nano is started again
    EXPECT_TRUE(kms.leases.empty());
    EXPECT_FALSE(isOpen(given[0].fd));
    EXPECT_FALSE(isOpen(given[1].fd));
    EXPECT_EQ(key(kKeyDisplayLeased), "");
    Env after;
    host->gameEnvironment(holder->game, after);
    EXPECT_TRUE(after.entries().empty());
}

// A TV plugged in beside a game that started on the built-in screen, in Dual Screen: the game stays where
// it is and has no leases, so the monitor is not called the main screen (the Quick Menu would ignore the
// touchscreen the game and the menu are on) before the game ends. Then it is, before Nano starts.
TEST_F(DualModuleTest, AMonitorPluggedInDuringAGameWaitsForItsEnd) {
    hdmi(false);
    start();
    set(kKeyDisplayMode, "dual");
    launch();
    EXPECT_TRUE(holder->fds.empty());
    hdmi(true);
    hotplug();   // the game has no pid yet
    EXPECT_EQ(key(kKeyDisplayMainNow), "");
    svc.gamePgidValue = 4242;
    set("sys.thimsy.game.pid", "4242");
    hotplug();
    EXPECT_EQ(key(kKeyDisplayMainNow), "");
    EXPECT_EQ(key(kKeyDisplaySecond), "");
    EXPECT_EQ(key(kKeyDisplaySecondId), "-1");
    EXPECT_EQ(key(kKeyDisplayDual), "1");
    EXPECT_TRUE(svc.logged("held while the game runs: dual: HDMI-A-1 is the main screen"));
    svc.gamePgidValue = 0;
    set("sys.thimsy.game.pid", "");
    EXPECT_EQ(key(kKeyDisplayMainNow), "");   // the launch still holds the screen
    holder->end(*holder->ctx_);
    EXPECT_EQ(svc.mainNowAtEnd, "monitor");
    EXPECT_EQ(key(kKeyDisplaySecond), "DSI-1");
}

// The second screen pulled and plugged in again under a game: the overlay's lease of it stands.
TEST_F(DualModuleTest, TheGamesSecondScreenComesBackWithThePlug) {
    start();
    set(kKeyDisplayMode, "dual");
    set(kKeyDisplayMain, "panel");
    launch();
    ASSERT_EQ(holder->fds.size(), 2u);
    svc.gamePgidValue = 4242;
    hdmi(false);
    hotplug();
    EXPECT_EQ(key(kKeyDisplayMainNow), "");   // the Quick Menu goes to the game's screen
    EXPECT_EQ(key(kKeyDisplaySecond), "");
    EXPECT_EQ(key(kKeyDisplayLeased), "DSI-1 HDMI-A-1");
    hdmi(true);
    hotplug();
    EXPECT_EQ(key(kKeyDisplayMainNow), "panel");
    EXPECT_EQ(key(kKeyDisplaySecond), "HDMI-A-1");
}

// A kept app that comes back asks for no descriptors (Launch's resumeLaunch), so only its pid says so.
TEST_F(DualModuleTest, AMonitorPluggedInDuringAKeptAppWaitsToo) {
    hdmi(false);
    start();
    set(kKeyDisplayMode, "dual");
    svc.gamePgidValue = 4242;
    set("sys.thimsy.game.pid", "4242");
    hdmi(true);
    hotplug();
    EXPECT_EQ(key(kKeyDisplayMainNow), "");
    EXPECT_EQ(key(kKeyDisplaySecond), "");
    svc.gamePgidValue = 0;
    set("sys.thimsy.game.pid", "");
    EXPECT_EQ(key(kKeyDisplayMainNow), "monitor");
}

// CU-TURN-11: the panel's plane that turned the game's picture is upright before Nano lights the panel.
TEST_F(DualModuleTest, APlaneLeftTurnedIsUprightWhenTheLeasesEnd) {
    kms.rotation = {{50, DRM_MODE_ROTATE_0}, {57, DRM_MODE_ROTATE_90}};
    kms.planeCrtc = {{50, 68}, {57, 85}};
    start();
    EXPECT_TRUE(kms.kmsCalls.empty());   // the probe looks at no plane's rotation
    set(kKeyDisplayMode, "dual");
    launch();
    ASSERT_EQ(holder->fds.size(), 2u);
    holder->end(*holder->ctx_);
    EXPECT_EQ(svc.ended, 1);
    EXPECT_EQ(kms.kmsCalls, std::vector<std::string>({"atomic 57 fb 0 crtc 0 rotation 1"}));
    EXPECT_FALSE(svc.masterAtEnd);
    EXPECT_TRUE(kms.leases.empty());
}

TEST_F(DualModuleTest, ThePanelAsTheMainScreenGoesToTheGame) {
    start();
    set(kKeyDisplayMode, "dual");
    set(kKeyDisplayMain, "panel");
    launch();
    ASSERT_EQ(holder->fds.size(), 2u);
    EXPECT_EQ(key(kKeyDisplayLeased), "DSI-1 HDMI-A-1");
    Env env;
    host->gameEnvironment(holder->game, env);
    ASSERT_EQ(env.entries().size(), 1u);
    EXPECT_EQ(env.entries()[0], "THIMSY_OUTPUT=panel");
}

TEST_F(DualModuleTest, NoLeasesForAGameWithoutTheHook) {
    start();
    set(kKeyDisplayMode, "dual");
    holder->game.hook = "off";
    kms.calls.clear();
    launch();
    EXPECT_TRUE(holder->fds.empty());
    EXPECT_TRUE(kms.calls.empty());
    EXPECT_TRUE(svc.logged("ppsspp takes no plane hook: no leases, one screen"));
    holder->game.hook = "on";
    holder->game.display = "wayland";
    launch();
    EXPECT_TRUE(holder->fds.empty());
}

// A launch whose plane hook will not run gets no leases (review of #75): with the session master
// and no hook to draw through a lease, the game would have no picture. It opens the card itself.
TEST_F(DualModuleTest, NoLeasesInSafeMode) {
    start();
    set(kKeyDisplayMode, "dual");
    svc.store().set(shaderpreload::kKeySafeMode, "1");
    kms.calls.clear();
    launch();
    EXPECT_TRUE(holder->fds.empty());
    EXPECT_TRUE(kms.calls.empty());
    EXPECT_FALSE(kms.master);
    EXPECT_EQ(key(kKeyDisplayLeased), "");
    EXPECT_TRUE(svc.logged("ppsspp runs without the plane hook (safe mode): no leases, one screen"));
    Env env;
    host->gameEnvironment(holder->game, env);
    EXPECT_TRUE(env.entries().empty());   // no THIMSY_OUTPUT either
    // A program that links the hook leaves it unused in safe mode (THIMSY_HOOK=none): none either.
    holder->end(*holder->ctx_);
    holder->game.kind = "retroarch";
    launch();
    EXPECT_TRUE(holder->fds.empty());
    EXPECT_TRUE(kms.calls.empty());
    // Out of safe mode the linked hook draws through the leases.
    holder->end(*holder->ctx_);
    svc.store().set(shaderpreload::kKeySafeMode, "");
    launch();
    EXPECT_EQ(holder->fds.size(), 2u);
}

// The panel kept as the main screen, a monitor beside it, and a game with no leases: it finds both on
// the card, so it is told the panel's connector.
TEST_F(DualModuleTest, AGameWithoutLeasesIsToldThePanelThatIsTheMainScreen) {
    start();
    set(kKeyDisplayMode, "dual");
    set(kKeyDisplayMain, "panel");
    svc.store().set(shaderpreload::kKeySafeMode, "1");
    launch();
    EXPECT_TRUE(holder->fds.empty());
    Env env;
    host->gameEnvironment(holder->game, env);
    EXPECT_EQ(env.entries(), (std::vector<std::string>{"THIMSY_OUTPUT=DSI-1"}));
    holder->end(*holder->ctx_);
    Env after;
    host->gameEnvironment(holder->game, after);
    EXPECT_TRUE(after.entries().empty());
    // A definition with "hook: none" too.
    svc.store().set(shaderpreload::kKeySafeMode, "");
    holder->game.hook = "off";
    launch();
    Env off;
    host->gameEnvironment(holder->game, off);
    EXPECT_EQ(off.entries(), (std::vector<std::string>{"THIMSY_OUTPUT=DSI-1"}));
}

// The hook knows the panel's colour as "panel": a game it runs in is not given the connector's name.
TEST_F(DualModuleTest, AGameWithTheHookButNoLeasesIsNotToldAConnector) {
    start();
    set(kKeyDisplayMode, "dual");
    set(kKeyDisplayMain, "panel");
    kms.refuseLeases = true;
    launch();
    EXPECT_TRUE(holder->fds.empty());
    Env env;
    host->gameEnvironment(holder->game, env);
    EXPECT_TRUE(env.entries().empty());
}

TEST_F(DualModuleTest, NoLeasesWhenTheGamesAbiHasNoHookCopy) {
    start();
    set(kKeyDisplayMode, "dual");
    holder->game.abi = "armhf";   // a 32-bit port; /usr/lib32/thimsy/libthimsy-plane.so is not installed
    kms.calls.clear();
    launch();
    EXPECT_TRUE(holder->fds.empty());
    EXPECT_TRUE(kms.calls.empty());
    EXPECT_FALSE(kms.master);
    EXPECT_TRUE(svc.logged("ppsspp runs without the plane hook ("));
    // With the armhf copy installed the same launch gets its two leases.
    holder->end(*holder->ctx_);
    svc.write(shaderpreload::kHookLib32, "");
    launch();
    EXPECT_EQ(holder->fds.size(), 2u);
}

// A card that cannot be opened is no verdict (review of #75): "0" would stand for the whole boot.
TEST_F(DualModuleTest, ACardThatCannotBeOpenedIsTriedAgainAtTheNextLaunch) {
    noCardYet = true;
    svc.store().set(kKeyDisplayMode, "dual");
    start();
    launch();
    EXPECT_TRUE(holder->fds.empty());
    EXPECT_EQ(key(kKeyDisplayLeases), "");
    EXPECT_EQ(key(kKeyDisplayDual), "1");
    EXPECT_TRUE(svc.logged("dual: no leases for this launch: cannot open"));
    holder->end(*holder->ctx_);
    noCardYet = false;
    launch();
    EXPECT_EQ(key(kKeyDisplayLeases), "1");
    EXPECT_EQ(holder->fds.size(), 2u);
}

TEST_F(DualModuleTest, NoLeasesOnOneScreen) {
    start();
    launch();   // docked mode
    EXPECT_TRUE(holder->fds.empty());
    EXPECT_FALSE(kms.master);
}

TEST_F(DualModuleTest, ACardThatCannotServeBothScreens) {
    kms.encs[0].possibleCrtcs = 0x1;
    kms.encs[1].possibleCrtcs = 0x1;
    start();
    set(kKeyDisplayMode, "dual");
    launch();
    EXPECT_TRUE(holder->fds.empty());
    EXPECT_FALSE(kms.master);
    EXPECT_TRUE(kms.leases.empty());
    EXPECT_TRUE(svc.logged("dual: no leases for this launch: the card has no CRTC"));
    EXPECT_EQ(key(kKeyDisplayLeases), "");   // the card's limit, not the kernel's refusal
}

TEST_F(DualModuleTest, ASecondDescriptorForTheGameIsNotPassedOn) {
    start(true, /*greedy=*/true);
    set(kKeyDisplayMode, "dual");
    launch();
    ASSERT_EQ(holder->fds.size(), 2u);
    EXPECT_TRUE(svc.logged("Zgreedy: a second launch descriptor for one child: not passed on"));
}

TEST_F(DualModuleTest, StoppingTheSessionTakesTheLeasesBack) {
    start();
    set(kKeyDisplayMode, "dual");
    launch();
    ASSERT_EQ(holder->fds.size(), 2u);
    host->stop();
    host.reset();
    EXPECT_TRUE(kms.leases.empty());
    EXPECT_FALSE(kms.master);
}

}  // namespace
}  // namespace session
}  // namespace thimsy

namespace thimsy {
namespace session {
namespace {

// Main Screen through the module (DUAL-2, CU-DUAL-14): the trial, Keep, its end and a game.
class DualMainTest : public DualModuleTest {
 protected:
    void SetUp() override {
        DualModuleTest::SetUp();
        svc.store().set(kKeyDisplayMode, "dual");
        start();
    }
    std::string ask(const std::string& args) {
        Request r;
        std::string err;
        if (!parseRequest("dual-main:" + args, &r, &err, &host->verbs())) return "parse:" + err;
        return host->request(r);
    }
    void advance(Ms ms) {
        svc.clock += ms;
        host->tick();
    }
};

TEST_F(DualMainTest, TheSecondIdShowsTheRows) {
    EXPECT_EQ(key(kKeyDisplaySecondId), "1");
    hdmi(false);
    hotplug();
    EXPECT_EQ(key(kKeyDisplaySecondId), "-1");
}

TEST_F(DualMainTest, ATrialNotKeptGivesTheMonitorBack) {
    EXPECT_EQ(ask("try panel"), "ok");
    EXPECT_EQ(key(kKeyDisplayMainNow), "panel");
    EXPECT_EQ(key(kKeyDisplaySecond), "HDMI-A-1");
    EXPECT_EQ(key(kKeyDisplayMain), "");   // not kept yet
    EXPECT_EQ(ask("try panel"), "error:trial");
    // Nano's Keep This Main Screen? counts down its own 15 (MonitorModes.h, held by monitormodes_test).
    EXPECT_EQ(kMainTrialSeconds, 15);
    advance(kMainTrialSeconds * 1000 - 1);
    EXPECT_EQ(key(kKeyDisplayMainNow), "panel");
    advance(1);
    EXPECT_EQ(key(kKeyDisplayMainNow), "monitor");
    EXPECT_EQ(key(kKeyDisplaySecond), "DSI-1");
    EXPECT_TRUE(svc.logged("trial was not kept"));
    EXPECT_EQ(ask("keep"), "error:trial");
}

TEST_F(DualMainTest, KeepAndBack) {
    EXPECT_EQ(ask("try panel"), "ok");
    EXPECT_EQ(ask("keep"), "ok");
    EXPECT_EQ(key(kKeyDisplayMain), "panel");
    advance(kMainTrialSeconds * 1000 + 1000);
    EXPECT_EQ(key(kKeyDisplayMainNow), "panel");   // kept: the trial's timer is gone
    EXPECT_EQ(ask("try monitor"), "ok");
    EXPECT_EQ(key(kKeyDisplayMain), "monitor");
    EXPECT_EQ(key(kKeyDisplayMainNow), "monitor");
}

// Full storage: the choice cannot be stored, so Nano is not told it was kept. Only the persist file's
// write fails; the runtime keys are on a tmpfs.
void failPersistWrites(const char* temp) {
    if (strstr(temp, "persist.props")) ::unlink(temp);
}

TEST_F(DualMainTest, AChoiceThatCannotBeStoredIsNotKept) {
    EXPECT_EQ(ask("try panel"), "ok");
    setAtomicWriteTestHook(failPersistWrites);
    const std::string kept = ask("keep");
    setAtomicWriteTestHook(nullptr);
    EXPECT_EQ(kept, "error:save");
    EXPECT_EQ(key(kKeyDisplayMain), "");
    EXPECT_EQ(key(kKeyDisplayMainNow), "monitor");   // back at once, not at the trial's end
    EXPECT_EQ(ask("keep"), "error:trial");
    // The way back to the monitor: the kept panel stays what it is.
    EXPECT_EQ(ask("try panel"), "ok");
    EXPECT_EQ(ask("keep"), "ok");
    setAtomicWriteTestHook(failPersistWrites);
    const std::string back = ask("try monitor");
    setAtomicWriteTestHook(nullptr);
    EXPECT_EQ(back, "error:save");
    EXPECT_EQ(key(kKeyDisplayMain), "panel");
    EXPECT_EQ(key(kKeyDisplayMainNow), "panel");
}

TEST_F(DualMainTest, RevertAndUnplugEndTheTrial) {
    EXPECT_EQ(ask("try panel"), "ok");
    EXPECT_EQ(ask("revert"), "ok");
    EXPECT_EQ(key(kKeyDisplayMainNow), "monitor");
    EXPECT_EQ(ask("try panel"), "ok");
    hdmi(false);
    hotplug();
    EXPECT_EQ(key(kKeyDisplayMainNow), "");
    hdmi(true);
    hotplug();
    EXPECT_EQ(key(kKeyDisplayMainNow), "monitor");   // the trial did not survive the unplug
    EXPECT_TRUE(svc.logged("no longer arranged"));
}

// A launch begun during the trial (review of #79): nothing can answer Keep once Nano has gone, and
// the trial's timer must not change the main screen under the game's lease. The trial ends there:
// the game gets the monitor, and nothing changes when the 15 s are over.
TEST_F(DualMainTest, ALaunchDuringTheTrialEndsItAndTheTimerChangesNothingUnderTheGame) {
    EXPECT_EQ(ask("try panel"), "ok");
    EXPECT_EQ(key(kKeyDisplayMainNow), "panel");
    advance(5000);
    launch();
    svc.gamePgidValue = 4242;
    EXPECT_TRUE(svc.logged("trial was not kept before the launch"));
    EXPECT_EQ(key(kKeyDisplayMainNow), "monitor");
    ASSERT_EQ(holder->fds.size(), 2u);
    EXPECT_EQ(key(kKeyDisplayLeased), "HDMI-A-1 DSI-1");   // the game on the monitor
    EXPECT_EQ(key(kKeyDisplaySecond), "DSI-1");
    advance(kMainTrialSeconds * 1000);                     // past the trial's time, the game running
    EXPECT_EQ(key(kKeyDisplayMainNow), "monitor");
    EXPECT_EQ(key(kKeyDisplaySecond), "DSI-1");
    EXPECT_EQ(key(kKeyDisplayLeased), "HDMI-A-1 DSI-1");
    EXPECT_FALSE(svc.logged("trial was not kept: the monitor"));   // the timer's own end never ran
    EXPECT_EQ(ask("keep"), "error:trial");
    EXPECT_EQ(key(kKeyDisplayMain), "");
    svc.gamePgidValue = 0;
    holder->end(*holder->ctx_);
    EXPECT_EQ(key(kKeyDisplayMainNow), "monitor");
}

// The same for a kept app that comes back during the trial: Nano's launcher takes it for the monitor's.
TEST_F(DualMainTest, AKeptAppComingBackEndsTheTrialToo) {
    EXPECT_EQ(ask("try panel"), "ok");
    svc.gamePgidValue = 4242;
    set("sys.thimsy.game.pid", "4242");
    EXPECT_TRUE(svc.logged("trial was not kept before the launch"));
    EXPECT_EQ(key(kKeyDisplayMainNow), "monitor");
    EXPECT_EQ(ask("keep"), "error:trial");
    EXPECT_EQ(key(kKeyDisplayMain), "");
}

TEST_F(DualMainTest, NotWhileAGameHoldsTheMainScreen) {
    svc.gamePgidValue = 4242;
    EXPECT_EQ(ask("try panel game org.ppsspp.ppsspp"), "error:game");
    EXPECT_EQ(key(kKeyDisplayMainNow), "monitor");
}


// ---- Two built-in panels: the module (CU-DUAL-PANEL-5) ---------------------------------------------

const char kTwoPanelDevice[] = "{\"panels\": {\"count\": 2}}";

class PanelModuleTest : public DualModuleTest {
 protected:
    void SetUp() override {
        DualModuleTest::SetUp();
        ASSERT_TRUE(svc.setDevice(kTwoPanelDevice));
        // The RG DS: two DSI panels, the second on video port 1 (a guess until it has a board).
        kms.conns[1] = {172, DRM_MODE_CONNECTOR_DSI, 2, true, {171}, {}};
        hdmi(false);
        svc.write("/sys/class/drm/card0-DSI-2/status", "connected\n");
    }
};

TEST_F(PanelModuleTest, NanosMenuPanelGoesToTheGameTheOtherToTheOverlay) {
    start();
    EXPECT_TRUE(opened.empty());                  // arranged without a test (CU-RESTART-6)
    EXPECT_EQ(key(kKeyDisplayPanelSecond), "");   // until Nano names its menu's panel
    EXPECT_EQ(key(kKeyDisplayPanelsSplit), "0");
    set(kKeyDisplayPanelMain, "DSI-2");
    EXPECT_EQ(key(kKeyDisplayPanelSecond), "DSI-1");
    EXPECT_EQ(key(kKeyDisplayPanelsSplit), "1");   // Cap::ControlCenter (CU-DUAL-PANEL-7)
    EXPECT_EQ(key(kKeyDisplayDual), "0");          // not Dual Screen
    EXPECT_EQ(key(kKeyDisplaySecond), "");
    launch();
    ASSERT_EQ(holder->fds.size(), 2u);
    EXPECT_EQ(holder->fds[0].to, LaunchFd::To::Game);
    EXPECT_EQ(holder->fds[1].to, LaunchFd::To::Overlay);
    EXPECT_EQ(key(kKeyDisplayLeased), "DSI-2 DSI-1");
    Env env;
    host->gameEnvironment(holder->game, env);
    ASSERT_EQ(env.entries().size(), 1u);
    EXPECT_EQ(env.entries()[0], "THIMSY_OUTPUT=DSI-2");   // the panel by name: "panel" names two
    holder->end(*holder->ctx_);
    EXPECT_TRUE(kms.leases.empty());
}

// Dual-Stack Display (CU-DUAL-PANEL-8): a game launch.json marks gets one lease of both panels, the
// menu's on top, and the overlay none; the hook is told the lower panel.
TEST_F(PanelModuleTest, ADualStackGameLeasesBothPanels) {
    start();
    set(kKeyDisplayPanelMain, "DSI-2");
    holder->game.extra[kLaunchDualStack] = "1";
    launch();
    ASSERT_EQ(holder->fds.size(), 1u);
    EXPECT_EQ(holder->fds[0].to, LaunchFd::To::Game);
    EXPECT_EQ(key(kKeyDisplayLeased), "DSI-2+DSI-1");
    ASSERT_EQ(kms.leases.size(), 1u);
    const std::vector<uint32_t>& objs = kms.leases.begin()->second;
    for (uint32_t conn : {172u, 170u})
        EXPECT_NE(std::find(objs.begin(), objs.end(), conn), objs.end()) << conn;
    Env env;
    host->gameEnvironment(holder->game, env);
    EXPECT_EQ(env.entries(), (std::vector<std::string>{"THIMSY_OUTPUT=DSI-2", "THIMSY_OUTPUT_BELOW=DSI-1"}));
    holder->end(*holder->ctx_);
    EXPECT_TRUE(kms.leases.empty());
    EXPECT_EQ(key(kKeyDisplayLeased), "");
    Env after;
    host->gameEnvironment(holder->game, after);
    EXPECT_TRUE(after.entries().empty());
}

// Two panels on a kernel that refuses: split until the first launch has told, one screen after it.
TEST_F(PanelModuleTest, ARefusalEndsTheSplit) {
    kms.refuseLeases = true;
    start();
    set(kKeyDisplayPanelMain, "DSI-2");
    EXPECT_EQ(key(kKeyDisplayPanelsSplit), "1");
    launch();
    EXPECT_TRUE(holder->fds.empty());
    EXPECT_FALSE(kms.master);
    EXPECT_EQ(key(kKeyDisplayLeases), "0");
    holder->end(*holder->ctx_);
    EXPECT_EQ(key(kKeyDisplayPanelsSplit), "0");
    EXPECT_EQ(key(kKeyDisplayPanelSecond), "");
}

// A set of both panels the kernel will not take (EINVAL) says nothing of leases: the split stays, and an
// ordinary game's lease tells. A kernel that does not know the call (ENOTTY) has refused.
TEST_F(PanelModuleTest, ADualStackSetNotTakenIsNoRefusal) {
    start();
    set(kKeyDisplayPanelMain, "DSI-2");
    holder->game.extra[kLaunchDualStack] = "1";
    kms.leaseError = EINVAL;
    launch();
    EXPECT_TRUE(holder->fds.empty());
    EXPECT_EQ(key(kKeyDisplayLeases), "");
    holder->end(*holder->ctx_);
    EXPECT_EQ(key(kKeyDisplayPanelsSplit), "1");
    kms.leaseError = ENOTTY;
    launch();
    EXPECT_EQ(key(kKeyDisplayLeases), "0");
    holder->end(*holder->ctx_);
    EXPECT_EQ(key(kKeyDisplayPanelsSplit), "0");
}

// A Dual-Stack game on one screen (or one panel left) is an ordinary game.
TEST_F(DualModuleTest, DualStackNeedsTwoPanels) {
    start();
    set(kKeyDisplayMode, "dual");
    holder->game.extra[kLaunchDualStack] = "1";
    launch();
    ASSERT_EQ(holder->fds.size(), 2u);   // Dual Screen's two leases, as for any game
    EXPECT_EQ(holder->fds[1].to, LaunchFd::To::Overlay);
}

TEST_F(PanelModuleTest, OnePanelLeftIsOneScreen) {
    start();
    set(kKeyDisplayPanelMain, "DSI-2");
    svc.write("/sys/class/drm/card0-DSI-1/status", "disconnected\n");
    hotplug();
    EXPECT_EQ(key(kKeyDisplayPanelSecond), "");
    EXPECT_EQ(key(kKeyDisplayPanelsSplit), "0");
    launch();
    EXPECT_TRUE(holder->fds.empty());
}

}  // namespace
}  // namespace session
}  // namespace thimsy
