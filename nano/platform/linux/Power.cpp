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

// The Linux power (Power.h): the battery from sysfs, power actions as thimsy-session requests, and
// the session's USB state for the screen timeout.

#define LOG_TAG "ThimsyPower"

#include "Power.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <cutils/properties.h>
#include <log/log.h>

#include "ControlKeys.h"
#include "SessionKeyWatch.h"  // takePowerHold, shutdownStarted: read on a serial change
#include "display/Display.h"  // display::kBacklightKey (DISPLAY-2), a constant only
#include "thimsy/padd_protocol.h"  // kPowerStateKey: the session's sleep, "sleeping" or "awake"

namespace nanolinux {
namespace power {

// The range NanoMenu passes setBrightnessViaHal levels in, under `root` (defined below).
int backlightRangeMax(const std::string& root);

namespace {

const char kSupplyDir[] = "/sys/class/power_supply";
const char kBrightnessKey[] = "persist.gammaos.nano.brightness";
const char kPowerLongKey[] = "sys.thimsy.key.power_long";        // thimsy-session's hold count
const char kPowerHeldKey[] = "sys.thimsy.power.held";            // "1": asleep without a suspend
const char kShutdownStartedKey[] = "sys.thimsy.shutdown_started";  // its shutdown, under way
const char kShutdownRestartKey[] = "sys.thimsy.shutdown_restart";  // and whether that is a restart

std::string trimmed(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\n' || s[b] == '\r')) b++;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\n' || s[e - 1] == '\r')) e--;
    return s.substr(b, e - b);
}

// A small sysfs attribute, trimmed; false when it can't be read.
bool readAttr(const std::string& path, std::string* out) {
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char buf[128];
    ssize_t n;
    do {
        n = ::read(fd, buf, sizeof(buf));
    } while (n < 0 && errno == EINTR);
    ::close(fd);
    if (n < 0) return false;
    *out = trimmed(std::string(buf, (size_t)n));
    return true;
}

// A whole decimal number (sysfs values are integers); false otherwise.
bool parseLong(const std::string& s, long long* out) {
    if (s.empty()) return false;
    char* end = nullptr;
    errno = 0;
    long long v = strtoll(s.c_str(), &end, 10);
    if (errno != 0 || end == s.c_str() || *end != '\0') return false;
    *out = v;
    return true;
}

bool readLong(const std::string& path, long long* out) {
    std::string s;
    return readAttr(path, &s) && parseLong(s, out);
}

std::vector<std::string> supplies(const std::string& dir) {
    std::vector<std::string> names;
    DIR* d = opendir(dir.c_str());
    if (!d) return names;
    while (struct dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        names.push_back(e->d_name);
    }
    closedir(d);
    std::sort(names.begin(), names.end());
    return names;
}

// The charge of one battery supply, 0-100; false when it gives none.
bool chargeOf(const std::string& base, int* percent) {
    long long v = 0;
    if (readLong(base + "/capacity", &v)) {
        *percent = (int)std::max(0LL, std::min(100LL, v));
        return true;
    }
    static const char* const kPairs[][2] = {{"charge_now", "charge_full"}, {"energy_now", "energy_full"}};
    for (const auto& p : kPairs) {
        long long now = 0, full = 0;
        if (readLong(base + "/" + p[0], &now) && readLong(base + "/" + p[1], &full) && full > 0) {
            long long pct = (now * 100 + full / 2) / full;
            *percent = (int)std::max(0LL, std::min(100LL, pct));
            return true;
        }
    }
    return false;
}

class LinuxPower : public nanoplat::Power {
 public:
    explicit LinuxPower(Options o) : options_(std::move(o)) {
        if (!options_.sessionRequest) options_.sessionRequest = controlkeys::sessionRequest;
    }

    void readBattery(int& percent, bool& charging) override {
        BatteryReading r = power::readBattery(options_.root);
        if (!r.found) return;
        percent = r.percent;
        charging = r.charging;
    }

    // No lights HAL. The level is published for the display's DC Dimming Emulation (DISPLAY-2,
    // S-25h; display::kBacklightKey): "<level>/<max>", max being the range NanoMenu scales the level
    // to (backlightRangeMax). Written each time, the same level included: NanoBacklight.h has just set
    // the backlight to it, and the display must hold it at the floor again (this process's observers hear
    // of every write).
    bool setBrightnessViaHal(int level) override {
        if (rangeMax_ <= 0) rangeMax_ = backlightRangeMax(options_.root);
        const int lv = level < 0 ? 0 : level;
        const std::string value = std::to_string(lv) + "/" + std::to_string(rangeMax_);
        property_set(display::kBacklightKey, value.c_str());
        return false;
    }

    void mirrorBrightness(int /*level*/) override {}

    int savedBrightness() override {
        char v[PROPERTY_VALUE_MAX] = {};
        property_get(kBrightnessKey, v, "");
        return parseLevel(v);
    }

    void powerAction(const char* action) override {
        const std::string a = action ? action : "";
        const std::string verb = sessionVerbFor(a);
        if (verb.empty()) {
            ALOGW("power action \"%s\": none on Linux, ignored", a.c_str());
            return;
        }
        ALOGI("power action %s: session request %s", a.c_str(), verb.c_str());
        options_.sessionRequest(verb);
    }

    // The session closes the game before the power goes (linux/docs/session.md, `poweroff`).
    bool powerActionClosesGame() override { return true; }

    Supplies supplies() override { return readSupplies(options_.root).supplies; }

    bool usbOnline() override { return readSupplies(options_.root).supplies.usbOnline; }

    bool externalPower() override { return readSupplies(options_.root).externalPower; }

    // No other timer to tell (Power.h).
    void setScreenHold(bool /*overlay*/, bool /*hold*/) override {}
    void setOwnTimeout(bool /*own*/) override {}

    bool countsGivenUpSuspends() const override { return true; }

    // The home's sleep loop and the session (NanoPlatform.h; SleepWatch).
    bool sessionSleeps() const override { return true; }
    bool heldDark() override { return held_.on(); }
    void sleepBegins() override { sleep_.begin(); }
    bool sleepEnded() override {
        struct timespec ts = {};
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return sleep_.ended(static_cast<int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000);
    }

    // The session's power-hold count, taken once per change, and its shutdown flag (Power.h). Every
    // menu frame: each reads its key only when the key's serial moves (SessionKeyWatch.h).
    bool takePowerHold() override { return powerHold_.take(); }

    bool shutdownStarted() override { return shutdownStarted_.on(); }
    bool shutdownRestarts() override { return shutdownRestart_.on(); }

    // Every menu frame: the transfer key is read only while a computer is connected, so an
    // unplugged handheld reads one key, as before OA-81.
    bool computerConnected() override {
        char v[PROPERTY_VALUE_MAX] = {};
        property_get(kUsbStateKey, v, "");
        return trimmed(v) == "connected";
    }

    bool fileTransferActive() override {
        char state[PROPERTY_VALUE_MAX] = {};
        property_get(kUsbStateKey, state, "");
        if (trimmed(state) != "connected") return false;
        char moving[PROPERTY_VALUE_MAX] = {};
        property_get(kTransferActiveKey, moving, "");
        return transferHoldsScreen(state, moving);
    }

 private:
    Options options_;
    int rangeMax_ = 0;  // backlightRangeMax, read at the first brightness
    sessionkeys::CountWatch powerHold_{kPowerLongKey};               // takePowerHold
    sessionkeys::FlagWatch shutdownStarted_{kShutdownStartedKey};    // shutdownStarted
    sessionkeys::FlagWatch shutdownRestart_{kShutdownRestartKey};    // shutdownRestarts
    sessionkeys::FlagWatch held_{kPowerHeldKey};                     // heldDark
    sessionkeys::SleepWatch sleep_{thimsy::padd::kPowerStateKey, kPowerHeldKey};   // sleepBegins, sleepEnded
};

}  // namespace

const char kUsbStateKey[] = "sys.thimsy.usb.state";

const char kTransferActiveKey[] = "sys.gammaos.nano.mtp_active";

// Both keys, so a "1" left behind by a Nano that stopped mid-copy holds nothing once the state says
// the computer is gone.
bool transferHoldsScreen(const std::string& usbState, const std::string& transfer) {
    return trimmed(usbState) == "connected" && trimmed(transfer) == "1";
}

// The lowest charge at which a charger that has finished may still rest.
constexpr int kRestingFullPct = 95;

BatteryReading readBattery(const std::string& root) {
    BatteryReading r;
    const std::string dir = root + kSupplyDir;
    const std::vector<std::string> names = supplies(dir);
    bool externalOnline = false;  // a supply of another type (Mains, USB, ...) is online
    bool hasStatus = false;       // the battery read has a status attribute
    for (const std::string& n : names) {
        const std::string base = dir + "/" + n;
        std::string type;
        if (!readAttr(base + "/type", &type)) continue;
        if (type != "Battery") {
            long long online = 0;
            if (readLong(base + "/online", &online) && online > 0) externalOnline = true;
            continue;
        }
        if (r.found) continue;
        // A controller's or keyboard's own battery says scope Device: not the console's, as the session's
        // Battery module and thimsy-charge read it. A DualSense's "ps-controller-battery-..." comes by name
        // before a Snapdragon's "qcom-battmgr-bat".
        std::string scope;
        if (readAttr(base + "/scope", &scope) && scope == "Device") continue;
        long long present = 1;
        if (readLong(base + "/present", &present) && present == 0) continue;
        int pct = -1;
        if (!chargeOf(base, &pct)) continue;
        r.found = true;
        r.percent = pct;
        r.supply = n;
        std::string status;
        hasStatus = readAttr(base + "/status", &status);
        if (hasStatus) r.charging = status == "Charging" || status == "Full";
    }
    if (r.found && !hasStatus) r.charging = externalOnline;
    // A charger rests a full battery and starts again some percent lower (the RK817 at about 96 %),
    // and the battery gives a little meanwhile ("Discharging"): with the cable in, that is full, as
    // Android shows it. Lower down, a battery that empties on a weak cable says so.
    if (r.found && externalOnline && r.percent >= kRestingFullPct) r.charging = true;
    return r;
}

namespace {

// The value the kernel chose in a list attribute ("Unknown [SDP] DCP" gives "SDP"); the whole text
// when nothing is in brackets.
std::string chosen(const std::string& text) {
    const size_t lb = text.find('[');
    if (lb == std::string::npos) return text;
    const size_t rb = text.find(']', lb + 1);
    if (rb == std::string::npos) return text;
    return text.substr(lb + 1, rb - lb - 1);
}

}  // namespace

ChargerKind chargerKind(const std::string& type, const std::string& usbType) {
    if (type == "Mains") return ChargerKind::Wall;
    // Old kernels typed the port in the supply's type itself.
    if (type == "USB_DCP" || type == "USB_C" || type == "USB_PD" || type == "USB_PD_DRP" || type == "BrickID")
        return ChargerKind::Wall;
    if (type == "USB_CDP" || type == "USB_ACA") return ChargerKind::Computer;
    if (type != "USB") return ChargerKind::None;
    const std::string u = chosen(usbType);
    if (u == "DCP" || u == "C" || u == "PD" || u == "PD_DRP" || u == "PD_PPS" || u == "BrickID")
        return ChargerKind::Wall;
    return ChargerKind::Computer;  // SDP, CDP, ACA, or not typed (yet): it may be a computer
}

SupplyReading readSupplies(const std::string& root) {
    SupplyReading r;
    const std::string dir = root + kSupplyDir;
    for (const std::string& n : supplies(dir)) {
        const std::string base = dir + "/" + n;
        std::string type;
        if (!readAttr(base + "/type", &type) || type == "Battery") continue;
        long long online = 0;
        if (!readLong(base + "/online", &online) || online <= 0) continue;
        r.externalPower = true;
        std::string usbType;  // stays "" without the attribute
        readAttr(base + "/usb_type", &usbType);
        switch (chargerKind(type, usbType)) {
            case ChargerKind::Computer: r.supplies.usbOnline = true; break;
            case ChargerKind::Wall: r.supplies.acOnline = true; break;
            case ChargerKind::None: break;
        }
    }
    const BatteryReading b = readBattery(root);
    if (b.found) {
        r.supplies.capacityKnown = true;
        r.supplies.capacity = b.percent;
        std::string status;
        if (readAttr(dir + "/" + b.supply + "/status", &status) &&
            (status == "Charging" || status == "Full" || status == "Not charging"))
            r.externalPower = true;
    }
    return r;
}

std::string sessionVerbFor(const std::string& action) {
    if (action == "reboot") return "reboot";
    if (action == "shutdown") return "poweroff";
    // Quick Menu > Power > Safe Mode (Cap::RebootSafeMode): the session's SafeMode module reboots
    // into a one-boot safe mode (SESSION-SYS, linux/docs/session.md).
    if (action == "safemode") return "reboot:safe";
    return "";
}

int backlightRangeMax(const std::string& root) {
    // NanoMenu's mMaxBrightness (NanoMenu.cpp, readyToRun): the first that reads a positive number.
    static const char* const kMaxFiles[] = {
        "/sys/class/backlight/panel0-backlight/max_brightness",
        "/sys/class/leds/lcd-backlight/max_brightness",
    };
    for (const char* f : kMaxFiles) {
        long long v = 0;
        if (readLong(root + f, &v) && v > 0 && v <= 0x7fffffff) return (int)v;
    }
    return 255;
}

int parseLevel(const std::string& text) {
    long long v = 0;
    if (!parseLong(trimmed(text), &v)) return -1;
    return (v >= 1 && v <= 255) ? (int)v : -1;
}

std::unique_ptr<nanoplat::Power> create(Options options) {
    return std::unique_ptr<nanoplat::Power>(new LinuxPower(std::move(options)));
}

}  // namespace power
}  // namespace nanolinux
