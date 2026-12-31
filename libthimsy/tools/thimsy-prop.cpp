// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-prop: the config store from the shell.
//
//   thimsy-prop get KEY [DEFAULT]       print the value (or DEFAULT, or an empty line)
//   thimsy-prop set KEY VALUE           store a value ("" removes it); exit 1 if refused
//   thimsy-prop list [PREFIX]           print key=value lines, sorted; secrets print <redacted>
//   thimsy-prop watch [--once] [--timeout MS] [PATTERN...]
//                                       print key=value for each change (PATTERN: a key, or a
//                                       prefix ending in '.' or '*'); --timeout exits 1 if
//                                       nothing changed in time
//   thimsy-prop boot [--device FILE] [--install FILE] [--build FILE] [--defaults FILE]
//                                       write ro.* from build.props, the running system (the
//                                       kernel's release, the unit's serial), device.json and
//                                       install.json, then seal ro.*; then store each persist.* default of
//                                       --defaults that persist.props has no value for (S02props),
//                                       also when ro.* can't be sealed or was already sealed.
//                                       Exit 0, 2 when sealed with warnings, 1 when it failed or
//                                       already ran this boot
//
// The store's roots come from THIMSY_PERSIST_FILE and THIMSY_RUN_DIR when set. boot reads the
// unit's serial from THIMSY_SERIAL_DT (default /proc/device-tree/serial-number) and
// THIMSY_NVMEM_DIR (default /sys/bus/nvmem/devices) when set.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "thimsy/atomic_file.h"
#include "thimsy/config.h"
#include "thimsy/json.h"

namespace {

using thimsy::ConfigStore;
namespace json = thimsy::json;

const char kUsage[] =
    "usage: thimsy-prop get KEY [DEFAULT]\n"
    "       thimsy-prop set KEY VALUE\n"
    "       thimsy-prop list [PREFIX]\n"
    "       thimsy-prop watch [--once] [--timeout MS] [PATTERN...]\n"
    "       thimsy-prop boot [--device FILE] [--install FILE] [--build FILE] [--defaults FILE]\n";

int usage() {
    fputs(kUsage, stderr);
    return 64;
}

std::unique_ptr<ConfigStore> openStore() {
    std::string err;
    auto store = ConfigStore::open(ConfigStore::defaultRoots(), &err);
    if (!store) fprintf(stderr, "thimsy-prop: can't open the config store: %s\n", err.c_str());
    return store;
}

void printLine(const std::string& key, const std::string& value) {
    const std::string line = key + "=" + thimsy::escapeValue(thimsy::redactValue(key, value)) + "\n";
    fwrite(line.data(), 1, line.size(), stdout);
}

int cmdGet(int argc, char** argv) {
    if (argc < 1 || argc > 2) return usage();
    auto store = openStore();
    if (!store) return 1;
    const std::string v = store->get(argv[0], argc == 2 ? argv[1] : "");
    printf("%s\n", v.c_str());
    return 0;
}

int cmdSet(int argc, char** argv) {
    if (argc != 2) return usage();
    auto store = openStore();
    if (!store) return 1;
    const auto r = store->trySet(argv[0], argv[1]);
    if (r != ConfigStore::SetResult::Ok) {
        fprintf(stderr, "thimsy-prop: can't set %s: %s\n", argv[0], thimsy::toString(r));
        return 1;
    }
    return 0;
}

int cmdList(int argc, char** argv) {
    if (argc > 1) return usage();
    auto store = openStore();
    if (!store) return 1;
    for (const auto& kv : store->list(argc == 1 ? argv[0] : "")) printLine(kv.first, kv.second);
    return 0;
}

int cmdWatch(int argc, char** argv) {
    bool once = false;
    long timeoutMs = -1;
    std::vector<std::string> patterns;
    for (int i = 0; i < argc; ++i) {
        if (strcmp(argv[i], "--once") == 0) {
            once = true;
        } else if (strcmp(argv[i], "--timeout") == 0 && i + 1 < argc) {
            char* end = nullptr;
            timeoutMs = strtol(argv[++i], &end, 10);
            if (!end || *end || timeoutMs < 0) return usage();
        } else if (argv[i][0] == '-') {
            return usage();
        } else {
            patterns.emplace_back(argv[i]);
        }
    }
    if (patterns.empty()) patterns.emplace_back("");
    auto store = openStore();
    if (!store) return 1;
    std::mutex mu;
    std::condition_variable cv;
    int seen = 0;
    for (const auto& p : patterns) {
        store->addObserver(p, [&](std::string_view key, std::string_view value) {
            std::lock_guard<std::mutex> lock(mu);
            if (once && seen > 0) return;
            printLine(std::string(key), std::string(value));
            fflush(stdout);
            ++seen;
            cv.notify_all();
        });
    }
    if (!store->startWatching()) {
        fprintf(stderr, "thimsy-prop: can't watch the store (inotify)\n");
        return 1;
    }
    // Ready: a script can start the writer after this line on stderr.
    fprintf(stderr, "thimsy-prop: watching\n");
    std::unique_lock<std::mutex> lock(mu);
    auto done = [&] { return once && seen > 0; };
    if (timeoutMs >= 0) {
        cv.wait_for(lock, std::chrono::milliseconds(timeoutMs), done);
    } else {
        cv.wait(lock, done);
    }
    const int result = seen > 0 ? 0 : 1;
    lock.unlock();
    store->stopWatching();
    return result;
}

// ---- boot --------------------------------------------------------------------------------------

struct Source {
    std::string name;  // for messages
    std::vector<std::pair<std::string, std::string>> props;
};

std::string sanitizeKeyPart(const std::string& s) {
    std::string out;
    for (char c : s) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                        c == '_' || c == '-';
        out += ok ? c : '_';
    }
    return out;
}

bool scalarText(const json::Value& v, std::string* out) {
    switch (v.type()) {
        case json::Value::Type::String: *out = v.asString(); return true;
        case json::Value::Type::Bool: *out = v.asBool() ? "true" : "false"; return true;
        case json::Value::Type::Number: *out = json::write(v); return true;
        default: return false;
    }
}

void addUnique(Source* src, const std::string& key, const std::string& value) {
    if (value.empty()) return;
    for (const auto& kv : src->props) {
        if (kv.first == key) return;  // within one source, the first (most explicit) wins
    }
    src->props.emplace_back(key, value);
}

// The most boot reads of install.json; the installer writes three short keys.
constexpr size_t kMaxInstallFileBytes = 64u << 10;

bool parseJsonObject(const std::string& path, const std::string& text, json::Value* out, int* warnings) {
    std::string err;
    if (!json::parse(text, out, &err)) {
        fprintf(stderr, "thimsy-prop boot: %s: %s\n", path.c_str(), err.c_str());
        ++*warnings;
        return false;
    }
    if (!out->isObject()) {
        fprintf(stderr, "thimsy-prop boot: %s: not a JSON object\n", path.c_str());
        ++*warnings;
        return false;
    }
    return true;
}

// The image's own file.
bool loadJson(const std::string& path, json::Value* out, bool* missing, int* warnings) {
    std::string text;
    if (!thimsy::readFile(path, &text)) {
        *missing = true;
        return false;
    }
    return parseJsonObject(path, text, out, warnings);
}

// install.json is in nano's folder on the data partition, and Nano starts only after this program
// ends: a FIFO under its name would hold the boot for good, and a file too big for the memory would
// end this program before it wrote any ro.* key. Either is left out with a warning; no file is normal.
bool loadInstallJson(const std::string& path, json::Value* out, int* warnings) {
    std::string text;
    if (!thimsy::readRegularFile(path, &text, kMaxInstallFileBytes)) {
        if (errno != ENOENT) {
            const int e = errno;
            fprintf(stderr, "thimsy-prop boot: %s: ignored: %s\n", path.c_str(), strerror(e));
            ++*warnings;
        }
        return false;
    }
    return parseJsonObject(path, text, out, warnings);
}

// device.json: explicit "props" (ro.* only), then the Android match keys from "product" (I24),
// then ro.thimsy.device.<name> for top-level scalars, ro.thimsy.device.panel.<name> and
// ro.thimsy.device.audio.<name> (the card D20sound waits for), then the keys derived from the
// fan, leds, touch, sensors, slide, pad and panels blocks.
Source deviceSource(const json::Value& d, const std::string& path, int* warnings) {
    Source src;
    src.name = path;
    for (const auto& m : d["props"].members()) {
        std::string v;
        if (m.key.compare(0, 3, "ro.") != 0 || !thimsy::isValidKey(m.key) || !scalarText(m.value, &v)) {
            fprintf(stderr, "thimsy-prop boot: %s: props.%s ignored (only ro.* keys with scalar values)\n",
                    path.c_str(), m.key.c_str());
            ++*warnings;
            continue;
        }
        addUnique(&src, m.key, v);
    }
    const json::Value& product = d["product"];
    auto productField = [&](const char* name, const char* fallback) {
        std::string v;
        if (scalarText(product[name], &v) && !v.empty()) return v;
        if (fallback && scalarText(d[fallback], &v)) return v;
        return std::string();
    };
    const std::string manufacturer = productField("manufacturer", nullptr);
    const std::string model = productField("model", "model");
    const std::string brand = productField("brand", nullptr);
    const std::string device = productField("device", "id");
    const std::string name = productField("name", "id");
    const std::string platform = productField("platform", "family");
    for (const char* part : {"", "vendor.", "odm."}) {
        const std::string p = std::string("ro.product.") + part;
        addUnique(&src, p + "manufacturer", manufacturer);
        addUnique(&src, p + "model", model);
        addUnique(&src, p + "brand", brand);
        addUnique(&src, p + "device", device);
        addUnique(&src, p + "name", name);
    }
    addUnique(&src, "ro.board.platform", platform);
    // The keys the init scripts (lib.sh's thimsy_family, S03modules), thimsy-session and Nano's
    // control keys read: the family, and "modules" (the out-of-tree modules S03modules loads) as one
    // space-separated value.
    std::string family;
    if (scalarText(d["family"], &family)) addUnique(&src, "ro.thimsy.family", family);
    const json::Value& modules = d["modules"];
    if (!modules.isNull() && !modules.isArray()) {
        fprintf(stderr, "thimsy-prop boot: %s: modules ignored (not an array)\n", path.c_str());
        ++*warnings;
    }
    std::string mods;
    for (const json::Value& m : modules.elements()) {
        const std::string n = m.isString() ? m.asString() : std::string();
        if (n.empty() || sanitizeKeyPart(n) != n) {
            fprintf(stderr, "thimsy-prop boot: %s: a module name is ignored (not [A-Za-z0-9_-]+)\n", path.c_str());
            ++*warnings;
            continue;
        }
        mods += (mods.empty() ? "" : " ") + n;
    }
    addUnique(&src, "ro.thimsy.modules", mods);
    for (const auto& m : d.members()) {
        std::string v;
        if (scalarText(m.value, &v)) addUnique(&src, "ro.thimsy.device." + sanitizeKeyPart(m.key), v);
    }
    // touch: the calibration flags (swap_xy, invert_x, invert_y) Nano's mounting of the touchscreen
    // reads, W40-C10 (nano/platform/linux/InputPolicy.h).
    for (const char* section : {"panel", "audio", "touch"}) {
        for (const auto& m : d[section].members()) {
            std::string v;
            if (scalarText(m.value, &v))
                addUnique(&src, std::string("ro.thimsy.device.") + section + "." + sanitizeKeyPart(m.key), v);
        }
    }
    // The device keys Nano's capability rules read (docs/linux/IMPLEMENTATION.md B.9 "Device keys",
    // CU-REG-NANO-16): derived from the blocks, since none of them is a top-level scalar. A block
    // that is absent writes nothing, which reads as false.
    if (d["fan"].isObject()) addUnique(&src, "ro.thimsy.device.fan", "1");  // not the importer's "fans"
    // leds: the RGB block thimsy-session's Leds module drives (RGB-LED, CU-RGB-LED-2), not the
    // importer's list of plain LED nodes nor a block whose control facts are still pending.
    const json::Value& leds = d["leds"];
    if (leds.isObject() && leds["backend"].asString() != "pending" && leds["zones"].size() > 0)
        addUnique(&src, "ro.thimsy.device.leds", "1");
    if (d["touch"]["present"].asBool()) addUnique(&src, "ro.thimsy.device.touch", "1");
    if (!d["sensors"]["accel"].isNull()) addUnique(&src, "ro.thimsy.device.accelerometer", "1");
    if (d["slide"].isObject()) addUnique(&src, "ro.thimsy.device.slide", "1");
    // The function button's printed name, and that no Back button goes with it: Nano names it in its
    // prompts, and holding it is then the way Home (NanoDeviceKeys.cpp fromDeviceProps), as thimsy-padd
    // decides from the same block.
    const json::Value& hotkey = d["pad"]["hotkey"];
    if (hotkey["button"].isString()) {
        const json::Value& label = d["pad"]["labels"][hotkey["button"].asString()];
        if (label.isString()) addUnique(&src, "ro.thimsy.device.function_label", label.asString());
        if (hotkey["back"].isNull()) addUnique(&src, "ro.thimsy.device.function_only", "1");
    }
    // The names printed on the handheld's buttons, a key each: the button map names them so
    // (nanoseam::builtInButtonLabel, nano/platform/linux/ButtonMapPaths.cpp).
    for (const auto& l : d["pad"]["labels"].members())
        if (l.value.isString())
            addUnique(&src, "ro.thimsy.device.button_label." + sanitizeKeyPart(l.key), l.value.asString());
    // How its four letters lie ("nintendo", "xbox", "saturn": the RG ARC's six): the button map shows the RG ARC's
    // as games get them (nano/platform/linux/ButtonMapPaths.cpp, CU-ARCD-LABELS-3).
    const json::Value& faces = d["pad"]["face_layout"];
    if (faces.isString()) addUnique(&src, "ro.thimsy.device.face_layout", faces.asString());
    // "0" where the handheld's own buttons have no L3 or no R3: Nano offers only Start + Select as the hotkey combo then
    // (NanoDeviceKeys.cpp fromDeviceProps, CU-COMBO-DEFAULT-2), as thimsy-padd decides from the same rows. A
    // pad block with no buttons writes nothing.
    const json::Value& padButtons = d["pad"]["buttons"];
    if (padButtons.isArray() && padButtons.size() > 0) {
        bool l3 = false, r3 = false;
        for (const auto& b : padButtons.elements()) {
            l3 = l3 || b["to"].asString() == "BTN_THUMBL";
            r3 = r3 || b["to"].asString() == "BTN_THUMBR";
        }
        addUnique(&src, "ro.thimsy.device.stick_clicks", l3 && r3 ? "1" : "0");
    }
    // How many analog sticks the handheld has, "0" too: a launch tells the program (THIMSY_PAD_STICKS,
    // nano/platform/linux/Launcher.h), so ScummVM's D-pad moves its pointer where there is none. A pad
    // block that does not say (pad.sticks left out) writes nothing: not known.
    const json::Value& sticks = d["pad"]["sticks"];
    if (sticks.isArray()) addUnique(&src, "ro.thimsy.device.sticks", std::to_string(sticks.size()));
    // And which: "left,right", "left", "right" or "none" (nano/NanoDpadAxis.h's parseSticks): the D-pad can stand
    // in for the one that is missing, and Nano offers it by this (CU-DPAD-AXIS). A stick with no name says nothing.
    if (sticks.isArray()) {
        bool left = false, right = false, named = true;
        for (const json::Value& s : sticks.elements()) {
            const std::string name = s["name"].asString();
            left = left || name == "left";
            right = right || name == "right";
            named = named && (name == "left" || name == "right");
        }
        if (named) {
            addUnique(&src, "ro.thimsy.device.stick_names",
                      left ? (right ? "left,right" : "left") : right ? "right" : "none");
        }
    }
    const json::Value& panelCount = d["panels"]["count"];
    if (panelCount.isInt() && panelCount.asInt() >= 1)
        addUnique(&src, "ro.thimsy.device.panels", std::to_string(panelCount.asInt()));
    // DUAL-PANEL (CU-DUAL-PANEL-1): which panel is Nano's main one, and a panel mounted turned, by the
    // display controller's video port (the CRTC's index), as nano-144's primary_display and
    // persist.gsf.rot.<port> name them on Android.
    const json::Value& panelMain = d["panels"]["main"];
    if (panelMain.isInt() && panelMain.asInt() >= 0 && panelMain.asInt() <= 3)
        addUnique(&src, "ro.thimsy.device.panels.main", std::to_string(panelMain.asInt()));
    for (const auto& m : d["panels"]["mount_rotation"].members()) {
        const std::string port = sanitizeKeyPart(m.key);
        if (port.size() == 1 && port[0] >= '0' && port[0] <= '3' && m.value.isInt())
            addUnique(&src, "ro.thimsy.device.panels.mount_rotation." + port, std::to_string(m.value.asInt()));
    }
    // DUAL-PANEL-b2 (CU-DUAL-PANEL-6): each panel's backlight, by video port, as a name under
    // /sys/class/backlight (the Control Center's brightness sliders; nano-144's
    // persist.gammaos.nano.cc.bl_bottom and bl_top). A name that could leave that folder is skipped.
    for (const auto& b : d["panels"]["backlight"].members()) {
        const std::string port = sanitizeKeyPart(b.key);
        if (port.size() != 1 || port[0] < '0' || port[0] > '3' || !b.value.isString()) continue;
        const std::string name = b.value.asString();
        bool ok = !name.empty() && name.size() <= 64 && name[0] != '.';
        for (char c : name)
            ok = ok && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                        c == '_' || c == '-' || c == '.' || c == ':');
        if (ok) addUnique(&src, "ro.thimsy.device.panels.backlight." + port, name);
    }
    // DUAL-PANEL-b3 (CU-DUAL-PANEL-7): each panel's touch screen, by video port, as its evdev name (the
    // Control Center's touches; nano-144's persist.gammaos.nano.cc.touchdev and cc.topdev). Printable
    // ASCII, not starting with a space, and short enough for a key's value.
    for (const auto& t : d["panels"]["touch"].members()) {
        const std::string port = sanitizeKeyPart(t.key);
        if (port.size() != 1 || port[0] < '0' || port[0] > '3' || !t.value.isString()) continue;
        const std::string name = t.value.asString();
        bool ok = !name.empty() && name.size() <= 79 && name[0] != ' ';
        for (char c : name) ok = ok && c >= ' ' && c <= '~';
        if (ok) addUnique(&src, "ro.thimsy.device.panels.touch." + port, name);
    }
    return src;
}

// ---- the running system: ro.thimsy.kernel and ro.thimsy.serial (S-16, S-12; CU-REG-BUILD) --------

// U-Boot's crc32_no_comp (lib/crc32.c): zlib's CRC-32 without the inversion before and after.
uint32_t crc32NoComp(uint32_t crc, const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        crc ^= p[i];
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc;
}

// The serial U-Boot makes from a Rockchip CPU id (arch/arm/mach-rockchip/misc.c,
// rockchip_cpuid_set(), the same mix as the vendor kernel's rockchip-cpuinfo.c): the odd bytes and
// the even bytes of the first 16, a CRC of each, 16 lower-case hex digits. So a unit whose U-Boot
// did not put serial-number in the device tree gets the serial a U-Boot that did would have given
// (guess: read from memory of U-Boot's source; Phase 0 check in TODO.md, CU-REG-BUILD).
std::string serialFromCpuid(const uint8_t* cpuid, size_t n) {
    if (n < 16) return std::string();
    uint8_t low[8];
    uint8_t high[8];
    for (int i = 0; i < 8; ++i) {
        low[i] = cpuid[1 + (i << 1)];
        high[i] = cpuid[i << 1];
    }
    uint64_t serial = crc32NoComp(0, low, sizeof low);
    serial |= static_cast<uint64_t>(crc32NoComp(static_cast<uint32_t>(serial), high, sizeof high)) << 32;
    char text[17];
    snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(serial));
    return text;
}

// Where a Rockchip OTP or eFuse keeps the CPU id, by the nvmem device's compatible (guesses from
// mainline's device trees: rk356x-base.dtsi's cpu-id cell at 0x0a, rk3399's and rk3588's at 0x07;
// Phase 0 check in TODO.md, CU-REG-BUILD).
struct CpuidCell {
    const char* compatible;
    off_t offset;
    size_t length;
};
constexpr CpuidCell kCpuidCells[] = {
    {"rockchip,rk3568-otp", 0x0a, 16},
    {"rockchip,rk3588-otp", 0x07, 16},
    {"rockchip,rk3399-efuse", 0x07, 16},
    {"rockchip,rk3328-efuse", 0x07, 16},
};

// A serial read from the device tree, kept to [A-Za-z0-9._-] (the property is NUL-terminated and
// may carry padding); "" when nothing printable is left.
std::string cleanSerial(const std::string& raw) {
    std::string out;
    for (char c : raw) {
        if (c == '\0') break;
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                        c == '_' || c == '-';
        if (ok) out += c;
    }
    if (out.size() > thimsy::kMaxValueLength) out.resize(thimsy::kMaxValueLength);
    return out;
}

// The unit's serial: the device tree's serial-number (U-Boot writes it on Rockchip), else the CPU id
// in a Rockchip OTP or eFuse through nvmem, mixed as U-Boot mixes it; "" when neither is there (the
// QEMU disk). The one serial every reader uses (DEVINFO's System Information, PCFG-A's device
// identity).
std::string unitSerial(const std::string& dtPath, const std::string& nvmemDir) {
    std::string raw;
    if (thimsy::readFile(dtPath, &raw)) {
        const std::string s = cleanSerial(raw);
        if (!s.empty()) return s;
    }
    DIR* d = opendir(nvmemDir.c_str());
    if (!d) return std::string();
    std::vector<std::string> names;
    while (struct dirent* e = readdir(d)) {
        if (e->d_name[0] != '.') names.emplace_back(e->d_name);
    }
    closedir(d);
    std::sort(names.begin(), names.end());
    for (const std::string& name : names) {
        const std::string dev = nvmemDir + "/" + name;
        std::string compat;
        if (!thimsy::readFile(dev + "/of_node/compatible", &compat)) continue;
        for (const CpuidCell& cell : kCpuidCells) {
            // compatible is a list of NUL-terminated strings.
            bool match = false;
            for (size_t at = 0; at < compat.size();) {
                size_t end = compat.find('\0', at);
                if (end == std::string::npos) end = compat.size();
                if (compat.compare(at, end - at, cell.compatible) == 0) match = true;
                at = end + 1;
            }
            if (!match) continue;
            uint8_t id[16];
            if (cell.length > sizeof id) continue;
            const int fd = open((dev + "/nvmem").c_str(), O_RDONLY | O_CLOEXEC);
            if (fd < 0) continue;
            const ssize_t n = pread(fd, id, cell.length, cell.offset);
            close(fd);
            if (n != static_cast<ssize_t>(cell.length)) continue;
            bool blank = true;
            for (size_t i = 0; i < cell.length; ++i) blank = blank && (id[i] == 0 || id[i] == 0xff);
            if (blank) continue;  // an unprogrammed fuse block
            return serialFromCpuid(id, cell.length);
        }
    }
    return std::string();
}

// What boot reads from the running system, after build.props and before device.json (so a
// device.json "props" entry cannot stand in for them): ro.thimsy.kernel, uname's release (S-16's
// About line), and ro.thimsy.serial. A missing serial is no warning: the QEMU disk has none.
Source runtimeSource(const std::string& dtPath, const std::string& nvmemDir) {
    Source src;
    src.name = "the running system";
    struct utsname u;
    if (uname(&u) == 0) addUnique(&src, "ro.thimsy.kernel", std::string(u.release));
    addUnique(&src, "ro.thimsy.serial", unitSerial(dtPath, nvmemDir));
    return src;
}

// install.json is on a user-writable card partition: it may only add ro.thimsy.install.*.
Source installSource(const json::Value& d, const std::string& path) {
    Source src;
    src.name = path;
    for (const auto& m : d.members()) {
        std::string v;
        if (scalarText(m.value, &v)) addUnique(&src, "ro.thimsy.install." + sanitizeKeyPart(m.key), v);
    }
    return src;
}

// A key=value file: build.props (prefix "ro.") or the image's defaults for settings (prefix
// "persist."). '#' comments and blank lines are ignored; any other line that is not a key=value line
// with a key under prefix is a warning (what names the expected line in it, "an ro.*").
Source propsSource(const std::string& text, const std::string& path, const char* prefix, const char* what,
                   int* warnings) {
    Source src;
    src.name = path;
    size_t pos = 0;
    int lineNo = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        ++lineNo;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t b = line.find_first_not_of(" \t");
        if (b == std::string::npos || line[b] == '#') continue;
        const size_t eq = line.find('=');
        std::string key = eq == std::string::npos ? "" : line.substr(b, eq - b);
        while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.pop_back();
        if (key.compare(0, strlen(prefix), prefix) != 0 || !thimsy::isValidKey(key)) {
            fprintf(stderr, "thimsy-prop boot: %s:%d: \"%s\" ignored (not %s key=value line)\n", path.c_str(),
                    lineNo, line.c_str(), what);
            ++*warnings;
            continue;
        }
        // As Android's build.prop loader: whitespace around the value is not part of it.
        std::string value = line.substr(eq + 1);
        const size_t vb = value.find_first_not_of(" \t");
        value = vb == std::string::npos ? "" : value.substr(vb);
        while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.pop_back();
        addUnique(&src, key, value);
    }
    return src;
}

// The image's defaults for settings (OA-35; S02props passes thimsy-data's copy of
// mods/nano-theme.props, the theme settings Android's build.prop gets): every persist.* key that
// persist.props has no value for is stored there, as a choice made in Settings is; a stored value is
// never changed, so a later choice sticks and a default changed by a later release reaches new
// installs only. A line that is not a persist.* key=value line, or a value the store refuses, is a
// warning. Returns false when the store could not be written.
bool seedDefaults(ConfigStore* store, const std::string& path, int* warnings) {
    std::string text;
    if (!thimsy::readFile(path, &text)) {
        fprintf(stderr, "thimsy-prop boot: %s: missing\n", path.c_str());
        ++*warnings;
        return true;
    }
    const Source src = propsSource(text, path, "persist.", "a persist.*", warnings);
    // trySetDefaults refuses the whole map for one bad value, so a bad value is dropped here, alone.
    std::map<std::string, std::string> defaults;
    for (const auto& kv : src.props) {
        ConfigStore::SetResult bad = ConfigStore::SetResult::Ok;
        if (kv.second.find('\0') != std::string::npos) bad = ConfigStore::SetResult::InvalidValue;
        else if (kv.second.size() > thimsy::kMaxValueLength) bad = ConfigStore::SetResult::ValueTooLong;
        if (bad != ConfigStore::SetResult::Ok) {
            fprintf(stderr, "thimsy-prop boot: %s: %s ignored: %s\n", path.c_str(), kv.first.c_str(),
                    thimsy::toString(bad));
            ++*warnings;
            continue;
        }
        defaults.emplace(kv.first, kv.second);
    }
    const auto r = store->trySetDefaults(defaults);
    if (r == ConfigStore::SetResult::Ok) return true;
    fprintf(stderr, "thimsy-prop boot: %s: the defaults were not stored: %s\n", path.c_str(), thimsy::toString(r));
    ++*warnings;
    return r != ConfigStore::SetResult::IoError;
}

const char* envOr(const char* name, const char* def) {
    const char* v = getenv(name);
    return v && *v ? v : def;
}

int cmdBoot(int argc, char** argv) {
    std::string devicePath = envOr("THIMSY_DEVICE_JSON", "/usr/share/thimsy/device.json");
    std::string buildPath = envOr("THIMSY_BUILD_PROPS", "/usr/share/thimsy/build.props");
    // The card's thimsy/ folder on the data partition, which S00base has mounted at /storage before
    // S02props runs (G2e-14, linux/docs/init.md); S02props passes all three paths itself, and
    // --defaults (OA-35).
    std::string installPath = envOr("THIMSY_INSTALL_JSON", "/storage/thimsy/install.json");
    std::string defaultsPath;  // no defaults unless given
    const std::string serialDt = envOr("THIMSY_SERIAL_DT", "/proc/device-tree/serial-number");
    const std::string nvmemDir = envOr("THIMSY_NVMEM_DIR", "/sys/bus/nvmem/devices");
    for (int i = 0; i < argc; ++i) {
        if (i + 1 >= argc) return usage();
        if (strcmp(argv[i], "--device") == 0) devicePath = argv[++i];
        else if (strcmp(argv[i], "--install") == 0) installPath = argv[++i];
        else if (strcmp(argv[i], "--build") == 0) buildPath = argv[++i];
        else if (strcmp(argv[i], "--defaults") == 0) defaultsPath = argv[++i];
        else return usage();
    }
    auto store = openStore();
    if (!store) return 1;
    int warnings = 0;
    // The defaults are seeded whenever the store opens, as S02props' old loop did after a failed
    // boot: also when ro.* was already sealed this boot or can't be sealed (W8-DEFAULTS-10).
    if (store->readOnlySealed()) {
        fprintf(stderr, "thimsy-prop boot: ro.* is already sealed for this boot\n");
        if (!defaultsPath.empty()) seedDefaults(store.get(), defaultsPath, &warnings);
        return 1;
    }
    std::vector<Source> sources;  // in precedence order: an earlier source's key wins

    std::string text;
    if (thimsy::readFile(buildPath, &text)) {
        sources.push_back(propsSource(text, buildPath, "ro.", "an ro.*", &warnings));
    } else {
        fprintf(stderr, "thimsy-prop boot: %s: missing\n", buildPath.c_str());
        ++warnings;
    }
    sources.push_back(runtimeSource(serialDt, nvmemDir));
    json::Value doc;
    bool missing = false;
    if (loadJson(devicePath, &doc, &missing, &warnings)) {
        sources.push_back(deviceSource(doc, devicePath, &warnings));
    } else if (missing) {
        fprintf(stderr, "thimsy-prop boot: %s: missing\n", devicePath.c_str());
        ++warnings;
    }
    doc = json::Value();
    if (loadInstallJson(installPath, &doc, &warnings)) {
        sources.push_back(installSource(doc, installPath));
    }  // a missing install.json is normal: an image written by another tool has none

    std::vector<std::pair<std::string, std::string>> merged;
    std::vector<std::string> origin;
    for (const Source& src : sources) {
        for (const auto& kv : src.props) {
            size_t i = 0;
            while (i < merged.size() && merged[i].first != kv.first) ++i;
            if (i < merged.size()) {
                if (merged[i].second != kv.second) {
                    fprintf(stderr, "thimsy-prop boot: %s from %s ignored: already set by %s\n",
                            kv.first.c_str(), src.name.c_str(), origin[i].c_str());
                    ++warnings;
                }
                continue;
            }
            merged.push_back(kv);
            origin.push_back(src.name);
        }
    }
    bool failed = false;
    for (const auto& kv : merged) {
        const auto r = store->trySet(kv.first, kv.second);
        if (r == ConfigStore::SetResult::Ok) continue;
        fprintf(stderr, "thimsy-prop boot: %s: %s\n", kv.first.c_str(), thimsy::toString(r));
        if (r == ConfigStore::SetResult::IoError) failed = true;
        ++warnings;
    }
    const bool sealed = store->sealReadOnly();
    if (!sealed) fprintf(stderr, "thimsy-prop boot: can't seal ro.*\n");
    if (!defaultsPath.empty() && !seedDefaults(store.get(), defaultsPath, &warnings)) failed = true;
    if (failed || !sealed) return 1;
    return warnings ? 2 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    const std::string cmd = argv[1];
    if (cmd == "get") return cmdGet(argc - 2, argv + 2);
    if (cmd == "set") return cmdSet(argc - 2, argv + 2);
    if (cmd == "list") return cmdList(argc - 2, argv + 2);
    if (cmd == "watch") return cmdWatch(argc - 2, argv + 2);
    if (cmd == "boot") return cmdBoot(argc - 2, argv + 2);
    if (cmd == "-h" || cmd == "--help" || cmd == "help") {
        fputs(kUsage, stdout);
        return 0;
    }
    return usage();
}
