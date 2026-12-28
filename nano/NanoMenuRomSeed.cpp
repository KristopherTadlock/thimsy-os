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
//    systems were saved (hakuxFoldersFollow's three places);
//  - the background scan found a system's games in a folder that had none (copied in over USB, a card put in);
//  - the first setup finished (it installs the emulators), an app was installed or removed with the home in front.
// Nothing runs per frame: the key of the last finished run stops a repeat before any thread starts.

#define LOG_TAG "NanoMenu"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <signal.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/system_properties.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <utils/Log.h>

#include "NanoAppFiles.h"
#include "NanoAtomicFile.h"
#include "NanoBiosUtil.h"                     // isCardMoveFolder
#include "NanoEsdeSystemName.h"
#include "NanoFocus.h"
#include "NanoHakuxSetup.h"
#include "NanoM64Library.h"
#include "NanoMenu.h"
#include "NanoMenuUtils.h"
#include "NanoRaConfig.h"
#include "NanoRomSeed.h"
#include "NanoScummvmList.h"
#include "NanoSdAdopt.h"
#include "NanoSdMove.h"
#include "NanoPlatform.h"                     // Volumes::rawRoot, Launcher::retroarchFiles
#include "platform/seams/EmulatorPaths.h"     // romSeedInstalled, romSeedSettingsFile (CU-W40-C1), romSeedReady, romSeedPlainFolders

namespace android {

namespace {

struct Request {
    std::vector<NanoMenu::XmbSystem> systems;   // the enabled systems an emulator with a writer plays
    std::vector<std::vector<std::string>> seeders;   // per system: its player, then the others (seedersOf)
    std::string romsRoot;
    std::string configuredRoot;   // the ROM folder ES-DE is set to (its volume decides where a folder is made)
    std::set<std::string> players;   // the systems' players: only their missing settings file is waited for
    std::string key;
    // romseed53-3: M64Plus FZ's games by nanom64::gameKey: the name Nano shows and the covers on the device.
    std::map<std::string, nanom64::Game> m64Games;
};

std::mutex sLock;
bool sBusy = false;       // guarded by sLock
bool sPending = false;    // a request came while one ran: sNext runs after it
Request sNext;
std::string sDoneKey;     // the request last finished in this process
// romseed53 review: settings files of emulators that are no player, not there at the last finished run
// ("<pkg>", "<file>": "" = the writer's own file). The run is done without them; once one is there (the user
// opened that emulator), the next trigger runs again with the same key.
std::vector<std::pair<std::string, std::string>> sAwait;   // guarded by sLock
constexpr int kLaterTries = 20;   // looks again every 30 s while an emulator's settings are not there yet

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

bool dirThere(const std::string& p);

// romseed53-1 (owner 2026-12-16): the emulators a system's folders go to: its player, and every other
// installed emulator with a writer that can play it (nanoromseed::seedersFor; RetroArch when ES-DE has a core
// for the system). A second system of a platform ("n64_2") is played by the first's. Not per frame: at the
// follower's triggers, a few stat() calls per system.
std::vector<std::string> seedersOf(const NanoMenu::XmbSystem& s) {
    const std::string player = playerOf(s);
    const std::string first = esdesys::secondSystemOf(s.romDir);
    const std::string esde = esdesys::esdeCanonSystemName(first.empty() ? s.romDir : first, s.shortname);
    bool raCan = false;
    if (player != nanoromseed::kRetroarchPkg)
        for (const auto& c : esdesys::esdeSystemCommands(esde))
            for (const auto& k : c.keys) raCan = raCan || k.compare(0, 5, "core:") == 0;
    std::vector<std::string> out;
    for (const auto& p : nanoromseed::seedersFor({s.id, s.romDir, esde}, player, raCan))
        if ((p == player || nanoseam::romSeedInstalled(p)) && nanoseam::romSeedWriterOnPlatform(p)) out.push_back(p);
    return out;
}

// What the seeding reads and writes is up (a cold boot: the home starts before it). What that is,
// is the platform's (the EmulatorPaths seam's romSeedReady): the firmware's storage, the drives apps
// see and the bridge, as tested here before the seam; Linux's first frame and settled drive list.
bool readyForSeeding() {
    for (int i = 0; i < 120; i++) {
        if (nanoseam::romSeedReady()) return true;
        sleep(1);
    }
    // What held it back, so a run that waits in vain is seen in the log (drives52: on the RG Cube an
    // empty vendor mount point made every run wait and give up without a word).
    ALOGW("romseed: not ready after 120 s; tried again at the next home start, systems save or closed game");
    return false;
}

// Nano's record of the folders it offered each emulator ("package<TAB>key" lines), kept so a folder the
// user removes in an emulator is not added back at the next boot. Delete the file and restart to offer them again.
constexpr const char* kOfferedFile = "/data/system/nano_romseed_offered.txt";

// The folders Nano made for a system that had none (sameFolderKey keys, one per line), kept so a made
// folder the user deleted is not made again before its emulator was seeded with it (no settings file
// yet, a file Nano leaves alone). Separate from the offered record: a made folder still there is found
// and seeded later.
constexpr const char* kMadeFile = "/data/system/nano_romseed_made.txt";

// romseed53 (review): system_server's record of the persisted folder grants (UriGrantsManagerService). What an
// emulator holds now is read from it (nanoromseed::persistedGrants): a reinstall and a data clear both drop an
// app's grants, and both show here, as WatermelonDS's own check (persistedUriPermissions) sees them.
constexpr const char* kUriGrantsFile = "/data/system/urigrants.xml";

// One of Nano's records, whole. false: it is there and cannot be read (it is not written over then).
bool readRecord(const char* file, std::string* out) {
    if (sdReadFile(file, out)) return true;
    out->clear();
    struct stat st;
    return lstat(file, &st) != 0 && errno == ENOENT;
}

// The records say which folders the user removed: one that is there and cannot be read is not an empty one,
// or every removed folder would come back. Nothing is seeded then; the next trigger looks again.
bool recordsReadable() {
    std::string all;
    for (const char* file : {kOfferedFile, kMadeFile})
        if (!readRecord(file, &all)) {
            ALOGW("romseed: %s cannot be read: nothing seeded", file);
            return false;
        }
    return true;
}

// Lines added to a record: whole or not at all, so what it held is never lost. Whether they are in it now.
bool addToRecord(const char* file, const std::string& lines) {
    std::string all;
    if (lines.empty()) return true;
    // The home and the overlay each add to it: one at a time, so neither writes over the other's lines.
    nanora::RaConfigLock lock;
    bool ok = readRecord(file, &all);
    if (!all.empty() && all.back() != '\n') all += '\n';
    ok = ok && atomicfile::writeFile(file, all + lines, 0644, atomicfile::Sync::Folder);
    if (!ok) ALOGW("romseed: %s not written: %s", file, strerror(errno));
    return ok;
}

std::set<std::string> madeFolders() {
    std::set<std::string> out;
    std::string all;
    readRecord(kMadeFile, &all);
    std::istringstream is(all);
    for (std::string line; std::getline(is, line);)
        if (!line.empty()) out.insert(line);
    return out;
}

bool noteMade(const std::string& path) {
    nanoromseed::Folder f;
    if (!nanoromseed::folderOf(path, &f)) return false;
    const std::string k = nanoromseed::sameFolderKey(nanoromseed::folderUri(f));
    return k.find('\n') == std::string::npos && addToRecord(kMadeFile, k + "\n");
}

std::set<std::string> offeredOf(const std::string& pkg) {
    std::set<std::string> out;
    std::string all;
    readRecord(kOfferedFile, &all);
    std::istringstream is(all);
    for (std::string line; std::getline(is, line);) {
        const size_t tab = line.find('\t');
        if (tab != std::string::npos && line.compare(0, tab, pkg) == 0) out.insert(line.substr(tab + 1));
    }
    return out;
}

bool noteOffered(const std::string& pkg, const std::vector<std::string>& keys) {
    std::string lines;
    for (const auto& k : keys)
        if (k.find('\t') == std::string::npos && k.find('\n') == std::string::npos) lines += pkg + "\t" + k + "\n";
    return addToRecord(kOfferedFile, lines);
}

bool dirThere(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// romseed53-7: an app's settings file is surely not there: neither it nor SharedPreferences' backup of it (which the
// app would load in its place), each answered "no such file". Anything else (no access, an I/O error) is not absent.
bool prefsAbsent(const std::string& p) {
    struct stat st;
    for (const std::string& f : {p, p + ".bak"}) {
        if (lstat(f.c_str(), &st) == 0) return false;
        if (errno != ENOENT) return false;
    }
    return true;
}

// The folders pkg holds a persisted grant for now. No file: none. A file Nano cannot read or does not
// understand: every folder offered is taken as given (as before romseed53: nothing given again), said once.
std::set<std::string> grantedOf(const std::string& pkg) {
    std::set<std::string> keys;
    const int fd = open(kUriGrantsFile, O_RDONLY | O_CLOEXEC);
    if (fd < 0 && errno == ENOENT) return keys;
    std::string text;
    bool ok = fd >= 0;
    if (ok) {
        char buf[8192];
        ssize_t n;
        while ((n = read(fd, buf, sizeof(buf))) > 0 && text.size() <= nanoromseed::kMaxFileSize) text.append(buf, (size_t)n);
        ok = n == 0;
        close(fd);
    }
    if (ok && nanoromseed::persistedGrants(text, pkg, &keys)) return keys;
    static bool said = false;
    if (!said) {
        said = true;
        ALOGW("romseed: %s not read (%s): folders offered before are taken as granted", kUriGrantsFile,
              fd < 0 ? strerror(errno) : "not understood");
    }
    return offeredOf(pkg);
}

// The settings file of a writer: RetroArch's default config, found through the platform's launcher; every other
// writer's is the platform's (the EmulatorPaths seam). "" when there is none.
std::string seedFileOf(const std::string& pkg) {
    if (pkg == nanoromseed::kRetroarchPkg) {
        // RetroArch's default config; the one its launches pass when that is another (its folder
        // on the card) is seedMoreFilesOf's (romseed53: build 52 seeded only the config launches
        // passed at the time, the default one at boot, while every launch then used the card's).
        // The platform's files (C2): the firmware's default is raRawPath of the default config,
        // Linux's /storage/.config/retroarch/retroarch.cfg.
        const nanoplat::RetroArchFiles f = nanoplat::get().launcher->retroarchFiles();
        if (!f.ready || f.defaultConfig.empty()) return std::string();
        return f.raw ? f.raw(f.defaultConfig) : f.defaultConfig;
    }
    // Android's files, Flycast's home and PPSSPP's memory stick are the firmware's; Linux's are its
    // definitions', and "" for the Android-only writers.
    return nanoseam::romSeedSettingsFile(pkg);
}

std::vector<std::string> seedMoreFilesOf(const std::string& pkg) {
    std::vector<std::string> more;
    if (pkg != nanoromseed::kRetroarchPkg) return more;
    const nanoplat::RetroArchFiles f = nanoplat::get().launcher->retroarchFiles();
    if (f.ready && !f.launchConfig.empty()) more.push_back(f.raw ? f.raw(f.launchConfig) : f.launchConfig);
    return more;
}

// Whether an awaited settings file (sAwait) is there now: a few access() calls at the follower's triggers.
bool awaitedSettingsArrived(const std::vector<std::pair<std::string, std::string>>& await) {
    for (const auto& a : await) {
        std::string file = a.second;
        if (file.empty()) {
            for (const auto& w : nanoromseed::writers())
                if (a.first == w.pkg) file = seedFileOf(a.first);
        }
        if (!file.empty() && access(file.c_str(), F_OK) == 0) return true;
    }
    return false;
}

// A copy of an emulator's settings file in Nano Backup before Nano's first edit of it, kept once
// (never over an earlier copy; one already there for this file means it was kept before).
bool keepBackup(const std::string& pkg, const std::string& path, const std::string& text) {
    const size_t sl = path.find_last_of('/');
    const std::string base = sl == std::string::npos ? path : path.substr(sl + 1);
    // One folder per settings file's folder: RetroArch's default retroarch.cfg and the card's one its
    // launches use share a name, and each gets its own backup before its first edit (review53).
    std::string sub;
    if (sl != std::string::npos)
        for (char c : path.substr(0, sl)) sub += c == '/' ? '_' : c;
    const std::string dir = std::string(appdef::kBackupRoot) + "/emulator-seed/" + pkg + (sub.empty() ? "" : "/" + sub);
    if (DIR* d = opendir(dir.c_str())) {
        bool kept = false;
        while (const dirent* e = readdir(d)) {
            const std::string n = e->d_name;   // <base>.bak or <base>.bak-<time> (keepName), not an empty one
            struct stat st;
            if (n.compare(0, base.size() + 4, base + ".bak") == 0 && (n.size() == base.size() + 4 || n[base.size() + 4] == '-') &&
                fstatat(dirfd(d), n.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode) &&
                (st.st_size > 0 || text.empty()))
                kept = true;
        }
        closedir(d);
        if (kept) return true;
    }
    for (size_t i = 1; i <= dir.size(); i++)
        if (i == dir.size() || dir[i] == '/') mkdir(dir.substr(0, i).c_str(), 0775);
    const std::string name = sdadopt::keepName(dir + "/" + base, text, time(nullptr));
    if (name.empty()) return false;
    // Whole or not at all: a copy cut short by a power cut would count as kept.
    if (!atomicfile::writeFile(name, text, 0644, atomicfile::Sync::Folder)) return false;
    ALOGI("romseed: kept %s", name.c_str());
    return true;
}

// romseed53-3: M64Plus FZ's library (NanoM64Library). Nano's cache of what each file holds (read once per
// path, size and time) and its record of the sections it wrote, outside the app's files.
constexpr const char* kM64CacheFile = "/data/system/nano_m64_hashes.txt";
constexpr const char* kM64RecordFile = "/data/system/nano_m64_library.txt";

std::string readNanoFile(const char* file) {
    std::string s;
    if (!sdReadFile(file, &s) || s.size() > (32u << 20)) s.clear();
    return s;
}

// A game or an app is in front (the owner's rule: no work during a game): the library's reading stops and is
// tried again at the home. Nano's home is a layer, not an activity: with it in front fg_pkg is empty, a system
// package, or the app Nano left running behind it (NanoFocus.h).
bool m64SomethingInFront() {
    char fg[PROPERTY_VALUE_MAX] = {}, left[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.gamepad.fg_pkg", fg, "");
    if (nanofocus::isSystemPkg(fg)) return false;
    // fg_pkg can keep naming a stopped app, or one whose task is not in front (fg_live, NanoFocus.h fgGone):
    // nothing is in front then (review54).
    char live[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.gamepad.fg_live", live, "");
    if (nanofocus::fgGone(__system_property_find("sys.gammaos.gamepad.fg_live") != nullptr, live,
                          [](int pid) { return pid > 1 && kill(pid, 0) == 0; }))
        return false;
    property_get("sys.gammaos.nano.left_pkg", left, "");
    return !nanofocus::leftBehind(fg, left, property_get_bool("sys.gammaos.nano.app_launched", false));
}

// The library written for M64Plus FZ over the folders the seeding gives it (granted already by the engine).
// Is an emulator running, by Nano's id for it? Android's processes are named by package
// (packageRunning). A Linux game's process is not, so the launcher's own running list answers
// there (its ids are the same packages, CU-SYNC54-7); either saying yes defers the write, so a
// settings file is never edited under the emulator that would overwrite it on close.
bool emulatorRunning(const std::string& pkg) {
    if (nanohakux::packageRunning(pkg)) return true;
    const nanoplat::Platform& plat = nanoplat::get();
    if (!plat.launcher) return false;
    const std::set<std::string> running = plat.launcher->runningEmulators();
    return running.count(pkg) != 0;
}

nanoromseed::Report m64Library(const nanoromseed::Seed& seed, const std::map<std::string, nanom64::Game>& games,
                               const std::function<bool(const std::string&)>& mounted) {
    // A game just closed: its package can name the front for a moment.
    for (int i = 0; i < 5 && m64SomethingInFront(); i++) sleep(1);
    if (m64SomethingInFront()) {
        nanoromseed::Report r;
        r.pkg = seed.pkg;
        r.outcome = nanoromseed::Outcome::kLater;
        r.note = nanom64::kStopped;
        return r;
    }
    // Which games are Nano's and which the user removed: there but unreadable now is not "none".
    std::string record;
    if (!readRecord(kM64RecordFile, &record)) {
        nanoromseed::Report r;
        r.pkg = seed.pkg;
        r.outcome = nanoromseed::Outcome::kLater;
        r.note = "Nano's record cannot be read";
        return r;
    }
    nanom64::LibEnv le;
    le.pathOf = [](const nanoromseed::Folder& f) { return nanoromseed::folderPath(f); };
    le.mounted = mounted;
    le.stop = m64SomethingInFront;
    le.running = emulatorRunning;
    le.readApp = [](const std::string& p, std::string* out) { return sdReadFile(p, out); };
    le.writeApp = [](const std::string& p, const std::string& original, const std::string& text) {
        // Still as read (a file that cannot be read now is not "absent"); temp + rename, the app's owner and label.
        return nanom64::stillAsRead(p, original, [](const std::string& f, std::string* out) { return sdReadFile(f, out); }) &&
               sdWriteAppFile(p, text);
    };
    le.writeArt = [](const std::string& p, const std::string& bytes) { return sdWriteAppFile(p, bytes); };
    le.removeArt = [](const std::string& p) { unlink(p.c_str()); };
    le.backup = keepBackup;
    le.readCache = [] { return readNanoFile(kM64CacheFile); };
    le.writeCache = [](const std::string& s) { writePathFile(kM64CacheFile, s); };
    le.readRecord = [&record] { return record; };
    le.writeRecord = [](const std::string& s) { writePathFile(kM64RecordFile, s); };
    // Below the home's own threads while it reads the games (a first run reads every ROM once): lower CPU
    // priority, and the idle I/O class so the home's own cover loading from the same card goes first.
    const int tid = gettid();
    errno = 0;
    const int was = getpriority(PRIO_PROCESS, tid);
    const bool restore = errno == 0;
    setpriority(PRIO_PROCESS, tid, 10);
    constexpr int kIoprioWhoProcess = 1, kIoprioClassShift = 13, kIoprioClassIdle = 3;
    const long ioWas = syscall(SYS_ioprio_get, kIoprioWhoProcess, tid);
    syscall(SYS_ioprio_set, kIoprioWhoProcess, tid, kIoprioClassIdle << kIoprioClassShift);
    nanoromseed::Report r = nanom64::syncLibrary(le, seed.folders, games);
    if (ioWas >= 0) syscall(SYS_ioprio_set, kIoprioWhoProcess, tid, (int)ioWas);
    if (restore) setpriority(PRIO_PROCESS, tid, was);
    return r;
}

}  // namespace

void NanoMenu::romSeedFollow() {
    // The key first, from the systems in place: it runs at every systems save, home start and closed game,
    // and a library of thousands of games is copied only when a run is due (review51).
    Request req;
    bool any = false;
    std::vector<size_t> which;   // the systems are copied only when a run is due (below)
    std::vector<size_t> m64;     // romseed53-3: the systems whose games M64Plus FZ's library lists
    // The name each game shows: the user's, ES-DE's, Nano's scraped one; else "" (the library cleans the file name).
    auto m64Title = [this](const std::string& rom) {
        if (const std::string* ov = romNameOverrideFor(rom); ov && !ov->empty()) return *ov;
        if (!mEsdeGlNames.empty()) {
            const auto gi = mEsdeGlNames.find(esdeKey(rom));
            if (gi != mEsdeGlNames.end()) return gi->second;
        }
        const ScrapeEntry* se = scrapeEntryFor(rom);
        return se ? se->title : std::string();
    };
    for (size_t i = 0; i < mXmbSystems.size(); i++) {
        const auto& s = mXmbSystems[i];
        if (!s.enabled) continue;
        std::vector<std::string> seeders = seedersOf(s);
        if (seeders.empty()) continue;
        any = true;
        std::string pkgs;
        for (const auto& p : seeders) pkgs += p + ",";
        // The player is listed installed or not: installed since, it still has to be seeded.
        if (nanoseam::romSeedInstalled(playerOf(s))) pkgs += "+";
        req.key += systemKey(s, pkgs);   // an emulator installed or removed since changes it too
        for (const auto& d : s.activePaths) req.key += d + ";";   // a folder whose first games the scan found since
        which.push_back(i);
        req.players.insert(playerOf(s));
        if (std::find(seeders.begin(), seeders.end(), nanoromseed::kM64Pkg) != seeders.end()) {
            // Its games, their names and scraped covers, and the folders' times (a ROM copied in), are part of
            // the key: map lookups per game and a stat() per folder at the triggers, nothing per frame.
            m64.push_back(i);
            uint64_t h = 1469598103934665603ull;
            for (const auto& rom : s.roms) {
                const ScrapeEntry* se = scrapeEntryFor(rom);
                const std::string part = rom + '\0' + m64Title(rom) + '\0' + (se ? se->box : std::string()) + '\n';
                for (unsigned char c : part) { h ^= c; h *= 1099511628211ull; }
            }
            req.key += "m64:" + std::to_string((unsigned long long)h);
            for (const auto& d : s.activePaths) {
                // Not a network share's: no emulator is given one, and a server that is gone would hold up the home.
                nanoromseed::Folder given;
                if (!nanoromseed::folderOf(d, &given)) continue;
                struct stat dst;
                if (stat(d.c_str(), &dst) == 0) req.key += ":" + std::to_string((long long)dst.st_mtim.tv_sec) + "." +
                                                          std::to_string((long long)dst.st_mtim.tv_nsec);
            }
            req.key += "\n";
        }
        req.seeders.push_back(std::move(seeders));
    }
    if (!any) return;
    req.romsRoot = esdeRomDirectory();
    // RetroArch's folder (its launches' config: the run at boot can come before Nano sets it, romseed53).
    char raDir[PROPERTY_VALUE_MAX] = {};
    property_get(nanora::kRaDirProp, raDir, "");
    req.key += req.romsRoot + "\n" + raDir + "\n" + readSelfMounts();   // a card put in or taken out since
    // The persisted grants changed (romseed53 review: an emulator's data cleared drops its grants, and nothing
    // else in the key changes): one stat().
    struct stat ug;
    if (stat(kUriGrantsFile, &ug) == 0)
        req.key += "\n" + std::to_string((long long)ug.st_mtim.tv_sec) + "." + std::to_string((long long)ug.st_mtim.tv_nsec);
    // An app installed or removed since: an emulator installed again has lost its settings, and one that holds
    // no grants (YabaSanshiro 2, Flycast) changes nothing else here when no run came between.
    req.key += "\n" + std::to_string(property_get_int32("sys.gammaos.nano.apps_generation", 0));
    bool again = false;   // the same key, but a settings file the last run did without is there now
    {
        std::vector<std::pair<std::string, std::string>> await;
        {
            std::lock_guard<std::mutex> lk(sLock);
            if (req.key == sDoneKey) {
                if (sAwait.empty()) return;
                await = sAwait;
            } else if (sPending && sNext.key == req.key) {
                return;   // the same request waits for the worker already: not built again
            }
        }
        if (!await.empty()) {
            if (!awaitedSettingsArrived(await)) return;
            again = true;
        }
    }
    // Where ES-DE is set to keep the ROMs (ROMDirectory, ~ the ES-DE folder), else ROMs beside the ES-DE
    // folder: a card that holds them and is out gets no folder made on internal storage in its place.
    req.configuredRoot = esdeSettingsGet("ROMDirectory");
    if (req.configuredRoot.compare(0, 1, "~") == 0) req.configuredRoot = esdeDataDir() + req.configuredRoot.substr(1);
    if (!esdeStoragePath(req.configuredRoot + "/")) req.configuredRoot.clear();
    if (req.configuredRoot.empty()) {
        const std::string data = esdeDataDir();
        req.configuredRoot = data.substr(0, data.find_last_of('/')) + "/ROMs";
    }
    for (size_t i : which) req.systems.push_back(mXmbSystems[i]);
    // romseed53-3: each N64 game's name and cover candidates for M64Plus FZ's library (probed on the worker):
    // ES-DE's covers, Nano's scraped box, then ES-DE's miximages (the gallery shows a box best: 256:177).
    for (size_t i : m64) {
        const XmbSystem& s = mXmbSystems[i];
        for (const auto& rom : s.roms) {
            const std::string k = nanom64::gameKey(rom);
            if (k.empty()) continue;
            nanom64::Game g;
            g.title = m64Title(rom);
            std::string writeDir;
            std::vector<std::string> names, haveDirs;
            const bool media = esdeMediaStems(rom, (int)i, &writeDir, &names, &haveDirs);
            auto add = [&](const char* sub) {
                if (!media) return;
                for (const auto& d : haveDirs)
                    for (const auto& n : names)
                        for (const char* ext : {".png", ".jpg", ".jpeg", ".webp"}) g.art.push_back(d + sub + "/" + n + ext);
            };
            add("covers");
            if (const ScrapeEntry* se = scrapeEntryFor(rom); se && !se->box.empty()) g.art.push_back(se->box);
            add("miximages");
            req.m64Games[k] = std::move(g);
        }
    }
    {
        std::lock_guard<std::mutex> lk(sLock);
        if (req.key == sDoneKey && !again) return;
        if (sBusy) {
            sNext = std::move(req);
            sPending = true;
            return;
        }
        sBusy = true;
    }
    std::thread([this, req = std::move(req)]() mutable {
        nanoThreadNormalPriority();
        int laterTries = 0;
        for (;;) {
            if (readyForSeeding() && recordsReadable()) {
                std::vector<nanoromseed::SystemFolders> systems;
                const std::set<std::string> made = madeFolders();
                auto mounted = [](const std::string& v) {
                    nanoplat::Volumes* vols = nanoplat::get().volumes.get();
                    // rawMounted, not the mount point's folder: an empty vendor mount point
                    // (drives52's usbdisk; on Linux /storage/<id> is a permanent folder) is
                    // no drive, and seeding into it would make folders on the wrong volume.
                    return v == "primary" || (vols != nullptr && vols->rawMounted(v));
                };
                for (size_t si = 0; si < req.systems.size(); si++) {
                    const NanoMenu::XmbSystem& s = req.systems[si];
                    nanoromseed::SystemFolders sf;
                    sf.system = s.id;
                    sf.pkg = playerOf(s);
                    sf.dirs = romSeedCandidates(s, req.romsRoot);
                    // A fresh install has no ROM folders yet. An installed emulator of its own (not a RetroArch
                    // core) gets its system's folder made, in ES-DE's ROMs folder or else ROMs on internal
                    // storage, so its list is set up before the first game is copied in (romlib52). Not
                    // when the user chose the folders of the system or removed its default folder (Nano
                    // no longer scans it: buildScanCandidates), nor a folder Nano offered or made before
                    // (one the user deleted stays deleted) on any volume under any of the system's folder
                    // names, nor ScummVM's, which has no ROM folder, nor anywhere while the card ES-DE keeps
                    // the ROMs on is out (nanoromseed::makeDirFor).
                    const bool playerSeeds = std::find(req.seeders[si].begin(), req.seeders[si].end(), sf.pkg) !=
                                             req.seeders[si].end();
                    std::string lowDir;
                    for (char c : s.romDir) lowDir += (char)((c >= 'A' && c <= 'Z') ? c + 32 : c);
                    bool dirOff = false;
                    for (const auto& d : s.disabledDefaultFolders) if (d == lowDir) dirOff = true;
                    if (playerSeeds && s.isStandalone() && s.scanSources.empty() && !dirOff && !s.romDir.empty() &&
                        s.romDir.find('/') == std::string::npos && s.romDir[0] != '.' &&
                        !nanoscummvm::listsGames(s.romDir, s.launchPkg) && nanoseam::romSeedInstalled(sf.pkg)) {
                        std::set<std::string> done = offeredOf(sf.pkg);
                        done.insert(made.begin(), made.end());
                        // The system's folder names (those Nano scans): one of them offered or made before on
                        // any volume, a card that is out included, and nothing is made in its place.
                        std::vector<std::string> aliases;
                        for (const auto& a : nanosys::romFolderAliases(s.romDir)) {
                            std::string la;
                            for (char c : a) la += (char)((c >= 'A' && c <= 'Z') ? c + 32 : c);
                            bool off = false;
                            for (const auto& d : s.disabledDefaultFolders) if (d == la) off = true;
                            if (!off) aliases.push_back(la);
                        }
                        sf.makeDir = nanoromseed::makeDirFor(req.romsRoot, req.configuredRoot, s.romDir, mounted, done,
                                                             aliases);
                    }
                    // The other emulators that can play the system get the same folders (romseed53-1), the made one
                    // included once the player's entry made it (plan() takes the entries in order); none is made
                    // for them alone.
                    std::vector<std::string> dirs = sf.dirs;
                    if (!sf.makeDir.empty()) dirs.push_back(sf.makeDir);
                    if (playerSeeds) systems.push_back(sf);
                    for (const auto& other : req.seeders[si]) {
                        if (other == sf.pkg) continue;
                        systems.push_back(nanoromseed::SystemFolders{s.id, other, dirs, std::string()});
                    }
                }
                const std::vector<nanoromseed::Seed> seeds = nanoromseed::plan(
                    req.romsRoot, systems, mounted,
                    [](const std::string& p) { return dirThere(p); },
                    [](const std::string& p) {
                        // Through the storage daemon, as the app's own folders are made: the folder belongs to
                        // the media owner and every app's grant can reach it. The ROMs folder above it first.
                        const size_t slash = p.find_last_of('/');
                        if (slash == std::string::npos || slash == 0) return false;
                        const std::string parent = p.substr(0, slash);
                        if (!dirThere(parent) && mkdir(parent.c_str(), 0775) != 0 && errno != EEXIST) return false;
                        if (!dirThere(p)) {
                            // Made by Nano: never made again. One it could not note is taken back (it is
                            // empty), or it would return each time the user deletes it.
                            if (mkdir(p.c_str(), 0775) == 0) {
                                if (!noteMade(p) && rmdir(p.c_str()) == 0) return false;
                            } else if (errno != EEXIST) {
                                return false;
                            }
                        }
                        ALOGI("romseed: made %s", p.c_str());
                        return dirThere(p);
                    });
                nanoromseed::Env env;
                env.installed = [](const std::string& pkg) { return nanoseam::romSeedInstalled(pkg); };
                env.running = emulatorRunning;
                env.read = [](const std::string& p, bool shared, std::string* out) {
                    return shared ? sdReadFile(p, out) : sdReadPrefs(p, out);
                };
                // romseed53-7: only an app's own settings file is ever made (SeedlessDS's library, YabaSanshiro 2's).
                env.absent = [](const std::string& p, bool shared) { return !shared && prefsAbsent(p); };
                env.write = [](const std::string& p, bool shared, const std::string& original, const std::string& updated) {
                    if (!shared) {
                        // romseed53-7: "" = made, only while still not there, up to the last step (review53:
                        // sdCreateAppFile moves its file into place only while the name is free, so a file the
                        // app saves meanwhile is kept); it makes the app's shared_prefs folder as the app would
                        // (its owner and label) when it never made it.
                        // With RetroArch's configs' lock held, as every other writer of these files (hotkeys,
                        // DS layouts, trigger pins) holds it: a launch's edit between the read and the rename
                        // would be lost otherwise (review54). Nothing holds it while waiting on this thread.
                        nanora::RaConfigLock lock;
                        // An empty file (a DataStore with nothing set) is there, and is replaced as any other.
                        if (original.empty() && prefsAbsent(p)) return sdCreateAppFile(p, updated);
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
                        if (r.compare(0, 14, "/mnt/media_rw/") != 0 || !nanobios::isCardMoveFolder(r))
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
                env.grantedOf = grantedOf;
                env.backup = keepBackup;
                env.grant = [](const std::string& pkg, const nanoromseed::Folder& f) {
                    return sdUriGrant(pkg.c_str(), f.volume, f.rel);
                };
                env.fileOf = seedFileOf;
                env.moreFilesOf = seedMoreFilesOf;
                env.versionNoteOf = [](const std::string& pkg) { return nanoseam::romSeedVersionNoteFile(pkg); };
                // CU-JOEY64-LINUX-5: a platform that gives an emulator plain folders (Linux's Joey64) gets
                // the writer's plain form; the firmware answers false for every package.
                env.plainFolders = [](const std::string& pkg) { return nanoseam::romSeedPlainFolders(pkg); };
                // M64Plus FZ's library only where the platform names its file (the firmware;
                // on Linux Mupen64Plus stands for it but has no such library, so the writer
                // is inert -- no grants asked for, SYNC54 slice 2).
                if (!nanoseam::romSeedSettingsFile(nanoromseed::kM64Pkg).empty())
                    env.library = [&req, &mounted](const nanoromseed::Seed& seed) {
                        return m64Library(seed, req.m64Games, mounted);
                    };
                const std::vector<nanoromseed::Report> reports = nanoromseed::sync(env, seeds);
                for (const auto& r : reports) {
                    if (r.outcome == nanoromseed::Outcome::kSeeded || r.outcome == nanoromseed::Outcome::kSkipped
                        || (r.outcome == nanoromseed::Outcome::kLater && r.note != nanoromseed::kNoSettingsYet))
                        ALOGI("romseed: %s%s%s: %s%s%s", r.pkg.c_str(), r.file.empty() ? "" : " ", r.file.c_str(),
                              r.outcome == nanoromseed::Outcome::kSeeded ? "seeded"
                              : r.outcome == nanoromseed::Outcome::kSkipped ? "left alone" : "later",
                              r.note.empty() ? "" : ", ", r.note.c_str());
                }
                // Nothing waiting (running, no settings file yet, a grant or write that failed): done
                // until the systems, the ROMs folder or the drives change. Else the next save, home
                // start or closed game tries again.
                // Only a player's settings file not there yet is waited for here: a running emulator gets a
                // run when its game closes (romSeedFollow), and the rest wait for the next save or home start.
                // Another emulator that can play a system but was never opened (no settings file) does not
                // hold the run open (romseed53 review): its file is looked for at the next triggers (sAwait).
                std::vector<std::pair<std::string, std::string>> waitSettings;   // as sAwait
                for (const auto& r : reports)
                    if (r.outcome == nanoromseed::Outcome::kLater && r.note == nanoromseed::kNoSettingsYet &&
                        req.players.count(r.pkg))
                        waitSettings.emplace_back(r.pkg, r.file);
                // romseed53-3: M64Plus FZ's library stopped for a game or app in front. The thread sleeps (a property
                // read every 2 s, no file work) until the home is in front again, then the run goes on from Nano's
                // cache, so it ends at the home without waiting for another trigger.
                bool libStopped = false;
                for (const auto& r : reports)
                    libStopped |= r.outcome == nanoromseed::Outcome::kLater && r.note == nanom64::kStopped;
                if (nanoromseed::allSettled(reports, req.players)) {
                    std::vector<std::pair<std::string, std::string>> await;
                    const std::set<std::string> waiting = nanoromseed::awaitingSettings(reports, req.players);
                    for (const auto& r : reports)
                        if (waiting.count(r.pkg) && r.outcome == nanoromseed::Outcome::kLater) await.emplace_back(r.pkg, r.file);
                    std::lock_guard<std::mutex> lk(sLock);
                    sDoneKey = req.key;
                    sAwait = std::move(await);
                } else if (!waitSettings.empty() && laterTries < kLaterTries) {
                    // A fresh install sits at the home with nothing to start another run: an emulator whose
                    // settings file is not there yet (its setup is still running, or it has not started once)
                    // is looked at again in half a minute, for a while (romlib52). Only that file is looked
                    // for: the run itself, which lists every system's folders on every drive, waits for it.
                    bool newer = false, there = false;
                    while (!newer && !there && laterTries++ < kLaterTries) {
                        for (int i = 0; i < 30 && !newer; i++) {
                            sleep(1);
                            std::lock_guard<std::mutex> lk(sLock);
                            newer = sPending;
                        }
                        there = !newer && awaitedSettingsArrived(waitSettings);
                    }
                    if (there) continue;   // else the newer request below runs instead, or the next trigger's
                } else if (libStopped) {
                    bool newer = false;
                    for (int quiet = 0; !newer && quiet < 3;) {   // the home in front for 6 s in a row
                        sleep(2);
                        quiet = m64SomethingInFront() ? 0 : quiet + 1;
                        std::lock_guard<std::mutex> lk(sLock);
                        newer = sPending;
                    }
                    if (!newer) continue;
                }
            }
            std::lock_guard<std::mutex> lk(sLock);
            if (!sPending) {
                sBusy = false;
                return;
            }
            req = std::move(sNext);
            sPending = false;
            laterTries = 0;   // the next request has its own tries
        }
    }).detach();
}

}  // namespace android
