// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The RGB LEDs (RGB-LED; core/LedEffects.h, modules/Leds.h): the colours each setting gives, the
// effects 1-5 over time, fades and the Start+Select flash, device.json's leds block, the serial
// frame, and the module driven through ModuleHost on a fake sysfs (a multicolor device with a power
// node) and a fake UART (a regular file standing in for /dev/ttyS*), with a fake clock: the keys Nano
// writes, the effect timer that runs only while an effect runs, the screen going off, the sleep
// steps and the verb.
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "core/LedEffects.h"
#include "core/Module.h"
#include "core/Requests.h"
#include "core/SleepPlan.h"
#include "gtest/gtest.h"
#include "io/Sysfs.h"
#include "modules/Leds.h"
#include "thimsy/config.h"
#include "thimsy/json.h"

using namespace thimsy;
using namespace thimsy::session;
using leds::Frame;
using leds::Rgb;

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
    std::string tmpl = std::string(t && *t ? t : "/tmp") + "/thimsy-leds-test-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    return mkdtemp(buf.data()) ? std::string(buf.data()) : std::string();
}

void makeDirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); ++i) {
        if (i == path.size() || path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
    }
}

void spit(const std::string& path, const std::string& text) {
    makeDirs(path.substr(0, path.rfind('/')));
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f << text;
}

std::string slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

Rgb rgb(int r, int g, int b) {
    return Rgb{static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b)};
}

leds::Layout twoSides(int perSide) {
    leds::Layout l;
    l.zoneNames = {"left", "right"};
    l.zoneCounts = {perSide, perSide};
    return l;
}

// Settings from a key map; unset keys read "".
leds::Settings settingsOf(const std::vector<std::pair<std::string, std::string>>& keys) {
    return leds::readSettings([&keys](const std::string& k) {
        for (const auto& kv : keys) {
            if (kv.first == k) return kv.second;
        }
        return std::string();
    });
}

// The session's side, faked (as module_host_test.cpp's): a real store in a temporary directory, a
// clock the test moves, and the device.json the test gives.
class FakeServices : public Services {
 public:
    explicit FakeServices(const std::string& deviceJson) : root_(tempDir()), sysfs_(root_) {
        ConfigStore::Roots roots;
        roots.persistFile = root_ + "/storage/.config/thimsy/persist.props";
        roots.runDir = root_ + "/run/thimsy/props";
        store_ = ConfigStore::open(roots);
        std::string err;
        EXPECT_TRUE(json::parse(deviceJson, &device_, &err)) << err;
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
    void answer(const Request& r, const std::string& result) override { answers.push_back(doneValue(r, result)); }
    int gamePgid() const override { return 0; }
    bool nanoRunning() const override { return true; }
    void dozeReasonsChanged() override {}
    Env gameEnvironment(const GameInfo&) override { return Env(); }
    bool screenKeptOff() const override { return keptDark; }

    const std::string& root() const { return root_; }
    std::string read(const std::string& abs) const { return slurp(root_ + abs); }
    void write(const std::string& abs, const std::string& text) const { spit(root_ + abs, text); }
    bool logged(const std::string& part) const {
        for (const std::string& l : logs) {
            if (l.find(part) != std::string::npos) return true;
        }
        return false;
    }

    Ms clock = 50000;
    bool keptDark = false;   // a wake PlugWake kept dark: the backlight is still off
    std::vector<std::string> logs;
    std::vector<std::string> requests;
    std::vector<std::string> answers;

 private:
    std::string root_;
    Sysfs sysfs_;
    std::unique_ptr<ConfigStore> store_;
    json::Value device_;
    std::string family_ = "h700";
};

// Two sticks, one multicolor LED each (green first in its multi_index), and the MCU's power node.
const char kMulticolorDevice[] = R"({"id": "dev", "family": "h700", "model": "M", "leds": {
    "backend": "multicolor", "power": "/sys/class/leds/rgb:kbd_backlight",
    "zones": [{"name": "left", "nodes": ["/sys/class/leds/l"]},
              {"name": "right", "nodes": ["/sys/class/leds/r"]}]}})";

// Two zones of two LEDs on a UART: header AA 55, colours in g r b order, a sum8 over the colours.
const char kSerialDevice[] = R"({"id": "dev", "family": "h700", "model": "M", "leds": {
    "backend": "serial", "color_order": "grb",
    "serial": {"device": "/dev/ttyS9", "baud": 115200, "header": [170, 85], "trailer": [13],
               "checksum": "sum8", "checksum_from": 2},
    "zones": [{"name": "left", "count": 2}, {"name": "right", "count": 2}]}})";

class LedsModuleTest : public testing::Test {
 protected:
    void start(const char* device) {
        services.reset(new FakeServices(device));
        for (const char* n : {"/sys/class/leds/l", "/sys/class/leds/r"}) {
            services->write(std::string(n) + "/max_brightness", "255\n");
            services->write(std::string(n) + "/multi_index", "green red blue\n");
            services->write(std::string(n) + "/multi_intensity", "0 0 0\n");
            services->write(std::string(n) + "/brightness", "0\n");
        }
        services->write("/sys/class/leds/rgb:kbd_backlight/max_brightness", "1\n");
        services->write("/sys/class/leds/rgb:kbd_backlight/brightness", "0\n");
        services->write("/dev/ttyS9", "");
        for (const auto& kv : preset) services->store().set(kv.first, kv.second);
        std::vector<std::unique_ptr<Module>> mods;
        mods.push_back(makeLedsModule());
        host.reset(new ModuleHost(std::move(mods)));
        host->start(*services);
    }
    void TearDown() override {
        if (host) host->stop();
    }

    void setPersist(const std::string& key, const std::string& value) {
        services->store().set(key, value);
        host->persistChanged();
    }
    void setRun(const std::string& key, const std::string& value) {
        services->store().set(key, value);
        host->keyChanged(key);
    }
    // Moves the clock by ms in tick-sized steps, running the timers that come due.
    void advance(Ms ms) {
        const Ms end = services->clock + ms;
        while (services->clock < end) {
            const Ms next = host->nextDeadline();
            services->clock = (next == kNever || next > end) ? end : std::max(next, services->clock);
            host->tick();
        }
    }
    std::string request(const std::string& body) {
        Request r;
        std::string err;
        EXPECT_TRUE(parseRequest(body, &r, &err, &host->verbs())) << err;
        return host->request(r);
    }
    int stepHook(const std::string& id) {
        for (const ModuleStep& s : host->sleepSteps()) {
            if (s.id == id) return s.hook;
        }
        return -1;
    }

    std::vector<std::pair<std::string, std::string>> preset;
    std::unique_ptr<FakeServices> services;
    std::unique_ptr<ModuleHost> host;
};

}  // namespace

// ---- Colours and settings ------------------------------------------------------------------------

TEST(LedColours, HexBothWays) {
    Rgb c;
    EXPECT_TRUE(leds::parseHex("#3AA0FF", &c));
    EXPECT_EQ(c, rgb(0x3A, 0xA0, 0xFF));
    EXPECT_TRUE(leds::parseHex(" ff0080 ", &c));
    EXPECT_EQ(c, rgb(255, 0, 128));
    EXPECT_FALSE(leds::parseHex("#FFF", &c));
    EXPECT_FALSE(leds::parseHex("#GG0000", &c));
    EXPECT_FALSE(leds::parseHex("", &c));
    EXPECT_EQ(c, rgb(255, 0, 128));   // untouched by a refusal
    EXPECT_EQ(leds::toHex(rgb(1, 0xAB, 255)), "#01ABFF");
    EXPECT_EQ(leds::hsv(0, 1, 1), rgb(255, 0, 0));
    EXPECT_EQ(leds::hsv(120, 1, 1), rgb(0, 255, 0));
    EXPECT_EQ(leds::hsv(-120, 1, 1), rgb(0, 0, 255));   // wrapped
    EXPECT_EQ(leds::scaled(rgb(200, 100, 0), 0.5), rgb(100, 50, 0));
}

TEST(LedSettings, UnsetKeysReadNanosRowDefaults) {
    const leds::Settings s = settingsOf({});
    EXPECT_TRUE(s.enabled);
    EXPECT_FALSE(s.controlOff);
    EXPECT_EQ(s.mode, leds::Mode::Follow);
    EXPECT_EQ(s.speed, 10);
    EXPECT_EQ(s.ledBrightness, 255);
    EXPECT_EQ(s.minLed, 3);
    EXPECT_TRUE(s.scaleWithBrightness);
    EXPECT_EQ(s.panelBrightness, 128);
    EXPECT_FALSE(s.split);
    EXPECT_EQ(s.primary, leds::kDefaultColour);
    EXPECT_TRUE(s.fade);
    EXPECT_EQ(s.fadeFps, 60);
    EXPECT_EQ(s.followFps, 6);
    EXPECT_FALSE(s.startSelectLed);
    EXPECT_TRUE(leds::lit(s));
    EXPECT_FALSE(leds::animated(s));
}

TEST(LedSettings, KeysAsNanoWritesThem) {
    leds::Settings s = settingsOf({{leds::kKeyEffect, "3"}, {leds::kKeySpeed, "300"},
                                   {leds::kKeyLedBrightness, "-4"}, {leds::kKeyScale, "0"},
                                   {leds::kKeyPrimaryCustom, ""}, {leds::kKeyPrimary, "#00FF00"},
                                   {leds::kKeyLeft, "#FF0000"}, {leds::kKeyFadeFps, "5"},
                                   {leds::kKeyStartSelectLed, "1"}, {leds::kKeyPanelBrightness, "0"}});
    EXPECT_EQ(s.mode, leds::Mode::Effect);
    EXPECT_EQ(s.effect, 3);
    EXPECT_EQ(s.speed, 255);            // clamped
    EXPECT_EQ(s.ledBrightness, 0);
    EXPECT_FALSE(s.scaleWithBrightness);
    EXPECT_EQ(s.primary, rgb(0, 255, 0));   // the mirror, while the custom key is unset
    EXPECT_TRUE(s.haveLeft);
    EXPECT_FALSE(s.haveRight);
    EXPECT_EQ(s.fadeFps, 10);
    EXPECT_EQ(s.panelBrightness, 1);
    EXPECT_TRUE(s.startSelectLed);
    EXPECT_TRUE(leds::animated(s));

    EXPECT_EQ(settingsOf({{leds::kKeyEffect, "none"}}).mode, leds::Mode::Solid);
    EXPECT_EQ(settingsOf({{leds::kKeyEffect, "6"}}).mode, leds::Mode::Follow);   // as Nano's row shows it
    EXPECT_FALSE(leds::lit(settingsOf({{leds::kKeyEnable, "0"}})));
    EXPECT_FALSE(leds::lit(settingsOf({{leds::kKeyEnable, "false"}})));
    EXPECT_FALSE(leds::lit(settingsOf({{leds::kKeyControl, "off"}})));
    EXPECT_TRUE(leds::lit(settingsOf({{leds::kKeyControl, "on"}})));
}

TEST(LedSettings, BrightnessMasterScreenAndFloor) {
    leds::Settings s = settingsOf({{leds::kKeyScale, "0"}, {leds::kKeyLedBrightness, "128"}});
    EXPECT_EQ(leds::applyBrightness(rgb(255, 0, 100), s), rgb(128, 0, 50));
    s = settingsOf({{leds::kKeyPanelBrightness, "51"}});   // scale on: 255 * 51/255
    EXPECT_EQ(leds::applyBrightness(rgb(255, 0, 0), s), rgb(51, 0, 0));
    s = settingsOf({{leds::kKeyPanelBrightness, "1"}, {leds::kKeyMinLed, "20"}});
    EXPECT_EQ(leds::applyBrightness(rgb(255, 0, 0), s), rgb(20, 0, 0));        // the floor
    EXPECT_EQ(leds::applyBrightness(rgb(255, 128, 0), s), rgb(20, 10, 0));     // the hue kept
    s = settingsOf({{leds::kKeyPanelBrightness, "1"}, {leds::kKeyMinLed, "20"}, {leds::kKeyLedBrightness, "10"}});
    EXPECT_EQ(leds::applyBrightness(rgb(255, 0, 0), s), rgb(10, 0, 0));        // never over the master
    EXPECT_EQ(leds::applyBrightness(rgb(0, 0, 0), s), rgb(0, 0, 0));
    s = settingsOf({{leds::kKeyLedBrightness, "0"}});
    EXPECT_EQ(leds::applyBrightness(rgb(255, 255, 255), s), rgb(0, 0, 0));
}

// ---- Layouts, zones and Follow Screen ------------------------------------------------------------

TEST(LedLayout, ZonesAndEffectsOffered) {
    const leds::Layout l = twoSides(3);
    EXPECT_EQ(l.total(), 6);
    EXPECT_EQ(l.zoneOf(0), 0);
    EXPECT_EQ(l.zoneOf(2), 0);
    EXPECT_EQ(l.zoneOf(3), 1);
    EXPECT_EQ(l.zoneOf(6), -1);
    EXPECT_TRUE(l.hasSides());
    EXPECT_EQ(leds::effectsSupported(l), 0x3Eu);   // effects 1 to 5
    leds::Layout one;
    one.zoneNames = {"all"};
    one.zoneCounts = {1};
    EXPECT_EQ(leds::effectsSupported(one), (1u << 1) | (1u << 2) | (1u << 5));   // no chase, no wave
    EXPECT_EQ(leds::effectsSupported(leds::Layout()), 0u);
    EXPECT_EQ(leds::effectSupportedKey(4), "persist.gammaos.rgb.effect4.supported");
}

TEST(LedLayout, SolidColourSplitColours) {
    const leds::Layout l = twoSides(1);
    leds::Settings s = settingsOf({{leds::kKeyEffect, "none"}, {leds::kKeyScale, "0"},
                                   {leds::kKeyPrimaryCustom, "#0000FF"}, {leds::kKeyLeft, "#FF0000"},
                                   {leds::kKeyColorSplit, "1"}});
    leds::FollowColours none;
    // Split Colours does nothing without Split LEDs.
    EXPECT_EQ(leds::steadyFrame(s, l, none), (Frame{rgb(0, 0, 255), rgb(0, 0, 255)}));
    s.split = true;
    // Left Colour on the left, LED Colour where Right Colour is unset.
    EXPECT_EQ(leds::steadyFrame(s, l, none), (Frame{rgb(255, 0, 0), rgb(0, 0, 255)}));
    s.enabled = false;
    EXPECT_EQ(leds::steadyFrame(s, l, none), (Frame{rgb(0, 0, 0), rgb(0, 0, 0)}));
}

TEST(LedFollow, SampledColoursAsTheyCome) {
    const leds::Layout l = twoSides(1);
    EXPECT_FALSE(leds::parseFollow("").have);
    EXPECT_FALSE(leds::parseFollow("zz").have);
    EXPECT_FALSE(leds::parseFollow("FF0000,00FF00,0000FF").have);
    const leds::FollowColours one = leds::parseFollow("#102030");
    EXPECT_TRUE(one.have);
    EXPECT_FALSE(one.sides);
    const leds::FollowColours two = leds::parseFollow("FF0000, #0000FF");
    EXPECT_TRUE(two.sides);
    EXPECT_EQ(two.all, rgb(128, 0, 128));

    leds::Settings s = settingsOf({{leds::kKeyLedBrightness, "10"}});   // Follow (unset effect)
    // Not dimmed again: the sampler applied the brightness, as Android's does.
    EXPECT_EQ(leds::steadyFrame(s, l, one), (Frame{rgb(0x10, 0x20, 0x30), rgb(0x10, 0x20, 0x30)}));
    EXPECT_EQ(leds::steadyFrame(s, l, two), (Frame{rgb(128, 0, 128), rgb(128, 0, 128)}));
    s.split = true;
    EXPECT_EQ(leds::steadyFrame(s, l, two), (Frame{rgb(255, 0, 0), rgb(0, 0, 255)}));
    // No sample yet: dark.
    EXPECT_EQ(leds::steadyFrame(s, l, leds::FollowColours()), (Frame{rgb(0, 0, 0), rgb(0, 0, 0)}));
}

// ---- The effects ---------------------------------------------------------------------------------

TEST(LedEffectsTest, SpeedToPeriod) {
    EXPECT_EQ(leds::effectPeriodMs(0), 8000);
    EXPECT_EQ(leds::effectPeriodMs(10), 4923);
    EXPECT_EQ(leds::effectPeriodMs(255), 472);
    EXPECT_EQ(leds::effectPeriodMs(999), 472);
    EXPECT_GE(leds::effectPeriodMs(255), 2 * leds::kTickMs);
}

TEST(LedEffectsTest, EachEffectOverACycle) {
    const leds::Layout l = twoSides(2);
    auto with = [](const char* effect) {
        return settingsOf({{leds::kKeyEffect, effect}, {leds::kKeyScale, "0"}, {leds::kKeySpeed, "0"},
                           {leds::kKeyPrimaryCustom, "#FF8000"}});
    };
    // 1 Breathe: dark at the cycle's start, full at its middle.
    leds::Settings s = with("1");
    EXPECT_EQ(leds::effectFrame(s, l, 0)[0], rgb(0, 0, 0));
    EXPECT_EQ(leds::effectFrame(s, l, 4000)[3], rgb(255, 128, 0));
    // 2 Rainbow: red at the start, cyan half a cycle on; the right side half a circle on with split.
    s = with("2");
    EXPECT_EQ(leds::effectFrame(s, l, 0)[0], rgb(255, 0, 0));
    EXPECT_EQ(leds::effectFrame(s, l, 4000)[0], rgb(0, 255, 255));
    EXPECT_EQ(leds::effectFrame(s, l, 0)[3], rgb(255, 0, 0));
    s.split = true;
    EXPECT_EQ(leds::effectFrame(s, l, 0)[3], rgb(0, 255, 255));
    // 3 Rainbow Wave: the circle spread over the four LEDs.
    s = with("3");
    const Frame wave = leds::effectFrame(s, l, 0);
    EXPECT_EQ(wave[0], rgb(255, 0, 0));
    EXPECT_EQ(wave[2], rgb(0, 255, 255));
    // 4 Chase: one LED at a time, stepping through all four.
    s = with("4");
    for (int step = 0; step < 4; ++step) {
        const Frame f = leds::effectFrame(s, l, step * 2000 + 10);
        for (int i = 0; i < 4; ++i) {
            EXPECT_EQ(f[static_cast<size_t>(i)], i == step ? rgb(255, 128, 0) : rgb(0, 0, 0)) << step << " " << i;
        }
    }
    // 5 Blink: four times a cycle, on for the first half of each.
    s = with("5");
    EXPECT_EQ(leds::effectFrame(s, l, 100)[1], rgb(255, 128, 0));
    EXPECT_EQ(leds::effectFrame(s, l, 1100)[1], rgb(0, 0, 0));
    EXPECT_EQ(leds::effectFrame(s, l, 2100)[1], rgb(255, 128, 0));
    // Not an effect, or off: dark.
    EXPECT_EQ(leds::effectFrame(with("none"), l, 100)[1], rgb(0, 0, 0));
    s = with("2");
    s.controlOff = true;
    EXPECT_EQ(leds::effectFrame(s, l, 100)[1], rgb(0, 0, 0));
}

TEST(LedEffectsTest, FadesAndTheFlash) {
    leds::Fade f;
    const Frame a{rgb(0, 0, 0)};
    const Frame b{rgb(200, 100, 50)};
    f.start(a, b, 1000, 300);
    EXPECT_TRUE(f.active(1000));
    EXPECT_EQ(f.at(1150)[0], rgb(100, 50, 25));
    EXPECT_FALSE(f.active(1300));
    EXPECT_EQ(f.at(1300)[0], b[0]);
    EXPECT_TRUE(f.started());   // over, not stopped: at() is still what the LEDs should show
    f.stop();
    EXPECT_FALSE(f.started());
    f.start(b, b, 2000, 300);   // nothing to fade
    EXPECT_FALSE(f.active(2000));
    f.start(a, b, 3000, 0);     // fade off
    EXPECT_EQ(f.at(3000)[0], b[0]);

    leds::Settings s = settingsOf({});
    EXPECT_EQ(leds::fadeLengthMs(s), 166);   // Follow: one sample period at 6 per second
    s.mode = leds::Mode::Solid;
    EXPECT_EQ(leds::fadeLengthMs(s), leds::kSolidFadeMs);
    EXPECT_EQ(leds::fadeStepMs(s), leds::kTickMs);   // 60 per second, capped at the tick
    s.fadeFps = 10;
    EXPECT_EQ(leds::fadeStepMs(s), 100);
    s.fade = false;
    EXPECT_EQ(leds::fadeLengthMs(s), 0);

    EXPECT_TRUE(leds::flashOn(0));
    EXPECT_FALSE(leds::flashOn(150));
    EXPECT_TRUE(leds::flashOn(250));
    EXPECT_FALSE(leds::flashOn(leds::kFlashTotalMs));
    EXPECT_FALSE(leds::flashOn(-1));
}

// ---- device.json --------------------------------------------------------------------------------

TEST(LedDeviceJson, TheBackendsAndWhatIsRefused) {
    json::Value d;
    LedDevice dev;
    std::string why;
    ASSERT_TRUE(json::parse(kMulticolorDevice, &d));
    ASSERT_TRUE(parseLedDevice(d["leds"], &dev, &why)) << why;
    EXPECT_EQ(dev.backend, LedDevice::Backend::Multicolor);
    EXPECT_EQ(dev.power, "/sys/class/leds/rgb:kbd_backlight");
    EXPECT_EQ(dev.nodes, (std::vector<std::string>{"/sys/class/leds/l", "/sys/class/leds/r"}));
    EXPECT_EQ(dev.layout.total(), 2);

    ASSERT_TRUE(json::parse(kSerialDevice, &d));
    ASSERT_TRUE(parseLedDevice(d["leds"], &dev, &why)) << why;
    EXPECT_EQ(dev.backend, LedDevice::Backend::Serial);
    EXPECT_EQ(dev.serial.device, "/dev/ttyS9");
    EXPECT_EQ(dev.serial.baud, 115200);
    EXPECT_EQ(dev.serial.header, (std::vector<uint8_t>{0xAA, 0x55}));
    EXPECT_EQ(dev.layout.zoneCounts, (std::vector<int>{2, 2}));

    ASSERT_TRUE(json::parse(R"({"backend": "rgb-nodes", "zones": [{"name": "all", "leds": [
        {"red": "/sys/class/leds/r0", "green": "/sys/class/leds/g0", "blue": "/sys/class/leds/b0"}]}]})", &d));
    ASSERT_TRUE(parseLedDevice(d, &dev, &why)) << why;
    EXPECT_EQ(dev.rgbNodes.size(), 1u);

    const char* refused[] = {
        "null",
        R"([{"name": "power", "path": "/sys/class/leds/power"}])",   // the importer's plain LEDs
        R"({"backend": "pending", "power": "/sys/class/leds/rgb:kbd_backlight"})",
        R"({"backend": "laser", "zones": [{"name": "all", "count": 1}]})",
        R"({"backend": "serial", "zones": [{"name": "all", "count": 1}],
            "serial": {"device": "/dev/ttyS5", "baud": 12345, "header": []}})",
        R"({"backend": "serial", "zones": [{"name": "all", "count": 0}],
            "serial": {"device": "/dev/ttyS5", "baud": 115200}})",
        R"({"backend": "serial", "zones": [{"name": "all", "count": 1}],
            "serial": {"device": "/tmp/x", "baud": 115200}})",
        R"({"backend": "serial", "zones": [{"name": "all", "count": 1}],
            "serial": {"device": "/dev/ttyS5", "baud": 115200, "header": [256]}})",
        R"({"backend": "multicolor", "zones": [{"name": "left", "nodes": ["/sys/a"]}, {"name": "left", "nodes": ["/sys/b"]}]})",
        R"({"backend": "multicolor", "zones": [{"name": "all", "nodes": ["/sys/a"]}, {"name": "left", "nodes": ["/sys/b"]}]})",
        R"({"backend": "multicolor", "zones": [{"name": "all", "nodes": ["/proc/a"]}]})",
        R"({"backend": "multicolor", "color_order": "rgr", "zones": [{"name": "all", "nodes": ["/sys/a"]}]})",
    };
    for (const char* text : refused) {
        ASSERT_TRUE(json::parse(text, &d)) << text;
        why.clear();
        EXPECT_FALSE(parseLedDevice(d, &dev, &why)) << text;
        EXPECT_FALSE(why.empty()) << text;
    }
}

TEST(LedDeviceJson, SerialFrameAndChannelOrders) {
    LedDevice::Serial s;
    s.header = {0xAA, 0x55};
    s.trailer = {0x0D};
    s.checksum = "sum8";
    s.checksumFrom = 2;
    const Frame f{rgb(1, 2, 3), rgb(0xF0, 0x10, 0x20)};
    EXPECT_EQ(encodeSerialFrame(s, "grb", f),
              (std::vector<uint8_t>{0xAA, 0x55, 2, 1, 3, 0x10, 0xF0, 0x20, (2 + 1 + 3 + 0x10 + 0xF0 + 0x20) & 0xFF, 0x0D}));
    s.checksum = "xor8";
    s.checksumFrom = 0;
    s.trailer.clear();
    EXPECT_EQ(encodeSerialFrame(s, "rgb", Frame{rgb(1, 2, 3)}),
              (std::vector<uint8_t>{0xAA, 0x55, 1, 2, 3, 0xAA ^ 0x55 ^ 1 ^ 2 ^ 3}));
    s.checksum = "none";
    EXPECT_EQ(encodeSerialFrame(s, "bgr", Frame{rgb(1, 2, 3)}), (std::vector<uint8_t>{0xAA, 0x55, 3, 2, 1}));

    EXPECT_EQ(parseMultiIndex("red green blue\n"), (std::vector<int>{0, 1, 2}));
    EXPECT_EQ(parseMultiIndex("green  red white blue"), (std::vector<int>{1, 0, -1, 2}));
    EXPECT_EQ(channelOrder("grb"), (std::vector<int>{1, 0, 2}));
    EXPECT_TRUE(channelOrder("rgbw").empty());
    EXPECT_TRUE(channelOrder("rrb").empty());
}

// ---- The module ----------------------------------------------------------------------------------

TEST_F(LedsModuleTest, NoRgbBlockLeavesItOut) {
    start(R"({"id": "dev", "family": "rk3566", "model": "M",
              "leds": [{"name": "power", "path": "/sys/class/leds/power"}]})");
    EXPECT_TRUE(host->names().empty());
    EXPECT_TRUE(services->logged("no RGB LEDs to drive"));
    EXPECT_EQ(services->store().get(leds::effectSupportedKey(1)), "");   // nothing written
}

TEST_F(LedsModuleTest, SolidColourOnMulticolorNodes) {
    preset = {{leds::kKeyEffect, "none"}, {leds::kKeyScale, "0"}, {leds::kKeyPrimaryCustom, "#FF0000"},
              {leds::kKeyFade, "0"}};
    start(kMulticolorDevice);
    ASSERT_EQ(host->names(), (std::vector<std::string>{"Leds"}));
    // multi_index is green red blue: red goes second.
    EXPECT_EQ(services->read("/sys/class/leds/l/multi_intensity"), "0 255 0");
    EXPECT_EQ(services->read("/sys/class/leds/l/brightness"), "255");
    EXPECT_EQ(services->read("/sys/class/leds/r/multi_intensity"), "0 255 0");
    EXPECT_EQ(services->read("/sys/class/leds/rgb:kbd_backlight/brightness"), "1");
    for (int n = 1; n <= 5; ++n) EXPECT_EQ(services->store().get(leds::effectSupportedKey(n)), "1") << n;
    EXPECT_EQ(host->nextDeadline(), kNever);   // nothing moves: no timer

    // LED Colour from the picker (Nano's applyRgbSolidColor writes both keys).
    setPersist(leds::kKeyPrimaryCustom, "#0000FF");
    EXPECT_EQ(services->read("/sys/class/leds/l/multi_intensity"), "0 0 255");
    // Split LEDs and Split Colours with a Right Colour.
    setPersist(leds::kKeySplit, "1");
    setPersist(leds::kKeyColorSplit, "1");
    setPersist(leds::kKeyRight, "#00FF00");
    EXPECT_EQ(services->read("/sys/class/leds/l/multi_intensity"), "0 0 255");
    EXPECT_EQ(services->read("/sys/class/leds/r/multi_intensity"), "255 0 0");
    // Effect > Off (Nano writes control=off and enable=0): dark, and the MCU's power off.
    setPersist(leds::kKeyControl, "off");
    EXPECT_EQ(services->read("/sys/class/leds/l/brightness"), "0");
    EXPECT_EQ(services->read("/sys/class/leds/r/brightness"), "0");
    EXPECT_EQ(services->read("/sys/class/leds/rgb:kbd_backlight/brightness"), "0");
    setPersist(leds::kKeyControl, "on");
    EXPECT_EQ(services->read("/sys/class/leds/l/brightness"), "255");
    EXPECT_EQ(services->read("/sys/class/leds/rgb:kbd_backlight/brightness"), "1");
}

TEST_F(LedsModuleTest, ScreenBrightnessAndTheScreenGoingOff) {
    preset = {{leds::kKeyEffect, "none"}, {leds::kKeyPrimaryCustom, "#FFFFFF"}, {leds::kKeyFade, "0"},
              {leds::kKeyPanelBrightness, "51"}};
    start(kMulticolorDevice);
    EXPECT_EQ(services->read("/sys/class/leds/l/multi_intensity"), "51 51 51");
    setPersist(leds::kKeyPanelBrightness, "255");
    EXPECT_EQ(services->read("/sys/class/leds/l/multi_intensity"), "255 255 255");
    // The screen off (a sleep or a doze): dark; back on: lit again.
    setRun(leds::kKeyPowerState, "sleeping");
    EXPECT_EQ(services->read("/sys/class/leds/l/brightness"), "0");
    EXPECT_EQ(services->read("/sys/class/leds/rgb:kbd_backlight/brightness"), "0");
    setRun(leds::kKeyPowerState, "awake");
    EXPECT_EQ(services->read("/sys/class/leds/l/brightness"), "255");
}

TEST_F(LedsModuleTest, EffectTimerOnlyWhileAnEffectRuns) {
    preset = {{leds::kKeyEffect, "none"}, {leds::kKeyScale, "0"}, {leds::kKeyFade, "0"}};
    start(kMulticolorDevice);
    EXPECT_EQ(host->nextDeadline(), kNever);
    setPersist(leds::kKeyEffect, "2");   // Rainbow
    EXPECT_EQ(host->nextDeadline(), services->clock + leds::kTickMs);
    EXPECT_EQ(services->read("/sys/class/leds/l/multi_intensity"), "0 255 0");   // red, at the start
    advance(leds::effectPeriodMs(10) / 2);
    EXPECT_NE(services->read("/sys/class/leds/l/multi_intensity"), "0 255 0");
    // The screen off stops the timer; on again restarts it.
    setRun(leds::kKeyPowerState, "sleeping");
    EXPECT_EQ(host->nextDeadline(), kNever);
    setRun(leds::kKeyPowerState, "awake");
    EXPECT_NE(host->nextDeadline(), kNever);
    setPersist(leds::kKeyEffect, "none");
    EXPECT_EQ(host->nextDeadline(), kNever);
}

TEST_F(LedsModuleTest, ColourChangesFadeThenStop) {
    preset = {{leds::kKeyEffect, "none"}, {leds::kKeyScale, "0"}, {leds::kKeyPrimaryCustom, "#000000"}};
    start(kMulticolorDevice);
    setPersist(leds::kKeyPrimaryCustom, "#C8C8C8");
    EXPECT_NE(host->nextDeadline(), kNever);
    advance(leds::kSolidFadeMs / 2);
    const std::string mid = services->read("/sys/class/leds/l/multi_intensity");
    EXPECT_NE(mid, "200 200 200");
    advance(leds::kSolidFadeMs);
    EXPECT_EQ(services->read("/sys/class/leds/l/multi_intensity"), "200 200 200");
    EXPECT_EQ(host->nextDeadline(), kNever);
}

TEST_F(LedsModuleTest, FollowScreenShowsTheSamplersColour) {
    preset = {{leds::kKeyFade, "0"}};   // Follow Screen: the unset effect
    start(kMulticolorDevice);
    EXPECT_EQ(services->read("/sys/class/leds/l/brightness"), "0");   // no sample yet: dark
    setRun(leds::kKeyFollow, "#204060");
    EXPECT_EQ(services->read("/sys/class/leds/l/multi_intensity"), "64 32 96");
    EXPECT_EQ(services->read("/sys/class/leds/r/multi_intensity"), "64 32 96");
    setPersist(leds::kKeySplit, "1");
    setRun(leds::kKeyFollow, "FF0000,0000FF");
    EXPECT_EQ(services->read("/sys/class/leds/l/multi_intensity"), "0 255 0");
    EXPECT_EQ(services->read("/sys/class/leds/r/multi_intensity"), "0 0 255");
}

// Samples that come faster than the fade's tick, each a new colour (a video, a scrolling game): the
// LEDs show each one when the next arrives, and the last one after the tick.
TEST_F(LedsModuleTest, FollowScreenKeepsUpAtAHighSamplingFps) {
    preset = {{leds::kKeyFollowFps, "60"}};   // 16 ms apart, the tick is 40 ms
    start(kMulticolorDevice);
    for (int i = 1; i <= 10; ++i) {
        setRun(leds::kKeyFollow, leds::toHex(rgb(i * 20, 0, 0)));
        advance(16);
    }
    EXPECT_EQ(services->read("/sys/class/leds/l/multi_intensity"), "0 180 0");
    advance(leds::kTickMs);
    EXPECT_EQ(services->read("/sys/class/leds/l/multi_intensity"), "0 200 0");
    EXPECT_EQ(host->nextDeadline(), kNever);
}

TEST_F(LedsModuleTest, FollowScreenKeepsUpAtALowFadeFps) {
    preset = {{leds::kKeyFollowFps, "20"}, {leds::kKeyFadeFps, "10"}};   // 50 ms apart, the tick is 100 ms
    start(kMulticolorDevice);
    for (int i = 1; i <= 10; ++i) {
        setRun(leds::kKeyFollow, leds::toHex(rgb(i * 20, 0, 0)));
        advance(50);
    }
    EXPECT_EQ(services->read("/sys/class/leds/l/multi_intensity"), "0 180 0");
    advance(100);
    EXPECT_EQ(services->read("/sys/class/leds/l/multi_intensity"), "0 200 0");
    EXPECT_EQ(host->nextDeadline(), kNever);
}

TEST_F(LedsModuleTest, StartSelectFlash) {
    preset = {{leds::kKeyEffect, "none"}, {leds::kKeyScale, "0"}, {leds::kKeyPrimaryCustom, "#FF0000"},
              {leds::kKeyFade, "0"}};
    start(kMulticolorDevice);
    // Off: the chord does nothing.
    setRun(leds::kKeyStartSelect, "1");
    EXPECT_EQ(services->read("/sys/class/leds/l/multi_intensity"), "0 255 0");
    setRun(leds::kKeyStartSelect, "0");
    setPersist(leds::kKeyStartSelectLed, "1");
    setRun(leds::kKeyStartSelect, "1");
    EXPECT_EQ(services->read("/sys/class/leds/l/multi_intensity"), "255 255 255");
    advance(leds::kFlashOnMs + 20);
    EXPECT_EQ(services->read("/sys/class/leds/l/brightness"), "0");   // the gap
    advance(leds::kFlashGapMs);
    EXPECT_EQ(services->read("/sys/class/leds/l/multi_intensity"), "255 255 255");
    advance(leds::kFlashTotalMs);
    EXPECT_EQ(services->read("/sys/class/leds/l/multi_intensity"), "0 255 0");   // back to red
    EXPECT_EQ(host->nextDeadline(), kNever);
    // Held: one flash per press.
    setRun(leds::kKeyStartSelect, "1");   // still "1": no change, no flash
    EXPECT_EQ(services->read("/sys/class/leds/l/multi_intensity"), "0 255 0");
    // The verb flashes whatever the switch says.
    setPersist(leds::kKeyStartSelectLed, "0");
    EXPECT_EQ(request("leds:flash"), "ok");
    EXPECT_EQ(services->read("/sys/class/leds/l/multi_intensity"), "255 255 255");
    EXPECT_EQ(request("leds:refresh"), "ok");
    EXPECT_EQ(request("leds:dance").rfind("error:", 0), 0u);
}

TEST_F(LedsModuleTest, SleepStepsDarkenAndRelight) {
    preset = {{leds::kKeyEffect, "none"}, {leds::kKeyScale, "0"}, {leds::kKeyPrimaryCustom, "#FF0000"},
              {leds::kKeyFade, "0"}};
    start(kMulticolorDevice);
    const int off = stepHook("leds-off");
    const int on = stepHook("leds-on");
    ASSERT_GE(off, 0);
    ASSERT_GE(on, 0);
    host->runSleepStep(off);
    EXPECT_EQ(services->read("/sys/class/leds/l/brightness"), "0");
    EXPECT_EQ(services->read("/sys/class/leds/rgb:kbd_backlight/brightness"), "0");
    // The MCU may lose its state while suspended: the wake writes every LED again.
    services->write("/sys/class/leds/l/multi_intensity", "0 0 0\n");
    host->runSleepStep(on);
    EXPECT_EQ(services->read("/sys/class/leds/l/multi_intensity"), "0 255 0");
    EXPECT_EQ(services->read("/sys/class/leds/l/brightness"), "255");
}

// A charger pulled or put back wakes the device with the screen off, and it sleeps again (PlugWake,
// Services::keepScreenOff): the LEDs stay dark until a wake lights the screen.
TEST_F(LedsModuleTest, AWakeKeptDarkLeavesTheLedsDark) {
    preset = {{leds::kKeyEffect, "none"}, {leds::kKeyScale, "0"}, {leds::kKeyPrimaryCustom, "#FF0000"},
              {leds::kKeyFade, "0"}};
    start(kMulticolorDevice);
    const int off = stepHook("leds-off");
    const int on = stepHook("leds-on");
    ASSERT_GE(off, 0);
    ASSERT_GE(on, 0);
    EXPECT_EQ(services->read("/sys/class/leds/l/brightness"), "255");
    // Asleep, a dark wake, asleep again, then a wake with the screen on.
    host->runSleepStep(off);
    services->keptDark = true;
    host->runSleepStep(on);
    EXPECT_EQ(services->read("/sys/class/leds/l/brightness"), "0");
    EXPECT_EQ(services->read("/sys/class/leds/rgb:kbd_backlight/brightness"), "0");
    host->runSleepStep(off);
    services->keptDark = false;
    host->runSleepStep(on);
    EXPECT_EQ(services->read("/sys/class/leds/l/brightness"), "255");
    // A sleep that began as a doze: the module last saw "sleeping", so it hears the dark wake's
    // "awake". Then a doze (the 10 s look at the charger), ended by the power key: no sleep step.
    setRun(leds::kKeyPowerState, "sleeping");
    host->runSleepStep(off);
    services->keptDark = true;
    host->runSleepStep(on);
    setRun(leds::kKeyPowerState, "awake");
    EXPECT_EQ(services->read("/sys/class/leds/l/brightness"), "0");
    setRun(leds::kKeyPowerState, "sleeping");
    services->keptDark = false;
    setRun(leds::kKeyPowerState, "awake");
    EXPECT_EQ(services->read("/sys/class/leds/l/brightness"), "255");
    EXPECT_EQ(services->read("/sys/class/leds/rgb:kbd_backlight/brightness"), "1");
}

// The session started again (after a crash) while the screen is off: the run keys are still there.
TEST_F(LedsModuleTest, StartedWithTheScreenOffStaysDark) {
    preset = {{leds::kKeyEffect, "none"}, {leds::kKeyScale, "0"}, {leds::kKeyPrimaryCustom, "#FF0000"},
              {leds::kKeyFade, "0"}, {leds::kKeyPowerState, "sleeping"}};
    start(kMulticolorDevice);
    EXPECT_EQ(services->read("/sys/class/leds/l/brightness"), "0");
    EXPECT_EQ(services->read("/sys/class/leds/rgb:kbd_backlight/brightness"), "0");
    setRun(leds::kKeyPowerState, "awake");
    EXPECT_EQ(services->read("/sys/class/leds/l/brightness"), "255");
}

TEST_F(LedsModuleTest, SerialFramesOnAChangeOnly) {
    preset = {{leds::kKeyEffect, "none"}, {leds::kKeyScale, "0"}, {leds::kKeyPrimaryCustom, "#010203"},
              {leds::kKeyFade, "0"}};
    start(kSerialDevice);
    ASSERT_EQ(host->names(), (std::vector<std::string>{"Leds"}));
    const unsigned sum = (2 + 1 + 3) * 4;
    const std::string frame1 = std::string("\xAA\x55", 2) + std::string("\x02\x01\x03", 3) +
                               std::string("\x02\x01\x03", 3) + std::string("\x02\x01\x03", 3) +
                               std::string("\x02\x01\x03", 3) + std::string(1, static_cast<char>(sum & 0xFF)) + "\r";
    EXPECT_EQ(services->read("/dev/ttyS9"), frame1);
    // The same colour again: nothing sent.
    setPersist(leds::kKeyPrimary, "#010203");
    EXPECT_EQ(services->read("/dev/ttyS9"), frame1);
    // Off: one all-dark frame.
    setPersist(leds::kKeyEnable, "0");
    const std::string dark = std::string("\xAA\x55", 2) + std::string(12, '\0') + std::string(1, '\0') + "\r";
    EXPECT_EQ(services->read("/dev/ttyS9"), frame1 + dark);
}
