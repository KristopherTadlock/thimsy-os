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

// The Linux nanoplat::Capabilities (Capabilities.h): one rule per capability (CU-REG-NANO). The
// table is in Cap order and has a row for every capability (a static_assert and settings_test's
// EveryCapHasALinuxRule check it), so a capability added to NanoPlatform.h does not compile here
// until Linux's rule is written down.

#include "Capabilities.h"

#include "NanoLowMem.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <atomic>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <cutils/properties.h>
#include <nanocompat/nanocompat.h>

#include "thimsy/padd_protocol.h"

namespace nanolinux {
namespace caps {

// What the image ships for the global shaders (docs/linux/global-shaders.md 5.1, 12): the plane hook
// that runs them inside games, and the built-in bundles it runs. THIMSY_PLANE_LIB and
// THIMSY_SHADERS_DIR point elsewhere for tests, as the hook itself reads THIMSY_SHADERS_DIR.
bool globalShadersShipped() {
    const char* lib = getenv("THIMSY_PLANE_LIB");
    const char* dir = getenv("THIMSY_SHADERS_DIR");
    const std::string hook = lib && *lib ? lib : "/usr/lib/thimsy/libthimsy-plane.so";
    const std::string builtin = std::string(dir && *dir ? dir : "/usr/share/thimsy/shaders/builtin") +
                                "/crt-simple/manifest";
    return access(hook.c_str(), R_OK) == 0 && access(builtin.c_str(), R_OK) == 0;
}

namespace {

using nanoplat::Cap;

// The feature defines nano/cmake/features.d sets when a feature is built (CU-REG-NANO).
#ifdef NANO_FEATURE_MEDIA
constexpr bool kFeatureMedia = true;
#else
constexpr bool kFeatureMedia = false;
#endif
#ifdef NANO_FEATURE_ARCHIVE
constexpr bool kFeatureArchive = true;
#else
constexpr bool kFeatureArchive = false;
#endif
#ifdef NANO_FEATURE_PDF
constexpr bool kFeaturePdf = true;
#else
constexpr bool kFeaturePdf = false;
#endif
#ifdef NANO_FEATURE_RESET_RADIOS
constexpr bool kFeatureResetRadios = true;
#else
constexpr bool kFeatureResetRadios = false;
#endif
#ifdef NANO_FEATURE_AIRPLANE
constexpr bool kFeatureAirplane = true;
#else
constexpr bool kFeatureAirplane = false;
#endif

constexpr Condition kNone{Source::None, "", false};
constexpr Condition never() { return Condition{Source::Never, "", false}; }
constexpr Condition always() { return Condition{Source::Always, "", false}; }
constexpr Condition define(const char* name, bool on) { return Condition{Source::Define, name, on}; }
constexpr Condition marker(const char* name) { return Condition{Source::Marker, name, false}; }
constexpr Condition deviceFlag(const char* name) { return Condition{Source::DeviceFlag, name, false}; }
constexpr Condition deviceCount(const char* name) { return Condition{Source::DeviceCount, name, false}; }
constexpr Condition runtimeKey(const char* key) { return Condition{Source::RuntimeKey, key, false}; }
constexpr Condition runtimeKeyNotOff(const char* key) { return Condition{Source::RuntimeKeyNotOff, key, false}; }
constexpr Condition anyRadio(const char* wifiKey) { return Condition{Source::AnyRadio, wifiKey, false}; }
constexpr Condition hookAction(const char* action) { return Condition{Source::HookAction, action, false}; }
constexpr Condition shaders() { return Condition{Source::Shaders, "", false}; }
constexpr Condition memAbove(long kb) { return Condition{Source::MemAbove, "", false, kb}; }

// The rules, in Cap order. `owner` names the catch-up package that installs the marker, writes the
// key or sets the define (or says why Linux never offers it); docs/linux/IMPLEMENTATION.md "Catch-up
// registries" has the same table. The device keys (fan, leds, touch, accelerometer, slide, panels) are
// not device.json scalars: thimsy-prop boot derives each from its block (B.9 "Device keys").
constexpr Rule kRules[] = {
    // Android's own apps, services and boot modes: Linux has no counterpart to offer.
    {Cap::OverlayApps, runtimeKey("sys.thimsy.overlay.process"), kNone, "OVERLAY-NANO: the overlay process (main_linux --overlay writes it)"},
    {Cap::DualStack, deviceCount("panels"), runtimeKey("sys.thimsy.display.panels_split"), "DUAL-PANEL-c: a listed game gets both panels in one lease and the plane hook stacks them, its frame's top part on one CRTC and the rest on the other (CU-DUAL-PANEL-8, -9)"},
    {Cap::SystemSettingsApp, never(), kNone, "Nano's menus are the only settings"},
    {Cap::FactoryReset, marker("factory-reset"), kNone, "SESSION-SYS: the FactoryReset module and S00base's wipe"},
    // The Reset Options row runs Android's cmd wifi and bluetooth_manager; Linux's radios are
    // SystemActions', behind SEAM-SYS's Radios seam.
    {Cap::ResetRadios, define("NANO_FEATURE_RESET_RADIOS", kFeatureResetRadios), anyRadio("sys.thimsy.net.wifi"), "SEAM-SYS: the Radios seam, where the device has a radio"},
    {Cap::RebootRecovery, never(), kNone, "no recovery system (updates are A/B: UPDATER)"},
    {Cap::RebootSafeMode, marker("safe-mode"), kNone, "SESSION-SYS: the one-boot safe mode"},
    {Cap::RebootAndroid, never(), kNone, "no Android home"},
    {Cap::OtaUpdate, marker("ota-update"), kNone, "UPDATER: thimsy-update (OA-16)"},
    {Cap::Mtp, runtimeKey("sys.thimsy.usb.supported"), kNone, "MTP-A: the session's USB gadget"},
    {Cap::TypecRole, runtimeKey("sys.thimsy.usb.typec"), kNone, "TYPEC: no writer until a device has a Type-C controller (CU-PARITY-14-4)"},
    {Cap::MediaPlayback, define("NANO_FEATURE_MEDIA", kFeatureMedia), kNone, "MEDIA-CORE: NANO_WITH_MEDIA (OA-24)"},
    {Cap::CpuProfiles, hookAction("perf-max"), kNone, "SESSION-SYS: the family hook's perf-<mode> actions"},
    {Cap::Dnd, never(), kNone, "no notification service"},
    {Cap::LocationToggle, never(), kNone, "no location service"},
    {Cap::DarkTheme, never(), kNone, "Nano's themes carry their own dark variants"},
    {Cap::ImeSelect, never(), kNone, "Nano's keyboard is the only one"},
    {Cap::Notifications, never(), kNone, "no notification service (Q-16)"},
    {Cap::ArchiveBrowsing, define("NANO_FEATURE_ARCHIVE", kFeatureArchive), kNone, "ARCHIVE: NANO_WITH_ARCHIVE"},
    {Cap::ManualViewer, define("NANO_FEATURE_PDF", kFeaturePdf), kNone, "PDF: NANO_WITH_PDF"},
    // Hidden rather than store-only until the runner and the hook ship (W26-shaders, OA-4 R3/R4).
    {Cap::GlobalShaders, shaders(), kNone, "SHADER-PKG: libthimsy-plane and the built-in bundles"},
    // The runner publishes sys.gammaos.shader.status for every custom type.
    {Cap::ShaderStatusEveryCustomType, always(), kNone, "the one runner publishes the status for every type"},
    // A custom preset is compiled by thimsy-shaderc, which the session runs for Nano (W40-D6), and
    // its bundle drawn by the runner Global Shaders needs: the package's marker and the runner both.
    {Cap::CustomShaders, shaders(), marker("custom-shaders"), "SHADER-CUSTOM: thimsy-shaderc and the runner (SH3, CU-W40-D6-3)"},
    // The catch-up's capabilities.
    {Cap::Applications, runtimeKey("sys.thimsy.apps.listed"), kNone, "APPS: the list is not empty"},
    {Cap::Fan, deviceFlag("fan"), kNone, "SESSION-SYS: device.json's fan block (not the importer's fans)"},
    {Cap::Leds, deviceFlag("leds"), kNone, "RGB-LED: device.json's RGB leds block (not pending)"},
    {Cap::LedFollow, deviceFlag("leds"), marker("led-follow"), "RGB-FOLLOW: Follow Screen's sampler (thimsy-nano installs the marker)"},
    {Cap::Accelerometer, deviceFlag("accelerometer"), runtimeKey("sys.thimsy.accel.present"), "IIO-ACCEL: device.json's sensors.accel, and the session's Accel module has its sensor"},
    {Cap::SlideSwitch, deviceFlag("slide"), marker("pad-actions"), "PADD-ACTIONS: device.json's slide block, padd acts on it"},
    {Cap::DisplayColour, runtimeKey("sys.thimsy.display.colour"), kNone, "DISPLAY-2: the CRTC has a CTM"},
    {Cap::DisplayGains, runtimeKey("sys.thimsy.display.gains"), kNone, "DISPLAY-2: the CRTC has a CTM, or a gamma table device.json lets Nano use (panels.gamma_table)"},
    {Cap::DcDimming, runtimeKey("sys.thimsy.display.dcdimming"), kNone, "DISPLAY-2: as DisplayGains, while Nano shows on the built-in panel"},
    {Cap::MonitorModes, marker("monitor-modes"), kNone, "MONITOR-MODES: thimsy-nano installs the marker; no row reads it, the rows follow Cap::ExternalDisplay and the held mode"},
    {Cap::MirrorMode, runtimeKey("sys.thimsy.display.mirror"), kNone, "MIRROR: not built, nothing writes the key (OQ-MIRROR)"},
    {Cap::NetworkShares, marker("network-shares"), kNone, "SHARES: SMB and NFS mounts"},
    {Cap::NetworkSharesFuse, marker("network-shares-fuse"), kNone, "WEBDAV: thimsy-sharefs"},
    {Cap::Syncthing, marker("syncthing"), kNone, "SYNCTHING"},
    {Cap::Swap, marker("swap"), kNone, "CU-MEMORY: the swap file on the games drive"},
    {Cap::SwapAutomatic, marker("swap"), kNone, "CU-MEMORY: it grows and shrinks by itself"},
    {Cap::SpeakerEq, marker("speaker-eq"), kNone, "EQ: the ALSA plugin"},
    {Cap::AirplaneMode, define("NANO_FEATURE_AIRPLANE", kFeatureAirplane), anyRadio("sys.thimsy.net.wifi"), "SEAM-SYS: persist.thimsy.airplane, where the device has a radio to turn off"},
    {Cap::WebBrowser, marker("web-browser"), kNone, "BROWSER"},
    {Cap::BrowserTabs, marker("web-browser"), memAbove(android::lowmem::kLowMemKb), "BROWSER"},
    {Cap::ScreenMap, marker("screen-map"), kNone, "SCREENMAP: not built, not installed (FEATURE-GAPS C-6)"},
    {Cap::MouseMode, marker("mouse-mode"), kNone, "PADD-MOUSE"},
    {Cap::CpuQuickMenu, marker("cpu-quick-menu"), kNone, "RESCUE: not installed, no row reads it; the CPU Quick Menu row is a preference thimsy-rescue reads"},
    {Cap::ChargingSounds, marker("charging-sounds"), kNone, "SESSION-POWER: the common overlay ships charging.wav and the marker (parity-12)"},
    {Cap::LockSounds, marker("lock-sounds"), kNone, "SESSION-POWER: not installed, Android's Nano mode plays no lock sounds (parity-12)"},
    {Cap::MultiVolume, marker("multi-volume"), kNone, "AUDIO-BT: a volume per output"},
    {Cap::Bfi, marker("bfi"), kNone, "BFI: the plane hook's black frames"},
    {Cap::RefreshLock, marker("refresh-lock"), kNone, "PLANE-DISPLAY's marker; Nano's mode pick is DISPLAY-2's (CU-DISPLAY-2-9)"},
    {Cap::UsbDebugging, marker("usb-debugging"), runtimeKey("sys.thimsy.usb.supported"), "DEBUG: SSH over the gadget's NCM link; hidden where the port is not a USB device (parity-14)"},
    {Cap::UsbRoleSwitch, runtimeKey("sys.thimsy.usb.role_switch"), kNone, "MTP-B: no writer until a device's port can switch (CU-PARITY-14-4)"},
    {Cap::TouchViz, deviceFlag("touch"), marker("touch-viz"), "TOUCH-VIZ: thimsy-nano installs the marker, where device.json's touch.present is true (parity-13)"},
    {Cap::ExternalDisplay, runtimeKey("sys.thimsy.display.external"), kNone, "DISP-OUT: Nano on the external output"},
    {Cap::StayAwake, marker("stay-awake"), kNone, "IDLE: thimsy-nano installs the marker; Nano's idle timer acts (parity-13)"},
    {Cap::ScreenSaver, marker("screen-saver"), kNone, "IDLE: not built, not installed until the Cube check (OQ-IDLE)"},
    {Cap::PadTransforms, marker("pad-transforms"), kNone, "PADD-XFORM: not installed, no row reads it; the rows follow padd's settings (xform.inc)"},
    {Cap::PadActions, marker("pad-actions"), kNone, "PADD-ACTIONS"},
    {Cap::DualScreen, runtimeKey("sys.thimsy.display.dual"), kNone, "DUAL-1: the session's DualScreen module (leases work, an output, Nano on two screens)"},
    {Cap::QuickResume, marker("quick-resume"), kNone, "QUICK-RESUME: RetroArch's auto save and load; the stage reports the close, the session disarms (plan item 7)"},
    {Cap::BluetoothAudio, marker("bluetooth-audio"), kNone, "AUDIO-BT: bluez-alsa, inside the Bluetooth pack"},
    // Parity item 19: thimsy-session's marker (BR2_PACKAGE_THIMSY_SESSION_KEEPRUN, off until device
    // checks 1-2 pass) and the low-memory rule (NanoLowMem.h): never at or below Android's cutoff.
    {Cap::KeepRunning, marker("keep-running"), memAbove(android::lowmem::kLowMemKb), "KEEPRUN: thimsy-session's park and resume"},
    {Cap::AppButtonMappings, never(), kNone, "LineageParts is an Android app (Nano's Button and Axis Remap instead)"},
    // The owner's Linux settings split (W40-C9): Linux's power is the Performance Mode profiles.
    {Cap::BatterySaver, never(), kNone, "no battery saver of its own (Performance Mode's profiles instead)"},
    {Cap::PadActionActivity, never(), kNone, "no Android activities (OQ-ACTIONS: the 'act' action stays hidden)"},
    {Cap::PadActionLaunch, marker("pad-actions"), kNone, "PADD-ACTIONS: padd fires them; the home starts the app, the session's PadShell runs thimsy-pad-shell (CU-W40-D5-9, -10)"},
    {Cap::PerAppPadActions, marker("pad-actions"), kNone, "PADD-ACTIONS: the picker lists the emulator definitions (CU-W40-D5-6)"},
    {Cap::SecondScreenApps, never(), kNone, "DUAL-2b: an app moves when the session re-targets its lease, after OQ-LEASES' device check (CU-DUAL-15)"},
    {Cap::ControlCenter, deviceCount("panels"), runtimeKey("sys.thimsy.display.panels_split"), "DUAL-PANEL-b3: the session splits the two panels at a game's launch, the overlay draws on the bottom one's lease (CU-DUAL-PANEL-5, -7)"},
    {Cap::AppOrientation, marker("app-orientation"), kNone, "ORIENT: per-app output rotation (plan item 20)"},
    {Cap::WirelessDebugging, marker("usb-debugging"), runtimeKeyNotOff("sys.thimsy.net.wifi"), "DEBUG: SSH over Wi-Fi, where the device has Wi-Fi (parity-14)"},
    {Cap::Wifi, runtimeKeyNotOff("sys.thimsy.net.wifi"), kNone, "the session's Wlan module: 0 once it is sure there is no Wi-Fi, built in or on USB"},
    {Cap::Bluetooth, deviceFlag("bluetooth"), kNone, "the device's description (device.json), as the Bluetooth switch"},
    {Cap::EmulatorFilesMove, never(), kNone, "emulator files are on the card by themselves (CardFiles.h, CU-CARD-FILES)"},
    {Cap::DebugPassword, marker("usb-debugging"), kNone, "DEBUG: root's SSH password, set through the session (CU-DEBUG-PASSWORD-1)"},
};
constexpr size_t kRuleCount = sizeof(kRules) / sizeof(kRules[0]);
static_assert(kRuleCount == static_cast<size_t>(Cap::Count), "every capability needs a Linux rule");

constexpr bool rulesInCapOrder() {
    for (size_t i = 0; i < kRuleCount; ++i) {
        if (static_cast<size_t>(kRules[i].cap) != i) return false;
    }
    return true;
}
static_assert(rulesInCapOrder(), "kRules must be in Cap order");

bool truthy(std::string_view v) {
    return v == "1" || v == "true" || v == "yes" || v == "on";
}

std::string getProp(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

bool validName(const std::string& name) {
    if (name.empty()) return false;
    for (char c : name) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
    }
    return true;
}

std::string family() {
    std::string f;
    if (FILE* file = fopen("/run/thimsy/family", "re")) {
        char buf[64] = {};
        if (fgets(buf, sizeof buf, file)) f = buf;
        fclose(file);
        while (!f.empty() && (f.back() == '\n' || f.back() == ' ' || f.back() == '\r')) f.pop_back();
    }
    if (f.empty()) f = getProp("ro.thimsy.family");
    if (f.empty() || f.find('/') != std::string::npos || f[0] == '.') return "";
    return f;
}

// A condition that does not change while Nano runs (every source followsKey is false for).
bool evalFixed(const Condition& c) {
    switch (c.source) {
    case Source::None:
    case Source::Always:
        return true;
    case Source::Never:
        return false;
    case Source::Define:
        return c.defined;
    case Source::Marker: {
        const std::string path = markerPath(c.name);
        return !path.empty() && access(path.c_str(), F_OK) == 0;
    }
    case Source::DeviceFlag:
        return truthy(getProp((std::string("ro.thimsy.device.") + c.name).c_str()));
    case Source::DeviceCount: {
        const std::string v = getProp((std::string("ro.thimsy.device.") + c.name).c_str());
        return !v.empty() && atoi(v.c_str()) >= 2;
    }
    case Source::HookAction:
        return familyHookOffers(c.name);
    case Source::Shaders:
        return globalShadersShipped();
    case Source::MemAbove: {
        const char* path = getenv("THIMSY_MEMINFO");
        FILE* file = fopen(path && *path ? path : "/proc/meminfo", "re");
        if (file == nullptr) return false;
        std::string text;
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, file)) > 0) text.append(buf, n);
        fclose(file);
        return android::lowmem::memTotalKb(text) > c.threshold;
    }
    case Source::RuntimeKey:
    case Source::RuntimeKeyNotOff:
    case Source::AnyRadio:
        return false;   // never fixed: kept by an observer
    }
    return false;
}

class LinuxCapabilities : public nanoplat::Capabilities {
 public:
    LinuxCapabilities() {
        const bool bluetooth = truthy(getProp("ro.thimsy.device.bluetooth"));
        for (size_t i = 0; i < kRuleCount; ++i) {
            const Condition* conds[2] = {&kRules[i].first, &kRules[i].second};
            for (int k = 0; k < 2; ++k) {
                const Condition& c = *conds[k];
                std::atomic<int8_t>* slot = &state_[i][k];
                const Source source = c.source;
                if (!followsKey(source)) {
                    slot->store(evalFixed(c) ? 1 : 0, std::memory_order_relaxed);
                    continue;
                }
                // The slot starts unknown (-1). The observer is registered before the first read and
                // always stores the value written. The first read is stored only while the slot is
                // still unknown, so a write the observer saw between the read and the store is never
                // overwritten by the older value the read returned.
                slot->store(-1, std::memory_order_relaxed);
                observers_.push_back(nanocompat::addPropertyObserver(
                    c.name, [slot, source, bluetooth](std::string_view, std::string_view value) {
                        slot->store(keyAnswer(source, value, bluetooth) ? 1 : 0, std::memory_order_relaxed);
                    }));
                int8_t unknown = -1;
                slot->compare_exchange_strong(unknown, keyAnswer(source, getProp(c.name), bluetooth) ? 1 : 0,
                                              std::memory_order_relaxed);
            }
        }
    }

    ~LinuxCapabilities() override {
        for (int id : observers_) nanocompat::removePropertyObserver(id);
    }

    LinuxCapabilities(const LinuxCapabilities&) = delete;
    LinuxCapabilities& operator=(const LinuxCapabilities&) = delete;

    // Two atomic loads: no key or file is read here (the menus ask while they draw).
    bool has(Cap cap) const override {
        const size_t i = static_cast<size_t>(cap);
        if (i >= kRuleCount) return false;
        return state_[i][0].load(std::memory_order_relaxed) == 1 &&
               state_[i][1].load(std::memory_order_relaxed) == 1;
    }

 private:
    // 1 true, 0 false, -1 not yet known (a runtime key before its first read).
    std::atomic<int8_t> state_[kRuleCount][2];
    std::vector<int> observers_;
};

}  // namespace

const Rule* ruleFor(nanoplat::Cap cap) {
    const size_t i = static_cast<size_t>(cap);
    return i < kRuleCount ? &kRules[i] : nullptr;
}

size_t ruleCount() {
    return kRuleCount;
}

bool followsKey(Source source) {
    return source == Source::RuntimeKey || source == Source::RuntimeKeyNotOff || source == Source::AnyRadio;
}

bool keyAnswer(Source source, std::string_view value, bool bluetooth) {
    const bool off = value == "0" || value == "false";
    if (source == Source::RuntimeKey) return truthy(value);
    if (source == Source::RuntimeKeyNotOff) return !off;
    if (source == Source::AnyRadio) return bluetooth || !off;
    return false;
}

const char* sourceName(Source source) {
    switch (source) {
    case Source::None: return "none";
    case Source::Never: return "never";
    case Source::Always: return "always";
    case Source::Define: return "feature define";
    case Source::Marker: return "marker";
    case Source::DeviceFlag: return "device flag";
    case Source::DeviceCount: return "device count";
    case Source::RuntimeKey: return "runtime key";
    case Source::RuntimeKeyNotOff: return "runtime key not 0";
    case Source::AnyRadio: return "any radio";
    case Source::HookAction: return "hook action";
    case Source::Shaders: return "shaders shipped";
    case Source::MemAbove: return "memory above the low-memory cutoff";
    }
    return "?";
}

std::string markerPath(const std::string& name) {
    if (!validName(name)) return "";
    const char* dir = getenv("THIMSY_FEATURES_DIR");
    return std::string(dir && *dir ? dir : "/usr/share/thimsy/features") + "/" + name;
}

bool familyHookOffers(const std::string& action) {
    const std::string f = family();
    if (f.empty() || action.empty()) return false;
    const char* dir = getenv("THIMSY_FAMILY_DIR");
    const std::string hook = std::string(dir && *dir ? dir : "/usr/share/thimsy/family") + "/" + f + "/hook";
    FILE* file = fopen(hook.c_str(), "re");
    if (file == nullptr) return false;
    static constexpr char kTag[] = "# thimsy-hook-actions:";
    bool found = false;
    char line[512];
    // The line is in the hook's header comment: the first 64 lines are enough.
    for (int n = 0; n < 64 && !found && fgets(line, sizeof line, file); ++n) {
        if (strncmp(line, kTag, sizeof(kTag) - 1) != 0) continue;
        const char* p = line + sizeof(kTag) - 1;
        while (*p) {
            while (*p == ' ' || *p == '\t') ++p;
            const char* end = p;
            while (*end && *end != ' ' && *end != '\t' && *end != '\n' && *end != '\r') ++end;
            if (end > p && action.compare(0, std::string::npos, p, static_cast<size_t>(end - p)) == 0) {
                found = true;
                break;
            }
            if (*end == '\n' || *end == '\r' || *end == '\0') break;
            p = end;
        }
    }
    fclose(file);
    return found;
}

std::unique_ptr<nanoplat::Capabilities> create() {
    return std::unique_ptr<nanoplat::Capabilities>(new LinuxCapabilities);
}

}  // namespace caps
}  // namespace nanolinux
