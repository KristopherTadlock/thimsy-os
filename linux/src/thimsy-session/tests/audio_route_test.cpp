// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// External Display > Audio Output: the card rule (core/AudioRoute.h, W38-audio) and the AudioCard
// module (modules/AudioCard.h, AUDIO-ROUTE): the card published on every change of the key, the dock
// and the connectors, each game's ALSA_CARD chosen at its launch, and the route mode in Nano's and
// each game's environment. The module runs through ModuleHost with a fake Services over a temporary
// store and a temporary sysfs root.
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "core/AudioRoute.h"
#include "core/Module.h"
#include "gtest/gtest.h"
#include "io/Sysfs.h"
#include "modules/AudioCard.h"
#include "thimsy/config.h"
#include "thimsy/json.h"
#include "thimsy/uevent.h"

using namespace thimsy;
using namespace thimsy::session;

namespace {

// The ARCs' cards (board/rk3566/common/README.md): HDMI card 0, the RK817 codec card 1.
AudioCards arc() {
    AudioCards c;
    c.builtin = "1";
    c.hdmi = "0";
    return c;
}

AudioFacts docked(const std::string& value) {
    AudioFacts f;
    f.value = value;
    f.hdmiConnected = true;
    f.docked = true;
    f.hdmiCardFound = true;
    f.hdmiCardId = "hdmisound";
    return f;
}

bool toHdmi(const AudioRoute& r) { return r.out == AudioOut::Hdmi; }

}  // namespace

TEST(AudioRoute, MonitorIsTheDefaultAndAnyOtherValue) {
    // Android's GammaosMonitorAudio: unset, empty, unknown and "monitor" all play on the monitor.
    for (const char* v : {"monitor", "", "tv", "Monitor", "speaker"}) {
        AudioRoute r = chooseAudioRoute(arc(), docked(v));
        EXPECT_TRUE(toHdmi(r)) << v;
        EXPECT_EQ(r.card, std::string("0")) << v;
    }
}

TEST(AudioRoute, SpeakersKeepsTheBuiltInCard) {
    AudioRoute r = chooseAudioRoute(arc(), docked("speakers"));
    EXPECT_FALSE(toHdmi(r));
    EXPECT_EQ(r.card, std::string("1"));
    EXPECT_NE(r.why.find("Built-in Speakers"), std::string::npos);
    // Trimmed as Android's value.trim() (GammaosMonitorAudioCheck pins the first two).
    for (const char* v : {" speakers", "speakers\n", "\tspeakers\r\n"}) {
        AudioRoute t = chooseAudioRoute(arc(), docked(v));
        EXPECT_FALSE(toHdmi(t)) << v;
        EXPECT_EQ(t.card, std::string("1")) << v;
    }
}

TEST(AudioRoute, AMonitorWithNoPictureGetsNoSound) {
    // HDMI connected, but Linux does not show Nano there (Docked, D-2, not written): the built-in card.
    AudioFacts f = docked("monitor");
    f.docked = false;
    AudioRoute r = chooseAudioRoute(arc(), f);
    EXPECT_FALSE(toHdmi(r));
    EXPECT_EQ(r.card, std::string("1"));
    EXPECT_NE(r.why.find("no picture"), std::string::npos);
}

TEST(AudioRoute, TrimLikeJava) {
    EXPECT_EQ(trimLikeJava(" \t speakers \r\n"), "speakers");
    EXPECT_EQ(trimLikeJava("\x01speakers\x1f"), "speakers");
    EXPECT_EQ(trimLikeJava("spea kers"), "spea kers");
    EXPECT_EQ(trimLikeJava("  "), "");
    EXPECT_EQ(trimLikeJava(""), "");
}

TEST(AudioRoute, NoMonitorMeansTheBuiltInCard) {
    AudioFacts f = docked("monitor");
    f.hdmiConnected = false;
    AudioRoute r = chooseAudioRoute(arc(), f);
    EXPECT_FALSE(toHdmi(r));
    EXPECT_EQ(r.card, std::string("1"));
    EXPECT_NE(r.why.find("connected"), std::string::npos);
}

TEST(AudioRoute, ADeviceWithoutAnHdmiCardAlwaysUsesItsOwn) {
    AudioCards c = arc();
    c.hdmi.clear();
    EXPECT_EQ(chooseAudioRoute(c, docked("monitor")).card, std::string("1"));
    // A device.json naming the built-in card as the HDMI one is no HDMI card.
    c.hdmi = "1";
    AudioRoute r = chooseAudioRoute(c, docked("monitor"));
    EXPECT_FALSE(toHdmi(r));
    EXPECT_EQ(r.card, std::string("1"));
    // No card_index at all: card 0, as the session and D20sound default.
    AudioCards none;
    EXPECT_EQ(chooseAudioRoute(none, docked("monitor")).card, std::string("0"));
    none.builtin.clear();
    EXPECT_EQ(chooseAudioRoute(none, docked("speakers")).card, std::string("0"));
}

TEST(AudioRoute, AnHdmiCardThatIsNotThereFallsBack) {
    AudioFacts f = docked("monitor");
    f.hdmiCardFound = false;
    AudioRoute r = chooseAudioRoute(arc(), f);
    EXPECT_FALSE(toHdmi(r));
    EXPECT_EQ(r.card, std::string("1"));
    EXPECT_NE(r.why.find("not there"), std::string::npos);
}

TEST(AudioRoute, ANamedHdmiCardMustMatchItsId) {
    AudioCards c = arc();
    c.hdmiName = "hdmi_sound";
    EXPECT_TRUE(toHdmi(chooseAudioRoute(c, docked("monitor"))));
    AudioFacts f = docked("monitor");
    f.hdmiCardId = "rk817ext";   // the order differs on this kernel
    AudioRoute r = chooseAudioRoute(c, f);
    EXPECT_FALSE(toHdmi(r));
    EXPECT_EQ(r.card, std::string("1"));
    EXPECT_NE(r.why.find("rk817ext"), std::string::npos);
    f.hdmiCardId.clear();   // id unreadable
    EXPECT_FALSE(toHdmi(chooseAudioRoute(c, f)));
    // Without a name, the index alone decides.
    c.hdmiName.clear();
    EXPECT_TRUE(toHdmi(chooseAudioRoute(c, f)));
}

TEST(AudioRoute, HdmiConnectorNames) {
    EXPECT_TRUE(isHdmiConnector("card0-HDMI-A-1"));
    EXPECT_TRUE(isHdmiConnector("card1-HDMI-A-2"));
    EXPECT_FALSE(isHdmiConnector("card0"));
    EXPECT_FALSE(isHdmiConnector("card0-DSI-1"));
    EXPECT_FALSE(isHdmiConnector("card0-eDP-1"));
    EXPECT_FALSE(isHdmiConnector("card0-DP-1"));
    EXPECT_FALSE(isHdmiConnector("renderD128"));
    EXPECT_FALSE(isHdmiConnector("version"));
    EXPECT_FALSE(isHdmiConnector("card0-"));
    EXPECT_FALSE(isHdmiConnector(""));
}

TEST(AudioRoute, ConnectorStatus) {
    EXPECT_TRUE(connectorConnected("connected"));
    EXPECT_TRUE(connectorConnected("connected\n"));
    EXPECT_FALSE(connectorConnected("disconnected"));
    EXPECT_FALSE(connectorConnected("unknown"));
    EXPECT_FALSE(connectorConnected(""));
}

TEST(AudioRoute, AlsaCardIds) {
    EXPECT_EQ(alsaCardId("rk817_ext"), std::string("rk817ext"));
    EXPECT_EQ(alsaCardId("hdmi-sound"), std::string("hdmisound"));
    EXPECT_EQ(alsaCardId("HDMI"), std::string("HDMI"));
    EXPECT_EQ(alsaCardId("a_very-long_card_name_indeed"), std::string("averylongcardna"));
    EXPECT_EQ(alsaCardId(""), std::string());
}

TEST(AudioRoute, CardsFromDeviceJson) {
    json::Value dj;
    ASSERT_TRUE(json::parse("{\"audio\": {\"card\": \"rk817_ext\", \"card_index\": 1, \"hdmi_card_index\": 0, "
                            "\"hdmi_card\": \"hdmi_sound\"}}",
                            &dj));
    AudioCards c = audioCardsFromDevice(dj);
    EXPECT_EQ(c.builtin, std::string("1"));
    EXPECT_EQ(c.hdmi, std::string("0"));
    EXPECT_EQ(c.hdmiName, std::string("hdmi_sound"));
    // No audio block: card 0 and no HDMI card; a negative index is none.
    ASSERT_TRUE(json::parse("{\"audio\": {\"hdmi_card_index\": -1}}", &dj));
    c = audioCardsFromDevice(dj);
    EXPECT_EQ(c.builtin, std::string("0"));
    EXPECT_TRUE(c.hdmi.empty());
    EXPECT_EQ(audioCardsFromDevice(json::Value()).builtin, std::string("0"));
}

TEST(AudioRoute, RouteMode) {
    EXPECT_EQ(routeModeFrom(""), RouteMode::Live);   // unset: the default
    EXPECT_EQ(routeModeFrom("live"), RouteMode::Live);
    EXPECT_EQ(routeModeFrom("launch"), RouteMode::Launch);
    EXPECT_EQ(routeModeFrom(" launch\n"), RouteMode::Launch);
    EXPECT_EQ(routeModeFrom("Launch"), RouteMode::Live);   // as the key's other values: exact
    EXPECT_EQ(std::string(routeModeName(RouteMode::Live)), std::string("live"));
    EXPECT_EQ(std::string(routeModeName(RouteMode::Launch)), std::string("launch"));
    // No routing plugin for the program's ABI: "launch", whatever the key says.
    EXPECT_EQ(effectiveRouteMode(RouteMode::Live, true), RouteMode::Live);
    EXPECT_EQ(effectiveRouteMode(RouteMode::Live, false), RouteMode::Launch);
    EXPECT_EQ(effectiveRouteMode(RouteMode::Launch, true), RouteMode::Launch);
    EXPECT_EQ(std::string(routePluginFor("armhf")), std::string(kRoutePlugin32));
    EXPECT_EQ(std::string(routePluginFor("aarch64")), std::string(kRoutePlugin64));
    EXPECT_EQ(std::string(routePluginFor("")), std::string(kRoutePlugin64));
}

TEST(AudioRoute, RoutableCards) {
    for (const char* c : {"0", "1", "7"}) EXPECT_TRUE(routableCard(c)) << c;
    for (const char* c : {"8", "10", "", " 1", "-1", "hdmisound"}) EXPECT_FALSE(routableCard(c)) << c;
}

// ---- The AudioCard module ----------------------------------------------------------------------

namespace {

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
    std::string tmpl = std::string(t && *t ? t : "/tmp") + "/thimsy-audio-card-test-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    return mkdtemp(buf.data()) ? std::string(buf.data()) : std::string();
}

void makeDirs(const std::string& dir) {
    for (size_t i = 1; i <= dir.size(); ++i) {
        if (i == dir.size() || dir[i] == '/') mkdir(dir.substr(0, i).c_str(), 0755);
    }
}

// The session's side, faked: a real store and a sysfs root in a temporary directory, and a clock
// the test moves.
class FakeServices : public Services {
 public:
    FakeServices() : root_(tempDir()), sysfs_(root_) {
        ConfigStore::Roots roots;
        roots.persistFile = root_ + "/storage/.config/thimsy/persist.props";
        roots.runDir = root_ + "/run/thimsy/props";
        makeDirs(root_ + "/storage/.config/thimsy");
        makeDirs(roots.runDir);
        store_ = ConfigStore::open(roots);
        // The ARCs: HDMI card 0, the RK817 codec card 1 (board/rk3566/common/README.md).
        json::parse("{\"audio\": {\"card\": \"rk817_ext\", \"card_index\": 1, \"hdmi_card_index\": 0}}", &device_);
    }
    ~FakeServices() override {
        store_.reset();
        if (!root_.empty()) removeTree(root_);
    }

    void write(const std::string& abs, const std::string& text) {
        const std::string p = root_ + abs;
        makeDirs(p.substr(0, p.rfind('/')));
        std::ofstream(p) << text;
    }
    void remove(const std::string& abs) { removeTree(root_ + abs); }
    void setDevice(const std::string& text) { json::parse(text, &device_); }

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
    void request(const std::string&) override {}
    void answer(const Request&, const std::string&) override {}
    int gamePgid() const override { return 0; }
    bool nanoRunning() const override { return true; }
    void dozeReasonsChanged() override {}
    Env gameEnvironment(const GameInfo& game) override {
        Env env;
        if (host) host->gameEnvironment(game, env);
        return env;
    }

    bool logged(const std::string& part) const {
        for (const std::string& l : logs) {
            if (l.find(part) != std::string::npos) return true;
        }
        return false;
    }

    Ms clock = 10000;
    ModuleHost* host = nullptr;
    std::vector<std::string> logs;

 private:
    std::string root_;
    Sysfs sysfs_;
    std::unique_ptr<ConfigStore> store_;
    json::Value device_;
    std::string family_ = "rk3566";
};

Uevent event(const std::string& subsystem) {
    Uevent ev;
    ev.action = "change";
    ev.subsystem = subsystem;
    ev.devpath = "/devices/fake/x";
    return ev;
}

class AudioCardTest : public testing::Test {
 protected:
    void SetUp() override {
        services.write("/proc/asound/card0/id", "hdmisound\n");
        services.write("/proc/asound/card1/id", "rk817ext\n");
        services.write("/sys/class/drm/card0-DSI-1/status", "connected\n");
        services.write("/sys/class/drm/card0-HDMI-A-1/status", "disconnected\n");
        services.write(kRoutePlugin64, "");
    }
    void start() {
        std::vector<std::unique_ptr<Module>> mods;
        mods.push_back(makeAudioCardModule());
        host.reset(new ModuleHost(std::move(mods)));
        services.host = host.get();
        host->start(services);
    }
    void TearDown() override {
        if (host) host->stop();
    }

    std::string card() { return services.store().get(kKeyAudioCard); }
    void setRun(const std::string& key, const std::string& value) {
        services.store().set(key, value);
        host->keyChanged(key);
    }
    void setPersist(const std::string& key, const std::string& value) {
        services.store().set(key, value);
        host->persistChanged();
    }
    // A uevent, then the settle time.
    void hotplug(const std::string& subsystem) {
        host->uevent(event(subsystem));
        services.clock += 300;
        host->tick();
    }
    Env game(const std::string& abi = "aarch64") {
        GameInfo g;
        g.definition = "retroarch";
        g.kind = "retroarch";
        g.abi = abi;
        return services.gameEnvironment(g);
    }

    FakeServices services;
    std::unique_ptr<ModuleHost> host;
};

}  // namespace

// The facts Session::chooseAudioCard and the module both read (review: one reader, one rule).
TEST_F(AudioCardTest, ReadAudioFactsReadsTheKeysTheConnectorsAndTheCard) {
    const AudioCards cards = audioCardsFromDevice(services.device());
    AudioFacts f = readAudioFacts(services.store(), services.sysfs(), cards);
    EXPECT_EQ(f.value, std::string());
    EXPECT_FALSE(f.docked);
    EXPECT_FALSE(f.hdmiConnected);   // the DSI panel is connected, the HDMI connector is not
    EXPECT_TRUE(f.hdmiCardFound);
    EXPECT_EQ(f.hdmiCardId, std::string("hdmisound"));
    services.store().set(kKeyDisplayAudio, "speakers");
    services.store().set(kKeyDisplayDocked, "1");
    services.write("/sys/class/drm/card0-HDMI-A-1/status", "connected
");
    services.remove("/proc/asound/card0");
    f = readAudioFacts(services.store(), services.sysfs(), cards);
    EXPECT_EQ(f.value, std::string("speakers"));
    EXPECT_TRUE(f.docked);
    EXPECT_TRUE(f.hdmiConnected);
    EXPECT_FALSE(f.hdmiCardFound);
    EXPECT_EQ(f.hdmiCardId, std::string());
    // No HDMI card in device.json: its card is not looked for.
    AudioCards none;
    none.builtin = "1";
    services.write("/proc/asound/card0/id", "hdmisound
");
    f = readAudioFacts(services.store(), services.sysfs(), none);
    EXPECT_FALSE(f.hdmiCardFound);
}

TEST_F(AudioCardTest, PublishesTheBuiltInCardAtStart) {
    start();
    EXPECT_EQ(host->names(), (std::vector<std::string>{"AudioCard"}));
    EXPECT_EQ(card(), std::string("1"));
    EXPECT_TRUE(services.logged("AudioCard: card 1 (no HDMI connector is connected), after the session started"));
    EXPECT_TRUE(host->subsystems().count("drm"));
    EXPECT_TRUE(host->subsystems().count("sound"));
    EXPECT_TRUE(host->watchesPersistKeys());
}

TEST_F(AudioCardTest, TheDockAndTheKeyMoveTheCardAtOnce) {
    services.write("/sys/class/drm/card0-HDMI-A-1/status", "connected\n");
    start();
    EXPECT_EQ(card(), std::string("1"));   // connected, but Nano's picture is not on it
    setRun(kKeyDisplayDocked, "1");
    EXPECT_EQ(card(), std::string("0"));
    EXPECT_TRUE(services.logged("card 0 (Audio Output is Monitor and Nano is docked on HDMI), after "
                                "sys.thimsy.display.docked changed"));
    setPersist(kKeyDisplayAudio, "speakers");
    EXPECT_EQ(card(), std::string("1"));
    setPersist(kKeyDisplayAudio, "monitor");
    EXPECT_EQ(card(), std::string("0"));
    setRun(kKeyDisplayDocked, "");   // undocked: the key is cleared
    EXPECT_EQ(card(), std::string("1"));
}

TEST_F(AudioCardTest, AHotplugIsReadOnceItSettles) {
    start();
    setRun(kKeyDisplayDocked, "1");
    EXPECT_EQ(card(), std::string("1"));   // docked, but the connector reads disconnected
    services.write("/sys/class/drm/card0-HDMI-A-1/status", "connected\n");
    host->uevent(event("drm"));
    services.clock += 299;
    host->tick();
    EXPECT_EQ(card(), std::string("1"));   // not yet: the burst may go on
    host->uevent(event("drm"));            // a second event moves the deadline
    services.clock += 299;
    host->tick();
    EXPECT_EQ(card(), std::string("1"));
    services.clock += 1;
    host->tick();
    EXPECT_EQ(card(), std::string("0"));
    EXPECT_TRUE(services.logged("after a drm or sound uevent"));
    // The HDMI card goes and comes back (a sound uevent): the built-in card meanwhile.
    services.remove("/proc/asound/card0");
    hotplug("sound");
    EXPECT_EQ(card(), std::string("1"));
    services.write("/proc/asound/card0/id", "hdmisound\n");
    hotplug("sound");
    EXPECT_EQ(card(), std::string("0"));
    // A uevent of a subsystem it did not declare does not reach it.
    services.remove("/proc/asound/card0");
    host->uevent(event("power_supply"));
    services.clock += 1000;
    host->tick();
    EXPECT_EQ(card(), std::string("0"));
}

TEST_F(AudioCardTest, EachGameGetsTheCardOfItsLaunch) {
    services.write("/sys/class/drm/card0-HDMI-A-1/status", "connected\n");
    start();
    Env env = game();
    EXPECT_EQ(env.get("ALSA_CARD"), std::string("1"));
    EXPECT_EQ(env.get(kEnvAudioRoute), std::string("live"));
    // Docked without anything else telling the module (as if the key watch were late): the launch
    // reads the facts again, so the next game plays on the monitor.
    services.store().set(kKeyDisplayDocked, "1");
    env = game();
    EXPECT_EQ(env.get("ALSA_CARD"), std::string("0"));
    EXPECT_EQ(card(), std::string("0"));
    EXPECT_TRUE(services.logged("after a game starts"));
}

TEST_F(AudioCardTest, TheRouteModeFollowsTheKeyAndThePlugins) {
    start();
    EXPECT_TRUE(services.logged("route mode live for aarch64 programs, launch for armhf ones"));
    Env nano;
    host->nanoEnvironment(nano);
    EXPECT_EQ(nano.get(kEnvAudioRoute), std::string("live"));
    EXPECT_FALSE(nano.has("ALSA_CARD"));   // Nano's card is Session.cpp's
    EXPECT_EQ(game("aarch64").get(kEnvAudioRoute), std::string("live"));
    EXPECT_EQ(game("armhf").get(kEnvAudioRoute), std::string("launch"));   // no 32-bit plugin
    services.write(kRoutePlugin32, "");
    EXPECT_EQ(game("armhf").get(kEnvAudioRoute), std::string("live"));
    // The fallback key: next-launch routing for every program.
    setPersist(kKeyAudioRouteMode, "launch");
    EXPECT_TRUE(services.logged("route mode 'launch' asked"));
    EXPECT_EQ(game("aarch64").get(kEnvAudioRoute), std::string("launch"));
    Env nano2;
    host->nanoEnvironment(nano2);
    EXPECT_EQ(nano2.get(kEnvAudioRoute), std::string("launch"));
    // An image without the plugin: "launch" whatever the key says.
    setPersist(kKeyAudioRouteMode, "live");
    services.remove(kRoutePlugin64);
    EXPECT_EQ(game("aarch64").get(kEnvAudioRoute), std::string("launch"));
}

TEST_F(AudioCardTest, ADeviceWithoutAnHdmiCardKeepsItsOwn) {
    services.setDevice("{\"audio\": {\"card_index\": 1}}");
    services.write("/sys/class/drm/card0-HDMI-A-1/status", "connected\n");
    services.store().set(kKeyDisplayDocked, "1");
    start();
    EXPECT_EQ(card(), std::string("1"));
    EXPECT_TRUE(services.logged("device.json names no HDMI sound card"));
    hotplug("drm");
    EXPECT_EQ(card(), std::string("1"));
}
