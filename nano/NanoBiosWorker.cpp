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

// The BIOS installer's worker: every file of a chosen folder whose size is a catalogue entry's is
// hashed, recognised by its SHA-1 (whatever its name), and copied where each emulator reads it,
// under the name it needs (see NanoBiosInstall.cpp). Nothing is overwritten. A folder Move Emulator
// Files to microSD made a link to the card (Dolphin's GC) is installed to on the card.

#define LOG_TAG "NanoMenu"

#include "NanoBiosWorker.h"
#include "NanoAppFiles.h"
#include "NanoI18n.h"
#include "NanoJson.h"
#include "NanoSharedFiles.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <log/log.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <functional>
#include <map>
#include <set>

namespace android {
namespace nanobios {

namespace {

// Android's places; a platform's own come in Env::layout (NanoBiosWorker.h Layout, the
// EmulatorPaths seam), and the folders Layout names win over these.
const char kRaDefSystem[] = "/storage/emulated/0/RetroArch/system";
const char kArmsx2Bios[] = "/data/media/0/Android/data/com.armsx2/files/bios";
const char kDolphinGc[] = "/data/media/0/Android/data/org.dolphinemu.dolphinemu/files/GC";
const char kMupenFiles[] = "/data/media/0/Android/data/org.mupen64plusae.v3.fzurita/files";
const char kHakuxConsole[] = "/data/data/com.rfandango.haku_x/files/console";
// hakuX's emulated hard disk is folders (HddStore.root = files/native/hdd, XboxHdd.folder: Partition<n>);
// C: is Partition2, where its own dashboard install puts xboxdash.xbe (Dashboard.kt).
const char kHakuxC[] = "/data/data/com.rfandango.haku_x/files/native/hdd/Partition2";
// The core reads the BIOS and firmware from <its data folder>/system, the data folder being
// files/SeedlessDS (EmuAssets.DATA_DIR, PathCache.systemDir).
const char kSeedlessSys[] = "/data/data/com.seedlessds.app/files/SeedlessDS/system";
// YabaSanshiro 2 reads its BIOS from files/bios in its app folder (BiosManager.getBiosDir), the one its
// setting names (pref_bios_selected) once pref_bios_type is "file"; with the type unset it runs its
// built-in BIOS, which cannot start most games.
const char kYaba2Pkg[] = "org.devmiyax.yabasanshioro2";
const char kYaba2Files[] = "/data/data/org.devmiyax.yabasanshioro2/files/bios";
const char kMame4droidRoms[] = "/data/media/0/Android/data/com.seleuco.mame4d2024/files/roms";
const char kVita3kPkg[] = "org.vita3k.emulator";
const char kVita3kAppPrefs[] = "/data/data/org.vita3k.emulator/shared_prefs/vita3k_app.xml";
const char kVita3kStage[] = "/data/media/0/Android/data/org.vita3k.emulator/files/nano-install";
const uint64_t kMaxFile = 1ull << 30;        // larger files are never looked at
const uint64_t kSpare = 8ull << 20;          // left free on a drive after copying
const int kUnknownNames = 5;                 // unrecognised files named in the report

// An English format string, translated, filled in.
std::string tfmt(const char* english, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, english);
    vsnprintf(buf, sizeof(buf), trDyn(english), ap);
    va_end(ap);
    return buf;
}

std::string humanSize(uint64_t b) {
    char buf[32];
    if (b >= (1ull << 30)) snprintf(buf, sizeof(buf), "%.1f GB", b / 1073741824.0);
    else if (b >= (1ull << 20)) snprintf(buf, sizeof(buf), "%.1f MB", b / 1048576.0);
    else snprintf(buf, sizeof(buf), "%llu KB", (unsigned long long)((b + 1023) / 1024));
    return buf;
}

uint64_t fileSize(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0 ? (uint64_t)st.st_size : 0; }

int64_t monoMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

struct Drive { std::string name; uint64_t bsize = 4096, avail = 0, need = 0; bool full = false; };

// What a folder holds (files, and bytes), links not followed: a measure of an extraction's progress.
uint64_t treeMeasure(const std::string& dir, int depth = 0) {
    if (depth > 16) return 0;
    DIR* d = opendir(dir.c_str());
    if (!d) return 0;
    uint64_t total = 0;
    while (dirent* e = readdir(d)) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        const std::string p = dir + "/" + e->d_name;
        struct stat st;
        if (lstat(p.c_str(), &st) != 0) continue;
        total += 1 + (uint64_t)st.st_size;
        if (S_ISDIR(st.st_mode)) total += treeMeasure(p, depth + 1);
    }
    closedir(d);
    return total;
}

// Removes a folder and what is in it, links not followed.
void removeTree(const std::string& path, int depth = 0) {
    struct stat st;
    if (depth > 16 || lstat(path.c_str(), &st) != 0) return;
    if (!S_ISDIR(st.st_mode)) {
        removeAt(path, 0);
        return;
    }
    std::vector<std::string> names;
    if (DIR* d = opendir(path.c_str())) {
        while (dirent* e = readdir(d)) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) names.push_back(e->d_name);
        closedir(d);
    }
    for (const auto& n : names) removeTree(path + "/" + n, depth + 1);
    removeAt(path, AT_REMOVEDIR);
}

// Lines of the log since an epoch second that hold any of the needles: the index of the first found, or -1.
// pid: only that process's lines ("" = all).
int logcatFind(const RunFn& run, time_t since, const std::vector<const char*>& needles, const std::string& pid) {
    std::string out;
    std::vector<std::string> args = {"/system/bin/logcat", "-d", "-T", std::to_string((long long)since) + ".000"};
    if (!pid.empty()) args.push_back("--pid=" + pid);
    run(args, &out, 10000);
    for (size_t pos = 0; pos < out.size();) {
        size_t end = out.find('\n', pos);
        if (end == std::string::npos) end = out.size();
        const std::string line = out.substr(pos, end - pos);
        for (size_t i = 0; i < needles.size(); i++) if (line.find(needles[i]) != std::string::npos) return (int)i;
        pos = end + 1;
    }
    return -1;
}

// The name of an entry of dir equal to name in any case ("" when none); dirOnly: a folder (no link).
std::string entryCi(const std::string& dir, const std::string& name, bool dirOnly) {
    std::string found;
    DIR* d = opendir(dir.c_str());
    if (!d) return found;
    while (dirent* e = readdir(d)) {
        if (strcasecmp(e->d_name, name.c_str()) != 0) continue;
        struct stat st;
        if (dirOnly && (lstat((dir + "/" + e->d_name).c_str(), &st) != 0 || !S_ISDIR(st.st_mode))) continue;
        found = e->d_name;
        if (found == name) break;   // the exact spelling first
    }
    closedir(d);
    return found;
}

// A folder holding a dashboard's data folder (xboxdashdata.<version>, not a link).
bool hasDashData(const std::string& dir) {
    bool found = false;
    DIR* d = opendir(dir.c_str());
    if (!d) return false;
    while (dirent* e = readdir(d)) {
        struct stat st;
        if (isDashDataName(e->d_name) && lstat((dir + "/" + e->d_name).c_str(), &st) == 0 && S_ISDIR(st.st_mode)) found = true;
    }
    closedir(d);
    return found;
}

// A part of Microsoft's dashboard as it is on C: (hakuX's Dashboard.kt names them): xboxdash.xbe, and
// the folders xboxdashdata.<version>, xodash (Xbox Live's), fonts and audio. Only these are taken
// from a folder, so nothing else beside them (the chosen folder's other files) goes to hakuX.
bool dashPart(const std::string& name, bool dir) {
    if (!dir) return strcasecmp(name.c_str(), "xboxdash.xbe") == 0;
    return isDashDataName(name) || !strcasecmp(name.c_str(), "xodash") || !strcasecmp(name.c_str(), "fonts")
           || !strcasecmp(name.c_str(), "audio");
}

// path is one of the dashboard parts under the folder top.
bool inDashParts(const std::string& path, const std::string& top) {
    if (path.size() <= top.size() + 1 || path.compare(0, top.size() + 1, top + "/") != 0) return false;
    const std::string rel = path.substr(top.size() + 1);
    const size_t sl = rel.find('/');
    return dashPart(rel.substr(0, sl), sl != std::string::npos);
}

// rel under base with each part that is there in another case spelt as it is there (folders; the
// file too), as hakuX's dashboard install and its kernel match names: an XODASH there takes xodash's
// files, never a second folder beside it.
std::string caseResolved(const std::string& base, const std::string& rel) {
    std::string at = base, out;
    bool there = true;
    for (size_t a = 0; a <= rel.size();) {
        size_t b = rel.find('/', a);
        if (b == std::string::npos) b = rel.size();
        std::string part = rel.substr(a, b - a);
        a = b + 1;
        if (part.empty()) continue;
        if (there) {
            const std::string have = entryCi(at, part, b < rel.size());
            if (!have.empty()) part = have;
            else there = false;
        }
        at += "/" + part;
        out += (out.empty() ? "" : "/") + part;
    }
    return out;
}

// A recognised file (or set).
struct BiosMatch {
    int file = -1;           // nanobios::files() index
    std::string src;         // the file (a folder for a folder set)
    std::string sha1;        // of src ("" for a folder set or a PUP)
    uint64_t size = 0;
    std::string name;        // the target name where a slot has none
    std::string label;       // for the report
    int region = -1;         // PS2: its region (REGION_*), for ARMSX2's selection; any other GameCube IPL: EUR for PAL
    std::string zipPrefix;   // a dashboard in a zip (src): the folder of its xboxdash.xbe in it
    bool inZip = false;
    bool font = false;       // PUP: the font package
    bool cutShort = false;   // PUP: a part of it is missing (isVitaPup)
    uint64_t rank = 0;       // of several files found for one entry, the highest is the one installed
    std::vector<std::string> targets;   // where it is now (installed or already there)
    int installed = 0, already = 0, conflicts = 0, failed = 0;
};

struct BiosOp {
    size_t match;
    int kind, flags;
    std::string src, dst;
    std::string rel{};       // dst under the slot's folder
    uint64_t size = 0;
    dev_t dev = 0;
    bool inSet = false;      // a file of a folder set (a different one there is kept quietly)
    bool alternate = false;  // state 2 for another version of it there (GameCube's IPL.bin)
    bool dashXbe = false;    // a dashboard's xboxdash.xbe: its last op, written only after all its others
    bool fromZip = false;    // src is a zip, ze its member
    ZipEntry ze{};
    int state = 0;           // 0 to copy, 1 copied, 2 already there, 3 conflict, 4 no room, 5 failed, 6 kept (set)
};

// An app's settings, read to be edited (prefs: SharedPreferences, whose backup comes first). False when
// they are there but cannot be read (a read error, a file too large): writing then would leave the app
// with only the setting set here. Not there at all: "" and true.
bool settingsForEdit(const std::string& path, bool prefs, std::string* out, const std::string& root) {
    out->clear();
    if (prefs ? appPrefsRead(path, out, root) : appFileRead(path, out, root)) return true;
    out->clear();
    struct stat st;
    const bool there = lstat(path.c_str(), &st) == 0 || errno != ENOENT
                       || (prefs && (lstat((path + ".bak").c_str(), &st) == 0 || errno != ENOENT));
    if (there) ALOGW("bios: %s cannot be read; left as it is", path.c_str());
    return !there;
}

// One dashboard goes to C: (the first found).
bool dashTaken(const std::vector<BiosMatch>& matches, int dashIdx) {
    return std::any_of(matches.begin(), matches.end(), [&](const BiosMatch& o) { return o.file == dashIdx; });
}

}  // namespace

bool runInstall(const Env& env, InstallShared& shared, const std::string& folder, bool fromManifest,
                const std::string& raConfig, std::string* nextRaConfig) {
    InstallShared* sh = &shared;
    const std::string& R = env.root;
    auto P = [&](const char* fixed) { return R + fixed; };
    // Below a platform layout's own folders a path is the real one already (Linux: /storage/.local/share/..., and
    // /storage/<id> is the drive's mount); any other is taken to its raw spelling.
    auto raw = [&](const std::string& p) -> std::string {
        for (const auto& a : env.layout.allowedRoots) if (!a.empty() && (p == a || under(p, a))) return p;
        return rawView(p);
    };
    // A path from an app's settings (spelt as the app writes it): its raw folder, under root.
    auto at = [&](const std::string& p) -> std::string {
        if (p.empty()) return p;
        const std::string r = raw(p);
        return R.empty() || r == R || under(r, R) ? r : R + r;
    };
    // A path as the app reads it in its settings.
    auto shown = [&](const std::string& p) { return appView(!R.empty() && under(p, R) ? p.substr(R.size()) : p); };
    auto run = [&](const std::vector<std::string>& args, std::string* out, int timeoutMs) {
        return env.run ? env.run(args, out, timeoutMs) : -1;
    };
    auto forceStop = [&](const char* pkg) { run({"/system/bin/am", "force-stop", pkg}, nullptr, 15000); };
    std::set<std::string> leftOpen;   // emulators not set up because they are still open (Env::keptOpen)
    auto keptOpen = [&](const char* pkg, const char* name) {
        if (!env.keptOpen || !env.keptOpen(pkg)) return false;
        leftOpen.insert(name);
        return true;
    };
    auto freeSpace = [&](const std::string& path, uint64_t* bsize, uint64_t* avail) {
        if (env.freeSpace) return env.freeSpace(path, bsize, avail);
        struct statvfs vs;
        if (statvfs(path.c_str(), &vs) != 0) return false;
        *bsize = vs.f_bsize ? vs.f_bsize : 4096;
        *avail = (uint64_t)vs.f_bavail * vs.f_frsize;
        return true;
    };
    // A drive by the device of a path's deepest existing folder.
    auto driveOf = [&](const std::string& path, std::map<dev_t, Drive>* drives) -> dev_t {
        std::string d = path;
        while (d.size() > 1 && !pathExists(d)) d = dirName(d);
        struct stat st;
        if (stat(d.c_str(), &st) != 0) return 0;
        const dev_t dev = env.device ? env.device(d) : st.st_dev;
        auto it = drives->find(dev);
        if (it == drives->end()) {
            Drive dr;
            freeSpace(d, &dr.bsize, &dr.avail);
            const std::string c = canonical(d), card = env.layout.cardRoot.empty() ? std::string() : R + env.layout.cardRoot;
            const bool onCard = under(c, R + "/mnt/media_rw") || (!card.empty() && (c == card || under(c, card)));
            dr.name = onCard ? trDyn("microSD card") : trDyn("Internal storage");
            drives->emplace(dev, dr);
        }
        return dev;
    };
    const Layout& L = env.layout;
    setPlainRoots(L.allowedRoots);   // files made there keep their owner, as on a card (none on Android)
    const std::string manifestPath = R + L.manifestDir + "/" + kManifestName;
    auto cancelled = [&]() { return sh->cancel.load(); };
    const auto& cat = files();
    const Region region = env.region;
    Packages pk;
    if (!L.packagesList.empty()) pk.load(R + L.packagesList);
    // Whether a slot's emulator is on this device: Android's packages.list, else the platform's answer
    // (Linux: the emulator definitions), none when it gives none.
    auto isInstalled = [&](const std::string& pkg) {
        if (!L.packagesList.empty()) return pk.installed(pkg);
        return !pkg.empty() && L.installed && L.installed(pkg);
    };
    // A folder the layout fixes for a slot, under root ("" when it fixes none).
    auto fixedDir = [&](const char* slot) -> std::string {
        auto it = L.slotDirs.find(slot);
        return it == L.slotDirs.end() || it->second.empty() ? std::string() : R + it->second;
    };
    std::vector<BiosMatch> matches;
    std::vector<std::string> lines, unknownNames;
    int unknown = 0, unknownSaid = 0;   // unrecognised files; those of them a line of their own names
    bool dashFound = false;             // a dashboard (or one that could not be taken) was in the folder
    bool noneFound = false;

    auto progress = [&](const std::function<void(InstallProgress&)>& fn) {
        if (fromManifest) return;   // a reinstall has no screen
        { std::lock_guard<std::mutex> lk(sh->mu); fn(sh->progress); }
        if (env.wakeThrottled) env.wakeThrottled();
    };
    auto rowSystem = [&](int fi) { const Row* r = findRow(cat[fi].row); return std::string(trDyn(r ? r->system : "")); };
    auto rowIdSystem = [&](const char* id) { const Row* r = findRow(id); return std::string(trDyn(r ? r->system : "")); };

    // ---- 1. what there is ----
    njson::Value manifest;
    {
        // Any failure but a missing file: never built on, set aside, started afresh.
        bool bad = false;
        std::string text;
        const int fd = openRegular(manifestPath, true);
        if (fd < 0) {
            bad = access(manifestPath.c_str(), F_OK) == 0 || errno != ENOENT;
        } else {
            char buf[8192];
            for (;;) {
                const ssize_t n = read(fd, buf, sizeof(buf));
                if (n < 0 && errno == EINTR) continue;
                if (n < 0 || text.size() > (8u << 20)) { bad = true; break; }
                if (n == 0) break;
                text.append(buf, (size_t)n);
            }
            close(fd);
            if (!bad && (!njson::parse(text, &manifest) || !manifest.isObject())) bad = true;
        }
        if (bad) {
            ALOGW("bios: %s cannot be read; kept as installed.json.bad", manifestPath.c_str());
            rename(manifestPath.c_str(), (manifestPath + ".bad").c_str());
            manifest = njson::Value();
        }
    }

    if (!fromManifest) {
        char rbuf[PATH_MAX];
        const std::string root = realpath(raw(folder).c_str(), rbuf) ? std::string(rbuf) : std::string();
        std::set<uint64_t> sizes;
        std::set<std::string> hashNames;   // hashed whatever their size
        for (const auto& f : cat) {
            if ((f.match == MATCH_SHA1 || f.match == MATCH_MD5 || f.match == MATCH_FOLDERSET || f.match == MATCH_GCIPL) && f.size)
                sizes.insert(f.size);
            if (f.match == MATCH_FOLDERSET || (f.match == MATCH_SHA1 && !f.size)) hashNames.insert(lowerStr(baseName(f.name)));
        }
        struct Found { std::string path; uint64_t size; };
        std::vector<Found> all;
        std::vector<std::string> unknownPaths;   // unrecognised, hashed, not named by a line of their own
        std::vector<std::string> hddImages;   // xemu's hard disk images, any size: only named in the report
        std::set<std::pair<dev_t, ino_t>> seen;
        std::function<void(const std::string&, int)> walk = [&](const std::string& dir, int depth) {
            if (depth > 24 || cancelled()) return;
            DIR* d = opendir(dir.c_str());
            if (!d) return;
            std::vector<std::string> names;
            while (dirent* e = readdir(d)) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) names.push_back(e->d_name);
            closedir(d);
            std::sort(names.begin(), names.end());
            for (const auto& n : names) {
                std::string p = dir + "/" + n;
                struct stat st;
                if (lstat(p.c_str(), &st) != 0) continue;
                if (S_ISLNK(st.st_mode)) {   // followed only to somewhere inside the chosen folder, then used as that
                    char t[PATH_MAX];
                    if (!realpath(p.c_str(), t) || !under(t, root) || inSystemFs(t) || lstat(t, &st) != 0) continue;
                    p = t;
                }
                if (S_ISDIR(st.st_mode)) {
                    if (seen.insert({st.st_dev, st.st_ino}).second) walk(p, depth + 1);
                } else if (S_ISREG(st.st_mode)) {
                    const std::string ln = lowerStr(n);
                    if (ln.size() > 6 && ln.compare(ln.size() - 6, 6, ".qcow2") == 0) hddImages.push_back(n);
                    else if ((uint64_t)st.st_size <= kMaxFile) all.push_back({p, (uint64_t)st.st_size});
                }
            }
        };
        struct stat rst;
        if (!root.empty() && !inSystemFs(root) && root != "/" && stat(root.c_str(), &rst) == 0) {
            seen.insert({rst.st_dev, rst.st_ino});
            walk(root, 0);
        }
        progress([&](InstallProgress& p) { p.total = (int)all.size(); });
        ALOGI("bios: %zu files under %s", all.size(), root.c_str());

        std::map<std::string, int> bySha, byMd5;
        for (size_t i = 0; i < cat.size(); i++) {
            if (*cat[i].sha1 && cat[i].match != MATCH_NAME) bySha.emplace(cat[i].sha1, (int)i);
            if (cat[i].match == MATCH_MD5) byMd5.emplace(cat[i].md5, (int)i);
        }
        int romdirIdx = -1, pupMain = -1, pupFont = -1, gcIplIdx = -1, dashIdx = -1;
        for (size_t i = 0; i < cat.size(); i++) {
            if (cat[i].match == MATCH_PS2ROMDIR) romdirIdx = (int)i;
            if (cat[i].match == MATCH_GCIPL) gcIplIdx = (int)i;
            if (cat[i].match == MATCH_XBOXDASH) dashIdx = (int)i;
            if (cat[i].match == MATCH_PUP) (strcmp(cat[i].desc, "Font package") ? pupMain : pupFont) = (int)i;
        }
        for (size_t k = 0; k < all.size() && !cancelled(); k++) {
            const Found& f = all[k];
            const std::string name = baseName(f.path), lname = lowerStr(name);
            progress([&](InstallProgress& p) { p.scanned = (int)k + 1; p.current = name; });
            BiosMatch m;
            m.src = f.path;
            m.size = f.size;
            bool hashed = false;
            if (sizes.count(f.size) || hashNames.count(lname)) {
                std::string md5;
                if (hashFile(f.path, &m.sha1, &md5, true)) {
                    hashed = true;
                    auto it = bySha.find(m.sha1);
                    if (it != bySha.end()) m.file = it->second;
                    else if ((it = byMd5.find(md5)) != byMd5.end()) m.file = it->second;
                }
            }
            if (m.file < 0 && lname.size() > 4 && lname.compare(lname.size() - 4, 4, ".zip") == 0) {
                std::vector<ZipEntry> zdir;
                const bool zip = zipDirectory(f.path, &zdir);
                std::vector<std::string> members;
                if (const ZipSet* zs = zip ? zipMatchSet(f.path, zdir, &members) : nullptr) {
                    m.rank = members.size();   // the fuller of two sets
                    for (size_t i = 0; i < cat.size(); i++)
                        if (cat[i].match == MATCH_ZIPSET && zs->name == std::string(cat[i].name)) m.file = (int)i;
                    if (m.file >= 0) hashFile(f.path, &m.sha1, nullptr, true);
                }
                // An Xbox dashboard in a zip: xboxdash.xbe with its data folder beside it, the tree
                // under it going to C: as hakuX's own install takes a zip's. One with no data folder
                // (hakuX's own install would take it) is said, as a folder's is.
                bool xbeOnly = false;
                const bool dash = m.file < 0 && dashIdx >= 0 && zip && zipDashboard(zdir, &m.zipPrefix, &xbeOnly);
                if (xbeOnly) {
                    dashFound = true;
                    lines.push_back(tfmt("%s: %s needs its xboxdashdata folder beside it; not installed", rowSystem(dashIdx).c_str(),
                                         ("xboxdash.xbe (" + name + ")").c_str()));
                    continue;
                }
                if (dash) {
                    dashFound = true;
                    if (dashTaken(matches, dashIdx)) {
                        lines.push_back(tfmt("%s: another dashboard (%s) was ignored", rowSystem(dashIdx).c_str(), name.c_str()));
                        continue;
                    }
                    m.file = dashIdx;
                    m.inZip = true;
                    m.name = name;
                    hashFile(f.path, &m.sha1, nullptr, true);
                }
            }
            if (m.file < 0 && f.size == 4194304 && romdirIdx >= 0) {
                const std::string rv = ps2Romver(f.path);
                if (!rv.empty()) {
                    m.file = romdirIdx;
                    m.name = name;
                    m.label = ps2RomverLabel(rv, &m.region);
                    if (m.sha1.empty()) hashFile(f.path, &m.sha1, nullptr, true);
                }
            }
            if (m.file < 0 && f.size >= (1u << 20) && pupMain >= 0) {
                uint32_t fw = 0;
                if (isVitaPup(f.path, &fw, &m.cutShort)) {
                    // Sony's font package is far smaller than the system software.
                    m.font = f.size < (64u << 20);
                    m.file = m.font ? pupFont : pupMain;
                    char v[32];
                    snprintf(v, sizeof(v), "%x.%02x", (fw >> 24) & 0xff, (fw >> 16) & 0xff);
                    m.label = fw ? std::string(v) : std::string();
                }
            }
            // Any other GameCube IPL: the console's header (Dolphin uses any dump, see gcIplCheck).
            if (m.file < 0 && f.size == kGcIplSize && gcIplIdx >= 0) {
                bool pal = false;
                if (gcIplCheck(f.path, &pal)) {
                    m.file = gcIplIdx;
                    m.region = pal ? REGION_EUR : REGION_USA;
                }
            }
            // An Xbox dashboard in a folder (the chosen folder itself too): xboxdash.xbe with its data
            // folder beside it. Only the dashboard's own parts go to C: (dashPart), never the folder's
            // other files.
            if (m.file < 0 && dashIdx >= 0 && lname == "xboxdash.xbe") {
                dashFound = true;
                const std::string dir = dirName(f.path);
                const std::string sys = rowSystem(dashIdx);
                if (!hasDashData(dir)) {
                    lines.push_back(tfmt("%s: %s needs its xboxdashdata folder beside it; not installed", sys.c_str(), name.c_str()));
                    continue;
                }
                if (dashTaken(matches, dashIdx)) {
                    lines.push_back(tfmt("%s: another dashboard (%s) was ignored", sys.c_str(), baseName(dir).c_str()));
                    continue;
                }
                m.file = dashIdx;
                m.name = baseName(dir);
                if (m.sha1.empty()) hashFile(f.path, &m.sha1, nullptr, true);   // its xboxdash.xbe
                m.src = dir;
                m.size = 0;
            }
            if (m.file < 0) {
                for (size_t i = 0; i < cat.size(); i++) {
                    const File& c = cat[i];
                    if (!nameMatches(c, name, f.size)) continue;
                    if (!strcmp(c.row, "ndsfw")) {   // a DS firmware: "MAC" at 0x08
                        char mac[3] = {};
                        const int fd = openRegular(f.path, true);   // never a FIFO's open that blocks
                        const bool ok = fd >= 0 && pread(fd, mac, 3, 8) == 3 && !memcmp(mac, "MAC", 3);
                        if (fd >= 0) close(fd);
                        if (!ok) continue;
                    }
                    m.file = (int)i;
                    if (!c.size) m.rank = f.size;   // of any size: the larger (a key or seed list grows, a cut one is short)
                    break;
                }
            }
            if (m.file < 0) {
                // A file named and sized as one the catalogue knows by its hash, whose contents it does
                // not know (another dump of it, or a damaged one), or an arcade BIOS zip by its name (one
                // that is incomplete, from an old set or broken): said with its system, never only
                // counted among the others.
                int named = -1;
                for (size_t i = 0; i < cat.size() && named < 0; i++)
                    if ((cat[i].match == MATCH_ZIPSET
                         || ((cat[i].match == MATCH_SHA1 || cat[i].match == MATCH_MD5) && cat[i].size == f.size))
                        && strcasecmp(baseName(cat[i].name).c_str(), name.c_str()) == 0)
                        named = (int)i;
                const bool zipSet = named >= 0 && cat[named].match == MATCH_ZIPSET;   // of any size: never hashed
                // GameCube fonts: Dolphin reads them only from an IPL dump (or its own copies).
                const bool font = lname == "font_western.bin" || lname == "font_japanese.bin";
                if (font) {
                    lines.push_back(tfmt("%s: %s is not used: Dolphin takes its fonts from IPL.bin", rowIdSystem("gc").c_str(), name.c_str()));
                } else if (named >= 0) {
                    lines.push_back(tfmt("%s: %s was not recognised (not a known dump)", rowSystem(named).c_str(), name.c_str()));
                    ALOGW("bios: %s has the name and size of a known file, not its contents", f.path.c_str());
                }
                if (zipSet || (hashed && (font || named >= 0))) {
                    unknown++;
                    unknownSaid++;
                } else if (hashed) {
                    unknownPaths.push_back(f.path);
                }
                continue;
            }
            if (m.name.empty()) m.name = cat[m.file].name;
            if (m.sha1.empty() && cat[m.file].match != MATCH_PUP) hashFile(f.path, &m.sha1, nullptr, true);
            matches.push_back(std::move(m));
        }

        // A folder set: both sentinels under one folder, at their places in it. Of several such
        // folders the first found is used.
        {
            std::vector<std::pair<size_t, std::string>> db, mach;   // match, its root
            for (size_t i = 0; i < matches.size(); i++) {
                const File& c = cat[matches[i].file];
                if (c.match != MATCH_FOLDERSET) continue;
                const std::string want = "/" + lowerStr(c.name);
                const std::string lp = lowerStr(matches[i].src);
                std::string r;
                if (lp.size() > want.size() && lp.compare(lp.size() - want.size(), want.size(), want) == 0)
                    r = matches[i].src.substr(0, matches[i].src.size() - want.size());
                (strstr(c.name, "Databases") ? db : mach).push_back({i, r});
            }
            std::string root;
            size_t dbi = 0, mi = 0;
            for (const auto& d : db) {
                for (const auto& m : mach)
                    if (!d.second.empty() && d.second == m.second) { root = d.second; dbi = d.first; mi = m.first; break; }
                if (!root.empty()) break;
            }
            std::vector<size_t> drop;
            for (const auto& v : {db, mach})
                for (const auto& x : v) if (root.empty() || (x.first != dbi && x.first != mi)) drop.push_back(x.first);
            if (!root.empty() && (db.size() > 1 || mach.size() > 1)) lines.push_back(trDyn("MSX: another copy of the blueMSX folders was ignored."));
            for (size_t k : {dbi, mi}) {
                if (root.empty()) break;
                BiosMatch& m = matches[k];
                const std::string sub = strstr(cat[m.file].name, "Databases") ? "Databases" : "Machines";
                std::string dir;
                if (DIR* d = opendir(root.c_str())) {
                    while (dirent* e = readdir(d)) {
                        struct stat lst;
                        const std::string cand = root + "/" + e->d_name;
                        if (!strcasecmp(e->d_name, sub.c_str()) && lstat(cand.c_str(), &lst) == 0 && S_ISDIR(lst.st_mode)) dir = cand;
                    }
                    closedir(d);
                }
                if (dir.empty()) { drop.push_back(k); continue; }
                m.src = dir;
                m.sha1.clear();
                m.name = sub;
            }
            std::sort(drop.begin(), drop.end());
            drop.erase(std::unique(drop.begin(), drop.end()), drop.end());
            for (auto it = drop.rbegin(); it != drop.rend(); ++it) matches.erase(matches.begin() + (long)*it);
        }

        // A PS2 BIOS's companions (.nvm and the extra ROMs dumped with it) beside it.
        int compIdx = -1;
        for (size_t i = 0; i < cat.size(); i++) if (cat[i].match == MATCH_COMPANION) compIdx = (int)i;
        const size_t n = matches.size();
        for (size_t i = 0; i < n && compIdx >= 0; i++) {
            const File& c = cat[matches[i].file];
            if (c.row != std::string("ps2")) continue;
            const std::string srcDir = dirName(matches[i].src), srcBase = baseName(matches[i].src);
            const std::string stem = lowerStr(srcBase.substr(0, srcBase.find_last_of('.')));
            const std::string tgtStem = matches[i].name.substr(0, matches[i].name.find_last_of('.'));
            DIR* d = opendir(srcDir.c_str());
            if (!d) continue;
            while (dirent* e = readdir(d)) {
                const std::string en = e->d_name, le = lowerStr(en);
                for (const char* ext : {".nvm", ".mec", ".rom1", ".rom2", ".erom"}) {
                    if (le != stem + ext) continue;
                    BiosMatch cm;
                    cm.file = compIdx;
                    cm.src = srcDir + "/" + en;
                    cm.size = fileSize(cm.src);
                    cm.name = tgtStem + en.substr(en.find_last_of('.'));
                    struct stat cst;
                    if (lstat(cm.src.c_str(), &cst) != 0 || !S_ISREG(cst.st_mode) || (uint64_t)cst.st_size > kMaxFile) continue;
                    hashFile(cm.src, &cm.sha1, nullptr, true);
                    matches.push_back(cm);
                }
            }
            closedir(d);
        }
        // A dashboard's own files (its fonts, its data) are no unrecognised BIOS files, nor is one
        // recognised after the scan (a PS2 BIOS's companion).
        for (const auto& path : unknownPaths) {
            bool taken = false;
            for (const auto& m : matches)
                if (path == m.src || (cat[m.file].match == MATCH_XBOXDASH && !m.inZip && inDashParts(path, m.src))) taken = true;
            if (taken) continue;
            unknown++;
            if ((int)unknownNames.size() < kUnknownNames) unknownNames.push_back(baseName(path));
        }
        for (const auto& n : hddImages)
            lines.push_back(tfmt("%s: %s is a hard disk image: import it with hakuX's own hard disk import", rowIdSystem("xbox").c_str(), n.c_str()));
        if (!hddImages.empty()) dashFound = true;
        noneFound = matches.empty() && !cancelled();
    } else {
        // Reinstall: the manifest's entries, each from a copy that is still there.
        const njson::Value* list = manifest.find("files");
        for (size_t k = 0; list && list->isArray() && k < list->arr.size(); k++) {
            const njson::Value& e = list->arr[k];
            const std::string row = e.getString("row"), cname = e.getString("file"), sha = e.getString("sha1");
            BiosMatch m;
            for (size_t i = 0; i < cat.size() && m.file < 0; i++)
                if (row == cat[i].row && cname == cat[i].name && (!*cat[i].sha1 || cat[i].match == MATCH_FOLDERSET || sha == cat[i].sha1))
                    m.file = (int)i;
            if (m.file < 0 || cat[m.file].match == MATCH_PUP) continue;   // Vita3K only from the dialog
            if (sha.empty() && cat[m.file].match != MATCH_FOLDERSET) continue;
            m.name = e.getString("name");
            m.sha1 = sha;
            m.font = e.getBool("font");
            m.region = e.getInt("region", -1);
            if (cat[m.file].match == MATCH_XBOXDASH) {   // from its source only, still the same dashboard
                const std::string c = e.getString("source");
                struct stat lst;
                std::string have;
                if (!c.empty() && lstat(c.c_str(), &lst) == 0 && S_ISDIR(lst.st_mode)) {
                    const std::string xbe = entryCi(c, "xboxdash.xbe", false);
                    if (!xbe.empty() && hasDashData(c) && hashFile(c + "/" + xbe, &have, nullptr, true) && have == sha) m.src = c;
                } else if (!c.empty() && lstat(c.c_str(), &lst) == 0 && S_ISREG(lst.st_mode)) {
                    std::vector<ZipEntry> zdir;
                    if (hashFile(c, &have, nullptr, true) && have == sha && zipDirectory(c, &zdir) && zipDashboard(zdir, &m.zipPrefix)) {
                        m.src = c;
                        m.inZip = true;
                    }
                }
                if (!m.src.empty()) matches.push_back(std::move(m));
                continue;
            }
            std::vector<std::string> cands;
            if (const njson::Value* t = e.find("targets"))
                for (const auto& v : t->arr) { cands.push_back(v.asString()); m.targets.push_back(v.asString()); }
            cands.push_back(e.getString("source"));
            for (const auto& c : cands) {
                if (c.empty()) continue;
                if (cat[m.file].match == MATCH_FOLDERSET) {   // still holding its sentinel
                    const bool dbs = m.name == "Databases";
                    std::string have;
                    struct stat lst;
                    hashFile(c + (dbs ? "/msxromdb.xml" : "/Shared Roms/MSX.rom"), &have, nullptr, true);
                    if (lstat(c.c_str(), &lst) == 0 && S_ISDIR(lst.st_mode) && have == cat[m.file].sha1) { m.src = c; break; }
                    continue;
                }
                struct stat st;
                if (lstat(c.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
                // A name can have a row for each size (the Xbox BIOSes): the row this file fits. None: a size
                // the catalogue no longer takes (an older image's) stays where it is.
                int fits = m.file;
                if (cat[m.file].match == MATCH_NAME) {
                    fits = -1;
                    for (size_t i = 0; i < cat.size() && fits < 0; i++)
                        if (row == cat[i].row && cname == cat[i].name && nameMatches(cat[i], cname, (uint64_t)st.st_size))
                            fits = (int)i;
                    if (fits < 0) continue;
                }
                std::string s;
                if (!hashFile(c, &s, nullptr, true) || s != sha) continue;
                m.file = fits;
                m.src = c;
                m.size = (uint64_t)st.st_size;
                break;
            }
            if (!m.src.empty()) matches.push_back(std::move(m));
        }
    }
    std::stable_sort(matches.begin(), matches.end(), [](const BiosMatch& a, const BiosMatch& b) {
        return a.file != b.file ? a.file < b.file : a.rank > b.rank;
    });

    // ---- 2. where each goes ----
    std::string raSys, scummExtra;
    bool raSysDone = false, scummSetPath = false;
    std::map<int, std::string> baseCache;
    auto base = [&](int kind) -> std::string {
        auto it = baseCache.find(kind);
        if (it != baseCache.end()) return it->second;
        std::string b;
        switch (kind) {
            case SLOT_RA: case SLOT_RA_FOLDER: {
                if (!raSysDone && !fixedDir("retroarch").empty()) {
                    raSysDone = true;
                    raSys = fixedDir("retroarch");
                }
                if (!raSysDone) {
                    raSysDone = true;
                    std::string text, v;
                    appFileRead(at(raConfig), &text, R);
                    for (size_t pos = 0; pos < text.size();) {
                        size_t end = text.find('\n', pos);
                        if (end == std::string::npos) end = text.size();
                        const std::string line = text.substr(pos, end - pos);
                        pos = end + 1;
                        const size_t eq = line.find('=');
                        if (eq == std::string::npos || sdTrimDir(line.substr(0, eq)) != "system_directory") continue;
                        v = sdTrimDir(line.substr(eq + 1));
                    }
                    if (v.empty() || v == "default" || v[0] != '/') v = kRaDefSystem;
                    raSys = at(v);
                }
                b = raSys;
                break;
            }
            case SLOT_ARMSX2: b = P(kArmsx2Bios); break;
            case SLOT_DOLPHIN_GC: b = P(kDolphinGc); break;
            case SLOT_FLYCAST: {
                if (!(b = fixedDir("flycast")).empty()) break;
                std::string prefs; const std::string h = flycastHomeAt(R, &prefs); if (!h.empty()) b = at(h) + "/data"; break;
            }
            case SLOT_MUPEN: b = P(kMupenFiles); break;
            case SLOT_PPSSPP_FONT: {
                if (!(b = fixedDir("ppsspp_font")).empty()) break;
                const std::string ms = ppssppMemstickAt(R);
                if (!ms.empty()) b = at(ms) + (strcasecmp(baseName(ms).c_str(), "PSP") == 0 ? "" : "/PSP") + "/flash0/font";
                break;
            }
            case SLOT_SCUMMVM: {
                std::string ini;
                if (!settingsForEdit(R + L.scummvmIni, false, &ini, R)) break;   // unknown where it looks: no folder
                const std::string x = iniMainGet(ini, "extrapath");
                if (x.empty()) { b = R + L.scummvmExtraDefault; scummSetPath = true; }   // unset: its app folder, set as it
                else if (x[0] == '/' && x.compare(0, 5, "/saf/") != 0 && isDir(at(x))) b = at(x);
                // else set to something unusable: no folder
                scummExtra = b;
                break;
            }
            case SLOT_AZAHAR: { std::string prefs, uri; appPrefsRead(P(appdef::kAzaharPrefs), &prefs, R); const std::string a = azaharDir(prefs, &uri); if (!a.empty()) b = at(a); break; }
            case SLOT_HAKUX:
            case SLOT_HAKUX_C:
                // Linux: its definition's folders (CU-HAKUX-LINUX-4); Android: the app's own.
                if (!(b = fixedDir(slotLayoutName(kind))).empty()) break;
                b = P(kind == SLOT_HAKUX ? kHakuxConsole : kHakuxC);
                break;
            case SLOT_SEEDLESSDS: {
                // Linux: its definition's system folder (parity-17); Android: the app's own.
                if (!(b = fixedDir("seedlessds")).empty()) break;
                b = P(kSeedlessSys);
                break;
            }
            case SLOT_YABA2: {
                if (!(b = fixedDir("yabasanshiro2")).empty()) break;
                b = P(kYaba2Files); break;
            }
            case SLOT_MAME4DROID: b = P(kMame4droidRoms); break;
            case SLOT_JOEY64: b = fixedDir(slotLayoutName(SLOT_JOEY64)); break;   // the layout's only (SLOTF_LAYOUT_ONLY)
            default: break;
        }
        while (b.size() > 1 && b.back() == '/') b.pop_back();
        // A folder Move Emulator Files to microSD made a link to the card (Dolphin's GC, from
        // NanoSdMove): the card's own folder, raw (/mnt/media_rw/<card>/emulator_config/...). Its link
        // names /storage/<card>, which canonical() below would follow out of every place allowed, or
        // the card's own mount when the emulators can write there (NanoSdMove's sdLinkTarget).
        if (!b.empty()) {
            const std::string moved = throughMoveLinks(b, R);
            if (moved != b) ALOGI("bios: %s's folder %s is on the card: %s", slotAppName(kind), b.c_str(), moved.c_str());
            b = moved;
        }
        // Only where emulators keep files: shared storage, a card that is in, the app's own folder.
        if (!b.empty()) {
            const std::string c = safePath(b) ? canonical(b) : std::string();
            const std::string pkg = slotPackage(kind);
            const std::string media = R + "/data/media/0", card = R + "/mnt/media_rw";
            const size_t vol = c.find('/', card.size() + 1);
            bool ok = !c.empty() && safePath(c)
                && (under(c, media)
                    || (under(c, card) && vol != std::string::npos && isDir(c.substr(0, vol)))
                    || (!pkg.empty() && under(c, R + "/data/data/" + pkg))
                    || std::any_of(L.allowedRoots.begin(), L.allowedRoots.end(),
                                   [&](const std::string& a) { return !a.empty() && under(c, R + a); }));
            // ... and never another app's Android/data or Android/obb folder
            const bool otherApp = ok && (c == media + "/Android/data" || c == media + "/Android/obb"
                                         || under(c, media + "/Android/obb")
                                         || (under(c, media + "/Android/data")
                                             && (pkg.empty() || pkgAfter(c, media + "/Android/data") != pkg)));
            if (otherApp) ok = false;
            if (!ok) ALOGW("bios: %s's folder %s is not one files are installed to", slotAppName(kind), b.c_str());
            b = ok ? c : std::string();
            if (kind == SLOT_SCUMMVM) { scummExtra = b; if (b.empty()) scummSetPath = false; }
        }
        baseCache[kind] = b;
        return b;
    };

    std::vector<BiosOp> ops;
    std::vector<size_t> pups;                 // Vita3K's, done last
    std::set<std::string> notInstalled, noFolder, claimed;
    for (size_t mi = 0; mi < matches.size(); mi++) {
        BiosMatch& m = matches[mi];
        const File& c = cat[m.file];
        for (const Slot& s : c.slots) {
            // Any other GameCube IPL: a PAL one to EUR/, an NTSC (or MPAL) one to USA/ and JAP/.
            if ((s.flags & SLOTF_PAL) && m.region != REGION_EUR) continue;
            if ((s.flags & SLOTF_NTSC) && m.region == REGION_EUR) continue;
            if (s.kind == SLOT_VITA3K) {
                if (fromManifest) continue;   // Vita3K runs only from the dialog
                if (!isInstalled(kVita3kPkg)) { notInstalled.insert(slotAppName(s.kind)); continue; }
                pups.push_back(mi);
                continue;
            }
            // A layout-only slot (Joey64's) where the platform fixes no folder: skipped, not reported as an
            // emulator that is missing or has no folder yet (CU-JOEY64-LINUX-6). Android's Joey64 asks for its
            // 64DD IPL itself, so a manifest install there neither names it nor keeps its reinstall marker.
            if ((s.flags & SLOTF_LAYOUT_ONLY) && fixedDir(slotLayoutName(s.kind)).empty()) continue;
            if (!isInstalled(slotPackage(s.kind))) { notInstalled.insert(slotAppName(s.kind)); continue; }
            // On a platform layout every folder is the layout's (ScummVM's has its own field): an emulator
            // it names no BIOS folder for is skipped too, never given Android's folder.
            if (L.packagesList.empty() && s.kind != SLOT_SCUMMVM && fixedDir(slotLayoutName(s.kind)).empty()) continue;
            const std::string b = base(s.kind);
            if (b.empty()) { noFolder.insert(slotAppName(s.kind)); continue; }
            if (s.flags & SLOTF_SATURN_SEL) {   // The spare saturn_bios.bin: Japan, or no other Saturn BIOS there
                bool other = pathExists(b + "/mpr-17933.bin") || pathExists(b + "/sega_101.bin");
                for (const auto& o : matches) if (o.name == "mpr-17933.bin" || o.name == "sega_101.bin") other = true;
                if (region != REGION_JPN && other) continue;
            }
            if (c.match == MATCH_FOLDERSET) {   // every file of the folder, around what is there
                const std::string top = b + "/" + m.name;
                std::function<void(const std::string&, const std::string&, int)> add =
                    [&](const std::string& from, const std::string& to, int depth) {
                    if (depth > 8) return;
                    DIR* d = opendir(from.c_str());
                    if (!d) return;
                    std::vector<std::string> names;
                    while (dirent* e = readdir(d)) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) names.push_back(e->d_name);
                    closedir(d);
                    std::sort(names.begin(), names.end());
                    for (const auto& n : names) {
                        const std::string sp = from + "/" + n, dp = to + "/" + n;
                        struct stat st;
                        if (lstat(sp.c_str(), &st) != 0 || S_ISLNK(st.st_mode)) continue;   // links are not followed
                        if (S_ISDIR(st.st_mode)) { add(sp, dp, depth + 1); continue; }
                        if (!S_ISREG(st.st_mode) || (uint64_t)st.st_size > kMaxFile || !safePath(dp)) continue;
                        BiosOp op{mi, s.kind, s.flags, sp, dp};
                        op.rel = dp.substr(b.size() + 1);
                        op.size = (uint64_t)st.st_size;
                        op.inSet = true;
                        ops.push_back(op);
                    }
                };
                add(m.src, top, 0);
                m.targets.push_back(top);
                continue;
            }
            if (c.match == MATCH_XBOXDASH) {   // into C:, only when C: has no dashboard
                if (!entryCi(b, "xboxdash.xbe", false).empty()) {
                    ALOGI("bios: hakuX's C: drive (%s) has a dashboard already: %s left alone", b.c_str(), m.src.c_str());
                    m.already++;
                    continue;
                }
                bool dropped = false;   // a file of it that cannot be taken: then no xboxdash.xbe either
                std::set<std::string> taken;   // one name in two spellings (a zip can hold both): the first counts
                auto addOp = [&](const std::string& rel, uint64_t size, const std::string& src, const ZipEntry* ze) {
                    if (!taken.insert(lowerStr(rel)).second) return;
                    const std::string have = caseResolved(b, rel);
                    const std::string dst = b + "/" + have;
                    if (have.empty() || !safePath(dst) || size > kMaxFile) { dropped = true; return; }
                    BiosOp op{mi, s.kind, s.flags, src, dst};
                    op.rel = have;
                    op.size = size;
                    op.inSet = true;
                    if (ze) { op.fromZip = true; op.ze = *ze; }
                    ops.push_back(op);
                };
                const size_t first = ops.size();
                if (m.inZip) {   // the tree under its xboxdash.xbe, as hakuX's own install takes a zip
                    std::vector<ZipEntry> zdir;
                    std::string prefix;
                    if (!zipDirectory(m.src, &zdir) || !zipDashboard(zdir, &prefix)) { m.failed++; continue; }
                    for (const auto& ze : zdir) {
                        const std::string n = zipSlashes(ze.name);
                        if (n.size() <= prefix.size() || strncasecmp(n.c_str(), prefix.c_str(), prefix.size()) != 0
                            || n.back() == '/')
                            continue;   // outside it, or a folder (made with its files)
                        const std::string rel = n.substr(prefix.size());
                        if (!safePath("/" + rel) || rel.find("//") != std::string::npos) {
                            ALOGW("bios: %s in %s is not a path files are installed to", n.c_str(), m.src.c_str());
                            continue;
                        }
                        addOp(rel, ze.usize, m.src, &ze);
                    }
                } else {   // a folder: only the dashboard's own parts (dashPart)
                    std::function<void(const std::string&, const std::string&, int)> add =
                        [&](const std::string& from, const std::string& rel, int depth) {
                        DIR* d = depth > 8 ? nullptr : opendir(from.c_str());
                        if (!d) { dropped = true; return; }
                        std::vector<std::string> names;
                        while (dirent* e = readdir(d)) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) names.push_back(e->d_name);
                        closedir(d);
                        std::sort(names.begin(), names.end());
                        for (const auto& n : names) {
                            const std::string sp = from + "/" + n, r = rel.empty() ? n : rel + "/" + n;
                            struct stat st;
                            if (lstat(sp.c_str(), &st) != 0 || S_ISLNK(st.st_mode)) continue;   // links are not followed
                            if (depth == 0 && !dashPart(n, S_ISDIR(st.st_mode))) continue;
                            if (S_ISDIR(st.st_mode)) { add(sp, r, depth + 1); continue; }
                            if (S_ISREG(st.st_mode)) addOp(r, (uint64_t)st.st_size, sp, nullptr);
                        }
                    };
                    add(m.src, std::string(), 0);
                }
                // Its xboxdash.xbe last: written only once all its other files are (step 4), so C: never
                // holds an xboxdash.xbe without its data, which hakuX and the next install take as a
                // dashboard there.
                if (dropped) {
                    ALOGW("bios: a part of the dashboard %s cannot be taken: its xboxdash.xbe is not written", m.src.c_str());
                    m.failed++;
                }
                for (size_t k = first; k < ops.size(); k++) {
                    if (strcasecmp(ops[k].rel.c_str(), "xboxdash.xbe") != 0) continue;
                    BiosOp x = ops[k];
                    x.dashXbe = true;
                    if (dropped) x.state = 5;
                    ops.erase(ops.begin() + (long)k);
                    ops.push_back(x);
                    break;
                }
                m.targets.push_back(b);
                continue;
            }
            const std::string rel = *s.path ? std::string(s.path) : m.name;
            const std::string dst = b + "/" + rel;
            if (!safePath(dst)) { ALOGW("bios: %s is not a path files are installed to", dst.c_str()); continue; }
            if (!claimed.insert(dst).second) continue;   // a better version (earlier in the catalogue) has it
            BiosOp op{mi, s.kind, s.flags, m.src, dst};
            op.rel = rel;
            op.size = m.size;
            ops.push_back(op);
        }
    }

    // What is there already: the same file; another version of it where versions share one place
    // (GameCube's IPL.bin); or something else, kept.
    auto existing = [&](BiosOp& op) {
        if (op.inSet) { op.state = 6; return; }   // a set goes around what is there
        const BiosMatch& m = matches[op.match];
        std::string have;
        if (hashFile(op.dst, &have, nullptr, true) && !m.sha1.empty() && have == m.sha1) { op.state = 2; return; }
        bool alternate = false;
        for (size_t i = 0; i < cat.size() && !alternate && !have.empty(); i++) {
            if ((int)i == m.file || have != cat[i].sha1) continue;
            for (const Slot& sl : cat[i].slots)
                if (sl.kind == op.kind && *sl.path && op.rel == sl.path) alternate = true;
        }
        op.alternate = alternate;
        op.state = alternate ? 2 : 3;
    };
    for (auto& op : ops) if (pathExists(op.dst)) existing(op);

    // ---- 3. room ----
    // Taken in catalogue order while the drive has room for them (8 MB kept free); the rest skipped.
    std::map<dev_t, Drive> drives;
    std::map<dev_t, uint64_t> admitted;
    for (auto& op : ops) {
        if (op.state != 0) continue;
        op.dev = driveOf(op.dst, &drives);
        Drive& d = drives[op.dev];
        const uint64_t n = roundUp(op.size, d.bsize);
        d.need += n;
        if (!admit(&admitted[op.dev], n, kSpare, d.avail)) { op.state = 4; d.full = true; }
    }
    for (auto& kv : drives) {
        if (!kv.second.full) continue;
        lines.push_back(tfmt("Not enough space on %s: %s needed, %s free", kv.second.name.c_str(),
                             humanSize(kv.second.need + kSpare).c_str(), humanSize(kv.second.avail).c_str()));
        kv.second.full = false;   // what was taken still goes
    }

    // ---- 4. copy ----
    std::set<std::string> restore;   // under /data/data: the topmost paths made
    for (auto& op : ops) {
        if (op.state != 0) continue;
        if (cancelled()) { op.state = 7; continue; }
        Drive& d = drives[op.dev];
        if (d.full) { op.state = 4; continue; }
        if (op.dashXbe) {   // the dashboard's own files first, every one of them
            bool short_ = false;
            for (const auto& o : ops)
                if (&o != &op && o.match == op.match && (o.state == 0 || o.state == 4 || o.state == 5 || o.state == 7)) short_ = true;
            if (short_) {
                ALOGW("bios: the dashboard's other files did not all go into %s: its xboxdash.xbe was not written", dirName(op.dst).c_str());
                op.state = 5;
                continue;
            }
        }
        progress([&](InstallProgress& p) { p.current = baseName(op.dst); });
        std::string top;
        const std::string pkg = slotPackage(op.kind);
        int err = 0;
        if (op.fromZip) {   // a dashboard's file from its zip
            std::string data;
            err = zipMemberRead(op.src, op.ze, &data) ? writeNew(data, op.dst, pkg, pk, &sh->cancel, &top, R) : EIO;
        } else {
            err = copyNew(op.src, op.dst, pkg, pk, &sh->cancel, &top, R);
        }
        if (err == ECANCELED) { op.state = 7; continue; }
        if (err == EEXIST) { existing(op); continue; }   // one appeared meanwhile: kept
        if (err == ENOSPC) {
            d.full = true;
            uint64_t left = 0;
            for (const auto& o : ops) if (o.dev == op.dev && (o.state == 0)) left += roundUp(o.size, d.bsize);
            uint64_t bsize = 0, avail = 0;
            if (!freeSpace(dirName(op.dst), &bsize, &avail)) avail = 0;
            lines.push_back(tfmt("Not enough space on %s: %s needed, %s free", d.name.c_str(), humanSize(left + kSpare).c_str(),
                                 humanSize(avail).c_str()));
            op.state = 4;
            continue;
        }
        if (err) {
            ALOGW("bios: %s -> %s failed: %s", op.src.c_str(), op.dst.c_str(), strerror(err));
            op.state = 5;
            continue;
        }
        op.state = 1;
        const Owner o = ownerFor(op.dst, pkg, R);
        if (o.kind == OWN_APPDATA) {
            restore.insert(top.empty() ? op.dst : top);
            if (op.kind == SLOT_HAKUX_C) restore.insert(base(op.kind));   // the dashboard: one restorecon of C:
        }
        ALOGI("bios: installed %s", op.dst.c_str());
    }
    for (auto it = restore.begin(); it != restore.end(); ++it) {
        bool inner = false;   // inside one made above it: that one's restorecon covers it
        for (const auto& o : restore) if (o != *it && it->compare(0, o.size() + 1, o + "/") == 0) inner = true;
        if (!inner && safePath(*it)) run({"/system/bin/restorecon", "-R", *it}, nullptr, 60000);
    }

    // Results per file.
    for (const auto& op : ops) {
        BiosMatch& m = matches[op.match];
        if (op.state == 1) m.installed++;
        else if (op.state == 2 || op.state == 6) m.already++;
        else if (op.state == 3) m.conflicts++;
        else if (op.state == 4 || op.state == 5) m.failed++;
        if ((op.state == 1 || op.state == 2) && !op.inSet
            && std::find(m.targets.begin(), m.targets.end(), op.dst) == m.targets.end())
            m.targets.push_back(op.dst);
    }
    // A dashboard is in only with its xboxdash.xbe: one whose xbe was not written (its other files
    // short, a cancel) could not be installed, whatever of it went in (the next install adds the rest).
    for (const auto& op : ops) {
        if (!op.dashXbe || op.state == 1 || op.state == 2 || op.state == 6) continue;
        BiosMatch& m = matches[op.match];
        if (op.state != 4 && op.state != 5) m.failed++;
        m.installed = m.already = m.conflicts = 0;
    }

    // ---- 5. settings, only for emulators with a file of this install in place: new, or there already (the
    // install before found the emulator open, or was cancelled). Each only while the setting is unset ----
    std::set<int> inPlace;
    for (const auto& op : ops) if (op.state == 1 || op.state == 2) inPlace.insert(op.kind);
    if (inPlace.count(SLOT_ARMSX2)) {   // ARMSX2's one BIOS: kept unless unset or gone; recommended region first
        std::string prefs;
        // Kept when set: to a file that is there, or to anything not a plain path (content://, say).
        auto unset = [&]() {
            if (!settingsForEdit(P(appdef::kArmsx2Prefs), true, &prefs, R)) return false;
            const std::string cur = sdPrefsGet(prefs, "bios");
            return cur.empty() || (cur[0] == '/' && !pathExists(at(cur)));
        };
        if (unset()) {
            int best = -1, bestScore = -1;
            for (size_t i = 0; i < ops.size(); i++) {
                const BiosOp& op = ops[i];
                if (op.kind != SLOT_ARMSX2 || !(op.flags & SLOTF_SELECT) || (op.state != 1 && op.state != 2)) continue;
                const BiosMatch& m = matches[op.match];
                const File& c = cat[m.file];
                int r = m.region;
                if (r < 0) r = !strncmp(c.desc, "USA", 3) ? REGION_USA : !strncmp(c.desc, "Europe", 6) ? REGION_EUR
                             : !strncmp(c.desc, "Japan", 5) ? REGION_JPN : -1;
                const int score = (c.rec & regionBit(region)) ? 3 : r == (int)region ? 2 : 1;
                if (score > bestScore) { bestScore = score; best = (int)i; }
            }
            if (best >= 0 && !keptOpen("com.armsx2", "ARMSX2")) {
                const std::string app = shown(ops[best].dst);
                forceStop("com.armsx2");
                if (!unset()) {   // read again: it may have saved a choice as it stopped
                    ALOGI("bios: ARMSX2's BIOS setting is left as it is");
                } else if (sdPrefsSet(&prefs, "bios", app) && appFileWrite(P(appdef::kArmsx2Prefs), prefs, env.run, R)) {
                    lines.push_back(tfmt("ARMSX2 uses %s", baseName(app).c_str()));
                } else {
                    ALOGW("bios: ARMSX2's BIOS setting could not be written");
                }
            }
        }
    }
    if (!cancelled()) {   // (the next install does it: the files there then count as well)
        // YabaSanshiro 2's one BIOS: kept when set to a file that is there; unset (the app was never told), or gone,
        // it takes the recommended region's file. Its type "builtin" chosen in the app stays as chosen.
        int best = -1, bestScore = -1;
        for (size_t i = 0; i < ops.size(); i++) {
            const BiosOp& op = ops[i];
            if (op.kind != SLOT_YABA2 || !(op.flags & SLOTF_SELECT) || (op.state != 1 && op.state != 2)) continue;
            const BiosMatch& m = matches[op.match];
            const File& c = cat[m.file];
            int r = m.region;
            if (r < 0) r = !strncmp(c.desc, "USA", 3) ? REGION_USA : !strncmp(c.desc, "Europe", 6) ? REGION_EUR
                         : !strncmp(c.desc, "Japan", 5) ? REGION_JPN : -1;
            const int score = (c.rec & regionBit(region)) ? 3 : r == (int)region ? 2 : 1;
            if (score > bestScore) { bestScore = score; best = (int)i; }
        }
        if (best >= 0 && !L.yaba2Ini.empty()) {
            // Linux (CU-YABA2-LINUX-1): the settings file names the BIOS; bios=builtin chosen stays, as
            // the app's type does. No prefs and no version note.
            std::string text;
            const bool readable = settingsForEdit(R + L.yaba2Ini, false, &text, R);
            const std::string cur = iniPlainGet(text, "bios"), name = baseName(ops[best].dst);
            const bool gone = !cur.empty() && cur != "builtin"
                && (cur.find('/') != std::string::npos || !pathExists(dirName(ops[best].dst) + "/" + cur));
            if (readable && (cur.empty() || gone) && !keptOpen(kYaba2Pkg, "YabaSanshiro 2")) {
                if (appFileWrite(R + L.yaba2Ini, iniPlainSet(text, "bios", name), env.run, R))
                    ALOGI("bios: YabaSanshiro 2 uses %s", name.c_str());
                else
                    ALOGW("bios: YabaSanshiro 2's BIOS setting could not be written");
            }
        } else if (best >= 0 && fixedDir("yabasanshiro2").empty()) {
            std::string prefs;
            const std::string name = baseName(ops[best].dst);
            auto unset = [&]() {   // its type never chosen, or the file it names gone
                if (!settingsForEdit(P(appdef::kYaba2Prefs), true, &prefs, R)) return false;
                const std::string type = sdPrefsGet(prefs, "pref_bios_type"), cur = sdPrefsGet(prefs, "pref_bios_selected");
                return type.empty() || (type == "file"
                    && (cur.empty() || cur.find('/') != std::string::npos || !pathExists(dirName(ops[best].dst) + "/" + cur)));
            };
            if (unset() && !keptOpen(kYaba2Pkg, "YabaSanshiro 2")) {
                forceStop(kYaba2Pkg);
                if (!unset()) {   // read again: it may have saved a choice as it stopped
                    ALOGI("bios: YabaSanshiro 2's BIOS setting is left as it is");
                } else if (sdPrefsSet(&prefs, "pref_bios_type", "file") && sdPrefsSet(&prefs, "pref_bios_selected", name)
                    && sdPrefsSet(&prefs, "pref_bios_filename", name)
                    && appFileWrite(P(appdef::kYaba2Prefs), prefs, env.run, R)) {
                    // An app never started has no version note, and with settings present its first start would
                    // reset them all as an upgrade from its old release. A note at the shipped version stops that.
                    std::string meta;
                    if (settingsForEdit(P(appdef::kYaba2Meta), true, &meta, R) && sdPrefsGetInt(meta, "last_version_code", 0) == 0
                        && !(sdPrefsSetInt(&meta, "last_version_code", 372) && appFileWrite(P(appdef::kYaba2Meta), meta, env.run, R)))
                        ALOGW("bios: YabaSanshiro 2's version note could not be written");
                    ALOGI("bios: YabaSanshiro 2 uses %s", name.c_str());
                } else {
                    ALOGW("bios: YabaSanshiro 2's BIOS setting could not be written");
                }
            }
        }
    }
    if (inPlace.count(SLOT_MUPEN)) {   // M64Plus FZ's 64DD IPL setting, when unset
        std::string prefs;
        auto unset = [&]() {
            return settingsForEdit(P(appdef::kMupenPrefs), true, &prefs, R) && sdPrefsGet(prefs, "japanIdlPath64dd").empty();
        };
        if (unset()) {
            for (const auto& op : ops) {
                if (op.kind != SLOT_MUPEN || !(op.flags & SLOTF_PREF_64DD) || (op.state != 1 && op.state != 2)) continue;
                if (keptOpen("org.mupen64plusae.v3.fzurita", "M64Plus FZ")) break;
                forceStop("org.mupen64plusae.v3.fzurita");
                if (!unset()) break;   // read again: it may have saved one as it stopped
                if (!sdPrefsSet(&prefs, "japanIdlPath64dd", sdFileUri(shown(op.dst))) || !appFileWrite(P(appdef::kMupenPrefs), prefs, env.run, R))
                    ALOGW("bios: M64Plus FZ's 64DD setting could not be written");
                break;
            }
        }
    }
    // ScummVM's extra path, when unset.
    if (inPlace.count(SLOT_SCUMMVM) && scummSetPath && !keptOpen("org.scummvm.scummvm", "ScummVM")) {
        forceStop("org.scummvm.scummvm");
        std::string ini;
        if (settingsForEdit(R + L.scummvmIni, false, &ini, R) && iniMainGet(ini, "extrapath").empty()
            // Linux: the folder by its fixed name, a link when it is on the card: another card has another path.
            && !appFileWrite(R + L.scummvmIni, iniMainSet(ini, "extrapath", L.packagesList.empty() ? L.scummvmExtraDefault : shown(scummExtra)),
                             env.run, R))
            ALOGW("bios: ScummVM's extra path could not be written");
    }

    // ---- 6. Vita3K, last: it installs its firmware itself, its window up meanwhile ----
    if (!pups.empty()) {
        std::string cfg;
        appFileRead(P(appdef::kVita3kConfig), &cfg, R);
        std::string pref = vita3kPrefPath(cfg);
        if (pref.empty()) pref = appdef::kVita3kDefPref;
        pref = at(pref);
        const std::string cpref = safePath(pref) ? canonical(pref) : std::string();
        const size_t vol = cpref.find('/', R.size() + 14);
        const bool prefOk = under(cpref, R + "/data/media/0")
                            || (under(cpref, R + "/mnt/media_rw") && vol != std::string::npos && isDir(cpref.substr(0, vol)));
        if (!prefOk) { noFolder.insert("Vita3K"); for (size_t mi : pups) matches[mi].failed++; pups.clear(); }
        // A file every complete install has: the system software's shell (vs0:vsh/shell/shell.self, the
        // home screen every firmware boots into) and the font package's Latin font (sa0:data/font/pvf/ltn0.pvf).
        auto present = [&](bool font) {
            return pathExists(pref + (font ? "/sa0/data/font/pvf/ltn0.pvf" : "/vs0/vsh/shell/shell.self"));
        };
        // Vita3K extracts into PUP_DEC and removes it as the last step: while it is there an install was cut
        // off (the device went off, Vita3K was closed), whatever files it had written by then.
        const std::string work = cpref + "/PUP_DEC";
        // PUP_DEC does not say which package it was, and the next install of either one replaces it. So each has
        // a mark of Nano's own, from before Vita3K is asked to install it until it is in.
        auto markOf = [&](bool font) { return cpref + (font ? "/.nano-font-unfinished" : "/.nano-system-unfinished"); };
        auto mark = [&](bool font) {
            if (!pathExists(markOf(font)) && !appFileWrite(markOf(font), "1\n", env.run, R))
                ALOGW("bios: %s could not be written", markOf(font).c_str());
        };
        // Left with no mark (by an install made in Vita3K itself, say): it may be either.
        const bool eitherCut = prefOk && pathExists(work) && !pathExists(markOf(false)) && !pathExists(markOf(true));
        auto whole = [&](bool font) { return present(font) && !eitherCut && !pathExists(markOf(font)); };
        std::vector<size_t> todo;
        std::set<bool> kinds;
        for (size_t mi : pups) {
            BiosMatch& m = matches[mi];
            if (whole(m.font)) { m.already++; continue; }
            // Vita3K does not notice a package cut short (its pup.cpp): it would install a broken firmware, whose
            // files then keep a whole one out.
            if (m.cutShort) {
                ALOGW("bios: %s is cut short: not given to Vita3K", m.src.c_str());
                m.failed++;
                continue;
            }
            if (kinds.count(m.font)) continue;   // a second one of its kind: not installed, so not said to be
            kinds.insert(m.font);
            todo.push_back(mi);
        }
        std::stable_sort(todo.begin(), todo.end(), [&](size_t a, size_t b) { return !matches[a].font && matches[b].font; });
        // Room: the staged copy, and about three times its size for what Vita3K extracts.
        if (!todo.empty()) {
            std::map<dev_t, Drive> vd;
            uint64_t total = 0;
            for (size_t mi : todo) total += matches[mi].size;
            const dev_t sd = driveOf(P(kVita3kStage), &vd), pd = driveOf(pref, &vd);
            vd[sd].need += roundUp(total, vd[sd].bsize);
            vd[pd].need += 3 * total;
            for (auto& kv : vd) {
                if (kv.second.need + kSpare <= kv.second.avail) continue;
                lines.push_back(tfmt("Not enough space on %s: %s needed, %s free", kv.second.name.c_str(),
                                     humanSize(kv.second.need + kSpare).c_str(), humanSize(kv.second.avail).c_str()));
                for (size_t mi : todo) matches[mi].failed++;
                todo.clear();
                break;
            }
        }
        if (!todo.empty() && !cancelled() && keptOpen(kVita3kPkg, "Vita3K")) {
            for (size_t mi : todo) matches[mi].failed++;
            todo.clear();
        }
        if (!todo.empty() && !cancelled()) {
            progress([&](InstallProgress& p) { p.current = "Vita3K"; });
            forceStop(kVita3kPkg);
            std::string prefs;
            const bool prefsRead = settingsForEdit(P(kVita3kAppPrefs), true, &prefs, R);
            const int oldFlag = prefsGetBool(prefs, "initial_setup_completed");   // put back if nothing installs
            if (!prefsRead || !prefsSetBool(&prefs, "initial_setup_completed", true) || !appFileWrite(P(kVita3kAppPrefs), prefs, env.run, R))
                ALOGW("bios: Vita3K's setup flag could not be written");
            bool vitaInstalled = false;
            std::vector<std::pair<size_t, std::string>> staged;
            std::string stageTop;
            for (size_t mi : todo) {
                BiosMatch& m = matches[mi];
                const std::string dst = P(kVita3kStage) + "/" + cat[m.file].name;
                removeAt(dst, 0);
                const int err = copyNew(m.src, dst, kVita3kPkg, pk, &sh->cancel, &stageTop, R);
                if (err) { ALOGW("bios: staging %s failed: %s", m.src.c_str(), strerror(err)); m.failed++; continue; }
                staged.push_back({mi, dst});
            }
            auto unstage = [&]() {
                for (const auto& st : staged) removeAt(st.second, 0);
                removeAt(P(kVita3kStage), AT_REMOVEDIR);
            };
            size_t tried = 0;   // staged ones Vita3K was asked to install; the rest failed (skipped)
            bool complete = false;   // the last one it was asked to install is done
            if (!staged.empty() && !cancelled()) {
                // Each log window starts in a second after everything before it (bounded: the
                // wall clock may jump).
                auto nextSecond = []() {
                    const time_t t = time(nullptr) + 1;
                    for (int i = 0; i < 40 && time(nullptr) < t; i++) usleep(50000);
                    return t;
                };
                auto vitaPid = [&]() {
                    std::string out;
                    run({"/system/bin/pidof", kVita3kPkg}, &out, 5000);
                    const size_t e = out.find_first_not_of("0123456789");
                    return out.substr(0, e);
                };
                // The one not installed now stays unfinished when PUP_DEC is gone.
                for (const bool font : {false, true}) if (eitherCut && present(font)) mark(font);
                const time_t t0 = nextSecond();
                run({"/system/bin/am", "start", "-W", "-n", "org.vita3k.emulator/.MainActivity"}, nullptr, 30000);
                std::string pid = vitaPid();
                bool ready = false, aborted = false;
                const int64_t initEnd = monoMs() + 60000;
                for (int i = 0; i < 120 && !ready && monoMs() < initEnd; i++) {
                    if (cancelled()) { aborted = true; break; }
                    if (pid.empty()) pid = vitaPid();
                    if (!pid.empty()) ready = logcatFind(run, t0, {"Vita3K Android initialised"}, pid) >= 0;
                    if (!ready) sleep(1);
                }
                if (!ready && !aborted) {
                    lines.push_back(trDyn("Vita3K did not start, so its firmware was not installed"));
                    aborted = true;
                }
                int opId = (int)(time(nullptr) % 100000);
                for (const auto& st : staged) {
                    // Not after a cancel; one whose extraction has started finishes (never cut off).
                    if (aborted || cancelled()) { aborted = true; break; }
                    BiosMatch& m = matches[st.first];
                    const bool font = m.font;
                    progress([&](InstallProgress& p) { p.current = "Vita3K: " + std::string(cat[m.file].name); });
                    const time_t t1 = nextSecond();
                    complete = false;
                    mark(font);
                    run({"/system/bin/am", "start-foreground-service", "-n", "org.vita3k.emulator/.InstallForegroundService",
                             "--el", "operation_id", std::to_string(++opId), "--es", "operation_type", "FIRMWARE",
                             "--es", "path", shown(st.second)}, nullptr, 15000);
                    int result = -1;   // 0 done, 1 failed; a timeout stays -1 (a failure)
                    bool sawDec = false;   // PUP_DEC made by this install (a leftover is older than t1)
                    // 5 minutes; longer while the extraction still goes on (checked every 5 s), up to 15 minutes,
                    // and given up after 60 s without a change. Any change counts, not only growth: a try before
                    // this one may have left more than this one has written yet.
                    const int64_t start = monoMs(), soft = start + 300000, hard = start + 900000;
                    int64_t lastChange = start;
                    uint64_t measure = 0;
                    bool changed = false;   // since the first look (a partial vs0/sa0 may be there before)
                    for (int s = 0; s < 1200 && result < 0; s++) {
                        const int64_t now = monoMs();
                        if (now >= hard || (now >= soft && now - lastChange > 60000)) break;
                        if (s % 5 == 0) {
                            const uint64_t m2 = treeMeasure(pref + "/PUP_DEC") + treeMeasure(pref + (font ? "/sa0" : "/vs0"));
                            if (m2 != measure) { changed = s > 0; measure = m2; lastChange = now; }
                        }
                        if (!sawDec && !changed && cancelled()) { aborted = true; break; }   // nothing extracted yet
                        sleep(1);
                        if (pid.empty()) pid = vitaPid();
                        const int f = logcatFind(run, t1, {"installed successfully", "installation failed"}, pid);
                        if (f >= 0) { result = f; break; }
                        // Vita3K removes PUP_DEC when it has extracted everything.
                        struct stat ds;
                        if (lstat((pref + "/PUP_DEC").c_str(), &ds) == 0) { if (ds.st_mtime >= t1) sawDec = true; }
                        else if (sawDec) result = present(font) ? 0 : 1;
                    }
                    if (aborted) break;
                    tried++;
                    complete = result == 0;
                    if (complete) {
                        removeAt(markOf(font), 0);
                        vitaInstalled = true;
                        m.installed++;
                        m.targets.push_back(pref + (font ? "/sa0" : "/vs0"));
                        lines.push_back(font ? trDyn("PS Vita font package installed in Vita3K") : trDyn("PS Vita system software installed in Vita3K"));
                    } else {
                        m.failed++;
                        lines.push_back(result == 1 ? tfmt("Vita3K could not install %s", baseName(m.src).c_str())
                                                    : tfmt("Vita3K did not finish installing %s", baseName(m.src).c_str()));
                    }
                    removeAt(st.second, 0);
                    if (result == -1 && !font) break;   // the system software timed out: nothing more this run
                }
                unstage();
                forceStop(kVita3kPkg);
                // Stopped before it could, or it failed to: left there, a whole install would count as cut off.
                if (complete) removeTree(work);
                // Nano's home kept the panel meanwhile (DRM) or is the overlay above the apps: nothing
                // to bring back.
            } else {
                unstage();
            }
            for (size_t k = tried; k < staged.size(); k++) matches[staged[k].first].failed++;
            if (!vitaInstalled) {   // Vita3K's own setup again, as before
                std::string p2;
                const bool p2Read = prefsRead && settingsForEdit(P(kVita3kAppPrefs), true, &p2, R);
                if (oldFlag < 0) prefsRemoveBool(&p2, "initial_setup_completed");
                else prefsSetBool(&p2, "initial_setup_completed", oldFlag == 1);
                if (!p2Read || !appFileWrite(P(kVita3kAppPrefs), p2, env.run, R)) ALOGW("bios: Vita3K's setup flag could not be put back");
            }
        }
    }

    // ---- 7. report ----
    int nInstalled = 0, nAlready = 0, nConflicts = 0;
    std::vector<std::string> lInst, lAlready, lConf, lFail;
    std::set<std::string> said;
    bool mame2003 = false;
    for (const auto& m : matches) {
        const File& c = cat[m.file];
        std::string what = c.match == MATCH_FOLDERSET ? std::string("blueMSX ") + m.name
                         : c.match == MATCH_PS2ROMDIR ? baseName(m.src) + (m.label.empty() ? "" : " (" + m.label + ")")
                         : c.match == MATCH_PUP ? baseName(m.src) + (m.label.empty() ? "" : " (" + m.label + ")")
                         : c.match == MATCH_XBOXDASH ? m.name + " (xboxdash.xbe)"
                         : m.name;
        const std::string sys = rowSystem(m.file);
        const std::string key = sys + "\n" + what;
        if (!said.insert(key + std::to_string(m.installed > 0)).second) continue;
        if (m.installed > 0) {
            nInstalled++;
            if (c.match != MATCH_PUP) lInst.push_back(tfmt("%s: %s installed", sys.c_str(), what.c_str()));
            if (c.match == MATCH_ZIPSET && strcmp(c.row, "qsound")
                && std::any_of(c.slots.begin(), c.slots.end(), [](const Slot& s) { return s.kind == SLOT_RA; }))
                mame2003 = true;
        } else if (m.conflicts > 0) {
            nConflicts++;
            lConf.push_back(tfmt("%s: a different %s is already there (kept)", sys.c_str(), what.c_str()));
        } else if (m.already > 0) {
            nAlready++;
            lAlready.push_back(tfmt("%s: %s already installed", sys.c_str(), what.c_str()));
        } else if (m.failed > 0) {
            lFail.push_back(tfmt("%s: %s could not be installed", sys.c_str(), what.c_str()));
        }
    }
    std::vector<std::string> report;
    for (auto* l : {&lInst, &lAlready, &lConf, &lFail}) report.insert(report.end(), l->begin(), l->end());
    for (const auto& a : notInstalled) report.push_back(tfmt("%s not installed", trDyn(a.c_str())));
    for (const auto& a : noFolder) report.push_back(tfmt("%s has no folder set up yet; its files were skipped", trDyn(a.c_str())));
    for (const auto& a : leftOpen) report.push_back(tfmt("%s is still open, so it was not set up. Close it, then install again.", a.c_str()));
    if (mame2003) report.push_back(trDyn("MAME 2003-Plus reads BIOS zips from the game's folder: copy them there for it."));
    if (cancelled()) report.insert(report.begin(), trDyn("Install cancelled."));
    // An IPL Redump never verified, in Dolphin's folders: it works, Dolphin says so at the GameCube menu.
    // Only when that one is what is there, not a known dump in its place (op.alternate).
    for (const auto& op : ops) {
        const BiosMatch& m = matches[op.match];
        if (cat[m.file].match == MATCH_GCIPL && (op.state == 1 || (op.state == 2 && !op.alternate))) {
            lines.push_back(tfmt("%s: %s is not a known good dump (Dolphin uses it, and warns when it starts the GameCube menu)",
                                 rowSystem(m.file).c_str(), m.name.c_str()));
            break;
        }
    }
    // Xbox files without a dashboard (often taken for one): say what hakuX takes as its dashboard.
    if (!fromManifest && !dashFound && isInstalled(slotPackage(SLOT_HAKUX_C))) {
        int xbox = -1;
        for (const auto& m : matches) if (!strcmp(cat[m.file].row, "xbox")) xbox = m.file;
        const std::string c = xbox >= 0 ? base(SLOT_HAKUX_C) : std::string();
        if (xbox >= 0 && (c.empty() || entryCi(c, "xboxdash.xbe", false).empty()))
            lines.push_back(tfmt("%s: no dashboard found (xboxdash.xbe with its xboxdashdata folder, as a folder or zip). "
                                 "hakuX plays games without it.", rowSystem(xbox).c_str()));
    }
    report.insert(report.end(), lines.begin(), lines.end());
    const int unknownOther = unknown - unknownSaid;
    if (unknownOther > 0) {
        std::string names;
        for (const auto& n : unknownNames) names += (names.empty() ? "" : ", ") + n;
        if (unknownOther > (int)unknownNames.size()) names += ", ...";
        report.push_back(tfmt("%d other files were not recognised: %s", unknownOther, names.c_str()));
    }

    // ---- 8. the manifest: what is where now (written only when it changed) ----
    {
        njson::Value root = manifest.isObject() ? manifest : njson::Value::makeObject();
        root.set("version") = njson::Value::makeNumber(1);
        njson::Value& list = root.set("files");
        if (!list.isArray()) list = njson::Value::makeArray();
        for (const auto& m : matches) {
            if (m.targets.empty()) continue;
            const File& c = cat[m.file];
            njson::Value* e = nullptr;
            for (auto& v : list.arr)
                if (v.getString("row") == c.row && v.getString("file") == c.name && v.getString("name") == m.name
                    && v.getString("sha1") == m.sha1) { e = &v; break; }
            if (!e) { list.arr.push_back(njson::Value::makeObject()); e = &list.arr.back(); }
            e->set("row") = njson::Value::makeString(c.row);
            e->set("file") = njson::Value::makeString(c.name);
            e->set("name") = njson::Value::makeString(m.name);
            e->set("sha1") = njson::Value::makeString(m.sha1);
            if (!fromManifest) e->set("source") = njson::Value::makeString(m.src);
            if (m.font) e->set("font") = njson::Value::makeBool(true);
            if (m.region >= 0) e->set("region") = njson::Value::makeNumber(m.region);
            njson::Value& t = e->set("targets");
            if (!t.isArray()) t = njson::Value::makeArray();
            for (const auto& p : m.targets) {
                bool have = false;
                for (const auto& v : t.arr) if (v.asString() == p) have = true;
                if (!have) t.arr.push_back(njson::Value::makeString(p));
            }
        }
        const std::string text = njson::serialize(root, true);
        if (!list.arr.empty() && text != njson::serialize(manifest, true)) {
            mkdir((R + L.manifestDir).c_str(), 0770);
            if (!nanoshared::replaceFile(manifestPath, text, 0660, true, true)) ALOGW("bios: the manifest could not be written");
        }
    }

    for (const auto& l : report) ALOGI("bios: %s", l.c_str());
    // A reinstall that found every emulator's folder is done; one that did not (a card not in yet), or
    // whose copy failed (a card pulled out) or had no room (the player makes some), or whose emulator was
    // open, stays pending for the next start.
    const bool copyFailed = std::any_of(ops.begin(), ops.end(),
                                        [](const BiosOp& op) { return (op.state == 4 || op.state == 5) && !op.dashXbe; });
    if (fromManifest && noFolder.empty() && leftOpen.empty() && !copyFailed && !cancelled())
        unlink((R + L.manifestDir + "/" + kReinstallMarkerName).c_str());
    bool again = false;
    {
        std::lock_guard<std::mutex> lk(sh->mu);
        if (!fromManifest) {
            InstallProgress& p = sh->progress;
            p.running = false;
            p.done = true;
            p.current.clear();
            p.installed = nInstalled;
            p.already = nAlready;
            p.conflicts = nConflicts;
            p.unknown = unknown;
            p.noneFound = noneFound;
            p.lines = report;
        }
        sh->busy = false;
        // A queued reinstall still runs after a user's cancel, never after ~NanoMenu's.
        std::string ra;
        if (sh->reinstallQueued && !sh->closing) {
            sh->reinstallQueued = false;
            sh->busy = again = true;
            sh->cancel = false;
            ra = sh->queuedRaConfig;
        }
        if (!again) sh->running = false;
        if (again && nextRaConfig) *nextRaConfig = ra;
    }
    if (env.wake) env.wake();   // the report, or the waiting dialog's next step
    return again;
}

}  // namespace nanobios
}  // namespace android
