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

// Each reader follows its emulator's source at the version Thimsy ships; the file:line references
// are in button_map_overlay_plan.md §3.

#define LOG_TAG "GammaOSNano"

#include "NanoButtonMapReaders.h"
#include "NanoDigest.h"   // MD5 on EVP (OpenSSL 3 deprecates MD5_*)

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>
#include <log/log.h>
#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <map>
#include <set>

#include "NanoAppFiles.h"
#include "NanoButtonLabels.h"
#include "NanoButtonMapArcade.h"
#include "NanoBiosUtil.h"
#include "NanoJson.h"

namespace android {
namespace bmap {

namespace {

constexpr size_t kMaxLines = 20000;   // per config file: more is not an emulator's file
// The map is built on the menu's thread, from files that may be 16 MB (an app's library beside its
// settings): what a row or a file may add up to is bounded too, far above anything an emulator writes.
constexpr size_t kMaxRowInputs = 64;       // inputs of one row
constexpr size_t kMaxRowChords = 16;       // combinations of one row, and of one hotkey list
constexpr size_t kMaxChordInputs = 8;      // inputs held together
constexpr size_t kMaxJsonValues = 100000;  // values of a JSON settings file

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) a++;
    while (b > a && isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

std::vector<std::string> split(const std::string& s, char sep, size_t maxParts = 4096) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i <= s.size() && out.size() < maxParts) {
        size_t e = s.find(sep, i);
        if (e == std::string::npos) e = s.size();
        out.push_back(s.substr(i, e - i));
        i = e + 1;
    }
    return out;
}

bool parseInt(const std::string& s, int* out) {
    const std::string t = trim(s);
    if (t.empty() || t.size() > 11) return false;
    char* end = nullptr;
    const long v = strtol(t.c_str(), &end, 10);
    if (!end || *end != '\0' || v < -2147483647L || v > 2147483647L) return false;
    *out = (int)v;
    return true;
}

// Device paths as root reads them: shared storage and a card at their raw folders (NanoMenu's
// rawStoragePath), /data/user/0 as /data/data. Any other /storage path gives "" (nothing read).
std::string rawPath(const std::string& p) {
    static const std::pair<const char*, const char*> kMap[] = {
        {"/storage/emulated/0", "/data/media/0"}, {"/sdcard", "/data/media/0"},
        {"/storage/self/primary", "/data/media/0"}, {"/data/user/0", "/data/data"}};
    for (const auto& m : kMap) {
        const size_t n = strlen(m.first);
        if (p.compare(0, n, m.first) == 0 && (p.size() == n || p[n] == '/')) return m.second + p.substr(n);
    }
    static const std::string kStorage = "/storage/";
    if (p.compare(0, kStorage.size(), kStorage) != 0) return p;
    // A card's volume: vold names it by the filesystem's serial or UUID ("1234-ABCD"), or by the
    // volume's id ("public:179,1") when it has none.
    const size_t end = std::min(p.find('/', kStorage.size()), p.size());
    const std::string vol = p.substr(kStorage.size(), end - kStorage.size());
    const bool card = !vol.empty() && vol.size() <= 64 && vol != "emulated" && vol != "self"
                      && std::all_of(vol.begin(), vol.end(), [](char c) {
                             return isalnum((unsigned char)c) || c == '-' || c == ':' || c == ',';
                         });
    return card ? "/mnt/media_rw/" + p.substr(kStorage.size()) : std::string();
}

// rawPath under the test root; "" (which no read accepts) for a path rawPath refuses. With plain
// paths (Linux) the path itself, absolute only.
std::string fullPath(const ReaderEnv& env, const std::string& p) {
    if (env.paths.plainPaths) return p.empty() || p[0] != '/' ? std::string() : env.root + p;
    const std::string raw = rawPath(p);
    return raw.empty() ? std::string() : env.root + raw;
}

std::string dirOf(const std::string& p) {
    const size_t s = p.find_last_of('/');
    return s == std::string::npos ? std::string() : p.substr(0, s);
}

std::string baseOf(const std::string& p) { return p.substr(p.find_last_of('/') + 1); }

std::string stemOf(const std::string& p) {
    std::string b = baseOf(p);
    const size_t dot = b.find_last_of('.');
    if (dot != std::string::npos && dot > 0) b.resize(dot);
    return b;
}

// Directory names a file may be looked up under: an app could name a file "../x".
bool safeName(const std::string& n) {
    return !n.empty() && n != "." && n != ".." && n.find('/') == std::string::npos && n.size() < 256;
}

// Bytes [off, off+n) of a large file (a disc image), no link followed at the leaf.
bool readAt(const ReaderEnv& env, const std::string& devicePath, uint64_t off, size_t n, std::string* out) {
    const std::string full = fullPath(env, devicePath);
    if (!nanobios::safePath(full)) return false;
    const int fd = open(full.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && off + n <= (uint64_t)st.st_size;
    if (ok) {
        out->resize(n);
        size_t got = 0;
        while (got < n) {
            const ssize_t r = pread(fd, &(*out)[got], n - got, (off_t)(off + got));
            if (r <= 0) break;
            got += (size_t)r;
        }
        ok = got == n;
    }
    close(fd);
    return ok;
}

// A small whole file of the player's (an .m3u playlist), up to maxBytes, no link followed at the leaf.
bool readSmallFile(const ReaderEnv& env, const std::string& devicePath, size_t maxBytes, std::string* out) {
    const std::string full = fullPath(env, devicePath);
    if (!nanobios::safePath(full)) return false;
    struct stat st;
    if (lstat(full.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || (uint64_t)st.st_size > maxBytes) return false;
    return st.st_size == 0 ? (out->clear(), true) : readAt(env, devicePath, 0, (size_t)st.st_size, out);
}

// ---- SharedPreferences XML ----

struct Prefs {
    std::map<std::string, std::string> values;               // int, long, boolean, string, float
    std::map<std::string, std::vector<std::string>> sets;    // <set>
    bool has(const std::string& k) const { return values.count(k) || sets.count(k); }
    std::string get(const std::string& k, const std::string& def = std::string()) const {
        auto it = values.find(k);
        return it == values.end() ? def : it->second;
    }
    int getInt(const std::string& k, int def) const {
        int v;
        return parseInt(get(k), &v) ? v : def;
    }
};

std::string xmlDecode(const std::string& v) {
    static const std::pair<const char*, char> kEnt[] = {
        {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}, {"&amp;", '&'}};
    std::string out;
    out.reserve(v.size());
    for (size_t i = 0; i < v.size();) {
        bool hit = false;
        if (v[i] == '&') {
            for (const auto& e : kEnt) {
                const size_t n = strlen(e.first);
                if (v.compare(i, n, e.first) == 0) { out += e.second; i += n; hit = true; break; }
            }
        }
        if (!hit) out += v[i++];
    }
    return out;
}

std::string xmlAttr(const std::string& tag, const char* name) {
    const std::string key = std::string(" ") + name + "=\"";
    const size_t a = tag.find(key);
    if (a == std::string::npos) return std::string();
    const size_t b = tag.find('"', a + key.size());
    if (b == std::string::npos) return std::string();
    return xmlDecode(tag.substr(a + key.size(), b - a - key.size()));
}

Prefs parsePrefs(const std::string& xml) {
    Prefs p;
    size_t i = 0;
    size_t count = 0;
    while ((i = xml.find('<', i)) != std::string::npos && count++ < 100000) {
        const size_t e = xml.find('>', i);
        if (e == std::string::npos) break;
        const std::string tag = xml.substr(i, e - i + 1);
        i = e + 1;
        if (tag.size() < 3 || tag[1] == '/' || tag[1] == '?') continue;
        const size_t sp = tag.find_first_of(" />", 1);
        const std::string type = tag.substr(1, sp - 1);
        const std::string name = xmlAttr(tag, "name");
        if (name.empty()) continue;
        if (type == "int" || type == "long" || type == "boolean" || type == "float") {
            p.values[name] = xmlAttr(tag, "value");
        } else if (type == "string") {
            if (tag.size() >= 2 && tag[tag.size() - 2] == '/') { p.values[name] = std::string(); continue; }
            const size_t close = xml.find("</string>", i);
            if (close == std::string::npos) break;
            p.values[name] = xmlDecode(xml.substr(i, close - i));
            i = close + 9;
        } else if (type == "set") {
            std::vector<std::string>& s = p.sets[name];
            if (tag.size() >= 2 && tag[tag.size() - 2] == '/') continue;
            const size_t close = xml.find("</set>", i);
            if (close == std::string::npos) break;
            const std::string body = xml.substr(i, close - i);
            size_t j = 0;
            while ((j = body.find("<string>", j)) != std::string::npos && s.size() < 256) {
                const size_t k = body.find("</string>", j);
                if (k == std::string::npos) break;
                s.push_back(xmlDecode(body.substr(j + 8, k - j - 8)));
                j = k + 9;
            }
            i = close + 6;
        }
    }
    return p;
}

// ---- RetroArch-style key = "value" ----

std::map<std::string, std::string> parseCfg(const std::string& text) {
    std::map<std::string, std::string> out;
    size_t n = 0;
    for (const std::string& raw : split(text, '\n', kMaxLines)) {
        if (++n > kMaxLines) break;
        const std::string line = trim(raw);
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = trim(line.substr(0, eq));
        std::string v = trim(line.substr(eq + 1));
        if (v.size() >= 2 && v.front() == '"') {
            const size_t q = v.find('"', 1);
            v = q == std::string::npos ? v.substr(1) : v.substr(1, q - 1);
        }
        if (!k.empty()) out[k] = v;
    }
    return out;
}

// ---- inputs ----

Input hatDir(const std::string& d) {
    if (d == "up") return Input::axis(aaxis::kHatY, -1);
    if (d == "down") return Input::axis(aaxis::kHatY, 1);
    if (d == "left") return Input::axis(aaxis::kHatX, -1);
    if (d == "right") return Input::axis(aaxis::kHatX, 1);
    return Input();
}

void addIn(std::vector<Input>* v, const Input& in) {
    if (in.none() || v->size() >= kMaxRowInputs) return;
    if (std::find(v->begin(), v->end(), in) == v->end()) v->push_back(in);
}

// A key an emulator also presses from the trigger axis itself (ARMSX2's sendTrigger, Joey64's
// PlayerInput.setTriggers): BUTTON_L2 with LTRIGGER and BRAKE, BUTTON_R2 with RTRIGGER and GAS, so a
// bind on 104 / 105 still reaches a pad whose triggers are axes only (gammapad's virtual pad).
std::vector<Input> withTriggerAxes(const Input& in) {
    std::vector<Input> out{in};
    if (in == Input::key(akey::kL2)) { out.push_back(Input::axis(aaxis::kLTrigger, 1)); out.push_back(Input::axis(aaxis::kBrake, 1)); }
    if (in == Input::key(akey::kR2)) { out.push_back(Input::axis(aaxis::kRTrigger, 1)); out.push_back(Input::axis(aaxis::kGas, 1)); }
    return out;
}

// A hotkey whose parts each have alternatives (a RetroPad button bound to a key and an axis, a key the
// emulator also takes from the trigger axis): one chord per pick. build() shows the ones the pad can
// press and joins them into the action's row.
void addHotkeyAlts(ReadResult* res, const std::string& action, const std::vector<std::vector<Input>>& parts,
                   bool hold = false) {
    std::vector<std::vector<Input>> chords{{}};
    for (const auto& alts : parts) {
        if (alts.empty()) return;
        std::vector<std::vector<Input>> next;
        for (const auto& c : chords)
            for (const auto& in : alts) {
                if (next.size() >= 16) break;   // bounded: alternatives are 1-3 per part
                next.push_back(c);
                next.back().push_back(in);
            }
        chords.swap(next);
    }
    for (const auto& c : chords) {
        EmuHotkey hk;
        hk.action = action;
        hk.chord = c;
        hk.hold = hold;
        res->hotkeys.push_back(hk);
    }
}

EmuBind* bindFor(std::vector<EmuBind>* binds, const std::string& id, const std::string& name = std::string()) {
    for (auto& b : *binds)
        if (b.id == id && b.name == name) return &b;
    binds->push_back(EmuBind());
    binds->back().id = id;
    binds->back().name = name;
    return &binds->back();
}

const char* const kDirs[4] = {"up", "down", "left", "right"};

void addAll(std::vector<Input>* v, const std::vector<Input>& ins) {
    for (const auto& in : ins) addIn(v, in);
}

// ---- Linux's input spaces (ReaderPaths: padKeys, padAbs, sdlPads; docs/linux/DECISIONS.md CU-BMAP) ----

// evdev codes (linux/input-event-codes.h), as numbers: drastic-nano and the host tests share this file.
constexpr int kAbsX = 0x00, kAbsY = 0x01, kAbsZ = 0x02, kAbsRx = 0x03, kAbsRy = 0x04, kAbsRz = 0x05;
constexpr int kAbsHat0X = 0x10, kAbsHat0Y = 0x11, kAbsHat3Y = 0x17;
constexpr int kBtnJoystick = 0x120;
constexpr int kBtnSouth = 0x130, kBtnEast = 0x131, kBtnNorth = 0x133, kBtnWest = 0x134, kBtnTl = 0x136,
              kBtnTr = 0x137, kBtnTl2 = 0x138, kBtnTr2 = 0x139, kBtnSelect = 0x13a, kBtnStart = 0x13b,
              kBtnMode = 0x13c, kBtnThumbl = 0x13d, kBtnThumbr = 0x13e;
constexpr int kBtnDpadUp = 0x220, kBtnDpadDown = 0x221, kBtnDpadLeft = 0x222, kBtnDpadRight = 0x223;

// The key RetroArch's udev driver and SDL's joystick call button n on the pad they read (padd's
// core/Mappings.h, which writes the same numbers into its RetroArch and SDL mappings): the pad's keys
// from BTN_JOYSTICK up, then those below it, each in code order. -1 when it has no such button.
int padButtonCode(const ReaderPaths& p, int n) {
    if (n < 0) return -1;
    std::vector<int> keys = p.padKeys;
    std::sort(keys.begin(), keys.end());
    int i = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int k : keys) {
            if ((k >= kBtnJoystick) != (pass == 0)) continue;
            if (i++ == n) return k;
        }
    return -1;
}

// Axis n: the pad's absolute axes in code order with the hats left out. -1 when it has no such axis.
int padAxisCode(const ReaderPaths& p, int n) {
    if (n < 0) return -1;
    std::vector<int> abs = p.padAbs;
    std::sort(abs.begin(), abs.end());
    int i = 0;
    for (int a : abs) {
        if (a >= kAbsHat0X && a <= kAbsHat3Y) continue;
        if (i++ == n) return a;
    }
    return -1;
}

// SDL's game controller elements, which the standalones and gptokeyb read on Linux.
enum class Sdl : uint8_t {
    A, B, X, Y, Back, Guide, Start, LStick, RStick, LShoulder, RShoulder, DUp, DDown, DLeft, DRight,
    LTrigger, RTrigger,
};

// What Thimsy Gamepad sends for an element, by padd's SDL mapping (core/Mappings.cpp: a is
// BTN_SOUTH, b BTN_EAST, x BTN_WEST, y BTN_NORTH; the d-pad is the hat; a trigger is ABS_Z / ABS_RZ
// where the pad has the axis, else BTN_TL2 / BTN_TR2). Alternatives first-best: a hotkey takes the first.
std::vector<Input> sdlInputs(Sdl e) {
    switch (e) {
        case Sdl::A: return {Input::evKey(kBtnSouth)};
        case Sdl::B: return {Input::evKey(kBtnEast)};
        case Sdl::X: return {Input::evKey(kBtnWest)};
        case Sdl::Y: return {Input::evKey(kBtnNorth)};
        case Sdl::Back: return {Input::evKey(kBtnSelect)};
        case Sdl::Guide: return {Input::evKey(kBtnMode)};
        case Sdl::Start: return {Input::evKey(kBtnStart)};
        case Sdl::LStick: return {Input::evKey(kBtnThumbl)};
        case Sdl::RStick: return {Input::evKey(kBtnThumbr)};
        case Sdl::LShoulder: return {Input::evKey(kBtnTl)};
        case Sdl::RShoulder: return {Input::evKey(kBtnTr)};
        case Sdl::DUp: return {Input::evAbs(kAbsHat0Y, -1), Input::evKey(kBtnDpadUp)};
        case Sdl::DDown: return {Input::evAbs(kAbsHat0Y, 1), Input::evKey(kBtnDpadDown)};
        case Sdl::DLeft: return {Input::evAbs(kAbsHat0X, -1), Input::evKey(kBtnDpadLeft)};
        case Sdl::DRight: return {Input::evAbs(kAbsHat0X, 1), Input::evKey(kBtnDpadRight)};
        case Sdl::LTrigger: return {Input::evAbs(kAbsZ, 1), Input::evKey(kBtnTl2)};
        case Sdl::RTrigger: return {Input::evAbs(kAbsRz, 1), Input::evKey(kBtnTr2)};
    }
    return {};
}

// SDL's stick axes (leftx, lefty, rightx, righty) as Thimsy Gamepad sends them.
Input sdlStick(bool right, bool vertical, int dir) {
    return Input::evAbs(right ? (vertical ? kAbsRy : kAbsRx) : (vertical ? kAbsY : kAbsX), dir);
}

}  // namespace

// ---- shared pieces ----

bool readAppFile(const ReaderEnv& env, const std::string& devicePath, std::string* out, size_t maxBytes) {
    const std::string full = fullPath(env, devicePath);
    if (!nanobios::safePath(full) || nanobios::appOwnerUid(full, env.root) == -2) return false;
    int dfd;
    if (nanobios::openDir(dirOf(full), &dfd, nullptr, std::string(), nullptr, env.root) != 0) return false;
    const int fd = openat(dfd, baseOf(full).c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    close(dfd);
    if (fd < 0) return false;
    struct stat st;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && (uint64_t)st.st_size <= maxBytes;
    if (ok) {
        out->resize((size_t)st.st_size);
        size_t got = 0;
        while (got < out->size()) {
            const ssize_t n = read(fd, &(*out)[got], out->size() - got);
            if (n <= 0) break;
            got += (size_t)n;
        }
        ok = got == out->size();
    }
    close(fd);
    return ok;
}

namespace {

// devicePath is a plain file (not a link, not a folder) that readAppFile could not read: larger than
// the limit, not readable, or in an app folder that is a link. Logged, so a map that shows none of the
// player's binds can be told from logcat (bmapsize56: Azahar's 1 MB SharedPreferences, read as no file,
// made its map "Not mapped in Azahar").
bool settingsUnread(const ReaderEnv& env, const std::string& devicePath) {
    const std::string full = devicePath.empty() ? std::string() : fullPath(env, devicePath);
    struct stat st;
    if (full.empty() || lstat(full.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
    ALOGW("buttonmap: %s could not be read (%lld bytes)", devicePath.c_str(), (long long)st.st_size);
    return true;
}

// The map when the emulator's settings file is there but unread: not known, and saying so. Never its
// defaults, a first-run table or "not mapped", which would be shown as the player's own.
ReadResult settingsUnreadResult(ReadResult res, const std::string& emulator) {
    res.source = Source::kUnknown;
    res.binds.clear();
    res.notMappedWhere.clear();
    res.notes.insert(res.notes.begin(), emulator + "'s settings file could not be read");
    return res;
}

// Where Move Emulator Files to microSD puts an emulator's folders: /storage/<card>/emulator_config/...,
// or the same on the card's own mount, /mnt/media_rw/<card>/emulator_config/... (GAMMAOS (Thimsy):
// Nano's links name that when the emulators can write there, sdcard_speed_findings.md).
bool cardEmulatorFolder(const std::string& p) {
    if (p.empty() || p[0] != '/' || !nanobios::safePath(p) || rawPath(p).empty()) return false;
    const std::vector<std::string> parts = split(p.substr(1), '/', 64);
    if (parts.size() < 4) return false;
    for (const auto& part : parts) if (part.empty() || part == "." || part == "..") return false;
    if (parts[0] == "mnt" && parts[1] == "media_rw") return cardEmulatorFolder("/storage" + p.substr(13));
    return parts[0] == "storage" && parts[1] != "emulated" && parts[1] != "self" && parts[2] == "emulator_config";
}

}  // namespace

std::string throughMoveLinks(const ReaderEnv& env, const std::string& devicePath) {
    // No Move Emulator Files on plain paths: the path is read as it is (readAppFile follows no link).
    if (env.paths.plainPaths) return devicePath;
    std::string p = devicePath;
    for (int hops = 0; hops < 4; hops++) {
        const std::string raw = rawPath(p);
        if (raw.empty() || !nanobios::safePath(raw)) return std::string();
        bool linked = false;
        // Each folder on the way, from the top; the file itself is never followed (readAppFile).
        for (size_t at = raw.find('/', 1); at != std::string::npos; at = raw.find('/', at + 1)) {
            const std::string dir = env.root + raw.substr(0, at);
            struct stat st;
            if (lstat(dir.c_str(), &st) != 0) return p;   // not there: the read finds nothing
            if (!S_ISLNK(st.st_mode)) continue;
            char buf[PATH_MAX];
            const ssize_t n = readlink(dir.c_str(), buf, sizeof(buf) - 1);
            if (n <= 0) return std::string();
            std::string target(buf, (size_t)n);
            while (target.size() > 1 && target.back() == '/') target.pop_back();
            if (!cardEmulatorFolder(target)) return std::string();
            p = target + raw.substr(at);
            linked = true;
            break;
        }
        if (!linked) return p;
    }
    return std::string();
}

bool readMovedAppFile(const ReaderEnv& env, const std::string& devicePath, std::string* out, size_t maxBytes) {
    const std::string p = throughMoveLinks(env, devicePath);
    return !p.empty() && readAppFile(env, p, out, maxBytes);
}

std::string cfgValue(const std::string& text, const std::string& key, bool* found) {
    const auto m = parseCfg(text);
    auto it = m.find(key);
    if (found) *found = it != m.end();
    return it == m.end() ? std::string() : it->second;
}

namespace {

// [section] -> key -> value. Keys are case-sensitive; a repeated key keeps the last.
using Ini = std::map<std::string, std::map<std::string, std::string>>;
Ini parseIni(const std::string& text) {
    Ini ini;
    std::string sec;
    ini[sec];
    size_t n = 0;
    for (const std::string& raw : split(text, '\n', kMaxLines)) {
        if (++n > kMaxLines) break;
        const std::string line = trim(raw);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line[0] == '[') {
            const size_t e = line.find(']');
            sec = e == std::string::npos ? line.substr(1) : line.substr(1, e - 1);
            ini[sec];
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        ini[sec][trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }
    return ini;
}

}  // namespace

std::string iniValue(const std::string& text, const std::string& section, const std::string& key, bool* found) {
    const Ini ini = parseIni(text);
    auto s = ini.find(section);
    if (s != ini.end()) {
        auto k = s->second.find(key);
        if (k != s->second.end()) {
            if (found) *found = true;
            return k->second;
        }
    }
    if (found) *found = false;
    return std::string();
}

bool iniHasSection(const std::string& text, const std::string& section) {
    const Ini ini = parseIni(text);
    return ini.count(section) > 0;
}

std::string pspDiscId(const ReaderEnv& env, const std::string& devicePath) {
    std::string head;
    if (!readAt(env, devicePath, 0, 40, &head)) return std::string();
    auto u32 = [](const std::string& b, size_t o) {
        return o + 4 <= b.size() ? (uint32_t)(uint8_t)b[o] | (uint32_t)(uint8_t)b[o + 1] << 8 |
                                       (uint32_t)(uint8_t)b[o + 2] << 16 | (uint32_t)(uint8_t)b[o + 3] << 24
                                 : 0u;
    };
    auto u16 = [](const std::string& b, size_t o) {
        return o + 2 <= b.size() ? (uint32_t)(uint8_t)b[o] | (uint32_t)(uint8_t)b[o + 1] << 8 : 0u;
    };
    auto clean = [](std::string id) {
        id.erase(std::remove(id.begin(), id.end(), '-'), id.end());
        for (char c : id) if (!isalnum((unsigned char)c)) return std::string();
        return id.size() >= 4 && id.size() <= 12 ? id : std::string();
    };
    if (head.compare(0, 4, std::string("\0PBP", 4)) == 0) {
        const uint32_t sfo = u32(head, 8), end = u32(head, 12);
        if (end <= sfo || end - sfo > 65536) return std::string();
        std::string s;
        if (!readAt(env, devicePath, sfo, end - sfo, &s) || s.compare(0, 4, std::string("\0PSF", 4)) != 0) return std::string();
        const uint32_t keys = u32(s, 8), data = u32(s, 12), count = u32(s, 16);
        for (uint32_t i = 0; i < count && i < 256; i++) {
            const size_t e = 20 + i * 16;
            if (e + 16 > s.size()) break;
            const size_t ko = keys + u16(s, e), dl = u32(s, e + 4), dof = data + u32(s, e + 12);
            if (ko >= s.size() || dof + dl > s.size()) break;
            if (strncmp(s.c_str() + ko, "DISC_ID", s.size() - ko) == 0)
                return clean(std::string(s.c_str() + dof, strnlen(s.c_str() + dof, dl)));
        }
        return std::string();
    }
    // ISO 9660: the root folder's UMD_DATA.BIN starts "ULUS-10041|".
    std::string pvd;
    if (!readAt(env, devicePath, 16 * 2048, 2048, &pvd) || pvd.compare(1, 5, "CD001") != 0) return std::string();
    const uint32_t lba = u32(pvd, 156 + 2), len = std::min<uint32_t>(u32(pvd, 156 + 10), 65536);
    std::string dir;
    if (!readAt(env, devicePath, (uint64_t)lba * 2048, len, &dir)) return std::string();
    for (size_t o = 0; o + 33 < dir.size();) {
        const uint8_t rl = (uint8_t)dir[o];
        if (rl == 0) { o = (o / 2048 + 1) * 2048; continue; }
        const uint8_t nl = (uint8_t)dir[o + 32];
        if (o + 33 + nl <= dir.size() && nl >= 12 && dir.compare(o + 33, 12, "UMD_DATA.BIN") == 0) {
            std::string id;
            if (!readAt(env, devicePath, (uint64_t)u32(dir, o + 2) * 2048, 10, &id)) return std::string();
            return clean(id);
        }
        o += rl;
    }
    return std::string();
}

// ============================================================================================
// RetroArch
// ============================================================================================

namespace {

constexpr const char* kRaCfg = "/storage/emulated/0/Android/data/com.retroarch.aarch64/files/retroarch.cfg";
constexpr const char* kRaCfgDir = "/storage/emulated/0/RetroArch/config";
constexpr const char* kRaAutoconfig = "/data/user/0/com.retroarch.aarch64/autoconfig";

// RetroPad ids in RetroArch's order (input_remap_ids), and the remap files' names for them.
const char* const kRaSlots[24] = {
    "b", "y", "select", "start", "up", "down", "left", "right", "a", "x", "l", "r", "l2", "r2", "l3", "r3",
    "l_x_plus", "l_x_minus", "l_y_plus", "l_y_minus", "r_x_plus", "r_x_minus", "r_y_plus", "r_y_minus"};
const char* const kRaRemapNames[24] = {
    "b", "y", "select", "start", "up", "down", "left", "right", "a", "x", "l", "r", "l2", "r2", "l3", "r3",
    "l_x+", "l_x-", "l_y+", "l_y-", "r_x+", "r_x-", "r_y+", "r_y-"};

Input raButton(const std::string& v) {
    if (v.empty() || v == "nul") return Input();
    if (v.size() > 2 && v[0] == 'h' && isdigit((unsigned char)v[1])) {
        size_t i = 1;
        while (i < v.size() && isdigit((unsigned char)v[i])) i++;
        if (v.substr(1, i - 1) != "0") return Input();
        return hatDir(v.substr(i));
    }
    int k;
    return parseInt(v, &k) && k > 0 && k < 1024 ? Input::key(k) : Input();
}

Input raAxis(const std::string& v) {
    if (v.size() < 2 || (v[0] != '+' && v[0] != '-')) return Input();
    int n;
    if (!parseInt(v.substr(1), &n)) return Input();
    static const int kAxes[10] = {aaxis::kX, aaxis::kY, aaxis::kZ, aaxis::kRZ, -1, -1,
                                  aaxis::kLTrigger, aaxis::kRTrigger, aaxis::kBrake, aaxis::kGas};
    if (n < 0 || n > 9 || kAxes[n] < 0) return Input();
    return Input::axis(kAxes[n], v[0] == '+' ? 1 : -1);
}

// A bind under the joypad driver in force: "android" binds Android key codes and axes (raButton,
// raAxis); udev (and sdl2) bind button and axis numbers of the pad they read, which only its key and
// axis list turns into codes (padButtonCode, padAxisCode), and hat 0's directions.
std::vector<Input> raButtonIn(const ReaderPaths& p, const std::string& driver, const std::string& v) {
    if (driver == "android") {
        const Input in = raButton(v);
        return in.none() ? std::vector<Input>() : std::vector<Input>{in};
    }
    if (v.empty() || v == "nul") return {};
    if (v.size() > 2 && v[0] == 'h' && isdigit((unsigned char)v[1])) {
        size_t i = 1;
        while (i < v.size() && isdigit((unsigned char)v[i])) i++;
        if (v.substr(1, i - 1) != "0") return {};
        const std::string d = v.substr(i);
        if (d == "up") return sdlInputs(Sdl::DUp);
        if (d == "down") return sdlInputs(Sdl::DDown);
        if (d == "left") return sdlInputs(Sdl::DLeft);
        if (d == "right") return sdlInputs(Sdl::DRight);
        return {};
    }
    int n;
    if (!parseInt(v, &n)) return {};
    const int code = padButtonCode(p, n);
    return code < 0 ? std::vector<Input>() : std::vector<Input>{Input::evKey(code)};
}

std::vector<Input> raAxisIn(const ReaderPaths& p, const std::string& driver, const std::string& v) {
    if (driver == "android") {
        const Input in = raAxis(v);
        return in.none() ? std::vector<Input>() : std::vector<Input>{in};
    }
    if (v.size() < 2 || (v[0] != '+' && v[0] != '-')) return {};
    int n;
    if (!parseInt(v.substr(1), &n)) return {};
    const int code = padAxisCode(p, n);
    return code < 0 ? std::vector<Input>() : std::vector<Input>{Input::evAbs(code, v[0] == '+' ? 1 : -1)};
}

// A folder or file as RetroArch's settings name it ("~/.config/retroarch/config" on Linux), where
// the reads find it (ReaderPaths::raRaw); as it is when unset.
std::string raRawOf(const ReaderEnv& env, const std::string& p) {
    return env.paths.raRaw && !p.empty() ? env.paths.raRaw(p) : p;
}

using Cfg = std::map<std::string, std::string>;

std::string get(const Cfg& c, const std::string& k, const std::string& def = std::string()) {
    auto it = c.find(k);
    return it == c.end() ? def : it->second;
}

bool overlay(const ReaderEnv& env, const std::string& path, Cfg* into) {
    std::string t;
    if (!readAppFile(env, path, &t, appdef::kMaxSettingsFile)) return false;
    for (const auto& kv : parseCfg(t)) (*into)[kv.first] = kv.second;
    return true;
}

// The autoconfig profile RetroArch picks for the pad (task_autodetect.c): +30 for VID and PID,
// +20 for the exact device name; the driver's folder (android/, udev/) first, the highest score wins.
// dev: the pad RetroArch reads as player 1.
Cfg raAutoconfig(const ReaderEnv& env, const std::string& dir, const std::string& driver, const DeviceId& dev,
                 std::string* picked) {
    Cfg best;
    int bestScore = 0;
    if (dev.vendor <= 0 && dev.name.empty()) return best;   // no profile can match: hundreds of files unread
    const std::string driverSub = safeName(driver) ? "/" + driver : std::string("/android");
    for (const std::string& sub : {driverSub, std::string()}) {
        const std::string full = fullPath(env, dir + sub);
        int pfd;
        if (nanobios::appOwnerUid(full, env.root) == -2 ||
            nanobios::openDir(full, &pfd, nullptr, std::string(), nullptr, env.root) != 0)
            continue;
        const int dfd = openat(pfd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        close(pfd);
        DIR* d = dfd < 0 ? nullptr : fdopendir(dfd);
        if (!d) {
            if (dfd >= 0) close(dfd);
            continue;
        }
        std::vector<std::string> names;
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n.size() > 4 && n.compare(n.size() - 4, 4, ".cfg") == 0 && safeName(n)) names.push_back(n);
            if (names.size() > 2000) break;
        }
        closedir(d);
        std::sort(names.begin(), names.end());
        for (const auto& n : names) {
            std::string t;
            if (!readAppFile(env, dir + sub + "/" + n, &t, 64u << 10)) continue;
            Cfg c = parseCfg(t);
            int score = 0, vid = -1, pid = -1;
            parseInt(get(c, "input_vendor_id"), &vid);
            parseInt(get(c, "input_product_id"), &pid);
            if (vid > 0 && vid == dev.vendor && pid == dev.product) score += 30;
            if (!dev.name.empty() && get(c, "input_device") == dev.name) score += 20;
            if (score > bestScore) {
                bestScore = score;
                best = std::move(c);
                if (picked) *picked = n;
            }
        }
    }
    return best;
}

// Where RetroArch keeps the cores it runs (the app's own folder; Nano may not be able to see it).
constexpr const char* kRaCores = "/data/user/0/com.retroarch.aarch64/cores";
// RetroArch's default save folder (savefile_directory "default" on the Cube) [I].
constexpr const char* kRaSaves = "/storage/emulated/0/RetroArch/saves";

// A commit id: 7 to 64 hex digits.
bool isCommit(const std::string& s) {
    return s.size() >= 7 && s.size() <= 64 && std::all_of(s.begin(), s.end(), [](char c) { return isxdigit((unsigned char)c); });
}

// The core this platform built itself (ReaderPaths::raCoreSuffix) was built from another upstream
// commit than the arcade table's ("libretro/FBNeo 20b5525..."): the installed core is there and its
// file in raCoreCommitDir names a different commit. Commits compare by their common prefix (a short
// id is the long one's start). Unknown either way: false, so no note is ever shown wrongly.
bool coreCommitDiffers(const ReaderEnv& env, const std::string& core, const std::string& upstream) {
    const ReaderPaths& p = env.paths;
    if (p.raCoreDir.empty() || p.raCoreCommitDir.empty()) return false;
    struct stat st;
    const std::string so = fullPath(env, p.raCoreDir + "/" + core + p.raCoreSuffix);
    if (so.empty() || lstat(so.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
    const size_t sp = upstream.find(' ');
    const std::string want = sp == std::string::npos ? std::string() : trim(upstream.substr(sp + 1));
    std::string text;
    if (!isCommit(want) || !readAppFile(env, p.raCoreCommitDir + "/" + core, &text, 4096)) return false;
    const std::string t = trim(text);
    const std::string have = t.substr(0, t.find_first_of(" \t\r\n"));
    if (!isCommit(have)) return false;
    std::string a = want, b = have;
    for (char& c : a) c = (char)tolower((unsigned char)c);
    for (char& c : b) c = (char)tolower((unsigned char)c);
    const size_t n = std::min(a.size(), b.size());
    return a.compare(0, n, b, 0, n) != 0;
}

// What the arcade layer found, beyond the map: the badge's source, the class's words, the game's
// own names for the drawing's anchors, whether the table was made for another build of the core,
// the header's notes and the MAME input settings that moved buttons.
// A row's label id and Thimsy's label for it (wiibmap53): game button k is "button<k>" whatever pad
// button and core press it, a macro or a pad extra "pad:<RetroPad id>", an analog extra "axis:<axis>",
// the coin "coin", start "start", the stick or the class's control "stick". panel: the name a text row
// (no anchor) shows in the console column ("Button 3", "Macro", "Extra button", "Analog control"); the
// game's name for it is the label, in the "In game" column.
struct ArcadeLabel {
    std::string control, label, panel;
};
struct ArcadeFound {
    std::string badge = "Per-game layout";
    std::string words;                              // "Spinner", "Light gun"; "" for a stick
    std::map<std::string, std::string> anchorNames; // "btn-1" -> "Weak Punch"
    std::map<std::string, ArcadeLabel> labels;      // map value (an anchor, or a text row's name) -> its label
    // RetroPad button -> a further map value: what else it does in the game (two game buttons, or one and
    // a macro). Each has its own row.
    std::vector<std::pair<std::string, std::string>> also;
    bool otherCore = false;
    bool found = false;                             // the game's line was read
    bool tableOnly = false;                         // mahjong, keypad, gambling: no drawing
    std::vector<std::string> headerNotes;           // "4-way stick", "Needs a keyboard" ...
    std::string cfgNote;                            // "MAME input settings: sf2.cfg"
};

bool cfgOn(const Cfg& cfg, const char* key, bool def) {
    const std::string v = get(cfg, key, def ? "true" : "false");
    return v == "true";
}

// libretro MAME's own input settings over the layout (arcade_controls_plan.md §7.5): default.cfg,
// then the game's cfg/<set>.cfg, in the save folder RetroArch gives the core. MAME writes a cfg once
// the player changes an input in its own menu; each P1_BUTTONk set to JOYCODE_1_BUTTONj moves game
// button k to the RetroPad button the active layout reads for joystick button j; only for the game's
// own buttons (1..buttons: default.cfg holds the changes for every game).
void mameCfgLayer(const ReaderEnv& env, const Context& ctx, const Cfg& cfg, const std::string& lib, const std::string& key,
                  int buttons, arcade::ArcadeLayout* lay, ArcadeFound* out) {
    arcade::SaveDirInputs in;
    in.savefileDirectory = cfg.count("savefile_directory") ? raRawOf(env, get(cfg, "savefile_directory")) : std::string("default");
    in.defaultDir = env.paths.raSavesDir.empty() ? std::string(kRaSaves) : env.paths.raSavesDir;
    in.sortByCore = cfgOn(cfg, "sort_savefiles_enable", true);
    in.sortByContent = cfgOn(cfg, "sort_savefiles_by_content_enable", false);
    in.inContentDir = cfgOn(cfg, "savefiles_in_content_dir", false);
    in.romPath = ctx.romPath;
    in.library = lib;
    const std::string folder = arcade::mameCfgFolder(in);
    if (folder.empty()) return;
    std::string changedBy;
    for (const std::pair<std::string, std::string>& f : {std::make_pair(std::string("default"), std::string("default.cfg")),
                                                          std::make_pair(key, key + ".cfg")}) {
        std::string text;
        arcade::MameCfgButtons set;
        if (!safeName(f.second) || !readAppFile(env, folder + "/" + f.second, &text, arcade::kMaxMameCfg)) continue;
        if (!arcade::parseMameCfg(text, f.first, &set)) continue;   // not a MAME cfg: nothing changes
        if (arcade::applyMameCfg(set, lay, buttons)) changedBy = f.second;
    }
    if (!changedBy.empty()) out->cfgNote = "MAME input settings: " + changedBy;
}

bool hasWord(const std::string& label, std::initializer_list<const char*> words) {
    std::string l = label;
    for (char& c : l) c = (char)tolower((unsigned char)c);
    for (const char* w : words)
        if (l.find(w) != std::string::npos) return true;
    return false;
}

// The per-game arcade layer over a perGame core's generic map: the game's line in the core's table
// (NanoButtonMapArcade.h) gives which RetroPad button presses which game button, for the core's
// device type (.rmp; 1, RetroArch's plain RetroPad, when there is none: FinalBurn Neo's Classic) or
// button profile setting (the effective .opt), and MAME's own input settings over it. The game's
// panel class picks the drawing (§7.4): each RetroPad face and shoulder button is then the game's
// button k on the drawing's btn-k (btn-a..btn-d on the Neo Geo panel; the pedals and gear lever of
// the driving panel by the button's name) with the game's name for it, else the game's name, else
// "Button k"; FinalBurn Neo's macros ("3x Punch", "AB") and its buttons with no number are text rows;
// the stick and d-pad go to the class's own control (the spinner, the trackball, the gun, the wheel)
// and a twin stick's right stick to the panel's. For a FinalBurn Neo game in the table this replaces
// retropad.json's neogeo variant, which stays for a game the table lacks. A game whose button
// positions are not known (a count only) keeps the generic buttons on its class's drawing.
void arcadeLayer(const ReaderEnv& env, const Context& ctx, const Catalog& cat, const Cfg& cfg, const std::string& lib,
                 int device, bool profilesOn, std::map<std::string, std::string>* map, std::string* drawing,
                 ArcadeFound* out) {
    const std::string table = arcade::tableFor(ctx.core);
    const std::string key = arcade::arcadeKey(ctx.romPath);
    if (table.empty() || env.arcadeDir.empty() || ctx.romPath.empty()) return;   // "Per-game layout"
    arcade::ArcadeHeader hdr;
    arcade::ArcadeGame game;
    const std::string path = env.arcadeDir + "/" + table;
    const arcade::Lookup found = arcade::lookupArcadeGame(path, key, &game, &hdr);   // a "" key: kNotFound
    if (found == arcade::Lookup::kNoTable || found == arcade::Lookup::kBadTable) return;
    if (found == arcade::Lookup::kNotFound) {
        out->badge = "Generic (game not in Thimsy's list)";
        return;
    }
    // Names beyond the core's own (arcade_controls_plan.md §15.6): FinalBurn Neo's for a reviewed Capcom
    // set under MAME or MAME 2003-Plus, read from fbneo.tsv beside the table (the core's table holds
    // only the mark), or Thimsy's own in the line. Without fbneo.tsv's names, the generic ones.
    std::string fbSet;
    arcade::NamesFrom names = arcade::namesFrom(game, &fbSet);
    if (names == arcade::NamesFrom::kFbneo) {
        arcade::ArcadeGame fb;
        if (ctx.core == "fbneo" ||
            arcade::lookupArcadeGame(env.arcadeDir + "/fbneo.tsv", fbSet, &fb) != arcade::Lookup::kFound ||
            !arcade::borrowFbneoNames(fb, &game))
            names = arcade::NamesFrom::kCore;
    }
    arcade::ArcadeLayout lay = arcade::layoutFor(game, hdr, ctx.core, device, profilesOn);
    if (!lay.ok) return;
    out->found = true;
    if (ctx.core == "mamearcade") {
        out->badge = profilesOn ? "MAME button profile" : "Button profiles off (core option)";
        if (game.buttonsKnown) mameCfgLayer(env, ctx, cfg, lib, key, game.buttons, &lay, out);
    } else if (ctx.core == "fbneo") {
        out->badge = "FinalBurn Neo's layout for this game";
    }
    out->headerNotes = arcade::headerNotes(game, lay);
    const std::string namesNote = arcade::namesNote(names, game);   // "Button names written by Thimsy" ...
    if (!namesNote.empty()) out->headerNotes.push_back(namesNote);
    // The header says what a mahjong, keypad or gambling game needs; the badge names other classes.
    if (game.cls != "mahjong" && game.cls != "keypad" && game.cls != "gambling") out->words = arcade::classWords(game.cls);
    // The installed core's size against the table's (stat only; nothing when Nano can't see it).
    // Through Thimsy's names wrapper to the core it loads (cores/thimsy-real/), when it is installed.
    // A platform with its own core builds (Linux: raCoreSuffix) compares the commit they were built
    // from instead, as the table's size is Android's build (coreCommitDiffers).
    if (safeName(ctx.core) && env.paths.raCoreSuffix.empty())
        out->otherCore = arcade::madeForAnotherCore(arcade::installedArcadeCore(fullPath(env, kRaCores), ctx.core),
                                                    hdr.soSize);
    else if (safeName(ctx.core))
        out->otherCore = coreCommitDiffers(env, ctx.core, hdr.upstream);
    const std::string cls = arcade::drawingFor(game);
    if (cls.empty()) {
        out->tableOnly = true;
    } else if (cat.drawing(cls)) {
        *drawing = cls;
    }
    // A table-only game has no drawing: every control is named in words.
    const Drawing* dr = out->tableOnly ? nullptr : cat.drawing(*drawing);
    const bool neo = !out->tableOnly && *drawing == "neogeo";
    auto has = [&](const std::string& a) { return dr && dr->find(a); };
    static const char* const kPads[] = {"b", "a", "y", "x", "l", "r", "l2", "r2", "l3", "r3"};
    auto isPad = [](const std::string& p) { return std::find(std::begin(kPads), std::end(kPads), p) != std::end(kPads); };
    std::set<std::string> used;   // the driving panel's named controls, each once
    // The driving panel's pedal or lever for a name ("Accelerator", "Brake", "Gear Shift"), "" none.
    auto drivingAnchor = [&](const std::string& label) -> std::string {
        if (*drawing != "driving") return std::string();
        std::string a;
        if (hasWord(label, {"accel", "gas"})) a = "pedal-gas";
        else if (hasWord(label, {"brake"})) a = "pedal-brake";
        else if (hasWord(label, {"gear", "shift"})) a = "btn-gear";
        if (a.empty() || used.count(a) || !has(a)) return std::string();
        used.insert(a);
        return a;
    };
    if (game.buttonsKnown) {
        for (const char* p : kPads) (*map)[p] = std::string();
        std::vector<std::pair<std::string, int>> buttons(lay.button.begin(), lay.button.end());
        buttons.insert(buttons.end(), lay.more.begin(), lay.more.end());
        for (const auto& kv : buttons) {
            if (!isPad(kv.first)) continue;
            const int k = kv.second;
            const std::string label = arcade::gameLabel(game, k);
            std::string anchor;
            if (neo && k >= 1 && k <= 4) anchor = std::string("btn-") + (char)('a' + k - 1);
            else if (*drawing == "driving") anchor = drivingAnchor(label);
            else if (!neo) anchor = "btn-" + std::to_string(k);
            const std::string button = "button" + std::to_string(k), number = "Button " + std::to_string(k);
            std::string row = anchor;
            if (!anchor.empty() && has(anchor)) {
                if (!label.empty()) out->anchorNames[anchor] = label;
                out->labels[anchor] = {button, label, std::string()};
            } else {
                // A row without an anchor says what the button does.
                row = label.empty() ? number : label;
                // A row named by its text: the first to take a text keeps it (a game button before a
                // macro or an extra with the same words, which share its row), so the row's id stays
                // the game button's and its user label follows that button (wiibmap53 review).
                out->labels.emplace(row, ArcadeLabel{button, row == number ? std::string() : row, number});
            }
            std::string& first = (*map)[kv.first];
            if (first.empty()) first = row;
            else out->also.emplace_back(kv.first, row);
        }
        (*map)["select"] = neo ? "btn-select" : "btn-coin";
        (*map)["start"] = "btn-start";
        out->labels[neo ? "btn-select" : "btn-coin"] = {"coin", std::string(), std::string()};
        out->labels["btn-start"] = {"start", std::string(), std::string()};
        for (const auto& kv : lay.macro) {
            if (!isPad(kv.first)) continue;
            // A macro on a game button's pad button: both, each in its row.
            if (!(*map)[kv.first].empty()) out->also.emplace_back(kv.first, (*map)[kv.first]);
            // The Neo Geo's own Select button (FinalBurn Neo puts it on L3): the panel's Select, and
            // RetroArch's Select is then the coin.
            if (neo && kv.second == "Select" && has("btn-select")) {
                (*map)[kv.first] = "btn-select";
                (*map)["select"] = "Coin";
                out->labels["btn-select"] = {"pad:" + kv.first, std::string(), std::string()};
                out->labels["Coin"] = {"coin", std::string(), "Coin"};
                continue;
            }
            const std::string a = drivingAnchor(kv.second);
            if (!a.empty()) {
                (*map)[kv.first] = a;
                out->anchorNames[a] = kv.second;
                out->labels[a] = {"pad:" + kv.first, kv.second, std::string()};
                continue;
            }
            (*map)[kv.first] = kv.second;
            out->labels.emplace(kv.second, ArcadeLabel{"pad:" + kv.first, kv.second, "Macro"});
        }
    }
    for (const auto& kv : lay.extra) {
        if (isPad(kv.first)) {
            // MAME's pedals (R2 gas, L2 brake) on the driving panel's pedals.
            const std::string a = (*map)[kv.first].empty() ? drivingAnchor(kv.second) : std::string();
            if (!a.empty()) {
                (*map)[kv.first] = a;
                out->anchorNames[a] = kv.second;
                out->labels[a] = {"pad:" + kv.first, kv.second, std::string()};
            } else if ((*map)[kv.first].empty()) {
                (*map)[kv.first] = kv.second;
                out->labels.emplace(kv.second, ArcadeLabel{"pad:" + kv.first, kv.second, "Extra button"});
            }
        } else if (kv.first == "l_x" || kv.first == "l_y" || kv.first == "r_x" || kv.first == "r_y") {
            std::string to = kv.second;
            if (*drawing == "flight" && hasWord(kv.second, {"throttle"}) && has("throttle")) to = "throttle";
            (*map)[kv.first + "+"] = to;
            (*map)[kv.first + "-"] = to;
            out->labels[to] = {"axis:" + kv.first, kv.second, to == "throttle" ? std::string() : "Analog control"};
        }
    }
    // The stick and d-pad on the class's own control.
    auto aim = [&](const std::string& anchor, bool horizontal, bool vertical) {
        out->labels[anchor] = {"stick", std::string(), std::string()};
        for (const char* d : {"left", "right"}) (*map)[d] = horizontal ? anchor : std::string();
        for (const char* d : {"up", "down"}) (*map)[d] = vertical ? anchor : std::string();
        for (const char* a : {"l_x+", "l_x-"}) (*map)[a] = horizontal ? anchor : std::string();
        for (const char* a : {"l_y+", "l_y-"}) (*map)[a] = vertical ? anchor : std::string();
        (*map)["dpad"] = std::string();
        (*map)["lstick"] = std::string();
    };
    if (*drawing == "dial" && has("dial")) aim("dial", true, false);
    else if (*drawing == "trackball" && has("trackball")) aim("trackball", true, true);
    else if (*drawing == "lightgun" && has("gun")) aim("gun", true, true);
    else if (*drawing == "driving" && has("wheel")) aim("wheel", true, false);
    if (out->tableOnly) {
        static const char* const kDirWords[][2] = {{"up", "Up"}, {"down", "Down"}, {"left", "Left"}, {"right", "Right"}};
        for (const auto& d : kDirWords) (*map)[d[0]] = d[1];
        for (const char* a : {"l_x+", "l_x-", "l_y+", "l_y-"}) (*map)[a] = std::string();
        (*map)["dpad"] = std::string();
        (*map)["lstick"] = std::string();
    }
    if (*drawing == "twinstick" && has("stick-r")) {
        for (const char* a : {"r_x+", "r_x-", "r_y+", "r_y-"}) map->erase(a);
        (*map)["rstick"] = "stick-r";
    }
    // Anything the drawing lacks becomes words: a game button by its number, the coin by name (its
    // label moves with it).
    for (auto& kv : *map) {
        const std::string base = kv.second.substr(0, kv.second.find(':'));
        if (base.empty() || has(base)) continue;
        const std::string before = kv.second;
        if (base.compare(0, 4, "btn-") == 0 && base.size() > 4 && isdigit((unsigned char)base[4]))
            kv.second = "Button " + base.substr(4);
        else if (base.size() == 5 && base.compare(0, 4, "btn-") == 0 && base[4] >= 'a' && base[4] <= 'd')
            kv.second = std::string("Button ") + (char)toupper((unsigned char)base[4]);   // the Neo Geo's A-D
        else if (base == "btn-coin" || base == "btn-select")   // RetroArch's Select inserts a coin
            kv.second = "Coin";
        else if (base == "btn-start")
            kv.second = "Start";
        if (kv.second != before) {
            auto l = out->labels.find(before);
            if (l != out->labels.end() && !out->labels.count(kv.second)) {
                ArcadeLabel moved = l->second;
                moved.panel = kv.second;
                out->labels[kv.second] = moved;
            }
        }
    }
}

}  // namespace

ReadResult readRetroArch(const ReaderEnv& env, const Context& ctx, const Catalog& cat) {
    ReadResult res;
    const CoreMap* cm = cat.core(ctx.core);
    const std::string lib = cm ? cm->library : ctx.core;
    res.emulatorName = "RetroArch" + (lib.empty() ? std::string() : " " + lib);

    const ReaderPaths& paths = env.paths;
    Cfg cfg;
    const std::string raCfg = env.raConfig.empty() ? std::string(kRaCfg) : env.raConfig;
    const bool haveCfg = overlay(env, raCfg, &cfg);
    if (!haveCfg && settingsUnread(env, raCfg)) return settingsUnreadResult(res, "RetroArch");
    res.source = haveCfg ? Source::kConfig : Source::kDefaults;
    std::string cfgDir = raRawOf(env, get(cfg, "rgui_config_directory"));
    if (cfgDir.empty() || cfgDir == "default") cfgDir = paths.raConfigDir.empty() ? std::string(kRaCfgDir) : paths.raConfigDir;
    const std::string romBase = ctx.romPath.empty() ? std::string() : stemOf(ctx.romPath);
    const std::string contentDir = ctx.romPath.empty() ? std::string() : baseOf(dirOf(ctx.romPath));

    // Overrides: core, then content folder, then game; later keys win. deviceNote: the one that set
    // the device type (input_libretro_device_p1), for an arcade game's badge.
    std::string deviceNote;
    if (get(cfg, "auto_overrides_enable", "true") == "true" && safeName(lib)) {
        const std::string base = cfgDir + "/" + lib + "/";
        auto layer = [&](const std::string& file, const std::string& note) {
            const std::string before = get(cfg, "input_libretro_device_p1");
            if (!overlay(env, base + file, &cfg)) return;
            res.notes.push_back(note);
            if (get(cfg, "input_libretro_device_p1") != before) deviceNote = note;
        };
        layer(lib + ".cfg", "Core override: " + lib + ".cfg");
        if (safeName(contentDir)) layer(contentDir + ".cfg", "Folder override: " + contentDir + ".cfg");
        if (safeName(romBase)) layer(romBase + ".cfg", "Game override: " + romBase + ".cfg");
    }

    // The joypad driver whose numbers the binds are in: Android's key codes, or udev's button numbers.
    // The platform's wins, as its launches set it (a retroarch.cfg copied from Android says "android").
    std::string driver = paths.raJoypadDriver;
    if (driver.empty()) driver = get(cfg, "input_joypad_driver", "android");
    if (driver.empty()) driver = "android";
    // The platform's folder wins over retroarch.cfg's: its launches pass it in an append config.
    std::string acDir = paths.raAutoconfigDir;
    if (acDir.empty()) acDir = raRawOf(env, get(cfg, "joypad_autoconfig_dir"));
    if (acDir.empty() || acDir == "default") acDir = kRaAutoconfig;
    std::string acName;
    // The pad RetroArch reads: on Android the one in hand; on Linux Thimsy Gamepad (padDev).
    const bool padDevKnown = paths.padDev.vendor || paths.padDev.product || !paths.padDev.name.empty();
    // With autoconfig off RetroArch reads no profile; the platform's launches turn it on.
    const bool autoconfig = !paths.raAutoconfigDir.empty() || cfgOn(cfg, "input_autodetect_enable", true);
    const Cfg ac = autoconfig ? raAutoconfig(env, acDir, driver, padDevKnown ? paths.padDev : env.dev, &acName) : Cfg();

    // Each RetroPad id: the player's bind unless it is nul or absent, then the pad's profile.
    std::vector<Input> phys[24];
    for (int s = 0; s < 24; s++) {
        const std::string slot = kRaSlots[s];
        std::string b = get(cfg, "input_player1_" + slot + "_btn");
        if (b.empty() || b == "nul") b = get(ac, "input_" + slot + "_btn");
        std::string a = get(cfg, "input_player1_" + slot + "_axis");
        if (a.empty() || a == "nul") a = get(ac, "input_" + slot + "_axis");
        addAll(&phys[s], raButtonIn(paths, driver, b));
        addAll(&phys[s], raAxisIn(paths, driver, a));
    }

    // Remaps: the first of game, content folder, core; they don't stack.
    int remap[24];
    for (int s = 0; s < 24; s++) remap[s] = s;
    // The device type in force: retroarch.cfg's, an override's, then a remap's.
    int device = 1;
    parseInt(get(cfg, "input_libretro_device_p1", "1"), &device);
    int dpadMode = 0;
    parseInt(get(cfg, "input_player1_analog_dpad_mode", "0"), &dpadMode);
    std::string remapDir = raRawOf(env, get(cfg, "input_remapping_directory"));
    if (remapDir.empty() || remapDir == "default") remapDir = cfgDir + "/remaps";
    std::string remapPath, remapText;   // the effective remap file, "" none
    if (get(cfg, "auto_remaps_enable", "true") == "true" && safeName(lib)) {
        std::vector<std::pair<std::string, std::string>> tries;
        if (safeName(romBase)) tries.emplace_back(romBase, "Game remap: ");
        if (safeName(contentDir)) tries.emplace_back(contentDir, "Folder remap: ");
        tries.emplace_back(lib, "Core remap: ");
        for (const auto& t : tries) {
            std::string text;
            if (!readAppFile(env, remapDir + "/" + lib + "/" + t.first + ".rmp", &text, 256u << 10)) continue;
            const Cfg rmp = parseCfg(text);
            for (int s = 0; s < 24; s++) {
                const std::string key = std::string(s < 16 ? "input_player1_btn_" : "input_player1_stk_") + kRaRemapNames[s];
                int v;
                if (parseInt(get(rmp, key), &v)) remap[s] = v < 0 || v >= 24 ? -1 : v;
            }
            parseInt(get(rmp, "input_libretro_device_p1"), &device);
            parseInt(get(rmp, "input_player1_analog_dpad_mode", std::to_string(dpadMode)), &dpadMode);
            res.notes.push_back(t.second + t.first + ".rmp");
            remapPath = remapDir + "/" + lib + "/" + t.first + ".rmp";
            remapText = text;
            break;
        }
    }

    // The console: the core's table, its variants for this device, system and options.
    std::map<std::string, std::string> map;
    std::map<std::string, std::string> notes;
    ArcadeFound arcadeFound;
    res.console = ctx.systemId;
    if (cm) {
        const std::string own = coreSystem(*cm, res.console);
        res.console = !own.empty() ? own : cm->systems.empty() ? ctx.systemId : cm->systems[0];
        map = cm->map;
        notes = cm->notes;
        res.drawing = cm->drawing;
        Cfg opts;
        if (!cm->optionKeys.empty() && safeName(lib)) {
            const std::string base = cfgDir + "/" + lib + "/";
            const bool perGame = get(cfg, "game_specific_options", "true") == "true";
            bool got = (perGame && safeName(romBase) && overlay(env, base + romBase + ".opt", &opts)) ||
                       (perGame && safeName(contentDir) && overlay(env, base + contentDir + ".opt", &opts));
            if (!got && get(cfg, "global_core_options", "false") != "true") got = overlay(env, base + lib + ".opt", &opts);
            // RetroArch's one file for every core, by NanoRaConfig's coreOptFor: core_options_path, else
            // beside the config RetroArch was started with.
            const std::string global = get(cfg, "core_options_path");
            if (!got) overlay(env, global.empty() ? dirOf(raCfg) + "/retroarch-core-options.cfg" : raRawOf(env, global), &opts);
        }
        for (const auto& v : cm->variants) {
            bool on = true;
            if (v.device >= 0 && v.device != device) on = false;
            if (v.option == "@system") on = on && v.value == res.console;
            else if (!v.option.empty()) on = on && get(opts, v.option) == v.value;
            if (!on) continue;
            for (const auto& kv : v.map) map[kv.first] = kv.second;
            if (!v.drawing.empty()) res.drawing = v.drawing;
            if (!v.note.empty()) res.notes.push_back(v.note);
        }
        if (cm->perGame) {
            // The game's own layer (arcade_controls_plan.md §7.2), then the badge's source first: the
            // badge shows only the first note, which an override or remap note took before. MAME's
            // own input settings, when they moved a button, then the remap file in effect: Thimsy's
            // own (§6.2, its ownership record still matches) or the player's, then the table's.
            arcadeLayer(env, ctx, cat, cfg, lib, device, get(opts, "mame_buttons_profiles") == "enabled", &map,
                        &res.drawing, &arcadeFound);
            std::vector<std::string> first;
            if (!arcadeFound.cfgNote.empty()) first.push_back(arcadeFound.cfgNote);
            if (!remapPath.empty())
                first.push_back(env.ownedRemap && env.ownedRemap(remapPath, remapText, cfg) ? "Thimsy's layout for this game"
                                                                                         : "From your remap file");
            // No remap file, and the player's own device type from an override (Thimsy's Auto layout
            // gives way to it, NanoArcadeRemap.h): that override first. From retroarch.cfg itself the
            // badge's "From your RetroArch settings" already says it.
            else if (device != 1 && !deviceNote.empty()) {
                res.notes.erase(std::remove(res.notes.begin(), res.notes.end(), deviceNote), res.notes.end());
                first.push_back(deviceNote);
            }
            first.push_back(arcadeFound.badge);
            if (!arcadeFound.words.empty()) first.push_back(arcadeFound.words);
            if (arcadeFound.otherCore) first.push_back("Made for an earlier version of this core");
            res.notes.insert(res.notes.begin(), first.begin(), first.end());
            res.headerNotes = arcadeFound.headerNotes;
            res.arcade = true;
            if (arcadeFound.tableOnly) res.tableOnly = true;
            // FinalBurn Neo's service menu (§7.6): its Diagnostic Input option, default Hold Start
            // (retro_common.cpp at 85c8923). MAME's Service and Test are keyboard keys (F2 is
            // RetroArch's save state on the Cube): not shown (open question 7).
            if (ctx.core == "fbneo" && arcadeFound.found) {
                const std::string diag = get(opts, "fbneo-diagnostic-input", "Hold Start");
                EmuHotkey hk;
                hk.action = "Service menu";
                std::string rest = diag;
                if (rest.compare(0, 5, "Hold ") == 0) {
                    hk.hold = true;
                    rest = rest.substr(5);
                }
                static const std::pair<const char*, int> kIds[] = {{"Start", 3}, {"Select", 2}, {"A", 8}, {"B", 0},
                                                                   {"L", 10}, {"R", 11}};
                bool ok = diag != "None" && !diag.empty();
                while (ok && !rest.empty()) {
                    const size_t plus = rest.find(" + ");
                    const std::string part = rest.substr(0, plus);
                    rest = plus == std::string::npos ? std::string() : rest.substr(plus + 3);
                    int id = -1;
                    for (const auto& k : kIds)
                        if (part == k.first) id = k.second;
                    // The pad's button that sends this RetroPad button to the core, through the remap.
                    Input in;
                    for (int s = 0; s < 24 && id >= 0 && in.none(); s++)
                        if (remap[s] == id && !phys[s].empty()) in = phys[s][0];
                    if (in.none()) ok = false;
                    else hk.chord.push_back(in);
                }
                if (ok && !hk.chord.empty()) res.hotkeys.push_back(hk);
            }
        }
    } else {
        // An unknown core: the RetroPad itself, drawn as the generic pad.
        res.drawing = "modern";
        res.notes.push_back("RetroPad layout (core not in the table)");
        map = {{"b", "btn-a"}, {"a", "btn-b"}, {"y", "btn-x"}, {"x", "btn-y"}, {"l", "btn-lb"}, {"r", "btn-rb"},
               {"l2", "btn-lt"}, {"r2", "btn-rt"}, {"l3", "btn-l3"}, {"r3", "btn-r3"}, {"start", "btn-start"},
               {"select", "btn-back"}, {"lstick", "stick-l"}, {"rstick", "stick-r"}};
    }
    // Expand the d-pad and sticks.
    const std::string dpadTo = map.count("dpad") ? map["dpad"] : std::string("dpad");
    for (int d = 0; d < 4; d++) {
        const std::string slot = kDirs[d];
        if (map.count(slot)) continue;
        if (dpadTo == "dpad") map[slot] = std::string("dpad-") + kDirs[d];
        else if (!dpadTo.empty()) map[slot] = dpadTo + ":" + kDirs[d];
    }
    for (const char* stick : {"lstick", "rstick"}) {
        auto it = map.find(stick);
        if (it == map.end() || it->second.empty()) continue;
        const std::string p = stick[0] == 'l' ? "l_" : "r_";
        const std::string a = it->second;
        if (!map.count(p + "x+")) map[p + "x+"] = a + ":right";
        if (!map.count(p + "x-")) map[p + "x-"] = a + ":left";
        if (!map.count(p + "y+")) map[p + "y+"] = a + ":down";
        if (!map.count(p + "y-")) map[p + "y-"] = a + ":up";
    }
    // Left stick as D-pad, for a core that never reads a stick (it turns off once one does).
    const bool coreUsesLeftStick = map.count("l_x+") && !map["l_x+"].empty();
    if (dpadMode == 1 && !coreUsesLeftStick) {
        static const int kFrom[4] = {19, 18, 17, 16};   // l_y_minus, l_y_plus, l_x_minus, l_x_plus
        for (int d = 0; d < 4; d++)
            for (const auto& in : phys[kFrom[d]]) addIn(&phys[4 + d], in);
    }

    auto anchorLike = [](const std::string& v) {
        // The arcade panels' controls (arcade_controls_plan.md §7.4) too: dial, trackball, gun, wheel,
        // pedal-gas / pedal-brake, throttle.
        static const char* const kPre[] = {"btn-", "dpad", "stick-", "c-", "key-", "rpad", "touch", "dial",
                                           "trackball", "gun", "wheel", "pedal", "throttle"};
        for (const char* p : kPre) if (v.compare(0, strlen(p), p) == 0) return true;
        return false;
    };
    auto rowOf = [&](const std::string& v) {
        return anchorLike(v) ? bindFor(&res.binds, v) : bindFor(&res.binds, "", v);
    };
    for (int s = 0; s < 24; s++) {
        const int t = remap[s];
        if (t < 0 || phys[s].empty()) continue;
        auto it = map.find(kRaRemapNames[t]);
        if (it == map.end() || it->second.empty()) continue;
        EmuBind* b = rowOf(it->second);
        for (const auto& in : phys[s]) addIn(&b->in, in);
        auto n = notes.find(kRaRemapNames[t]);
        if (n != notes.end()) b->note = n->second;
        for (const auto& more : arcadeFound.also) {
            if (more.first != kRaRemapNames[t]) continue;
            EmuBind* other = rowOf(more.second);
            for (const auto& in : phys[s]) addIn(&other->in, in);
        }
    }
    // A console button nothing presses still gets its row ("—").
    for (const auto& kv : map) {
        if (kv.second.empty() || kv.first == "dpad" || kv.first == "lstick" || kv.first == "rstick") continue;
        rowOf(kv.second);
    }
    for (const auto& more : arcadeFound.also) rowOf(more.second);
    // An arcade game's own names (wiibmap53, owner question Q3): Thimsy's labels of its rows ("Weak
    // Punch" on game button 1, the "In game" column), the console column the panel's own name ("1" on
    // the drawing, "Button 1", "Macro" in words), set once every bind exists (bindFor tells binds apart
    // by name too).
    for (auto& b : res.binds) {
        auto it = arcadeFound.labels.find(b.id.empty() ? b.name : b.id);
        if (it == arcadeFound.labels.end()) continue;
        b.control = it->second.control;
        b.label = it->second.label;
        b.labelTranslatable = true;   // the arcade terms (uiStrings()) as the console column had them
        if (b.id.empty() && !it->second.panel.empty()) b.name = it->second.panel;
    }

    // RetroArch's own hotkeys, with the hotkey-enable button held first: each a button (_btn) or an
    // axis (_axis, a trigger: "+6" is LTRIGGER), either pressing it; in the joypad driver's numbers, as
    // the binds are (raButtonIn, raAxisIn: Android's key codes, or udev's buttons of the pad it reads).
    std::vector<Input> enable;
    addAll(&enable, raButtonIn(paths, driver, get(cfg, "input_enable_hotkey_btn")));
    addAll(&enable, raAxisIn(paths, driver, get(cfg, "input_enable_hotkey_axis")));
    static const std::pair<const char*, const char*> kHot[] = {
        {"input_save_state", "Save state"}, {"input_load_state", "Load state"},
        {"input_toggle_fast_forward", "Fast forward"}, {"input_hold_fast_forward", "Fast forward (hold)"},
        {"input_rewind", "Rewind"}, {"input_menu_toggle", "RetroArch menu"},
        {"input_exit_emulator", "Quit RetroArch"}, {"input_pause_toggle", "Pause"},
        {"input_reset", "Reset"}, {"input_state_slot_increase", "Next state slot"},
        {"input_state_slot_decrease", "Previous state slot"}};
    for (const auto& h : kHot) {
        const std::string base = h.first;
        std::vector<Input> ins;
        addAll(&ins, raButtonIn(paths, driver, get(cfg, base + "_btn")));
        addAll(&ins, raAxisIn(paths, driver, get(cfg, base + "_axis")));
        for (const Input& in : ins) {
            if (enable.empty() || std::find(enable.begin(), enable.end(), in) != enable.end())
                addHotkeyAlts(&res, h.second, {{in}});
            else
                addHotkeyAlts(&res, h.second, {enable, {in}});
        }
    }
    int combo = 0;
    if (parseInt(get(cfg, "input_menu_toggle_gamepad_combo"), &combo) && combo > 0) {
        // input_driver.c's combos, as RetroPad ids pressed through the player's binds.
        static const std::vector<std::vector<int>> kCombos = {
            {}, {5, 1, 10, 11}, {14, 15}, {10, 11, 3, 2}, {3, 2}, {14, 11}, {10, 11}, {}, {}, {5, 2}, {12, 13}};
        if (combo < (int)kCombos.size() && !kCombos[combo].empty()) {
            // Each RetroPad button through any of its binds (L2 + R2: the key or the trigger axis).
            std::vector<std::vector<Input>> parts;
            for (int s : kCombos[combo]) parts.push_back(phys[s]);
            addHotkeyAlts(&res, "RetroArch menu", parts);
        } else if (combo == 7 && !phys[3].empty()) {
            // Hold Start: what Nano sets while the hotkey combo is L3 + R3 (NanoHotkeys raComboSync).
            addHotkeyAlts(&res, "RetroArch menu", {phys[3]}, true);
        }
    }
    if (!acName.empty() && haveCfg) res.notes.push_back("Pad profile: " + acName);
    return res;
}

// ============================================================================================
// PPSSPP
// ============================================================================================

namespace {

// "10-96,10-4033:10-97": binds separated by ',', a chord by ':'. Only gamepad binds (device 10).
void ppssppBinds(const std::string& value, std::vector<Input>* any, std::vector<std::vector<Input>>* chords) {
    for (const std::string& bind : split(value, ',')) {
        std::vector<Input> chord;
        bool pad = true;
        for (const std::string& part : split(bind, ':', kMaxChordInputs + 1)) {
            const size_t dash = part.find('-');
            int dev, code;
            if (dash == std::string::npos || !parseInt(part.substr(0, dash), &dev) || !parseInt(part.substr(dash + 1), &code) ||
                dev != 10) {
                pad = false;
                break;
            }
            if (code >= 4000 && code < 4128) chord.push_back(Input::axis((code - 4000) / 2, (code - 4000) % 2 ? -1 : 1));
            else if (code > 0 && code < 4000) chord.push_back(Input::key(code));
            else pad = false;
        }
        if (!pad || chord.empty() || chord.size() > kMaxChordInputs) continue;
        if (chord.size() == 1) addIn(any, chord[0]);
        else if (chords && chords->size() < kMaxRowChords) chords->push_back(chord);
    }
}

const std::pair<const char*, const char*> kPspButtons[] = {
    {"Up", "dpad-up"}, {"Down", "dpad-down"}, {"Left", "dpad-left"}, {"Right", "dpad-right"},
    {"Circle", "btn-circle"}, {"Cross", "btn-cross"}, {"Square", "btn-square"}, {"Triangle", "btn-triangle"},
    {"Start", "btn-start"}, {"Select", "btn-select"}, {"L", "btn-l"}, {"R", "btn-r"},
    {"An.Up", "stick-l:up"}, {"An.Down", "stick-l:down"}, {"An.Left", "stick-l:left"}, {"An.Right", "stick-l:right"}};
const std::pair<const char*, const char*> kPspHotkeys[] = {
    {"Fast-forward", "Fast forward (hold)"}, {"SpeedToggle", "Fast forward"}, {"Pause", "Pause menu"},
    {"Save State", "Save state"}, {"Load State", "Load state"}, {"Rewind", "Rewind"}, {"Next Slot", "Next state slot"},
    {"Previous Slot", "Previous state slot"}, {"Reset", "Reset"}, {"Exit App", "Quit PPSSPP"}};

// PPSSPP's SDL build (Linux) stores the game controller's buttons as NKCODE_BUTTON_n and its axes as
// Android's axis ids (SDL/SDLJoystick.cpp getKeycodeForButton and the axis switch, as remembered for
// the version linux/package/ppsspp builds: a Phase 0 check, TODO.md "BMAP"): a = BUTTON_2, b =
// BUTTON_3, x = BUTTON_4, y = BUTTON_1, the shoulders BUTTON_5 and 6, back BUTTON_9, start BUTTON_10,
// guide BACK, the stick clicks THUMBL and THUMBR; rightx is AXIS_Z, righty AXIS_RZ. Each becomes what
// Thimsy Gamepad sends for that element (sdlInputs); a code no element gives is nothing.
std::vector<Input> ppssppSdlIn(const Input& in) {
    if (in.kind == Input::kKey) {
        switch (in.code) {
            case 188: return sdlInputs(Sdl::Y);
            case 189: return sdlInputs(Sdl::A);
            case 190: return sdlInputs(Sdl::B);
            case 191: return sdlInputs(Sdl::X);
            case 192: return sdlInputs(Sdl::LShoulder);
            case 193: return sdlInputs(Sdl::RShoulder);
            case 196: return sdlInputs(Sdl::Back);
            case 197: return sdlInputs(Sdl::Start);
            case akey::kBack: return sdlInputs(Sdl::Guide);
            case akey::kThumbL: return sdlInputs(Sdl::LStick);
            case akey::kThumbR: return sdlInputs(Sdl::RStick);
            case akey::kDpadUp: return sdlInputs(Sdl::DUp);
            case akey::kDpadDown: return sdlInputs(Sdl::DDown);
            case akey::kDpadLeft: return sdlInputs(Sdl::DLeft);
            case akey::kDpadRight: return sdlInputs(Sdl::DRight);
        }
        return {};
    }
    if (in.kind != Input::kAxis) return {};
    switch (in.code) {
        case aaxis::kX: return {sdlStick(false, false, in.dir)};
        case aaxis::kY: return {sdlStick(false, true, in.dir)};
        case aaxis::kZ: return {sdlStick(true, false, in.dir)};
        case aaxis::kRZ: return {sdlStick(true, true, in.dir)};
        case aaxis::kLTrigger: if (in.dir > 0) return sdlInputs(Sdl::LTrigger); break;
        case aaxis::kRTrigger: if (in.dir > 0) return sdlInputs(Sdl::RTrigger); break;
    }
    return {};
}

// ppssppBinds, in the space the pad model reads: as they are on Android, through ppssppSdlIn with
// SDL's pads (Linux). A chord takes each part's first input; a chord with a part no element gives
// is dropped.
void ppssppBindsIn(const ReaderPaths& p, const std::string& value, std::vector<Input>* any,
                   std::vector<std::vector<Input>>* chords) {
    if (!p.sdlPads) {
        ppssppBinds(value, any, chords);
        return;
    }
    std::vector<Input> a;
    std::vector<std::vector<Input>> c;
    ppssppBinds(value, &a, chords ? &c : nullptr);
    for (const auto& in : a) addAll(any, ppssppSdlIn(in));
    for (const auto& chord : c) {
        std::vector<Input> out;
        for (const auto& in : chord) {
            const std::vector<Input> ins = ppssppSdlIn(in);
            if (ins.empty()) { out.clear(); break; }
            out.push_back(ins[0]);
        }
        if (!out.empty()) chords->push_back(out);
    }
}

}  // namespace

ReadResult readPpsspp(const ReaderEnv& env, const Context& ctx) {
    ReadResult res;
    res.emulatorName = "PPSSPP";
    res.console = "psp";
    // The platform's memory stick (Linux: PPSSPP's SDL build under the game's HOME), else Android's.
    std::string mem = env.paths.ppssppMemstick;
    if (mem.empty()) mem = ppssppMemstickAt(env.root);
    if (mem.empty()) mem = "/storage/emulated/0/Android/data/org.ppsspp.ppsspp/files";
    const std::string sys = mem + "/PSP/SYSTEM/";
    // A game's own settings file replaces controls.ini, its [ControlMapping] or, without one, the
    // built-in defaults (KeyMap::LoadFromIni restores the defaults first).
    std::string text;
    bool have = false;
    if (!ctx.romPath.empty()) {
        const std::string id = pspDiscId(env, ctx.romPath);
        if (!id.empty() && readAppFile(env, sys + id + "_ppsspp.ini", &text, 1u << 20)) {
            have = true;
            res.notes.push_back("Game settings: " + id);
        }
    }
    if (!have) {
        have = readAppFile(env, sys + "controls.ini", &text, appdef::kMaxSettingsFile);
        if (!have && settingsUnread(env, sys + "controls.ini")) return settingsUnreadResult(res, "PPSSPP");
    }
    const Ini ini = have ? parseIni(text) : Ini();
    auto sec = ini.find("ControlMapping");
    if (sec == ini.end()) {
        res.source = Source::kDefaults;
        auto key = [&](const char* id, std::vector<Input> in) { bindFor(&res.binds, id)->in = std::move(in); };
        if (env.paths.sdlPads) {
            // PPSSPP's non-Android pad defaults (KeyMap.cpp defaultPadMap, as remembered: the same
            // Phase 0 check as ppssppSdlIn): the buttons by position, the left stick, Guide the menu.
            key("btn-cross", sdlInputs(Sdl::A));
            key("btn-circle", sdlInputs(Sdl::B));
            key("btn-square", sdlInputs(Sdl::X));
            key("btn-triangle", sdlInputs(Sdl::Y));
            key("dpad-up", sdlInputs(Sdl::DUp));
            key("dpad-down", sdlInputs(Sdl::DDown));
            key("dpad-left", sdlInputs(Sdl::DLeft));
            key("dpad-right", sdlInputs(Sdl::DRight));
            key("btn-start", sdlInputs(Sdl::Start));
            key("btn-select", sdlInputs(Sdl::Back));
            key("btn-l", sdlInputs(Sdl::LShoulder));
            key("btn-r", sdlInputs(Sdl::RShoulder));
            key("stick-l:up", {sdlStick(false, true, -1)});
            key("stick-l:down", {sdlStick(false, true, 1)});
            key("stick-l:left", {sdlStick(false, false, -1)});
            key("stick-l:right", {sdlStick(false, false, 1)});
            res.hotkeys.push_back({"Pause menu", sdlInputs(Sdl::Guide)});
            return res;
        }
        key("btn-cross", {Input::key(akey::kButtonA)});
        key("btn-circle", {Input::key(akey::kButtonB)});
        key("btn-square", {Input::key(akey::kButtonX)});
        key("btn-triangle", {Input::key(akey::kButtonY)});
        key("dpad-up", {Input::axis(aaxis::kHatY, -1), Input::key(akey::kDpadUp)});
        key("dpad-down", {Input::axis(aaxis::kHatY, 1), Input::key(akey::kDpadDown)});
        key("dpad-left", {Input::axis(aaxis::kHatX, -1), Input::key(akey::kDpadLeft)});
        key("dpad-right", {Input::axis(aaxis::kHatX, 1), Input::key(akey::kDpadRight)});
        key("btn-start", {Input::key(akey::kStart)});
        key("btn-select", {Input::key(akey::kSelect)});
        key("btn-l", {Input::key(akey::kL1)});
        key("btn-r", {Input::key(akey::kR1)});
        key("stick-l:up", {Input::axis(aaxis::kY, -1)});
        key("stick-l:down", {Input::axis(aaxis::kY, 1)});
        key("stick-l:left", {Input::axis(aaxis::kX, -1)});
        key("stick-l:right", {Input::axis(aaxis::kX, 1)});
        // The triggers as axes (KeyMapDefaults' Xbox pad map, what the virtual pad gets): no key 104/105.
        res.hotkeys.push_back({"Fast forward (hold)", {Input::axis(aaxis::kRTrigger, 1)}});
        res.hotkeys.push_back({"Fast forward (hold)", {Input::axis(aaxis::kGas, 1)}});
        res.hotkeys.push_back({"Pause menu", {Input::axis(aaxis::kLTrigger, 1)}});
        res.hotkeys.push_back({"Pause menu", {Input::axis(aaxis::kBrake, 1)}});
        return res;
    }
    res.source = Source::kConfig;
    for (const auto& b : kPspButtons) {
        EmuBind* e = bindFor(&res.binds, b.second);
        auto it = sec->second.find(b.first);
        if (it == sec->second.end()) continue;   // a key the section lacks is unbound
        std::vector<std::vector<Input>> chords;
        ppssppBindsIn(env.paths, it->second, &e->in, &chords);
        for (const auto& c : chords) e->chords.push_back(c);
    }
    for (const auto& h : kPspHotkeys) {
        auto it = sec->second.find(h.first);
        if (it == sec->second.end()) continue;
        std::vector<Input> any;
        std::vector<std::vector<Input>> chords;
        ppssppBindsIn(env.paths, it->second, &any, &chords);
        // With SDL's pads one element may give two alternatives (the hat and the d-pad keys): one row each.
        for (const auto& in : any) res.hotkeys.push_back({h.second, {in}});
        for (const auto& c : chords) res.hotkeys.push_back({h.second, c});
    }
    return res;
}

// ============================================================================================
// Dolphin
// ============================================================================================

namespace {

// Android.cpp's input names for the keycodes a pad sends. A device's motion sensors ("Android/0/Device
// Sensors:Gyro Pitch Up") are the handheld's, which the panel shows as "Motion sensor".
Input dolphinInput(std::string term) {
    term.erase(std::remove(term.begin(), term.end(), '`'), term.end());
    if (term.find("Device Sensors:") != std::string::npos) return Input::other("Motion sensor");
    // A qualified input: "Android/0/Name:`Button A`" (the qualifier inside or outside the quotes).
    const size_t colon = term.rfind(':');
    if (colon != std::string::npos) term = term.substr(colon + 1);
    term = trim(term);
    static const std::pair<const char*, int> kNames[] = {
        {"Button A", 96}, {"Button B", 97}, {"Button C", 98}, {"Button X", 99}, {"Button Y", 100}, {"Button Z", 101},
        {"Button L1", 102}, {"Button R1", 103}, {"Button L2", 104}, {"Button R2", 105}, {"Button L3", 106},
        {"Button R3", 107}, {"Start", 108}, {"Select", 109}, {"Up", 19}, {"Down", 20}, {"Left", 21}, {"Right", 22}};
    for (const auto& n : kNames) if (term == n.first) return Input::key(n.second);
    if (term.compare(0, 5, "Axis ") == 0 && term.size() > 6) {
        const char sign = term.back();
        int a;
        if ((sign == '+' || sign == '-') && parseInt(term.substr(5, term.size() - 6), &a) && a >= 0 && a < 64)
            return Input::axis(a, sign == '+' ? 1 : -1);
    }
    return Input();
}

// ---- the expression language, as far as the shipped profiles and Dolphin's mapping screen use it ----

struct DTok {
    char kind;          // 'n' an input name, 't' toggle, '@' a hotkey's "@(", or one of | & ! ( ) +
    std::string text;
};

bool dolphinTokens(const std::string& e, std::vector<DTok>* out) {
    constexpr size_t kMaxTokens = 128;   // more is not a control the panel can show
    size_t i = 0;
    while (i < e.size()) {
        const char c = e[i];
        if (isspace((unsigned char)c)) { i++; continue; }
        if (out->size() >= kMaxTokens) return false;
        if (c == '`') {
            const size_t end = e.find('`', i + 1);
            if (end == std::string::npos) return false;
            out->push_back({'n', e.substr(i + 1, end - i - 1)});
            i = end + 1;
            continue;
        }
        if (c == '@' && i + 1 < e.size() && e[i + 1] == '(') {
            out->push_back({'@', ""});
            i += 2;
            continue;
        }
        if (strchr("|&!()+", c)) {
            out->push_back({c, ""});
            i++;
            continue;
        }
        if (isalnum((unsigned char)c) || c == '_') {
            // A bare name, or a device qualifier with the quoted name after it ("Android/0/x:`Button X`").
            size_t j = i;
            while (j < e.size() && (isalnum((unsigned char)e[j]) || strchr("_/:.", e[j]))) j++;
            std::string word = e.substr(i, j - i);
            if (word == "toggle" && j < e.size() && e[j] == '(') {
                out->push_back({'t', ""});
                i = j;
                continue;
            }
            if (!word.empty() && word.back() == ':' && j < e.size() && e[j] == '`') {
                const size_t end = e.find('`', j + 1);
                if (end == std::string::npos) return false;
                word += e.substr(j + 1, end - j - 1);
                j = end + 1;
            }
            out->push_back({'n', word});
            i = j;
            continue;
        }
        return false;   // ^, *, a number, a function: shown as written
    }
    return true;
}

struct DNode {
    enum Kind : uint8_t { kIn, kNot, kToggle, kHotkey, kAnd, kOr } kind = kIn;
    std::string name;
    std::vector<DNode> kids;
};

struct DParser {
    const std::vector<DTok>& t;
    size_t at = 0;
    int depth = 0;
    bool more(char k) const { return at < t.size() && t[at].kind == k; }
    bool orExpr(DNode* n) {
        if (++depth > 16) return false;
        DNode first;
        if (!andExpr(&first)) return false;
        if (!more('|')) { *n = first; depth--; return true; }
        n->kind = DNode::kOr;
        n->kids.push_back(first);
        while (more('|')) {
            at++;
            DNode next;
            if (!andExpr(&next)) return false;
            n->kids.push_back(next);
        }
        depth--;
        return true;
    }
    bool andExpr(DNode* n) {
        DNode first;
        if (!unary(&first)) return false;
        if (!more('&')) { *n = first; return true; }
        n->kind = DNode::kAnd;
        n->kids.push_back(first);
        while (more('&')) {
            at++;
            DNode next;
            if (!unary(&next)) return false;
            n->kids.push_back(next);
        }
        return true;
    }
    bool unary(DNode* n) {
        if (at >= t.size()) return false;
        const DTok& k = t[at];
        if (k.kind == '!') {
            at++;
            n->kind = DNode::kNot;
            n->kids.resize(1);
            return unary(&n->kids[0]);
        }
        if (k.kind == 't') {   // toggle(name)
            at++;
            if (!more('(')) return false;
            at++;
            if (!more('n')) return false;
            n->kind = DNode::kToggle;
            n->name = t[at++].text;
            if (!more(')')) return false;
            at++;
            return true;
        }
        if (k.kind == '@') {   // @(a+b+...)
            at++;
            n->kind = DNode::kHotkey;
            for (;;) {
                if (!more('n')) return false;
                DNode in;
                in.name = t[at++].text;
                n->kids.push_back(in);
                if (more(')')) { at++; return true; }
                if (!more('+')) return false;
                at++;
            }
        }
        if (k.kind == '(') {
            at++;
            if (!orExpr(n) || !more(')')) return false;
            at++;
            return true;
        }
        if (k.kind == 'n') {
            n->kind = DNode::kIn;
            n->name = k.text;
            at++;
            return true;
        }
        return false;
    }
};

// One alternative: what is pressed (in source order), toggles turned on, a hotkey chord, and the
// guards (!x: left out of the panel, which shows how to press it, not when it is held back).
struct DAlt {
    std::vector<Input> plain, toggles, hotkey, guards;
    bool guardsSimple = true;   // every guard is one input
};

bool dolphinAlts(const DNode& n, std::vector<DAlt>* alts) {
    if (n.kind == DNode::kOr) {
        for (const auto& k : n.kids)
            if (!dolphinAlts(k, alts)) return false;
        return true;
    }
    DAlt a;
    std::vector<const DNode*> terms;
    std::vector<const DNode*> todo{&n};
    while (!todo.empty()) {   // the terms of nested ands, in order
        const DNode* x = todo.front();
        todo.erase(todo.begin());
        if (x->kind == DNode::kAnd) {
            std::vector<const DNode*> kids;
            for (const auto& k : x->kids) kids.push_back(&k);
            todo.insert(todo.begin(), kids.begin(), kids.end());
        } else {
            terms.push_back(x);
        }
    }
    for (const DNode* x : terms) {
        switch (x->kind) {
            case DNode::kIn: a.plain.push_back(dolphinInput(x->name)); break;
            case DNode::kToggle: a.toggles.push_back(dolphinInput(x->name)); break;
            case DNode::kHotkey:
                if (terms.size() != 1) return false;
                for (const auto& k : x->kids) a.hotkey.push_back(dolphinInput(k.name));
                break;
            case DNode::kNot:
                if (x->kids[0].kind == DNode::kIn) a.guards.push_back(dolphinInput(x->kids[0].name));
                else a.guardsSimple = false;
                break;
            default: return false;   // an alternative inside a held combination
        }
    }
    alts->push_back(a);
    return true;
}

// LTRIGGER with BRAKE, RTRIGGER with GAS: one trigger (Dolphin's own Android pad profile writes the
// analog triggers so).
bool oneTrigger(const std::vector<Input>& ins, Input* out) {
    Input first;
    for (Input in : ins) {
        if (in == Input::axis(aaxis::kBrake, 1)) in = Input::axis(aaxis::kLTrigger, 1);
        if (in == Input::axis(aaxis::kGas, 1)) in = Input::axis(aaxis::kRTrigger, 1);
        if (in.kind != Input::kAxis || in.dir != 1 || (in.code != aaxis::kLTrigger && in.code != aaxis::kRTrigger) ||
            (!first.none() && !(first == in)))
            return false;
        first = in;
    }
    *out = first;
    return !first.none();
}

}  // namespace

void dolphinExpression(const std::string& expr, EmuBind* b) {
    std::vector<DTok> toks;
    DNode root;
    std::vector<DAlt> alts;
    // b may hold another key's inputs already (a trigger's button and axis): only this one's are undone.
    const size_t in0 = b->in.size(), combos0 = b->combos.size();
    DParser parser{toks};
    if (!dolphinTokens(expr, &toks) || toks.empty() || !parser.orExpr(&root) || parser.at != toks.size() ||
        !dolphinAlts(root, &alts)) {
        b->in.push_back(Input::other(expr));
        b->note = "advanced";
        return;
    }
    for (const auto& a : alts) {
        Input trig;
        if (!a.hotkey.empty()) {
            std::vector<ChordPart> c;
            for (const auto& in : a.hotkey) c.push_back({{in}, false});
            if (std::none_of(a.hotkey.begin(), a.hotkey.end(), [](const Input& i) { return i.none(); })) b->combos.push_back(c);
        } else if (a.plain.empty() && a.toggles.empty()) {
            // !x alone (a pointer hidden unless x is held): shown as "Shown while x held".
            if (alts.size() != 1 || !a.guardsSimple || a.guards.size() != 1) {
                b->in.erase(b->in.begin() + (ptrdiff_t)std::min(in0, b->in.size()), b->in.end());
                b->combos.erase(b->combos.begin() + (ptrdiff_t)combos0, b->combos.end());
                b->in.push_back(Input::other(expr));
                b->note = "advanced";
                return;
            }
            addIn(&b->in, a.guards[0]);
            b->keysFormat = "Shown while %s held";
        } else if (a.toggles.empty() && a.plain.size() == 1) {
            addIn(&b->in, a.plain[0]);
        } else if (a.toggles.empty() && oneTrigger(a.plain, &trig)) {
            addIn(&b->in, trig);
        } else {
            // Held together: the toggles, then the modifiers, then what the row is about (the first
            // input written): `Axis 14-` & `Button R1` reads "R1 + Right stick Up".
            std::vector<ChordPart> c;
            for (const auto& in : a.toggles) c.push_back({{in}, true});
            for (size_t i = 1; i < a.plain.size(); i++) c.push_back({{a.plain[i]}, false});
            if (!a.plain.empty()) c.push_back({{a.plain[0]}, false});
            if (std::none_of(c.begin(), c.end(), [](const ChordPart& p) { return p.any[0].none(); })) b->combos.push_back(c);
        }
    }
}

namespace {

// The labels a Wii game's rows get (wiibmap53): the user's (NanoButtonLabels.h) and Thimsy's shipped
// actions for the game (games.json), each by the Dolphin key, an alias, or the group.
struct WiiLabels {
    labels::LabelMap user, shipped;
    std::string shippedOf(const std::string& control, const std::vector<std::string>& aliases = {}) const {
        const std::string* v = labels::lookup(shipped, control, aliases);
        return v ? *v : std::string();
    }
    // A key of a motion row whose label id is group: the user's label of the key, of the group, then
    // Thimsy's of the key, of the group (NanoButtonLabels.h's order).
    std::string shownOf(const std::string& key, const std::string& group) const {
        for (const labels::LabelMap* m : {&user, &shipped})
            for (const std::string& k : {key, group}) {
                auto it = m->find(k);
                if (it != m->end() && !it->second.empty()) return it->second;
            }
        return std::string();
    }
};

// "Swing" + "Swing/Forward" -> "Swing forward"; "Nunchuk swing" + "Nunchuk/Tilt/Left" -> "Nunchuk tilt
// left" (the group's English name and the direction's word).
std::string splitRowName(const std::string& name, const std::string& key) {
    const std::string dir = key.substr(key.find_last_of('/') + 1);
    std::string w = dir;
    if (dir == "Backward") w = "back";
    for (char& c : w) c = (char)tolower((unsigned char)c);
    return name + " " + w;
}

// Text rows for a motion group (the pointer's four directions, a shake's three axes): one row, any of
// the group's inputs, its combinations with the same held parts folded into one ("R1 + Right stick").
// Nothing when the group binds nothing. control: the row's label id (the group, "Swing", or the one key
// of a one-key row). With labels, the bound keys are told apart by what they do (wiibmap53): keys with
// another label than the group's get rows of their own ("Swing forward | R3 | Thrust").
void dolphinMotionRow(ReadResult* res, const std::map<std::string, std::string>& sec, const char* name,
                      std::initializer_list<const char*> keys, const std::string& control = std::string(),
                      const WiiLabels* wl = nullptr) {
    struct Part {
        std::string label;              // shown (user, else shipped)
        std::vector<std::string> keys;  // bound keys with that label, in order
    };
    std::vector<Part> parts;
    const std::string groupLabel = wl ? wl->shownOf(control, control) : std::string();
    for (const char* k : keys) {
        auto it = sec.find(k);
        if (it == sec.end() || trim(it->second).empty()) continue;
        const std::string l = wl ? wl->shownOf(k, control) : std::string();
        auto p = std::find_if(parts.begin(), parts.end(), [&](const Part& x) { return x.label == l; });
        if (p == parts.end()) parts.push_back({l, {}}), p = parts.end() - 1;
        p->keys.push_back(k);
    }
    for (const Part& part : parts) {
        EmuBind row;
        const bool own = parts.size() == 1 || part.label == groupLabel;
        row.name = own ? std::string(name) : splitRowName(name, part.keys[0]);
        row.control = own ? control : part.keys[0];
        if (!own) row.aliases.assign(part.keys.begin() + 1, part.keys.end());
        // Thimsy's label: the group's, or (one part) what its keys share ("Swing/Down" alone bound).
        if (wl) {
            row.label = wl->shippedOf(row.control, row.aliases);
            if (row.label.empty() && own) {
                std::string common = wl->shippedOf(part.keys[0]);
                for (const auto& k : part.keys) if (wl->shippedOf(k) != common) common.clear();
                row.label = common;
            }
        }
        bool advanced = false;
        for (const auto& k : part.keys) {
            EmuBind one;
            dolphinExpression(sec.at(k), &one);
            if (one.note == "advanced") advanced = true;
            for (const auto& in : one.in) addIn(&row.in, in);
            if (!one.keysFormat.empty()) row.keysFormat = one.keysFormat;
            for (const auto& c : one.combos) {
                bool merged = false;
                for (auto& have : row.combos) {
                    if (have.size() != c.size()) continue;
                    bool same = true;
                    for (size_t i = 0; i + 1 < c.size() && same; i++)
                        same = have[i].toggle == c[i].toggle && have[i].any == c[i].any;
                    if (!same || have.back().toggle != c.back().toggle) continue;
                    for (const auto& in : c.back().any) addIn(&have.back().any, in);
                    merged = true;
                    break;
                }
                if (!merged) row.combos.push_back(c);
            }
        }
        if (advanced) row.note = "advanced";
        if (!row.in.empty() || !row.combos.empty()) res->binds.push_back(row);
    }
}

// An orientation switch: its hotkey, or the setting itself bound to an expression (Thimsy Mario
// Galaxy: Options/Upright Wiimote = toggle(`Button L3`)), where toggle(x) reads as x, like the hotkey.
// A plain True or False is no switch.
void dolphinOptionRow(ReadResult* res, const std::map<std::string, std::string>& sec, const char* name,
                      const char* hotkey, const char* option, const WiiLabels* wl = nullptr) {
    dolphinMotionRow(res, sec, name, {hotkey}, option, wl);
    for (auto& b : res->binds)
        if (b.name == name && b.control == option) b.aliases = {hotkey};
    auto it = sec.find(option);
    if (it == sec.end()) return;
    const std::string v = trim(it->second);
    std::string l = v;
    for (char& c : l) c = (char)tolower((unsigned char)c);
    char* end = nullptr;
    strtod(v.c_str(), &end);
    if (v.empty() || l == "true" || l == "false" || (end && *end == '\0')) return;
    EmuBind one;
    dolphinExpression(v, &one);
    std::vector<std::vector<ChordPart>> combos;
    for (const auto& c : one.combos) {
        if (c.size() == 1 && c[0].toggle) {
            for (const auto& in : c[0].any) addIn(&one.in, in);
        } else {
            combos.push_back(c);
        }
    }
    one.combos = combos;
    if (one.in.empty() && one.combos.empty()) return;
    EmuBind* row = nullptr;
    for (auto& b : res->binds)
        if (b.name == name) row = &b;
    if (!row) {
        res->binds.emplace_back();
        row = &res->binds.back();
        row->name = name;
        row->control = option;
        row->aliases = {hotkey};
        if (wl) row->label = wl->shippedOf(option, row->aliases);
    }
    for (const auto& in : one.in) addIn(&row->in, in);
    for (const auto& c : one.combos) row->combos.push_back(c);
    if (one.note == "advanced") row->note = "advanced";
}

// The GameCube pad's binds (GCPadNew.ini [GCPad1] or a pad profile); true when any is bound. Their
// label ids are "GCPad/" + the key, never a Wii Remote's (wiibmap53).
bool gcBinds(const std::map<std::string, std::string>& section, std::vector<EmuBind>* binds) {
    static const std::pair<const char*, const char*> kGc[] = {
        {"Buttons/A", "btn-a"}, {"Buttons/B", "btn-b"}, {"Buttons/X", "btn-x"}, {"Buttons/Y", "btn-y"},
        {"Buttons/Z", "btn-z"}, {"Buttons/Start", "btn-start"}, {"Triggers/L", "btn-l"}, {"Triggers/R", "btn-r"},
        {"Triggers/L-Analog", "btn-l"}, {"Triggers/R-Analog", "btn-r"},
        {"Main Stick/Up", "stick-l:up"}, {"Main Stick/Down", "stick-l:down"}, {"Main Stick/Left", "stick-l:left"},
        {"Main Stick/Right", "stick-l:right"}, {"C-Stick/Up", "stick-r:up"}, {"C-Stick/Down", "stick-r:down"},
        {"C-Stick/Left", "stick-r:left"}, {"C-Stick/Right", "stick-r:right"},
        {"D-Pad/Up", "dpad-up"}, {"D-Pad/Down", "dpad-down"}, {"D-Pad/Left", "dpad-left"}, {"D-Pad/Right", "dpad-right"}};
    bool any = false;
    for (const auto& k : kGc) {
        EmuBind* b = bindFor(binds, k.second);
        const std::string id = std::string("GCPad/") + k.first;
        if (b->control.empty()) b->control = id;
        else if (b->control != id) b->aliases.push_back(id);
        auto it = section.find(k.first);
        if (it == section.end() || trim(it->second).empty()) continue;
        dolphinExpression(it->second, b);
        any = any || !b->in.empty() || !b->combos.empty();
    }
    return any;
}

// Anchored rows of a Wii section: key -> anchor.
// Each row's label id is its Dolphin key (wiibmap53), a second key on the same anchor an alias
// ("Classic/Triggers/L-Analog"); a bound row gets Thimsy's action for the game.
bool wiiBinds(const std::map<std::string, std::string>& section, const std::pair<const char*, const char*>* table,
              size_t n, std::vector<EmuBind>* binds, const WiiLabels* wl = nullptr) {
    bool any = false;
    for (size_t i = 0; i < n; i++) {
        EmuBind* b = bindFor(binds, table[i].second);
        if (b->control.empty()) b->control = table[i].first;
        else if (b->control != table[i].first) b->aliases.push_back(table[i].first);
        auto it = section.find(table[i].first);
        if (it == section.end() || trim(it->second).empty()) continue;
        dolphinExpression(it->second, b);
        any = any || !b->in.empty() || !b->combos.empty();
    }
    if (wl)
        for (auto& b : *binds)
            if (!b.control.empty() && (!b.in.empty() || !b.combos.empty())) b.label = wl->shippedOf(b.control, b.aliases);
    return any;
}

// Thimsy's Wii table (games.json in dataDir, wiictl53) for a game: its actions (wiibmap53: [{"control",
// "action", "basis"}]) and the kind of layout they are for, from the table's profile ("default": Thimsy
// Nunchuk): the extension and whether the remote is held sideways. False when the game is not in it.
struct WiiTableGame {
    labels::LabelMap actions;
    std::string ext = "None";
    bool sideways = false;
};
bool iniTrue(const std::map<std::string, std::string>& s, const char* key);
bool readRealFile(const std::string& path, std::string* out, size_t max) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && (uint64_t)st.st_size <= max;
    out->clear();
    char buf[16384];
    while (ok) {
        const ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { ok = n == 0; break; }
        out->append(buf, (size_t)n);
        ok = out->size() <= max;
    }
    close(fd);
    return ok;
}
bool wiiTableGame(const std::string& dataDir, const std::string& id3, WiiTableGame* out) {
    std::string json;
    njson::Value v;
    if (dataDir.empty() || id3.size() != 3 || !readRealFile(dataDir + "/games.json", &json, 1u << 20) ||
        !njson::parse(json, &v) || !v.isObject())
        return false;
    const njson::Value* games = v.find("games");
    const njson::Value* game = nullptr;
    if (games && games->isArray())
        for (const auto& g : games->arr)
            if (g.isObject() && g.getString("id3") == id3) game = &g;
    if (!game) return false;
    std::string profile = game->getString("profile");
    if (profile == "default") profile = "Thimsy Nunchuk";
    std::string file;
    if (const njson::Value* ps = v.find("profiles"); ps && ps->isArray())
        for (const auto& p : ps->arr)
            if (p.isObject() && p.getString("name") == profile) file = p.getString("file");
    std::string text;
    if (file.empty() || file.find("..") != std::string::npos || !readRealFile(dataDir + "/" + file, &text, 256u << 10))
        return false;
    const Ini pi = parseIni(text);
    auto sec = pi.find("Profile");
    if (sec == pi.end()) return false;
    auto e = sec->second.find("Extension");
    out->ext = e == sec->second.end() || trim(e->second).empty() ? "None" : trim(e->second);
    out->sideways = iniTrue(sec->second, "Options/Sideways Wiimote");
    if (const njson::Value* acts = game->find("actions"); acts && acts->isArray())
        for (const auto& a : acts->arr) {
            if (!a.isObject()) continue;
            // Owner question wiibmap53 Q7: the actions still to be checked on the Cube ("estimate") wait.
            if (a.getString("basis") == "estimate") continue;
            const std::string c = a.getString("control"), t = labels::cleanLabel(a.getString("action"));
            if (!c.empty() && !t.empty() && !out->actions.count(c)) out->actions[c] = t;
        }
    return true;
}

bool iniTrue(const std::map<std::string, std::string>& s, const char* key) {
    auto it = s.find(key);
    if (it == s.end()) return false;
    std::string v = trim(it->second);
    for (char& c : v) c = (char)tolower((unsigned char)c);
    return v == "true" || v == "1";
}

// "Device = Android/<id>/<name>": binds made for another pad don't apply to this one.
void dolphinDevice(const ReaderEnv& env, const std::map<std::string, std::string>& section, ReadResult* res) {
    auto dv = section.find("Device");
    const std::string device = dv == section.end() ? std::string() : dv->second;
    const size_t slash = device.find('/', device.find('/') + 1);
    const std::string devName = slash == std::string::npos ? std::string() : device.substr(slash + 1);
    if (devName.empty() || env.dev.name.empty() || devName == env.dev.name) return;
    res->notes.push_back("Bound to " + devName);
    for (auto& b : res->binds)
        if (!b.in.empty() || !b.combos.empty()) {
            b.in = {Input::other(devName)};
            b.combos.clear();
            b.keysFormat.clear();
        }
}

}  // namespace

DolphinDisc dolphinDisc(const ReaderEnv& env, const std::string& romPathIn, const std::string& systemId) {
    DolphinDisc d;
    std::string sys = systemId;
    for (char& c : sys) c = (char)tolower((unsigned char)c);
    auto extOf = [](const std::string& p) {
        const size_t dot = p.find_last_of('.'), slash = p.find_last_of('/');
        std::string e = dot == std::string::npos || (slash != std::string::npos && dot < slash) ? std::string() : p.substr(dot);
        for (char& c : e) c = (char)tolower((unsigned char)c);
        return e;
    };
    std::string romPath = romPathIn;
    std::string ext = extOf(romPath);
    if (ext == ".m3u") {   // a playlist (a menu's focus): its first disc, beside it unless the line is absolute
        std::string list;
        romPath.clear();
        if (readSmallFile(env, romPathIn, 16u << 10, &list)) {
            size_t from = 0;
            while (from < list.size()) {
                const size_t nl = list.find('\n', from);
                std::string l = trim(list.substr(from, nl == std::string::npos ? std::string::npos : nl - from));
                from = nl == std::string::npos ? list.size() : nl + 1;
                if (l.size() >= 3 && (uint8_t)l[0] == 0xEF && (uint8_t)l[1] == 0xBB && (uint8_t)l[2] == 0xBF) l = l.substr(3);
                if (l.empty() || l[0] == '#') continue;
                romPath = l[0] == '/' ? l : romPathIn.substr(0, romPathIn.find_last_of('/') + 1) + l;
                break;
            }
        }
        ext = extOf(romPath);
    }
    auto u32 = [](const std::string& b, size_t o) {
        return (uint32_t)(uint8_t)b[o] << 24 | (uint32_t)(uint8_t)b[o + 1] << 16 | (uint32_t)(uint8_t)b[o + 2] << 8 |
               (uint32_t)(uint8_t)b[o + 3];
    };
    auto le = [](const std::string& b, size_t o, int n) {
        uint64_t v = 0;
        for (int i = n - 1; i >= 0; i--) v = v << 8 | (uint8_t)b[o + (size_t)i];
        return v;
    };
    std::string head;
    if (!romPath.empty() && ext != ".wad" && readAt(env, romPath, 0, 4, &head)) {
        // Where the disc's own header is: RVZ and WIA keep a copy at 0x58, WBFS at 0x200, CISO at 0x8000;
        // a GCZ has it in its first block (zlib, or stored when that did not shrink it).
        uint64_t off = 0;
        std::string h;
        bool have = false;
        if (head == std::string("RVZ\x01", 4) || head == std::string("WIA\x01", 4)) off = 0x58;
        else if (head == "WBFS") off = 0x200;
        else if (head == "CISO") off = 0x8000;
        else if (head == std::string("\x01\xC0\x0B\xB1", 4)) {
            // GCZ (Dolphin's CompressedBlob.h): magic, sub type, compressed size (u64), data size (u64),
            // block size (u32), blocks (u32); then each block's offset (u64, the top bit: stored), each
            // block's hash (u32), the blocks.
            std::string gh, ptr;
            if (readAt(env, romPath, 0, 0x20, &gh)) {
                const uint64_t compressed = le(gh, 8, 8), blockSize = le(gh, 0x18, 4), blocks = le(gh, 0x1C, 4);
                if (blocks > 0 && blocks < (1u << 26) && blockSize >= 0x80 &&
                    readAt(env, romPath, 0x20, blocks > 1 ? 16 : 8, &ptr)) {
                    const uint64_t first = le(ptr, 0, 8), stored = first >> 63, at = first & ~(1ull << 63);
                    const uint64_t data = 0x20 + blocks * 12;
                    const uint64_t end = blocks > 1 ? (le(ptr, 8, 8) & ~(1ull << 63)) : compressed;
                    if (stored) {
                        off = data + at;
                    } else if (end > at && end - at <= (256u << 10)) {
                        std::string z;
                        if (readAt(env, romPath, data + at, (size_t)(end - at), &z)) {
                            h.assign(0x80, '\0');
                            z_stream zs{};
                            zs.next_in = (Bytef*)z.data();
                            zs.avail_in = (uInt)z.size();
                            zs.next_out = (Bytef*)&h[0];
                            zs.avail_out = (uInt)h.size();
                            if (inflateInit(&zs) == Z_OK) {
                                const int rc = inflate(&zs, Z_SYNC_FLUSH);
                                have = (rc == Z_OK || rc == Z_STREAM_END) && zs.avail_out == 0;
                                inflateEnd(&zs);
                            }
                        }
                    }
                }
            }
            if (!have && off == 0) head.clear();   // not readable: by the system's name
        }
        if (have || (!head.empty() && (readAt(env, romPath, off, 0x80, &h) || readAt(env, romPath, off, 0x20, &h)))) {
            const bool wii = u32(h, 0x18) == 0x5D1C9EA3u, gc = u32(h, 0x1C) == 0xC2339F3Du;
            const std::string id = h.substr(0, 6);
            if (std::all_of(id.begin(), id.end(), [](char c) { return isalnum((unsigned char)c); })) {
                d.id6 = id;
                d.rev = (uint8_t)h[7];
                if (wii || gc) {
                    d.isWii = wii;
                    d.isGc = !wii;
                    return d;
                }
            }
        }
    }
    d.isWii = ext == ".wad" || sys.find("wii") != std::string::npos;
    d.isGc = !d.isWii;
    return d;
}

std::vector<std::string> dolphinGameInis(const DolphinDisc& d) {
    std::vector<std::string> out;
    if (d.id6.size() != 6) return out;
    out.push_back(d.id6.substr(0, 1) + ".ini");
    out.push_back(d.id6.substr(0, 3) + ".ini");
    out.push_back(d.id6 + ".ini");
    out.push_back(d.id6 + "r" + std::to_string(d.rev) + ".ini");
    return out;
}

ReadResult readDolphin(const ReaderEnv& env, const Context& ctx) {
    ReadResult res;
    res.emulatorName = "Dolphin";
    const DolphinDisc disc = dolphinDisc(env, ctx.romPath, ctx.systemId);
    // Dolphin started outside Nano (its own game list), or after a launch with no record of the game:
    // Wii Remote 1 first (nearly every Wii game reads it), the GameCube pad a view of its own.
    const bool unknown = ctx.gameUnknown && ctx.romPath.empty();
    // The game's labels (wiibmap53): its key ("dolphin:<id3>", every region of the game), the user's
    // labels, which split the motion rows, and below Thimsy's actions for a Wii game in the table.
    WiiLabels wl;
    res.gameKey = !disc.id6.empty() && ctx.kind == Context::kGame && !unknown ? "dolphin:" + disc.id6.substr(0, 3)
                                                                              : labels::gameKey(env, ctx, nullptr);
    if (!res.gameKey.empty() && env.labelsFor) wl.user = env.labelsFor(res.gameKey);
    res.userLabels = wl.user;
    res.userLabelsRead = true;
    const bool wii = disc.isWii || unknown;
    res.console = wii ? "wii" : "gc";
    std::string dir;
    std::string text;
    std::string unread;   // a controller file that is there but could not be read
    for (const char* d : {"/storage/emulated/0/Android/data/org.dolphinemu.dolphinemu/files/Config",
                          "/storage/emulated/0/dolphin-emu/Config"}) {
        std::string t;
        const std::string f = std::string(d) + (wii ? "/WiimoteNew.ini" : "/GCPadNew.ini");
        if (readMovedAppFile(env, f, &t, appdef::kMaxSettingsFile)) {
            dir = d;
            text = t;
            break;
        }
        if (unread.empty() && settingsUnread(env, throughMoveLinks(env, f))) unread = f;
    }
    if (dir.empty() && !unread.empty()) return settingsUnreadResult(res, "Dolphin");
    std::map<std::string, std::string> section, gcSection, controls, core;
    if (!dir.empty()) {
        const Ini ini = parseIni(text);
        auto s = ini.find(wii ? "Wiimote1" : "GCPad1");
        if (s != ini.end()) section = s->second;
        // The game's settings, layered as Dolphin layers them (the last wins). A user's <ID6>.ini
        // comes after Thimsy's 3-letter file.
        const std::string base = dir.substr(0, dir.rfind('/'));   // safePath refuses ".."
        for (const auto& name : dolphinGameInis(disc)) {
            std::string gs;
            // Cheat codes are kept in these too, and take more than any settings do.
            if (!readMovedAppFile(env, base + "/GameSettings/" + name, &gs, appdef::kMaxSettingsFile)) continue;
            const Ini gi = parseIni(gs);
            if (auto c = gi.find("Controls"); c != gi.end())
                for (const auto& kv : c->second) controls[kv.first] = kv.second;
            if (auto c = gi.find("Core"); c != gi.end())
                for (const auto& kv : c->second) core[kv.first] = kv.second;
        }
        // A game's profile replaces the section.
        const std::string prof = controls.count(wii ? "WiimoteProfile1" : "PadProfile1") ? controls[wii ? "WiimoteProfile1" : "PadProfile1"] : "";
        std::string pt;
        if (safeName(prof) &&
            readMovedAppFile(env, dir + "/Profiles/" + (wii ? "Wiimote/" : "GCPad/") + prof + ".ini", &pt, 256u << 10)) {
            const Ini pi = parseIni(pt);
            auto p = pi.find("Profile");
            if (p != pi.end()) {
                section = p->second;
                res.notes.push_back("Game profile: " + prof);
            }
        }
        // The GameCube pad in a Wii game: only when the user plugged it in for the game (SIDevice0 6), or
        // the game is not known (a GameCube game then reads it).
        if (wii && (unknown || (core.count("SIDevice0") && trim(core["SIDevice0"]) == "6"))) {
            std::string gt;
            if (readMovedAppFile(env, dir + "/GCPadNew.ini", &gt, appdef::kMaxSettingsFile)) {
                const Ini gi = parseIni(gt);
                if (auto g = gi.find("GCPad1"); g != gi.end()) gcSection = g->second;
            }
            const std::string pp = controls.count("PadProfile1") ? controls["PadProfile1"] : "";
            std::string ppt;
            if (safeName(pp) && readMovedAppFile(env, dir + "/Profiles/GCPad/" + pp + ".ini", &ppt, 256u << 10)) {
                const Ini pi = parseIni(ppt);
                if (auto p = pi.find("Profile"); p != pi.end()) gcSection = p->second;
            }
        }
    }

    if (!wii) {
        if (!gcBinds(section, &res.binds)) {
            // Dolphin on Android binds no pad buttons by default (GCPadEmu.cpp LoadDefaults).
            res.source = Source::kNotMapped;
            res.notMappedWhere = "Dolphin > Settings > GameCube Input";
            return res;
        }
        res.source = Source::kConfig;
        dolphinDevice(env, section, &res);
        return res;
    }

    // ---- the Wii Remote ----
    if (ctx.romPath.empty()) res.headerNotes.push_back("Game not known: Dolphin's global settings shown");
    const std::string source = section.count("Source") ? trim(section["Source"]) : "1";
    std::string ext = section.count("Extension") ? trim(section["Extension"]) : "None";
    if (ext.empty()) ext = "None";
    const bool sideways = iniTrue(section, "Options/Sideways Wiimote");
    // Thimsy's actions for the game (games.json "actions", wiibmap53): what each Wii control does in it.
    // They are for the kind of layout of Thimsy's profile for the game (its extension, the remote held
    // sideways or not); in another kind (the user's own Classic layout for a Nunchuk game, Wii Layouts
    // off for a sideways game) the controls do other things, so they are left out and the header says so.
    WiiTableGame tg;
    if (!unknown && disc.isWii && disc.id6.size() >= 3 && wiiTableGame(env.wiiDataDir, disc.id6.substr(0, 3), &tg) &&
        !tg.actions.empty()) {
        if (tg.ext == ext && tg.sideways == sideways) wl.shipped = tg.actions;
        else res.headerNotes.push_back("In-game actions are for Thimsy's layout for this game");
    }
    if (ext == "Nunchuk") {
        res.drawing = "wii";
        res.headerNotes.push_back("Extension: Nunchuk");
    } else if (ext == "Classic") {
        res.drawing = "wii_classic";
        res.headerNotes.push_back("Classic Controller");
    } else if (ext == "None") {
        res.drawing = sideways ? "wii_sideways" : "wii_remote";
        if (sideways) res.headerNotes.push_back("Wii Remote held sideways");
    } else {
        res.tableOnly = true;   // a guitar, drums, a balance board ...: no drawing of it
        res.headerNotes.push_back("Extension: " + ext);
    }
    if (source == "2") {   // a real Wii Remote over Bluetooth: nothing of the pad's
        res.source = Source::kConfig;
        res.drawing = "wii_remote";
        res.tableOnly = false;
        res.headerNotes.push_back("Real Wii Remote (Bluetooth)");
        return res;
    }
    static const std::pair<const char*, const char*> kRemote[] = {
        {"Buttons/A", "btn-a"}, {"Buttons/B", "btn-b"}, {"Buttons/1", "btn-1"}, {"Buttons/2", "btn-2"},
        {"Buttons/-", "btn-minus"}, {"Buttons/+", "btn-plus"}, {"Buttons/Home", "btn-home"},
        {"D-Pad/Up", "dpad-up"}, {"D-Pad/Down", "dpad-down"}, {"D-Pad/Left", "dpad-left"}, {"D-Pad/Right", "dpad-right"}};
    static const std::pair<const char*, const char*> kNunchuk[] = {
        {"Nunchuk/Buttons/C", "btn-c"}, {"Nunchuk/Buttons/Z", "btn-z"}, {"Nunchuk/Stick/Up", "stick-l:up"},
        {"Nunchuk/Stick/Down", "stick-l:down"}, {"Nunchuk/Stick/Left", "stick-l:left"},
        {"Nunchuk/Stick/Right", "stick-l:right"}};
    static const std::pair<const char*, const char*> kClassic[] = {
        {"Classic/Buttons/A", "btn-a"}, {"Classic/Buttons/B", "btn-b"}, {"Classic/Buttons/X", "btn-x"},
        {"Classic/Buttons/Y", "btn-y"}, {"Classic/Buttons/ZL", "btn-zl"}, {"Classic/Buttons/ZR", "btn-zr"},
        {"Classic/Buttons/-", "btn-minus"}, {"Classic/Buttons/+", "btn-plus"}, {"Classic/Buttons/Home", "btn-home"},
        {"Classic/Triggers/L", "btn-l"}, {"Classic/Triggers/L-Analog", "btn-l"}, {"Classic/Triggers/R", "btn-r"},
        {"Classic/Triggers/R-Analog", "btn-r"},
        {"Classic/Left Stick/Up", "stick-l:up"}, {"Classic/Left Stick/Down", "stick-l:down"},
        {"Classic/Left Stick/Left", "stick-l:left"}, {"Classic/Left Stick/Right", "stick-l:right"},
        {"Classic/Right Stick/Up", "stick-r:up"}, {"Classic/Right Stick/Down", "stick-r:down"},
        {"Classic/Right Stick/Left", "stick-r:left"}, {"Classic/Right Stick/Right", "stick-r:right"},
        {"Classic/D-Pad/Up", "dpad-up"}, {"Classic/D-Pad/Down", "dpad-down"}, {"Classic/D-Pad/Left", "dpad-left"},
        {"Classic/D-Pad/Right", "dpad-right"}};
    bool any = false;
    if (ext == "Classic") {
        any = wiiBinds(section, kClassic, sizeof(kClassic) / sizeof(kClassic[0]), &res.binds, &wl);
    } else {
        any = wiiBinds(section, kRemote, sizeof(kRemote) / sizeof(kRemote[0]), &res.binds, &wl);
        if (ext == "Nunchuk") any = wiiBinds(section, kNunchuk, sizeof(kNunchuk) / sizeof(kNunchuk[0]), &res.binds, &wl) || any;
    }
    // The motions, as text rows (only the groups something binds).
    const size_t anchored = res.binds.size();
    if (ext != "Classic") {
        // Each group's label id is the group ("IR" the pointer), a one-key row's its key (wiibmap53).
        dolphinMotionRow(&res, section, "Pointer", {"IR/Up", "IR/Down", "IR/Left", "IR/Right"}, "IR", &wl);
        dolphinMotionRow(&res, section, "Hide pointer", {"IR/Hide"}, "IR/Hide", &wl);
        dolphinMotionRow(&res, section, "Recenter pointer", {"IR/Recenter"}, "IR/Recenter", &wl);
        dolphinMotionRow(&res, section, "Shake", {"Shake/X", "Shake/Y", "Shake/Z"}, "Shake", &wl);
        dolphinMotionRow(&res, section, "Swing", {"Swing/Up", "Swing/Down", "Swing/Left", "Swing/Right", "Swing/Forward",
                                                  "Swing/Backward"}, "Swing", &wl);
        dolphinMotionRow(&res, section, "Tilt", {"Tilt/Forward", "Tilt/Backward", "Tilt/Left", "Tilt/Right"}, "Tilt", &wl);
        dolphinMotionRow(&res, section, "Tilt modifier", {"Tilt/Modifier"}, "Tilt/Modifier", &wl);
        if (ext == "Nunchuk") {
            dolphinMotionRow(&res, section, "Nunchuk shake", {"Nunchuk/Shake/X", "Nunchuk/Shake/Y", "Nunchuk/Shake/Z"},
                             "Nunchuk/Shake", &wl);
            dolphinMotionRow(&res, section, "Nunchuk swing", {"Nunchuk/Swing/Up", "Nunchuk/Swing/Down", "Nunchuk/Swing/Left",
                                                              "Nunchuk/Swing/Right", "Nunchuk/Swing/Forward",
                                                              "Nunchuk/Swing/Backward"}, "Nunchuk/Swing", &wl);
            dolphinMotionRow(&res, section, "Nunchuk tilt", {"Nunchuk/Tilt/Forward", "Nunchuk/Tilt/Backward",
                                                             "Nunchuk/Tilt/Left", "Nunchuk/Tilt/Right"}, "Nunchuk/Tilt", &wl);
        }
        dolphinOptionRow(&res, section, "Sideways on/off", "Hotkeys/Sideways Toggle", "Options/Sideways Wiimote", &wl);
        dolphinOptionRow(&res, section, "Upright on/off", "Hotkeys/Upright Toggle", "Options/Upright Wiimote", &wl);
        dolphinMotionRow(&res, section, "Sideways (hold)", {"Hotkeys/Sideways Hold"}, "Hotkeys/Sideways Hold", &wl);
        dolphinMotionRow(&res, section, "Upright (hold)", {"Hotkeys/Upright Hold"}, "Hotkeys/Upright Hold", &wl);
        // The Wii Remote's own motion read from the handheld's sensors (Dolphin's Android default).
        EmuBind motion;
        motion.name = "Motion";
        motion.control = "IMU";
        for (const auto& kv : section)
            if ((kv.first.compare(0, 17, "IMUAccelerometer/") == 0 || kv.first.compare(0, 13, "IMUGyroscope/") == 0) &&
                !trim(kv.second).empty()) {
                EmuBind one;
                dolphinExpression(kv.second, &one);
                for (const auto& in : one.in) addIn(&motion.in, in);
            }
        if (!motion.in.empty()) res.binds.push_back(motion);
    }
    for (size_t i = anchored; i < res.binds.size(); i++)
        // The motion sensor alone is not a mapping: a Wii Remote 1 with Dolphin's defaults is not mapped.
        if (!(res.binds[i].name == "Motion")) any = true;
    if (source == "0" || !any) {
        // A game that is not known, with no Wii Remote but a bound GameCube pad: that pad.
        if (unknown) {
            ReadResult gc;
            gc.emulatorName = res.emulatorName;
            gc.console = "gc";
            gc.headerNotes.push_back("Game not known: Dolphin's global settings shown");
            if (gcBinds(gcSection, &gc.binds)) {
                gc.source = Source::kConfig;
                dolphinDevice(env, gcSection, &gc);
                return gc;
            }
        }
        res.source = Source::kNotMapped;
        res.notMappedWhere = "Dolphin > Settings > Wii Input";
        if (res.tableOnly) {   // not mapped: the Wii Remote's drawing, its controls dimmed
            res.tableOnly = false;
            res.drawing = "wii_remote";
        }
        return res;
    }
    res.source = Source::kConfig;
    dolphinDevice(env, section, &res);
    if (!gcSection.empty()) {
        ReadView v;
        v.title = "GameCube pad";
        v.drawing = "gamecube";
        v.console = "gc";
        if (gcBinds(gcSection, &v.binds)) {
            v.headerNotes.push_back("GameCube pad");
            // Its own Device: binds made for another pad are named so, as the Wii Remote's are.
            ReadResult gc;
            gc.binds.swap(v.binds);
            dolphinDevice(env, gcSection, &gc);
            v.binds.swap(gc.binds);
            v.headerNotes.insert(v.headerNotes.end(), gc.notes.begin(), gc.notes.end());
            res.views.push_back(v);
        }
    }
    return res;
}

// ============================================================================================
// Azahar
// ============================================================================================

namespace {

// Azahar 2127.0 on: one host input for each 3DS button, in [Controls] of config/config.ini in its user
// folder (InputMappingSetting.kt): "engine:gamepad,code:<keycode>" or "engine:gamepad,axis:<axis>,
// threshold:<t>,direction:<1|-1>"; empty is unbound. An axis binding without direction 1 or -1 presses
// nothing (InputMappingManager.register looks axes up by axis and direction), so it is not shown. Only
// [Controls] is read; Azahar's own reader takes these keys from any section, but it always writes them
// there, so this differs only for a hand-edited file. Whether the file has any such binding.
bool readAzaharIni(const std::string& text, ReadResult* res) {
    static const std::pair<const char*, const char*> kSettings[] = {
        {"button_a", "btn-a"}, {"button_b", "btn-b"}, {"button_x", "btn-x"}, {"button_y", "btn-y"},
        {"button_start", "btn-start"}, {"button_select", "btn-select"}, {"button_home", "btn-home"},
        {"button_zl", "btn-zl"}, {"button_zr", "btn-zr"}, {"button_l", "btn-l"}, {"button_r", "btn-r"},
        {"dpad_up", "dpad-up"}, {"dpad_down", "dpad-down"}, {"dpad_left", "dpad-left"}, {"dpad_right", "dpad-right"},
        {"circlepad_up", "stick-l:up"}, {"circlepad_down", "stick-l:down"}, {"circlepad_left", "stick-l:left"},
        {"circlepad_right", "stick-l:right"}, {"cstick_up", "stick-r:up"}, {"cstick_down", "stick-r:down"},
        {"cstick_left", "stick-r:left"}, {"cstick_right", "stick-r:right"}};
    const Ini ini = parseIni(text);
    auto sec = ini.find("Controls");
    if (sec == ini.end()) return false;
    bool any = false;
    for (const auto& s : kSettings) {
        auto kv = sec->second.find(s.first);
        if (kv == sec->second.end()) continue;
        std::map<std::string, std::string> params;
        size_t from = 0;
        const std::string& v = kv->second;
        for (;;) {   // valueFromString: parts split by ',', each key:value
            const size_t comma = v.find(',', from);
            const std::string part = v.substr(from, comma == std::string::npos ? std::string::npos : comma - from);
            const size_t colon = part.find(':');
            if (colon != std::string::npos) params[trim(part.substr(0, colon))] = trim(part.substr(colon + 1));
            if (comma == std::string::npos) break;
            from = comma + 1;
        }
        if (params["engine"] != "gamepad") continue;
        // A hand-made binding with both a code and an axis presses on either (register adds both).
        int code, axis, dir = 0;
        if (parseInt(params["code"], &code)) {
            addIn(&bindFor(&res->binds, s.second)->in, Input::key(code));
            any = true;
        }
        if (parseInt(params["axis"], &axis) && parseInt(params["direction"], &dir) && (dir == 1 || dir == -1)) {
            addIn(&bindFor(&res->binds, s.second)->in, Input::axis(axis, dir));
            any = true;
        }
    }
    return any;
}

}  // namespace

ReadResult readAzahar(const ReaderEnv& env, const Context&) {
    ReadResult res;
    res.emulatorName = "Azahar";
    res.console = "n3ds";
    std::string xml;
    // Its SharedPreferences hold its game list too (a <set name="Games">, about 1 MB for 110 games):
    // read to the settings limit. One that is there but unread says so: without it neither the user
    // folder (config.ini) nor whether 2127 moved the binds is known, so "not mapped" would be a guess.
    if (!readAppFile(env, appdef::kAzaharPrefs, &xml, appdef::kMaxSettingsFile)) {
        xml.clear();
        if (settingsUnread(env, appdef::kAzaharPrefs)) return settingsUnreadResult(res, "Azahar");
    }
    const Prefs p = xml.empty() ? Prefs() : parsePrefs(xml);
    // 2127.0 on: config.ini in the user folder. Its own binds once 2127 has run (it moved the
    // SharedPreferences' ones there: InputMapping_Migrated); before that the SharedPreferences below.
    {
        std::string uri, ini;
        const std::string dir = azaharDir(xml, &uri);
        const std::string iniPath = dir.empty() ? std::string() : dir + "/config/config.ini";
        const bool haveIni = !dir.empty() && readAppFile(env, iniPath, &ini, appdef::kMaxSettingsFile);
        if (!haveIni && settingsUnread(env, iniPath)) return settingsUnreadResult(res, "Azahar");
        if (haveIni || p.get("InputMapping_Migrated") == "true") {
            ReadResult r2127 = res;
            static const char* const kIds[] = {"btn-a", "btn-b", "btn-x", "btn-y", "btn-start", "btn-select",
                                               "btn-home", "btn-zl", "btn-zr", "dpad-up", "dpad-down", "dpad-left",
                                               "dpad-right", "btn-l", "btn-r"};
            for (const char* id : kIds) bindFor(&r2127.binds, id);
            for (const char* st : {"stick-l", "stick-r"})
                for (const char* d : kDirs) bindFor(&r2127.binds, std::string(st) + ":" + d);
            if (haveIni && readAzaharIni(ini, &r2127)) {
                r2127.source = Source::kConfig;
                return r2127;
            }
            if (p.get("InputMapping_Migrated") == "true") {   // moved, and nothing bound
                r2127.source = Source::kNotMapped;
                r2127.notMappedWhere = "Azahar > Settings > Controls > Auto-map";
                return r2127;
            }
        }
    }
    static const std::pair<int, const char*> kButtons[] = {
        {700, "btn-a"}, {701, "btn-b"}, {702, "btn-x"}, {703, "btn-y"}, {704, "btn-start"}, {705, "btn-select"},
        {706, "btn-home"}, {707, "btn-zl"}, {708, "btn-zr"}, {709, "dpad-up"}, {710, "dpad-down"},
        {711, "dpad-left"}, {712, "dpad-right"}, {773, "btn-l"}, {774, "btn-r"}};
    auto buttonId = [&](int guest) -> const char* {
        for (const auto& b : kButtons) if (b.first == guest) return b.second;
        return nullptr;
    };
    for (const auto& b : kButtons) bindFor(&res.binds, b.second);
    for (const char* s : {"stick-l", "stick-r"})
        for (const char* d : kDirs) bindFor(&res.binds, std::string(s) + ":" + d);
    const std::string pre = "InputMapping_HostAxis_";
    bool any = false;
    std::set<std::string> names;
    for (const auto& kv : p.values) names.insert(kv.first);
    for (const auto& kv : p.sets) names.insert(kv.first);
    for (const std::string& name : names) {
        if (name.compare(0, pre.size(), pre) != 0) continue;
        const std::string rest = name.substr(pre.size());
        int host;
        if (parseInt(rest, &host)) {   // a button: keycode -> guest codes
            std::vector<int> guests;
            auto st = p.sets.find(name);
            if (st != p.sets.end()) {
                for (const auto& g : st->second) { int v; if (parseInt(g, &v)) guests.push_back(v); }
            } else {
                int v;
                if (parseInt(p.get(name), &v)) guests.push_back(v);
            }
            for (int g : guests)
                if (const char* id = buttonId(g)) { addIn(&bindFor(&res.binds, id)->in, Input::key(host)); any = true; }
            continue;
        }
        const std::string suffix = "_GuestButton";
        if (rest.size() <= suffix.size() || rest.compare(rest.size() - suffix.size(), suffix.size(), suffix) != 0) continue;
        if (!parseInt(rest.substr(0, rest.size() - suffix.size()), &host)) continue;
        const std::string axisPre = pre + std::to_string(host);
        const int guest = p.getInt(name, -1);
        const int orient = p.getInt(axisPre + "_GuestOrientation", 0);
        const bool inv = p.get(axisPre + "_Inverted") == "true";
        const int neg = inv ? 1 : -1, pos = -neg;
        if (guest == 713 || guest == 718 || guest == 780) {
            const std::string base = guest == 713 ? "stick-l:" : guest == 718 ? "stick-r:" : "dpad-";
            const std::string a = orient ? "up" : "left", b = orient ? "down" : "right";
            addIn(&bindFor(&res.binds, base + a)->in, Input::axis(host, neg));
            addIn(&bindFor(&res.binds, base + b)->in, Input::axis(host, pos));
            any = true;
        } else if (const char* id = buttonId(guest)) {
            addIn(&bindFor(&res.binds, id)->in, Input::axis(host, 1));
            any = true;
        }
    }
    if (!any) {
        res.source = Source::kNotMapped;
        res.notMappedWhere = "Azahar > Settings > Controls > Auto-map";
        return res;
    }
    res.source = Source::kConfig;
    return res;
}

// ============================================================================================
// Flycast
// ============================================================================================

namespace {

void flycastDefaults(ReadResult* res) {
    auto k = [&](const char* id, std::vector<Input> in) { bindFor(&res->binds, id)->in = std::move(in); };
    k("btn-a", {Input::key(akey::kButtonA)});
    k("btn-b", {Input::key(akey::kButtonB)});
    k("btn-x", {Input::key(akey::kButtonX)});
    k("btn-y", {Input::key(akey::kButtonY)});
    k("btn-start", {Input::key(akey::kStart)});
    k("dpad-up", {Input::key(akey::kDpadUp)});
    k("dpad-down", {Input::key(akey::kDpadDown)});
    k("dpad-left", {Input::key(akey::kDpadLeft)});
    k("dpad-right", {Input::key(akey::kDpadRight)});
    k("btn-l", {Input::axis(aaxis::kLTrigger, 1)});
    k("btn-r", {Input::axis(aaxis::kRTrigger, 1)});
    k("stick-l:up", {Input::axis(aaxis::kY, -1)});
    k("stick-l:down", {Input::axis(aaxis::kY, 1)});
    k("stick-l:left", {Input::axis(aaxis::kX, -1)});
    k("stick-l:right", {Input::axis(aaxis::kX, 1)});
    bindFor(&res->binds, "", "Z")->in = {Input::key(akey::kL1)};
    bindFor(&res->binds, "", "C")->in = {Input::key(akey::kR1)};
    res->hotkeys.push_back({"Flycast menu", {Input::key(akey::kSelect)}});
}

const char* flycastAction(const std::string& a, bool* hotkey) {
    static const std::pair<const char*, const char*> kAct[] = {
        {"btn_a", "btn-a"}, {"btn_b", "btn-b"}, {"btn_x", "btn-x"}, {"btn_y", "btn-y"}, {"btn_start", "btn-start"},
        {"btn_dpad1_up", "dpad-up"}, {"btn_dpad1_down", "dpad-down"}, {"btn_dpad1_left", "dpad-left"},
        {"btn_dpad1_right", "dpad-right"}, {"btn_trigger_left", "btn-l"}, {"btn_trigger_right", "btn-r"},
        {"axis_trigger_left", "btn-l"}, {"axis_trigger_right", "btn-r"}, {"btn_analog_up", "stick-l:up"},
        {"btn_analog_down", "stick-l:down"}, {"btn_analog_left", "stick-l:left"}, {"btn_analog_right", "stick-l:right"},
        {"axis_up", "stick-l:up"}, {"axis_down", "stick-l:down"}, {"axis_left", "stick-l:left"},
        {"axis_right", "stick-l:right"}};
    static const std::pair<const char*, const char*> kHot[] = {
        {"btn_menu", "Flycast menu"}, {"btn_fforward", "Fast forward"}, {"btn_quick_save", "Save state"},
        {"btn_jump_state", "Load state"}, {"btn_pause", "Pause"}, {"btn_escape", "Quit Flycast"},
        {"btn_screenshot", "Screenshot"}};
    *hotkey = false;
    for (const auto& k : kAct) if (a == k.first) return k.second;
    for (const auto& k : kHot) if (a == k.first) { *hotkey = true; return k.second; }
    return nullptr;
}

std::string flycastSanitize(std::string n) {
    for (char& c : n) if (strchr("/\\:?*|\"<>", c)) c = '-';
    return n;
}

std::vector<std::string> filesIn(const ReaderEnv& env, const std::string& dir, const std::string& suffix);

// Flycast's SDL defaults for a game controller (upstream DefaultInputMapping(SDL_GameController*),
// the non-arcade branch), in SDL element form. A trigger axis is L/R where the pad has one, else
// its L2/R2 key, else the shoulder; with a trigger of its own the shoulder is Z/C.
void flycastSdlDefaults(const ReaderPaths& p, ReadResult* res) {
    auto k = [&](const char* id, std::vector<Input> in) { bindFor(&res->binds, id)->in = std::move(in); };
    auto has = [](const std::vector<int>& v, int code) {
        return std::find(v.begin(), v.end(), code) != v.end();
    };
    k("btn-a", sdlInputs(Sdl::A));
    k("btn-b", sdlInputs(Sdl::B));
    k("btn-x", sdlInputs(Sdl::X));
    k("btn-y", sdlInputs(Sdl::Y));
    k("btn-start", sdlInputs(Sdl::Start));
    k("dpad-up", sdlInputs(Sdl::DUp));
    k("dpad-down", sdlInputs(Sdl::DDown));
    k("dpad-left", sdlInputs(Sdl::DLeft));
    k("dpad-right", sdlInputs(Sdl::DRight));
    const bool lTrig = has(p.padAbs, kAbsZ) || has(p.padKeys, kBtnTl2);
    const bool rTrig = has(p.padAbs, kAbsRz) || has(p.padKeys, kBtnTr2);
    k("btn-l", has(p.padAbs, kAbsZ) ? std::vector<Input>{Input::evAbs(kAbsZ, 1)}
             : has(p.padKeys, kBtnTl2) ? std::vector<Input>{Input::evKey(kBtnTl2)}
                                       : sdlInputs(Sdl::LShoulder));
    k("btn-r", has(p.padAbs, kAbsRz) ? std::vector<Input>{Input::evAbs(kAbsRz, 1)}
             : has(p.padKeys, kBtnTr2) ? std::vector<Input>{Input::evKey(kBtnTr2)}
                                       : sdlInputs(Sdl::RShoulder));
    k("stick-l:up", {sdlStick(false, true, -1)});
    k("stick-l:down", {sdlStick(false, true, 1)});
    k("stick-l:left", {sdlStick(false, false, -1)});
    k("stick-l:right", {sdlStick(false, false, 1)});
    if (lTrig) bindFor(&res->binds, "", "Z")->in = sdlInputs(Sdl::LShoulder);
    if (rTrig) bindFor(&res->binds, "", "C")->in = sdlInputs(Sdl::RShoulder);
    res->hotkeys.push_back({"Flycast menu", sdlInputs(Sdl::Back)});
    res->hotkeys.push_back({"Service", sdlInputs(Sdl::Guide)});
}

// The binds of a Flycast mapping file, with the file's codes resolved by `resolve` (digital:
// the code before the colon; analog: the code and its sign). False: an older file, defaults shown.
bool flycastMapping(const std::string& text, const std::string& used,
                    const std::function<Input(bool, int, int)>& resolve, ReadResult* res) {
    const Ini ini = parseIni(text);
    int version = 1;
    auto em = ini.find("emulator");
    if (em != ini.end() && em->second.count("version")) parseInt(em->second.at("version"), &version);
    if (version < 3) {
        res->notes.push_back("Older mapping file (" + used + "), defaults shown");
        return false;
    }
    for (const char* id : {"btn-a", "btn-b", "btn-x", "btn-y", "btn-start", "dpad-up", "dpad-down", "dpad-left",
                           "dpad-right", "btn-l", "btn-r"})
        bindFor(&res->binds, id);
    for (const char* sec : {"digital", "analog"}) {
        auto s = ini.find(sec);
        if (s == ini.end()) continue;
        for (int i = 0; i < 512; i++) {
            auto it = s->second.find("bind" + std::to_string(i));
            if (it == s->second.end() || it->second.empty()) break;
            const std::string& v = it->second;
            const size_t colon = v.find(':');
            if (colon == std::string::npos || colon == 0) break;
            std::string action = v.substr(colon + 1);
            if (action.empty()) break;
            if (action.back() >= '1' && action.back() <= '3') continue;   // ports 2-4
            Input in;
            int code;
            if (sec[0] == 'd') {
                if (!parseInt(v.substr(0, colon), &code)) continue;
                in = resolve(true, code, 0);
            } else {
                if (colon < 2) break;
                if (!parseInt(v.substr(0, colon - 1), &code)) continue;
                in = resolve(false, code, v[colon - 1] == '+' ? 1 : -1);
            }
            bool hot;
            const char* id = flycastAction(action, &hot);
            if (!id) continue;
            if (hot) res->hotkeys.push_back({id, {in}});
            else addIn(&bindFor(&res->binds, id)->in, in);
        }
    }
    res->notes.push_back("Mapping: " + used);
    return true;
}

ReadResult readFlycastLinux(const ReaderEnv& env, const Context& ctx) {
    ReadResult res;
    res.emulatorName = "Flycast";
    res.console = "dreamcast";
    std::string mapDir = env.paths.flycastHome + "/mappings";
    std::string emu;
    if (readAppFile(env, env.paths.flycastHome + "/emu.cfg", &emu, 256u << 10)) {
        const std::string mp = iniValue(emu, "config", "Dreamcast.MappingsPath");
        if (!mp.empty() && mp[0] == '/') mapDir = mp;
    }
    const std::string pad = !env.paths.padDev.name.empty() ? env.paths.padDev.name : env.dev.name;
    const bool arcade = ctx.systemId == "naomi" || ctx.systemId == "naomi2" || ctx.systemId == "naomigd" ||
                        ctx.systemId == "atomiswave";
    const std::string name = "SDL_" + flycastSanitize(pad) + (arcade ? "_arcade" : "") + ".cfg";
    std::string text, used;
    if (!pad.empty() && safeName(name)) {
        if (readAppFile(env, mapDir + "/" + name, &text, 256u << 10)) used = name;
        else if (!env.paths.flycastSystemMappings.empty() &&
                 readAppFile(env, env.paths.flycastSystemMappings + "/" + name, &text, 256u << 10))
            used = name;
    }
    // A per-game or per-instance file for this pad may be the one Flycast uses; not resolved here.
    // Noted after the mapping's or the defaults' note: the badge shows the first one.
    auto notePerGame = [&]() {
        if (pad.empty()) return;
        const std::string stem = "SDL_" + flycastSanitize(pad);
        for (const std::string& f : filesIn(env, mapDir, ".cfg")) {
            if (f == name || f == stem + "_arcade.cfg") continue;
            if (f.compare(0, stem.size() + 1, stem + "_") == 0 ||
                f.compare(0, stem.size() + 1, stem + "-") == 0) {
                res.notes.push_back("This game may use its own mapping");
                return;
            }
        }
    };
    auto resolve = [&env](bool digital, int code, int dir) -> Input {
        if (!digital) {
            const int axis = padAxisCode(env.paths, code);
            return axis < 0 ? Input() : Input::evAbs(axis, dir);
        }
        if (code >= 256) {   // ((hat + 1) << 8) | dir: 0 up, 1 down, 2 left, 3 right
            const int hat = (code >> 8) - 1;
            if (hat < 0 || hat > 3) return Input();
            switch (code & 0xff) {
                case 0: return Input::evAbs(kAbsHat0Y + 2 * hat, -1);
                case 1: return Input::evAbs(kAbsHat0Y + 2 * hat, 1);
                case 2: return Input::evAbs(kAbsHat0X + 2 * hat, -1);
                case 3: return Input::evAbs(kAbsHat0X + 2 * hat, 1);
                default: return Input();
            }
        }
        const int key = padButtonCode(env.paths, code);
        return key < 0 ? Input() : Input::evKey(key);
    };
    if (!used.empty() && flycastMapping(text, used, resolve, &res)) {
        res.source = Source::kConfig;
        notePerGame();
        return res;
    }
    res.source = Source::kDefaults;
    flycastSdlDefaults(env.paths, &res);
    res.notes.push_back("Flycast's defaults for this pad");
    notePerGame();
    return res;
}

}  // namespace

ReadResult readFlycast(const ReaderEnv& env, const Context& ctx) {
    if (!env.paths.flycastHome.empty() && env.paths.sdlPads) return readFlycastLinux(env, ctx);
    ReadResult res;
    res.emulatorName = "Flycast";
    res.console = "dreamcast";
    std::string prefs;
    const std::string home = flycastHomeAt(env.root, &prefs);
    std::string mapDir = home + "/mappings";
    std::string emu;
    if (!home.empty() && readAppFile(env, home + "/emu.cfg", &emu, appdef::kMaxSettingsFile)) {
        const std::string mp = iniValue(emu, "config", "Dreamcast.MappingsPath");
        if (!mp.empty() && mp[0] == '/') mapDir = mp;
    }
    std::vector<std::string> names;
    if (!env.dev.name.empty()) {
        const std::string n = "Android_" + flycastSanitize(env.dev.name);
        if (!env.dev.descriptor.empty()) names.push_back(n + "-" + flycastSanitize(env.dev.descriptor) + ".cfg");
        names.push_back(n + ".cfg");
    }
    std::string text, used;
    for (const auto& n : names)
        if (safeName(n) && readAppFile(env, mapDir + "/" + n, &text, 256u << 10)) { used = n; break; }
    if (used.empty()) {
        res.source = Source::kDefaults;
        flycastDefaults(&res);
        return res;
    }
    if (!flycastMapping(text, used,
                        [](bool digital, int code, int dir) {
                            return digital ? Input::key(code) : Input::axis(code, dir);
                        },
                        &res)) {
        res.source = Source::kDefaults;
        flycastDefaults(&res);
        return res;
    }
    res.source = Source::kConfig;
    return res;
}
// ============================================================================================
// ARMSX2
// ============================================================================================

ReadResult readArmsx2(const ReaderEnv& env, const Context& ctx) {
    ReadResult res;
    res.emulatorName = "ARMSX2";
    res.console = "ps2";
    std::string xml;
    const bool have = readAppFile(env, appdef::kArmsx2Prefs, &xml, appdef::kMaxSettingsFile);
    if (!have && settingsUnread(env, appdef::kArmsx2Prefs)) return settingsUnreadResult(res, "ARMSX2");
    const Prefs p = have ? parsePrefs(xml) : Prefs();
    res.source = have ? Source::kConfig : Source::kDefaults;
    const std::string game = ctx.romPath.empty() ? std::string() : "game." + stemOf(ctx.romPath) + ".";
    auto resolve = [&](const std::string& key, int def) {
        if (!game.empty() && p.has(game + key)) return p.getInt(game + key, def);
        return p.getInt(key, def);
    };
    static const struct { const char* id; const char* anchor; int def; } kActions[] = {
        {"dpad_up", "dpad-up", 19}, {"dpad_down", "dpad-down", 20}, {"dpad_left", "dpad-left", 21},
        {"dpad_right", "dpad-right", 22}, {"cross", "btn-cross", 96}, {"circle", "btn-circle", 97},
        {"square", "btn-square", 99}, {"triangle", "btn-triangle", 100}, {"l1", "btn-l1", 102}, {"r1", "btn-r1", 103},
        {"l2", "btn-l2", 104}, {"r2", "btn-r2", 105}, {"l3", "btn-l3", 106}, {"r3", "btn-r3", 107},
        {"select", "btn-select", 109}, {"start", "btn-start", 108}, {"analog", "", 0}};
    std::set<int> taken;   // the first action in list order takes a keycode
    for (const auto& a : kActions) {
        EmuBind* b = a.anchor[0] ? bindFor(&res.binds, a.anchor) : bindFor(&res.binds, "", "Analog");
        const int code = resolve(std::string("pad.map.") + a.id, a.def);
        if (code <= 0 || !taken.insert(code).second) continue;
        addIn(&b->in, Input::key(code));
        // LTRIGGER / BRAKE act as L2 and RTRIGGER / GAS as R2.
        if (code == akey::kL2) { addIn(&b->in, Input::axis(aaxis::kLTrigger, 1)); addIn(&b->in, Input::axis(aaxis::kBrake, 1)); }
        if (code == akey::kR2) { addIn(&b->in, Input::axis(aaxis::kRTrigger, 1)); addIn(&b->in, Input::axis(aaxis::kGas, 1)); }
    }
    auto stick = [&](const char* modeKey, const char* anchor, int ax, int ay) {
        std::string mode = p.get(game + modeKey, p.get(modeKey, "analog"));
        if (mode == "analog" || mode == "custom" || mode.empty()) {
            addIn(&bindFor(&res.binds, std::string(anchor) + ":up")->in, Input::axis(ay, -1));
            addIn(&bindFor(&res.binds, std::string(anchor) + ":down")->in, Input::axis(ay, 1));
            addIn(&bindFor(&res.binds, std::string(anchor) + ":left")->in, Input::axis(ax, -1));
            addIn(&bindFor(&res.binds, std::string(anchor) + ":right")->in, Input::axis(ax, 1));
        } else if (mode == "dpad") {
            addIn(&bindFor(&res.binds, "dpad-up")->in, Input::axis(ay, -1));
            addIn(&bindFor(&res.binds, "dpad-down")->in, Input::axis(ay, 1));
            addIn(&bindFor(&res.binds, "dpad-left")->in, Input::axis(ax, -1));
            addIn(&bindFor(&res.binds, "dpad-right")->in, Input::axis(ax, 1));
        } else {
            res.notes.push_back(std::string(anchor[6] == 'l' ? "Left" : "Right") + " stick: " + mode + " mode");
        }
    };
    stick("pad.lstick.mode", "stick-l", aaxis::kX, aaxis::kY);
    stick("pad.rstick.mode", "stick-r", aaxis::kZ, aaxis::kRZ);
    static const std::pair<const char*, const char*> kHot[] = {
        {"pad.menu.keycode", "Pause menu"}, {"pad.savestate.keycode", "Save state"},
        {"pad.loadstate.keycode", "Load state"}, {"pad.fastforward.keycode", "Fast forward (hold)"},
        {"pad.fastforwardtoggle.keycode", "Fast forward"}, {"pad.closegame.keycode", "Close game"}};
    for (const auto& h : kHot) {
        const int code = resolve(h.first, 0);
        if (code > 0) addHotkeyAlts(&res, h.second, {withTriggerAxes(Input::key(code))});   // the trigger at half pull
    }
    for (const auto& kv : p.values)
        if (kv.first.find("pad.macro.") != std::string::npos) { res.notes.push_back("Macros not shown"); break; }
    return res;
}

// ============================================================================================
// Vita3K (partial: SDL sits between Android and the config)
// ============================================================================================

namespace {

std::vector<int> yamlIntList(const std::string& text, const std::string& key) {
    std::vector<int> out;
    const std::vector<std::string> lines = split(text, '\n', kMaxLines);
    for (size_t i = 0; i < lines.size() && i < kMaxLines; i++) {
        const std::string l = trim(lines[i]);
        if (l.compare(0, key.size() + 1, key + ":") != 0) continue;
        std::string rest = trim(l.substr(key.size() + 1));
        if (!rest.empty() && rest[0] == '[') {
            const size_t e = rest.find(']');
            for (const auto& v : split(rest.substr(1, e == std::string::npos ? std::string::npos : e - 1), ',')) {
                int n;
                if (parseInt(v, &n)) out.push_back(n);
            }
            return out;
        }
        for (size_t j = i + 1; j < lines.size() && out.size() < 64; j++) {
            const std::string t = trim(lines[j]);
            if (t.empty() || t[0] != '-') break;
            int n;
            if (parseInt(t.substr(1), &n)) out.push_back(n);
        }
        return out;
    }
    return out;
}

}  // namespace

ReadResult readVita3k(const ReaderEnv& env, const Context&) {
    ReadResult res;
    res.emulatorName = "Vita3K";
    res.console = "vita";
    std::string text;
    const bool have = readAppFile(env, appdef::kVita3kConfig, &text, appdef::kMaxSettingsFile);
    if (!have && settingsUnread(env, appdef::kVita3kConfig)) return settingsUnreadResult(res, "Vita3K");
    res.source = have ? Source::kConfig : Source::kDefaults;
    std::vector<int> binds = have ? yamlIntList(text, "controller-binds") : std::vector<int>();
    std::vector<int> axes = have ? yamlIntList(text, "controller-axis-binds") : std::vector<int>();
    if (binds.size() != 15) { binds.clear(); for (int i = 0; i < 15; i++) binds.push_back(i); }
    if (axes.size() != 6) { axes.clear(); for (int i = 0; i < 6; i++) axes.push_back(i); }
    // SDL's Android table (SDL_sysjoystick.c): which keycodes make each SDL button.
    static const std::vector<std::vector<Input>> kSdl = {
        {Input::key(96)}, {Input::key(97)}, {Input::key(99)}, {Input::key(100)}, {Input::key(109)},
        {Input::key(110)}, {Input::key(108)}, {Input::key(106)}, {Input::key(107)}, {Input::key(102)},
        {Input::key(103)}, {Input::key(19)}, {Input::key(20)}, {Input::key(21)}, {Input::key(22)}};
    static const char* const kVita[15] = {"btn-cross", "btn-circle", "btn-square", "btn-triangle", "btn-select",
                                          "btn-home", "btn-start", "", "", "btn-l", "btn-r",
                                          "dpad-up", "dpad-down", "dpad-left", "dpad-right"};
    for (int i = 0; i < 15; i++) {
        if (!kVita[i][0]) continue;
        EmuBind* b = bindFor(&res.binds, kVita[i]);
        const int s = binds[i];
        if (s >= 0 && s < 15) for (const auto& in : kSdl[s]) addIn(&b->in, in);
    }
    static const int kSdlAxis[6] = {aaxis::kX, aaxis::kY, aaxis::kZ, aaxis::kRZ, aaxis::kLTrigger, aaxis::kRTrigger};
    static const char* const kVitaAxis[4] = {"stick-l", "stick-l", "stick-r", "stick-r"};
    for (int i = 0; i < 4; i++) {
        const int s = axes[i];
        if (s < 0 || s >= 6) continue;
        const bool x = i % 2 == 0;
        addIn(&bindFor(&res.binds, std::string(kVitaAxis[i]) + (x ? ":left" : ":up"))->in, Input::axis(kSdlAxis[s], -1));
        addIn(&bindFor(&res.binds, std::string(kVitaAxis[i]) + (x ? ":right" : ":down"))->in, Input::axis(kSdlAxis[s], 1));
    }
    return res;
}

// ============================================================================================
// WatermelonDS
// ============================================================================================

namespace {

const std::pair<const char*, const char*> kMelonButtons[] = {
    {"A", "btn-a"}, {"B", "btn-b"}, {"X", "btn-x"}, {"Y", "btn-y"}, {"UP", "dpad-up"}, {"DOWN", "dpad-down"},
    {"LEFT", "dpad-left"}, {"RIGHT", "dpad-right"}, {"L", "btn-l"}, {"R", "btn-r"}, {"START", "btn-start"},
    {"SELECT", "btn-select"}, {"HINGE", ""}};
const std::pair<const char*, const char*> kMelonHotkeys[] = {
    {"PAUSE", "Pause menu"}, {"FAST_FORWARD", "Fast forward"}, {"HOLD_FAST_FORWARD", "Fast forward (hold)"},
    {"QUICK_SAVE", "Save state"}, {"QUICK_LOAD", "Load state"}, {"REWIND", "Rewind"}, {"SWAP_SCREENS", "Swap screens"},
    {"CYCLE_LAYOUT", "Next screen layout"}, {"EXIT_GAME", "Quit game"}, {"RESET", "Reset"}};
const char* const kMelonAll[] = {"A", "B", "SELECT", "START", "RIGHT", "LEFT", "UP", "DOWN", "R", "L", "X", "Y", "DEBUG",
                                 "TOUCHSCREEN", "HINGE", "PAUSE", "FAST_FORWARD", "MICROPHONE", "RESET",
                                 "TOGGLE_SOFT_INPUT", "SWAP_SCREENS", "QUICK_SAVE", "QUICK_LOAD", "REWIND",
                                 "HOLD_FAST_FORWARD", "CYCLE_LAYOUT", "EXIT_GAME", "SCREENSHOT"};

// One assignment; type inferred from its fields when absent. *chord gets a key+modifier pair.
bool melonAssignment(const njson::Value* a, Input* in, std::vector<Input>* chord, bool* foreign) {
    *foreign = false;
    if (!a || !a->isObject()) return false;
    std::string type = a->getString("type");
    if (type.empty()) type = a->find("axisCode") ? "axis" : a->find("modifierKeyCode") ? "chord" : a->find("keyCode") ? "key" : "none";
    if (type == "none") return true;
    if (type == "key" || type == "chord") {
        const njson::Value* k = a->find("keyCode");
        if (!k || !k->isNumber()) return false;
        const njson::Value* m = a->find("modifierKeyCode");
        if (m && m->isNumber()) *chord = {Input::key(m->asInt()), Input::key(k->asInt())};
        else *in = Input::key(k->asInt());
        return true;
    }
    if (type == "axis") {
        const njson::Value* c = a->find("axisCode");
        if (!c || !c->isNumber()) return false;
        const std::string d = a->getString("direction");
        if (d != "POSITIVE" && d != "NEGATIVE") return false;
        *in = Input::axis(c->asInt(), d == "POSITIVE" ? 1 : -1);
        const njson::Value* dev = a->find("deviceId");
        *foreign = dev && dev->isNumber();   // axes honour deviceId; the pad's id is not known here
        return true;
    }
    return false;
}

void melonDefaults(ReadResult* res) {
    auto k = [&](const char* id, std::vector<Input> in) { bindFor(&res->binds, id)->in = std::move(in); };
    k("btn-a", {Input::key(akey::kButtonB)});
    k("btn-b", {Input::key(akey::kButtonA)});
    k("btn-x", {Input::key(akey::kButtonY)});
    k("btn-y", {Input::key(akey::kButtonX)});
    k("dpad-left", {Input::axis(aaxis::kHatX, -1), Input::axis(aaxis::kX, -1)});
    k("dpad-right", {Input::axis(aaxis::kHatX, 1), Input::axis(aaxis::kX, 1)});
    k("dpad-up", {Input::axis(aaxis::kHatY, -1), Input::axis(aaxis::kY, -1)});
    k("dpad-down", {Input::axis(aaxis::kHatY, 1), Input::axis(aaxis::kY, 1)});
    k("btn-l", {Input::key(akey::kL1)});
    k("btn-r", {Input::key(akey::kR1)});
    k("btn-start", {Input::key(akey::kStart)});
    k("btn-select", {Input::key(akey::kSelect)});
    res->hotkeys.push_back({"Pause menu", {Input::key(akey::kMode)}});
}

}  // namespace

ReadResult readWatermelonDs(const ReaderEnv& env, const Context&) {
    ReadResult res;
    res.emulatorName = "WatermelonDS";
    res.console = "nds";
    std::string text;
    njson::Value v;
    static const char* const kMelonControls = "/data/data/me.magnum.melondualds/files/controller_config.json";
    const bool gotFile = readAppFile(env, kMelonControls, &text, appdef::kMaxSettingsFile);
    if (!gotFile && settingsUnread(env, kMelonControls)) return settingsUnreadResult(res, "WatermelonDS");
    const bool parsed = gotFile && njson::parse(text, &v, kMaxJsonValues) && v.isObject();
    const njson::Value* list = parsed ? v.find("inputMapper") : nullptr;
    bool ok = list && list->isArray();
    // The app parses the whole file or uses its defaults: an unknown input name fails it all.
    if (ok)
        for (const auto& e : list->arr) {
            const std::string name = e.isObject() ? e.getString("input") : std::string();
            if (std::find_if(std::begin(kMelonAll), std::end(kMelonAll), [&](const char* n) { return name == n; }) ==
                std::end(kMelonAll)) { ok = false; break; }
        }
    if (!ok) {
        res.source = Source::kDefaults;
        if (gotFile) res.notes.push_back("Settings file not readable by WatermelonDS, defaults shown");
        melonDefaults(&res);
        return res;
    }
    res.source = Source::kConfig;
    for (const auto& b : kMelonButtons) if (b.second[0]) bindFor(&res.binds, b.second);
    std::set<int> keysTaken;   // a key press triggers the first input in list order bound to it
    for (const auto& e : list->arr) {
        const std::string name = e.getString("input");
        const char* anchor = nullptr;
        const char* hot = nullptr;
        for (const auto& b : kMelonButtons) if (name == b.first) anchor = b.second;
        for (const auto& h : kMelonHotkeys) if (name == h.first) hot = h.second;
        if (!anchor && !hot) continue;
        for (const char* field : {"assignment", "altAssignment"}) {
            const njson::Value* a = e.find(field);
            if (!a || a->isNull()) continue;   // both are optional (null when unset)
            Input in;
            std::vector<Input> chord;
            bool foreign;
            if (!melonAssignment(a, &in, &chord, &foreign)) {
                res.binds.clear();
                res.hotkeys.clear();
                res.source = Source::kDefaults;
                res.notes.push_back("Settings file not readable by WatermelonDS, defaults shown");
                melonDefaults(&res);
                return res;
            }
            if (foreign) in = Input::other("Another controller");
            if (in.kind == Input::kKey && !keysTaken.insert(in.code).second) continue;
            if (anchor && anchor[0]) {
                EmuBind* b = bindFor(&res.binds, anchor);
                if (chord.empty()) addIn(&b->in, in);
                else if (b->chords.size() < kMaxRowChords) b->chords.push_back(chord);
            } else if (anchor) {
                EmuBind* b = bindFor(&res.binds, "", "Hinge");
                if (chord.empty()) addIn(&b->in, in);
                else if (b->chords.size() < kMaxRowChords) b->chords.push_back(chord);
            } else if (hot && res.hotkeys.size() < kMaxRowInputs) {
                if (!chord.empty()) res.hotkeys.push_back({hot, chord});
                else if (!in.none()) res.hotkeys.push_back({hot, {in}});
            }
        }
    }
    return res;
}

// ============================================================================================
// drastic-nano and DraStic
// ============================================================================================

namespace {

// DraStic's action slots (drastic-nano/DrasticPrefs.h).
const char* dsAnchor(int a) {
    switch (a) {
        case 0: return "btn-x";
        case 1: return "btn-y";
        case 2: return "btn-b";
        case 3: return "btn-a";
        case 4: return "btn-r";
        case 5: return "btn-l";
        case 6: return "btn-start";
        case 7: return "btn-select";
        case 12: return "dpad-up";
        case 13: return "dpad-right";
        case 14: return "dpad-down";
        case 15: return "dpad-left";
    }
    return nullptr;
}
const char* dsHotkey(int a) {
    switch (a) {
        case 16: return "Swap screens";
        case 17: return "Fast forward";
        case 20: return "DraStic menu";
        case 28: return "Touch cursor";
        case 29: return "Save state";
        case 30: return "Load state";
        case 31: return "Close lid";
    }
    return nullptr;
}
const int kDsSeed[32] = {99, 100, 97, 96, 103, 102, 108, 109, -1, -1, -1, -1, 19, 22, 20, 21,
                         104, 105, -1, -1, 4, -1, -1, -1, -1, -1, -1, -1, 107, -1, -1, -1};

// drastic-nano's code -> evdev (DrasticPrefs.cpp kKeyTable, first entry for a code; 1000+ is raw).
int dsEvdev(int code) {
    static const std::pair<int, int> kTable[] = {
        {19, 103}, {20, 108}, {21, 105}, {22, 106}, {96, 304}, {97, 305}, {99, 307}, {100, 308}, {102, 310},
        {103, 311}, {104, 312}, {105, 313}, {106, 317}, {107, 318}, {108, 315}, {109, 314}, {110, 316}, {3, 102}, {82, 139}};
    if (code >= 1000) return code - 1000;
    for (const auto& e : kTable) if (e.first == code) return e.second;
    return -1;
}

}  // namespace

ReadResult readDrasticNano(const ReaderEnv& env, const Context& ctx) {
    ReadResult res;
    res.emulatorName = "drastic-nano";
    res.console = "nds";
    res.source = Source::kConfig;
    int keys[32];
    for (int a = 0; a < 32; a++) {
        keys[a] = kDsSeed[a];
        int v;
        if (parseInt(env.prop_("persist.gammaos.drastic_nano.key." + std::to_string(a)), &v)) keys[a] = v;
    }
    if (!ctx.romPath.empty()) {
        std::string user = env.prop_("persist.gammaos.drastic.data_dir");
        if (user.empty()) user = "/storage/emulated/0/drastic-nano";
        std::string text;
        const std::string rom = stemOf(ctx.romPath);
        if (safeName(rom) && readAppFile(env, user + "/overrides/" + rom + ".cfg", &text, 64u << 10)) {
            bool any = false;
            for (const auto& kv : parseCfg(text)) {
                int a, v;
                if (kv.first.compare(0, 4, "key.") == 0 && parseInt(kv.first.substr(4), &a) && a >= 0 && a < 32 &&
                    parseInt(kv.second, &v)) { keys[a] = v; any = true; }
            }
            if (any) res.notes.push_back("Game override: " + rom + ".cfg");
        }
    }
    // A code bound twice: the higher slot wins (applyPrefs). Back, the volume keys and Power never bind.
    std::map<int, int> codeToAction;
    for (int a = 0; a < 32; a++) {
        const int k = keys[a];
        if (k > 0 && k != 4 && k != 24 && k != 25 && k != 26) codeToAction[k] = a;
    }
    for (int a = 0; a < 16; a++) if (const char* id = dsAnchor(a)) bindFor(&res.binds, id);
    // drastic-nano plays a face button by position through ABXY Swap (nanoabxy::gameCode); the pad model
    // names gammapad's buttons by print, which the swap leaves alone.
    const GamepadState gp = gamepadStateFrom([&](const std::string& k) { return env.prop_(k); });
    const bool viaGammapad = gp.running && ((env.dev.vendor == gp.vid && env.dev.product == gp.pid) ||
                                            (!env.dev.vendor && !env.dev.product));
    auto padCode = [&](int ev) {
        if (!viaGammapad || !gp.swap) return ev;
        switch (ev) {
            case 304: return 305;
            case 305: return 304;
            case 307: return 308;
            case 308: return 307;
            default: return ev;
        }
    };
    for (const auto& ca : codeToAction) {
        const int ev = padCode(dsEvdev(ca.first));
        if (ev < 0) continue;
        if (const char* id = dsAnchor(ca.second)) addIn(&bindFor(&res.binds, id)->in, Input::evKey(ev));
        else if (const char* h = dsHotkey(ca.second)) res.hotkeys.push_back({h, {Input::evKey(ev)}});
    }
    // A pad code no slot takes still plays its fixed DS button (InputMap.cpp).
    static const std::pair<int, const char*> kFallback[] = {
        {304, "btn-a"}, {305, "btn-b"}, {307, "btn-x"}, {308, "btn-y"}, {310, "btn-l"}, {311, "btn-r"},
        {315, "btn-start"}, {314, "btn-select"}, {544, "dpad-up"}, {545, "dpad-down"}, {546, "dpad-left"},
        {547, "dpad-right"}};
    std::set<int> mappedEv;
    for (const auto& ca : codeToAction) mappedEv.insert(dsEvdev(ca.first));
    for (const auto& f : kFallback)
        if (!mappedEv.count(f.first)) addIn(&bindFor(&res.binds, f.second)->in, Input::evKey(padCode(f.first)));
    // The hat and the left stick always drive the D-pad.
    static const struct { const char* id; int abs; int dir; } kHat[] = {
        {"dpad-up", 17, -1}, {"dpad-down", 17, 1}, {"dpad-left", 16, -1}, {"dpad-right", 16, 1},
        {"dpad-up", 1, -1}, {"dpad-down", 1, 1}, {"dpad-left", 0, -1}, {"dpad-right", 0, 1}};
    for (const auto& h : kHat) addIn(&bindFor(&res.binds, h.id)->in, Input::evAbs(h.abs, h.dir));
    if (env.prop_("persist.gammaos.drastic_nano.portrait_controls") == "1")
        res.notes.push_back("Portrait controls turn the D-pad and buttons with the screen");
    return res;
}

ReadResult readDrastic(const ReaderEnv& env, const Context&) {
    ReadResult res;
    res.emulatorName = "DraStic";
    res.console = "nds";
    std::string xml;
    static const char* const kDrasticPrefs = "/data/user/0/com.dsemu.drastic/shared_prefs/_Dra$t1c_Pref$_.xml";
    const bool have = readAppFile(env, kDrasticPrefs, &xml, appdef::kMaxSettingsFile);
    if (!have && settingsUnread(env, kDrasticPrefs)) return settingsUnreadResult(res, "DraStic");
    const Prefs p = have ? parsePrefs(xml) : Prefs();
    res.source = have ? Source::kConfig : Source::kDefaults;
    // Which of DraStic's profiles is active is not stored where Nano can read it.
    if (have) res.notes.push_back("Mapping read from DraStic profile 1 (assumed)");
    for (int a = 0; a < 32; a++) {
        const int code = p.getInt("_KeyMapConfigs_0_" + std::to_string(a), kDsSeed[a]);
        if (const char* id = dsAnchor(a)) {
            EmuBind* b = bindFor(&res.binds, id);
            if (code > 0) addIn(&b->in, Input::key(code));
        } else if (const char* h = dsHotkey(a)) {
            if (code > 0 && code != 4) res.hotkeys.push_back({h, {Input::key(code)}});
        }
    }
    return res;
}

// ============================================================================================
// DraStic's Linux build (drastic.cfg; OA-67)
// ============================================================================================

namespace {

// DraStic's Linux build keeps its controls in drastic.cfg as "controls_a[CONTROL_INDEX_UP] = 273"
// (the first set: keyboard keys, SDL 1.2's key symbols) and "controls_b[CONTROL_INDEX_A] = 1024"
// (the second set: a joystick's). The encoding is read from configs players have published, not
// from a source (DraStic is closed): the Phase 0 check in TODO.md ("BMAP") confirms these constants
// against the build linux/package/drastic ships.
constexpr int kDrasticUnbound = 65535;
constexpr int kDrasticJoyButtonBase = 1024;   // 1024 + n: joystick button n, SDL's numbering
constexpr int kDrasticJoyAxisBase = 1152;     // 1152 + 2a: axis a's positive half; + 1: its negative
constexpr int kDrasticJoyEnd = 1152 + 2 * 32;

struct DrasticSlot {
    const char* index;   // after CONTROL_INDEX_
    const char* anchor;  // a DS control, or
    const char* hotkey;  // DraStic's own action
};
const DrasticSlot kDrasticSlots[] = {
    {"UP", "dpad-up", nullptr}, {"DOWN", "dpad-down", nullptr}, {"LEFT", "dpad-left", nullptr},
    {"RIGHT", "dpad-right", nullptr}, {"A", "btn-a", nullptr}, {"B", "btn-b", nullptr}, {"X", "btn-x", nullptr},
    {"Y", "btn-y", nullptr}, {"L", "btn-l", nullptr}, {"R", "btn-r", nullptr}, {"START", "btn-start", nullptr},
    {"SELECT", "btn-select", nullptr}, {"HINGE", nullptr, "Close lid"}, {"TOUCH_CURSOR_PRESS", nullptr, "Touch cursor"},
    {"MENU", nullptr, "DraStic menu"}, {"SAVE_STATE", nullptr, "Save state"}, {"LOAD_STATE", nullptr, "Load state"},
    {"FAST_FORWARD", nullptr, "Fast forward"}, {"SWAP_SCREENS", nullptr, "Swap screens"}, {"QUIT", nullptr, "Quit game"}};

// SDL 1.2's name for a key symbol, as a keyboard row says it ("Keyboard Up").
std::string drasticKeyName(int k) {
    if (k >= 'a' && k <= 'z') return std::string(1, (char)toupper(k));
    if (k >= '0' && k <= '9') return std::string(1, (char)k);
    if (k >= 282 && k <= 293) return "F" + std::to_string(k - 281);
    switch (k) {
        case 8: return "Backspace";
        case 9: return "Tab";
        case 13: return "Enter";
        case 27: return "Esc";
        case 32: return "Space";
        case 273: return "Up";
        case 274: return "Down";
        case 275: return "Right";
        case 276: return "Left";
        case 303: case 304: return "Shift";
        case 305: case 306: return "Ctrl";
        case 307: case 308: return "Alt";
    }
    return std::to_string(k);
}

// One drastic.cfg value as the inputs that press it: a key off the pad, a button or an axis half of
// the pad DraStic reads (padButtonCode, padAxisCode: SDL numbers its joystick as the udev driver does).
std::vector<Input> drasticIn(const ReaderPaths& p, int v) {
    if (v < 0 || v == kDrasticUnbound) return {};
    if (v < kDrasticJoyButtonBase) return {Input::other("Keyboard " + drasticKeyName(v))};
    if (v < kDrasticJoyAxisBase) {
        const int code = padButtonCode(p, v - kDrasticJoyButtonBase);
        if (code < 0) return {};
        return {Input::evKey(code)};
    }
    if (v < kDrasticJoyEnd) {
        const int n = v - kDrasticJoyAxisBase;
        const int code = padAxisCode(p, n / 2);
        if (code < 0) return {};
        return {Input::evAbs(code, n % 2 ? -1 : 1)};
    }
    return {};
}

}  // namespace

ReadResult readDrasticCfg(const ReaderEnv& env, const Context&) {
    ReadResult res;
    res.emulatorName = "DraStic";
    res.console = "nds";
    std::string text;
    const bool have = !env.paths.drasticCfg.empty()
        && readAppFile(env, env.paths.drasticCfg, &text, appdef::kMaxSettingsFile);
    if (!have && settingsUnread(env, env.paths.drasticCfg)) return settingsUnreadResult(res, "DraStic");
    res.source = have ? Source::kConfig : Source::kDefaults;
    for (const auto& s : kDrasticSlots)
        if (s.anchor) bindFor(&res.binds, s.anchor);
    if (!have) return res;   // DraStic writes the file when its controls are first saved
    size_t n = 0;
    for (const std::string& raw : split(text, '\n', kMaxLines)) {
        if (++n > kMaxLines) break;
        const std::string line = trim(raw);
        const bool keyboard = line.compare(0, 11, "controls_a[") == 0;
        if (!keyboard && line.compare(0, 11, "controls_b[") != 0) continue;
        const size_t close = line.find(']', 11);
        const size_t eq = close == std::string::npos ? std::string::npos : line.find('=', close);
        if (eq == std::string::npos) continue;
        std::string index = trim(line.substr(11, close - 11));
        if (index.compare(0, 14, "CONTROL_INDEX_") == 0) index = index.substr(14);
        int v;
        if (!parseInt(line.substr(eq + 1), &v)) continue;
        for (const auto& s : kDrasticSlots) {
            if (index != s.index) continue;
            const std::vector<Input> ins = drasticIn(env.paths, v);
            if (s.anchor) {
                addAll(&bindFor(&res.binds, s.anchor)->in, ins);
            } else {
                for (const auto& in : ins) res.hotkeys.push_back({s.hotkey, {in}});
            }
        }
    }
    return res;
}

// ============================================================================================
// PortMaster ports (Linux): the port's .gptk, gptokeyb's pad-to-keyboard map
// ============================================================================================

namespace {

// gptokeyb's pad names (PortsMaster/gptokeyb README) and the SDL game controller element each is;
// the sticks' halves by axis.
struct GptkPad {
    const char* name;
    bool stick;
    Sdl el;
    bool right, vertical;
    int dir;
};
const GptkPad kGptkPads[] = {
    {"a", false, Sdl::A, false, false, 0}, {"b", false, Sdl::B, false, false, 0}, {"x", false, Sdl::X, false, false, 0},
    {"y", false, Sdl::Y, false, false, 0}, {"l1", false, Sdl::LShoulder, false, false, 0},
    {"r1", false, Sdl::RShoulder, false, false, 0}, {"l2", false, Sdl::LTrigger, false, false, 0},
    {"r2", false, Sdl::RTrigger, false, false, 0}, {"l3", false, Sdl::LStick, false, false, 0},
    {"r3", false, Sdl::RStick, false, false, 0}, {"start", false, Sdl::Start, false, false, 0},
    {"back", false, Sdl::Back, false, false, 0}, {"guide", false, Sdl::Guide, false, false, 0},
    {"up", false, Sdl::DUp, false, false, 0}, {"down", false, Sdl::DDown, false, false, 0},
    {"left", false, Sdl::DLeft, false, false, 0}, {"right", false, Sdl::DRight, false, false, 0},
    {"left_analog_up", true, Sdl::A, false, true, -1}, {"left_analog_down", true, Sdl::A, false, true, 1},
    {"left_analog_left", true, Sdl::A, false, false, -1}, {"left_analog_right", true, Sdl::A, false, false, 1},
    {"right_analog_up", true, Sdl::A, true, true, -1}, {"right_analog_down", true, Sdl::A, true, true, 1},
    {"right_analog_left", true, Sdl::A, true, false, -1}, {"right_analog_right", true, Sdl::A, true, false, 1}};

// What a .gptk value does in the port, as a row's name: a key ("Keyboard Esc"), a mouse button or
// the pointer; "" for no action (`"`) or a value that is not one.
std::string gptkAction(const std::string& v) {
    if (v.size() > 32) return std::string();   // no key's name is that long, and the row shows it whole
    if (v.empty() || v == "\"" || v == "\"\"") return std::string();
    if (v == "mouse_left") return "Left click";
    if (v == "mouse_right") return "Right click";
    if (v == "mouse_slow") return "Slow mouse";
    if (v.compare(0, 15, "mouse_movement_") == 0) return "Move the pointer";
    for (char c : v)
        if (!(islower((unsigned char)c) || isdigit((unsigned char)c) || c == '_')) return std::string();
    static const std::pair<const char*, const char*> kNames[] = {
        {"esc", "Esc"}, {"enter", "Enter"}, {"space", "Space"}, {"tab", "Tab"}, {"backspace", "Backspace"},
        {"up", "Up"}, {"down", "Down"}, {"left", "Left"}, {"right", "Right"}, {"shift", "Shift"},
        {"leftshift", "Shift"}, {"rightshift", "Shift"}, {"ctrl", "Ctrl"}, {"leftctrl", "Ctrl"},
        {"rightctrl", "Ctrl"}, {"alt", "Alt"}, {"leftalt", "Alt"}, {"rightalt", "Alt"}, {"delete", "Delete"},
        {"home", "Home"}, {"end", "End"}, {"pageup", "Page Up"}, {"pagedown", "Page Down"}};
    for (const auto& k : kNames)
        if (v == k.first) return std::string("Keyboard ") + k.second;
    if (v.size() == 1) return "Keyboard " + std::string(1, (char)toupper((unsigned char)v[0]));
    std::string name = v;
    name[0] = (char)toupper((unsigned char)name[0]);
    return "Keyboard " + name;
}

// A shell word's value with its quotes taken off.
std::string unquote(std::string s) {
    s = trim(s);
    if (s.size() >= 2 && (s.front() == '"' || s.front() == '\'') && s.back() == s.front()) s = s.substr(1, s.size() - 2);
    return s;
}

// The files with a suffix in a folder, by name.
std::vector<std::string> filesIn(const ReaderEnv& env, const std::string& dir, const std::string& suffix) {
    std::vector<std::string> names;
    const std::string full = fullPath(env, dir);
    int pfd;
    if (full.empty() || nanobios::openDir(full, &pfd, nullptr, std::string(), nullptr, env.root) != 0) return names;
    const int dfd = openat(pfd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    close(pfd);
    DIR* d = dfd < 0 ? nullptr : fdopendir(dfd);
    if (!d) {
        if (dfd >= 0) close(dfd);
        return names;
    }
    while (dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n.size() > suffix.size() && n.compare(n.size() - suffix.size(), suffix.size(), suffix) == 0 &&
            safeName(n))
            names.push_back(n);
        if (names.size() > 256) break;
    }
    closedir(d);
    std::sort(names.begin(), names.end());
    return names;
}

std::vector<std::string> gptkFilesIn(const ReaderEnv& env, const std::string& dir) {
    return filesIn(env, dir, ".gptk");
}

}  // namespace

ReadResult readPortMaster(const ReaderEnv& env, const Context& ctx) {
    ReadResult res;
    res.emulatorName = "PortMaster";
    res.drawing = "-";   // a port has no console: its controls are a table
    res.source = Source::kUnknown;
    std::string script;
    if (ctx.romPath.empty() || !readAppFile(env, ctx.romPath, &script, 256u << 10)) return res;
    // The port's folder: the last part of GAMEDIR ("/$directory/ports/stardew" -> stardew) beside the
    // script, as PortMaster lays a port out; without GAMEDIR, the script's own folder.
    const std::string scriptDir = dirOf(ctx.romPath);
    std::string gameDir = scriptDir;
    bool gptokeyb = false;
    std::string gptkName;
    size_t n = 0;
    for (const std::string& raw : split(script, '\n', kMaxLines)) {
        if (++n > kMaxLines) break;
        const std::string line = trim(raw);
        if (line.empty() || line[0] == '#') continue;
        if (line.find("GPTOKEYB") != std::string::npos || line.find("gptokeyb") != std::string::npos) gptokeyb = true;
        if (line.compare(0, 8, "GAMEDIR=") == 0) {
            std::string v = unquote(line.substr(8));
            while (v.size() > 1 && v.back() == '/') v.pop_back();
            const std::string last = baseOf(v);
            if (safeName(last) && last.find('$') == std::string::npos) gameDir = scriptDir + "/" + last;
        }
        // The map gptokeyb is given: the first word ending in .gptk ("-c "$GAMEDIR/stardew.gptk"").
        const size_t at = line.find(".gptk");
        if (gptkName.empty() && at != std::string::npos) {
            size_t a = at;
            while (a > 0 && !isspace((unsigned char)line[a - 1]) && line[a - 1] != '"' && line[a - 1] != '\'' && line[a - 1] != '/')
                a--;
            const std::string name = line.substr(a, at + 5 - a);
            if (safeName(name) && name.find('$') == std::string::npos) gptkName = name;
        }
    }
    if (gptkName.empty() && gptokeyb) {
        const std::vector<std::string> found = gptkFilesIn(env, gameDir);
        if (!found.empty()) gptkName = found[0];
    }
    // gptokeyb's own quit: the hotkey (Back) with Start closes the port.
    if (gptokeyb) {
        std::vector<Input> chord = {sdlInputs(Sdl::Back)[0], sdlInputs(Sdl::Start)[0]};
        res.hotkeys.push_back({"Quit game", chord});
    }
    std::string gptk;
    bool read = !gptkName.empty() && readAppFile(env, gameDir + "/" + gptkName, &gptk, 64u << 10);
    // A name the script gives that can't be read (a name with a space, "$GAMEDIR/My Game.gptk", is cut
    // at the space): the first .gptk in the folder, as when the script names none.
    if (!read && gptokeyb) {
        const std::vector<std::string> found = gptkFilesIn(env, gameDir);
        if (!found.empty() && found[0] != gptkName) {
            gptkName = found[0];
            read = readAppFile(env, gameDir + "/" + gptkName, &gptk, 64u << 10);
        }
    }
    if (!read) return res;
    res.source = Source::kConfig;
    res.notes.push_back("Mapping: " + gptkName);
    n = 0;
    for (const std::string& raw : split(gptk, '\n', kMaxLines)) {
        if (++n > kMaxLines) break;
        const std::string line = trim(raw);
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq));
        const std::string action = gptkAction(trim(line.substr(eq + 1)));
        if (action.empty()) continue;
        for (const auto& p : kGptkPads) {
            if (key != p.name) continue;
            EmuBind* b = bindFor(&res.binds, "", action);
            if (p.stick) addIn(&b->in, sdlStick(p.right, p.vertical, p.dir));
            else addAll(&b->in, sdlInputs(p.el));
        }
    }
    return res;
}

// ============================================================================================
// M64Plus FZ
// ============================================================================================

namespace {

// The app's built-in profiles (assets/mupen64plus_data/profiles/controller.cfg), the two a pad here
// meets: "Android Gamepad" is the default.
const std::pair<const char*, const char*> kM64BuiltIn[] = {
    {"Android Gamepad",
     "0:22,0:-31,1:21,1:-32,2:20,2:-33,3:19,3:-34,4:107,4:108,4:66,5:104,5:106,5:-35,5:-47,5:-37,5:40,6:99,6:42,"
     "7:96,7:41,8:-23,8:43,9:-24,9:38,10:-29,10:39,11:-30,11:37,12:103,12:44,13:102,13:55,16:-1,16:32,17:-2,17:29,"
     "18:-3,18:47,19:-4,19:51,32:97,32:100,32:111,"},
    {"Xbox", "0:-31,1:-32,2:-33,3:-34,4:108,5:-23,6:99,7:96,8:-25,9:-26,10:-27,11:-28,12:103,13:102,16:-1,17:-2,18:-3,19:-4,32:97,"},
};

const char* m64Anchor(int i) {
    static const char* const k[20] = {"dpad-right", "dpad-left", "dpad-down", "dpad-up", "btn-start", "btn-z", "btn-b",
                                      "btn-a", "c-right", "c-left", "c-down", "c-up", "btn-r", "btn-l", nullptr, nullptr,
                                      "stick-l:right", "stick-l:left", "stick-l:down", "stick-l:up"};
    return i >= 0 && i < 20 ? k[i] : nullptr;
}
const char* m64Hotkey(int i) {
    switch (i) {
        case 21: return "Save state";
        case 22: return "Load state";
        case 23: return "Reset";
        case 24: return "Quit game";
        case 25: return "Pause";
        case 26: return "Fast forward";
        case 32: return "M64Plus menu";
    }
    return nullptr;
}

std::string fileMd5(const ReaderEnv& env, const std::string& devicePath) {
    const std::string full = fullPath(env, devicePath);
    if (!nanobios::safePath(full)) return std::string();
    const int fd = open(full.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return std::string();
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > (128 << 20)) { close(fd); return std::string(); }
    nanodigest::Digest c(EVP_md5());
    char buf[65536];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) c.update(buf, (size_t)n);
    close(fd);
    if (n < 0) return std::string();   // part of the game: another game's settings
    return nanodigest::toHex(c.finish());
}

// ---- Mupen64Plus on Linux (mupen64plus.cfg + InputAutoCfg.ini) ----

// Sections in file order (parseIni loses it, and input-sdl's match keeps the first of a tie).
struct IniSection {
    std::string name;
    std::map<std::string, std::string> values;
};
std::vector<IniSection> parseIniOrdered(const std::string& text) {
    std::vector<IniSection> out;
    size_t n = 0;
    for (const std::string& raw : split(text, '\n', kMaxLines)) {
        if (++n > kMaxLines) break;
        const std::string line = trim(raw);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line[0] == '[') {
            const size_t e = line.find(']');
            out.push_back(IniSection());
            out.back().name = trim(e == std::string::npos ? line.substr(1) : line.substr(1, e - 1));
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos || out.empty()) continue;
        std::string v = trim(line.substr(eq + 1));
        if (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2);
        out.back().values[trim(line.substr(0, eq))] = v;
    }
    return out;
}

std::string lowerOf(std::string s) {
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

// input-sdl's auto_compare_name: an optional OS prefix (Unix:/Linux: here; another OS's section
// never matches), then every word of the section name must occur in the pad's name, both
// case-insensitively; the score is the words' lengths, a whole-name match scoring far more.
// -1: no match.
int m64NameScore(const std::string& section, const std::string& pad) {
    std::string name = trim(section);
    const size_t colon = name.find(':');
    if (colon != std::string::npos) {
        const std::string os = lowerOf(trim(name.substr(0, colon)));
        if (os != "unix" && os != "linux") return -1;
        name = trim(name.substr(colon + 1));
    }
    const std::string hay = lowerOf(pad);
    if (lowerOf(name) == hay) return 10000 + (int)name.size();
    int score = 0;
    for (const std::string& w : split(name, ' ')) {
        if (w.empty()) continue;
        if (hay.find(lowerOf(w)) == std::string::npos) return -1;
        score += (int)w.size();
    }
    return score > 0 ? score : -1;
}

// The inputs one control value names: key(<keysym>), button(<n>), axis(<n><+|->[,deadzone]) and
// hat(<n> <dir>) parts in one string, in order. SDL numbers resolve through the pad in hand.
std::vector<Input> m64Inputs(const ReaderPaths& p, const std::string& value) {
    std::vector<Input> out;
    for (size_t i = 0; i < value.size() && out.size() < kMaxRowInputs;) {
        auto part = [&](const char* word) {
            const size_t len = strlen(word);
            if (value.compare(i, len, word) != 0) return std::string();
            const size_t close = value.find(')', i + len);
            if (close == std::string::npos) {   // never closed: nothing after it is a part either
                i = value.size();
                return std::string();
            }
            std::string arg = value.substr(i + len, close - i - len);
            i = close + 1;
            return arg;
        };
        std::string arg;
        if (!(arg = part("button(")).empty()) {
            int n;
            if (parseInt(trim(arg), &n)) {
                const int code = padButtonCode(p, n);
                if (code >= 0) out.push_back(Input::evKey(code));
            }
        } else if (!(arg = part("axis(")).empty()) {
            // "0-,0+" is two axes in one part; each is <n><+|-> with an optional ,deadzone.
            for (const std::string& one : split(arg, ',')) {
                const std::string t = trim(one);
                if (t.size() < 2 || (t.back() != '+' && t.back() != '-')) continue;
                int n;
                if (!parseInt(t.substr(0, t.size() - 1), &n)) continue;
                const int code = padAxisCode(p, n);
                if (code >= 0) out.push_back(Input::evAbs(code, t.back() == '+' ? 1 : -1));
            }
        } else if (!(arg = part("hat(")).empty()) {
            const std::vector<std::string> w = split(trim(arg), ' ');
            int hat;
            if (w.size() >= 2 && parseInt(w[0], &hat) && hat >= 0 && hat <= 3) {
                const std::string d = lowerOf(w[1]);
                if (d == "up") out.push_back(Input::evAbs(kAbsHat0Y + 2 * hat, -1));
                else if (d == "down") out.push_back(Input::evAbs(kAbsHat0Y + 2 * hat, 1));
                else if (d == "left") out.push_back(Input::evAbs(kAbsHat0X + 2 * hat, -1));
                else if (d == "right") out.push_back(Input::evAbs(kAbsHat0X + 2 * hat, 1));
            }
        } else if (!(arg = part("key(")).empty()) {
            int sym;
            std::string name = trim(arg);
            if (parseInt(name, &sym)) {
                // SDL keysyms: printable ASCII is itself; the named ones a profile uses.
                static const std::pair<int, const char*> kSym[] = {
                    {27, "Escape"}, {9, "Tab"}, {13, "Return"}, {32, "Space"}, {127, "Delete"},
                    {1073741906, "Up"}, {1073741905, "Down"}, {1073741904, "Left"}, {1073741903, "Right"},
                    {1073741882, "F1"}, {1073741883, "F2"}, {1073741884, "F3"}, {1073741885, "F4"},
                    {1073741886, "F5"}, {1073741887, "F6"}, {1073741888, "F7"}, {1073741889, "F8"},
                    {1073741890, "F9"}, {1073741891, "F10"}, {1073741892, "F11"}, {1073741893, "F12"}};
                name.clear();
                for (const auto& k : kSym) if (sym == k.first) name = k.second;
                if (name.empty() && sym > 32 && sym < 127) name = std::string(1, (char)toupper(sym));
                if (name.empty()) name = std::to_string(sym);
            }
            out.push_back(Input::other("Keyboard " + name));
        } else {
            i++;
        }
    }
    return out;
}

ReadResult readMupen64plusLinux(const ReaderEnv& env, const Context&) {
    ReadResult res;
    res.emulatorName = "Mupen64Plus";
    res.console = "n64";
    std::string cfgText;
    const bool haveCfg = readAppFile(env, env.paths.m64Cfg, &cfgText, appdef::kMaxSettingsFile);
    if (!haveCfg && settingsUnread(env, env.paths.m64Cfg)) return settingsUnreadResult(res, "Mupen64Plus");
    const std::vector<IniSection> cfg = haveCfg ? parseIniOrdered(cfgText) : std::vector<IniSection>();
    const IniSection* control = nullptr;
    const IniSection* coreEvents = nullptr;
    for (const auto& s : cfg) {
        if (s.name == "Input-SDL-Control1" && !control) control = &s;
        if (s.name == "CoreEvents" && !coreEvents) coreEvents = &s;
    }
    auto valueOf = [](const IniSection* s, const char* key) {
        if (!s) return std::string();
        auto it = s->values.find(key);
        return it == s->values.end() ? std::string() : it->second;
    };
    int mode = 2;
    parseInt(valueOf(control, "mode"), &mode);
    const std::string pad = !env.paths.padDev.name.empty() ? env.paths.padDev.name : env.dev.name;
    const IniSection* binds = control;
    std::vector<IniSection> autoSections;   // binds may point into these
    if (mode != 0) {
        // Named auto (1) looks up the name the section carries; fully automatic (2), the pad's.
        std::string want = pad;
        if (mode == 1 && !valueOf(control, "name").empty()) want = valueOf(control, "name");
        std::string autoText;
        const IniSection* best = nullptr;
        int bestScore = -1;
        if (!env.paths.m64DataDir.empty() &&
            readAppFile(env, env.paths.m64DataDir + "/InputAutoCfg.ini", &autoText, 1u << 20))
            autoSections = parseIniOrdered(autoText);
        for (const auto& s : autoSections) {
            const int score = m64NameScore(s.name, want);
            if (score > bestScore) { bestScore = score; best = &s; }
        }
        if (!best) {
            res.source = Source::kNotMapped;
            res.notMappedWhere = "Mupen64Plus uses the keyboard for this controller";
            return res;
        }
        binds = best;
        res.notes.push_back("Profile: " + best->name);
    } else {
        res.notes.push_back("Mapping: mupen64plus.cfg");
    }
    res.source = Source::kConfig;
    static const std::pair<const char*, const char*> kNames[] = {
        {"DPad R", "dpad-right"}, {"DPad L", "dpad-left"}, {"DPad D", "dpad-down"}, {"DPad U", "dpad-up"},
        {"Start", "btn-start"}, {"Z Trig", "btn-z"}, {"B Button", "btn-b"}, {"A Button", "btn-a"},
        {"C Button R", "c-right"}, {"C Button L", "c-left"}, {"C Button D", "c-down"}, {"C Button U", "c-up"},
        {"R Trig", "btn-r"}, {"L Trig", "btn-l"}};
    for (int i = 0; i < 20; i++) if (const char* id = m64Anchor(i)) bindFor(&res.binds, id);
    for (const auto& n : kNames)
        for (const Input& in : m64Inputs(env.paths, valueOf(binds, n.first)))
            addIn(&bindFor(&res.binds, n.second)->in, in);
    // The stick: "X Axis" is the left/right pair, "Y Axis" up/down; an axis part's sign says
    // which way, anything else fills in order.
    auto stick = [&](const char* key, const char* neg, const char* pos) {
        std::vector<Input> ins = m64Inputs(env.paths, valueOf(binds, key));
        size_t next = 0;
        for (const Input& in : ins) {
            const char* id = in.kind == Input::kEvAbs ? (in.dir < 0 ? neg : pos)
                                                      : (next++ == 0 ? neg : pos);
            addIn(&bindFor(&res.binds, id)->in, in);
        }
    };
    stick("X Axis", "stick-l:left", "stick-l:right");
    stick("Y Axis", "stick-l:up", "stick-l:down");
    // CoreEvents' joystick hotkeys ("J0B9", "J0A2+", "J0H0Up"), numbers on the pad in hand.
    if (coreEvents) {
        static const std::pair<const char*, const char*> kHot[] = {
            {"Joy Mapping Save State", "Save state"}, {"Joy Mapping Load State", "Load state"},
            {"Joy Mapping Fast Forward", "Fast forward"}, {"Joy Mapping Stop", "Quit game"}};
        for (const auto& h : kHot) {
            const std::string v = trim(valueOf(coreEvents, h.first));
            if (v.size() < 4 || v[0] != 'J') continue;
            size_t i = 1;
            while (i < v.size() && isdigit((unsigned char)v[i])) i++;
            if (i >= v.size()) continue;
            const char kind = v[i++];
            int n;
            size_t j = i;
            while (j < v.size() && isdigit((unsigned char)v[j])) j++;
            if (!parseInt(v.substr(i, j - i), &n)) continue;
            Input in;
            if (kind == 'B') {
                const int code = padButtonCode(env.paths, n);
                if (code >= 0) in = Input::evKey(code);
            } else if (kind == 'A') {
                const int code = padAxisCode(env.paths, n);
                if (code >= 0) in = Input::evAbs(code, j < v.size() && v[j] == '-' ? -1 : 1);
            } else if (kind == 'H' && n >= 0 && n <= 3) {
                const std::string d = lowerOf(v.substr(j));
                if (d == "up") in = Input::evAbs(kAbsHat0Y + 2 * n, -1);
                else if (d == "down") in = Input::evAbs(kAbsHat0Y + 2 * n, 1);
                else if (d == "left") in = Input::evAbs(kAbsHat0X + 2 * n, -1);
                else if (d == "right") in = Input::evAbs(kAbsHat0X + 2 * n, 1);
            }
            if (!in.none()) res.hotkeys.push_back({h.second, {in}});
        }
    }
    return res;
}

}  // namespace

ReadResult readM64PlusFz(const ReaderEnv& env, const Context& ctx) {
    if (!env.paths.m64Cfg.empty()) return readMupen64plusLinux(env, ctx);
    ReadResult res;
    res.emulatorName = "M64Plus FZ";
    res.console = "n64";
    const std::string prefsDir = "/data/data/org.mupen64plusae.v3.fzurita/shared_prefs/";
    std::string profile = "Android Gamepad";
    std::string xml;
    if (readAppFile(env, appdef::kMupenPrefs, &xml, appdef::kMaxSettingsFile)) {
        const Prefs g = parsePrefs(xml);
        if (g.values.count("controllerProfile1")) profile = g.get("controllerProfile1");
    } else if (settingsUnread(env, appdef::kMupenPrefs)) {
        return settingsUnreadResult(res, "M64Plus FZ");   // which profile is player 1's is not known
    }
    if (!ctx.romPath.empty()) {
        const std::string md5 = fileMd5(env, ctx.romPath);
        std::string gx;
        if (!md5.empty() && readAppFile(env, prefsDir + md5 + "_preferences.xml", &gx, 1u << 20)) {
            const Prefs gp = parsePrefs(gx);
            if (gp.values.count("controllerProfile1Game")) {
                profile = gp.get("controllerProfile1Game");
                res.notes.push_back("Game profile: " + profile);
                if (profile.empty()) {   // the game's controller is turned off
                    res.source = Source::kNotMapped;
                    res.notMappedWhere = "M64Plus FZ > game settings > Controller profile";
                    return res;
                }
            }
        }
    }
    std::string map;
    bool found = false;
    std::string user;
    static const char* const kM64Profiles = "/data/data/org.mupen64plusae.v3.fzurita/files/Profiles/controller.cfg";
    if (readAppFile(env, kM64Profiles, &user, appdef::kMaxSettingsFile)) {
        const Ini ini = parseIni(user);
        auto s = ini.find(profile);
        if (s != ini.end() && s->second.count("map")) { map = s->second.at("map"); found = true; }
    } else if (settingsUnread(env, kM64Profiles)) {
        return settingsUnreadResult(res, "M64Plus FZ");   // the user's profiles, the player's among them
    }
    for (const auto& b : kM64BuiltIn)
        if (!found && profile == b.first) { map = b.second; found = true; }
    res.source = found ? Source::kConfig : Source::kDefaults;
    if (!found) {
        res.notes.push_back("Profile " + profile + " not known, default profile shown");
        map = kM64BuiltIn[0].second;
    } else {
        res.notes.push_back("Profile: " + profile);
    }
    // Pairs are command:code; a code mapped twice keeps the last (SerializableMap).
    std::map<int, int> codeToCmd;
    for (const auto& pair : split(map, ',')) {
        const size_t c = pair.find(':');
        int cmd, code;
        if (c == std::string::npos || !parseInt(pair.substr(0, c), &cmd) || !parseInt(pair.substr(c + 1), &code)) continue;
        codeToCmd[code] = cmd;
    }
    for (int i = 0; i < 20; i++) if (const char* id = m64Anchor(i)) bindFor(&res.binds, id);
    for (const auto& cc : codeToCmd) {
        Input in;
        if (cc.first >= 0) in = Input::key(cc.first);
        else in = Input::axis((-cc.first - 1) / 2, ((-cc.first) % 2) == 1 ? 1 : -1);
        if (const char* id = m64Anchor(cc.second)) addIn(&bindFor(&res.binds, id)->in, in);
        else if (const char* h = m64Hotkey(cc.second)) res.hotkeys.push_back({h, {in}});
    }
    return res;
}

// ============================================================================================
// ScummVM (partial: an engine may add its own keys)
// ============================================================================================

ReadResult readScummvm(const ReaderEnv& env, const Context&) {
    ReadResult res;
    res.emulatorName = "ScummVM";
    res.console = "scummvm";
    res.drawing = "-";   // a pointer-and-click table, not a drawing
    std::string text;
    const bool sdl = env.paths.sdlPads;
    const std::string iniPath = env.paths.scummvmIni.empty() ? std::string(appdef::kScummvmIni) : env.paths.scummvmIni;
    const bool have = readAppFile(env, iniPath, &text, appdef::kMaxSettingsFile);
    if (!have && settingsUnread(env, iniPath)) return settingsUnreadResult(res, "ScummVM");
    const Ini ini = have ? parseIni(text) : Ini();
    auto km = ini.find("keymapper");
    res.source = km != ini.end() ? Source::kConfig : Source::kDefaults;
    // The SDL backend (Linux) names the same JOY_* hardware inputs after SDL's game controller
    // (backends/keymapper/hardware-input.cpp's joystick table): each is what Thimsy Gamepad sends.
    auto hwSdl = [](const std::string& id) -> std::vector<Input> {
        static const std::pair<const char*, Sdl> kHw[] = {
            {"JOY_A", Sdl::A}, {"JOY_B", Sdl::B}, {"JOY_X", Sdl::X}, {"JOY_Y", Sdl::Y},
            {"JOY_LEFT_SHOULDER", Sdl::LShoulder}, {"JOY_RIGHT_SHOULDER", Sdl::RShoulder},
            {"JOY_LEFT_STICK", Sdl::LStick}, {"JOY_RIGHT_STICK", Sdl::RStick}, {"JOY_START", Sdl::Start},
            {"JOY_BACK", Sdl::Back}, {"JOY_GUIDE", Sdl::Guide}, {"JOY_UP", Sdl::DUp}, {"JOY_DOWN", Sdl::DDown},
            {"JOY_LEFT", Sdl::DLeft}, {"JOY_RIGHT", Sdl::DRight}, {"JOY_LEFT_TRIGGER", Sdl::LTrigger},
            {"JOY_RIGHT_TRIGGER", Sdl::RTrigger}};
        for (const auto& h : kHw) if (id == h.first) return sdlInputs(h.second);
        if (id.empty()) return {};
        return {Input::other("Keyboard " + id)};
    };
    auto hw = [](const std::string& id) -> Input {
        static const std::pair<const char*, Input> kHw[] = {
            {"JOY_A", Input::key(96)}, {"JOY_B", Input::key(97)}, {"JOY_X", Input::key(99)}, {"JOY_Y", Input::key(100)},
            {"JOY_LEFT_SHOULDER", Input::key(102)}, {"JOY_RIGHT_SHOULDER", Input::key(103)},
            {"JOY_LEFT_STICK", Input::key(106)}, {"JOY_RIGHT_STICK", Input::key(107)}, {"JOY_START", Input::key(108)},
            {"JOY_BACK", Input::key(109)}, {"JOY_GUIDE", Input::key(110)}, {"JOY_UP", Input::axis(aaxis::kHatY, -1)},
            {"JOY_DOWN", Input::axis(aaxis::kHatY, 1)}, {"JOY_LEFT", Input::axis(aaxis::kHatX, -1)},
            {"JOY_RIGHT", Input::axis(aaxis::kHatX, 1)}, {"JOY_LEFT_TRIGGER", Input::axis(aaxis::kLTrigger, 1)},
            {"JOY_RIGHT_TRIGGER", Input::axis(aaxis::kRTrigger, 1)}};
        for (const auto& h : kHw) if (id == h.first) return h.second;
        return id.empty() ? Input() : Input::other("Keyboard " + id);
    };
    // engine-default and the Android backend's keymaps (metaengine.cpp, android.cpp).
    static const struct { const char* key; const char* name; const char* def; } kActions[] = {
        {"keymap_engine-default_LCLK", "Left click", "JOY_A"},
        {"keymap_engine-default_RCLK", "Right click", "JOY_B"},
        {"keymap_engine-default_SKLI", "Skip line", "JOY_X"},
        {"keymap_engine-default_SKIP", "Skip", "JOY_Y"},
        {"keymap_engine-default_MENU", "Game menu", "JOY_LEFT_SHOULDER"},
        {"keymap_engine-default_PAUS", "Pause", ""},
        {"keymap_global_MENU", "ScummVM menu", "JOY_START"},
        {"keymap_global_VIRT", "Virtual keyboard", "JOY_BACK"},
        {"keymap_android-default_MOUSE_SLOW", "Slow mouse", "JOY_RIGHT_SHOULDER"}};
    for (const auto& a : kActions) {
        // The Android backend's own keymap is not the SDL backend's.
        if (sdl && strncmp(a.key, "keymap_android-", 15) == 0) continue;
        EmuBind* b = bindFor(&res.binds, "", a.name);
        std::string v = a.def;
        if (km != ini.end()) {
            auto it = km->second.find(a.key);
            if (it != km->second.end()) v = it->second;   // empty = unbound
        }
        for (const auto& id : split(v, ' ')) {
            if (sdl) addAll(&b->in, hwSdl(trim(id)));
            else addIn(&b->in, hw(trim(id)));
        }
    }
    EmuBind* mouse = bindFor(&res.binds, "", "Move the pointer");
    if (sdl) {
        for (Input in : {sdlStick(false, false, -1), sdlStick(false, false, 1), sdlStick(false, true, -1), sdlStick(false, true, 1)})
            addIn(&mouse->in, in);
    } else {
        for (Input in : {Input::axis(aaxis::kX, -1), Input::axis(aaxis::kX, 1), Input::axis(aaxis::kY, -1), Input::axis(aaxis::kY, 1)})
            addIn(&mouse->in, in);
    }
    res.notes.push_back("This game may add its own keys");
    return res;
}

// ============================================================================================
// SeedlessDS
// ============================================================================================

namespace {

// SeedlessDS's Linux frontend sends, for each SDL game controller element, the Android key code
// Android's built-in pad gives at that position (gammapad's Xbox-family pad: BUTTON_X 99 is the left
// button, BUTTON_Y 100 the top one; controls.md C-5A, P-1). ABXY Swap is padd's, player 1 only
// (controller-position rule): the frontend sees the positions padd sends.
struct SeedlessSdlKey {
    Sdl element;
    const char* name;   // SDL's element name
    int code;           // Android key code
};
constexpr SeedlessSdlKey kSeedlessSdlKeys[] = {
    {Sdl::A, "a", 96},                  {Sdl::B, "b", 97},
    {Sdl::X, "x", 99},                  {Sdl::Y, "y", 100},
    {Sdl::LShoulder, "leftshoulder", 102}, {Sdl::RShoulder, "rightshoulder", 103},
    // Past half travel, as Android does with persist.gammaos.gamepad.digital_triggers=1
    // (CU-SEEDLESS-LINUX-4).
    {Sdl::LTrigger, "lefttrigger", 104}, {Sdl::RTrigger, "righttrigger", 105},
    {Sdl::LStick, "leftstick", 106},    {Sdl::RStick, "rightstick", 107},
    {Sdl::Start, "start", 108},         {Sdl::Back, "back", 109},
    {Sdl::Guide, "guide", 110},
    {Sdl::DUp, "dpup", 19},             {Sdl::DDown, "dpdown", 20},
    {Sdl::DLeft, "dpleft", 21},         {Sdl::DRight, "dpright", 22},
};

// A keymap.xml code in the space the pad model reads: Android's key as it is, or with SDL's pads
// (Linux) what Thimsy Gamepad sends for the element the frontend gives that code; a code no element
// gives (a keyboard key) is nothing.
std::vector<Input> seedlessKeyIn(const ReaderPaths& p, int code) {
    if (!p.sdlPads) return {Input::key(code)};
    std::vector<Input> out;
    for (const SeedlessSdlKey& k : kSeedlessSdlKeys)
        if (k.code == code) addAll(&out, sdlInputs(k.element));
    return out;
}

}  // namespace

std::vector<std::pair<std::string, int>> seedlessSdlKeyTable() {
    std::vector<std::pair<std::string, int>> out;
    for (const SeedlessSdlKey& k : kSeedlessSdlKeys) out.emplace_back(k.name, k.code);
    return out;
}

ReadResult readSeedlessDs(const ReaderEnv& env, const Context&) {
    ReadResult res;
    res.emulatorName = "SeedlessDS";
    res.console = "nds";
    // Its data folder: Android's app, or the Linux frontend's (env.paths.seedlessData, parity-17).
    const std::string data = env.paths.seedlessData.empty() ? std::string("/data/data/com.seedlessds.app")
                                                             : env.paths.seedlessData;
    const bool sdl = env.paths.sdlPads;
    std::string xml;
    const std::string keymap = data + "/shared_prefs/keymap.xml";
    const bool have = readAppFile(env, keymap, &xml, appdef::kMaxSettingsFile);
    if (!have && settingsUnread(env, keymap)) return settingsUnreadResult(res, "SeedlessDS");
    const Prefs p = have ? parsePrefs(xml) : Prefs();
    res.source = have ? Source::kConfig : Source::kDefaults;
    static const char* const kDs[12] = {"dpad-up", "dpad-down", "dpad-left", "dpad-right", "btn-a", "btn-b",
                                        "btn-x", "btn-y", "btn-l", "btn-r", "btn-start", "btn-select"};
    static const int kDef[12] = {19, 20, 21, 22, 96, 97, 99, 100, 102, 103, 108, 109};
    const int profile = std::clamp(p.getInt("_KeyMapId", 0), 0, 2);
    const bool old = p.getInt("_KeyMapVer", 0) < 2;   // the app erases every k_ key then
    const std::string pre = profile == 0 ? "" : "p" + std::to_string(profile) + "_";
    // Two DS keys can have one key code: a key the app's key map screen took a button from falls back to
    // its default, which may be that button. The first in the app's own order (KeyMap.buttons, and the
    // Linux program's keymap_read) has it: the buttons, then the D-pad.
    static const int kOrder[12] = {4, 5, 6, 7, 8, 9, 10, 11, 0, 1, 2, 3};
    std::set<int> taken;
    for (const char* ds : kDs) bindFor(&res.binds, ds);   // the rows' order stays
    for (int i : kOrder) {
        EmuBind* b = bindFor(&res.binds, kDs[i]);
        const int code = old ? kDef[i] : p.getInt(pre + "k_" + std::to_string(i), kDef[i]);
        if (code > 0 && taken.insert(code).second) addAll(&b->in, seedlessKeyIn(env.paths, code));
    }
    // The functions (fast forward, quick save ...) are no rows here; a code one has is still taken.
    std::set<int> functions;
    for (int i = 1; i <= 9; i++) functions.insert(p.getInt(pre + "s_" + std::to_string(i), -1));
    // Fixed in code: the stick and the hat drive the D-pad; L2/R2 press L/R with _AnalogTriggers.
    static const struct { int i; int axis; int dir; } kFixed[] = {
        {0, aaxis::kY, -1}, {1, aaxis::kY, 1}, {2, aaxis::kX, -1}, {3, aaxis::kX, 1},
        {0, aaxis::kHatY, -1}, {1, aaxis::kHatY, 1}, {2, aaxis::kHatX, -1}, {3, aaxis::kHatX, 1}};
    static const Sdl kHat[4] = {Sdl::DUp, Sdl::DDown, Sdl::DLeft, Sdl::DRight};
    for (const auto& f : kFixed) {
        std::vector<Input>* in = &bindFor(&res.binds, kDs[f.i])->in;
        if (!sdl) addIn(in, Input::axis(f.axis, f.dir));
        else if (f.axis == aaxis::kHatX || f.axis == aaxis::kHatY) addAll(in, sdlInputs(kHat[f.i]));
        else addIn(in, sdlStick(false, f.axis == aaxis::kY, f.dir));
    }
    std::string cfg;
    const std::string prefs = env.paths.seedlessData.empty() ? std::string(appdef::kSeedlessPrefs)
                                                              : data + "/shared_prefs/seedless_config.xml";
    const bool analogTriggers = !readAppFile(env, prefs, &cfg, appdef::kMaxSettingsFile) ||
                                parsePrefs(cfg).get("_AnalogTriggers", "true") != "false";
    static const struct { const char* ds; int code; Sdl element; int axis; } kTriggers[] = {
        {"btn-l", 104, Sdl::LTrigger, aaxis::kLTrigger}, {"btn-r", 105, Sdl::RTrigger, aaxis::kRTrigger}};
    for (const auto& t : kTriggers) {
        if (!analogTriggers) break;
        // The Android app reads the axis whatever key 104/105 does: a pad may send both. The Linux
        // program gets one event for a trigger, and a trigger with a bind is that bind alone.
        if (env.paths.seedlessBoundTriggerIsNoShoulder && (taken.count(t.code) || functions.count(t.code))) continue;
        std::vector<Input>* in = &bindFor(&res.binds, t.ds)->in;
        if (sdl) addAll(in, sdlInputs(t.element));
        else addIn(in, Input::axis(t.axis, 1));
    }
    if (profile) res.notes.push_back("Key map profile " + std::to_string(profile + 1));
    return res;
}

// ============================================================================================
// hakuX
// ============================================================================================

ReadResult readHakuX(const ReaderEnv& env, const Context&) {
    ReadResult res;
    res.emulatorName = "hakuX";
    res.console = "xbox";
    static const std::pair<const char*, const char*> kXbox[] = {
        {"A", "btn-a"}, {"B", "btn-b"}, {"X", "btn-x"}, {"Y", "btn-y"}, {"BLACK", "btn-black"}, {"WHITE", "btn-white"},
        {"START", "btn-start"}, {"BACK", "btn-back"}, {"LTHUMB", "btn-l3"}, {"RTHUMB", "btn-r3"},
        {"DPAD_UP", "dpad-up"}, {"DPAD_DOWN", "dpad-down"}, {"DPAD_LEFT", "dpad-left"}, {"DPAD_RIGHT", "dpad-right"},
        {"LT", "btn-lt"}, {"RT", "btn-rt"}};
    std::string text;
    njson::Value v;
    const njson::Value* bind = nullptr;
    std::string used;
    static const char* const kHakuxControls = "/data/data/com.rfandango.haku_x/files/controllers.json";
    const bool gotFile = readAppFile(env, kHakuxControls, &text, appdef::kMaxSettingsFile);
    if (!gotFile && settingsUnread(env, kHakuxControls)) return settingsUnreadResult(res, "hakuX");
    if (gotFile && njson::parse(text, &v, kMaxJsonValues) && v.isObject()) {
        const njson::Value* profiles = v.find("profiles");
        char model[320];
        snprintf(model, sizeof(model), "m:%04x:%04x:%s", env.dev.vendor, env.dev.product, env.dev.name.c_str());
        for (const std::string& key : {"u:" + env.dev.descriptor, std::string(model)}) {
            if (!profiles || key == "u:") continue;
            const njson::Value* pr = profiles->find(key);
            if (pr && pr->find("bind") && pr->find("bind")->isObject()) { bind = pr->find("bind"); used = key; break; }
        }
    }
    auto parse = [](const std::string& s, std::vector<Input>* out, bool stickX, bool stickY, bool neg) {
        if (s.size() < 2) return;
        int n;
        if (s[0] == 'k' && parseInt(s.substr(1), &n)) { addIn(out, Input::key(n)); return; }
        if (s[0] != 'a') return;
        const char last = s.back();
        if (last == '+' || last == '-') {
            if (parseInt(s.substr(1, s.size() - 2), &n)) addIn(out, Input::axis(n, last == '+' ? 1 : -1));
        } else if (parseInt(s.substr(1), &n)) {
            addIn(out, Input::axis(n, (stickX || stickY) ? (neg ? -1 : 1) : 1));
        }
    };
    for (const auto& x : kXbox) bindFor(&res.binds, x.second);
    for (const char* s : {"stick-l", "stick-r"})
        for (const char* d : kDirs) bindFor(&res.binds, std::string(s) + ":" + d);
    if (!bind) {
        res.source = Source::kDefaults;
        auto k = [&](const char* id, std::vector<Input> in) { bindFor(&res.binds, id)->in = std::move(in); };
        k("btn-a", {Input::key(96)}); k("btn-b", {Input::key(97)}); k("btn-x", {Input::key(99)}); k("btn-y", {Input::key(100)});
        k("btn-black", {Input::key(103)}); k("btn-white", {Input::key(102)}); k("btn-start", {Input::key(108)});
        k("btn-back", {Input::key(109)}); k("btn-l3", {Input::key(106)}); k("btn-r3", {Input::key(107)});
        k("btn-lt", {Input::axis(aaxis::kLTrigger, 1), Input::key(104)});
        k("btn-rt", {Input::axis(aaxis::kRTrigger, 1), Input::key(105)});
        k("dpad-up", {Input::axis(aaxis::kHatY, -1)}); k("dpad-down", {Input::axis(aaxis::kHatY, 1)});
        k("dpad-left", {Input::axis(aaxis::kHatX, -1)}); k("dpad-right", {Input::axis(aaxis::kHatX, 1)});
        k("stick-l:up", {Input::axis(aaxis::kY, -1)}); k("stick-l:down", {Input::axis(aaxis::kY, 1)});
        k("stick-l:left", {Input::axis(aaxis::kX, -1)}); k("stick-l:right", {Input::axis(aaxis::kX, 1)});
        k("stick-r:up", {Input::axis(aaxis::kRZ, -1)}); k("stick-r:down", {Input::axis(aaxis::kRZ, 1)});
        k("stick-r:left", {Input::axis(aaxis::kZ, -1)}); k("stick-r:right", {Input::axis(aaxis::kZ, 1)});
        res.hotkeys.push_back({"hakuX menu", {Input::key(akey::kMode)}});
        return res;
    }
    res.source = Source::kConfig;
    res.notes.push_back(used.compare(0, 2, "u:") == 0 ? "Profile for this controller" : "Profile for this model");
    for (const auto& kv : bind->obj) {
        if (!kv.second.isArray()) continue;
        for (const auto& x : kXbox)
            if (kv.first == x.first)
                for (const auto& e : kv.second.arr) if (e.isString()) parse(e.str, &bindFor(&res.binds, x.second)->in, false, false, false);
        static const struct { const char* name; const char* anchor; bool x; } kSticks[] = {
            {"LS_X", "stick-l", true}, {"LS_Y", "stick-l", false}, {"RS_X", "stick-r", true}, {"RS_Y", "stick-r", false}};
        for (const auto& s : kSticks) {
            if (kv.first != s.name) continue;
            for (const auto& e : kv.second.arr) {
                if (!e.isString()) continue;
                const std::string a = std::string(s.anchor) + (s.x ? ":left" : ":up");
                const std::string b = std::string(s.anchor) + (s.x ? ":right" : ":down");
                const char last = e.str.empty() ? 0 : e.str.back();
                if (last == '+' || last == '-') {
                    parse(e.str, &bindFor(&res.binds, last == '-' ? a : b)->in, s.x, !s.x, last == '-');
                } else {
                    parse(e.str, &bindFor(&res.binds, a)->in, s.x, !s.x, true);
                    parse(e.str, &bindFor(&res.binds, b)->in, s.x, !s.x, false);
                }
            }
        }
    }
    return res;
}

// ============================================================================================
// Joey64
// ============================================================================================

namespace {

// Joey64's binding text (PadInput.encode): "k<keycode>" or "a<axis>+" / "a<axis>-"; anything else is none.
bool joey64Input(const std::string& s, Input* out) {
    int n;
    if (s.size() >= 2 && s[0] == 'k' && parseInt(s.substr(1), &n)) { *out = Input::key(n); return true; }
    if (s.size() >= 3 && s[0] == 'a' && (s.back() == '+' || s.back() == '-') &&
        parseInt(s.substr(1, s.size() - 2), &n)) {
        *out = Input::axis(n, s.back() == '+' ? 1 : -1);
        return true;
    }
    return false;
}

// Joey64's file name for a save name (ControlsStore.safe): path separators and the other unsafe
// characters become '_', at most 150 characters as Kotlin counts them (String.take: UTF-16 units, so a
// character outside the BMP counts 2). Cut between whole UTF-8 sequences, never inside one.
std::string joey64SafeName(const std::string& name) {
    std::string out;
    for (unsigned char c : name) out += (strchr("\\/:*?\"<>|", c) || c < 0x20) ? '_' : (char)c;
    size_t units = 0, i = 0;
    while (i < out.size()) {
        const unsigned char lead = (unsigned char)out[i];
        const int n = lead >= 0xF0 ? 2 : 1;   // a 4-byte sequence is a surrogate pair
        if (units + n > 150) break;
        units += n;
        size_t len = lead < 0x80 ? 1 : lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
        if (i + len > out.size()) len = out.size() - i;
        i += len;
    }
    return out.substr(0, i);
}

const char* joey64Anchor(const std::string& button) {
    static const std::pair<const char*, const char*> k[] = {
        {"A", "btn-a"}, {"B", "btn-b"}, {"Z", "btn-z"}, {"Start", "btn-start"}, {"L", "btn-l"}, {"R", "btn-r"},
        {"DUp", "dpad-up"}, {"DDown", "dpad-down"}, {"DLeft", "dpad-left"}, {"DRight", "dpad-right"},
        {"CUp", "c-up"}, {"CDown", "c-down"}, {"CLeft", "c-left"}, {"CRight", "c-right"}};
    for (const auto& x : k) if (button == x.first) return x.second;
    return nullptr;
}

// The first setup of a Joey64 that was never configured (the position rule its Auto map gives a pad it does
// not know, as mods/joey64-first-run.hook writes it): the bottom button is A, the left B, Z on L2. Not for
// the Cube's own pad (484b:1101): Joey64 knows it as the RG477M and its first-run Auto map puts N64 A on
// the right button (OWNER_DECISIONS_45 joey64def-4); that table (and its one-time face swap,
// PadDevices.fixToggleFaceOnce) is not written down here, so with no all.json readJoey64 claims nothing
// for that pad and names where to look (review52).
const char* const kJoey64Default[][2] = {
    {"A", "k96"}, {"B", "k99"}, {"Z", "k104"}, {"Start", "k108"}, {"L", "k102"}, {"R", "k103"},
    {"DUp", "k19"}, {"DDown", "k20"}, {"DLeft", "k21"}, {"DRight", "k22"},
    {"CUp", "a14-"}, {"CDown", "a14+"}, {"CLeft", "a11-"}, {"CRight", "a11+"}};

// A hotkey's English name, for the ones the panel already has words for.
const char* joey64Hotkey(const std::string& action) {
    static const std::pair<const char*, const char*> k[] = {
        {"Save", "Save state"}, {"Load", "Load state"}, {"NextSlot", "Next state slot"},
        {"PrevSlot", "Previous state slot"}, {"FastForward", "Fast forward"}, {"Rewind", "Rewind"},
        {"Reset", "Reset"}, {"PauseMenu", "Pause menu"}, {"Pause", "Pause"}, {"Quit", "Quit game"}};
    for (const auto& x : k) if (action == x.first) return x.second;
    return nullptr;
}

// Joey64's hotkeys when it has not written hotkeys.json (Hotkeys.kt defaults, as HOTKEYS.md lists them):
// the hotkey button (Select) then R1 saves, L1 loads, the D-pad moves the slot, R2 fast-forwards, Start quits;
// Back alone opens the pause menu.
void joey64DefaultHotkeys(ReadResult* res) {
    const Input sel = Input::key(akey::kSelect);
    res->hotkeys.push_back({"Save state", {sel, Input::key(akey::kR1)}});
    res->hotkeys.push_back({"Load state", {sel, Input::key(akey::kL1)}});
    res->hotkeys.push_back({"Next state slot", {sel, Input::key(22)}});
    res->hotkeys.push_back({"Previous state slot", {sel, Input::key(21)}});
    addHotkeyAlts(res, "Fast forward", {{sel}, withTriggerAxes(Input::key(akey::kR2))});   // R2: the trigger too
    res->hotkeys.push_back({"Quit game", {sel, Input::key(akey::kStart)}});
    res->hotkeys.push_back({"Pause menu", {Input::key(4)}});
}

// Joey64's controls folder: the platform's files folder (ReaderPaths::joey64Files, Linux's
// <JOEY64_HOME>/files), else the Android app's. The files in it are the same on both builds.
std::string joey64ControlsDir(const ReaderEnv& env) {
    const std::string files =
        env.paths.joey64Files.empty() ? std::string("/data/data/com.joeysretro.joey64/files") : env.paths.joey64Files;
    return files + "/controls/";
}

void joey64Hotkeys(const ReaderEnv& env, ReadResult* res) {
    std::string text;
    njson::Value v;
    if (!readAppFile(env, joey64ControlsDir(env) + "hotkeys.json", &text, appdef::kMaxSettingsFile) ||
        !njson::parse(text, &v, kMaxJsonValues) || !v.isObject()) {
        joey64DefaultHotkeys(res);
        return;
    }
    const njson::Value* keys = v.find("keys");
    if (!keys || !keys->isObject()) { joey64DefaultHotkeys(res); return; }
    const int button = v.getInt("button", akey::kSelect);
    const bool rewindOn = v.getBool("rewindOn", false);
    std::set<std::string> alone;
    const njson::Value* al = v.find("alone");
    if (al && al->isArray()) {
        for (const auto& a : al->arr) if (a.isString()) alone.insert(a.str);
    } else {
        alone.insert("PauseMenu");   // a file without the list keeps the default
    }
    for (const auto& kv : keys->obj) {
        const char* name = joey64Hotkey(kv.first);
        if (!name || !kv.second.isNumber()) continue;
        const int code = kv.second.asInt(-1);
        if (code < 0) continue;   // -1: not set
        // A keyboard key (the F2, F4, F6 and F8 Thimsy's Universal Hotkeys press, setup's choice) is no pad button:
        // those hotkeys are the chord rows of the hotkey profile.
        const bool padKey = code == 4 || (code >= 19 && code <= 22) || (code >= 96 && code <= 110);
        if (!padKey) continue;
        if (kv.first == "Rewind" && !rewindOn) continue;   // Rewind is off until it is turned on
        // 104 / 105: Joey64's TriggerKeys press them from an axis-only trigger.
        if (alone.count(kv.first)) addHotkeyAlts(res, name, {withTriggerAxes(Input::key(code))});
        else addHotkeyAlts(res, name, {withTriggerAxes(Input::key(button)), withTriggerAxes(Input::key(code))});
    }
}

}  // namespace

ReadResult readJoey64(const ReaderEnv& env, const Context& ctx) {
    ReadResult res;
    res.emulatorName = "Joey64";
    res.console = "n64";
    const std::string dir = joey64ControlsDir(env);
    std::string text;
    njson::Value all;
    const bool haveAll = readAppFile(env, dir + "all.json", &text, appdef::kMaxSettingsFile) &&
                         njson::parse(text, &all, kMaxJsonValues) &&
                         all.isObject();
    const njson::Value* players = haveAll ? all.find("players") : nullptr;
    const njson::Value* p1 = players && players->isArray() && !players->arr.empty() ? &players->arr[0] : nullptr;
    if (p1 && !p1->isObject()) p1 = nullptr;

    // An all.json that is there but cannot be read (caught mid-write, garbled, too big) is the player's map
    // unread, not a Joey64 that was never set up: no first-run table is shown as theirs (review 52).
    struct stat allSt;
    if (!haveAll && lstat(fullPath(env, dir + "all.json").c_str(), &allSt) == 0) {
        ALOGW("buttonmap: %sall.json could not be read (%lld bytes)", dir.c_str(), (long long)allSt.st_size);
        res.source = Source::kUnknown;
        res.notes.push_back("Joey64's controls file could not be read");
        joey64Hotkeys(env, &res);
        return res;
    }

    // Player 1's controller: the built-in pad (any pad Nano shows), none, or one named pad.
    if (p1) {
        const njson::Value* device = p1->find("device");
        const std::string kind = device ? device->getString("kind") : std::string("builtin");
        if (kind == "none" || (kind == "pad" && device->getString("descriptor") != env.dev.descriptor)) {
            res.source = Source::kNotMapped;
            res.notMappedWhere = "Joey64 > Controls > Player 1";
            joey64Hotkeys(env, &res);
            return res;
        }
    }

    // Never configured, on the Cube's own pad: Joey64's own Auto map for it, which the table above is not.
    if (!p1 && env.dev.vendor == 0x484b && env.dev.product == 0x1101) {
        res.source = Source::kNotMapped;
        res.notMappedWhere = "Joey64 > Controls > Player 1";
        joey64Hotkeys(env, &res);
        return res;
    }

    for (const auto& b : kJoey64Default) bindFor(&res.binds, joey64Anchor(b[0]));
    for (const char* s : kDirs) bindFor(&res.binds, std::string("stick-l:") + s);

    std::map<std::string, std::vector<std::string>> bound;   // N64 button -> binding texts
    std::string stick = "LeftStick";
    if (!p1) {
        res.source = Source::kDefaults;
        for (const auto& b : kJoey64Default) bound[b[0]] = {b[1]};
    } else {
        res.source = Source::kConfig;
        auto take = [&](const njson::Value& player, const std::set<std::string>* own) {
            const njson::Value* buttons = player.find("buttons");
            if (buttons && buttons->isObject())
                for (const auto& kv : buttons->obj)
                    if (kv.second.isString() && (!own || own->count(kv.first))) bound[kv.first] = {kv.second.str};
            const njson::Value* extra = player.find("extra");
            if (extra && extra->isObject())
                for (const auto& kv : extra->obj)
                    if (kv.second.isArray() && (!own || own->count(kv.first)))
                        for (const auto& e : kv.second.arr) if (e.isString()) bound[kv.first].push_back(e.str);
            if (!own || own->count("Stick")) {
                const std::string st = player.getString("stick");
                if (!st.empty()) stick = st;
            }
        };
        take(*p1, nullptr);
        // A game's own setup (games/<save name>.json): the rows its "own" list names replace All games'.
        if (!ctx.romPath.empty()) {
            std::string stem = ctx.romPath.substr(ctx.romPath.find_last_of('/') == std::string::npos ? 0 : ctx.romPath.find_last_of('/') + 1);
            const size_t dot = stem.find_last_of('.');
            if (dot != std::string::npos && dot > 0) stem.resize(dot);
            std::string gtext;
            njson::Value g;
            if (!stem.empty() && readAppFile(env, dir + "games/" + joey64SafeName(stem) + ".json", &gtext, 512u << 10) &&
                njson::parse(gtext, &g, kMaxJsonValues) && g.isObject()) {
                const njson::Value* gp = g.find("players");
                const njson::Value* g1 = gp && gp->isArray() && !gp->arr.empty() && gp->arr[0].isObject() ? &gp->arr[0] : nullptr;
                if (g1) {
                    std::set<std::string> own;
                    const njson::Value* ow = g.find("own");
                    const bool listed = ow && ow->isArray() && !ow->arr.empty() && ow->arr[0].isArray();
                    if (listed) for (const auto& r : ow->arr[0].arr) if (r.isString()) own.insert(r.str);
                    // The buttons the game owns start from nothing: its extra inputs replace All games'.
                    for (const auto& r : own) bound.erase(r);
                    take(*g1, listed ? &own : nullptr);
                    res.notes.push_back("Game override: " + joey64SafeName(stem));
                }
            }
        }
    }

    for (const auto& kv : bound) {
        const char* id = joey64Anchor(kv.first);
        if (!id) continue;
        for (const auto& t : kv.second) {
            Input in;
            // "k104" / "k105" are the trigger axes too (PlayerInput.setTriggers, past Stick feel's threshold).
            if (joey64Input(t, &in))
                for (const Input& x : withTriggerAxes(in)) addIn(&bindFor(&res.binds, id)->in, x);
        }
    }
    // The N64's analog stick: the left or right stick, or the D-pad (Joey64's Stick row).
    const bool left = stick == "LeftStick" || stick == "LeftStickDPad";
    const bool right = stick == "RightStick";
    const bool dpad = stick == "DPad" || stick == "LeftStickDPad";
    struct Dir { const char* name; int axis; int dir; int hat; int key; };
    static const Dir kStick[] = {{"up", aaxis::kY, -1, aaxis::kHatY, 19}, {"down", aaxis::kY, 1, aaxis::kHatY, 20},
                                 {"left", aaxis::kX, -1, aaxis::kHatX, 21}, {"right", aaxis::kX, 1, aaxis::kHatX, 22}};
    for (const auto& d : kStick) {
        std::vector<Input>* in = &bindFor(&res.binds, std::string("stick-l:") + d.name)->in;
        if (left) addIn(in, Input::axis(d.axis, d.dir));
        if (right) addIn(in, Input::axis(d.axis == aaxis::kX ? aaxis::kZ : aaxis::kRZ, d.dir));
        if (dpad) { addIn(in, Input::key(d.key)); addIn(in, Input::axis(d.hat, d.dir)); }
    }
    joey64Hotkeys(env, &res);
    return res;
}

// ============================================================================================
// YabaSanshiro 2 (org.devmiyax.yabasanshioro2, Thimsy's build of 1.20.55)
// ============================================================================================

namespace {

// keymap_v2.json's keys in the order PadManagerV16.kt loadSettings() puts them into its keymap
// (input code -> Saturn button, a HashMap): a code two keys share presses only the later key's button.
enum YabaSlot : int {
    kYUp, kYDown, kYLeft, kYRight, kYLTrig, kYRTrig, kYStart, kYA, kYB, kYC, kYX, kYY, kYZ,
    kYAnX, kYAnY, kYAnL, kYAnR, kYMenu, kYSlots
};
const char* const kYabaKeys[kYSlots] = {
    "BUTTON_UP", "BUTTON_DOWN", "BUTTON_LEFT", "BUTTON_RIGHT", "BUTTON_LEFT_TRIGGER", "BUTTON_RIGHT_TRIGGER",
    "BUTTON_START", "BUTTON_A", "BUTTON_B", "BUTTON_C", "BUTTON_X", "BUTTON_Y", "BUTTON_Z", "PERANALOG_AXIS_X",
    "PERANALOG_AXIS_Y", "PERANALOG_AXIS_LTRIGGER", "PERANALOG_AXIS_RTRIGGER", "MENU"};
// The Saturn pad's anchor each slot presses in the digital pad mode: a key on a 3D pad trigger slot is
// the trigger (onKeyDown turns PERANALOG_AXIS_*TRIGGER into BUTTON_*_TRIGGER); the stick slots and
// MENU press none.
const char* const kYabaAnchor[kYSlots] = {
    "dpad-up", "dpad-down", "dpad-left", "dpad-right", "btn-l", "btn-r", "btn-start", "btn-a", "btn-b", "btn-c",
    "btn-x", "btn-y", "btn-z", "", "", "btn-l", "btn-r", ""};
constexpr const char* kYabaKeymap =
    "/storage/emulated/0/Android/data/org.devmiyax.yabasanshioro2/files/yabause/keymap_v2.json";

// The file the app writes when there is none, by the player-1 pad's vendor and product
// (PadManagerV16.kt loadSettings(); a keyboard's is left out: the map is opened from a pad).
const char* yabaDeviceDefault(const DeviceId& dev) {
    static const char kHead[] =
        "{\"BUTTON_UP\":-2147450864,\"BUTTON_DOWN\":-2147483632,\"BUTTON_LEFT\":-2147450865,\"BUTTON_RIGHT\":-2147483633,";
    static const std::string kRetroidPocketPro = std::string(kHead) +
        "\"BUTTON_LEFT_TRIGGER\":-2147483625,\"BUTTON_RIGHT_TRIGGER\":-2147483626,\"BUTTON_START\":108,\"BUTTON_A\":96,"
        "\"BUTTON_B\":97,\"BUTTON_C\":103,\"BUTTON_X\":99,\"BUTTON_Y\":100,\"BUTTON_Z\":102,\"PERANALOG_AXIS_X\":-1879048192,"
        "\"PERANALOG_AXIS_Y\":-1879048191,\"PERANALOG_AXIS_LTRIGGER\":-1879048169,\"PERANALOG_AXIS_RTRIGGER\":-1879048170,"
        "\"MENU\":109,\"IS_LTRIGGER_ANALOG\":true,\"IS_RTRIGGER_ANALOG\":true}";
    static const std::string kOdin = std::string(kHead) +
        "\"BUTTON_LEFT_TRIGGER\":65535,\"BUTTON_RIGHT_TRIGGER\":65535,\"BUTTON_START\":108,\"BUTTON_A\":96,\"BUTTON_B\":97,"
        "\"BUTTON_C\":103,\"BUTTON_X\":99,\"BUTTON_Y\":100,\"BUTTON_Z\":102,\"PERANALOG_AXIS_X\":-1879048192,"
        "\"PERANALOG_AXIS_Y\":-1879048191,\"PERANALOG_AXIS_LTRIGGER\":104,\"PERANALOG_AXIS_RTRIGGER\":105,\"MENU\":109,"
        "\"IS_LTRIGGER_ANALOG\":false,\"IS_RTRIGGER_ANALOG\":false}";
    static const std::string kPs4 = std::string(kHead) +
        "\"BUTTON_LEFT_TRIGGER\":-2147483631,\"BUTTON_RIGHT_TRIGGER\":-2147483630,\"BUTTON_START\":108,\"BUTTON_A\":96,"
        "\"BUTTON_B\":97,\"BUTTON_C\":103,\"BUTTON_X\":99,\"BUTTON_Y\":100,\"BUTTON_Z\":102,\"PERANALOG_AXIS_X\":-1879048192,"
        "\"PERANALOG_AXIS_Y\":-1879048191,\"PERANALOG_AXIS_LTRIGGER\":-1879048175,\"PERANALOG_AXIS_RTRIGGER\":-1879048174,"
        "\"MENU\":109,\"IS_LTRIGGER_ANALOG\":true,\"IS_RTRIGGER_ANALOG\":true}";
    static const std::string kRg405v = std::string(kHead) +
        "\"BUTTON_LEFT_TRIGGER\":-2147483625,\"BUTTON_RIGHT_TRIGGER\":-2147483626,\"BUTTON_START\":108,\"BUTTON_A\":97,"
        "\"BUTTON_B\":96,\"BUTTON_C\":103,\"BUTTON_X\":100,\"BUTTON_Y\":99,\"BUTTON_Z\":102,\"PERANALOG_AXIS_X\":-1879048192,"
        "\"PERANALOG_AXIS_Y\":-1879048191,\"PERANALOG_AXIS_LTRIGGER\":-1879048169,\"PERANALOG_AXIS_RTRIGGER\":-1879048170,"
        "\"MENU\":109,\"IS_LTRIGGER_ANALOG\":true,\"IS_RTRIGGER_ANALOG\":true}";
    static const std::string kGenericXbox = std::string(kHead) +
        "\"BUTTON_LEFT_TRIGGER\":-2147483625,\"BUTTON_RIGHT_TRIGGER\":-2147483626,\"BUTTON_START\":108,\"BUTTON_A\":96,"
        "\"BUTTON_B\":97,\"BUTTON_C\":103,\"BUTTON_X\":99,\"BUTTON_Y\":100,\"BUTTON_Z\":102,\"PERANALOG_AXIS_X\":-1879048192,"
        "\"PERANALOG_AXIS_Y\":-1879048191,\"PERANALOG_AXIS_LTRIGGER\":-1879048169,\"PERANALOG_AXIS_RTRIGGER\":-1879048170,"
        "\"MENU\":4,\"IS_LTRIGGER_ANALOG\":true,\"IS_RTRIGGER_ANALOG\":true}";
    if (dev.product == 12289 && dev.vendor == 8226) return kRetroidPocketPro.c_str();   // Retroid Pocket Pro
    if (dev.product == 274 && dev.vendor == 8224) return kOdin.c_str();                  // AYN Odin
    if (dev.product == 773 && dev.vendor == 12933) return kRetroidPocketPro.c_str();    // Nacon: the same text
    if (dev.product == 2508 && dev.vendor == 1356) return kPs4.c_str();                 // PlayStation 4
    if (dev.product == 4353 && dev.vendor == 18507) return kRg405v.c_str();             // Anbernic RG405V
    return kGenericXbox.c_str();                                                        // anything else
}

// JSONObject.getInt as Android's org.json does it: an integer literal wraps to 32 bits (a Long's
// intValue), a fraction or a numeric string is cut toward zero and clamped; anything else fails.
bool yabaGetInt(const njson::Value& v, int* out) {
    double d;
    if (v.isNumber()) {
        d = v.num;
        if (njson::isNaN(d)) return false;   // not d != d: -ffast-math folds it
        // The range first: a cast of a double outside int64's is undefined (UBSan's float-cast-overflow).
        if (d > -9.2e18 && d < 9.2e18 && d == (double)(int64_t)d) {
            *out = (int)(int32_t)(uint32_t)(uint64_t)(int64_t)d;
            return true;
        }
    } else if (v.isString()) {
        const std::string s = trim(v.str);
        if (s.empty()) return false;
        char* end = nullptr;
        d = strtod(s.c_str(), &end);
        if (!end || *end || njson::isNaN(d)) return false;
    } else {
        return false;
    }
    *out = d >= 2147483647.0 ? INT_MAX : d <= -2147483648.0 ? INT_MIN : (int)d;
    return true;
}

// The keymap the app builds from the JSON text: code -> slot, later keys winning. False where
// loadSettings() falls back to loadDefault(): text that does not parse or a key it lacks.
bool yabaKeymap(const std::string& text, std::map<int, int>* map) {
    njson::Value v;
    if (!njson::parse(text, &v, kMaxJsonValues) || !v.isObject()) return false;
    map->clear();
    for (int s = 0; s < kYSlots; s++) {
        const njson::Value* val = nullptr;
        for (const auto& kv : v.obj)   // org.json keeps a repeated key's last value
            if (kv.first == kYabaKeys[s]) val = &kv.second;
        int code;
        if (!val || !yabaGetInt(*val, &code)) return false;
        (*map)[code] = s;
    }
    return true;
}

// loadDefault(): its stick and hat codes carry no axis flag, so they are key codes to the app.
std::map<int, int> yabaLoadDefault() {
    static const std::pair<int, int> kDefault[] = {
        {aaxis::kHatY | 0x8000, kYUp}, {aaxis::kHatY, kYDown}, {aaxis::kHatX | 0x8000, kYLeft}, {aaxis::kHatX, kYRight},
        {aaxis::kLTrigger, kYLTrig}, {aaxis::kRTrigger, kYRTrig}, {akey::kStart, kYStart}, {akey::kButtonA, kYA},
        {akey::kButtonB, kYB}, {akey::kR1, kYC}, {akey::kButtonX, kYX}, {akey::kButtonY, kYY}, {akey::kL1, kYZ},
        {aaxis::kX, kYAnX}, {aaxis::kY, kYAnY}, {aaxis::kLTrigger, kYAnL}, {aaxis::kRTrigger, kYAnR},
        {akey::kSelect, kYMenu}};
    std::map<int, int> m;
    for (const auto& d : kDefault) m[d.first] = d.second;
    return m;
}

}  // namespace

ReadResult readYabaSanshiro2(const ReaderEnv& env, const Context&) {
    ReadResult res;
    res.emulatorName = "YabaSanshiro 2";
    res.console = "saturn";
    if (!env.paths.yabasanshiro2Keymap.empty()) {
        // Linux (CU-YABA2-LINUX-1): the frontend's keymap_v2.json, the app's keys
        // with SDL game-controller names for values. The frontend writes it once
        // with its defaults and drives its pad from the same file at each start
        // (yabaParseKeymap), so the map shown is the map in use: a slot keeps its
        // default for a value that is no SDL name (yabaPadName's list), and a
        // missing file, or one that is not a JSON object, shows the defaults. One
        // that is there but unread says so. The Linux frontend has no
        // in-game menu, so no MENU key and no Start+X+Y+Z chord are shown: the
        // game is left by the universal hotkeys (F8, the shared profile).
        static const struct { const char* name; Sdl sdl; } kSdlNames[] = {
            {"a", Sdl::A}, {"b", Sdl::B}, {"x", Sdl::X}, {"y", Sdl::Y},
            {"back", Sdl::Back}, {"guide", Sdl::Guide}, {"start", Sdl::Start},
            {"leftstick", Sdl::LStick}, {"rightstick", Sdl::RStick},
            {"leftshoulder", Sdl::LShoulder}, {"rightshoulder", Sdl::RShoulder},
            {"dpup", Sdl::DUp}, {"dpdown", Sdl::DDown},
            {"dpleft", Sdl::DLeft}, {"dpright", Sdl::DRight},
            {"lefttrigger", Sdl::LTrigger}, {"righttrigger", Sdl::RTrigger},
        };
        // A stick axis on a button's slot presses it on the positive side (the frontend's padDown).
        static const struct { const char* name; bool right, vertical; } kSdlSticks[] = {
            {"leftx", false, false}, {"lefty", false, true}, {"rightx", true, false}, {"righty", true, true}};
        // Names SDL knows that Thimsy Gamepad has no input for: taken, and shown with no input.
        static const char* const kSdlOthers[] = {"misc1", "paddle1", "paddle2", "paddle3", "paddle4", "touchpad"};
        auto sdlName = [&](const std::string& s) {
            for (const auto& n : kSdlNames) if (s == n.name) return true;
            for (const auto& n : kSdlSticks) if (s == n.name) return true;
            for (const char* n : kSdlOthers) if (s == n) return true;
            return false;
        };
        static const char* const kDefault[kYSlots] = {
            "dpup", "dpdown", "dpleft", "dpright", "lefttrigger", "righttrigger",
            "start", "a", "b", "rightshoulder", "x", "y", "leftshoulder",
            "leftx", "lefty", "lefttrigger", "righttrigger", "back"};
        std::string names[kYSlots];
        for (int s = 0; s < kYSlots; s++) names[s] = kDefault[s];
        std::string text;
        res.source = Source::kDefaults;
        if (!readAppFile(env, env.paths.yabasanshiro2Keymap, &text, appdef::kMaxSettingsFile)) {
            if (settingsUnread(env, env.paths.yabasanshiro2Keymap)) return settingsUnreadResult(res, "YabaSanshiro 2");
        } else {
            njson::Value v;
            if (njson::parse(text, &v, kMaxJsonValues) && v.isObject()) {
                res.source = Source::kConfig;
                for (int s = 0; s < kYSlots; s++)
                    for (const auto& kv : v.obj)
                        if (kv.first == kYabaKeys[s] && kv.second.isString() && sdlName(kv.second.str))
                            names[s] = kv.second.str;   // a repeated key's last value that is a name
            } else {
                res.notes.push_back("Settings file not readable by YabaSanshiro 2, defaults shown");
            }
        }
        res.notes.push_back("3D pad mode not shown");
        for (int s = 0; s < kYSlots; s++)
            if (kYabaAnchor[s][0]) bindFor(&res.binds, kYabaAnchor[s]);
        for (int s = 0; s < kYSlots; s++) {
            // The digital pad, as the app's map; no menu on Linux (above).
            if (s == kYAnX || s == kYAnY || s == kYMenu) continue;
            for (const auto& n : kSdlNames) {
                if (names[s] != n.name) continue;
                for (const Input& in : sdlInputs(n.sdl))
                    addIn(&bindFor(&res.binds, kYabaAnchor[s])->in, in);
                break;
            }
            for (const auto& n : kSdlSticks)
                if (names[s] == n.name)
                    addIn(&bindFor(&res.binds, kYabaAnchor[s])->in, sdlStick(n.right, n.vertical, 1));
        }
        return res;
    }
    std::map<int, int> map;
    std::string text;
    if (!readAppFile(env, kYabaKeymap, &text, appdef::kMaxSettingsFile)) {
        if (settingsUnread(env, kYabaKeymap)) return settingsUnreadResult(res, "YabaSanshiro 2");
        res.source = Source::kDefaults;   // the app writes its pad's defaults on first use
        if (!yabaKeymap(yabaDeviceDefault(env.dev), &map)) map = yabaLoadDefault();
    } else if (yabaKeymap(text, &map)) {
        res.source = Source::kConfig;
    } else {
        res.source = Source::kDefaults;
        res.notes.push_back("Settings file not readable by YabaSanshiro 2, defaults shown");
        map = yabaLoadDefault();
    }
    // The digital pad (the app's default): the 3D pad mode is a switch in its in-game menu, kept
    // where Nano does not read it.
    res.notes.push_back("3D pad mode not shown");
    for (int s = 0; s < kYSlots; s++)
        if (kYabaAnchor[s][0]) bindFor(&res.binds, kYabaAnchor[s]);
    std::map<int, std::vector<int>> keysOf;   // slot -> the key codes on it, for the menu chord
    for (const auto& kv : map) {
        const int code = kv.first, slot = kv.second;
        Input in;
        if (code < 0) {
            // An axis (the sign bit; 0x8000 the negative half). The digital pad skips the 3D pad's slots.
            if (slot == kYAnX || slot == kYAnY || slot == kYAnL || slot == kYAnR || slot == kYMenu) continue;
            in = Input::axis(code & 0x7FFF, (code & 0x8000) ? -1 : 1);
        } else {
            // A key code. Back never reaches the keymap; 65535 is the app's "not set".
            if (code <= 0 || code >= 0x8000 || code == akey::kBack) continue;
            if (slot == kYAnX || slot == kYAnY) continue;
            in = Input::key(code);
            keysOf[slot].push_back(code);
        }
        if (slot == kYMenu) {
            res.hotkeys.push_back({"YabaSanshiro 2 menu", {in}});
            continue;
        }
        addIn(&bindFor(&res.binds, kYabaAnchor[slot])->in, in);
    }
    // Start + X + Y + Z held together opens the menu too (BasicInputDevice.showMenuCode), keys only.
    std::vector<Input> chord;
    for (int s : {kYStart, kYX, kYY, kYZ}) {
        auto it = keysOf.find(s);
        if (it == keysOf.end()) { chord.clear(); break; }
        chord.push_back(Input::key(it->second.front()));
    }
    if (chord.size() == 4) res.hotkeys.push_back({"YabaSanshiro 2 menu", chord});
    return res;
}

// ============================================================================================

ReadResult readEmulator(const ReaderEnv& env, const Context& ctx, const Catalog& cat) {
    const std::string& e = ctx.emulator;
    if (e == "retroarch") return readRetroArch(env, ctx, cat);
    if (e == "ppsspp") return readPpsspp(env, ctx);
    if (e == "dolphin") return readDolphin(env, ctx);
    if (e == "azahar") return readAzahar(env, ctx);
    if (e == "flycast") return readFlycast(env, ctx);
    if (e == "armsx2") return readArmsx2(env, ctx);
    if (e == "vita3k") return readVita3k(env, ctx);
    if (e == "watermelonds") return readWatermelonDs(env, ctx);
    if (e == "drastic-nano") return readDrasticNano(env, ctx);
    // DraStic: the Android app's preferences, or on Linux its own build's drastic.cfg (CU-BMAP).
    if (e == "drastic") return env.paths.drasticCfg.empty() ? readDrastic(env, ctx) : readDrasticCfg(env, ctx);
    if (e == "portmaster") return readPortMaster(env, ctx);
    if (e == "mupen64plus-fz") return readM64PlusFz(env, ctx);
    if (e == "scummvm") return readScummvm(env, ctx);
    if (e == "seedlessds") return readSeedlessDs(env, ctx);
    if (e == "hakux") return readHakuX(env, ctx);
    if (e == "joey64") return readJoey64(env, ctx);
    if (e == "yabasanshiro2") return readYabaSanshiro2(env, ctx);
    ReadResult res;
    res.emulatorName = e.empty() ? ctx.package : e;
    res.source = Source::kUnknown;
    res.notes.push_back("No reader for " + res.emulatorName);
    return res;
}

}  // namespace bmap
}  // namespace android
