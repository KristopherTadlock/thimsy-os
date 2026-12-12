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

// Emulators' own ROM folders seeded from Nano's system folders (NanoRomSeed.h, item romseed49). Run
// on the render thread's events, the work on a worker thread, as hakuxFoldersFollow does:
//  - ES-DE's ROM folder changed (esdeStoreApplySettings), a bulk import of a ROMs folder was applied
//    (gsAutoAddTick), the ES-DE card's systems were imported and scanned (esdeStoreTick);
//  - the home started, a game or app closed (an emulator that was running is tried again), the
//    systems were saved (hakuxFoldersFollow's three places).
// Nothing runs per frame: the key of the last finished run stops a repeat before any thread starts.

#define LOG_TAG "NanoMenu"

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <cutils/properties.h>
#include <utils/Log.h>

#include "NanoAppFiles.h"
#include "NanoHakuxSetup.h"
#include "NanoMenu.h"
#include "NanoMenuUtils.h"
#include "NanoRaConfig.h"
#include "NanoRomSeed.h"
#include "NanoSdAdopt.h"
#include "NanoSdMove.h"
#include "NanoSystemsHeal.h"
#include "NanoPlatform.h"                     // Volumes::rawRoot, Launcher::retroarchFiles
#include "platform/seams/EmulatorPaths.h"     // romSeedInstalled, romSeedSettingsFile (CU-W40-C1)

namespace android {

bool nanoNetBridgeUp();   // NanoMenuSettings.cpp

namespace {

struct Request {
    std::vector<NanoMenu::XmbSystem> systems;   // the enabled systems an emulator with a writer plays
    std::string romsRoot;
    std::string key;
};

std::mutex sLock;
bool sBusy = false;       // guarded by sLock
bool sPending = false;    // a request came while one ran: sNext runs after it
Request sNext;
std::string sDoneKey;     // the request last finished in this process

// What the seeding follows of a system: an edit to any of it changes the key.
std::string systemKey(const NanoMenu::XmbSystem& s, const std::string& pkg) {
    std::string k = s.id + "|" + pkg + "|" + s.romDir + "|";
    for (const auto& src : s.scanSources) k += std::to_string(src.type) + ":" + src.value + ":" + src.rawHint + ";";
    k += "|";
    for (const auto& d : s.disabledDefaultFolders) k += d + ";";
    return k + "\n";
}

std::string playerOf(const NanoMenu::XmbSystem& s) {
    return s.isStandalone() ? s.launchPkg : std::string(nanoromseed::kRetroarchPkg);
}

// Storage, the drives apps see and the bridge are up (a cold boot: the home starts before them).
bool readyForSeeding() {
    for (int i = 0; i < 120; i++) {
        if (property_get_bool("sys.boot_completed", false) && isPrimaryStorageReady()
            && nanosys::drivesServed("/mnt/media_rw", readSelfMounts()) && nanoNetBridgeUp())
            return true;
        sleep(1);
    }
    return false;
}

// Nano's record of the folders it offered each emulator ("package<TAB>key" lines), kept so a folder the
// user removes in an emulator is not added back at the next boot. Delete the file to offer them again.
constexpr const char* kOfferedFile = "/data/system/nano_romseed_offered.txt";

std::string readOffered() {
    std::ifstream in(kOfferedFile, std::ios::binary);
    std::ostringstream ss;
    char buf[4096];
    size_t total = 0;
    while (in.read(buf, sizeof(buf)) || in.gcount() > 0) {
        ss.write(buf, in.gcount());
        total += (size_t)in.gcount();
        if (total > (256u << 10)) break;
    }
    return ss.str();
}

std::set<std::string> offeredOf(const std::string& pkg) {
    std::set<std::string> out;
    std::istringstream is(readOffered());
    for (std::string line; std::getline(is, line);) {
        const size_t tab = line.find('\t');
        if (tab != std::string::npos && line.compare(0, tab, pkg) == 0) out.insert(line.substr(tab + 1));
    }
    return out;
}

void noteOffered(const std::string& pkg, const std::vector<std::string>& keys) {
    std::string all = readOffered();
    if (!all.empty() && all.back() != '\n') all += '\n';
    for (const auto& k : keys)
        if (k.find('\t') == std::string::npos && k.find('\n') == std::string::npos) all += pkg + "\t" + k + "\n";
    writePathFile(kOfferedFile, all);
}

bool dirThere(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// A copy of an emulator's settings file in Nano Backup before Nano's first edit of it, kept once
// (never over an earlier copy; one already there for this file means it was kept before).
bool keepBackup(const std::string& pkg, const std::string& path, const std::string& text) {
    const std::string dir = std::string(appdef::kBackupRoot) + "/emulator-seed/" + pkg;
    const size_t sl = path.find_last_of('/');
    const std::string base = sl == std::string::npos ? path : path.substr(sl + 1);
    if (DIR* d = opendir(dir.c_str())) {
        bool kept = false;
        while (const dirent* e = readdir(d))
            if (std::string(e->d_name).compare(0, base.size() + 4, base + ".bak") == 0) kept = true;
        closedir(d);
        if (kept) return true;
    }
    for (size_t i = 1; i <= dir.size(); i++)
        if (i == dir.size() || dir[i] == '/') mkdir(dir.substr(0, i).c_str(), 0775);
    const std::string name = sdadopt::keepName(dir + "/" + base, text, time(nullptr));
    if (name.empty()) return false;
    const int fd = open(name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (fd < 0) return false;
    bool ok = true;
    for (size_t off = 0; ok && off < text.size();) {
        const ssize_t n = write(fd, text.data() + off, text.size() - off);
        if (n <= 0) ok = false;
        else off += (size_t)n;
    }
    ok = fsync(fd) == 0 && ok;
    ok = close(fd) == 0 && ok;
    if (!ok) unlink(name.c_str());
    else ALOGI("romseed: kept %s", name.c_str());
    return ok;
}

}  // namespace

void NanoMenu::romSeedFollow() {
    // The key first, from the systems in place: it runs at every systems save, home start and closed game,
    // and a library of thousands of games is copied only when a run is due (review51).
    Request req;
    bool any = false;
    for (const auto& s : mXmbSystems) {
        const std::string pkg = playerOf(s);
        if (!s.enabled || !nanoromseed::hasWriter(pkg)) continue;
        any = true;
        req.key += systemKey(s, pkg);
    }
    if (!any) return;
    req.romsRoot = esdeRomDirectory();
    req.key += req.romsRoot + "\n" + readSelfMounts();   // a card put in or taken out since
    {
        std::lock_guard<std::mutex> lk(sLock);
        if (req.key == sDoneKey) return;
    }
    for (const auto& s : mXmbSystems) {
        if (!s.enabled || !nanoromseed::hasWriter(playerOf(s))) continue;
        req.systems.push_back(s);
    }
    {
        std::lock_guard<std::mutex> lk(sLock);
        if (req.key == sDoneKey) return;
        if (sBusy) {
            sNext = std::move(req);
            sPending = true;
            return;
        }
        sBusy = true;
    }
    std::thread([this, req = std::move(req)]() mutable {
        nanoThreadNormalPriority();
        for (;;) {
            if (readyForSeeding()) {
                std::vector<nanoromseed::SystemFolders> systems;
                for (const auto& s : req.systems) {
                    nanoromseed::SystemFolders sf;
                    sf.system = s.id;
                    sf.pkg = playerOf(s);
                    sf.dirs = romSeedCandidates(s, req.romsRoot);
                    systems.push_back(sf);
                }
                const std::vector<nanoromseed::Seed> seeds = nanoromseed::plan(
                    req.romsRoot, systems,
                    [](const std::string& v) {
                        nanoplat::Volumes* vols = nanoplat::get().volumes.get();
                        return v == "primary" || (vols != nullptr && dirThere(vols->rawRoot(v)));
                    },
                    [](const std::string& p) { return dirThere(p); });
                nanoromseed::Env env;
                env.installed = [](const std::string& pkg) { return nanoseam::romSeedInstalled(pkg); };
                env.running = [](const std::string& pkg) { return nanohakux::packageRunning(pkg); };
                env.read = [](const std::string& p, bool shared, std::string* out) {
                    return shared ? sdReadFile(p, out) : sdReadPrefs(p, out);
                };
                env.write = [](const std::string& p, bool shared, const std::string& original, const std::string& updated) {
                    if (!shared) {
                        std::string cur;
                        return sdReadPrefs(p, &cur) && cur == original && sdWriteAppFile(p, updated);
                    }
                    // Settings on shared storage (Dolphin.ini, retroarch.cfg): replaced in place, only
                    // while still as read, with RetroArch's configs' lock held. raEditFile follows no link
                    // in the folder's place, and Keep Emulator Files on microSD makes Dolphin's Config a
                    // link to the card's emulator_config (addLinked): that link, Nano's own, is followed
                    // to the card's folder, and the file there is edited (review51: the write failed with
                    // ELOOP and the seed was tried again forever).
                    std::string target = p;
                    const size_t slash = p.find_last_of('/');
                    struct stat lst;
                    if (slash != std::string::npos && slash > 0 && lstat(p.substr(0, slash).c_str(), &lst) == 0 &&
                        S_ISLNK(lst.st_mode)) {
                        char real[PATH_MAX];
                        if (realpath(p.substr(0, slash).c_str(), real) == nullptr) return false;
                        // The link names the card's raw mount, or /storage/<card> where that is not used
                        // (sdLinkTarget): both are edited through the raw mount.
                        const std::string r = nanora::raRawPath(real);
                        if (r.compare(0, 14, "/mnt/media_rw/") != 0 || r.find("/emulator_config/") == std::string::npos)
                            return false;   // not a link Nano made to a card's emulator_config
                        target = r + p.substr(slash);
                    }
                    nanora::RaConfigLock lock;
                    bool changed = false;
                    const int err = nanora::raEditFile(target, [&](std::string* t) {
                        if (*t != original) return false;
                        *t = updated;
                        changed = true;
                        return true;
                    });
                    return err == 0 && changed;
                };
                env.offered = offeredOf;
                env.noteOffered = noteOffered;
                env.backup = keepBackup;
                env.grant = [](const std::string& pkg, const nanoromseed::Folder& f) {
                    return sdUriGrant(pkg.c_str(), f.volume, f.rel);
                };
                env.fileOf = [](const std::string& pkg) {
                    if (pkg != nanoromseed::kRetroarchPkg) return nanoseam::romSeedSettingsFile(pkg);
                    // The config the platform's launches pass (C2): the firmware's is raRawPath of
                    // raLaunchConfigNow for persist.gammaos.retroarch.dir, as read here before.
                    const nanoplat::RetroArchFiles f = nanoplat::get().launcher->retroarchFiles();
                    return nanoromseed::retroarchSeedFile(f.ready, f.defaultConfig, f.launchConfig, f.raw);
                };
                const std::vector<nanoromseed::Report> reports = nanoromseed::sync(env, seeds);
                for (const auto& r : reports) {
                    if (r.outcome == nanoromseed::Outcome::kSeeded || r.outcome == nanoromseed::Outcome::kSkipped
                        || (r.outcome == nanoromseed::Outcome::kLater && r.note != "no settings file yet"))
                        ALOGI("romseed: %s: %s%s%s", r.pkg.c_str(),
                              r.outcome == nanoromseed::Outcome::kSeeded ? "seeded"
                              : r.outcome == nanoromseed::Outcome::kSkipped ? "left alone" : "later",
                              r.note.empty() ? "" : ", ", r.note.c_str());
                }
                // Nothing waiting (running, no settings file yet, a grant or write that failed): done
                // until the systems, the ROMs folder or the drives change. Else the next save, home
                // start or closed game tries again.
                if (nanoromseed::allSettled(reports)) {
                    std::lock_guard<std::mutex> lk(sLock);
                    sDoneKey = req.key;
                }
            }
            std::lock_guard<std::mutex> lk(sLock);
            if (!sPending) {
                sBusy = false;
                return;
            }
            req = std::move(sNext);
            sPending = false;
        }
    }).detach();
}

}  // namespace android
