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

#define LOG_TAG "NanoMenu"

#include "NanoHakuxSetup.h"

#include "NanoAppFiles.h"

#include <dirent.h>
#include <fcntl.h>
#include <log/log.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <set>

namespace android {
namespace nanohakux {

namespace {

// A volume whose folders system_server gives (NanoUriGrant.parse, as NanoRomSeed's grantVolume; one it refuses
// holds back every other folder): 1234-ABCD, an NTFS drive's 16 hex digits, 32 of them, or a UUID.
bool isVolumeUuid(const std::string& v) {
    std::string form;
    for (char c : v) form += c == '-' ? '-' : 'x';
    return v.find_first_not_of("0123456789ABCDEFabcdef-") == std::string::npos
           && (form == "xxxx-xxxx" || form == std::string(16, 'x') || form == std::string(32, 'x')
               || form == "xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx");
}

// One folder name, as the ROM-folder seeding takes them (NanoRomSeed allowedRel, NanoUriGrant): any
// name but "." and "..", without control characters, ':', '|' (the grant command's separator), '\\'
// or '/'. Spaces inside a name are names users give folders: the RG Cube's card has
// "Roms/Microsoft Xbox", which hakuX was never given before (drives52). Not a space at either end
// (the grant channel trims its argument, so another folder would be granted) and only UTF-8 (the
// property it goes through refuses anything else, which would hold back every folder).
bool isFolderName(const std::string& s) {
    if (s.empty() || s == "." || s == ".." || s.front() == ' ' || s.back() == ' ') return false;
    for (unsigned char c : s)
        if (c < 0x20 || c == 0x7f || c == ':' || c == '|' || c == '\\' || c == '/') return false;
    for (size_t i = 0; i < s.size();) {   // well-formed UTF-8, shortest forms, no surrogates
        const unsigned char c = (unsigned char)s[i];
        size_t n = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        if (n == 0 || i + n > s.size() || (n == 2 && c < 0xC2) || (n == 4 && c > 0xF4)) return false;
        for (size_t k = 1; k < n; k++)
            if (((unsigned char)s[i + k] & 0xC0) != 0x80) return false;
        if (n == 3) {
            const unsigned char d = (unsigned char)s[i + 1];
            if ((c == 0xE0 && d < 0xA0) || (c == 0xED && d >= 0xA0)) return false;
        }
        if (n == 4) {
            const unsigned char d = (unsigned char)s[i + 1];
            if ((c == 0xF0 && d < 0x90) || (c == 0xF4 && d >= 0x90)) return false;
        }
        i += n;
    }
    return true;
}

// A folder below a volume's root whose every name isFolderName takes, not in one system_server never gives
// (NanoUriGrant.PROTECTED, as NanoRomSeed's allowedRel): asked for, it is refused every time, and hakuX got none
// of its folders. A first name ROMs, in any case, becomes "ROMs", as before, so the folders earlier builds gave
// hakuX keep their grants (drives52 review: another spelling of the same folder would be granted anew and the
// old one taken back).
bool givenRel(std::string* rel) {
    const size_t top = std::min(rel->find('/'), rel->size());
    for (size_t a = 0; a <= rel->size();) {
        const size_t b = std::min(rel->find('/', a), rel->size());
        if (!isFolderName(rel->substr(a, b - a))) return false;
        a = b + 1;
    }
    const std::string first = nanobios::lowerStr(rel->substr(0, top));
    for (const char* p : {"android", "dcim", "pictures", "movies", "recordings", "documents", "nano backup"})
        if (first == p) return false;
    if (first == "roms") rel->replace(0, top, "ROMs");
    return true;
}

std::string folderKey(const Folder& f) { return f.volume + ":" + nanobios::lowerStr(f.rel); }

// The same for a folder as hakuX lists it, a user's pick included.
std::string uriKey(const std::string& uri) { return nanobios::lowerStr(sdUriDecode(uri)); }

// child is a folder somewhere in parent. A whole volume's URI ends with its ':'.
bool isInside(const std::string& child, const std::string& parent) {
    std::string p = uriKey(parent);
    if (p.empty()) return false;
    if (p.back() != ':') p += '/';
    return uriKey(child).compare(0, p.size(), p) == 0;
}

bool contains(const std::vector<std::string>& v, const std::string& s) {
    return std::find(v.begin(), v.end(), s) != v.end();
}

std::string joinLines(const std::vector<std::string>& v) {
    std::string out;
    for (const auto& s : v) out += (out.empty() ? "" : "\n") + s;
    return out;
}

}  // namespace

bool folderOf(const std::string& path, Folder* out) {
    std::string p = path;
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    if (!nanobios::safePath(p)) return false;
    std::string volume, rest;
    for (const char* pre : {"/data/media/0/", "/sdcard/", "/storage/emulated/0/", "/storage/self/primary/"}) {
        if (p.compare(0, strlen(pre), pre) == 0) {
            volume = "primary";
            rest = p.substr(strlen(pre));
            break;
        }
    }
    if (volume.empty()) {
        for (const char* pre : {"/storage/", "/mnt/media_rw/"}) {
            if (p.compare(0, strlen(pre), pre) != 0) continue;
            const size_t sl = p.find('/', strlen(pre));
            if (sl == std::string::npos) return false;
            volume = p.substr(strlen(pre), sl - strlen(pre));
            rest = p.substr(sl + 1);
            break;
        }
        if (!isVolumeUuid(volume)) return false;
    }
    // Any length: a grant too long for the command property goes in a file (sdUriCommand).
    if (!givenRel(&rest)) return false;
    *out = Folder{volume, rest};
    return true;
}

std::string folderUri(const Folder& f) { return azaharTreeUri(f.volume, f.rel); }

bool uriFolder(const std::string& uri, Folder* out) {
    const std::string prefix = appdef::kExternalStorageTree;
    if (uri.compare(0, prefix.size(), prefix) != 0) return false;
    const std::string id = sdUriDecode(uri.substr(prefix.size()));
    const size_t colon = id.find(':');
    if (colon == std::string::npos) return false;
    const Folder f{id.substr(0, colon), id.substr(colon + 1)};
    std::string rel = f.rel;
    if ((f.volume != "primary" && !isVolumeUuid(f.volume)) || !givenRel(&rel) || rel != f.rel || folderUri(f) != uri)
        return false;
    *out = f;
    return true;
}

std::vector<Folder> resolveFolders(const Settings& s, const std::vector<Folder>& previous,
                                   const std::function<bool(const std::string& volume)>& mounted,
                                   const std::function<bool(const std::string& path)>& exists) {
    std::set<std::string> named;
    for (const auto& c : s.candidates) {
        Folder f;
        if (folderOf(c, &f)) named.insert(folderKey(f));
    }
    std::vector<Folder> out;
    std::set<std::string> have;
    auto add = [&](const Folder& f) {
        if (have.insert(folderKey(f)).second) out.push_back(f);
    };
    for (const auto& c : s.candidates) {
        Folder f;
        if (folderOf(c, &f) && mounted(f.volume) && (exists(c) || contains(s.makeable, c))) add(f);
    }
    for (const auto& p : previous) {
        // A card's default folders: ROMs/<alias>, and <alias> beside ROMs.
        const std::string rel = p.rel.find('/') == std::string::npos ? "ROMs/" + p.rel : p.rel;
        if (named.count(folderKey(p))
            || (s.defaultScan && !mounted(p.volume) && named.count(folderKey(Folder{"primary", rel}))))
            add(p);
    }
    std::stable_sort(out.begin(), out.end(), [](const Folder& a, const Folder& b) {
        const bool ap = a.volume != "primary", bp = b.volume != "primary";
        return ap != bp ? !ap : (ap && a.volume < b.volume);
    });
    return out;
}

std::string prefsText(const std::string& prefs, const std::string& name) {
    const std::string key = "<string name=\"" + name + "\">";
    const size_t a = prefs.find(key);
    if (a == std::string::npos) return std::string();
    const size_t b = prefs.find("</string>", a);
    if (b == std::string::npos) return std::string();
    const std::string v = prefs.substr(a + key.size(), b - a - key.size());
    std::string out;
    for (size_t i = 0; i < v.size(); i++) {
        const size_t semi = v[i] == '&' ? v.find(';', i) : std::string::npos;
        if (semi == std::string::npos || semi - i > 10) {
            out += v[i];
            continue;
        }
        const std::string ent = v.substr(i + 1, semi - i - 1);
        if (ent == "lt") out += '<';
        else if (ent == "gt") out += '>';
        else if (ent == "amp") out += '&';
        else if (ent == "quot") out += '"';
        else if (ent == "apos") out += '\'';
        else if (ent.size() > 1 && ent[0] == '#') {
            const bool hex = ent[1] == 'x' || ent[1] == 'X';
            char* end = nullptr;
            const long c = strtol(ent.c_str() + (hex ? 2 : 1), &end, hex ? 16 : 10);
            if (!end || *end || c <= 0 || c > 0x7f) { out += v[i]; continue; }   // only the ASCII ones Android writes
            out += (char)c;
        } else {
            out += v[i];
            continue;
        }
        i = semi;
    }
    return out;
}

std::vector<std::string> prefsLines(const std::string& prefs, const std::string& name) {
    std::vector<std::string> out;
    const std::string text = prefsText(prefs, name);
    for (size_t a = 0; a < text.size();) {
        const size_t b = std::min(text.find('\n', a), text.size());
        const std::string l = text.substr(a, b - a);
        if (l.find_first_not_of(" \t\r") != std::string::npos && !contains(out, l)) out.push_back(l);
        a = b + 1;
    }
    return out;
}

bool prefsSetText(std::string* prefs, const std::string& name, const std::string& value) {
    if (prefs->find("<map") == std::string::npos)
        *prefs = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n</map>\n";
    const size_t empty = prefs->find("<map />");
    if (empty != std::string::npos) prefs->replace(empty, 7, "<map>\n</map>");
    std::string esc;   // FastXmlSerializer's escapes
    for (unsigned char c : value) {
        if (c < 0x20) esc += "&#" + std::to_string(c) + ";";
        else if (c == '"') esc += "&quot;";
        else if (c == '&') esc += "&amp;";
        else if (c == '<') esc += "&lt;";
        else if (c == '>') esc += "&gt;";
        else esc += (char)c;
    }
    const std::string key = "<string name=\"" + name + "\">";
    const size_t a = prefs->find(key);
    if (a != std::string::npos) {
        const size_t b = prefs->find("</string>", a);
        if (b == std::string::npos) return false;
        prefs->replace(a + key.size(), b - a - key.size(), esc);
        return true;
    }
    const size_t end = prefs->rfind("</map>");
    if (end == std::string::npos) return false;
    prefs->insert(end, "    " + key + esc + "</string>\n");
    return true;
}

Plan planSync(const std::string& prefs, const std::vector<std::string>& thimsyIn) {
    const std::vector<std::string> before = prefsLines(prefs, kThimsyKey);
    std::vector<std::string> listed = prefsLines(prefs, "gamesFolders");
    if (listed.empty()) listed = prefsLines(prefs, "gamesFolderUri");   // as hakuX reads them
    // A folder the user picked in hakuX is named in the picker's spelling, the card's own ("Roms/Xbox", where
    // folderOf says "ROMs/Xbox"). hakuX compares spellings: listed in both, every game in it shows twice.
    // So it does with a folder above it picked (the card's "Roms"): hakuX lists what is in that one too, in
    // the card's spelling of every name below it, which can't be told from the URIs. Thimsy's is left out.
    std::vector<std::string> thimsy;
    for (std::string t : thimsyIn) {
        bool inside = false;
        for (const auto& g : listed) {
            if (contains(before, g)) continue;
            if (uriKey(g) == uriKey(t)) {
                t = g;
                break;
            }
            inside = inside || isInside(t, g);
        }
        if (!inside && !contains(thimsy, t)) thimsy.push_back(t);
    }
    std::vector<std::string> next = thimsy;
    for (const auto& g : listed)
        if (!contains(before, g) && !contains(next, g)) next.push_back(g);
    // Thimsy's own: those it wrote before, and new ones hakuX doesn't list yet. A folder the user had
    // already picked in hakuX stays the user's, so it is never taken back.
    std::vector<std::string> owned;
    for (const auto& t : thimsy)
        if (contains(before, t) || !contains(listed, t)) owned.push_back(t);

    Plan plan;
    const std::string first = next.empty() ? std::string() : next[0];
    plan.write = prefsText(prefs, "gamesFolders") != joinLines(next) || prefsText(prefs, "gamesFolderUri") != first
                 || before != owned || (!thimsyIn.empty() && nanobios::prefsGetBool(prefs, "setup_complete") != 1);
    if (!plan.write) return plan;
    for (const auto& t : owned)
        if (!contains(before, t) || !contains(listed, t)) plan.grant.push_back(t);
    for (const auto& b : before)
        if (!contains(thimsy, b)) plan.revoke.push_back(b);
    plan.prefs = prefs;
    if (next.empty()) {
        sdPrefsRemove(&plan.prefs, "gamesFolders");
        sdPrefsRemove(&plan.prefs, "gamesFolderUri");
    } else if (!prefsSetText(&plan.prefs, "gamesFolders", joinLines(next))
               || !prefsSetText(&plan.prefs, "gamesFolderUri", first)
               || !nanobios::prefsSetBool(&plan.prefs, "setup_complete", true)) {
        plan.write = false;
    }
    if (plan.write && !prefsSetText(&plan.prefs, kThimsyKey, joinLines(owned))) plan.write = false;
    if (!plan.write) {
        plan.grant.clear();
        plan.revoke.clear();
    }
    return plan;
}

namespace {

// What of a run's work hakuX's settings show: Thimsy's list (an empty one too), the setup done and a folder
// listed (with none, hakuX asks for one). Not which folders: one of several that the user removed in hakuX
// stays away until something else changes.
std::string runMark(const std::string& prefs) {
    return std::string(prefs.find(std::string("<string name=\"") + kThimsyKey + "\"") != std::string::npos ? "folders" : "")
           + (nanobios::prefsGetBool(prefs, "setup_complete") == 1 ? "+setup" : "")
           + (prefsLines(prefs, "gamesFolders").empty() ? "" : "+listed");
}

}  // namespace

bool LastRun::covers(const std::string& key, const std::string& prefs) {
    if (mDone && key == mKey && runMark(prefs) == mMark) return true;
    mDone = false;
    return false;
}

void LastRun::finished(const std::string& key, const std::string& prefs) {
    mDone = true;
    mKey = key;
    mMark = runMark(prefs);
}

bool packageRunning(const std::string& pkg, const std::string& procRoot) {
    DIR* d = opendir(procRoot.c_str());
    if (!d) return false;
    bool found = false;
    while (!found) {
        const dirent* e = readdir(d);
        if (!e) break;
        if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
        const std::string path = procRoot + "/" + e->d_name + "/cmdline";
        const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        char cmd[256] = {};
        const ssize_t n = read(fd, cmd, sizeof(cmd) - 1);
        close(fd);
        if (n <= 0) continue;
        found = strncmp(cmd, pkg.c_str(), pkg.size()) == 0 && (cmd[pkg.size()] == '\0' || cmd[pkg.size()] == ':');
    }
    closedir(d);
    return found;
}

Outcome sync(const Env& env, const Settings& settings) {
    const std::string prefsPath = env.root + kPrefs;
    nanobios::Packages pk;
    pk.load(env.root + "/data/system/packages.list");
    if (!pk.readable || !pk.uid.count(kPkg) || nanobios::appOwnerUid(prefsPath, env.root) < 0)
        return Outcome::kNotInstalled;
    // hakuX's settings; "" when it has none yet, false when they can't be read.
    auto readPrefs = [&](std::string* out) {
        return (!nanobios::pathExists(prefsPath) && !nanobios::pathExists(prefsPath + ".bak"))
               || env.read(prefsPath, out);
    };
    std::string prefs;
    // Unreadable, or text that is not a settings file: never replaced by one holding only the folders.
    if (!readPrefs(&prefs) || (!prefs.empty() && prefs.find("<map") == std::string::npos)) return Outcome::kWait;
    std::vector<Folder> previous;
    for (const auto& u : prefsLines(prefs, kThimsyKey)) {
        Folder f;
        if (uriFolder(u, &f)) previous.push_back(f);
    }
    const std::vector<Folder> folders = resolveFolders(settings, previous, env.mounted, env.exists);
    std::vector<std::string> uris;
    for (const auto& f : folders) uris.push_back(folderUri(f));
    // A system folder made when missing, also once deleted after hakuX was given it.
    for (const auto& f : folders) {
        const std::string path = "/data/media/0/" + f.rel;
        if (f.volume != "primary" || !contains(settings.makeable, path) || env.exists(path)) continue;
        int fd;
        const int err = nanobios::openDir(env.root + path, &fd, &pk, std::string(), nullptr, env.root);
        if (err) {
            ALOGW("hakux: %s: %s", path.c_str(), strerror(err));
            return Outcome::kFailed;
        }
        close(fd);
    }
    const Plan plan = planSync(prefs, uris);
    if (!plan.write) return Outcome::kDone;
    if (env.running(kPkg)) return Outcome::kWait;   // it writes its settings back from memory

    // Without the settings written, the folders given so far are taken back: the settings don't list them as
    // Thimsy's, so nothing would take them back later. Those hakuX's settings (text) name stay.
    std::vector<Folder> given;
    auto takeBack = [&](const std::string& text) {
        const std::vector<std::string> before = prefsLines(text, kThimsyKey), listed = prefsLines(text, "gamesFolders");
        for (const auto& g : given)
            if (!contains(before, folderUri(g)) && !contains(listed, folderUri(g))) env.revoke(g);
    };
    for (const auto& u : plan.grant) {
        Folder f;
        if (!uriFolder(u, &f) || !env.grant(f)) {
            ALOGW("hakux: %s was not given to hakuX", u.c_str());
            takeBack(prefs);
            return Outcome::kFailed;
        }
        given.push_back(f);
    }
    // Giving a folder can take seconds. hakuX started meanwhile, or opened, used and closed again (or its
    // settings came back from the card): plan.prefs, made from the settings as they were before, would undo what
    // the player set there. The ones just given are taken back, as after a failure, and it is planned anew later.
    std::string now;
    const bool same = readPrefs(&now) && now == prefs;
    if (env.running(kPkg) || !same) {
        takeBack(now.empty() ? prefs : now);
        return Outcome::kWait;
    }
    if (!env.write(prefsPath, plan.prefs)) {
        ALOGW("hakux: %s could not be written", kPrefs);
        takeBack(prefs);
        return Outcome::kFailed;
    }
    // Started during the write, it may hold the old settings and write them back: looked at again later.
    const bool started = env.running(kPkg);
    for (const auto& u : plan.revoke) {
        Folder f;
        if (!uriFolder(u, &f) || !env.revoke(f)) ALOGW("hakux: %s could not be taken back", u.c_str());
    }
    ALOGI("hakux: %zu games folder(s) of Game Settings, %zu given, %zu taken back", uris.size(), plan.grant.size(),
          plan.revoke.size());
    return started ? Outcome::kWait : Outcome::kDone;
}

}  // namespace nanohakux
}  // namespace android
