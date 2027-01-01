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

// Thimsy's Wii Remote layouts for Dolphin (NanoDolphinWii.h has what and why).

#include "NanoDolphinWii.h"

#include "NanoJson.h"
#include "NanoOwnedFiles.h"
#include "NanoRaConfig.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <map>
#include <set>
#include <utility>

namespace android {
namespace dolwii {
namespace {

constexpr off_t kMaxText = 256 << 10;
using Lines = std::vector<std::pair<std::string, std::string>>;

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r");
    if (a == std::string::npos) return std::string();
    return s.substr(a, s.find_last_not_of(" \t\r") - a + 1);
}

bool readText(const std::string& path, std::string* out) {
    const int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > kMaxText) {
        close(fd);
        return false;
    }
    out->clear();
    char buf[8192];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) out->append(buf, (size_t)n);
    close(fd);
    return n == 0;
}

// What is at path: 0 none, 1 a regular file, 2 a folder, 3 anything else (a link).
int kindOf(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return 0;
    if (S_ISREG(st.st_mode)) return 1;
    if (S_ISDIR(st.st_mode)) return 2;
    return 3;
}

// A folder made like its parent: owner, group and mode, the set-group-ID bit too (Dolphin's Config is
// <app>:ext_data_rw 2770 after setup, 45-dolphin-malisx2.sh). 0 or the errno.
int makeDirLike(const std::string& path) {
    const bool had = kindOf(path) == 2;
    int err = nanora::raMakeDirLike(path);
    if (err || had) return err;
    struct stat parent, now;
    const std::string dir = path.substr(0, path.find_last_of('/'));
    if (stat(dir.c_str(), &parent) == 0 && lstat(path.c_str(), &now) == 0 && (now.st_mode & 07777) != (parent.st_mode & 07777) &&
        chmod(path.c_str(), parent.st_mode & 07777) != 0)
        err = errno;
    return err;
}

bool isSection(const std::string& line, std::string* name) {
    const std::string t = trim(line);
    if (t.size() < 2 || t.front() != '[') return false;
    const size_t e = t.find(']');
    if (e == std::string::npos) return false;
    *name = t.substr(1, e - 1);
    return true;
}

bool keyValue(const std::string& line, std::string* key, std::string* value) {
    const std::string t = trim(line);
    if (t.empty() || t[0] == '#' || t[0] == ';') return false;
    const size_t eq = t.find('=');
    if (eq == std::string::npos) return false;
    *key = trim(t.substr(0, eq));
    *value = trim(t.substr(eq + 1));
    return !key->empty();
}

bool hasPrefix(const std::string& s, const char* p) { return s.compare(0, strlen(p), p) == 0; }

std::string lower(std::string s) {
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

bool bindKey(const std::string& key) {
    const std::string k = lower(key);   // Dolphin's keys are the same in any letter case
    for (const char* p : {"buttons/", "d-pad/", "ir/", "shake/", "swing/", "tilt/", "nunchuk/", "classic/", "hotkeys/"})
        if (hasPrefix(k, p)) return true;
    return false;
}

// A [Wiimote1] line that is the user's whatever layout the remote has: all but the binds, the extension
// and how the remote is held, which are a layout's. The one rule for the fill (which keeps them), sameBinds
// (which leaves them out) and restoreWiimote1 (which keeps them): the pad, Source, rumble, the motion
// sensors, the battery and speaker settings.
bool usersLine(const std::string& key) {
    return !bindKey(key) && key != "Extension" && key != "Options/Sideways Wiimote" && key != "Options/Upright Wiimote";
}

// A section's lines: the header's index and the end (the next header). A file edited by hand can have the
// section twice, or its name in another letter case: Dolphin's IniFile reads those as one section, the last
// line of a key counting, and saves them so. The later ones' lines are joined to the first here too.
struct Span { size_t head = std::string::npos, end = 0; };
Span findSection(std::vector<std::string>* lines, const std::string& section) {
    Span s;
    const std::string want = lower(section);
    std::vector<std::string> first, more, rest;   // up to the section's end, the later ones' lines, the others
    bool in = false, joined = false;
    for (const auto& l : *lines) {
        std::string n;
        if (isSection(l, &n)) {
            in = lower(n) == want;
            if (in && s.head != std::string::npos) { joined = true; continue; }
            if (in) s.head = first.size();
        }
        if (s.head == std::string::npos || (in && !joined)) first.push_back(l);
        else (in ? more : rest).push_back(l);
    }
    if (s.head == std::string::npos) return s;
    first.insert(first.end(), more.begin(), more.end());
    s.end = first.size();
    if (joined) {
        first.insert(first.end(), rest.begin(), rest.end());
        lines->swap(first);
    }
    return s;
}

// The text as lines without their ends; *eol gets the file's line end ("\r\n" when its first line
// has one). The mark some editors put before the first line (UTF-8's BOM) is no part of it, as in Dolphin.
std::vector<std::string> toLines(const std::string& text, std::string* eol) {
    std::vector<std::string> out;
    *eol = "\n";
    size_t from = hasPrefix(text, "\xEF\xBB\xBF") ? 3 : 0;
    bool first = true;
    while (from < text.size()) {
        const size_t nl = text.find('\n', from);
        std::string l = text.substr(from, nl == std::string::npos ? std::string::npos : nl - from);
        if (!l.empty() && l.back() == '\r') {
            l.pop_back();
            if (first) *eol = "\r\n";
        }
        first = false;
        out.push_back(l);
        if (nl == std::string::npos) break;
        from = nl + 1;
    }
    return out;
}

std::string fromLines(const std::vector<std::string>& lines, const std::string& eol) {
    std::string out;
    for (const auto& l : lines) out += l + eol;
    return out;
}

bool sameValue(const std::string& a, const std::string& b) {
    const std::string x = trim(a), y = trim(b);
    if (x == y) return true;
    if (lower(x) == lower(y) && (lower(x) == "true" || lower(x) == "false")) return true;
    char* ea = nullptr;
    char* eb = nullptr;
    const double da = strtod(x.c_str(), &ea), db = strtod(y.c_str(), &eb);
    return !x.empty() && !y.empty() && ea && *ea == '\0' && eb && *eb == '\0' && da == db;
}

bool defaultSetting(const std::string& v) {
    const std::string l = lower(trim(v));
    return l == "false" || l == "none" || l == "0";
}

std::string stateOf(const nanoowned::FileRecord& r) {
    auto it = r.values.find("state");
    return it == r.values.end() ? std::string() : it->second;
}

}  // namespace

const Profile* Data::profile(const std::string& name) const {
    for (const auto& p : profiles)
        if (p.name == name) return &p;
    return nullptr;
}

std::string Game::playerProfile(int n) const {
    if (n <= 1) return profile;
    return (others.empty() ? profile : others) + " P" + std::to_string(n);
}

bool parseGames(const std::string& json, Data* out) {
    njson::Value v;
    if (json.size() > (1u << 20) || !njson::parse(json, &v) || !v.isObject()) return false;
    const njson::Value* games = v.find("games");
    if (!games || !games->isArray()) return false;
    out->games.clear();
    out->history.clear();
    for (const auto& g : games->arr) {
        if (!g.isObject()) continue;
        Game x;
        x.id3 = g.getString("id3");
        x.profile = g.getString("profile");
        x.others = g.getString("others");
        x.title = g.getString("title");
        x.dpad = g.getString("dpad") == "dpad";
        if (const njson::Value* s = g.find("sidevice0"); s && s->isNumber()) x.sidevice0 = s->asInt(-1);
        // A 3-letter id names the file: letters and digits only.
        if (x.id3.size() != 3 || x.profile.empty() ||
            !std::all_of(x.id3.begin(), x.id3.end(), [](char c) { return isalnum((unsigned char)c); }))
            continue;
        out->games.push_back(x);
    }
    if (const njson::Value* h = v.find("history"); h && h->isArray())
        for (const auto& e : h->arr) {
            if (!e.isObject()) continue;
            Shipped s;
            s.name = e.getString("name");
            s.version = e.getInt("version");
            s.sha256 = e.getString("sha256");
            if (!s.name.empty() && s.sha256.size() == 64) out->history.push_back(s);
        }
    return true;
}

bool shipsDpad(const Data& d, const std::string& package, bool layoutsOn, bool isWii, const std::string& id6) {
    if (!layoutsOn || !isWii || id6.size() != 6 || (package != kPackage && package != kPackageMmjr)) return false;
    const std::string id3 = id6.substr(0, 3);
    for (const auto& g : d.games)
        if (g.id3 == id3) return g.dpad;
    return false;
}

bool loadData(const std::string& dir, Data* out, std::string* why) {
    std::string json;
    auto fail = [&](const std::string& w) {
        if (why) *why = w;
        return false;
    };
    if (!readText(dir + "/games.json", &json)) return fail(dir + "/games.json: not readable");
    Data d;
    if (!parseGames(json, &d)) return fail(dir + "/games.json: not the table");
    njson::Value v;
    njson::parse(json, &v);
    const njson::Value* profiles = v.find("profiles");
    if (!profiles || !profiles->isArray()) return fail(dir + "/games.json: no profiles");
    for (const auto& e : profiles->arr) {
        Profile p;
        p.name = e.getString("name");
        const std::string file = e.getString("file");
        if (p.name.empty() || p.name.find('/') != std::string::npos || file.empty() || file.find("..") != std::string::npos)
            return fail(dir + "/games.json: a bad profile entry");
        if (!readText(dir + "/" + file, &p.text)) return fail(dir + "/" + file + ": not readable");
        if (p.text.compare(0, strlen(kMarker), kMarker) != 0 || p.text.find("\n[Profile]\n") == std::string::npos)
            return fail(dir + "/" + file + ": not a Thimsy profile");
        d.profiles.push_back(p);
    }
    for (const auto& g : d.games) {
        if (g.profile != "default" && !d.profile(g.profile)) return fail(g.id3 + ": no profile " + g.profile);
        // Players 2-4's own layout needs a file, so a named profile for player 1 too.
        if (!g.others.empty() && (g.profile == "default" || !d.profile(g.others)))
            return fail(g.id3 + ": players 2-4: no profile " + g.others);
    }
    *out = std::move(d);
    return true;
}

std::string profileText(const Profile& p, const std::string& padName) {
    std::string t = p.text;
    for (size_t at = t.find(kPadToken); at != std::string::npos; at = t.find(kPadToken, at + padName.size()))
        t.replace(at, strlen(kPadToken), padName);
    return t;
}

std::string profileNameFor(const Profile& p, int player) {
    return player <= 1 ? p.name : p.name + " P" + std::to_string(player);
}

std::string profileTextFor(const Profile& p, int player, const std::string& padName) {
    if (player <= 1) return profileText(p, padName);
    std::string t = p.text;
    const std::string device = "Android/" + std::to_string(player) + "/Thimsy Player " +
                               std::to_string(player);
    for (size_t at = t.find("Android/1/" + std::string(kPadToken)); at != std::string::npos;
         at = t.find("Android/1/" + std::string(kPadToken), at + device.size()))
        t.replace(at, strlen("Android/1/") + strlen(kPadToken), device);
    // The slot's own vibrator, unqualified; Device Sensors is player 1's motion device and a
    // P2-P4 profile must not name it (no IMU lines either: none of the shipped profiles has any).
    const std::string sensors = "`Android/0/Device Sensors:Motor 0`";
    for (size_t at = t.find(sensors); at != std::string::npos; at = t.find(sensors, at + 9))
        t.replace(at, sensors.size(), "`Motor 0`");
    return t;
}

std::string gameText(const Game& g) {
    // All four remotes named (the section 15.3 invariant): naming only WiimoteProfile1 would
    // leave remotes 2-4 empty in Dolphin's IniFile::Load.
    std::string t = std::string(kGameMarker) + "\n[Controls]\n";
    for (int n = 1; n <= 4; n++)
        t += "WiimoteProfile" + std::to_string(n) + " = " + g.playerProfile(n) + "\n";
    if (g.sidevice0 >= 0) {
        t += "[Core]\n";
        for (int n = 0; n < 4; n++)
            t += "SIDevice" + std::to_string(n) + " = " + std::to_string(g.sidevice0) + "\n";
    }
    return t;
}

std::string normalized(const std::string& text, const std::string& /*padName*/) {
    std::string eol;
    std::vector<std::string> lines = toLines(text, &eol);
    for (auto& l : lines) {
        std::string k, v;
        if (!keyValue(l, &k, &v) || k != "Device" || !hasPrefix(v, "Android/")) continue;
        // Android/<n>/<name>: any name back to the token (the pad's name may have changed since).
        const size_t s2 = v.find('/', 8);
        if (s2 != std::string::npos && s2 > 8 && s2 + 1 < v.size() &&
            std::all_of(v.begin() + 8, v.begin() + (long)s2, [](char c) { return isdigit((unsigned char)c); }))
            l = "Device = " + v.substr(0, s2 + 1) + kPadToken;
    }
    return fromLines(lines, "\n");
}

std::string textHash(const std::string& text, const std::string& padName) {
    return nanoowned::sha256Hex(normalized(text, padName));
}

bool shippedHash(const Data& d, const std::string& name, const std::string& h) {
    for (const auto& s : d.history)
        if (s.name == name && s.sha256 == h) return true;
    return false;
}

Lines sectionLines(const std::string& text, const std::string& section) {
    Lines out;
    std::string eol;
    std::vector<std::string> lines = toLines(text, &eol);
    const Span s = findSection(&lines, section);
    if (s.head == std::string::npos) return out;
    for (size_t i = s.head + 1; i < s.end; i++) {
        std::string k, v;
        if (keyValue(lines[i], &k, &v)) out.emplace_back(k, v);
    }
    return out;
}

Lines profileLines(const Profile& p, const std::string& padName) {
    return sectionLines(profileText(p, padName), "Profile");
}

bool wiimoteBound(const std::string& iniText) {
    for (const auto& kv : sectionLines(iniText, "Wiimote1"))
        if (bindKey(kv.first) && !kv.second.empty()) return true;
    return false;
}

bool sameBinds(const Lines& section, const Lines& profile) {
    // The user's lines are left out: the fill and restoreWiimote1 keep them (wiictl53-6), so a Wii
    // Remote 1 still as Thimsy filled it, with a changed motion or rumble line, is still Thimsy's (review53).
    auto counted = [](const std::pair<std::string, std::string>& kv) {
        return !usersLine(kv.first) && !kv.second.empty();
    };
    std::map<std::string, std::string> a, b;
    for (const auto& kv : section)
        if (counted(kv)) a[kv.first] = kv.second;
    for (const auto& kv : profile)
        if (counted(kv)) b[kv.first] = kv.second;
    for (const auto& kv : b) {
        auto it = a.find(kv.first);
        if (it == a.end()) {
            if (defaultSetting(kv.second)) continue;
            return false;
        }
        if (!sameValue(it->second, kv.second)) return false;
    }
    for (const auto& kv : a)
        if (!b.count(kv.first)) return false;
    return true;
}

std::string imuDefault(const std::string& key) {
    static const std::pair<const char*, const char*> kImu[] = {
        {"IMUAccelerometer/Up", "Accel Up"}, {"IMUAccelerometer/Down", "Accel Down"},
        {"IMUAccelerometer/Left", "Accel Left"}, {"IMUAccelerometer/Right", "Accel Right"},
        {"IMUAccelerometer/Forward", "Accel Forward"}, {"IMUAccelerometer/Backward", "Accel Backward"},
        {"IMUGyroscope/Pitch Up", "Gyro Pitch Up"}, {"IMUGyroscope/Pitch Down", "Gyro Pitch Down"},
        {"IMUGyroscope/Roll Left", "Gyro Roll Left"}, {"IMUGyroscope/Roll Right", "Gyro Roll Right"},
        {"IMUGyroscope/Yaw Left", "Gyro Yaw Left"}, {"IMUGyroscope/Yaw Right", "Gyro Yaw Right"}};
    for (const auto& i : kImu)
        if (key == i.first) return std::string("`Android/0/Device Sensors:") + i.second + "`";
    return std::string();
}

bool fillWiimote1(std::string* text, const Profile& nunchuk, const std::string& padName, Lines* written) {
    if (wiimoteBound(*text)) return false;
    std::string eol;
    std::vector<std::string> lines = toLines(*text, &eol);
    Span s = findSection(&lines, "Wiimote1");
    if (s.head == std::string::npos) {
        lines.push_back("[Wiimote1]");
        s.head = lines.size() - 1;
        s.end = lines.size();
    }
    // What the section keeps: everything but the motion-sensor lines that are Dolphin's own default
    // (one the user changed stays), empty binds and the remote's orientation (the layout is for a
    // remote held upright with the Nunchuk). The extension, whatever it was, is the body's: with no
    // binds it carried no choice of the user's, and Nunchuk binds on another extension do nothing.
    std::vector<std::string> kept;
    std::map<std::string, bool> has;
    std::string ext;
    for (const auto& kv : profileLines(nunchuk, padName))
        if (kv.first == "Extension") ext = kv.second;
    written->clear();
    for (size_t i = s.head + 1; i < s.end; i++) {
        std::string k, v;
        if (keyValue(lines[i], &k, &v)) {
            const std::string def = imuDefault(k);
            if (!def.empty() && v == def) continue;
            if (k != "Extension" && !usersLine(k)) continue;
            if (k == "Extension" && !ext.empty()) {
                if (v != ext) {
                    kept.push_back("Extension = " + ext);
                    written->emplace_back(k, ext);
                    has[k] = true;
                    continue;
                }
            }
            has[k] = true;
        }
        kept.push_back(lines[i]);
    }
    // Trailing blank lines stay after the section's lines.
    std::vector<std::string> tail;
    while (!kept.empty() && trim(kept.back()).empty()) {
        tail.insert(tail.begin(), kept.back());
        kept.pop_back();
    }
    for (const auto& kv : profileLines(nunchuk, padName)) {
        // The pad's name and rumble the user has stay (the extension is set above); the rest of the
        // body is added.
        if ((kv.first == "Device" || kv.first == "Extension" || kv.first == "Rumble/Motor") && has.count(kv.first)) continue;
        kept.push_back(kv.first + " = " + kv.second);
        written->push_back(kv);
    }
    kept.insert(kept.end(), tail.begin(), tail.end());
    lines.erase(lines.begin() + (long)s.head + 1, lines.begin() + (long)s.end);
    lines.insert(lines.begin() + (long)s.head + 1, kept.begin(), kept.end());
    *text = fromLines(lines, eol);
    return true;
}

void restoreWiimote1(std::string* text, const Profile& nunchuk, const std::string& padName, const Lines& leaked,
                     const Lines& before) {
    std::string eol;
    std::vector<std::string> lines = toLines(*text, &eol);
    const Span s = findSection(&lines, "Wiimote1");
    if (s.head == std::string::npos) return;
    std::vector<std::string> kept;
    std::set<std::string> has;
    for (size_t i = s.head + 1; i < s.end; i++) {
        std::string k, v;
        if (!keyValue(lines[i], &k, &v)) {
            if (!trim(lines[i]).empty()) kept.push_back(lines[i]);
            continue;
        }
        if (!usersLine(k)) continue;
        // The game's layout brought this line (its rumble) and took the user's away.
        if (k != "Device" && std::find(leaked.begin(), leaked.end(), std::make_pair(k, v)) != leaked.end()) continue;
        kept.push_back(lines[i]);
        has.insert(k);
    }
    for (const auto& kv : before)
        if (usersLine(kv.first) && has.insert(kv.first).second) kept.push_back(kv.first + " = " + kv.second);
    // A line of the user's that is not there was taken out by them (rumble switched off): not added.
    for (const auto& kv : profileLines(nunchuk, padName))
        if (!usersLine(kv.first) || (kv.first == "Device" && !has.count(kv.first)))
            kept.push_back(kv.first + " = " + kv.second);
    lines.erase(lines.begin() + (long)s.head + 1, lines.begin() + (long)s.end);
    lines.insert(lines.begin() + (long)s.head + 1, kept.begin(), kept.end());
    *text = fromLines(lines, eol);
}

bool dropCopiedLines(std::string* text, const std::string& profile, int sidevice0, const std::string& others) {
    if (profile.empty() || gameProfile1(*text) != profile) return false;
    std::string eol;
    std::vector<std::string> lines = toLines(*text, &eol);
    // Each line of the section that is key = want.
    auto drop = [&](const std::string& section, const std::string& key, const std::string& want) {
        const Span s = findSection(&lines, section);
        if (s.head == std::string::npos) return;
        for (size_t i = s.end; i-- > s.head + 1;) {
            std::string k, v;
            if (keyValue(lines[i], &k, &v) && k == key && v == want) lines.erase(lines.begin() + (long)i);
        }
    };
    drop("Controls", "WiimoteProfile1", profile);
    for (int n = 2; n <= 4; n++) {
        // Either layout: a copy Dolphin made before the game had one of its own for players 2-4 too.
        drop("Controls", "WiimoteProfile" + std::to_string(n), profile + " P" + std::to_string(n));
        if (!others.empty())
            drop("Controls", "WiimoteProfile" + std::to_string(n), others + " P" + std::to_string(n));
    }
    if (sidevice0 >= 0) {
        for (int n = 0; n < 4; n++) {
            drop("Controls", "PadType" + std::to_string(n), std::to_string(sidevice0));
            drop("Core", "SIDevice" + std::to_string(n), std::to_string(sidevice0));
        }
    }
    *text = fromLines(lines, eol);
    return true;
}

bool completeProfiles(std::string* text, const std::string& profile, const std::string& others) {
    if (profile.empty()) return false;
    std::string eol;
    std::vector<std::string> lines = toLines(*text, &eol);
    const Span s = findSection(&lines, "Controls");
    if (s.head == std::string::npos) return false;
    bool has1 = false;
    std::set<int> has;
    for (size_t i = s.head + 1; i < s.end; i++) {
        std::string k, v;
        if (!keyValue(lines[i], &k, &v)) continue;
        if (k == "WiimoteProfile1") has1 = v == profile;
        for (int n = 2; n <= 4; n++)
            if (k == "WiimoteProfile" + std::to_string(n)) has.insert(n);
    }
    if (!has1) return false;
    std::vector<std::string> add;
    for (int n = 2; n <= 4; n++)
        if (!has.count(n))
            add.push_back("WiimoteProfile" + std::to_string(n) + " = " +
                          (others.empty() ? profile : others) + " P" + std::to_string(n));
    if (add.empty()) return false;
    lines.insert(lines.begin() + (long)s.end, add.begin(), add.end());
    *text = fromLines(lines, eol);
    return true;
}

bool moveToOthers(std::string* text, const std::string& profile, const std::string& others) {
    if (profile.empty() || others.empty() || others == profile) return false;
    std::string eol;
    std::vector<std::string> lines = toLines(*text, &eol);
    const Span s = findSection(&lines, "Controls");
    if (s.head == std::string::npos) return false;
    size_t at[5] = {};   // the lines WiimoteProfile1..4 (the last of each counts, as in Dolphin)
    for (size_t i = s.head + 1; i < s.end; i++) {
        std::string k, v;
        if (!keyValue(lines[i], &k, &v)) continue;
        for (int n = 1; n <= 4; n++)
            if (k == "WiimoteProfile" + std::to_string(n))
                at[n] = v == (n == 1 ? profile : profile + " P" + std::to_string(n)) ? i : 0;
    }
    for (int n = 1; n <= 4; n++)
        if (!at[n]) return false;
    for (int n = 2; n <= 4; n++)
        lines[at[n]] = "WiimoteProfile" + std::to_string(n) + " = " + others + " P" + std::to_string(n);
    *text = fromLines(lines, eol);
    return true;
}

std::string gameProfile1(const std::string& text) {
    std::string eol;
    std::vector<std::string> lines = toLines(text, &eol);
    const Span s = findSection(&lines, "Controls");
    std::string name;
    if (s.head == std::string::npos) return name;
    for (size_t i = s.head + 1; i < s.end; i++) {
        std::string k, v;
        if (keyValue(lines[i], &k, &v) && k == "WiimoteProfile1") name = v;
    }
    return name;
}

std::string userProfileCopy(const std::string& text, int player) {
    std::string eol;
    std::vector<std::string> lines = toLines(text, &eol);
    const std::string device = "Device = Android/" + std::to_string(player) + "/Thimsy Player " +
                               std::to_string(player);
    const Span s = findSection(&lines, "Profile");
    if (s.head == std::string::npos) {   // no [Profile]: not a profile file; as it is
        return text;
    }
    for (size_t i = s.head + 1; i < s.end; i++) {
        std::string k, v;
        if (keyValue(lines[i], &k, &v) && k == "Device") {
            lines[i] = device;
            return fromLines(lines, eol);
        }
    }
    lines.insert(lines.begin() + (long)s.head + 1, device);
    return fromLines(lines, eol);
}

bool migrateDeviceLines(std::string* text, const std::string& oldName) {
    if (oldName.empty() || oldName == "Thimsy Player 1") return false;
    bool changed = false;
    std::string out;
    for (size_t pos = 0; pos < text->size();) {
        const size_t at = text->find("Android/", pos);
        if (at == std::string::npos) { out += text->substr(pos); break; }
        size_t i = at + 8;
        while (i < text->size() && isdigit((unsigned char)(*text)[i])) i++;
        // Controller number 1 only (section 15.3): the old virtual pad was Android/1/<old name>.
        // Android/2/<old name> and up are a real pad of that name the user bound to another port
        // (an Xbox pad named like the old virtual one); moving it to player 1 would be wrong.
        if (i == at + 9 && (*text)[at + 8] == '1' && i < text->size() && (*text)[i] == '/' &&
            text->compare(i + 1, oldName.size(), oldName) == 0) {
            const size_t after = i + 1 + oldName.size();
            const char next = after < text->size() ? (*text)[after] : '\0';
            // The whole name, or a qualified token `Android/1/<name>:...`.
            bool ends = next == ':' || next == '`' || next == '\n' || next == '\r' || next == '\0';
            if (!ends && (next == ' ' || next == '\t')) {
                // Only trailing blanks to the line's end: a longer name is another device.
                size_t j = after;
                while (j < text->size() && ((*text)[j] == ' ' || (*text)[j] == '\t')) j++;
                ends = j >= text->size() || (*text)[j] == '\n' || (*text)[j] == '\r';
            }
            if (ends) {
                out += text->substr(pos, at - pos) + "Android/1/Thimsy Player 1";
                pos = after;
                changed = true;
                continue;
            }
        }
        out += text->substr(pos, at + 8 - pos);
        pos = at + 8;
    }
    if (changed) *text = out;
    return changed;
}

namespace {

// What a profile is in one root, for its games' files.
enum class Had : uint8_t {
    kThere,     // a profile file is there (Thimsy's or the user's): its games may name it
    kGone,      // not there, as the user wants it (deleted): its Thimsy game files go too
    kUnknown,   // not written now (a card error, a folder in its place): its game files stay as they are
};

// A game's 3-letter file as it is now.
struct GameFile {
    std::string path, text, hash;
    int kind = 0;           // kindOf
    bool mine = false;      // Thimsy has a record of it (rec)
    bool thimsys = false;   // its text is one Thimsy wrote
    nanoowned::FileRecord rec;
    bool written() const { return mine && stateOf(rec) == "written"; }
};

struct Run {
    const Places& p;
    Result& r;
    std::string pad;                                     // player 1's pad in this root (padFor)
    std::map<std::string, std::string> shipped;          // profile name -> its hash now (with the token)
    std::map<std::string, nanoowned::FileRecord> recs;   // the sidecar's records of kOwner, read once a run
    // Records not in the sidecar yet: written together (flush), not one synced rewrite of the sidecar
    // for each of the hundred-odd files. A run cut short before it loses nothing it wrote: the next one
    // knows Thimsy's files by their shipped hashes and records them again. Files about to be deleted
    // have no such second look, so they are recorded first (removeTaken).
    std::map<std::string, nanoowned::FileRecord> pending;
    std::vector<GameFile> taken;                         // game files to delete once that is recorded
    // The sidecar is there and cannot be read: a file that is not there may be one the user deleted, so
    // it is not written (but in a Dolphin installed again).
    bool blind = false;
    // This root's folders moved by Move Emulator Files: (folder now, folder before), Root::configBefore.
    std::vector<std::pair<std::string, std::string>> moved;
    // What the profiles are in this root, by name: player 1's copy, and the worst of players 2-4's
    // (a game names its profile's first and its others' (or its profile's) P2-P4, Game::playerProfile).
    struct Hads {
        std::map<std::string, Had> first, rest;
    };

    void load() {
        for (auto& f : nanoowned::fileRecords(p.sidecar, kOwner)) recs[f.file] = f;
        bool usable = true;
        if (recs.empty()) nanoowned::migrationDone(p.sidecar, kFillId, &usable);
        blind = !usable;
        if (blind) r.notes.push_back(p.sidecar + ": not readable; no missing file is written");
    }
    bool own(const std::string& path, nanoowned::FileRecord* out) const {
        auto it = recs.find(path);
        for (size_t i = 0; it == recs.end() && i < moved.size(); i++) {   // recorded before a move
            const std::string& now = moved[i].first;
            if (path.size() > now.size() && path.compare(0, now.size(), now) == 0 && path[now.size()] == '/')
                it = recs.find(moved[i].second + path.substr(now.size()));
        }
        if (it == recs.end()) return false;
        *out = it->second;
        return true;
    }
    void put(const nanoowned::FileRecord& f) {
        recs[f.file] = f;
        pending[f.file] = f;
    }
    bool flush() {
        std::vector<nanoowned::FileRecord> all;
        for (const auto& kv : pending) all.push_back(kv.second);
        pending.clear();
        if (nanoowned::recordFiles(p.sidecar, all)) return true;
        r.notes.push_back(p.sidecar + ": " + std::to_string(all.size()) + " file(s) not recorded");
        return false;
    }
    void record(const std::string& path, const std::string& state, const std::string& sha) {
        nanoowned::FileRecord f;
        f.file = path;
        f.owner = kOwner;
        f.keys = {"state"};
        f.values["state"] = state;
        f.sha256 = sha;
        put(f);
    }
    const Game* gameFor(const std::string& id3) const {
        for (const auto& g : p.data.games)
            if (g.id3 == id3) return &g;
        return nullptr;
    }
    // The table profile of the game being launched, when it is one Wii Remote 1 could take in a leak.
    std::string launchProfile() const {
        const Game* g = p.launchId3.size() == 3 ? gameFor(p.launchId3) : nullptr;
        return g && g->profile != "default" && g->profile != kDefaultProfile ? g->profile : std::string();
    }

    // A profile in one root: written, updated or left (the user's).
    // fresh: the folder was made now (Dolphin installed again, its data gone): earlier records of
    // files the user deleted do not count.
    Had profile(const std::string& dir, const Profile& pr, bool fresh, int player = 1) {
        const std::string name = profileNameFor(pr, player);
        const std::string path = dir + "/" + name + ".ini";
        const std::string want = profileTextFor(pr, player, pad);
        const std::string wantHash = shipped[name];
        nanoowned::FileRecord rec;
        const bool mine = own(path, &rec) && !fresh;
        const int kind = kindOf(path);
        if (kind >= 2) {
            r.notes.push_back(path + ": not a file; left alone");
            return Had::kUnknown;
        }
        std::string cur;
        if (kind == 0) {
            if (mine && stateOf(rec) == "deleted") return Had::kGone;   // the user deleted it before
            if (mine && stateOf(rec) == "written") {                     // the user deleted it now
                record(path, "deleted", rec.sha256);
                r.notes.push_back(path + ": deleted by the user; not written again");
                return Had::kGone;
            }
            if (blind && !fresh) return Had::kUnknown;
        } else if (!readText(path, &cur)) {
            r.notes.push_back(path + ": not readable; left alone");
            return Had::kThere;
        }
        if (kind == 1) {
            const std::string h = textHash(cur, pad);
            if (h == wantHash && cur == want) {   // ours as shipped now (written before, or pushed by hand): adopted
                if (!mine || rec.sha256 != h || stateOf(rec) != "written") record(path, "written", h);
                return Had::kThere;
            }
            // Ours in another form (another pad's name, an earlier version): replaced.
            const bool thimsys = h == wantHash || (mine && rec.sha256 == h) || shippedHash(p.data, name + ".ini", h);
            if (!thimsys) return Had::kThere;   // the user's own: never touched, and still there for the game
        }
        const int err = nanora::raReplaceFile(path, want, [&](bool exists, const std::string& now) {
            return !exists ? kind == 0 : now == cur;   // nothing changed it since it was read
        });
        if (err) {
            r.notes.push_back(path + ": could not be written (" + std::to_string(err) + ")");
            // The earlier version is still there for its games; a new one that failed is tried again.
            return kind == 1 ? Had::kThere : Had::kUnknown;
        }
        record(path, "written", wantHash);
        r.written.push_back(path);
        return Had::kThere;
    }

    // False when it cannot be told (a folder or a link in its place, not readable). wantHash: the hash of
    // what the table has for the game now ("" nothing).
    bool look(const std::string& dir, const std::string& id3, const std::string& wantHash, bool fresh, GameFile* f) const {
        f->path = dir + "/" + id3 + ".ini";
        f->mine = own(f->path, &f->rec) && !(fresh && stateOf(f->rec) != "disabled");
        f->kind = kindOf(f->path);
        if (f->kind >= 2 || (f->kind == 1 && !readText(f->path, &f->text))) return false;
        if (f->kind == 0) return true;
        f->hash = nanoowned::sha256Hex(normalized(f->text, std::string()));
        f->thimsys = f->hash == wantHash || (f->mine && f->rec.sha256 == f->hash) ||
                     shippedHash(p.data, "GameSettings/" + id3 + ".ini", f->hash);
        return true;
    }

    // Thimsy's game file to be deleted (removeTaken), the user's left; state: "disabled" (written again when
    // it is wanted again) or "deleted".
    void take(const GameFile& f, const std::string& state) {
        const bool there = f.kind == 1 && f.thimsys;
        if (!there && !f.written()) return;
        record(f.path, f.kind == 0 ? "deleted" : state, there ? f.hash : f.rec.sha256);
        if (there) taken.push_back(f);
    }

    // The records first, all in one write, then the deletions: a file gone whose record still says "written"
    // is one the user deleted, for good, also after a run cut short in between.
    void removeTaken() {
        const bool recorded = flush();
        for (const auto& f : taken) {
            if (!recorded && f.written()) {
                r.notes.push_back(f.path + ": not recorded; left as it is until the next run");
                continue;
            }
            const int err = nanora::raRemoveFileIf(f.path, [&](const std::string& now) { return now == f.text; });
            if (err && err != ENOENT) {
                r.notes.push_back(f.path + ": could not be deleted (" + std::to_string(err) + ")");
                continue;
            }
            r.removed.push_back(f.path);
        }
        taken.clear();
    }

    // A game's 3-letter file, by what its profile is in this root.
    void game(const std::string& dir, const Game& g, Had had, bool fresh) {
        const std::string want = gameText(g);
        const std::string wantHash = nanoowned::sha256Hex(want);
        GameFile f;
        if (!look(dir, g.id3, wantHash, fresh, &f)) return;
        if (!p.gameLayouts) { take(f, "disabled"); return; }    // the switch is off: Thimsy's files go
        if (had == Had::kGone) { take(f, "deleted"); return; }  // its profile is gone: so is the file
        if (had == Had::kUnknown) return;                        // not known now: as it is, until a later run
        if (f.kind == 0) {
            if (f.mine && stateOf(f.rec) == "deleted") return;
            if (f.written()) {
                record(f.path, "deleted", f.rec.sha256);
                r.notes.push_back(f.path + ": deleted by the user; not written again");
                return;
            }
            if (blind && !fresh) return;
        } else if (!f.thimsys) {
            r.notes.push_back(f.path + ": the user's own; " + g.id3 + " left as it is");
            return;
        } else if (f.hash == wantHash) {
            if (!f.written() || f.rec.sha256 != f.hash) record(f.path, "written", f.hash);
            return;
        }
        const int err = nanora::raReplaceFile(f.path, want, [&](bool exists, const std::string& now) {
            return !exists ? f.kind == 0 : now == f.text;
        });
        if (err) {
            r.notes.push_back(f.path + ": could not be written (" + std::to_string(err) + ")");
            return;
        }
        record(f.path, "written", wantHash);
        r.written.push_back(f.path);
    }

    // The files Thimsy wrote for games this version of the table has no layout for (taken out of it, or on
    // Wii Remote 1 now): nothing but their records names them, and the old layout would stay for good.
    // "disabled", so a later table that has the game again writes its file again.
    void retired(const std::string& dir) {
        std::vector<std::string> ids;
        for (const auto& kv : recs) {
            std::string path = kv.first;   // <dir>/<ID3>.ini, or the same in the folder before a move
            for (const auto& m : moved)
                if (m.first == dir && path.compare(0, m.second.size() + 1, m.second + "/") == 0)
                    path = dir + path.substr(m.second.size());
            if (path.size() != dir.size() + 8 || path.compare(0, dir.size() + 1, dir + "/") != 0 ||
                path.compare(path.size() - 4, 4, ".ini") != 0 || stateOf(kv.second) != "written")
                continue;
            const std::string id3 = path.substr(dir.size() + 1, 3);
            const Game* g = gameFor(id3);
            if (!g || g->profile == "default") ids.push_back(id3);
        }
        for (const auto& id3 : ids) {
            GameFile f;
            if (look(dir, id3, std::string(), false, &f)) take(f, "disabled");
        }
    }

    // Whether an earlier version of the table gave the game this profile (its file is in the history);
    // *sidevice0 gets what it said of the GameCube pad, *others the layout it had for players 2-4 ("" the
    // same). One of their own first: dropCopiedLines takes the lines of a copy from before it too.
    bool shippedBefore(const std::string& id3, const std::string& profile, int* sidevice0, std::string* others) const {
        std::vector<std::string> rest;
        for (const auto& pr : p.data.profiles)
            if (pr.name != profile) rest.push_back(pr.name);
        rest.push_back(std::string());
        Game g;
        g.id3 = id3;
        g.profile = profile;
        for (const auto& o : rest) {
            g.others = o;
            for (int device : {-1, 0}) {
                g.sidevice0 = device;
                if (!shippedHash(p.data, "GameSettings/" + id3 + ".ini", nanoowned::sha256Hex(gameText(g)))) continue;
                *sidevice0 = device;
                *others = o;
                return true;
            }
        }
        return false;
    }

    // What a game's profiles are in this root: the worse of the copies it names, its profile's player 1
    // and its others' (or its profile's) players 2-4 (a file may name them only while all are there). A
    // copy no game names (Co-Star's player 1) counts for none (review58-7).
    static Had gameHad(const Hads& had, const std::string& profile, const std::string& others) {
        Had worst = Had::kThere;
        const std::pair<const std::map<std::string, Had>*, std::string> named[] = {
            {&had.first, profile}, {&had.rest, others.empty() ? profile : others}};
        for (const auto& [map, name] : named) {
            if (name.empty()) continue;
            auto it = map->find(name);
            const Had h = it == map->end() ? Had::kUnknown : it->second;
            if (h == Had::kGone) return h;
            if (h == Had::kUnknown) worst = h;
        }
        return worst;
    }

    // Thimsy's lines Dolphin copied into a game's <ID6>.ini or <ID6>r<rev>.ini (its per-game settings
    // saved), taken out when the switch is off or the profile they name is gone. Dolphin writes these
    // files: never while it has a process.
    void copies(const std::string& dir, const Hads& had) {
        DIR* d = opendir(dir.c_str());
        if (!d) return;
        std::vector<std::string> names;
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n.size() < 10 || n.compare(n.size() - 4, 4, ".ini") != 0) continue;
            const std::string stem = n.substr(0, n.size() - 4);
            bool ok = std::all_of(stem.begin(), stem.begin() + 6, [](char c) { return isalnum((unsigned char)c); });
            if (stem.size() > 6)
                ok = ok && stem.size() > 7 && stem[6] == 'r' &&
                     std::all_of(stem.begin() + 7, stem.end(), [](char c) { return isdigit((unsigned char)c); });
            if (ok) names.push_back(n);
        }
        closedir(d);
        std::sort(names.begin(), names.end());
        for (const auto& n : names) {
            const std::string id3 = n.substr(0, 3);
            const Game* g = gameFor(id3);
            std::string profile = g && g->profile != "default" ? g->profile : std::string();
            std::string others = g ? g->others : std::string();
            int sidevice0 = g ? g->sidevice0 : -1;
            const std::string shippedAs = "GameSettings/" + id3 + ".ini";
            if (profile.empty() && (p.gameLayouts || std::none_of(p.data.history.begin(), p.data.history.end(),
                                                                  [&](const Shipped& s) { return s.name == shippedAs; })))
                continue;
            const std::string path = dir + "/" + n;
            std::string cur;
            if (kindOf(path) != 1 || !readText(path, &cur)) continue;
            if (!p.gameLayouts) {
                // The switch takes back a copy of the layout an earlier version gave the game too.
                const std::string named = gameProfile1(cur);
                if (!named.empty() && named != profile && shippedBefore(id3, named, &sidevice0, &others)) profile = named;
            }
            const Had h = gameHad(had, profile, others);
            const bool gone = h == Had::kGone;
            std::string t = cur;
            if (p.gameLayouts && !gone) {
                // The invariant in a user's own file too (section 15.3): a file naming only
                // WiimoteProfile1 gets its P2-P4 lines added, nothing else touched, and only
                // while those profile copies are there.
                if (h != Had::kThere) continue;
                // Or all three name player 1's layout, as Thimsy wrote them before the game had one of
                // its own for players 2-4: that one now.
                if (!moveToOthers(&t, profile, others) && !completeProfiles(&t, profile, others)) continue;
                const int err = nanora::raReplaceFile(path, t, [&](bool exists, const std::string& now) {
                    return exists && now == cur;
                });
                if (err) {
                    r.notes.push_back(path + ": could not be completed (" + std::to_string(err) + ")");
                    continue;
                }
                r.written.push_back(path);
                r.notes.push_back(path + ": WiimoteProfile2-4 set (" + (others.empty() ? profile : others) +
                                  " P2-P4); remotes 2-4 are not left empty");
                continue;
            }
            if (!dropCopiedLines(&t, profile, sidevice0, others)) continue;
            const int err = nanora::raReplaceFile(path, t, [&](bool exists, const std::string& now) {
                return exists && now == cur;
            });
            if (err) {
                r.notes.push_back(path + ": could not be written (" + std::to_string(err) + ")");
                continue;
            }
            r.written.push_back(path);
            r.notes.push_back(path + ": Dolphin's copy of " + profile + " taken out (" +
                              (gone ? "the profile is gone" : "Wii Layouts is off") + ")");
        }
    }

    // Wii Remote 1's record: its lines (but the pad and Source) as they are now, its state ("written":
    // Thimsy's; "user": the user's from now on) and the profile a launch watches for ("" none).
    static bool inRecord(const std::string& k) { return k != "Device" && k != "Source" && k != "state" && k != "launch"; }
    bool remember(const std::string& key, const Lines& section, const std::string& state, const std::string& launch) {
        nanoowned::FileRecord w;
        w.file = key;
        w.owner = kOwner;
        std::string lines;
        for (const auto& kv : section) {
            if (!inRecord(kv.first)) continue;
            w.keys.push_back(kv.first);
            w.values[kv.first] = kv.second;
            lines += kv.first + " = " + kv.second + "\n";
        }
        w.values["state"] = state;
        if (!launch.empty()) w.values["launch"] = launch;
        // The record's hash (the sidecar keeps only hashed records): of the lines.
        w.sha256 = nanoowned::sha256Hex(lines);
        put(w);
        if (flush()) return true;   // before the fill's migration id: a recorded fill always has its lines
        r.notes.push_back(key + ": not recorded");
        return false;
    }
    // Whether the record of a Thimsy layout says this already: the lines (the user's too: a leak takes them
    // away, and they come back from here) and the watch.
    static bool remembered(const nanoowned::FileRecord& rec, const Lines& section, const std::string& launch) {
        std::map<std::string, std::string> now;
        for (const auto& kv : section)
            if (inRecord(kv.first)) now[kv.first] = kv.second;
        now["state"] = "written";
        if (!launch.empty()) now["launch"] = launch;
        return now == rec.values;
    }
    static Lines recorded(const nanoowned::FileRecord& rec) {
        Lines out;
        for (const auto& k : rec.keys) {
            auto it = rec.values.find(k);
            if (it != rec.values.end()) out.emplace_back(k, it->second);
        }
        return out;
    }

    // Player 1's pad name in one root: the slot device's, or, with Controller Enable off, the old name
    // while slots56 has not renamed that root's files (Places::controllerEnable). A root renamed while
    // the setting was on keeps the slot device's name: nothing is undone.
    std::string padFor(const Root& root) const {
        if (p.controllerEnable || p.oldPadName.empty() || p.oldPadName == p.padName) return p.padName;
        bool usable = true;   // a sidecar that cannot be read says "done": the real pad's name then
        const bool renamed = nanoowned::migrationDone(p.sidecar, std::string(kSlots56Id) + root.config, &usable);
        return renamed && usable ? p.padName : p.oldPadName;
    }

    // slots56 (section 18): every Dolphin file naming the old pad, Android/1/<old name>, names
    // Thimsy Player 1 instead. Once per Config folder, only while Dolphin is not running;
    // Hotkeys.ini is never touched (req 10). A failure is retried at the next run. Not with Controller
    // Enable off (Places::controllerEnable): that pad is a real one then, and no slot device exists.
    void slots56(const Root& root) {
        if (!p.controllerEnable) return;
        if (p.oldPadName.empty() || p.oldPadName == "Thimsy Player 1") return;
        const std::string id = std::string(kSlots56Id) + root.config;
        if (nanoowned::migrationDone(p.sidecar, id)) return;
        std::vector<std::string> files = {root.config + "/GCPadNew.ini",
                                          root.config + "/WiimoteNew.ini"};
        for (const char* sub : {"/Profiles/GCPad", "/Profiles/Wiimote"}) {
            const std::string dir = root.config + sub;
            if (DIR* d = opendir(dir.c_str())) {
                while (dirent* e = readdir(d)) {
                    const std::string n = e->d_name;
                    if (n.size() > 4 && n.compare(n.size() - 4, 4, ".ini") == 0)
                        files.push_back(dir + "/" + n);
                }
                closedir(d);
            }
        }
        if (!root.gameSettings.empty()) {
            if (DIR* d = opendir(root.gameSettings.c_str())) {
                while (dirent* e = readdir(d)) {
                    const std::string n = e->d_name;
                    if (n.size() > 4 && n.compare(n.size() - 4, 4, ".ini") == 0)
                        files.push_back(root.gameSettings + "/" + n);
                }
                closedir(d);
            }
        }
        std::sort(files.begin(), files.end());
        bool failed = false;
        std::vector<std::string> changed;
        for (const auto& path : files) {
            std::string cur;
            if (kindOf(path) != 1 || !readText(path, &cur)) continue;
            std::string t = cur;
            if (!migrateDeviceLines(&t, p.oldPadName)) continue;
            const int err = nanora::raReplaceFile(path, t, [&](bool exists, const std::string& now) {
                return exists && now == cur;
            });
            if (err) {
                failed = true;
                r.notes.push_back(path + ": slots56 could not be written (" + std::to_string(err) + ")");
                continue;
            }
            changed.push_back(path);
            r.written.push_back(path);
        }
        // A user's own game file naming only WiimoteProfile1 (section 15.3, "a user profile -> a PN
        // copy of it with the Device changed"): the profile's P2-P4 copies, then the three lines, so
        // Dolphin's load of that profile does not leave remotes 2-4 empty (the section 15.3 invariant).
        // Only profiles that are there: a Thimsy one has its copies from this run's profile step, a
        // user's own is copied from its file. A copy that is already there is the user's, kept.
        if (!root.gameSettings.empty()) {
            const std::string profDir = root.config + "/Profiles/Wiimote";
            for (const auto& path : files) {
                if (path.compare(0, root.gameSettings.size() + 1, root.gameSettings + "/") != 0) continue;
                std::string cur;
                if (kindOf(path) != 1 || !readText(path, &cur)) continue;
                const std::string prof = gameProfile1(cur);
                if (prof.empty() || prof[0] == '.' || prof.find('/') != std::string::npos) continue;
                // Players 2-4 on the game's own layout for them, as in the file Thimsy writes.
                const std::string file = path.substr(root.gameSettings.size() + 1);
                const Game* g = gameFor(file.substr(0, 3));
                const std::string rest = g && g->profile == prof && !g->others.empty() ? g->others : prof;
                std::string t = cur;
                if (!completeProfiles(&t, prof, rest)) continue;   // all four lines are there
                std::string base;
                const bool userOwn = p.data.profile(prof) == nullptr;
                if (userOwn && (kindOf(profDir + "/" + prof + ".ini") != 1 ||
                                !readText(profDir + "/" + prof + ".ini", &base)))
                    continue;   // names no profile that is there: not completed
                bool all = true;
                std::vector<std::string> made;
                for (int n = 2; n <= 4 && all; n++) {
                    const std::string copy = profDir + "/" + rest + " P" + std::to_string(n) + ".ini";
                    const int kind = kindOf(copy);
                    if (kind == 1) continue;
                    if (kind != 0 || !userOwn) { all = false; break; }
                    const int err = nanora::raReplaceFile(copy, userProfileCopy(base, n),
                                                          [](bool exists, const std::string&) { return !exists; });
                    if (err) {
                        failed = true;
                        all = false;
                        r.notes.push_back(copy + ": slots56 could not write the copy (" + std::to_string(err) + ")");
                        break;
                    }
                    made.push_back(copy);
                }
                for (const auto& m : made) {
                    changed.push_back(m);
                    r.written.push_back(m);
                }
                if (!all) continue;
                const int err = nanora::raReplaceFile(path, t, [&](bool exists, const std::string& now) {
                    return exists && now == cur;
                });
                if (err) {
                    failed = true;
                    r.notes.push_back(path + ": slots56 could not complete it (" + std::to_string(err) + ")");
                    continue;
                }
                changed.push_back(path);
                r.written.push_back(path);
                r.notes.push_back(path + ": slots56 added WiimoteProfile2-4 (" + rest + " P2-P4)");
            }
        }
        if (!failed && !nanoowned::recordMigration(p.sidecar, id, changed)) failed = true;
        if (!changed.empty())
            r.notes.push_back(root.config + ": slots56 renamed Android/1/" + p.oldPadName +
                              " to Android/1/Thimsy Player 1 in " +
                              std::to_string(changed.size()) + " file(s)");
    }

    // Wii Remote 1: the fill once, and again when the whole file is gone (Dolphin would make it anew, with
    // no Wii button bound); then, while it is Thimsy's, the leak repair, a later version of the layout, and
    // the launch's watch.
    void wiimote1(const std::string& config, bool fresh) {
        const Profile* nunchuk = p.data.profile(kDefaultProfile);
        if (!nunchuk) return;
        const std::string path = config + "/WiimoteNew.ini";
        const std::string key = path + "#Wiimote1";
        const std::string id = std::string(kFillId) + config;
        const Lines body = profileLines(*nunchuk, pad);
        std::string text;
        const int kind = kindOf(path);
        if (kind >= 2 || (kind == 1 && !readText(path, &text))) return;
        if (fresh || kind == 0 || !nanoowned::migrationDone(p.sidecar, id)) {
            std::string t = text;
            bool filled = false;
            if (kind == 1 && sameBinds(sectionLines(text, "Wiimote1"), body)) {
                filled = true;   // Thimsy's layout already (put there by hand before this step existed): adopted
            } else {
                Lines written;
                if (fillWiimote1(&t, *nunchuk, pad, &written)) {
                    const int err = nanora::raReplaceFile(path, t, [&](bool exists, const std::string& now) {
                        return exists ? now == text : kind == 0;
                    });
                    if (err) {
                        r.notes.push_back(path + ": could not be written (" + std::to_string(err) + "); tried again");
                        return;
                    }
                    r.written.push_back(path);
                    filled = true;
                }   // else the user's binds: never filled, never repaired
            }
            // Not recorded: not done either. The next run finds the layout there and records both.
            if (filled && !remember(key, sectionLines(t, "Wiimote1"), "written", launchProfile())) return;
            nanoowned::recordMigration(p.sidecar, id, filled ? std::vector<std::string>{path} : std::vector<std::string>{});
            return;
        }
        nanoowned::FileRecord rec;
        if (!own(key, &rec) || stateOf(rec) != "written" || kind != 1) return;
        const Lines now = sectionLines(text, "Wiimote1");
        auto lw = rec.values.find("launch");
        const std::string watched = lw == rec.values.end() ? std::string() : lw->second;
        const Profile* leaked = watched.empty() ? nullptr : p.data.profile(watched);
        std::string t = text;
        std::string why;
        if (sameBinds(now, body)) {
            // Thimsy's layout as it is now.
        } else if (leaked && sameBinds(now, profileLines(*leaked, pad))) {
            // The leak: Dolphin's settings, opened during the game Nano launched, saved its profile here.
            restoreWiimote1(&t, *nunchuk, pad, profileLines(*leaked, pad), recorded(rec));
            why = "Wii Remote 1 had " + watched + "'s binds (saved by Dolphin during a game); Thimsy Nunchuk put back";
        } else if (sameBinds(now, recorded(rec))) {
            // As Thimsy wrote it, an earlier version of the layout: the current one.
            restoreWiimote1(&t, *nunchuk, pad);
            why = "Wii Remote 1 had Thimsy's earlier layout; the current Thimsy Nunchuk written";
        } else {
            // Changed in Dolphin's settings, or a layout chosen there on purpose (Thimsy Sideways too):
            // the user's from now on.
            remember(key, now, "user", std::string());
            r.notes.push_back(path + ": Wii Remote 1 changed by the user; left to them from now on");
            return;
        }
        if (t != text) {
            const int err = nanora::raReplaceFile(path, t, [&](bool exists, const std::string& cur) {
                return exists && cur == text;
            });
            if (err) {
                r.notes.push_back(path + ": could not be written (" + std::to_string(err) + ")");
                return;
            }
            r.written.push_back(path);
            r.notes.push_back(path + ": " + why);
        }
        // The watch: set for a launch of a table game, cleared by any other run (a leak is repaired once).
        const std::string next = launchProfile();
        const Lines last = sectionLines(t, "Wiimote1");
        if (!remembered(rec, last, next)) remember(key, last, "written", next);
    }

    // A launch while Dolphin still has a process (cached after the last game): WiimoteNew.ini waits, but
    // the watch is Thimsy's own record and moves to this game, or a leak during it would read as the
    // user's choice for good. Not while Wii Remote 1 holds anything but Thimsy's layout: that may be the
    // earlier game's leak, still to be put back.
    void watchLaunch(const std::string& config) {
        const std::string next = launchProfile();
        const Profile* nunchuk = p.data.profile(kDefaultProfile);
        if (next.empty() || !nunchuk) return;
        const std::string path = config + "/WiimoteNew.ini";
        const std::string key = path + "#Wiimote1";
        nanoowned::FileRecord rec;
        std::string text;
        if (!own(key, &rec) || stateOf(rec) != "written" || kindOf(path) != 1 || !readText(path, &text)) return;
        const Lines now = sectionLines(text, "Wiimote1");
        if (sameBinds(now, profileLines(*nunchuk, pad)) && !remembered(rec, now, next)) remember(key, now, "written", next);
    }
};

}  // namespace

Result run(const Places& p) {
    Result r;
    if (p.data.profiles.empty()) {
        r.ran = Ran::kNoData;
        return r;
    }
    // While Dolphin has a process (a cached one too) only the files it reads and never writes: the
    // profiles and the 3-letter game files.
    const bool running = p.running.count(kPackage) + p.running.count(kPackageMmjr) > 0;
    if (running) r.ran = Ran::kRunning;
    Run run{p, r, p.padName, {}, {}, {}, {}, false, {}};
    run.load();
    for (const auto& pr : p.data.profiles)
        for (int n = 1; n <= 4; n++)
            run.shipped[profileNameFor(pr, n)] =
                nanoowned::sha256Hex(normalized(profileTextFor(pr, n, p.padName), std::string()));
    std::vector<std::string> done;
    for (const auto& root : p.roots) {
        if (root.config.empty() || std::find(done.begin(), done.end(), root.config) != done.end()) continue;
        done.push_back(root.config);
        // A root whose Config is not there (Dolphin never ran, the card is out): nothing is made.
        const int kind = kindOf(root.config);
        if (kind == 3) r.notes.push_back(root.config + ": a link, not a folder; left alone");   // never silent
        if (kind != 2) continue;
        run.moved.clear();
        if (!root.configBefore.empty() && root.configBefore != root.config)
            run.moved.push_back({root.config, root.configBefore});
        if (!root.gameSettings.empty() && !root.gameSettingsBefore.empty() && root.gameSettingsBefore != root.gameSettings)
            run.moved.push_back({root.gameSettings, root.gameSettingsBefore});
        run.pad = run.padFor(root);
        const std::string profiles = root.config + "/Profiles/Wiimote";
        const bool fresh = kindOf(profiles) == 0;
        int err = makeDirLike(root.config + "/Profiles");
        if (!err) err = makeDirLike(profiles);
        Run::Hads had;   // none when the folder could not be made: every game file stays
        if (err) {
            r.notes.push_back(profiles + ": could not be made (" + std::to_string(err) + ")");
        } else {
            for (const auto& pr : p.data.profiles) {
                // Profiles before game files, all four players: a game file may name a copy only
                // while it is there (player 1's, and the worst of players 2-4's).
                had.first[pr.name] = run.profile(profiles, pr, fresh, 1);
                Had worst = Had::kThere;
                for (int n = 2; n <= 4; n++) {
                    const Had h = run.profile(profiles, pr, fresh, n);
                    if (h == Had::kGone) worst = Had::kGone;
                    else if (h == Had::kUnknown && worst == Had::kThere) worst = Had::kUnknown;
                }
                had.rest[pr.name] = worst;
            }
            run.flush();
        }
        if (!root.gameSettings.empty()) {
            const bool gsThere = kindOf(root.gameSettings) == 2;
            // GameSettings is made (like Config's parent) only to write into it.
            int gerr = 0;
            if (!gsThere && p.gameLayouts) gerr = makeDirLike(root.gameSettings);
            if (gerr) {
                r.notes.push_back(root.gameSettings + ": could not be made (" + std::to_string(gerr) + ")");
            } else if (gsThere || p.gameLayouts) {
                for (const auto& g : p.data.games) {
                    if (g.profile == "default") continue;
                    run.game(root.gameSettings, g, Run::gameHad(had, g.profile, g.others), fresh);
                }
                run.retired(root.gameSettings);
                run.removeTaken();
                if (!running) run.copies(root.gameSettings, had);
            }
        }
        if (!running) run.slots56(root);
        if (running) run.watchLaunch(root.config);
        else run.wiimote1(root.config, fresh);
    }
    return r;
}

}  // namespace dolwii
}  // namespace android
