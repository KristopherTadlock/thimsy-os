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

bool bindKey(const std::string& key) {
    for (const char* p : {"Buttons/", "D-Pad/", "IR/", "Shake/", "Swing/", "Tilt/", "Nunchuk/", "Classic/", "Hotkeys/"})
        if (hasPrefix(key, p)) return true;
    return false;
}

// A section's lines as they are in the file: the header's index and the end (the next header).
struct Span { size_t head = std::string::npos, end = 0; };
Span findSection(const std::vector<std::string>& lines, const std::string& section) {
    Span s;
    for (size_t i = 0; i < lines.size(); i++) {
        std::string n;
        if (!isSection(lines[i], &n)) continue;
        if (s.head != std::string::npos) { s.end = i; return s; }
        if (n == section) s.head = i;
    }
    if (s.head != std::string::npos) s.end = lines.size();
    return s;
}

// The text as lines without their ends; *eol gets the file's line end ("\r\n" when its first line
// has one).
std::vector<std::string> toLines(const std::string& text, std::string* eol) {
    std::vector<std::string> out;
    *eol = "\n";
    size_t from = 0;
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

std::string lower(std::string s) {
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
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
        x.title = g.getString("title");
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
    for (const auto& g : d.games)
        if (g.profile != "default" && !d.profile(g.profile)) return fail(g.id3 + ": no profile " + g.profile);
    *out = std::move(d);
    return true;
}

std::string profileText(const Profile& p, const std::string& padName) {
    std::string t = p.text;
    for (size_t at = t.find(kPadToken); at != std::string::npos; at = t.find(kPadToken, at + padName.size()))
        t.replace(at, strlen(kPadToken), padName);
    return t;
}

std::string gameText(const Game& g) {
    std::string t = std::string(kGameMarker) + "\n[Controls]\nWiimoteProfile1 = " + g.profile + "\n";
    if (g.sidevice0 >= 0) t += "[Core]\nSIDevice0 = " + std::to_string(g.sidevice0) + "\n";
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
    const std::vector<std::string> lines = toLines(text, &eol);
    const Span s = findSection(lines, section);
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
    // The motion lines are left out: the fill and restoreWiimote1 keep the user's own (wiictl53-6), so a
    // Wii Remote 1 still as Thimsy filled it, with a changed motion line, is still Thimsy's (review53).
    auto counted = [](const std::pair<std::string, std::string>& kv) {
        return kv.first != "Device" && kv.first != "Source" && !kv.second.empty()
                && kv.first.rfind("IMUAccelerometer/", 0) != 0 && kv.first.rfind("IMUGyroscope/", 0) != 0;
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
    Span s = findSection(lines, "Wiimote1");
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
            if (bindKey(k) && v.empty()) continue;
            if (k == "Options/Sideways Wiimote" || k == "Options/Upright Wiimote") continue;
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

void restoreWiimote1(std::string* text, const Profile& nunchuk, const std::string& padName) {
    std::string eol;
    std::vector<std::string> lines = toLines(*text, &eol);
    const Span s = findSection(lines, "Wiimote1");
    if (s.head == std::string::npos) return;
    std::vector<std::string> kept;
    bool device = false;
    for (size_t i = s.head + 1; i < s.end; i++) {
        std::string k, v;
        if (!keyValue(lines[i], &k, &v)) {
            if (!trim(lines[i]).empty()) kept.push_back(lines[i]);
            continue;
        }
        // The pad, Source and the motion-sensor lines the fill kept (no profile has any) stay.
        if (k == "Device" || k == "Source" || hasPrefix(k, "IMUAccelerometer/") || hasPrefix(k, "IMUGyroscope/")) {
            kept.push_back(lines[i]);
            device = device || k == "Device";
        }
    }
    for (const auto& kv : profileLines(nunchuk, padName))
        if (kv.first != "Device" || !device) kept.push_back(kv.first + " = " + kv.second);
    lines.erase(lines.begin() + (long)s.head + 1, lines.begin() + (long)s.end);
    lines.insert(lines.begin() + (long)s.head + 1, kept.begin(), kept.end());
    *text = fromLines(lines, eol);
}

bool dropCopiedLines(std::string* text, const std::string& profile, int sidevice0) {
    std::string eol;
    std::vector<std::string> lines = toLines(*text, &eol);
    // Each line of the section that is key = want (the value compared as Dolphin reads it).
    auto drop = [&](const std::string& section, const std::string& key, const std::string& want) {
        bool any = false;
        const Span s = findSection(lines, section);
        if (s.head == std::string::npos) return false;
        for (size_t i = s.end; i-- > s.head + 1;) {
            std::string k, v;
            if (keyValue(lines[i], &k, &v) && k == key && v == want) {
                lines.erase(lines.begin() + (long)i);
                any = true;
            }
        }
        return any;
    };
    if (profile.empty() || !drop("Controls", "WiimoteProfile1", profile)) return false;
    if (sidevice0 >= 0) {
        drop("Controls", "PadType0", std::to_string(sidevice0));
        drop("Core", "SIDevice0", std::to_string(sidevice0));
    }
    *text = fromLines(lines, eol);
    return true;
}

namespace {

// What a profile is in one root, for its games' files.
enum class Had : uint8_t {
    kThere,     // a profile file is there (Thimsy's or the user's): its games may name it
    kGone,      // not there, as the user wants it (deleted): its Thimsy game files go too
    kUnknown,   // not written now (a card error, a folder in its place): its game files stay as they are
};

struct Run {
    const Places& p;
    Result& r;
    std::map<std::string, std::string> shipped;          // profile name -> its hash now (with the token)
    std::map<std::string, nanoowned::FileRecord> recs;   // the sidecar's records of kOwner, read once a run

    void load() {
        for (auto& f : nanoowned::fileRecords(p.sidecar, kOwner)) recs[f.file] = f;
    }
    bool own(const std::string& path, nanoowned::FileRecord* out) const {
        auto it = recs.find(path);
        if (it == recs.end()) return false;
        *out = it->second;
        return true;
    }
    bool put(const nanoowned::FileRecord& f) {
        if (!nanoowned::recordFile(p.sidecar, f)) return false;
        recs[f.file] = f;
        return true;
    }
    bool record(const std::string& path, const std::string& state, const std::string& sha) {
        nanoowned::FileRecord f;
        f.file = path;
        f.owner = kOwner;
        f.keys = {"state"};
        f.values["state"] = state;
        f.sha256 = sha;
        return put(f);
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
    Had profile(const std::string& dir, const Profile& pr, bool fresh) {
        const std::string path = dir + "/" + pr.name + ".ini";
        const std::string want = profileText(pr, p.padName);
        const std::string wantHash = shipped[pr.name];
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
        } else if (!readText(path, &cur)) {
            r.notes.push_back(path + ": not readable; left alone");
            return Had::kThere;
        }
        if (kind == 1) {
            const std::string h = textHash(cur, p.padName);
            if (h == wantHash && cur == want) {   // ours as shipped now (written before, or pushed by hand): adopted
                if (!mine || rec.sha256 != h || stateOf(rec) != "written") record(path, "written", h);
                return Had::kThere;
            }
            // Ours in another form (another pad's name, an earlier version): replaced.
            const bool thimsys = h == wantHash || (mine && rec.sha256 == h) || shippedHash(p.data, pr.name + ".ini", h);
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
        if (!record(path, "written", wantHash)) r.notes.push_back(path + ": written, not recorded");
        r.written.push_back(path);
        return Had::kThere;
    }

    // A game's 3-letter file, by what its profile is in this root.
    void game(const std::string& dir, const Game& g, Had had, bool fresh) {
        const std::string path = dir + "/" + g.id3 + ".ini";
        const std::string want = gameText(g);
        const std::string wantHash = nanoowned::sha256Hex(want);
        const std::string name = "GameSettings/" + g.id3 + ".ini";
        nanoowned::FileRecord rec;
        const bool mine = own(path, &rec) && !(fresh && stateOf(rec) != "disabled");
        const int kind = kindOf(path);
        if (kind >= 2) return;
        std::string cur;
        if (kind == 1 && !readText(path, &cur)) return;
        const std::string h = kind == 1 ? nanoowned::sha256Hex(normalized(cur, std::string())) : std::string();
        const bool thimsys = kind == 1 && (h == wantHash || (mine && rec.sha256 == h) || shippedHash(p.data, name, h));
        auto drop = [&](const std::string& state) {
            if (kind == 1 && thimsys) {
                const int err = nanora::raRemoveFileIf(path, [&](const std::string& now) { return now == cur; });
                if (err && err != ENOENT) {
                    r.notes.push_back(path + ": could not be deleted (" + std::to_string(err) + ")");
                    return;
                }
                r.removed.push_back(path);
            }
            if ((kind == 1 && thimsys) || (mine && stateOf(rec) == "written")) record(path, state, wantHash);
        };
        if (!p.gameLayouts) { drop("disabled"); return; }    // the switch is off: Thimsy's files go
        if (had == Had::kGone) { drop("deleted"); return; }  // its profile is gone: so is the file
        if (had == Had::kUnknown) return;                     // not known now: as it is, until a later run
        if (kind == 0) {
            if (mine && stateOf(rec) == "deleted") return;
            if (mine && stateOf(rec) == "written") {
                record(path, "deleted", rec.sha256);
                r.notes.push_back(path + ": deleted by the user; not written again");
                return;
            }
        } else if (!thimsys) {
            r.notes.push_back(path + ": the user's own; " + g.id3 + " left as it is");
            return;
        } else if (h == wantHash) {
            if (!mine || stateOf(rec) != "written" || rec.sha256 != h) record(path, "written", h);
            return;
        }
        const int err = nanora::raReplaceFile(path, want, [&](bool exists, const std::string& now) {
            return !exists ? kind == 0 : now == cur;
        });
        if (err) {
            r.notes.push_back(path + ": could not be written (" + std::to_string(err) + ")");
            return;
        }
        record(path, "written", wantHash);
        r.written.push_back(path);
    }

    // Thimsy's lines Dolphin copied into a game's <ID6>.ini or <ID6>r<rev>.ini (its per-game settings
    // saved), taken out when the switch is off or the profile they name is gone. Dolphin writes these
    // files: never while it has a process.
    void copies(const std::string& dir, const std::map<std::string, Had>& had) {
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
            const Game* g = gameFor(n.substr(0, 3));
            if (!g || g->profile == "default") continue;
            auto h = had.find(g->profile);
            const bool gone = h != had.end() && h->second == Had::kGone;
            if (p.gameLayouts && !gone) continue;
            const std::string path = dir + "/" + n;
            std::string cur;
            if (kindOf(path) != 1 || !readText(path, &cur)) continue;
            std::string t = cur;
            if (!dropCopiedLines(&t, g->profile, g->sidevice0)) continue;
            const int err = nanora::raReplaceFile(path, t, [&](bool exists, const std::string& now) {
                return exists && now == cur;
            });
            if (err) {
                r.notes.push_back(path + ": could not be written (" + std::to_string(err) + ")");
                continue;
            }
            r.written.push_back(path);
            r.notes.push_back(path + ": Dolphin's copy of " + g->profile + " taken out (" +
                              (gone ? "the profile is gone" : "Wii Layouts is off") + ")");
        }
    }

    // Wii Remote 1's record: its lines (but the pad and Source) as they are now, its state ("written":
    // Thimsy's; "user": the user's from now on) and the profile a launch watches for ("" none).
    void remember(const std::string& key, const Lines& section, const std::string& state, const std::string& launch) {
        nanoowned::FileRecord w;
        w.file = key;
        w.owner = kOwner;
        std::string lines;
        for (const auto& kv : section) {
            if (kv.first == "Device" || kv.first == "Source" || kv.first == "state" || kv.first == "launch") continue;
            w.keys.push_back(kv.first);
            w.values[kv.first] = kv.second;
            lines += kv.first + " = " + kv.second + "\n";
        }
        w.values["state"] = state;
        if (!launch.empty()) w.values["launch"] = launch;
        // The record's hash (the sidecar keeps only hashed records): of the lines.
        w.sha256 = nanoowned::sha256Hex(lines);
        if (!put(w)) r.notes.push_back(key + ": not recorded");
    }
    static Lines recorded(const nanoowned::FileRecord& rec) {
        Lines out;
        for (const auto& k : rec.keys) {
            auto it = rec.values.find(k);
            if (it != rec.values.end()) out.emplace_back(k, it->second);
        }
        return out;
    }

    // Wii Remote 1: the fill once; then, while it is Thimsy's, the leak repair, a later version of the
    // layout, and the launch's watch.
    void wiimote1(const std::string& config, bool fresh) {
        const Profile* nunchuk = p.data.profile(kDefaultProfile);
        if (!nunchuk) return;
        const std::string path = config + "/WiimoteNew.ini";
        const std::string key = path + "#Wiimote1";
        const std::string id = std::string(kFillId) + config;
        const Lines body = profileLines(*nunchuk, p.padName);
        std::string text;
        const int kind = kindOf(path);
        if (kind >= 2 || (kind == 1 && !readText(path, &text))) return;
        if (fresh || !nanoowned::migrationDone(p.sidecar, id)) {
            std::string t = text;
            bool filled = false;
            if (kind == 1 && sameBinds(sectionLines(text, "Wiimote1"), body)) {
                filled = true;   // Thimsy's layout already (put there by hand before this step existed): adopted
            } else {
                Lines written;
                if (fillWiimote1(&t, *nunchuk, p.padName, &written)) {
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
            if (filled) remember(key, sectionLines(t, "Wiimote1"), "written", launchProfile());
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
        } else if (leaked && sameBinds(now, profileLines(*leaked, p.padName))) {
            // The leak: Dolphin's settings, opened during the game Nano launched, saved its profile here.
            restoreWiimote1(&t, *nunchuk, p.padName);
            why = "Wii Remote 1 had " + watched + "'s binds (saved by Dolphin during a game); Thimsy Nunchuk put back";
        } else if (sameBinds(now, recorded(rec))) {
            // As Thimsy wrote it, an earlier version of the layout: the current one.
            restoreWiimote1(&t, *nunchuk, p.padName);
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
        if (t != text || next != watched) remember(key, sectionLines(t, "Wiimote1"), "written", next);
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
    const bool running = p.running.count(kPackage) > 0;
    if (running) r.ran = Ran::kRunning;
    Run run{p, r, {}, {}};
    run.load();
    for (const auto& pr : p.data.profiles) run.shipped[pr.name] = nanoowned::sha256Hex(normalized(pr.text, std::string()));
    std::vector<std::string> done;
    for (const auto& root : p.roots) {
        if (root.config.empty() || std::find(done.begin(), done.end(), root.config) != done.end()) continue;
        done.push_back(root.config);
        // A root whose Config is not there (Dolphin never ran, the card is out): nothing is made.
        if (kindOf(root.config) != 2) continue;
        const std::string profiles = root.config + "/Profiles/Wiimote";
        const bool fresh = kindOf(profiles) == 0;
        int err = makeDirLike(root.config + "/Profiles");
        if (!err) err = makeDirLike(profiles);
        std::map<std::string, Had> had;   // none when the folder could not be made: every game file stays
        if (err) {
            r.notes.push_back(profiles + ": could not be made (" + std::to_string(err) + ")");
        } else {
            for (const auto& pr : p.data.profiles) had[pr.name] = run.profile(profiles, pr, fresh);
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
                    auto h = had.find(g.profile);
                    run.game(root.gameSettings, g, h == had.end() ? Had::kUnknown : h->second, fresh);
                }
                if (!running) run.copies(root.gameSettings, had);
            }
        }
        if (!running) run.wiimote1(root.config, fresh);
    }
    return r;
}

}  // namespace dolwii
}  // namespace android
