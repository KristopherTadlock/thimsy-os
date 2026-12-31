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

// The Linux power (Power.cpp) over a fake sysfs tree, with ControlKeys.cpp's request sequence.

#include <sys/stat.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <cutils/properties.h>

#include <nanocompat/nanocompat.h>

#include "ControlKeys.h"
#include "Power.h"
#include "SessionKeyWatch.h"
#include "compat_test_util.h"
#include "display/Display.h"  // display::kBacklightKey (DISPLAY-2)

using nanolinux::power::BatteryReading;

namespace {

void mkdirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); i++) {
        if (i == path.size() || path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
    }
}

void put(const std::string& path, const std::string& text) {
    mkdirs(path.substr(0, path.rfind('/')));
    FILE* f = fopen(path.c_str(), "w");
    ASSERT_TRUE(f != nullptr) << path;
    fputs(text.c_str(), f);
    fclose(f);
}

class PowerTest : public compat_test::StoreTest {
 protected:
    std::string supply(const std::string& name) { return dir_ / ("root/sys/class/power_supply/" + name); }
    std::string root() { return dir_ / "root"; }
};

}  // namespace

TEST_F(PowerTest, NoSuppliesLeavesTheValues) {
    BatteryReading r = nanolinux::power::readBattery(root());
    EXPECT_FALSE(r.found);
    nanolinux::power::Options o;
    o.root = root();
    std::unique_ptr<nanoplat::Power> p = nanolinux::power::create(o);
    int pct = 42;
    bool charging = true;
    p->readBattery(pct, charging);
    EXPECT_EQ(pct, 42);
    EXPECT_TRUE(charging);
}

TEST_F(PowerTest, ReadsCapacityAndStatus) {
    put(supply("ac/type"), "Mains\n");
    put(supply("ac/online"), "0\n");
    put(supply("battery/type"), "Battery\n");
    put(supply("battery/capacity"), "87\n");
    put(supply("battery/status"), "Discharging\n");
    BatteryReading r = nanolinux::power::readBattery(root());
    ASSERT_TRUE(r.found);
    EXPECT_EQ(r.percent, 87);
    EXPECT_FALSE(r.charging);
    EXPECT_EQ(r.supply, "battery");

    put(supply("battery/status"), "Charging\n");
    EXPECT_TRUE(nanolinux::power::readBattery(root()).charging);
    put(supply("battery/status"), "Full\n");
    EXPECT_TRUE(nanolinux::power::readBattery(root()).charging);
    put(supply("battery/status"), "Not charging\n");
    EXPECT_FALSE(nanolinux::power::readBattery(root()).charging);

    nanolinux::power::Options o;
    o.root = root();
    std::unique_ptr<nanoplat::Power> p = nanolinux::power::create(o);
    int pct = -1;
    bool charging = true;
    p->readBattery(pct, charging);
    EXPECT_EQ(pct, 87);
    EXPECT_FALSE(charging);
}

// The RG ARC-D's RK817 (CU-ARCD, 2026-12-26): done at 100 %, it let the battery go to 96 % with the
// cable in, "Discharging" all the way, and then charged again.
TEST_F(PowerTest, AFullBatteryRestingOnTheCableIsShownCharging) {
    put(supply("battery/type"), "Battery\n");
    put(supply("battery/capacity"), "97\n");
    put(supply("battery/status"), "Discharging\n");
    put(supply("charger/type"), "USB\n");
    put(supply("charger/online"), "1\n");
    EXPECT_TRUE(nanolinux::power::readBattery(root()).charging);
    put(supply("battery/capacity"), "95\n");
    EXPECT_TRUE(nanolinux::power::readBattery(root()).charging);
    put(supply("battery/capacity"), "94\n");   // a cable too weak for the game says so
    EXPECT_FALSE(nanolinux::power::readBattery(root()).charging);
    put(supply("battery/capacity"), "97\n");
    put(supply("charger/online"), "0\n");
    EXPECT_FALSE(nanolinux::power::readBattery(root()).charging);
}

TEST_F(PowerTest, ClampsAndFallsBackToChargeOrEnergy) {
    put(supply("BAT0/type"), "Battery\n");
    put(supply("BAT0/capacity"), "104\n");
    EXPECT_EQ(nanolinux::power::readBattery(root()).percent, 100);
    put(supply("BAT0/capacity"), "-3\n");
    EXPECT_EQ(nanolinux::power::readBattery(root()).percent, 0);
    put(supply("BAT0/capacity"), "junk\n");
    put(supply("BAT0/charge_now"), "1500000\n");
    put(supply("BAT0/charge_full"), "2000000\n");
    EXPECT_EQ(nanolinux::power::readBattery(root()).percent, 75);
    unlink(supply("BAT0/charge_now").c_str());
    put(supply("BAT0/energy_now"), "1\n");
    put(supply("BAT0/energy_full"), "3\n");
    EXPECT_EQ(nanolinux::power::readBattery(root()).percent, 33);
    put(supply("BAT0/energy_full"), "0\n");
    EXPECT_FALSE(nanolinux::power::readBattery(root()).found);
}

TEST_F(PowerTest, SkipsAbsentAndNonBatterySupplies) {
    put(supply("a-usb/type"), "USB\n");
    put(supply("a-usb/capacity"), "10\n");  // not a battery: never read as one
    put(supply("b-bat/type"), "Battery\n");
    put(supply("b-bat/present"), "0\n");
    put(supply("b-bat/capacity"), "20\n");
    put(supply("c-bat/type"), "Battery\n");
    put(supply("c-bat/capacity"), "30\n");
    put(supply("d-bat/type"), "Battery\n");
    put(supply("d-bat/capacity"), "40\n");
    BatteryReading r = nanolinux::power::readBattery(root());
    ASSERT_TRUE(r.found);
    EXPECT_EQ(r.supply, "c-bat");
    EXPECT_EQ(r.percent, 30);
}

// A DualSense connected to a Snapdragon handheld (names as Linux 7.3.5's hid-playstation and qcom_battmgr
// give them): the pad's battery comes first by name and is not the console's.
TEST_F(PowerTest, AControllersOwnBatteryIsNotTheConsoles) {
    put(supply("ps-controller-battery-aa:bb:cc:dd:ee:ff/type"), "Battery\n");
    put(supply("ps-controller-battery-aa:bb:cc:dd:ee:ff/scope"), "Device\n");
    put(supply("ps-controller-battery-aa:bb:cc:dd:ee:ff/present"), "1\n");
    put(supply("ps-controller-battery-aa:bb:cc:dd:ee:ff/capacity"), "5\n");
    put(supply("ps-controller-battery-aa:bb:cc:dd:ee:ff/status"), "Charging\n");
    EXPECT_FALSE(nanolinux::power::readBattery(root()).found);
    put(supply("qcom-battmgr-bat/type"), "Battery\n");
    put(supply("qcom-battmgr-bat/capacity"), "80\n");
    put(supply("qcom-battmgr-bat/status"), "Discharging\n");
    const BatteryReading r = nanolinux::power::readBattery(root());
    ASSERT_TRUE(r.found);
    EXPECT_EQ(r.supply, "qcom-battmgr-bat");
    EXPECT_EQ(r.percent, 80);
    EXPECT_FALSE(r.charging);
}

TEST_F(PowerTest, NoStatusUsesTheExternalSupply) {
    put(supply("battery/type"), "Battery\n");
    put(supply("battery/capacity"), "50\n");
    put(supply("usb/type"), "USB\n");
    put(supply("usb/online"), "0\n");
    EXPECT_FALSE(nanolinux::power::readBattery(root()).charging);
    put(supply("usb/online"), "1\n");
    EXPECT_TRUE(nanolinux::power::readBattery(root()).charging);
}

// An RG ARC left on its charger. RK817's driver says "Discharging" whenever the battery's current reads
// under 0, which it can do by turns once the charge has ended: the bolt would come and go at 100 %.
TEST_F(PowerTest, AFullBatteryOnAChargerIsChargingWhateverItsStatus) {
    put(supply("battery/type"), "Battery\n");
    put(supply("battery/capacity"), "100\n");
    put(supply("charger/type"), "USB\n");
    put(supply("charger/online"), "1\n");
    for (const char* status : {"Full\n", "Discharging\n", "Not charging\n"}) {
        put(supply("battery/status"), status);
        EXPECT_TRUE(nanolinux::power::readBattery(root()).charging) << status;
    }
    // Unplugged at 100 %: not charging.
    put(supply("battery/status"), "Discharging\n");
    put(supply("charger/online"), "0\n");
    EXPECT_FALSE(nanolinux::power::readBattery(root()).charging);
}

// Linux 7.3.5's axp20x_battery (the H700 handhelds) says "Unknown" for a state it does not know: no
// bolt, although the cable is in, as on Android.
TEST_F(PowerTest, AnUnknownStatusIsNotCharging) {
    put(supply("axp20x-battery/type"), "Battery\n");
    put(supply("axp20x-battery/capacity"), "60\n");
    put(supply("axp20x-battery/status"), "Unknown\n");
    put(supply("axp20x-usb/type"), "USB\n");
    put(supply("axp20x-usb/online"), "1\n");
    EXPECT_FALSE(nanolinux::power::readBattery(root()).charging);
}

// NanoMenuMtp.cpp's charger reads (W37-storage): the supplies by type, not by name.
TEST_F(PowerTest, ChargerKinds) {
    using nanolinux::power::ChargerKind;
    using nanolinux::power::chargerKind;
    EXPECT_EQ(chargerKind("Mains", ""), ChargerKind::Wall);
    EXPECT_EQ(chargerKind("USB", "Unknown [SDP] DCP CDP"), ChargerKind::Computer);
    EXPECT_EQ(chargerKind("USB", "SDP [CDP] DCP"), ChargerKind::Computer);
    EXPECT_EQ(chargerKind("USB", "SDP CDP [DCP]"), ChargerKind::Wall);
    EXPECT_EQ(chargerKind("USB", "C [PD] PD_PPS"), ChargerKind::Wall);
    EXPECT_EQ(chargerKind("USB", "[Unknown] SDP DCP"), ChargerKind::Computer);  // not typed yet
    // Linux 7.3.5's rk817_charger answers DCP for every cable (the RK3566 handhelds).
    EXPECT_EQ(chargerKind("USB", "Unknown [DCP]"), ChargerKind::Wall);
    EXPECT_EQ(chargerKind("USB", ""), ChargerKind::Computer);  // a charger that types nothing
    EXPECT_EQ(chargerKind("USB_DCP", ""), ChargerKind::Wall);
    EXPECT_EQ(chargerKind("USB_CDP", ""), ChargerKind::Computer);
    EXPECT_EQ(chargerKind("Battery", ""), ChargerKind::None);
    EXPECT_EQ(chargerKind("Wireless", ""), ChargerKind::None);
}

TEST_F(PowerTest, SuppliesAndOutsidePower) {
    nanolinux::power::Options o;
    o.root = root();
    std::unique_ptr<nanoplat::Power> p = nanolinux::power::create(o);
    nanoplat::Power::Supplies s = p->supplies();
    EXPECT_FALSE(s.usbOnline);
    EXPECT_FALSE(s.acOnline);
    EXPECT_FALSE(s.capacityKnown);
    EXPECT_FALSE(p->usbOnline());
    EXPECT_FALSE(p->externalPower());

    put(supply("battery/type"), "Battery\n");
    put(supply("battery/capacity"), "96\n");
    put(supply("battery/status"), "Discharging\n");
    put(supply("usb-charger/type"), "USB\n");
    put(supply("usb-charger/online"), "0\n");
    s = p->supplies();
    EXPECT_TRUE(s.capacityKnown);
    EXPECT_EQ(s.capacity, 96);
    EXPECT_FALSE(s.usbOnline);
    EXPECT_FALSE(p->externalPower());

    put(supply("usb-charger/online"), "1\n");   // no usb_type: it may be a computer
    s = p->supplies();
    EXPECT_TRUE(s.usbOnline);
    EXPECT_FALSE(s.acOnline);
    EXPECT_TRUE(p->usbOnline());
    EXPECT_TRUE(p->externalPower());

    put(supply("usb-charger/usb_type"), "Unknown SDP [DCP] CDP\n");
    s = p->supplies();
    EXPECT_FALSE(s.usbOnline);
    EXPECT_TRUE(s.acOnline);
    EXPECT_FALSE(p->usbOnline());

    // A full battery held at a charge limit counts as outside power with no charger online.
    put(supply("usb-charger/online"), "0\n");
    put(supply("battery/status"), "Not charging\n");
    EXPECT_TRUE(p->externalPower());
    put(supply("battery/status"), "Full\n");
    EXPECT_TRUE(p->externalPower());
    put(supply("battery/status"), "Discharging\n");
    EXPECT_FALSE(p->externalPower());

    put(supply("ac/type"), "Mains\n");
    put(supply("ac/online"), "1\n");
    s = p->supplies();
    EXPECT_TRUE(s.acOnline);
    EXPECT_FALSE(s.usbOnline);
    EXPECT_TRUE(p->externalPower());
}

TEST_F(PowerTest, BrightnessIsTheStoresLevel) {
    nanolinux::power::Options o;
    o.root = root();   // not the test machine's own backlight
    std::unique_ptr<nanoplat::Power> p = nanolinux::power::create(o);
    EXPECT_FALSE(p->setBrightnessViaHal(128));
    EXPECT_EQ(p->savedBrightness(), -1);
    ASSERT_EQ(property_set("persist.gammaos.nano.brightness", "77"), 0);
    EXPECT_EQ(p->savedBrightness(), 77);
    p->mirrorBrightness(90);  // no second record on Linux: the store's key is unchanged
    EXPECT_EQ(p->savedBrightness(), 77);
    for (const char* bad : {"0", "256", "-1", "12x", ""}) {
        ASSERT_EQ(property_set("persist.gammaos.nano.brightness", bad), 0);
        EXPECT_EQ(p->savedBrightness(), -1) << bad;
    }
    EXPECT_EQ(nanolinux::power::parseLevel(" 255\n"), 255);
    EXPECT_EQ(nanolinux::power::parseLevel("1"), 1);
}

// DISPLAY-2 (S-25h): each level setBrightnessViaHal is given is published for the display's DC
// Dimming Emulation, "<level>/<max>" in the range NanoMenu scales it to (panel0-backlight's maximum,
// else lcd-backlight's, else 255); still no HAL.
TEST_F(PowerTest, BrightnessLevelIsPublishedForTheDisplay) {
    auto key = [] {
        char v[PROPERTY_VALUE_MAX] = {};
        property_get("sys.thimsy.display.backlight", v, "<unset>");
        return std::string(v);
    };
    EXPECT_STREQ(nanolinux::display::kBacklightKey, "sys.thimsy.display.backlight");
    {
        nanolinux::power::Options o;
        o.root = root();  // no backlight nodes: NanoMenu's range is 255
        std::unique_ptr<nanoplat::Power> p = nanolinux::power::create(o);
        EXPECT_FALSE(p->setBrightnessViaHal(128));
        EXPECT_EQ(key(), "128/255");
        EXPECT_FALSE(p->setBrightnessViaHal(0));  // the screen off
        EXPECT_EQ(key(), "0/255");
    }
    put(dir_ / "root/sys/class/backlight/panel0-backlight/max_brightness", "1000\n");
    nanolinux::power::Options o;
    o.root = root();
    std::unique_ptr<nanoplat::Power> p = nanolinux::power::create(o);
    // The same level again is written too: NanoBacklight.h has set the backlight to it, under the floor
    // the display held it at.
    int writes = 0;
    const int id = nanocompat::addPropertyObserver("sys.thimsy.display.backlight",
                                                   [&](std::string_view, std::string_view) { writes++; });
    EXPECT_FALSE(p->setBrightnessViaHal(502));
    EXPECT_EQ(key(), "502/1000");
    EXPECT_FALSE(p->setBrightnessViaHal(502));
    EXPECT_EQ(writes, 2);
    EXPECT_FALSE(p->setBrightnessViaHal(-3));  // never a negative level
    EXPECT_EQ(key(), "0/1000");
    nanocompat::removePropertyObserver(id);
}

TEST_F(PowerTest, PowerActionsAreSessionRequests) {
    std::vector<std::string> verbs;
    nanolinux::power::Options o;
    o.sessionRequest = [&](const std::string& v) { verbs.push_back(v); };
    std::unique_ptr<nanoplat::Power> p = nanolinux::power::create(o);
    EXPECT_TRUE(p->powerActionClosesGame());   // the session closes the game: prepareShutdown sends no key
    p->powerAction("reboot");
    p->powerAction("shutdown");
    p->powerAction("recovery");
    p->powerAction("safemode");
    p->powerAction("android");
    p->powerAction(nullptr);
    EXPECT_EQ(verbs, (std::vector<std::string>{"reboot", "poweroff", "reboot:safe"}));
    EXPECT_EQ(nanolinux::power::sessionVerbFor("shutdown"), "poweroff");
    EXPECT_EQ(nanolinux::power::sessionVerbFor("safemode"), "reboot:safe");   // SESSION-SYS's SafeMode
    EXPECT_EQ(nanolinux::power::sessionVerbFor("recovery"), "");
    EXPECT_EQ(nanolinux::power::sessionVerbFor("Reboot"), "");
}

TEST_F(PowerTest, DefaultRequestSharesTheControlKeysSequence) {
    // Without install(): the default writes the request key, one past its current number.
    std::unique_ptr<nanoplat::Power> p = nanolinux::power::create();
    p->powerAction("reboot");
    char v[PROPERTY_VALUE_MAX] = {};
    property_get("sys.thimsy.session.request", v, "");
    EXPECT_STREQ(v, "1:reboot");
    ASSERT_EQ(property_set("sys.gammaos.nano.dosleep", "1"), 0);  // no observer installed: just a write
    p->powerAction("shutdown");
    property_get("sys.thimsy.session.request", v, "");
    EXPECT_STREQ(v, "2:poweroff");

    // With install(): the installed handler, which the control keys' own requests also use.
    std::vector<std::string> seen;
    nanolinux::controlkeys::Handlers h;
    h.sessionRequest = [&](const std::string& verb) { seen.push_back(verb); };
    nanolinux::controlkeys::install(h);
    p->powerAction("reboot");
    ASSERT_EQ(property_set("sys.gammaos.nano.dosleep", "1"), 0);
    nanolinux::controlkeys::uninstall();
    EXPECT_EQ(seen, (std::vector<std::string>{"reboot", "sleep"}));
}

// The screen timeout's calls (W37-screen): the holds go nowhere (no PowerManagerService, and Nano's
// home is the only timer), and no Android key is written; a computer connected for file transfer
// holds the screen once thimsy-session says so.
TEST_F(PowerTest, ScreenHoldsWriteNothing) {
    std::unique_ptr<nanoplat::Power> p = nanolinux::power::create();
    p->setScreenHold(false, true);
    p->setScreenHold(true, true);
    p->setOwnTimeout(true);
    EXPECT_TRUE(p->countsGivenUpSuspends());   // a tap while the device falls asleep: the mode is set again
    for (const char* key : {"sys.gammaos.nano.screen_hold", "sys.gammaos.nano.overlay.screen_hold",
                            "sys.gammaos.nano.own_timeout"}) {
        char v[PROPERTY_VALUE_MAX] = {};
        property_get(key, v, "unset");
        EXPECT_STREQ(v, "unset") << key;
    }
}

// The home's countdown starts again when this goes false (NanoIdlePolicy.h computerLeft).
TEST_F(PowerTest, AComputerIsConnectedWhileTheSessionSaysSo) {
    std::unique_ptr<nanoplat::Power> p = nanolinux::power::create();
    EXPECT_FALSE(p->computerConnected());
    for (const char* state : {"waiting", "off", "unplugged", "charger", "connecting", "failed:bind"}) {
        ASSERT_EQ(property_set(nanolinux::power::kUsbStateKey, state), 0);
        EXPECT_FALSE(p->computerConnected()) << state;
    }
    ASSERT_EQ(property_set(nanolinux::power::kUsbStateKey, "connected"), 0);
    EXPECT_TRUE(p->computerConnected());
}

// OA-81: the screen is held only while files move, as on Android, not for the whole connection.
TEST_F(PowerTest, FileTransferIsTheSessionsTransferWhileConnected) {
    std::unique_ptr<nanoplat::Power> p = nanolinux::power::create();
    EXPECT_FALSE(p->fileTransferActive());  // nothing written yet
    ASSERT_EQ(property_set(nanolinux::power::kTransferActiveKey, "1"), 0);
    EXPECT_FALSE(p->fileTransferActive());  // files "moving" with no computer connected
    ASSERT_EQ(property_set(nanolinux::power::kTransferActiveKey, ""), 0);
    ASSERT_EQ(property_set(nanolinux::power::kUsbStateKey, "connected"), 0);
    EXPECT_FALSE(p->fileTransferActive());  // connected, nothing said about a transfer
    ASSERT_EQ(property_set(nanolinux::power::kTransferActiveKey, "0"), 0);
    EXPECT_FALSE(p->fileTransferActive());  // connected and idle: no hold
    ASSERT_EQ(property_set(nanolinux::power::kTransferActiveKey, "1"), 0);
    EXPECT_TRUE(p->fileTransferActive());   // files moving
    for (const char* state : {"waiting", "off", "unplugged", "charger", "connecting", "failed:bind"}) {
        ASSERT_EQ(property_set(nanolinux::power::kUsbStateKey, state), 0);
        EXPECT_FALSE(p->fileTransferActive()) << state;  // a "1" left behind holds nothing
    }
    EXPECT_STREQ(nanolinux::power::kUsbStateKey, "sys.thimsy.usb.state");
    EXPECT_STREQ(nanolinux::power::kTransferActiveKey, "sys.gammaos.nano.mtp_active");  // Android's
    EXPECT_TRUE(nanolinux::power::transferHoldsScreen("connected\n", "1\n"));
    EXPECT_FALSE(nanolinux::power::transferHoldsScreen("connected", "0"));
    EXPECT_FALSE(nanolinux::power::transferHoldsScreen("connected", ""));
    EXPECT_FALSE(nanolinux::power::transferHoldsScreen("unplugged", "1"));
    EXPECT_FALSE(nanolinux::power::transferHoldsScreen("", ""));
}

// Parity plan item 5: the session's power-hold count is taken once per change, and a count left
// from before this Nano started opens nothing; shutdownStarted follows the session's key.
TEST_F(PowerTest, PowerHoldCountIsTakenOncePerChange) {
    ASSERT_EQ(property_set("sys.thimsy.key.power_long", "7"), 0);
    std::unique_ptr<nanoplat::Power> p = nanolinux::power::create();
    EXPECT_FALSE(p->takePowerHold());  // the first call only records the count it finds
    EXPECT_FALSE(p->takePowerHold());  // unchanged
    ASSERT_EQ(property_set("sys.thimsy.key.power_long", "8"), 0);
    EXPECT_TRUE(p->takePowerHold());   // a new hold, once
    EXPECT_FALSE(p->takePowerHold());
    ASSERT_EQ(property_set("sys.thimsy.key.power_long", "9"), 0);
    EXPECT_TRUE(p->takePowerHold());
    // A fresh Nano (a new object) with the count already there takes nothing from it.
    std::unique_ptr<nanoplat::Power> q = nanolinux::power::create();
    EXPECT_FALSE(q->takePowerHold());
    EXPECT_FALSE(p->shutdownStarted());
    ASSERT_EQ(property_set("sys.thimsy.shutdown_started", "1"), 0);
    EXPECT_TRUE(p->shutdownStarted());
    ASSERT_EQ(property_set("sys.thimsy.shutdown_started", "0"), 0);
    EXPECT_FALSE(p->shutdownStarted());
}

// No count when this Nano starts (the session writes the key at its first long press): the key's
// first value is a hold. A shutdown flag that is not there is off, and is read again when it moves.
TEST_F(PowerTest, PowerHoldCountCreatedAfterTheStartIsAHold) {
    std::unique_ptr<nanoplat::Power> p = nanolinux::power::create();
    EXPECT_FALSE(p->takePowerHold());  // no key: records "" (no count)
    EXPECT_FALSE(p->takePowerHold());
    EXPECT_FALSE(p->shutdownStarted());
    ASSERT_EQ(property_set("sys.thimsy.key.power_long", "1"), 0);
    EXPECT_TRUE(p->takePowerHold());
    EXPECT_FALSE(p->takePowerHold());
    ASSERT_EQ(property_set("sys.thimsy.shutdown_started", "1"), 0);
    EXPECT_TRUE(p->shutdownStarted());
    EXPECT_TRUE(p->shutdownStarted());  // unchanged: the cached answer
}

// CU-SHUTDOWN-4: a restart the session starts (a factory reset's) is told from a power-off.
TEST_F(PowerTest, ARestartIsToldFromAPowerOff) {
    std::unique_ptr<nanoplat::Power> p = nanolinux::power::create();
    EXPECT_FALSE(p->shutdownRestarts());  // no such key
    ASSERT_EQ(property_set("sys.thimsy.shutdown_restart", "1"), 0);
    ASSERT_EQ(property_set("sys.thimsy.shutdown_started", "1"), 0);
    EXPECT_TRUE(p->shutdownStarted());
    EXPECT_TRUE(p->shutdownRestarts());
    ASSERT_EQ(property_set("sys.thimsy.shutdown_restart", "0"), 0);
    EXPECT_FALSE(p->shutdownRestarts());
}

// The home's sleep loop (NanoMenuInput.cpp enterDrmSleep) and the session's keys, CU-ARCD-SLEEP-8.
TEST_F(PowerTest, HeldDarkFollowsTheSessionsSleepWithoutASuspend) {
    nanolinux::power::Options o;
    o.root = root();
    std::unique_ptr<nanoplat::Power> p = nanolinux::power::create(o);
    EXPECT_TRUE(p->sessionSleeps());   // no sys.screen.state to wait for at the wake
    EXPECT_FALSE(p->heldDark());       // no such key yet
    property_set("sys.thimsy.power.held", "1");
    EXPECT_TRUE(p->heldDark());
    p->sleepBegins();
    EXPECT_FALSE(p->sleepEnded());
    property_set("sys.thimsy.power.held", "0");
    EXPECT_FALSE(p->heldDark());
    EXPECT_TRUE(p->sleepEnded());      // at once: the session's wake steps go on behind it
}

TEST_F(PowerTest, TheSleepLoopEndsWhenTheSessionWokeTheDevice) {
    const char* kState = "sys.thimsy.power.state";
    nanolinux::sessionkeys::SleepWatch w(kState, "sys.thimsy.power.held");
    property_set(kState, "awake");
    w.begin();
    EXPECT_FALSE(w.ended(1000));   // awake still: the session has not heard of the sleep yet
    EXPECT_FALSE(w.ended(9000));
    property_set(kState, "sleeping");
    EXPECT_FALSE(w.ended(9300));
    property_set(kState, "awake");   // a charger woke it
    EXPECT_FALSE(w.ended(20000));
    EXPECT_TRUE(w.ended(20300));

    // A wake that stays dark says "awake" for a moment and sleeps again: the panel stays off.
    w.begin();
    property_set(kState, "sleeping");
    EXPECT_FALSE(w.ended(30000));
    property_set(kState, "awake");
    EXPECT_FALSE(w.ended(30300));
    property_set(kState, "sleeping");
    EXPECT_FALSE(w.ended(30600));
    property_set(kState, "awake");
    EXPECT_FALSE(w.ended(40000));
    // The same between two looks: another "awake", not the one seen.
    property_set(kState, "sleeping");
    property_set(kState, "awake");
    EXPECT_FALSE(w.ended(40300));
    EXPECT_TRUE(w.ended(40600));
}

// The screen timeout: the home is in its loop before the session holds the device.
TEST_F(PowerTest, TheSleepLoopEndsWhenAHoldThatBeganLaterIsOver) {
    nanolinux::sessionkeys::SleepWatch w("sys.thimsy.power.state", "sys.thimsy.power.held");
    w.begin();
    EXPECT_FALSE(w.ended(1000));
    property_set("sys.thimsy.power.held", "1");
    property_set("sys.thimsy.power.state", "sleeping");
    EXPECT_FALSE(w.ended(1300));
    property_set("sys.thimsy.power.held", "0");
    EXPECT_TRUE(w.ended(1600));
    w.begin();   // the next one starts anew
    EXPECT_FALSE(w.ended(1900));
}
