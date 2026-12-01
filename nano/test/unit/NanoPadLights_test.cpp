// Player LEDs and lightbars (NanoPadLights.h) on the shared cases (test/fixtures/padlights/cases.json:
// each driver's LED names and the writes that show a player number; where a pad's LEDs are looked
// for), and the sysfs side on a fake /sys tree. Plain C++ and NanoJson: also built and run on the host.

#include <gtest/gtest.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "NanoJson.h"
#include "NanoPadLights.h"
#include "nano_test_fs.h"
#include "nano_test_util.h"

using namespace android;
using padlights::LedWrite;

namespace {

njson::Value cases() {
    std::ifstream f(nanotest::fixture("padlights/cases.json"), std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    njson::Value doc;
    EXPECT_TRUE(njson::parse(s.str(), &doc));
    return doc;
}

std::string fmt(const std::vector<LedWrite>& ws) {
    std::string out;
    for (const LedWrite& w : ws) out += w.led + "/" + w.file + "=" + w.value + "; ";
    return out;
}

std::string barName(padlights::Bar b) {
    switch (b) {
        case padlights::Bar::None: return "none";
        case padlights::Bar::Ps5: return "ps5";
        case padlights::Bar::Nintendo: return "nintendo";
        case padlights::Bar::Ps3: return "ps3";
    }
    return "?";
}

std::string readText(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}

void writeText(const std::string& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f << text;
}

// mkdir -p.
bool makeDirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); ++i) {
        if (i == path.size() || path[i] == '/') {
            const std::string p = path.substr(0, i);
            struct stat st;
            if (stat(p.c_str(), &st) != 0 && mkdir(p.c_str(), 0755) != 0) return false;
        }
    }
    return true;
}

// An LED class device as sysfs shows it: <leds>/<name>/brightness (and multi_intensity).
void makeLed(const std::string& leds, const std::string& name, bool multi = false) {
    ASSERT_TRUE(makeDirs(leds + "/" + name));
    writeText(leds + "/" + name + "/brightness", "0\n");
    if (multi) writeText(leds + "/" + name + "/multi_intensity", "0 0 128\n");
}

}  // namespace

TEST(PadLights, SharedDriverCases) {
    const njson::Value doc = cases();
    const njson::Value* list = doc.find("drivers");
    ASSERT_TRUE(list && list->isArray() && !list->arr.empty());
    int checked = 0;
    for (const auto& c : list->arr) {
        const std::string name = c.getString("name");
        std::vector<std::string> names;
        for (const auto& n : c.find("leds")->arr) names.push_back(n.str);
        const padlights::LedSet set = padlights::classifyLeds(names);
        EXPECT_EQ(barName(set.bar), c.getString("bar")) << name;
        for (const auto& w : c.find("writes")->arr) {
            const int player = (int)w.arr[0].num;
            std::string want;
            for (const auto& s : w.arr[1].arr) want += s.str + "; ";
            EXPECT_EQ(fmt(padlights::ledWrites(set, player)), want) << name << ", player " << player;
            ++checked;
        }
    }
    EXPECT_GE(checked, 40);
}

TEST(PadLights, SharedSearchCases) {
    const njson::Value doc = cases();
    const njson::Value* list = doc.find("search");
    ASSERT_TRUE(list && list->isArray() && !list->arr.empty());
    for (const auto& c : list->arr) {
        std::vector<std::string> want;
        for (const auto& d : c.find("dirs")->arr) want.push_back(d.str);
        EXPECT_EQ(padlights::ledSearchDirs(c.getString("path")), want) << c.getString("note");
    }
}

TEST(PadLights, Names) {
    EXPECT_TRUE(padlights::isHidDeviceName("0005:054C:0CE6.0003"));
    EXPECT_TRUE(padlights::isHidDeviceName("0003:045e:028e.000a"));
    EXPECT_FALSE(padlights::isHidDeviceName("0005:054C:0CE6"));
    EXPECT_FALSE(padlights::isHidDeviceName("hci0:256"));
    EXPECT_TRUE(padlights::isUsbDeviceName("1-1"));
    EXPECT_TRUE(padlights::isUsbDeviceName("3-1.4.2"));
    EXPECT_FALSE(padlights::isUsbDeviceName("1-1:1.0"));
    EXPECT_FALSE(padlights::isUsbDeviceName("usb1"));
    EXPECT_FALSE(padlights::isUsbDeviceName("serial1-0"));
    EXPECT_FALSE(padlights::isUsbDeviceName("-1"));
    EXPECT_FALSE(padlights::isUsbDeviceName("1-"));
    std::string_view colour, function;
    padlights::splitLedName("input8:white:player-1", &colour, &function);
    EXPECT_EQ(colour, "white");
    EXPECT_EQ(function, "player-1");
    padlights::splitLedName("input8:red", &colour, &function);
    EXPECT_EQ(colour, "input8");
    EXPECT_EQ(function, "red");
    padlights::splitLedName("0003:054C:0268.0005::sony2", &colour, &function);
    EXPECT_EQ(colour, "");
    EXPECT_EQ(function, "sony2");
    padlights::splitLedName("xpad0", &colour, &function);
    EXPECT_EQ(function, "");
}

// The walk on a fake sysfs: an xpad LED two levels above the input device, a DualSense's on its HID
// device, the first leds/ with known names winning, and a pad with none.
TEST(PadLights, FindsAndWritesThroughSysfs) {
    nanotest::TempDir t("padlights");
    ASSERT_FALSE(t.path().empty());
    const std::string usb = t / "devices/platform/fc800000.usb/usb1/1-1";
    const std::string xEvent = usb + "/1-1:1.0/input/input7/event7";
    ASSERT_TRUE(makeDirs(xEvent));
    makeLed(usb + "/leds", "xpad0");
    // The input device's own keyboard LEDs (input-leds) come first on the way up and are not the pad's.
    makeLed(usb + "/1-1:1.0/input/input7/leds", "input7::numlock");

    std::string dir;
    padlights::LedSet s = padlights::findLeds(xEvent, &dir);
    EXPECT_EQ(dir, usb + "/leds");
    EXPECT_EQ(s.ring, "xpad0");
    int failed = -1;
    std::string err;
    std::vector<LedWrite> w = padlights::showPlayer(xEvent, 3, &failed, &err);
    EXPECT_EQ(fmt(w), "xpad0/brightness=8; ");
    EXPECT_EQ(failed, 0) << err;
    EXPECT_EQ(readText(usb + "/leds/xpad0/brightness"), "8");

    const std::string hid = t / "devices/platform/fc800000.usb/usb1/1-2/1-2:1.3/0003:054C:0CE6.0004";
    const std::string dsEvent = hid + "/input/input12/event12";
    ASSERT_TRUE(makeDirs(dsEvent));
    makeLed(hid + "/leds", "input12:rgb:indicator", /*multi=*/true);
    for (int k = 1; k <= 5; ++k) makeLed(hid + "/leds", "input12:white:player-" + std::to_string(k));
    // An LED on the USB device above the HID device is never reached.
    makeLed(t / "devices/platform/fc800000.usb/usb1/1-2/leds", "xpad9");
    w = padlights::showPlayer(dsEvent, 2, &failed, &err);
    EXPECT_EQ(w.size(), 7u);
    EXPECT_EQ(failed, 0) << err;
    EXPECT_EQ(readText(hid + "/leds/input12:white:player-1/brightness"), "0");
    EXPECT_EQ(readText(hid + "/leds/input12:white:player-2/brightness"), "1");
    EXPECT_EQ(readText(hid + "/leds/input12:white:player-4/brightness"), "1");
    EXPECT_EQ(readText(hid + "/leds/input12:rgb:indicator/multi_intensity"), "64 0 0");
    EXPECT_EQ(readText(hid + "/leds/input12:rgb:indicator/brightness"), "255");
    EXPECT_EQ(readText(t / "devices/platform/fc800000.usb/usb1/1-2/leds/xpad9/brightness"), "0\n");

    // No LEDs at all (an Xbox One pad): nothing written, nothing failed.
    const std::string bare = t / "devices/virtual/misc/uhid/0005:045E:0B13.0001/input/input20/event11";
    ASSERT_TRUE(makeDirs(bare));
    w = padlights::showPlayer(bare, 2, &failed, &err);
    EXPECT_TRUE(w.empty());
    EXPECT_EQ(failed, 0);

    // A known LED whose file cannot be written (its brightness is a directory here): counted.
    const std::string hid2 = t / "devices/virtual/misc/uhid/0005:057E:2009.0003";
    const std::string proEvent = hid2 + "/input/input21/event21";
    ASSERT_TRUE(makeDirs(proEvent));
    for (int k = 1; k <= 4; ++k) makeLed(hid2 + "/leds", "0005:057E:2009.0003:green:player-" + std::to_string(k));
    ASSERT_EQ(remove((hid2 + "/leds/0005:057E:2009.0003:green:player-3/brightness").c_str()), 0);
    ASSERT_TRUE(makeDirs(hid2 + "/leds/0005:057E:2009.0003:green:player-3/brightness"));
    err.clear();
    w = padlights::showPlayer(proEvent, 1, &failed, &err);
    EXPECT_EQ(w.size(), 4u);
    EXPECT_EQ(failed, 1);
    EXPECT_EQ(err, hid2 + "/leds/0005:057E:2009.0003:green:player-3/brightness");
    EXPECT_EQ(readText(hid2 + "/leds/0005:057E:2009.0003:green:player-1/brightness"), "1");
}

TEST(PadLights, EventSysPathResolvesTheClassLink) {
    nanotest::TempDir t("padlights");
    ASSERT_FALSE(t.path().empty());
    const std::string real = t / "devices/x/1-1/1-1:1.0/input/input7/event7";
    ASSERT_TRUE(makeDirs(real));
    ASSERT_TRUE(makeDirs(t / "class/input"));
    ASSERT_EQ(symlink("../../devices/x/1-1/1-1:1.0/input/input7/event7", (t / "class/input/event7").c_str()), 0);
    char want[PATH_MAX];
    ASSERT_NE(realpath(real.c_str(), want), nullptr);
    EXPECT_EQ(padlights::eventSysPath(t.path(), "event7"), std::string(want));
    EXPECT_EQ(padlights::eventSysPath(t.path(), "event99"), "");
}
