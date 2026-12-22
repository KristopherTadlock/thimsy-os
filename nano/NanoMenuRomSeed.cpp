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
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <utils/Log.h>

#include "NanoAppFiles.h"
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
// for the system). Not per frame: at the follower's triggers, a few stat() calls per system.
std::vector<std::string> seedersOf(const NanoMenu::XmbSystem& s) {
    const std::string player = playerOf(s);
    const std::string esde = esdesys::esdeCanonSystemName(s.romDir, s.shortname);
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
// user removes in an emulator is not added back at the next boot. Delete the file to offer them again.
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

std::string readCapped(const char* file) {
    std::ifstream in(file, std::ios::binary);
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

std::string readOffered() { return readCapped(kOfferedFile); }

std::set<std::string> madeFolders() {
    std::set<std::string> out;
    std::istringstream is(readCapped(kMadeFile));
    for (std::string line; std::getline(is, line);)
        if (!line.empty()) out.insert(line);
    return out;
}

void noteMade(const std::string& path) {
    nanoromseed::Folder f;
    if (!nanoromseed::folderOf(path, &f)) return;
    const std::string k = nanoromseed::sameFolderKey(nanoromseed::folderUri(f));
    if (k.find('\n') != std::string::npos) return;
    std::string all = readCapped(kMadeFile);
    if (!all.empty() && all.back() != '\n') all += '\n';
    writePathFile(kMadeFile, all + k + "\n");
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

// The settings file of a writer whose file the device finds (Flycast's emu.cfg, PPSSPP's ppsspp.ini, RetroArch's
// default config): "" when there is none.
std::string seedFileOf(const std::string& pkg) {
    // Linux's Flycast/PPSSPP files are their definitions' (the EmulatorPaths seam, SYNC54
    // slice 2); the firmware answers "" for both and the apps' own settings are read below.
    if (pkg == nanoromseed::kFlycastPkg || pkg == nanoromseed::kPpssppPkg) {
        const std::string seam = nanoseam::romSeedSettingsFile(pkg);
        if (!seam.empty()) return seam;
    }
    if (pkg == nanoromseed::kFlycastPkg) {
        // Flycast's emu.cfg is in its home folder (home_directory, on the card when the emulator
        // files are kept there), reached through the raw mount as RetroArch's config is. A file
        // that is not there yet is waited for, never made: Flycast writes it when it closes.
        // home_directory is Flycast's word (its own prefs): its folder is resolved and used
        // only on shared storage or a card's raw mount, so root edits no emu.cfg elsewhere
        // and follows no link Flycast planted on the way (review 52).
        std::string prefs;
        const std::string home = flycastHomeAt(std::string(), &prefs);
        if (home.empty()) return std::string();
        char real[PATH_MAX];
        if (realpath(nanora::raRawPath(home).c_str(), real) == nullptr) return std::string();
        const std::string r = nanora::raRawPath(real);
        // A volume's root itself (Flycast's home at the top of the storage) has no slash after it.
        const std::string rs = r + "/";
        const bool shared = rs.compare(0, 14, "/data/media/0/") == 0;
        const bool card = rs.compare(0, 14, "/mnt/media_rw/") == 0 && rs.size() > 15;   // a volume in it
        if (!shared && !card) return std::string();
        return r + "/" + nanoromseed::kFlycastCfgName;
    }
    if (pkg == nanoromseed::kPpssppPkg) {
        // PPSSPP's ppsspp.ini is on its memory stick (memstick_dir.txt; "" for one picked through
        // Android, a content:// address Nano does not edit), resolved and used only on shared
        // storage or a card's raw mount, as Flycast's. Never made: PPSSPP writes it.
        const std::string stick = ppssppMemstickAt(std::string());
        if (stick.empty()) return std::string();
        char real[PATH_MAX];
        if (realpath(nanora::raRawPath(stick).c_str(), real) == nullptr) return std::string();
        const std::string r = nanora::raRawPath(real);
        const std::string rs = r + "/";
        const bool shared = rs.compare(0, 14, "/data/media/0/") == 0;
        const bool card = rs.compare(0, 14, "/mnt/media_rw/") == 0 && rs.size() > 15;
        if (!shared && !card) return std::string();
        return r + nanoromseed::kPpssppIniRel;
    }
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
    // A fixed settings file is the platform's (the EmulatorPaths seam): Android's /data/data/...
    // paths live in the firmware's table, Linux answers "" for the Android-only writers.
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
    if (property_get_bool("sys.gammaos.drastic_nano.session", false)) return true;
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
    le.readRecord = [] { return readNanoFile(kM64RecordFile); };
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
        req.key += systemKey(s, pkgs);   // an emulator installed or removed since changes it too
        which.push_back(i);
        req.players.insert(playerOf(s));
        if (std::find(seeders.begin(), seeders.end(), nanoromseed::kM64Pkg) != seeders.end()) {
            // Its games and their names, and the folders' times (a ROM copied in), are part of the key: a
            // map lookup per game and a stat() per folder at the triggers, nothing per frame.
            m64.push_back(i);
            uint64_t h = 1469598103934665603ull;
            for (const auto& rom : s.roms) {
                const std::string part = rom + '\0' + m64Title(rom) + '\n';
                for (unsigned char c : part) { h ^= c; h *= 1099511628211ull; }
            }
            req.key += "m64:" + std::to_string((unsigned long long)h);
            for (const auto& d : s.activePaths) {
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
    bool again = false;   // the same key, but a settings file the last run did without is there now
    {
        std::vector<std::pair<std::string, std::string>> await;
        {
            std::lock_guard<std::mutex> lk(sLock);
            if (req.key == sDoneKey) {
                if (sAwait.empty()) return;
                await = sAwait;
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
            if (readyForSeeding()) {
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
                            if (mkdir(p.c_str(), 0775) == 0) noteMade(p);   // made by Nano: never made again
                            else if (errno != EEXIST) return false;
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
                        if (original.empty()) return prefsAbsent(p) && sdCreateAppFile(p, updated);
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
                bool waitSettings = false;
                for (const auto& r : reports)
                    waitSettings |= r.outcome == nanoromseed::Outcome::kLater && r.note == nanoromseed::kNoSettingsYet &&
                                    req.players.count(r.pkg);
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
                } else if (waitSettings && laterTries++ < kLaterTries) {
                    // A fresh install sits at the home with nothing to start another run: an emulator whose
                    // settings file is not there yet (its setup is still running, or it has not started once)
                    // is looked at again in half a minute, for a while (romlib52).
                    bool newer = false;
                    for (int i = 0; i < 30 && !newer; i++) {
                        sleep(1);
                        std::lock_guard<std::mutex> lk(sLock);
                        newer = sPending;
                    }
                    if (!newer) continue;   // else the newer request below runs instead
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
