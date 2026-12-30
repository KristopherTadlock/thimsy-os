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

// Linux's ButtonMapPaths (ButtonMapPaths.h; nano/platform/seams/ButtonMapPaths.h, CU-BMAP).

#define LOG_TAG "ThimsyButtonMapPaths"

#include "ButtonMapPaths.h"

#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include <cutils/properties.h>
#include <log/log.h>

#include "Emulators.h"
#include "Launcher.h"
#include "Programs.h"
#include "platform/seams/ButtonMapPaths.h"
#include "thimsy/padd_protocol.h"

namespace nanolinux {
namespace buttonmap {

const char kPpssppMemstick[] = "/storage/.config/ppsspp";
const char kScummvmIni[] = "/storage/.config/scummvm/scummvm.ini";
const char kYabasanshiro2Home[] = "/storage/.config/yabasanshiro2";
const char kFlycastHome[] = "/storage/.config/flycast";
const char kFlycastSystemMappings[] = "/etc/flycast/mappings";
const char kM64Cfg[] = "/storage/.config/mupen64plus/mupen64plus.cfg";
const char kM64DataDir[] = "/usr/share/mupen64plus";
const char kSeedlessData[] = "/storage/.config/seedlessds";
const char kJoey64Home[] = "/storage/.local/share/joey64";
const char kHakuxHome[] = "/storage/.local/share/hakux";
const char kPortsSystem[] = "ports";
const char kCoreCommitDir[] = "/usr/share/libretro/thimsy-commits";
const char kJoypadDriver[] = "udev";

namespace {

std::string dirName(const std::string& p) {
    const size_t s = p.rfind('/');
    if (s == std::string::npos) return ".";
    return s == 0 ? std::string("/") : p.substr(0, s);
}

bool testBit(const unsigned long* bits, int b) {
    constexpr int kBits = 8 * sizeof(unsigned long);
    return ((bits[b / kBits] >> (b % kBits)) & 1UL) != 0;
}

// The node padd made for player 1, by its phys ("thimsy-padd/p1"), when the player key is unset.
std::string findPlayerOneNode() {
    const std::string want = std::string(thimsy::padd::kPhysPrefix) + "p1";
    for (int i = 0; i < 32; i++) {
        const std::string path = "/dev/input/event" + std::to_string(i);
        const int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        char phys[128] = {};
        const bool hit = ioctl(fd, EVIOCGPHYS(sizeof(phys) - 1), phys) >= 0 && want == phys;
        close(fd);
        if (hit) return path;
    }
    return std::string();
}

}  // namespace

PadCodes defaultPadCodes() {
    PadCodes p;
    p.keys = {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR, BTN_TL2, BTN_TR2,
              BTN_SELECT, BTN_START, BTN_MODE, BTN_THUMBL, BTN_THUMBR};
    p.abs = {ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_HAT0X, ABS_HAT0Y};
    std::sort(p.keys.begin(), p.keys.end());
    std::sort(p.abs.begin(), p.abs.end());
    p.dev.vendor = 0x5448;    // decision I13: Thimsy Gamepad's identity
    p.dev.product = 0x0001;
    p.dev.name = "Thimsy Gamepad";
    return p;
}

std::string eventNodeOf(const std::string& playerValue) {
    const std::string node = playerValue.substr(0, playerValue.find(' '));
    if (node.empty()) return std::string();
    const std::string path = node[0] == '/' ? node : "/dev/input/" + node;
    static const std::string kPrefix = "/dev/input/event";
    if (path.compare(0, kPrefix.size(), kPrefix) != 0 || path.size() == kPrefix.size() || path.size() > kPrefix.size() + 4)
        return std::string();
    for (size_t i = kPrefix.size(); i < path.size(); i++)
        if (path[i] < '0' || path[i] > '9') return std::string();
    return path;
}

bool padCodesAt(const std::string& node, PadCodes* out) {
    const int fd = open(node.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    constexpr int kBits = 8 * sizeof(unsigned long);
    unsigned long keys[(KEY_MAX + kBits) / kBits] = {};
    unsigned long abs[(ABS_MAX + kBits) / kBits] = {};
    PadCodes p;
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0)
        for (int k = 0; k <= KEY_MAX; k++)
            if (testBit(keys, k)) p.keys.push_back(k);
    if (ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(abs)), abs) >= 0)
        for (int a = 0; a <= ABS_MAX; a++)
            if (testBit(abs, a)) p.abs.push_back(a);
    struct input_id id {};
    if (ioctl(fd, EVIOCGID, &id) == 0) {
        p.dev.vendor = id.vendor;
        p.dev.product = id.product;
    }
    char name[256] = {};
    if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) >= 0) p.dev.name = name;
    close(fd);
    *out = p;
    return true;
}

std::string nodeForBmapDev(const std::string& bmapDev, const std::vector<std::string>& playerValues) {
    // "<vid>:<pid>::<name>", as Nano's own reader takes it: a malformed key names no pad.
    android::bmap::DeviceId dev;
    if (!android::bmap::parseDeviceId(bmapDev, &dev) || dev.name.empty()) return std::string();
    for (const std::string& v : playerValues) {
        // "<event node> <vid>:<pid> <name>"
        const size_t a = v.find(' ');
        if (a == std::string::npos) continue;
        const size_t b = v.find(' ', a + 1);
        if (b == std::string::npos) continue;
        const std::string ids = v.substr(a + 1, b - a - 1);
        const size_t colon = ids.find(':');
        if (colon == std::string::npos) continue;
        const int vendor = android::bmap::parseHex(ids.substr(0, colon));
        const int product = android::bmap::parseHex(ids.substr(colon + 1));
        if (vendor != dev.vendor || product != dev.product) continue;
        const std::string name = v.substr(b + 1);
        if (name.compare(0, dev.name.size(), dev.name) != 0) continue;
        return eventNodeOf(v);
    }
    return std::string();
}

std::string buttonLabelKey(int evdev) {
    static const struct {
        int code;
        const char* name;
    } kButtons[] = {
        {BTN_SOUTH, "BTN_SOUTH"},   {BTN_EAST, "BTN_EAST"},     {BTN_NORTH, "BTN_NORTH"},   {BTN_WEST, "BTN_WEST"},
        {BTN_TL, "BTN_TL"},         {BTN_TR, "BTN_TR"},         {BTN_TL2, "BTN_TL2"},       {BTN_TR2, "BTN_TR2"},
        {BTN_SELECT, "BTN_SELECT"}, {BTN_START, "BTN_START"},   {BTN_MODE, "BTN_MODE"},     {BTN_THUMBL, "BTN_THUMBL"},
        {BTN_THUMBR, "BTN_THUMBR"},
    };
    for (const auto& b : kButtons)
        if (b.code == evdev) return std::string("ro.thimsy.device.button_label.") + b.name;
    return std::string();
}

android::bmap::ReaderPaths pathsFor(const nanoplat::RetroArchFiles& ra, const PadCodes& pad,
                                    const std::string& coreDir,
                                    const std::vector<android::nanoemudefs::Definition>& defs) {
    android::bmap::ReaderPaths p;
    p.plainPaths = true;
    p.raLaunchConfig = ra.launchConfig.empty() ? ra.defaultConfig : ra.launchConfig;
    // RetroArch's unix defaults sit beside its config (frontend_unix.c: the config's folder is its
    // base): config/ (also Launcher::retroarchFiles' defaultConfigDir), saves/ and
    // playlists/builtin/content_history.lpl. The last two as remembered for 1.22.2: a Phase 0 check
    // (TODO.md "BMAP"); a retroarch.cfg that names its folders is read as it names them.
    const std::string base = dirName(ra.defaultConfig.empty() ? ra.launchConfig : ra.defaultConfig);
    p.raConfigDir = ra.defaultConfigDir.empty() ? base + "/config" : ra.defaultConfigDir;
    // The pad profiles RetroArch reads: every launch's append config points joypad_autoconfig_dir at
    // the launcher's <runDir>/ra-autoconfig, whose udev/ holds links to padd's Thimsy Gamepad profile
    // and to the shipped set (Launcher.h prepareAutoconfig; CU-LAUNCH-NANO-9), so the folder named
    // here wins over retroarch.cfg's (CU-BMAP-2). The reader opens no link (O_NOFOLLOW), so it reads
    // the links' targets instead: padd's folder for Thimsy Gamepad (I13: 5448:0001, which no shipped
    // profile names), else the shipped folder (an external pad as player 1, which padd's profile
    // never matches). Either way it picks the profile RetroArch picks from the union.
    const bool thimsyGamepad = pad.dev.vendor == 0x5448 && pad.dev.product == 0x0001;
    p.raAutoconfigDir = thimsyGamepad ? std::string(thimsy::padd::kInputDir) + "/autoconfig"
                                      : std::string(nanolinux::launcher::kShippedAutoconfigDir);
    p.raSavesDir = base + "/saves";
    p.raHistory = base + "/playlists/builtin/content_history.lpl";
    p.raJoypadDriver = kJoypadDriver;
    p.raCoreDir = coreDir;
    p.raCoreSuffix = "_libretro.so";
    p.raCoreThere = [](const std::string& so) { return programs::coreThere(so); };
    p.raCoreCommitDir = kCoreCommitDir;
    p.raRaw = ra.raw;
    p.padKeys = pad.keys;
    p.padAbs = pad.abs;
    p.padDev = pad.dev;
    p.sdlPads = true;
    // The standalones' places from their definitions, the constants as the fallback.
    namespace emudefs = android::nanoemudefs;
    auto configHome = [&defs](const char* id, const char* fallback) {
        const emudefs::Definition* d = emudefs::byId(defs, id);
        return d && !d->configHome.empty() ? d->configHome : std::string(fallback);
    };
    // A file or folder of a definition's config folder, by its place under it.
    auto under = [](std::string home, const char* rest) {
        while (home.size() > 1 && home.back() == '/') home.pop_back();
        return home + rest;
    };
    auto configMain = [&defs](const char* id, const char* fallback) {
        const emudefs::Definition* d = emudefs::byId(defs, id);
        return d && !d->configMain.empty() ? d->configMain : std::string(fallback);
    };
    p.ppssppMemstick = configHome("ppsspp", kPpssppMemstick);
    p.scummvmIni = configMain("scummvm", kScummvmIni);
    p.yabasanshiro2Keymap = under(configHome("yabasanshiro2", kYabasanshiro2Home), "/keymap_v2.json");
    p.flycastHome = configHome("flycast", kFlycastHome);
    p.flycastSystemMappings = kFlycastSystemMappings;
    p.m64Cfg = configMain("mupen64plus", kM64Cfg);
    p.m64DataDir = kM64DataDir;
    if (const emudefs::Definition* d = emudefs::byId(defs, "mupen64plus")) {
        // Its shared data folder is the --datadir of its first launch entry.
        if (!d->launch.empty()) {
            const std::vector<std::string>& argv = d->launch[0].argv;
            for (size_t i = 0; i + 1 < argv.size(); i++) {
                if (argv[i] == "--datadir" && !argv[i + 1].empty() &&
                    argv[i + 1].find('{') == std::string::npos) {
                    p.m64DataDir = argv[i + 1];
                    break;
                }
            }
        }
    }
    p.seedlessData = under(configHome("seedlessds", kSeedlessData), "");
    p.seedlessBoundTriggerIsNoShoulder = true;
    p.joey64Files = under(configHome("joey64", kJoey64Home), "/files");
    p.hakuxFiles = under(configHome("hakux", kHakuxHome), "/files");
    p.browserPadAlways = true;
    p.portsSystem = kPortsSystem;
    return p;
}

}  // namespace buttonmap
}  // namespace nanolinux

namespace nanoseam {

void buttonMapPaths(android::bmap::ReaderPaths* out) {
    namespace bm = nanolinux::buttonmap;
    const nanoplat::RetroArchFiles ra = nanoplat::get().launcher->retroarchFiles();
    auto prop = [](const std::string& key) {
        char v[PROPERTY_VALUE_MAX] = {};
        property_get(key.c_str(), v, "");
        return std::string(v);
    };
    // The pad in hand: padd's device the chord came from (its node by the player values), else
    // player 1's. The SDL numbers the standalones' binds use are
    // that pad's, as on Android.
    std::vector<std::string> players;
    for (int n = 1; n <= thimsy::padd::kMaxPublishedPlayers; n++)
        players.push_back(prop(std::string(thimsy::padd::kPlayerKeyPrefix) + std::to_string(n)));
    std::string node = bm::nodeForBmapDev(prop(thimsy::padd::kButtonMapDeviceKey), players);
    bm::PadCodes pad;
    if (node.empty() || !bm::padCodesAt(node, &pad) || pad.keys.empty()) {
        node = players.empty() ? std::string() : bm::eventNodeOf(players[0]);
        if (node.empty()) node = bm::findPlayerOneNode();
        if (node.empty() || !bm::padCodesAt(node, &pad) || pad.keys.empty()) {
            ALOGI("buttonmap: player 1's pad not readable (%s); Thimsy Gamepad's usual layout assumed",
                  node.c_str());
            pad = bm::defaultPadCodes();
        }
    }
    *out = bm::pathsFor(ra, pad, nanolinux::launcher::Options().coreDir,
                        nanolinux::emulatorDefinitions().defs);
    out->scummvmDpadPointer = prop("ro.thimsy.device.sticks") == "0";
    out->facesByPrint = prop("ro.thimsy.device.face_layout") == "saturn";
}

// padd's trigger gate, on every player's device (core/TriggerGate.h, CU-PARITY-10).
bool axisTriggerHotkeys() { return true; }

std::string builtInButtonLabel(int evdev) {
    const std::string key = nanolinux::buttonmap::buttonLabelKey(evdev);
    if (key.empty()) return std::string();
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key.c_str(), v, "");
    return std::string(v);
}

}  // namespace nanoseam
