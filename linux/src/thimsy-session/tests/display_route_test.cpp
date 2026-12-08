// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Docked output (core/DisplayRoute.h, modules/DisplayRoute.cpp; FEATURE-GAPS D-2, D-10; DECISIONS.md
// CU-DISP-OUT): the pure rule, then the module through ModuleHost with a fake clock, a temporary
// store and sysfs, and a fake Services whose game and Nano the test sets: the hotplug watch and its
// settle time, the keys it publishes, the route held during a game and published as the next Nano's
// environment is built, and the restart of Nano when it shows elsewhere (once per output, never during
// a game, asleep, the setup or an OTA, or while Nano's display is down; after a give-back of the panel
// only once a launch would have gone on).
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
    // Dual Screen and Mirror are not done on Linux yet: the panel, the monitor left dark.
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

TEST(DisplayRouteRule, RestartOnlyWhenNanoShowsElsewhereAtItsHome) {
    DisplayRoute docked = chooseDisplayRoute(arcFacts(true));
    DisplayRestartFacts f;
    f.nanoRunning = true;
    f.shown = "panel";
    EXPECT_TRUE(displayRestartWanted(docked, f));
    f.shown = "HDMI-A-1";
    EXPECT_FALSE(displayRestartWanted(docked, f));   // already there
    f.shown = "panel";
    f.askedFor = "HDMI-A-1";
    EXPECT_FALSE(displayRestartWanted(docked, f));   // asked once: a Nano that cannot light it stays
    f.askedFor = "";
    f.gameRunning = true;
    EXPECT_FALSE(displayRestartWanted(docked, f));   // the game keeps its output
    f.gameRunning = false;
    f.asleep = true;
    EXPECT_FALSE(displayRestartWanted(docked, f));
    f.asleep = false;
    f.busy = true;
    EXPECT_FALSE(displayRestartWanted(docked, f));   // the setup or an OTA would be lost
    f.busy = false;
    f.nanoRunning = false;
    EXPECT_FALSE(displayRestartWanted(docked, f));   // the next Nano reads the output itself
    f.nanoRunning = true;
    f.shown = "";
    EXPECT_FALSE(displayRestartWanted(docked, f));   // Nano has not shown anything yet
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

    FakeServices services;
    std::unique_ptr<ModuleHost> host;
};

TEST_F(DisplayRouteModuleTest, PublishesAtStart) {
    start();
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
    // Nano starts after the module and reads the output itself: no restart.
    nanoShows("HDMI-A-1");
    EXPECT_TRUE(services.requests.empty());
}

TEST_F(DisplayRouteModuleTest, APlugInSettlesThenDocksAndStartsNanoAgain) {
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
    ASSERT_EQ(services.requests, std::vector<std::string>({"restart-nano"}));
    EXPECT_TRUE(services.logged("Nano shows on panel, the output is HDMI-A-1: starting Nano again"));
    // The new Nano: its display goes down and comes up on the monitor. Nothing more is asked.
    set("sys.gammaos.nano.drm_active", "0");
    nanoShows("HDMI-A-1");
    EXPECT_EQ(services.requests.size(), 1u);

    // Unplugged: back to the panel, and Nano again.
    hdmi(false);
    hotplug();
    advance(1000);
    EXPECT_EQ(key("sys.thimsy.display.docked"), "0");
    EXPECT_EQ(key("sys.thimsy.display.output"), "panel");
    EXPECT_EQ(services.requests.size(), 2u);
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

TEST_F(DisplayRouteModuleTest, ANanoThatCannotLightTheMonitorIsAskedOnce) {
    start();
    nanoShows("panel");
    hdmi(true);
    hotplug();
    advance(1000);
    ASSERT_EQ(services.requests.size(), 1u);
    // The restarted Nano could not light HDMI (no mode, the modeset refused): it shows the panel.
    set("sys.gammaos.nano.drm_active", "0");
    nanoShows("panel");
    set("sys.thimsy.power.state", "awake");
    EXPECT_EQ(services.requests.size(), 1u);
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
    EXPECT_TRUE(services.requests.empty());   // Nano's display is not up yet (drm_active 0)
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
    ASSERT_EQ(services.requests.size(), 1u);
    nanoShows("panel");
    set("persist.gammaos.display.mode", "docked");
    EXPECT_EQ(key("sys.thimsy.display.output"), "HDMI-A-1");
    EXPECT_EQ(services.requests.size(), 2u);
}

TEST_F(DisplayRouteModuleTest, ThePanelForADockNoticeAndBack) {
    hdmi(true);
    start();
    nanoShows("HDMI-A-1");
    set("sys.thimsy.display.panel_notice", "1");   // Nano asks for the built-in screen
    EXPECT_EQ(key("sys.thimsy.display.docked"), "1");
    EXPECT_EQ(key("sys.thimsy.display.output"), "panel");
    ASSERT_EQ(services.requests.size(), 1u);
    nanoShows("panel");
    set("sys.thimsy.display.panel_notice", "");    // the notice closed
    EXPECT_EQ(key("sys.thimsy.display.output"), "HDMI-A-1");
    // The restart waits for a launch that may have given the panel back (kDisplayGiveBackWaitMs).
    EXPECT_EQ(services.requests.size(), 1u);
    advance(kDisplayGiveBackWaitMs - 1);
    EXPECT_EQ(services.requests.size(), 1u);
    advance(1);
    EXPECT_EQ(services.requests.size(), 2u);
}

TEST_F(DisplayRouteModuleTest, ALaunchThatGivesThePanelBackIsNotLost) {
    hdmi(true);
    start();
    nanoShows("HDMI-A-1");
    set("sys.thimsy.display.panel_notice", "1");
    ASSERT_EQ(services.requests.size(), 1u);
    nanoShows("panel");
    // A launch: Nano gives the panel back, its launch waits up to 3 s for the screens
    // (dockArrangeWaiting), then Nano stops its display and the game starts.
    set("sys.thimsy.display.panel_notice", "");
    EXPECT_EQ(key("sys.thimsy.display.output"), "HDMI-A-1");
    advance(3000);
    EXPECT_EQ(services.requests.size(), 1u);
    set("sys.gammaos.nano.drm_active", "0");
    services.nano = false;
    services.game = 4321;
    set("sys.thimsy.game.pid", "4321");
    advance(kDisplayGiveBackWaitMs);
    EXPECT_EQ(services.requests.size(), 1u);   // the launch went on
    // The game ends; the Nano after it reads the output itself.
    services.game = 0;
    services.nano = true;
    set("sys.thimsy.game.pid", "");
    nanoShows("HDMI-A-1");
    EXPECT_EQ(services.requests.size(), 1u);
}

TEST_F(DisplayRouteModuleTest, TheAskAgainCancelsTheWait) {
    hdmi(true);
    start();
    nanoShows("HDMI-A-1");
    set("sys.thimsy.display.panel_notice", "1");
    nanoShows("panel");
    set("sys.thimsy.display.panel_notice", "");
    set("sys.thimsy.display.panel_notice", "1");   // asked again before the wait ran out
    EXPECT_EQ(key("sys.thimsy.display.output"), "panel");
    advance(kDisplayGiveBackWaitMs);
    EXPECT_EQ(services.requests.size(), 1u);       // Nano is already on the panel
}

TEST_F(DisplayRouteModuleTest, NoRestartDuringTheSetupOrAnOta) {
    for (const char* busyKey : {"sys.gammaos.nano.setup_active", "sys.gammaos.nano.ota_busy"}) {
        services.requests.clear();
        hdmi(false);
        if (host) host->stop();
        start();
        nanoShows("panel");
        set(busyKey, "1");
        hdmi(true);
        hotplug();
        advance(kDisplaySettleMs);
        EXPECT_EQ(key("sys.thimsy.display.output"), "HDMI-A-1") << busyKey;
        EXPECT_TRUE(services.requests.empty()) << busyKey;   // the setup or the OTA goes on
        set(busyKey, "0");
        EXPECT_EQ(services.requests, std::vector<std::string>({"restart-nano"})) << busyKey;
        set("sys.gammaos.nano.drm_active", "0");
        nanoShows("HDMI-A-1");
        set("sys.gammaos.nano.drm_active", "0");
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

TEST_F(DisplayRouteModuleTest, NoRestartWhileAsleep) {
    start();
    nanoShows("panel");
    set("sys.thimsy.power.state", "sleeping");
    hdmi(true);
    hotplug();
    advance(1000);
    EXPECT_EQ(key("sys.thimsy.display.output"), "HDMI-A-1");
    EXPECT_TRUE(services.requests.empty());
    set("sys.thimsy.power.state", "awake");
    EXPECT_EQ(services.requests, std::vector<std::string>({"restart-nano"}));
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

}  // namespace
