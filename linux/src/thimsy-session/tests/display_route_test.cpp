// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Docked output (core/DisplayRoute.h, modules/DisplayRoute.cpp; FEATURE-GAPS D-2, D-10; DECISIONS.md
// CU-DISP-OUT): the pure rule, then the module through ModuleHost with a fake clock, a temporary
// store and sysfs, and a fake Services whose game and Nano the test sets: the hotplug watch and its
// settle time, the keys it publishes, the route held during a game and published as the next Nano's
// environment is built, and that nothing is asked of Nano when the route changes: Nano follows it in
// place (CU-W40-D7-3).
#include <dirent.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/AudioRoute.h"
#include "core/DisplayRoute.h"
#include "core/Module.h"
#include "gtest/gtest.h"
#include "io/Sysfs.h"
#include "modules/DisplayRoute.h"
#include "thimsy/config.h"
#include "thimsy/json.h"
#include "thimsy/uevent.h"

using namespace thimsy;
using namespace thimsy::session;

namespace {

// ---- The rule ----------------------------------------------------------------------------------

DisplayFacts arcFacts(bool hdmi) {
    DisplayFacts f;
    f.listed.push_back(DisplayOutputSpec{"HDMI-A-1", "hdmi"});
    f.connected["DSI-1"] = true;
    f.connected["HDMI-A-1"] = hdmi;
    return f;
}

TEST(DisplayRouteRule, DockedOnAConnectedListedOutput) {
    DisplayRoute r = chooseDisplayRoute(arcFacts(true));
    EXPECT_TRUE(r.docked);
    EXPECT_EQ(r.output, "HDMI-A-1");
    EXPECT_TRUE(r.hdmi);
    EXPECT_TRUE(r.external);
    EXPECT_NE(r.why.find("docked on HDMI-A-1"), std::string::npos);
}

TEST(DisplayRouteRule, NoMonitorThePanel) {
    DisplayRoute r = chooseDisplayRoute(arcFacts(false));
    EXPECT_FALSE(r.docked);
    EXPECT_EQ(r.output, "panel");
    EXPECT_FALSE(r.hdmi);
    EXPECT_TRUE(r.external);
    EXPECT_NE(r.why.find("no listed output"), std::string::npos);
}

TEST(DisplayRouteRule, TheModeAsAndroidReadsIt) {
    // Unset, empty, docked and anything unknown are Docked.
    for (const char* m : {"", "docked", "Docked", "tv", " dual"}) {
        DisplayFacts f = arcFacts(true);
        f.mode = m;
        EXPECT_TRUE(chooseDisplayRoute(f).docked) << m;
    }
    // Mirror is not done on Linux yet, nor Dual Screen while the screens are not arranged so: the
    // panel, the monitor left dark.
    for (const char* m : {"dual", "mirror"}) {
        DisplayFacts f = arcFacts(true);
        f.mode = m;
        DisplayRoute r = chooseDisplayRoute(f);
        EXPECT_FALSE(r.docked) << m;
        EXPECT_EQ(r.output, "panel") << m;
        EXPECT_TRUE(r.hdmi) << m;
        EXPECT_NE(r.why.find(m), std::string::npos) << r.why;
    }
}

// Arranged as Dual Screen (the DualScreen module's main_now): Nano's output is the main screen, never
// docked; the second screen is the DualScreen module's key (DUAL-1b2).
TEST(DisplayRouteRule, DualScreenShowsOnTheMainScreen) {
    DisplayFacts f = arcFacts(true);
    f.mode = "dual";
    f.dualMain = "monitor";
    DisplayRoute r = chooseDisplayRoute(f);
    EXPECT_FALSE(r.docked);
    EXPECT_EQ(r.output, "HDMI-A-1");
    EXPECT_EQ(r.why, "dual screen: HDMI-A-1 is the main screen");
    f.dualMain = "panel";
    r = chooseDisplayRoute(f);
    EXPECT_FALSE(r.docked);
    EXPECT_EQ(r.output, "panel");
    EXPECT_EQ(r.why, "dual screen: the panel is the main screen");
    // A main_now left from Dual Screen does nothing in another mode, nor with the monitor unplugged.
    f.mode = "mirror";
    f.dualMain = "monitor";
    EXPECT_EQ(chooseDisplayRoute(f).output, "panel");
    f = arcFacts(false);
    f.mode = "dual";
    f.dualMain = "monitor";
    EXPECT_EQ(chooseDisplayRoute(f).output, "panel");
    f = arcFacts(true);
    f.dualMain = "panel";   // docked: main_now is not read
    EXPECT_EQ(chooseDisplayRoute(f).output, "HDMI-A-1");
}

TEST(DisplayRouteRule, OnlyListedOutputsDock) {
    DisplayFacts f;
    f.connected["HDMI-A-1"] = true;   // a monitor on a device whose device.json lists none
    DisplayRoute r = chooseDisplayRoute(f);
    EXPECT_FALSE(r.docked);
    EXPECT_EQ(r.output, "panel");
    EXPECT_TRUE(r.hdmi);              // the fact is published all the same
    EXPECT_FALSE(r.external);
    // A listed output that the card does not have.
    f.listed.push_back(DisplayOutputSpec{"HDMI-A-2", "hdmi"});
    r = chooseDisplayRoute(f);
    EXPECT_FALSE(r.docked);
    EXPECT_TRUE(r.external);
}

TEST(DisplayRouteRule, TheFirstConnectedInDeviceJsonOrder) {
    DisplayFacts f;
    f.listed = {{"DP-1", "dp"}, {"HDMI-A-1", "hdmi"}};
    f.connected["HDMI-A-1"] = true;
    f.connected["DP-1"] = false;
    EXPECT_EQ(chooseDisplayRoute(f).output, "HDMI-A-1");
    f.connected["DP-1"] = true;
    EXPECT_EQ(chooseDisplayRoute(f).output, "DP-1");
    EXPECT_TRUE(chooseDisplayRoute(f).hdmi);   // HDMI-A-1 still connected
}

TEST(DisplayRouteRule, ConnectedListedIsTheFactsInDeviceJsonOrder) {
    DisplayFacts f;
    f.listed = {{"DP-1", "dp"}, {"HDMI-A-1", "hdmi"}};
    f.connected["HDMI-A-1"] = true;
    f.connected["DP-1"] = true;
    f.connected["DSI-1"] = true;   // a panel is not a listed output
    EXPECT_EQ(chooseDisplayRoute(f).connectedListed, (std::vector<std::string>{"DP-1", "HDMI-A-1"}));
    f.connected["DP-1"] = false;
    EXPECT_EQ(chooseDisplayRoute(f).connectedListed, (std::vector<std::string>{"HDMI-A-1"}));
}

TEST(DisplayRouteRule, ThePanelForADockNotice) {
    DisplayFacts f = arcFacts(true);
    f.panelNotice = true;
    DisplayRoute r = chooseDisplayRoute(f);
    EXPECT_TRUE(r.docked);   // still Docked, as Android keeps the mode
    EXPECT_EQ(r.output, "panel");
    // No monitor, or not docked: the ask changes nothing.
    f = arcFacts(false);
    f.panelNotice = true;
    EXPECT_FALSE(chooseDisplayRoute(f).docked);
}

TEST(DisplayRouteRule, ConnectorEntries) {
    EXPECT_EQ(drmConnectorOfEntry("card0-HDMI-A-1"), "HDMI-A-1");
    EXPECT_EQ(drmConnectorOfEntry("card12-DSI-1"), "DSI-1");
    EXPECT_EQ(drmConnectorOfEntry("card0"), "");
    EXPECT_EQ(drmConnectorOfEntry("card0-"), "");
    EXPECT_EQ(drmConnectorOfEntry("renderD128"), "");
    EXPECT_EQ(drmConnectorOfEntry("version"), "");
    EXPECT_EQ(drmConnectorOfEntry("cardX-HDMI-A-1"), "");
    EXPECT_TRUE(isHdmiConnectorName("HDMI-A-1"));
    EXPECT_TRUE(isHdmiConnectorName("HDMI-B-1"));
    EXPECT_FALSE(isHdmiConnectorName("DP-1"));
    EXPECT_FALSE(isHdmiConnectorName("DSI-1"));
}

// ---- The module --------------------------------------------------------------------------------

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
    std::string tmpl = std::string(t && *t ? t : "/tmp") + "/thimsy-display-route-test-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    return mkdtemp(buf.data()) ? std::string(buf.data()) : std::string();
}

void mkdirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); ++i) {
        if (i == path.size() || path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
    }
}

void writeFile(const std::string& path, const std::string& text) {
    mkdirs(path.substr(0, path.rfind('/')));
    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    ASSERT_GE(fd, 0) << path;
    ASSERT_EQ(write(fd, text.data(), text.size()), (ssize_t)text.size());
    close(fd);
}

class FakeServices : public Services {
 public:
    FakeServices() : root_(tempDir()), sysfs_(root_) {
        ConfigStore::Roots roots;
        roots.persistFile = root_ + "/storage/.config/thimsy/persist.props";
        roots.runDir = root_ + "/run/thimsy/props";
        store_ = ConfigStore::open(roots);
    }
    ~FakeServices() override {
        store_.reset();
        if (!root_.empty()) removeTree(root_);
    }

    ConfigStore& store() override { return *store_; }
    Ms now() const override { return clock; }
    const Sysfs& sysfs() const override { return sysfs_; }
    bool fakeHw() const override { return true; }
    const json::Value& device() const override { return device_; }
    const std::string& family() const override { return family_; }
    std::string tool(const std::string& nameOrPath) const override { return "/tools/" + nameOrPath; }
    pid_t spawn(SpawnSpec, ExitFn) override { return -1; }
    void log(const std::string& msg) override { logs.push_back(msg); }
    void kmsg(const std::string& msg) override { logs.push_back("kmsg " + msg); }
    void request(const std::string& body) override { requests.push_back(body); }
    void answer(const Request&, const std::string&) override {}
    int gamePgid() const override { return game; }
    bool nanoRunning() const override { return nano; }
    void dozeReasonsChanged() override {}
    Env gameEnvironment(const GameInfo&) override { return Env(); }
    std::string holdNanoForLaunch() override { return ""; }

    bool logged(const std::string& part) const {
        for (const std::string& l : logs) {
            if (l.find(part) != std::string::npos) return true;
        }
        return false;
    }
    void setDevice(const std::string& text) { ASSERT_TRUE(json::parse(text, &device_)); }
    std::string path(const std::string& abs) const { return root_ + abs; }

    Ms clock = 10000;
    int game = 0;
    bool nano = true;
    std::vector<std::string> logs;
    std::vector<std::string> requests;

 private:
    std::string root_;
    Sysfs sysfs_;
    std::unique_ptr<ConfigStore> store_;
    json::Value device_;
    std::string family_ = "rk3566";
};

// Holds Nano for a launch and says which screen its game is for, as the Launch module does.
class Launcher : public Module {
 public:
    const char* name() const override { return "Launch"; }
    bool start(Context& ctx) override {
        ctx_ = &ctx;
        return true;
    }
    void onLaunchReady(Context& ctx) override { ctx.launchScreen(output); }
    Context* ctx_ = nullptr;
    std::string output;
};

const char kArcDevice[] =
    "{\"outputs\": {\"external\": [{\"connector\": \"HDMI-A-1\", \"kind\": \"hdmi\"}]}}";

class DisplayRouteModuleTest : public testing::Test {
 protected:
    void SetUp() override {
        services.setDevice(kArcDevice);
        writeFile(services.path("/sys/class/drm/card0/dev"), "226:0\n");
        writeFile(services.path("/sys/class/drm/card0-DSI-1/status"), "connected\n");
        hdmi(false);
    }
    void TearDown() override {
        if (host) host->stop();
    }
    void start() {
        std::vector<std::unique_ptr<Module>> mods;
        mods.push_back(makeDisplayRouteModule());
        launcher = new Launcher;
        mods.push_back(std::unique_ptr<Module>(launcher));
        host.reset(new ModuleHost(std::move(mods)));
        host->start(services);
    }
    void hdmi(bool on) {
        writeFile(services.path("/sys/class/drm/card0-HDMI-A-1/status"), on ? "connected\n" : "disconnected\n");
    }
    // The kernel's uevent for a hotplug on card0.
    void hotplug() {
        Uevent ev;
        ev.action = "change";
        ev.subsystem = "drm";
        ev.devpath = "/devices/platform/display-subsystem/drm/card0";
        ev.env["HOTPLUG"] = "1";
        host->uevent(ev);
    }
    void advance(Ms ms) {
        services.clock += ms;
        host->tick();
    }
    std::string key(const char* k) { return services.store().get(k); }
    void set(const char* k, const std::string& v) {
        services.store().set(k, v);
        if (std::string(k).rfind("persist.", 0) == 0) {
            host->persistChanged();
        } else {
            host->keyChanged(k);
        }
    }
    // Nano started and showed on `where`, in its Linux Display's order: what an earlier Nano showed
    // cleared, the display up (drmEarlySplash), then what this one shows.
    void nanoShows(const std::string& where) {
        set("sys.thimsy.display.shown", "");
        set("sys.gammaos.nano.drm_active", "1");
        set("sys.thimsy.display.shown", where);
    }

    // A launch whose launch.json names this screen ("": the built-in one): Nano has gone, and the game
    // has no pid yet.
    void launch(const std::string& output) {
        services.nano = false;
        launcher->output = output;
        launcher->ctx_->holdNanoForLaunch();
        host->launchReady();
    }
    void gamePid(int pid) {
        services.game = pid;
        set("sys.thimsy.game.pid", pid > 0 ? std::to_string(pid) : std::string());
    }
    // The launch ends and the session builds the next Nano's environment.
    void launchEnds() {
        launcher->ctx_->launchEnded();
        Env env;
        host->nanoEnvironment(env);
        services.nano = true;
    }

    FakeServices services;
    Launcher* launcher = nullptr;   // owned by the host
    std::unique_ptr<ModuleHost> host;
};

TEST_F(DisplayRouteModuleTest, PublishesAtStart) {
    start();
    // The DRM facts for Nano's ghost-on-wake rule (SYNC54 slice 6): "-" for none connected.
    EXPECT_EQ(key("sys.thimsy.display.connected"), "-");
    EXPECT_EQ(key("sys.thimsy.display.output"), "panel");
    EXPECT_EQ(key("sys.thimsy.display.docked"), "0");
    EXPECT_EQ(key("sys.thimsy.display.hdmi"), "0");
    EXPECT_EQ(key("sys.thimsy.display.external"), "1");
    EXPECT_TRUE(services.logged("outputs HDMI-A-1 (settle 1000 ms)"));
    EXPECT_TRUE(services.requests.empty());
}

TEST_F(DisplayRouteModuleTest, BootedDocked) {
    hdmi(true);
    start();
    EXPECT_EQ(key("sys.thimsy.display.output"), "HDMI-A-1");
    EXPECT_EQ(key("sys.thimsy.display.docked"), "1");
    EXPECT_EQ(key("sys.thimsy.display.hdmi"), "1");
    EXPECT_EQ(key("sys.thimsy.display.connected"), "HDMI-A-1");
    // Nano starts after the module and reads the output itself: no restart.
    nanoShows("HDMI-A-1");
    EXPECT_TRUE(services.requests.empty());
}

TEST_F(DisplayRouteModuleTest, APlugInSettlesThenDocksAndNanoFollowsItself) {
    start();
    nanoShows("panel");
    hdmi(true);
    hotplug();
    advance(500);
    hotplug();   // the plug bounces: the timer moves
    advance(900);
    EXPECT_EQ(key("sys.thimsy.display.docked"), "0");   // not read yet
    advance(100);
    EXPECT_EQ(key("sys.thimsy.display.docked"), "1");
    EXPECT_EQ(key("sys.thimsy.display.output"), "HDMI-A-1");
    EXPECT_EQ(key("sys.thimsy.display.hdmi"), "1");
    // Nano moves to the monitor in place (CU-W40-D7-3): nothing is asked of the session.
    nanoShows("HDMI-A-1");
    EXPECT_TRUE(services.requests.empty());

    // Unplugged: back to the panel, Nano again in place.
    hdmi(false);
    hotplug();
    advance(1000);
    EXPECT_EQ(key("sys.thimsy.display.docked"), "0");
    EXPECT_EQ(key("sys.thimsy.display.output"), "panel");
    EXPECT_TRUE(services.requests.empty());
}

TEST_F(DisplayRouteModuleTest, DualScreenMovesNanoToTheMainScreen) {
    hdmi(true);
    services.store().set("persist.gammaos.display.mode", "dual");
    start();
    EXPECT_EQ(key("sys.thimsy.display.output"), "panel");   // not arranged yet
    set("sys.gammaos.display.main_now", "monitor");
    EXPECT_EQ(key("sys.thimsy.display.output"), "HDMI-A-1");
    EXPECT_EQ(key("sys.thimsy.display.docked"), "0");
    set("sys.gammaos.display.main_now", "panel");
    EXPECT_EQ(key("sys.thimsy.display.output"), "panel");
    EXPECT_TRUE(services.logged("dual screen: the panel is the main screen"));
    EXPECT_TRUE(services.requests.empty());
}

TEST_F(DisplayRouteModuleTest, OtherUeventsAreIgnored) {
    start();
    hdmi(true);
    Uevent ev;
    ev.action = "change";
    ev.subsystem = "drm";
    host->uevent(ev);   // no HOTPLUG (a property change, say)
    advance(5000);
    EXPECT_EQ(key("sys.thimsy.display.docked"), "0");
}

TEST_F(DisplayRouteModuleTest, APlugInDuringAGameWaitsForItsEnd) {
    start();
    nanoShows("panel");
    // A launch: Nano stops its display, the game runs.
    set("sys.gammaos.nano.drm_active", "0");
    services.nano = false;
    services.game = 4321;
    set("sys.thimsy.game.pid", "4321");
    hdmi(true);
    hotplug();
    advance(1000);
    EXPECT_EQ(key("sys.thimsy.display.hdmi"), "1");      // the fact, at once
    EXPECT_EQ(key("sys.thimsy.display.docked"), "0");    // the route held
    EXPECT_EQ(key("sys.thimsy.display.output"), "panel");
    EXPECT_TRUE(services.logged("held while the game runs"));
    EXPECT_TRUE(services.requests.empty());
    // The game ends: the session clears its pid and starts Nano, which reads the output.
    services.game = 0;
    services.nano = true;
    set("sys.thimsy.game.pid", "");
    EXPECT_EQ(key("sys.thimsy.display.docked"), "1");
    EXPECT_EQ(key("sys.thimsy.display.output"), "HDMI-A-1");
    nanoShows("HDMI-A-1");
    EXPECT_TRUE(services.requests.empty());
}

TEST_F(DisplayRouteModuleTest, AnUnplugDuringAGameIsTheStagesToHandle) {
    hdmi(true);
    start();
    services.nano = false;
    services.game = 4321;
    set("sys.thimsy.game.pid", "4321");
    hdmi(false);
    hotplug();
    advance(1000);
    // .hdmi says the monitor went; .docked still says where the game shows (STAGE-2 closes it).
    EXPECT_EQ(key("sys.thimsy.display.hdmi"), "0");
    EXPECT_EQ(key("sys.thimsy.display.docked"), "1");
    EXPECT_EQ(key("sys.thimsy.display.output"), "HDMI-A-1");
}

TEST_F(DisplayRouteModuleTest, TheModeDecides) {
    hdmi(true);
    start();
    nanoShows("HDMI-A-1");
    set("persist.gammaos.display.mode", "mirror");
    EXPECT_EQ(key("sys.thimsy.display.docked"), "0");
    EXPECT_EQ(key("sys.thimsy.display.output"), "panel");
    nanoShows("panel");
    set("persist.gammaos.display.mode", "docked");
    EXPECT_EQ(key("sys.thimsy.display.output"), "HDMI-A-1");
    EXPECT_TRUE(services.requests.empty());
}

TEST_F(DisplayRouteModuleTest, ThePanelForADockNoticeAndBack) {
    hdmi(true);
    start();
    nanoShows("HDMI-A-1");
    set("sys.thimsy.display.panel_notice", "1");   // Nano asks for the built-in screen
    EXPECT_EQ(key("sys.thimsy.display.docked"), "1");
    EXPECT_EQ(key("sys.thimsy.display.output"), "panel");
    nanoShows("panel");
    // The notice closed: the monitor again at once, as Android re-arranges (no wait for a launch
    // that gave the panel back: Nano moves in place, and the launch goes on, CU-W40-D7-3).
    set("sys.thimsy.display.panel_notice", "");
    EXPECT_EQ(key("sys.thimsy.display.output"), "HDMI-A-1");
    nanoShows("HDMI-A-1");
    EXPECT_TRUE(services.requests.empty());
}

TEST_F(DisplayRouteModuleTest, TheRouteIsPublishedDuringTheSetupOrAnOtaOrSleep) {
    // These held a restart (CU-DISP-OUT-11, -12); Nano now moves in place and holds a move itself
    // while the device sleeps (Display.h), so the route is published as for any other time.
    for (const char* key0 : {"sys.gammaos.nano.setup_active", "sys.gammaos.nano.ota_busy", "sys.thimsy.power.state"}) {
        hdmi(false);
        if (host) host->stop();
        start();
        nanoShows("panel");
        set(key0, std::string(key0) == "sys.thimsy.power.state" ? "sleeping" : "1");
        hdmi(true);
        hotplug();
        advance(kDisplaySettleMs);
        EXPECT_EQ(key("sys.thimsy.display.output"), "HDMI-A-1") << key0;
        EXPECT_TRUE(services.requests.empty()) << key0;
        set(key0, "");
    }
}

TEST_F(DisplayRouteModuleTest, TheNanoAfterAGameGetsTheRouteInItsEnvironmentStep) {
    start();
    nanoShows("panel");
    set("sys.gammaos.nano.drm_active", "0");
    services.nano = false;
    services.game = 4321;
    set("sys.thimsy.game.pid", "4321");
    hdmi(true);
    hotplug();
    advance(kDisplaySettleMs);
    EXPECT_EQ(key("sys.thimsy.display.output"), "panel");   // held
    // The game ends: the session clears the pid and builds the next Nano's environment at once,
    // before the key's change reaches the module.
    services.game = 0;
    services.store().set("sys.thimsy.game.pid", "");
    Env env;
    host->nanoEnvironment(env);
    EXPECT_EQ(key("sys.thimsy.display.output"), "HDMI-A-1");
    EXPECT_EQ(key("sys.thimsy.display.docked"), "1");   // the sound card, chosen next, reads it
    EXPECT_EQ(env.size(), 0u);                           // nothing added to the environment
    EXPECT_TRUE(services.requests.empty());
    // Then the spawn, the key's change, and the new Nano on the monitor: no restart.
    services.nano = true;
    host->keyChanged("sys.thimsy.game.pid");
    nanoShows("HDMI-A-1");
    EXPECT_TRUE(services.requests.empty());
}

TEST_F(DisplayRouteModuleTest, NoOutputListedNeverDocks) {
    services.setDevice("{}");
    hdmi(true);
    start();
    EXPECT_EQ(key("sys.thimsy.display.external"), "0");
    EXPECT_EQ(key("sys.thimsy.display.hdmi"), "1");
    EXPECT_EQ(key("sys.thimsy.display.docked"), "0");
    EXPECT_EQ(key("sys.thimsy.display.output"), "panel");
    EXPECT_TRUE(services.logged("no output in device.json"));
}

TEST_F(DisplayRouteModuleTest, DeviceJsonSettleAndPoll) {
    services.setDevice(
        "{\"outputs\": {\"external\": [{\"connector\": \"HDMI-A-1\"}, {\"connector\": \"bad name\"}],"
        " \"settle_ms\": 300, \"poll_ms\": 2000}}");
    start();
    EXPECT_TRUE(services.logged("a connector name \"bad name\" left out"));
    EXPECT_TRUE(services.logged("outputs HDMI-A-1 (settle 300 ms, poll 2000 ms)"));
    // No uevent at all (a card that sends none): the poll reads the connectors.
    hdmi(true);
    advance(1999);
    EXPECT_EQ(key("sys.thimsy.display.docked"), "0");
    advance(1);
    EXPECT_EQ(key("sys.thimsy.display.docked"), "1");
    hdmi(false);
    hotplug();
    advance(300);
    EXPECT_EQ(key("sys.thimsy.display.docked"), "0");
}

TEST_F(DisplayRouteModuleTest, NoPollUnlessAsked) {
    start();
    EXPECT_EQ(host->nextDeadline(), kNever);   // nothing wakes the session while nothing happens
    hotplug();
    EXPECT_EQ(host->nextDeadline(), services.clock + kDisplaySettleMs);
    advance(kDisplaySettleMs);
    EXPECT_EQ(host->nextDeadline(), kNever);
}

// A TV plugged in as a game starts, the settle time over before the game has a pid: the game is on the
// built-in screen, so its sound must not go to the TV.
TEST_F(DisplayRouteModuleTest, ATvPluggedInAsAGameStartsWaitsForItsEnd) {
    start();
    hdmi(true);
    hotplug();
    launch("");
    advance(kDisplaySettleMs);
    EXPECT_EQ(key("sys.thimsy.display.hdmi"), "1");
    EXPECT_EQ(key("sys.thimsy.display.docked"), "0");
    EXPECT_EQ(key("sys.thimsy.display.output"), "panel");
    gamePid(4321);
    EXPECT_EQ(key("sys.thimsy.display.docked"), "0");
    gamePid(0);
    launchEnds();
    EXPECT_EQ(key("sys.thimsy.display.docked"), "1");
    EXPECT_EQ(key("sys.thimsy.display.output"), "HDMI-A-1");
}

// The same, and the game does not start: the home that comes back is on the TV.
TEST_F(DisplayRouteModuleTest, ALaunchThatFailsLetsTheRouteGo) {
    start();
    launch("");
    hdmi(true);
    hotplug();
    advance(kDisplaySettleMs);
    EXPECT_EQ(key("sys.thimsy.display.output"), "panel");
    launchEnds();
    EXPECT_EQ(key("sys.thimsy.display.output"), "HDMI-A-1");
    EXPECT_EQ(key("sys.thimsy.display.docked"), "1");
}

// A kept app on the built-in screen, a TV plugged in, then a game started from the Quick Menu: its
// launch.json was written before the app parked, so it names the built-in screen. The app's pid goes
// first, which publishes the TV.
TEST_F(DisplayRouteModuleTest, ASwitchedGameKeepsTheScreenItWasAskedFor) {
    start();
    launch("");
    gamePid(4321);
    hdmi(true);
    hotplug();
    advance(kDisplaySettleMs);
    EXPECT_EQ(key("sys.thimsy.display.output"), "panel");
    gamePid(0);   // parked
    EXPECT_EQ(key("sys.thimsy.display.output"), "HDMI-A-1");
    launcher->ctx_->launchFollows();
    launcher->ctx_->launchScreen("");
    EXPECT_EQ(key("sys.thimsy.display.output"), "panel");
    EXPECT_EQ(key("sys.thimsy.display.docked"), "0");
    gamePid(4322);
    EXPECT_EQ(key("sys.thimsy.display.docked"), "0");
    gamePid(0);
    launchEnds();
    EXPECT_EQ(key("sys.thimsy.display.docked"), "1");
}

// The TV goes as its game starts: the route stays the game's, and .hdmi with .docked tells the stage.
TEST_F(DisplayRouteModuleTest, ATvUnpluggedAsItsGameStartsKeepsTheRoute) {
    hdmi(true);
    start();
    launch("HDMI-A-1");
    hdmi(false);
    hotplug();
    advance(kDisplaySettleMs);
    EXPECT_EQ(key("sys.thimsy.display.hdmi"), "0");
    EXPECT_EQ(key("sys.thimsy.display.docked"), "1");
    EXPECT_EQ(key("sys.thimsy.display.output"), "HDMI-A-1");
}

// Docked with the built-in screen lit for a dock notice: a launch from there changes nothing.
TEST_F(DisplayRouteModuleTest, ALaunchFromADockNoticeStaysDocked) {
    hdmi(true);
    start();
    set("sys.thimsy.display.panel_notice", "1");
    launch("DSI-1");
    EXPECT_EQ(key("sys.thimsy.display.docked"), "1");
    EXPECT_EQ(key("sys.thimsy.display.output"), "panel");
}

// Dual Screen leases the game its main screen itself, after launch.json: a Main Screen trial that the
// launch ends moves the game, and the route with it.
TEST_F(DisplayRouteModuleTest, ALaunchInDualScreenFollowsTheMainScreen) {
    hdmi(true);
    services.store().set("persist.gammaos.display.mode", "dual");
    services.store().set("sys.gammaos.display.main_now", "panel");
    start();
    launch("");
    set("sys.gammaos.display.main_now", "monitor");
    EXPECT_EQ(key("sys.thimsy.display.output"), "HDMI-A-1");
    EXPECT_EQ(key("sys.thimsy.display.docked"), "0");
}

// The session was started again during a game on the TV, which was unplugged meanwhile: the route it
// found stays the game's until it ends.
TEST_F(DisplayRouteModuleTest, ASessionStartedAgainDuringAGameKeepsItsRoute) {
    services.store().set("sys.thimsy.display.output", "HDMI-A-1");
    services.store().set("sys.thimsy.display.docked", "1");
    services.store().set("sys.thimsy.game.pid", "4321");
    services.game = 4321;
    services.nano = false;
    start();
    EXPECT_EQ(key("sys.thimsy.display.hdmi"), "0");
    EXPECT_EQ(key("sys.thimsy.display.output"), "HDMI-A-1");
    EXPECT_EQ(key("sys.thimsy.display.docked"), "1");
    gamePid(0);
    EXPECT_EQ(key("sys.thimsy.display.output"), "panel");
    EXPECT_EQ(key("sys.thimsy.display.docked"), "0");
}

}  // namespace
